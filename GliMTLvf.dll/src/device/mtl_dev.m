/*
 ----------------------------------------------------------------------------------------
  mtl_dev.m : the device of the Metal driver: the card, its queue and the window's layer,
  creation and reset, the flips and the clears, as the Vulkan driver's (vk_dev.c).
 ----------------------------------------------------------------------------------------
 */
#include "GliMTLvf/GliMTLvf.h"
#include "GAM/GAM_system.h"
#include "PRF.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>

#define C_hrFail            ((int)0x80004005)

void               *GLI_MTL_g_p_stSDLWindow = NULL;
id<MTLDevice>       GLI_g_hMTLDevice = nil;
id<MTLCommandQueue> GLI_g_hMTLQueue = nil;
CAMetalLayer       *GLI_g_hMTLLayer = nil;
static SDL_MetalView gs_hView = NULL;

/* The system's standard card, retained; nil without one that has Metal 2 */
static id<MTLDevice> fn_hChooseDevice(void)
{
    id<MTLDevice> hDevice = MTLCreateSystemDefaultDevice();

    if ( hDevice != nil && ![hDevice supportsFamily:MTLGPUFamilyCommon1] )
    {
        [hDevice release];
        return nil;
    }
    return hDevice;
}

long __cdecl GLI_fn_bHasUsableMTLDevice(void)
{
    id<MTLDevice> hDevice = fn_hChooseDevice();

    if ( hDevice == nil )
    {
        return 0;
    }
    [hDevice release];
    return 1;
}

/*
 ----------------------------------------------------------------------------------------
  Description : the device on the engine's window; 1 when it is there (or was already),
                0 with SDL's error set otherwise
 ----------------------------------------------------------------------------------------
 */
long __cdecl GLI_fn_bCreateMTLDevice(HWND hWnd)
{
    if ( GLI_g_hMTLDevice != nil )
    {
        return 1;
    }
    GLI_MTL_g_p_stSDLWindow = GAM_fn_p_stGetWindowOfHandle(hWnd);
    if ( GLI_MTL_g_p_stSDLWindow == NULL )
    {
        SDL_SetError("no SDL window for the engine's window");
        return 0;
    }
    GLI_g_hMTLDevice = fn_hChooseDevice();
    if ( GLI_g_hMTLDevice == nil )
    {
        SDL_SetError("no graphics card with Metal 2");
        return 0;
    }
    GLI_g_hMTLQueue = [GLI_g_hMTLDevice newCommandQueue];
    gs_hView = SDL_Metal_CreateView((SDL_Window *)GLI_MTL_g_p_stSDLWindow);
    if ( GLI_g_hMTLQueue == nil || gs_hView == NULL )
    {
        if ( gs_hView != NULL )
        {
            SDL_SetError("the graphics card gives no command queue");
        }
        GLI_fn_vDestroyMTLDevice();
        return 0;
    }
    GLI_g_hMTLLayer = (CAMetalLayer *)SDL_Metal_GetLayer(gs_hView);
    GLI_g_hMTLLayer.device = GLI_g_hMTLDevice;
    GLI_g_hMTLLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    GLI_g_hMTLLayer.framebufferOnly = NO;       /* the frame is copied into it */
    GLI_g_hMTLLayer.opaque = YES;
    if ( !GLI_MTL_fn_bInitRenderer() )
    {
        GLI_fn_vDestroyMTLDevice();
        return 0;
    }
    /* the card in the log (and in a report made from it) */
    SDL_Log("GliMTL: %s, macOS %s", [GLI_g_hMTLDevice.name UTF8String],
            [[[NSProcessInfo processInfo] operatingSystemVersionString] UTF8String]);
    return 1;
}

void __cdecl GLI_fn_vDestroyMTLDevice(void)
{
    if ( GLI_g_hMTLDevice == nil )
    {
        return;
    }
    GLI_MTL_fn_vCloseRenderer();
    GLI_g_hMTLLayer = nil;                      /* the view's */
    if ( gs_hView != NULL )
    {
        SDL_Metal_DestroyView(gs_hView);
        gs_hView = NULL;
    }
    [GLI_g_hMTLQueue release];
    GLI_g_hMTLQueue = nil;
    [GLI_g_hMTLDevice release];
    GLI_g_hMTLDevice = nil;
}

/* bSynchro: 0 at once, 1 at the vertical blank, 2 there with low latency. Metal has no late
   frame shown at once (the OpenGL driver's adaptive synchro) */
void __cdecl GLI_MTL_fn_vSwapBuffers(long bSynchro)
{
#if defined(USE_PROFILER)
    /* R2_PRF_NOVSYNC=1: never wait for the vertical blank, to measure a frame's own time */
    if ( SDL_getenv("R2_PRF_NOVSYNC") != NULL )
    {
        bSynchro = 0;
    }
#endif /* USE_PROFILER */
    if ( GLI_g_hMTLDevice == nil )
    {
        return;
    }
    PRF_fn_vStartChrono(PRF_C_ulFctFlip, PRF_C_pvGetDevice);
    GLI_MTL_fn_vPresentFrame(bSynchro != 0, bSynchro == 2);
    PRF_fn_vStopChrono(PRF_C_ulFctFlip, PRF_C_pvGetDevice);
}

/*
 ----------------------------------------------------------------------------------------
  Description : (re)creates the device in the display mode width x height, fullscreen.
                Returns 0 on success, an error code otherwise.
 ----------------------------------------------------------------------------------------
 */
int __cdecl GLI_MTL_CreateOrResetDevice(HWND hwnd, LONG width, LONG height, LONG bpp)
{
    SDL_Window *p_stWindow;

    GLI_g_SavedWidth = width;
    GLI_g_SavedHeight = height;
    GLI_g_SavedBpp = bpp;
    if ( !GLI_fn_bCreateMTLDevice(hwnd) )
    {
        return C_hrFail;
    }
    p_stWindow = (SDL_Window *)GLI_MTL_g_p_stSDLWindow;

    if ( !GLI_fn_bSetFullscreenMode(p_stWindow, width, height) )
    {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliMTL: fullscreen %ldx%ld: %s", (long)width,
                     (long)height, SDL_GetError());
        return C_hrFail;
    }
    SDL_SyncWindow(p_stWindow);
    GLI_g_ClientRect.left = 0;
    GLI_g_ClientRect.top = 0;
    GLI_g_ClientRect.right = width;
    GLI_g_ClientRect.bottom = height;
    GLI_g_ScreenRect = GLI_g_ClientRect;

    GLI_MTL_fn_vResetRenderStates();
    GLI_MTL_fn_vSetViewport(width, height);
    return 0;
}

/*
 ----------------------------------------------------------------------------------------
  Description : releases the device: the textures always (the engine loads them again
                after a reset), the device and fullscreen with bReleaseAll (the Direct3D 6
                driver releases DirectDraw and its exclusive mode then)
 ----------------------------------------------------------------------------------------
 */
int __cdecl GLI_MTL_ReleaseDeviceObjects(int releaseDirectDraw)
{
    GLI_MTL_DRV_vUnLoadTextures();
    if ( (releaseDirectDraw & 0xff) != 0 )
    {
        if ( GLI_MTL_g_p_stSDLWindow != NULL
             && (SDL_GetWindowFlags((SDL_Window *)GLI_MTL_g_p_stSDLWindow) & SDL_WINDOW_FULLSCREEN) )
        {
            SDL_SetWindowFullscreen((SDL_Window *)GLI_MTL_g_p_stSDLWindow, false);
        }
        GLI_fn_vDestroyMTLDevice();
    }
    return 0;
}

/* The back buffer is not accessible to the CPU (the exe never locks it) */
int __cdecl GLI_MTL_DRV_bLockDevice(void **screen, long *pitch)
{
    (void)screen;
    (void)pitch;
    return 0;
}

int __cdecl GLI_MTL_DRV_bUnlockDevice(void)
{
    return 0;
}

void __cdecl GLI_MTL_DRV_vClearDevice(int clearZBuffer, int clearColor, unsigned long color)
{
    if ( GLI_xIsGliInit() == 0 )
    {
        return;
    }
    GLI_MTL_fn_vClearBuffers(clearZBuffer, clearColor, color);
}

void __cdecl GLI_MTL_DRV_vFlipDevice(void)
{
    if ( GLI_xIsGliInit() == 0 || GLI_g_ActivateGliFlag == 0 )
    {
        return;
    }
    GLI_BIG_GLOBALS->lAMirrorIsDetected = 0;
    GLI_BIG_GLOBALS->lDisplayMenuIsDetected = 0;
    GLI_MTL_fn_vSwapBuffers(1);
}

#define C_ulGliCapsSoftwareSync     0x40u

void __cdecl GLI_MTL_DRV_vFlipDeviceWithSyncro(void)
{
    tdstGliCaps *p_stCaps = &GLI_g_stCaps;
    int iWaitFrames;

    if ( GLI_xIsGliInit() == 0 || GLI_g_ActivateGliFlag == 0 )
    {
        return;
    }
    GLI_BIG_GLOBALS->lAMirrorIsDetected = 0;
    GLI_BIG_GLOBALS->lDisplayMenuIsDetected = 0;

    if ( GLD_PC_lGetVerticalSyncInEffect() == 0 )
    {
        /* the engine's setting: no wait, the display runs as fast as it can */
        GLI_MTL_fn_vSwapBuffers(0);
        return;
    }
    if ( (p_stCaps->ulDriverCaps & C_ulGliCapsSoftwareSync) != 0 )
    {
        /* no measured refresh rate: the engine times the frame itself */
        GLI_MTL_fn_vSwapBuffers(0);
        GLD_vSimulateFlipSynchroWithoutVSync(1);
    }
    else
    {
        GLI_MTL_fn_vSwapBuffers(GLD_PC_lGetVerticalSyncInEffect() == 2 ? 2 : 1);
    }

    /* Further frames to wait (Direct3D 6: further vertical blanks); a present cannot wait
       for a blank without showing a frame, so they are timed as without vertical sync */
    iWaitFrames = GLD_fn_lComputeWaitFrameForSmoothSynchro(0) - 1;
    if ( iWaitFrames > 0 )
    {
        GLD_vSimulateFlipSynchroWithoutVSync(iWaitFrames);
    }
}

void __cdecl GLI_MTL_DRV_vPrepareForGliFullScreen(void *hwnd)
{
    if ( GLI_xIsGliInit() == 0 )
    {
        return;
    }
    GLI_MTL_ReleaseDeviceObjects(0);
    GLI_g_WindowHandle = hwnd;
    GLI_MTL_CreateOrResetDevice(hwnd, GLI_g_SavedWidth, GLI_g_SavedHeight, GLI_g_SavedBpp);
    GLI_MTL_DRV_vClearDevice(0, 1, 0);
    GLI_MTL_fn_vSwapBuffers(1);
    GLI_vReloadTextures();
}

int __cdecl GLI_MTL_DRV_bBeginScene(void)
{
    GLI_SetBeginSceneOpaqueTextureState();
    GLI_MTL_fn_vKeepBars(GLI_DrawBlackPolygons);
    return 1;
}

int __cdecl GLI_MTL_DRV_bEndScene(void)
{
    return 1;
}
