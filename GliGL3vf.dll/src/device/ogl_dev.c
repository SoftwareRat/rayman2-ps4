/*
 ----------------------------------------------------------------------------------------
  ogl_dev.c : device of the OpenGL 3.3 driver.

  The device layer the shared Direct3D 6 driver files call (GLI_CreateOrResetDevice,
  GLI_ReleaseDeviceObjects, GLI_DestroyOrCleanupDevice: used by GLI_DRV_hChangeMode,
  GLI_DRV_bPrepareForGliWindowed, GLI_DRV_vActivateGli, GLI_DRV_vCloseDriver) and the
  device entry points of that driver, each with the Direct3D 6 driver's behaviour:
    - fullscreen: a real mode switch (Direct3D 6: SetDisplayMode with an exclusive
      cooperative level), here SDL's fullscreen mode of the window;
    - windowed: the client area of the window;
    - flips: swap of the GL context's buffers; synchronised flips wait for the vertical
      blank (swap interval 1) and for the extra frames the engine asks for;
    - surfaces are never lost: the restore path only reloads the textures.
  The context is created once on the engine's window (SDL), at GLI_DRV_xInitDriver, and lives
  until GLI_DRV_vCloseDriver; resets change its window, not the context.
 ----------------------------------------------------------------------------------------
 */
#include "GliGL3vf/GliGL3vf.h"
#include "PRF.h"

#if defined(PS4)
#include "PS4/ps4_platform.h"
#include <orbis/libkernel.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifndef EGL_OPENGL_ES3_BIT
#define EGL_OPENGL_ES3_BIT  0x0040
#endif

#define C_hrFail    ((int)0x80004005)

void *GLI_g_p_stSDLWindow = NULL;
void *GLI_g_hGLContext = NULL;
long  GLI_g_lDrawableWidth = 1920;
long  GLI_g_lDrawableHeight = 1080;
int   GLI_g_bPS4ES2Mode = 0;

static int32_t    gs_iPigletMod = -1;
static int32_t    gs_iShaccMod = -1;
static EGLDisplay gs_hEGLDisplay = EGL_NO_DISPLAY;
static EGLSurface gs_hEGLSurface = EGL_NO_SURFACE;
static EGLContext gs_hEGLContext = EGL_NO_CONTEXT;
static int        gs_iSwapInterval = -1;

static int32_t fn_iTryLoadOneModule(const char *szPath, char *szDiag, size_t ulDiagSize)
{
    struct stat stStat;
    int         bExists = (stat(szPath, &stStat) == 0);
    int         iStartRet = 0;
    int32_t     iMod;

    iMod = (int32_t)sceKernelLoadStartModule(szPath, 0, NULL, 0, NULL, &iStartRet);
    if ( iMod >= 0 )
    {
        PS4_fn_vLog("PS4 Piglet: loaded %s (id=0x%x, start=%d)", szPath, (unsigned)iMod, iStartRet);
        return iMod;
    }

    /* FTP clients often upload .sprx files as 0644 (non-executable); retry after chmod 0755 */
    if ( bExists && (iMod == (int32_t)0x8002000D || iMod == (int32_t)0x80020001) )
    {
        if ( chmod(szPath, 0755) == 0 )
        {
            iMod = (int32_t)sceKernelLoadStartModule(szPath, 0, NULL, 0, NULL, &iStartRet);
            if ( iMod >= 0 )
            {
                PS4_fn_vLog("PS4 Piglet: loaded %s after chmod 0755 (id=0x%x, start=%d)",
                            szPath, (unsigned)iMod, iStartRet);
                return iMod;
            }
        }
    }

    if ( bExists )
    {
        unsigned char a_ucMagic[4] = { 0, 0, 0, 0 };
        FILE         *p_stFile = fopen(szPath, "rb");
        if ( p_stFile != NULL )
        {
            (void)fread(a_ucMagic, 1, 4, p_stFile);
            fclose(p_stFile);
        }
        PS4_fn_vLogError("PS4 Piglet: %s exists (size=%lld mode=%04o magic=%02x%02x%02x%02x) -> err=0x%08x",
                         szPath, (long long)stStat.st_size, (unsigned)(stStat.st_mode & 07777),
                         a_ucMagic[0], a_ucMagic[1], a_ucMagic[2], a_ucMagic[3], (unsigned)iMod);
        if ( szDiag != NULL && ulDiagSize > 0 && szDiag[0] == '\0' )
        {
            snprintf(szDiag, ulDiagSize,
                     "%s (size=%lld, mode=%04o, magic=%02x%02x%02x%02x, err=0x%08x)",
                     szPath, (long long)stStat.st_size, (unsigned)(stStat.st_mode & 07777),
                     a_ucMagic[0], a_ucMagic[1], a_ucMagic[2], a_ucMagic[3], (unsigned)iMod);
        }
    }
    else
    {
        PS4_fn_vLog("PS4 Piglet: %s not present (err=0x%08x)", szPath, (unsigned)iMod);
    }

    return iMod;
}

static int32_t fn_iLoadVshModule(const char *szFileName, char *szDiag, size_t ulDiagSize)
{
    static const char *const a_szDirs[] = {
        "/app0/sce_module",
        "/data/self/system/common/lib",
        "/data/rayman2/sce_module",
        "/data/rayman2",
        "/system/common/lib"
    };
    char        szPath[512];
    const char *szSandbox;
    int32_t     iMod = -1;
    size_t      i;

    if ( szDiag != NULL && ulDiagSize > 0 )
    {
        szDiag[0] = '\0';
    }

    for ( i = 0 ; i < sizeof(a_szDirs) / sizeof(a_szDirs[0]) ; i++ )
    {
        snprintf(szPath, sizeof(szPath), "%s/%s", a_szDirs[i], szFileName);
        iMod = fn_iTryLoadOneModule(szPath, szDiag, ulDiagSize);
        if ( iMod >= 0 )
        {
            return iMod;
        }
    }

    /* System firmware sandbox common/lib/ and priv/lib/ fallbacks */
    szSandbox = sceKernelGetFsSandboxRandomWord();
    if ( szSandbox != NULL && szSandbox[0] != '\0' )
    {
        snprintf(szPath, sizeof(szPath), "/%s/common/lib/%s", szSandbox, szFileName);
        iMod = fn_iTryLoadOneModule(szPath, szDiag, ulDiagSize);
        if ( iMod >= 0 )
        {
            return iMod;
        }
        snprintf(szPath, sizeof(szPath), "/%s/priv/lib/%s", szSandbox, szFileName);
        iMod = fn_iTryLoadOneModule(szPath, szDiag, ulDiagSize);
        if ( iMod >= 0 )
        {
            return iMod;
        }
    }

    /* Bare module name fallback */
    iMod = fn_iTryLoadOneModule(szFileName, szDiag, ulDiagSize);
    if ( iMod >= 0 )
    {
        return iMod;
    }

    PS4_fn_vLogError("PS4 Piglet: failed to load %s (last err=0x%08x)", szFileName, (unsigned)iMod);
    return iMod;
}

static int fn_bLoadPigletModules(void)
{
    char szDiag[256];

    if ( gs_iPigletMod >= 0 && gs_iShaccMod >= 0 )
    {
        return 1;
    }
    if ( gs_iPigletMod < 0 )
    {
        gs_iPigletMod = fn_iLoadVshModule("libScePigletv2VSH.sprx", szDiag, sizeof(szDiag));
        if ( gs_iPigletMod < 0 )
        {
            PS4_fn_vSetLastError(
                "Could not load libScePigletv2VSH.sprx.\n"
                "%s%s\n"
                "Place libScePigletv2VSH.sprx and libSceShaccVSH.sprx in:\n"
                "  /data/self/system/common/lib/",
                szDiag[0] ? "\nDetail: " : "", szDiag);
            return 0;
        }
    }
    if ( gs_iShaccMod < 0 )
    {
        gs_iShaccMod = fn_iLoadVshModule("libSceShaccVSH.sprx", szDiag, sizeof(szDiag));
        if ( gs_iShaccMod < 0 )
        {
            PS4_fn_vSetLastError(
                "Could not load libSceShaccVSH.sprx (PS4 runtime shader compiler).\n"
                "%s%s\n"
                "Place libScePigletv2VSH.sprx and libSceShaccVSH.sprx in:\n"
                "  /data/self/system/common/lib/",
                szDiag[0] ? "\nDetail: " : "", szDiag);
            return 0;
        }
    }
    return 1;
}

static int fn_bChooseConfig(EGLDisplay hDpy, EGLint iRenderableBit, EGLConfig *p_hConfig)
{
    static const EGLint a_iDepths[2] = { 24, 16 };
    int i;

    for ( i = 0 ; i < 2 ; i++ )
    {
        EGLint a_iAttribs[] = {
            EGL_RED_SIZE, 8,
            EGL_GREEN_SIZE, 8,
            EGL_BLUE_SIZE, 8,
            EGL_ALPHA_SIZE, 8,
            EGL_DEPTH_SIZE, a_iDepths[i],
            EGL_STENCIL_SIZE, 0,
            EGL_SAMPLE_BUFFERS, 0,
            EGL_SAMPLES, 0,
            EGL_RENDERABLE_TYPE, iRenderableBit,
            EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
            EGL_NONE
        };
        EGLint iNumConfigs = 0;
        if ( eglChooseConfig(hDpy, a_iAttribs, p_hConfig, 1, &iNumConfigs) && iNumConfigs >= 1 )
        {
            PS4_fn_vLog("PS4 Piglet: EGL config chosen (renderable=0x%x, depth=%d)",
                        (unsigned)iRenderableBit, (int)a_iDepths[i]);
            return 1;
        }
    }
    return 0;
}

long __cdecl GLI_fn_bCreateGLContext(HWND hWnd)
{
    OrbisPglConfig stPglConfig;
    OrbisPglWindow stWindow;
    EGLConfig      hConfig = NULL;
    EGLint         iMajor = 0, iMinor = 0;
    int            bUseES3 = 1;

    static const EGLint a_iCtxES3[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    static const EGLint a_iCtxES2[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    static const EGLint a_iWinAttribs[] = { EGL_RENDER_BUFFER, EGL_BACK_BUFFER, EGL_NONE };

    if ( GLI_g_hGLContext != NULL )
    {
        return 1;
    }

    GLI_g_p_stSDLWindow = (void *)hWnd;
    GLI_g_lDrawableWidth = PS4_fn_lGetOutputWidth();
    GLI_g_lDrawableHeight = PS4_fn_lGetOutputHeight();

    if ( !fn_bLoadPigletModules() )
    {
        return 0;
    }

    memset(&stPglConfig, 0, sizeof(stPglConfig));
    stPglConfig.size = sizeof(stPglConfig);
    stPglConfig.flags = ORBIS_PGL_FLAGS_USE_COMPOSITE_EXT | ORBIS_PGL_FLAGS_USE_FLEXIBLE_MEMORY | 0x60;
    stPglConfig.processOrder = 1;
    stPglConfig.systemSharedMemorySize = 250ULL * 1024ULL * 1024ULL;
    stPglConfig.videoSharedMemorySize  = 512ULL * 1024ULL * 1024ULL;
    stPglConfig.maxMappedFlexibleMemory = 170ULL * 1024ULL * 1024ULL;
    stPglConfig.drawCommandBufferSize  = 1U * 1024U * 1024U;
    stPglConfig.lcueResourceBufferSize = 1U * 1024U * 1024U;
    stPglConfig.dbgPosCmd_0x40 = (uint32_t)GLI_g_lDrawableWidth;
    stPglConfig.dbgPosCmd_0x44 = (uint32_t)GLI_g_lDrawableHeight;
    stPglConfig.dbgPosCmd_0x48 = 0;
    stPglConfig.dbgPosCmd_0x4C = 0;
    stPglConfig.unk_0x5C = 2;

    if ( !scePigletSetConfigurationVSH(&stPglConfig) )
    {
        PS4_fn_vSetLastError("scePigletSetConfigurationVSH failed");
        PS4_fn_vLogError("PS4 Piglet: %s", PS4_fn_szGetLastError());
        return 0;
    }

    gs_hEGLDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if ( gs_hEGLDisplay == EGL_NO_DISPLAY )
    {
        PS4_fn_vSetLastError("eglGetDisplay failed");
        PS4_fn_vLogError("PS4 Piglet: %s", PS4_fn_szGetLastError());
        return 0;
    }

    if ( !eglInitialize(gs_hEGLDisplay, &iMajor, &iMinor) )
    {
        PS4_fn_vSetLastError("eglInitialize failed (0x%x)", (unsigned)eglGetError());
        PS4_fn_vLogError("PS4 Piglet: %s", PS4_fn_szGetLastError());
        return 0;
    }

    if ( !eglBindAPI(EGL_OPENGL_ES_API) )
    {
        PS4_fn_vSetLastError("eglBindAPI failed (0x%x)", (unsigned)eglGetError());
        PS4_fn_vLogError("PS4 Piglet: %s", PS4_fn_szGetLastError());
        return 0;
    }

    /* Match OpenOrbis samples/piglet: set swap interval 0 before creating the window surface */
    if ( !eglSwapInterval(gs_hEGLDisplay, 0) )
    {
        PS4_fn_vLogError("PS4 Piglet: eglSwapInterval(0) failed (0x%x)", (unsigned)eglGetError());
    }

    /* Match OpenOrbis samples/piglet: if ES 3.0 entry points are absent on this Piglet build,
       request a clean OpenGL ES 2.0 config + context directly rather than running ES 2.0 on an ES 3.0 context. */
    if ( eglGetProcAddress("glGenVertexArrays") == NULL )
    {
        bUseES3 = 0;
    }

    if ( !bUseES3 || !fn_bChooseConfig(gs_hEGLDisplay, EGL_OPENGL_ES3_BIT, &hConfig) )
    {
        bUseES3 = 0;
        if ( !fn_bChooseConfig(gs_hEGLDisplay, EGL_OPENGL_ES2_BIT, &hConfig) )
        {
            PS4_fn_vSetLastError("eglChooseConfig failed (0x%x)", (unsigned)eglGetError());
            PS4_fn_vLogError("PS4 Piglet: %s", PS4_fn_szGetLastError());
            return 0;
        }
    }

    stWindow.uID = 0;
    stWindow.uWidth = (khronos_uint32_t)GLI_g_lDrawableWidth;
    stWindow.uHeight = (khronos_uint32_t)GLI_g_lDrawableHeight;

    gs_hEGLSurface = eglCreateWindowSurface(gs_hEGLDisplay, hConfig, &stWindow, a_iWinAttribs);
    if ( gs_hEGLSurface == EGL_NO_SURFACE )
    {
        PS4_fn_vSetLastError("eglCreateWindowSurface failed (0x%x)", (unsigned)eglGetError());
        PS4_fn_vLogError("PS4 Piglet: %s", PS4_fn_szGetLastError());
        return 0;
    }

    gs_hEGLContext = eglCreateContext(gs_hEGLDisplay, hConfig, EGL_NO_CONTEXT, bUseES3 ? a_iCtxES3 : a_iCtxES2);
    if ( gs_hEGLContext == EGL_NO_CONTEXT && bUseES3 )
    {
        bUseES3 = 0;
        gs_hEGLContext = eglCreateContext(gs_hEGLDisplay, hConfig, EGL_NO_CONTEXT, a_iCtxES2);
    }
    if ( gs_hEGLContext == EGL_NO_CONTEXT )
    {
        PS4_fn_vSetLastError("eglCreateContext failed (0x%x)", (unsigned)eglGetError());
        PS4_fn_vLogError("PS4 Piglet: %s", PS4_fn_szGetLastError());
        return 0;
    }

    if ( !eglMakeCurrent(gs_hEGLDisplay, gs_hEGLSurface, gs_hEGLSurface, gs_hEGLContext) )
    {
        PS4_fn_vSetLastError("eglMakeCurrent failed (0x%x)", (unsigned)eglGetError());
        PS4_fn_vLogError("PS4 Piglet: %s", PS4_fn_szGetLastError());
        return 0;
    }

    GLI_g_bPS4ES2Mode = bUseES3 ? 0 : 1;
    GLI_g_hGLContext = (void *)gs_hEGLContext;
    gs_iSwapInterval = 0;

    if ( !GLI_fn_bInitRenderer() )
    {
        GLI_fn_vDestroyGLContext();
        return 0;
    }

    PS4_fn_vLog("PS4 Piglet EGL %d.%d ready (mode=%s): %s | %s",
                (int)iMajor, (int)iMinor,
                GLI_g_bPS4ES2Mode ? "GLES 2.0" : "GLES 3.0",
                (const char *)GLI_g_stGL.p_fn_GetString(GL_RENDERER),
                (const char *)GLI_g_stGL.p_fn_GetString(GL_VERSION));

    /* Sanity-check a pure clear+swap before any shader draw call */
    {
        EGLint iSurfW = 0, iSurfH = 0;
        EGLBoolean bSwapOk;
        eglQuerySurface(gs_hEGLDisplay, gs_hEGLSurface, EGL_WIDTH, &iSurfW);
        eglQuerySurface(gs_hEGLDisplay, gs_hEGLSurface, EGL_HEIGHT, &iSurfH);
        GLI_g_stGL.p_fn_Viewport(0, 0, (GLsizei)GLI_g_lDrawableWidth, (GLsizei)GLI_g_lDrawableHeight);
        GLI_g_stGL.p_fn_ClearColor(0.0f, 0.15f, 0.35f, 1.0f);
        GLI_g_stGL.p_fn_Clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        bSwapOk = eglSwapBuffers(gs_hEGLDisplay, gs_hEGLSurface);
        PS4_fn_vLog("PS4 Piglet: surface=%dx%d initial clear eglSwapBuffers -> %d (err=0x%x)",
                    (int)iSurfW, (int)iSurfH, (int)bSwapOk, (unsigned)eglGetError());
    }
    return 1;
}

void __cdecl GLI_fn_vDestroyGLContext(void)
{
    if ( GLI_g_hGLContext != NULL )
    {
        GLI_fn_vCloseHwElements();
        GLI_fn_vCloseRenderer();
        if ( gs_hEGLDisplay != EGL_NO_DISPLAY )
        {
            eglMakeCurrent(gs_hEGLDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if ( gs_hEGLSurface != EGL_NO_SURFACE )
                eglDestroySurface(gs_hEGLDisplay, gs_hEGLSurface);
            if ( gs_hEGLContext != EGL_NO_CONTEXT )
                eglDestroyContext(gs_hEGLDisplay, gs_hEGLContext);
            eglTerminate(gs_hEGLDisplay);
        }
        gs_hEGLDisplay = EGL_NO_DISPLAY;
        gs_hEGLSurface = EGL_NO_SURFACE;
        gs_hEGLContext = EGL_NO_CONTEXT;
        GLI_g_hGLContext = NULL;
    }
}

void __cdecl GLI_fn_vSwapBuffers(long bSynchro)
{
    static int s_bLoggedFirstSwap = 0;

    (void)bSynchro;
    if ( GLI_g_hGLContext == NULL || gs_hEGLDisplay == EGL_NO_DISPLAY )
        return;

    if ( !s_bLoggedFirstSwap )
    {
        PS4_fn_vLog("PS4 Piglet: entering GLI_fn_vSwapBuffers");
    }
#if defined(RAYMAN2_PERFORMANCE)
    GLI_fn_vFlushDraws(0);
#endif
    GLI_fn_vToneMap();
    if ( !s_bLoggedFirstSwap )
    {
        PS4_fn_vLog("PS4 Piglet: calling eglSwapBuffers (glErr=0x%x)...",
                    (unsigned)GLI_g_stGL.p_fn_GetError());
    }
    {
        EGLBoolean bOk = eglSwapBuffers(gs_hEGLDisplay, gs_hEGLSurface);
        if ( !s_bLoggedFirstSwap )
        {
            s_bLoggedFirstSwap = 1;
            PS4_fn_vLog("PS4 Piglet: first eglSwapBuffers -> %d (err=0x%x)",
                        (int)bOk, (unsigned)eglGetError());
        }
    }
    GLI_fn_vBindFrameTarget();
}

long __cdecl GLI_fn_bSetFullscreenMode(long lWidth, long lHeight)
{
    (void)lWidth;
    (void)lHeight;
    return 1;
}

void __cdecl GLI_fn_vPrepareFullscreenShow(long lWidth, long lHeight)
{
    (void)lWidth;
    (void)lHeight;
}

int __cdecl GLI_CreateOrResetDevice(HWND hwnd, BOOL fullscreen, LONG width, LONG height, LONG bpp)
{
    GLI_g_IsFullscreen = TRUE;
    if ( width <= 0 || height <= 0 )
    {
        width = (LONG)PS4_fn_lGetOutputWidth();
        height = (LONG)PS4_fn_lGetOutputHeight();
    }
    GLI_g_SavedWidth = width;
    GLI_g_SavedHeight = height;
    GLI_g_SavedBpp = (bpp > 0) ? bpp : 32;

    if ( !GLI_fn_bCreateGLContext(hwnd) )
    {
        return C_hrFail;
    }

    GLI_g_ClientRect.left = 0;
    GLI_g_ClientRect.top = 0;
    GLI_g_ClientRect.right = width;
    GLI_g_ClientRect.bottom = height;
    GLI_g_ScreenRect = GLI_g_ClientRect;

    GLI_fn_vResetRenderStates();
    GLI_fn_vSetViewport(width, height, GLI_g_lDrawableWidth, GLI_g_lDrawableHeight);
    return 0;
}

int __cdecl GLI_ReleaseDeviceObjects(int releaseDirectDraw)
{
    GLI_DRV_vUnLoadTextures();
    if ( (releaseDirectDraw & 0xff) != 0 )
    {
        GLI_fn_vDestroyGLContext();
    }
    return 0;
}

int __cdecl GLI_DestroyOrCleanupDevice(void)
{
    GLI_g_ReloadTextures();
    return 0;
}

__declspec(dllexport) long __cdecl GLI_DRV_bLockDevice(void **screen, LONG *pitch)
{
    (void)screen;
    (void)pitch;
    return 0;
}

__declspec(dllexport) long __cdecl GLI_DRV_bUnlockDevice(void)
{
    return 0;
}

__declspec(dllexport) void __cdecl GLI_DRV_vClearDevice(int clearZBuffer, int clearColor, unsigned int color)
{
    if ( GLI_g_IsGliInit() == 0 )
        return;
    GLI_fn_vClearBuffers(clearZBuffer, clearColor, color);
}

__declspec(dllexport) void __cdecl GLI_DRV_vFlipDevice(void)
{
    if ( GLI_g_IsGliInit() == 0 || GLI_g_ActivateGliFlag == 0 )
        return;
    GLI_g_GliBigGlobals->lAMirrorIsDetected = 0;
    GLI_g_GliBigGlobals->lDisplayMenuIsDetected = 0;
    GLI_fn_vSwapBuffers(1);
}

#define C_ulGliCapsSoftwareSync     0x40u

__declspec(dllexport) void __cdecl GLI_DRV_vFlipDeviceWithSyncro(void)
{
    tdstGliCaps *p_stCaps = (tdstGliCaps *)GLI_g_GliCaps;
    int iWaitFrames;

    if ( GLI_g_IsGliInit() == 0 || GLI_g_ActivateGliFlag == 0 )
        return;
    GLI_g_GliBigGlobals->lAMirrorIsDetected = 0;
    GLI_g_GliBigGlobals->lDisplayMenuIsDetected = 0;

    if ( !GLI_M_bVerticalSync() )
    {
        GLI_fn_vSwapBuffers(0);
        return;
    }
    if ( (p_stCaps->ulDriverCaps & C_ulGliCapsSoftwareSync) != 0 )
    {
        GLI_fn_vSwapBuffers(0);
        GLI_g_SimulateFlipSynchroWithoutVSync(1);
    }
    else
    {
        GLI_fn_vSwapBuffers(1);
        if ( GLI_M_bVerticalSyncLowLatency() && GLI_g_hGLContext != NULL )
        {
            GLI_g_stGL.p_fn_Finish();
        }
    }

    iWaitFrames = GLI_g_ComputeWaitFrameForSmoothSynchro(0) - 1;
    if ( iWaitFrames > 0 )
    {
        GLI_g_SimulateFlipSynchroWithoutVSync(iWaitFrames);
    }
}

__declspec(dllexport) void __cdecl GLI_DRV_vPrepareForGliFullScreen(HWND hwnd)
{
    if ( GLI_g_IsGliInit() == 0 )
        return;
    GLI_ReleaseDeviceObjects(0);
    GLI_g_WindowHandle = hwnd;
    GLI_CreateOrResetDevice(hwnd, TRUE, GLI_g_SavedWidth, GLI_g_SavedHeight, GLI_g_SavedBpp);
    GLI_DRV_vClearDevice(0, 1, 0);
    GLI_fn_vSwapBuffers(1);
    GLI_g_ReloadTextures();
}

__declspec(dllexport) void __cdecl GLI_DRV_vReadaptDisplay(void)
{
}

__declspec(dllexport) long __cdecl GLI_DRV_bBeginScene(void)
{
    GLI_fn_vReportHwElements();
    GLI_SetBeginSceneOpaqueTextureState();
    GLI_DrawBlackPolygons();
    return 1;
}

__declspec(dllexport) long __cdecl GLI_DRV_bEndScene(void)
{
    return 1;
}

#else /* !PS4 */

#include <SDL3/SDL.h>

#define C_hrFail    ((int)0x80004005)

void *GLI_g_p_stSDLWindow = NULL;
void *GLI_g_hGLContext = NULL;
long  GLI_g_lDrawableWidth = 0;
long  GLI_g_lDrawableHeight = 0;

/* the swap interval last set; C_iNoSwapInterval: none yet (requests are -1, 0 and 1) */
#define C_iNoSwapInterval   2
static int gs_iSwapInterval = C_iNoSwapInterval;

/*
 ----------------------------------------------------------------------------------------
  Description : the SDL window behind the engine's window handle. On Windows the engine
                hands the window's real HWND; elsewhere GAM/sdl_main.c puts the SDL window
                itself in the HWND (as the original's console types headers declare it).
 ----------------------------------------------------------------------------------------
 */
static SDL_Window *fn_p_stGetSDLWindow(HWND hWnd)
{
#ifdef WIN32
    SDL_Window **d_p_stWindows;
    SDL_Window *p_stFound = NULL;
    int iNbWindows = 0;
    int i;

    d_p_stWindows = SDL_GetWindows(&iNbWindows);
    if ( d_p_stWindows == NULL )
    {
        return NULL;
    }
    for ( i = 0 ; i < iNbWindows ; i++ )
    {
        if ( SDL_GetPointerProperty(SDL_GetWindowProperties(d_p_stWindows[i]),
                                    SDL_PROP_WINDOW_WIN32_HWND_POINTER, NULL) == (void *)hWnd )
        {
            p_stFound = d_p_stWindows[i];
            break;
        }
    }
    SDL_free(d_p_stWindows);
    return p_stFound;
#else
    return (SDL_Window *)hWnd;
#endif /* WIN32 */
}

/*
 ----------------------------------------------------------------------------------------
  Description : OpenGL 3.3 core context on the engine's window, then the renderer
 ----------------------------------------------------------------------------------------
 */
long __cdecl GLI_fn_bCreateGLContext(HWND hWnd)
{
    if ( GLI_g_hGLContext != NULL )
    {
        return 1;
    }
    GLI_g_p_stSDLWindow = fn_p_stGetSDLWindow(hWnd);
    if ( GLI_g_p_stSDLWindow == NULL )
    {
        SDL_SetError("no SDL window for the engine's window");
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliGL3: %s", SDL_GetError());
        return 0;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    GLI_g_hGLContext = SDL_GL_CreateContext((SDL_Window *)GLI_g_p_stSDLWindow);
    if ( GLI_g_hGLContext == NULL )
    {
        /* the game's startup message reads SDL's error: say what was asked for */
        char szReason[512];

        SDL_strlcpy(szReason, SDL_GetError(), sizeof(szReason));
        SDL_SetError("the graphics driver gives no OpenGL 3.3 core context (%s)", szReason);
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliGL3: %s", SDL_GetError());
        return 0;
    }
    SDL_GL_MakeCurrent((SDL_Window *)GLI_g_p_stSDLWindow, (SDL_GLContext)GLI_g_hGLContext);
    gs_iSwapInterval = C_iNoSwapInterval;
    if ( !GLI_fn_bInitRenderer() )
    {
        GLI_fn_vDestroyGLContext();
        return 0;
    }
    /* the driver in the log (and in a report made from it) */
    SDL_Log("GliGL3: %s, OpenGL %s", (const char *)GLI_g_stGL.p_fn_GetString(GL_RENDERER),
            (const char *)GLI_g_stGL.p_fn_GetString(GL_VERSION));
    return 1;
}

void __cdecl GLI_fn_vDestroyGLContext(void)
{
    if ( GLI_g_hGLContext != NULL )
    {
        GLI_fn_vCloseHwElements();
        GLI_fn_vCloseRenderer();
        SDL_GL_MakeCurrent((SDL_Window *)GLI_g_p_stSDLWindow, NULL);
        SDL_GL_DestroyContext((SDL_GLContext)GLI_g_hGLContext);
        GLI_g_hGLContext = NULL;
    }
}

#if defined(USE_PROFILER)
/* R2_PRF_FRAMEHASH=FILE: a hash of every frame's picture (back buffer read before the flip), one
   line per frame, to prove that a change of the draw path leaves the picture as it was */
#include <stdio.h>
#include <stdlib.h>

typedef void (GLI_GL_CALL *tdfn_vReadPixels)(GLint x, GLint y, GLsizei w, GLsizei h, GLenum fmt, GLenum type, void *data);

static void fn_vHashFrame(void)
{
    static FILE *s_p_stFile = NULL;
    static long s_bChecked = 0;
    static unsigned long s_ulFrame = 0;
    static tdfn_vReadPixels s_p_fn_vReadPixels = NULL;
    unsigned char *d_ucPixels;
    unsigned long ulHash = 2166136261u, i, ulSize;

    if ( !s_bChecked )
    {
        const char *szFile = SDL_getenv("R2_PRF_FRAMEHASH");

        s_bChecked = 1;
        if ( szFile != NULL )
        {
            s_p_stFile = fopen(szFile, "w");
            *(SDL_FunctionPointer *)&s_p_fn_vReadPixels = SDL_GL_GetProcAddress("glReadPixels");
        }
    }
    if ( s_p_stFile == NULL || s_p_fn_vReadPixels == NULL || GLI_g_lDrawableWidth <= 0 || GLI_g_lDrawableHeight <= 0 )
    {
        return;
    }
    ulSize = (unsigned long)(GLI_g_lDrawableWidth * GLI_g_lDrawableHeight * 4);
    d_ucPixels = (unsigned char *)malloc(ulSize);
    if ( d_ucPixels == NULL )
    {
        return;
    }
    s_p_fn_vReadPixels(0, 0, GLI_g_lDrawableWidth, GLI_g_lDrawableHeight, GL_RGBA, GL_UNSIGNED_BYTE, d_ucPixels);
    for ( i = 0 ; i < ulSize ; i++ )
    {
        if ( (i & 3) != 3 )             /* RGB: the alpha of the target is not shown */
        {
            ulHash = (ulHash ^ d_ucPixels[i]) * 16777619u;
        }
    }
    free(d_ucPixels);
    fprintf(s_p_stFile, "%lu %08lx\n", s_ulFrame++, ulHash);
    fflush(s_p_stFile);
}
#endif /* USE_PROFILER */

#if defined(RAYMAN2_PERFORMANCE)
static long gs_bNoAdaptiveSync = 0;     /* the GL driver refused a late swap without waiting */
#endif /* RAYMAN2_PERFORMANCE */

void __cdecl GLI_fn_vSwapBuffers(long bSynchro)
{
    int iInterval = bSynchro ? 1 : 0;

#if defined(RAYMAN2_PERFORMANCE)
    /* Adaptive synchro: a frame ready before the vertical blank waits for it, a late one is
       shown at once (it may tear) instead of a whole refresh later. On a machine just too slow
       for the refresh rate the rate then drops a little, not to half. */
    if ( bSynchro && !gs_bNoAdaptiveSync )
    {
        iInterval = -1;
    }
#endif /* RAYMAN2_PERFORMANCE */
#if defined(USE_PROFILER)
    /* R2_PRF_NOVSYNC=1: never wait for the vertical blank, to measure a frame's own time */
    if ( SDL_getenv("R2_PRF_NOVSYNC") != NULL )
    {
        iInterval = 0;
    }
    /* R2_PRF_FRAMECOST=MS: that much more work per frame (busy), to see a slower machine */
    {
        static long s_lCostMs = -1;

        if ( s_lCostMs < 0 )
        {
            const char *szCost = SDL_getenv("R2_PRF_FRAMECOST");
            s_lCostMs = szCost != NULL ? atol(szCost) : 0;
        }
        if ( s_lCostMs > 0 )
        {
            Uint64 ulEnd = SDL_GetPerformanceCounter() + SDL_GetPerformanceFrequency() * (Uint64)s_lCostMs / 1000;

            PRF_fn_vStartChrono(PRF_C_ulFctFrameWait, PRF_C_pvMisc);
            while ( SDL_GetPerformanceCounter() < ulEnd )
            {
            }
            PRF_fn_vStopChrono(PRF_C_ulFctFrameWait, PRF_C_pvMisc);
        }
    }
#endif /* USE_PROFILER */

    if ( GLI_g_hGLContext == NULL )
    {
        return;
    }
    if ( iInterval != gs_iSwapInterval )
    {
#if defined(RAYMAN2_PERFORMANCE)
        if ( !SDL_GL_SetSwapInterval(iInterval) && iInterval < 0 )
        {
            gs_bNoAdaptiveSync = 1;
            iInterval = 1;
            SDL_GL_SetSwapInterval(iInterval);
        }
#else
        SDL_GL_SetSwapInterval(iInterval);
#endif /* RAYMAN2_PERFORMANCE */
        gs_iSwapInterval = iInterval;
    }
#if defined(RAYMAN2_PERFORMANCE)
    GLI_fn_vFlushDraws(0);
#endif /* RAYMAN2_PERFORMANCE */
    GLI_fn_vToneMap();
#if defined(USE_PROFILER)
    fn_vHashFrame();
#endif /* USE_PROFILER */
    PRF_fn_vStartChrono(PRF_C_ulFctFlip, PRF_C_pvGetDevice);
    SDL_GL_SwapWindow((SDL_Window *)GLI_g_p_stSDLWindow);
    PRF_fn_vStopChrono(PRF_C_ulFctFlip, PRF_C_pvGetDevice);
    GLI_fn_vBindFrameTarget();
#if defined(USE_PROFILER)
    {
        extern void GLI_fn_vProfileFrame(void);
        GLI_fn_vProfileFrame();
    }
#endif /* USE_PROFILER */
}

/* Client and screen rectangles of the window in pixels, and the drawable size */
static void fn_vReadWindowRects(void)
{
    int iW = 0, iH = 0, iX = 0, iY = 0;

    SDL_GetWindowSizeInPixels((SDL_Window *)GLI_g_p_stSDLWindow, &iW, &iH);
    SDL_GetWindowPosition((SDL_Window *)GLI_g_p_stSDLWindow, &iX, &iY);
    GLI_g_ClientRect.left = 0;
    GLI_g_ClientRect.top = 0;
    GLI_g_ClientRect.right = iW;
    GLI_g_ClientRect.bottom = iH;
    GLI_g_ScreenRect.left = iX;
    GLI_g_ScreenRect.top = iY;
    GLI_g_ScreenRect.right = iX + iW;
    GLI_g_ScreenRect.bottom = iY + iH;
    GLI_g_lDrawableWidth = iW;
    GLI_g_lDrawableHeight = iH;
}

/* The window's size and border before it covered the display (GLI_fn_vPrepareFullscreenShow),
   given back when it leaves fullscreen */
static SDL_Rect gs_stWindowedRect;
static long gs_bWindowedRectSaved = 0;

/* The window takes the display mode lWidth x lHeight closest to it, fullscreen. On a hidden
   window SDL keeps the request and applies it when the window is shown. A mode the system
   refuses gives the desktop's mode instead (borderless fullscreen): the engine still draws
   lWidth x lHeight, the viewport scales it to the screen */
long __cdecl GLI_fn_bSetFullscreenMode(long lWidth, long lHeight)
{
    SDL_Window *p_stWindow = (SDL_Window *)GLI_g_p_stSDLWindow;
    SDL_DisplayMode stMode;

    if ( SDL_GetClosestFullscreenDisplayMode(SDL_GetDisplayForWindow(p_stWindow), (int)lWidth,
                                             (int)lHeight, 0.0f, false, &stMode)
         && SDL_SetWindowFullscreenMode(p_stWindow, &stMode)
         && SDL_SetWindowFullscreen(p_stWindow, true) )
    {
        return 1;
    }
    SDL_Log("GliGL3: fullscreen %ldx%ld: %s; the desktop's mode instead",
            (long)lWidth, (long)lHeight, SDL_GetError());
    return SDL_SetWindowFullscreenMode(p_stWindow, NULL) && SDL_SetWindowFullscreen(p_stWindow, true);
}

/* Before the first show of a fullscreen start: SDL shows a window at its size and makes it
   fullscreen after, so the hidden startup window (320x200) first covers its display without
   a border, then asks for fullscreen. It is never on screen at its small size */
void __cdecl GLI_fn_vPrepareFullscreenShow(long lWidth, long lHeight)
{
    SDL_Window *p_stWindow = (SDL_Window *)GLI_g_p_stSDLWindow;
    SDL_Rect stDisplay;

    if ( (SDL_GetWindowFlags(p_stWindow) & SDL_WINDOW_HIDDEN)
         && SDL_GetDisplayBounds(SDL_GetDisplayForWindow(p_stWindow), &stDisplay)
         && SDL_GetWindowPosition(p_stWindow, &gs_stWindowedRect.x, &gs_stWindowedRect.y)
         && SDL_GetWindowSize(p_stWindow, &gs_stWindowedRect.w, &gs_stWindowedRect.h) )
    {
        gs_bWindowedRectSaved = 1;
        SDL_SetWindowBordered(p_stWindow, false);
        SDL_SetWindowPosition(p_stWindow, stDisplay.x, stDisplay.y);
        SDL_SetWindowSize(p_stWindow, stDisplay.w, stDisplay.h);
    }
    GLI_fn_bSetFullscreenMode(lWidth, lHeight);
}

/*
 ----------------------------------------------------------------------------------------
  Description : (re)creates the device for fullscreen (the mode width x height) or for the
                window's client area, as the Direct3D 6 driver's function of that name.
                Returns 0 on success, an error code otherwise.
 ----------------------------------------------------------------------------------------
 */
int __cdecl GLI_CreateOrResetDevice(HWND hwnd, BOOL fullscreen, LONG width, LONG height, LONG bpp)
{
    SDL_Window *p_stWindow;

    GLI_g_IsFullscreen = fullscreen;
    if ( fullscreen )
    {
        GLI_g_SavedWidth = width;
        GLI_g_SavedHeight = height;
        GLI_g_SavedBpp = bpp;
    }
    if ( !GLI_fn_bCreateGLContext(hwnd) )
    {
        return C_hrFail;
    }
    p_stWindow = (SDL_Window *)GLI_g_p_stSDLWindow;

    if ( fullscreen )
    {
        if ( !GLI_fn_bSetFullscreenMode(width, height) )
        {
            SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliGL3: fullscreen %ldx%ld: %s", (long)width,
                         (long)height, SDL_GetError());
            return C_hrFail;
        }
        SDL_SyncWindow(p_stWindow);
        fn_vReadWindowRects();
        GLI_g_ClientRect.right = width;
        GLI_g_ClientRect.bottom = height;
        GLI_g_ScreenRect = GLI_g_ClientRect;
    }
    else
    {
        if ( SDL_GetWindowFlags(p_stWindow) & SDL_WINDOW_FULLSCREEN )
        {
            SDL_SetWindowFullscreen(p_stWindow, false);
            if ( gs_bWindowedRectSaved )
            {
                gs_bWindowedRectSaved = 0;
                SDL_SetWindowBordered(p_stWindow, true);
                SDL_SetWindowSize(p_stWindow, gs_stWindowedRect.w, gs_stWindowedRect.h);
                SDL_SetWindowPosition(p_stWindow, gs_stWindowedRect.x, gs_stWindowedRect.y);
            }
            SDL_SyncWindow(p_stWindow);
        }
        fn_vReadWindowRects();
    }

    GLI_fn_vResetRenderStates();
    GLI_fn_vSetViewport(GLI_g_ClientRect.right - GLI_g_ClientRect.left,
                        GLI_g_ClientRect.bottom - GLI_g_ClientRect.top,
                        GLI_g_lDrawableWidth, GLI_g_lDrawableHeight);
    return 0;
}

/*
 ----------------------------------------------------------------------------------------
  Description : releases the device: the textures always (the engine loads them again
                after a reset), the context and fullscreen with bReleaseAll (the Direct3D 6
                driver releases DirectDraw and its exclusive mode then)
 ----------------------------------------------------------------------------------------
 */
int __cdecl GLI_ReleaseDeviceObjects(int releaseDirectDraw)
{
    GLI_DRV_vUnLoadTextures();
    if ( (releaseDirectDraw & 0xff) != 0 )
    {
        if ( GLI_g_p_stSDLWindow != NULL
             && (SDL_GetWindowFlags((SDL_Window *)GLI_g_p_stSDLWindow) & SDL_WINDOW_FULLSCREEN) )
        {
            SDL_SetWindowFullscreen((SDL_Window *)GLI_g_p_stSDLWindow, false);
        }
        GLI_fn_vDestroyGLContext();
    }
    return 0;
}

/* Restore after a lost device: a GL context loses nothing; the textures are reloaded as the
   Direct3D 6 driver does after restoring its surfaces */
int __cdecl GLI_DestroyOrCleanupDevice(void)
{
    GLI_g_ReloadTextures();
    return 0;
}

/* The back buffer is not accessible to the CPU (the exe never locks it) */
__declspec(dllexport) long __cdecl GLI_DRV_bLockDevice(void **screen, LONG *pitch)
{
    (void)screen;
    (void)pitch;
    return 0;
}

__declspec(dllexport) long __cdecl GLI_DRV_bUnlockDevice(void)
{
    return 0;
}

__declspec(dllexport) void __cdecl GLI_DRV_vClearDevice(int clearZBuffer, int clearColor, unsigned int color)
{
    if ( GLI_g_IsGliInit() == 0 )
    {
        return;
    }
    GLI_fn_vClearBuffers(clearZBuffer, clearColor, color);
}

__declspec(dllexport) void __cdecl GLI_DRV_vFlipDevice(void)
{
    if ( GLI_g_IsGliInit() == 0 || GLI_g_ActivateGliFlag == 0 )
    {
        return;
    }
    GLI_g_GliBigGlobals->lAMirrorIsDetected = 0;
    GLI_g_GliBigGlobals->lDisplayMenuIsDetected = 0;
    /* Direct3D 6: Flip (waits for the vertical blank) in fullscreen, Blt in a window */
    GLI_fn_vSwapBuffers(GLI_g_IsFullscreen);
}

#define C_ulGliCapsSoftwareSync     0x40u

__declspec(dllexport) void __cdecl GLI_DRV_vFlipDeviceWithSyncro(void)
{
    tdstGliCaps *p_stCaps = (tdstGliCaps *)GLI_g_GliCaps;
    int iWaitFrames;

    if ( GLI_g_IsGliInit() == 0 || GLI_g_ActivateGliFlag == 0 )
    {
        return;
    }
    GLI_g_GliBigGlobals->lAMirrorIsDetected = 0;
    GLI_g_GliBigGlobals->lDisplayMenuIsDetected = 0;

    if ( !GLI_M_bVerticalSync() )
    {
        /* the engine's setting: no wait, the display runs as fast as it can */
        GLI_fn_vSwapBuffers(0);
        return;
    }
    if ( (p_stCaps->ulDriverCaps & C_ulGliCapsSoftwareSync) != 0 )
    {
        /* no measured refresh rate: the engine times the frame itself */
        GLI_fn_vSwapBuffers(0);
        GLI_g_SimulateFlipSynchroWithoutVSync(1);
    }
    else
    {
        GLI_fn_vSwapBuffers(1);
        if ( GLI_M_bVerticalSyncLowLatency() && GLI_g_hGLContext != NULL )
        {
            /* the engine's low latency setting: the driver may queue a few swaps and let the
               engine run frames ahead of the screen; wait until this one is done */
            GLI_g_stGL.p_fn_Finish();
        }
    }

    /* Further frames to wait (Direct3D 6: further vertical blanks); a GL swap cannot wait
       for a blank without presenting, so they are timed as without vertical sync */
    iWaitFrames = GLI_g_ComputeWaitFrameForSmoothSynchro(0) - 1;
    if ( iWaitFrames > 0 )
    {
        GLI_g_SimulateFlipSynchroWithoutVSync(iWaitFrames);
    }
}

__declspec(dllexport) void __cdecl GLI_DRV_vPrepareForGliFullScreen(HWND hwnd)
{
    if ( GLI_g_IsGliInit() == 0 )
    {
        return;
    }
    GLI_ReleaseDeviceObjects(0);
    GLI_g_WindowHandle = hwnd;
    GLI_CreateOrResetDevice(hwnd, TRUE, GLI_g_SavedWidth, GLI_g_SavedHeight, GLI_g_SavedBpp);
    GLI_DRV_vClearDevice(0, 1, 0);
    GLI_fn_vSwapBuffers(1);
    GLI_g_ReloadTextures();
}

/* The window was moved or resized: same size, only the position is taken; else a new
   windowed device, as the Direct3D 6 driver */
__declspec(dllexport) void __cdecl GLI_DRV_vReadaptDisplay(void)
{
    int iW = 0, iH = 0;

    if ( GLI_g_p_stSDLWindow == NULL )
    {
        return;
    }
    SDL_GetWindowSizeInPixels((SDL_Window *)GLI_g_p_stSDLWindow, &iW, &iH);
    if ( (GLI_g_ScreenRect.right - GLI_g_ScreenRect.left) == iW
         && (GLI_g_ScreenRect.bottom - GLI_g_ScreenRect.top) == iH )
    {
        fn_vReadWindowRects();
        return;
    }
    GLI_ReleaseDeviceObjects(0);
    if ( GLI_CreateOrResetDevice(GLI_g_WindowHandle, FALSE, 0, 0, 0) != 0 )
    {
        GLI_DestroyOrCleanupDevice();
    }
}

/* The drawable follows the window: a fullscreen switch that lands after the device read the
   window (it is asynchronous to the caller) or a resize leaves the viewport on the old size, in
   the lower left corner. The screen size the engine draws in stays; only the viewport changes */
static void fn_vFollowDrawableSize(void)
{
    int iW = 0, iH = 0;

    if ( GLI_g_p_stSDLWindow == NULL
         || !SDL_GetWindowSizeInPixels((SDL_Window *)GLI_g_p_stSDLWindow, &iW, &iH)
         || iW <= 0 || iH <= 0
         || (iW == GLI_g_lDrawableWidth && iH == GLI_g_lDrawableHeight) )
    {
        return;
    }
    SDL_Log("GliGL3: drawable %ldx%ld -> %dx%d", GLI_g_lDrawableWidth, GLI_g_lDrawableHeight, iW, iH);
    GLI_g_lDrawableWidth = iW;
    GLI_g_lDrawableHeight = iH;
    GLI_fn_vSetViewport(GLI_g_ClientRect.right - GLI_g_ClientRect.left,
                        GLI_g_ClientRect.bottom - GLI_g_ClientRect.top,
                        GLI_g_lDrawableWidth, GLI_g_lDrawableHeight);
}

__declspec(dllexport) long __cdecl GLI_DRV_bBeginScene(void)
{
    /* the elements made since the last frame (ogl_hw.c), in the log */
    GLI_fn_vReportHwElements();
    fn_vFollowDrawableSize();
    GLI_SetBeginSceneOpaqueTextureState();
    GLI_DrawBlackPolygons();
    return 1;
}

__declspec(dllexport) long __cdecl GLI_DRV_bEndScene(void)
{
    return 1;
}
#endif /* PS4 */
