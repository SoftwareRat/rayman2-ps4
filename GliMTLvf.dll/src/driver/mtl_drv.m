/*
 ----------------------------------------------------------------------------------------
  mtl_drv.m : driver entry points of the Metal driver that the Direct3D 6 driver implements
  with DirectDraw: driver information, initialisation, capabilities and display modes, as the Vulkan driver's (vk_drv.c). The rest of the driver interface comes
  from the Direct3D 6 driver's device-independent files (GliMTLvf.h).
 ----------------------------------------------------------------------------------------
 */
#include "GliMTLvf/GliMTLvf.h"
#include "GliDX6vf/GLI_TexConvert.h"
#include "GliDX6vf/clip_staging.h"
#include "GliDX6vf/GLI_DriverTable.h"

#include "GAM/GAM_errlog.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

/* Driver capabilities (tdstGliCaps, GLI/devinfo.h) */
#define C_ulDriverCaps      (E_DRV_IsHardware | E_DRV_CanBeWindowed | E_DRV_SupportAlphaTest | E_DRV_ReadjustViewport)
#define C_ulTextureCaps     (E_TEX_SupportNonSquare | E_TEX_SupportMipMap)
/* The texture memory the engine may plan with: the driver manages its textures itself, as
   the OpenGL driver */
#define C_ulTextureMemory   0x40000000u
#define C_ulTextureMaxSize  16384       /* every card of macOS */

/* DDPIXELFORMAT records of the screen formats (the engine's defined pixel formats) */
#define C_ulDDPF_RGB        0x00000040u

/*
 ----------------------------------------------------------------------------------------
  Description : the capabilities the engine reads (GLI_PC_g_stGliCaps), as the Direct3D 6
                driver reports them for a hardware device that renders windowed
 ----------------------------------------------------------------------------------------
 */
static void fn_vReadCaps(tdstGliCaps *p_stCaps, long lBpp)
{
    DWORD a_ulPixelFormat[8];
    const SDL_DisplayMode *p_stMode;

    p_stCaps->ulDriverCaps = (tdeDriverCaps)(p_stCaps->ulDriverCaps | C_ulDriverCaps);
    p_stCaps->ulTextureCaps = (tdeTextureCaps)(p_stCaps->ulTextureCaps | C_ulTextureCaps);
    p_stCaps->ulTextureMaxSize = C_ulTextureMaxSize;
    p_stCaps->ulTotalTextureMemory = C_ulTextureMemory;
    p_stCaps->ulTotalVideoMemory = C_ulTextureMemory;

    /* primary surface format: 565 in a 16-bit mode, X8R8G8B8 otherwise */
    memset(a_ulPixelFormat, 0, sizeof(a_ulPixelFormat));
    a_ulPixelFormat[0] = sizeof(a_ulPixelFormat);
    a_ulPixelFormat[1] = C_ulDDPF_RGB;
    if ( lBpp == 16 )
    {
        a_ulPixelFormat[3] = 16;
        a_ulPixelFormat[4] = 0xf800;
        a_ulPixelFormat[5] = 0x07e0;
        a_ulPixelFormat[6] = 0x001f;
    }
    else
    {
        a_ulPixelFormat[3] = 32;
        a_ulPixelFormat[4] = 0x00ff0000;
        a_ulPixelFormat[5] = 0x0000ff00;
        a_ulPixelFormat[6] = 0x000000ff;
    }
    p_stCaps->ucPrimarySurfacePixelFormat = GLI_lGetOrAddDefinedPixelFormat(a_ulPixelFormat);

    /* refresh rate of the display (Direct3D 6: measured over 70 vertical blanks); 0 when
       unknown, which the engine replaces by 60 Hz and its own frame timing */
    p_stMode = SDL_GetCurrentDisplayMode(GLI_MTL_g_p_stSDLWindow != NULL
                                         ? SDL_GetDisplayForWindow((SDL_Window *)GLI_MTL_g_p_stSDLWindow)
                                         : SDL_GetPrimaryDisplay());
    p_stCaps->xRefreshRate = (p_stMode != NULL) ? (float)SDL_floor(p_stMode->refresh_rate + 0.5f) : 0.0f;
}

/*
 ----------------------------------------------------------------------------------------
  Description : No Metal device: the engine has no way back from GLI_MTL_DRV_xInitDriver (it
                returns nothing, as the Direct3D 6 driver's), so the game ends here with the
                reason (SDL's error) in the log and in a message box
 ----------------------------------------------------------------------------------------
 */
static void fn_vEndOnInitError(void)
{
    char szMessage[1024];

    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "startup: Cannot start the renderer: %s", SDL_GetError());
    SDL_snprintf(szMessage, sizeof(szMessage), "Cannot start the renderer (Metal).\n\n%s", SDL_GetError());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Rayman 2", szMessage, NULL);
    exit(GAM_C_lExitRenderer);
}

void __cdecl GLI_MTL_DRV_xInitDriver(void *hwnd, unsigned long width, unsigned long height, unsigned long bpp)
{
    /* the engine's viewing list, allocated by the driver as the Direct3D 6 driver does */
    GLI_BIG_GLOBALS->p_TheZListe = malloc(sizeof(GLI_tdstZListe));
    memset(GLI_BIG_GLOBALS->p_TheZListe, 0, sizeof(GLI_tdstZListe));
    ((GLI_tdstZListe *)GLI_BIG_GLOBALS->p_TheZListe)->p_ucAllocBase = malloc(GLI_C_lZListeDataSize);
    GLI_BIG_GLOBALS->ulCurrentZTable = 0;
    GLI_DRV_xClearViewingList();
    GLI_fn_vForgetStretchedBitmap();

    GLI_g_WindowHandle = hwnd;
    if ( !GLI_fn_bCreateMTLDevice(hwnd) )
    {
        fn_vEndOnInitError();
    }
    /* the hidden window asks for its mode before it is shown: the device reads the final size */
    GLI_fn_bSetFullscreenMode((SDL_Window *)GLI_MTL_g_p_stSDLWindow, width, height);
    SDL_ShowWindow((SDL_Window *)GLI_MTL_g_p_stSDLWindow);
    SDL_SyncWindow((SDL_Window *)GLI_MTL_g_p_stSDLWindow);
    SDL_RaiseWindow((SDL_Window *)GLI_MTL_g_p_stSDLWindow);

    if ( GLI_MTL_CreateOrResetDevice(hwnd, width, height, bpp) == 0 )
    {
        GLI_g_ActivateGliFlag = 1;
    }
    memset(&GLI_g_stCaps, 0, sizeof(tdstGliCaps));
    fn_vReadCaps(&GLI_g_stCaps, bpp);
    GLI_fn_vInitTextureFormats();
}

/* any driver and device name is accepted: the system's standard card draws */
long __cdecl GLI_MTL_DRV_fnl_EnumModes(char *driverName, char *deviceName)
{
    (void)driverName;
    (void)deviceName;
    return GLI_fn_lListDisplayModes();
}

/* ---- the driver's table (GLI/Specif/GLI_Drivers.h) ----------------------------------- */

/* what the shared files call */
static const GLI_tdstDriverDevice GLI_gs_stDevice =
{
    .ReleaseDeviceObjects = GLI_MTL_ReleaseDeviceObjects,
    .vClearDevice = GLI_MTL_DRV_vClearDevice,
    .vPrepareForGliFullScreen = GLI_MTL_DRV_vPrepareForGliFullScreen,
    .vSetRenderState = GLI_MTL_fn_vSetRenderState,
    .vSetTextureStageState = GLI_MTL_fn_vSetTextureStageState,
    .vSetTexture = GLI_MTL_fn_vSetTexture,
    .vDrawPrimitive = GLI_MTL_fn_vDrawPrimitive,
    .vDrawBitmap = GLI_MTL_fn_vDrawBitmap,
    .bDrawBitmapRows = GLI_MTL_fn_bDrawBitmapRows
};

const GLI_tdstDriver GLI_g_stDriverMTL =
{
    .szDllFile = "GliMTL",
    .szName = "Metal",
    .szDevice = "",
    .eWindow = GLI_E_DriverWindow_Metal,
    .p_stDevice = &GLI_gs_stDevice,
    .xInitDriver = GLI_MTL_DRV_xInitDriver,
    .bCanStart = GLI_fn_bHasUsableMTLDevice,
    .fnl_EnumModes = GLI_MTL_DRV_fnl_EnumModes,
    .bLockDevice = GLI_MTL_DRV_bLockDevice,
    .bUnlockDevice = GLI_MTL_DRV_bUnlockDevice,
    .bBeginScene = GLI_MTL_DRV_bBeginScene,
    .bEndScene = GLI_MTL_DRV_bEndScene,
    .vFlipDevice = GLI_MTL_DRV_vFlipDevice,
    .vFlipDeviceWithSyncro = GLI_MTL_DRV_vFlipDeviceWithSyncro,
    .vClearDevice = GLI_MTL_DRV_vClearDevice,
    .vDownLoadTextures = GLI_MTL_DRV_vDownLoadTextures,
    .vUnLoadTextures = GLI_MTL_DRV_vUnLoadTextures,
    GLI_M_SHAREDENTRYPOINTS,
    .xLoadElementIndexedTriangles = GLI_MTL_DRV_xLoadElementIndexedTriangles,
    .vFreeElement = GLI_MTL_DRV_vFreeElement,
    .vSetMaterial = GLI_MTL_DRV_vSetMaterial,
    .vFreeMaterials = GLI_MTL_DRV_vFreeMaterials,
    .vSetCamera = GLI_MTL_DRV_vSetCamera,
    .vSetLights = GLI_MTL_DRV_vSetLights,
    .vSetObjectMatrix = GLI_MTL_DRV_vSetObjectMatrix,
    .vSetObjectLights = GLI_MTL_DRV_vSetObjectLights,
    .xSendElementIndexedTriangles = GLI_MTL_DRV_xSendElementIndexedTriangles,
    .xSendElementMorphTriangles = GLI_MTL_DRV_xSendElementMorphTriangles
};
