/*
 ----------------------------------------------------------------------------------------
  mtl_draw.m : rendering of the Metal driver, as vk_draw.c is the Vulkan driver's.

  The Direct3D 6 driver draws pre-transformed vertices (GLI_tdstTLVertex) as triangle and line
  lists, under a few render and texture-stage states. Its device-independent files reach the device
  only through GLI_DRV_M_SetRenderState, _SetTextureStageState, _SetTexture and _DrawPrimitive
  (GliDX6vf_State.h). This file is the Metal branch of those four: it keeps the states as the device
  does, and records each list under them into the frame's command buffer.

  State mapping, as the Vulkan driver's:
    ZENABLE / ZWRITEENABLE / ZFUNC          depth states, made on first use
    ALPHABLENDENABLE / SRCBLEND / DESTBLEND blending (in the pipeline: one per combination,
                                            made on first use)
    ALPHATESTENABLE / ALPHAREF, COLORKEYENABLE, FOGENABLE / FOGCOLOR, COLOROP / ALPHAOP
                                            in the shaders (GLI_tdstMTLPush)
    ADDRESSU / ADDRESSV                     one sampler per wrap / clamp pair (and anisotropy)
    CULLMODE (none), DITHERENABLE, SPECULARENABLE (off), filters (linear): fixed

  Shaders: the Vulkan driver's (GliVKvf.dll/shaders), translated to Metal's language when the game
  is built, compiled when the renderer starts.

  Frames: C_lMTLNbFrames in flight, each with buffers for the vertices and the bitmap texels it
  draws. A frame opens on the first thing recorded after a present and is presented at the flip. It
  is drawn into a colour target of the driver's own and copied into the layer's drawable at the
  flip: the drawable is asked for as late as it can be, since the wait for
  one is the wait for the screen. A list under the same states and primitive type as the one before,
  whose vertices follow it in the buffer, extends that draw (the OpenGL driver's batching: same
  triangles in the same order under the same states). A command buffer keeps what it draws with
  (textures, buffers) until it is done, so they may be released at any time. Depth: 16 bits,
  Direct3D's [0, 1] (Metal's own), cleared to 0 with a GEQUAL test.

  Picture options (GLI/GLD.h, GLD_PC_C_lQuality*), read at a frame's start: anisotropy (a sampler
  each); the render scale (a target of another size than the window's, fitted to it at the flip:
  GLI_Scale.metal); anti-aliasing (drawn into a multisampled image, resolved into the target when the
  frame ends).
 ----------------------------------------------------------------------------------------
 */
#include "GliMTLvf/GliMTLvf.h"
#include "GliDX6vf/GLI_DX6Constants.h"
#include "GliDX6vf/GLI_HwShared.h"
#include "GliDX6vf/GliDX6vf_State.h"
#include "GLI/Specif/GLI_Drivers.h"

#include "PRF.h"

#include <SDL3/SDL.h>
#include <string.h>

/* The shaders as text in Metal's language: gs_a_cTLVertexShader, gs_a_cTLFragmentShader,
   gs_a_cHwElementShader; gs_a_cScaleShaders (GliMTLvf.dll/shaders) */
#include "GliMTLvf/GLI_Shaders.h"

/* Render states kept as the device keeps them, by state number */
#define C_lNbRenderStates   0x100
#define C_lNbStageStates    0x20

#define C_lNbChunks         32          /* buffers of a frame */
#define C_ulChunkSize       0x200000u   /* their least size (2 MB: some 65,000 vertices) */
#define C_lNbPipelines      0x400       /* by key: C_ulKeyHw, C_ulKeyBlend, SRCBLEND, DESTBLEND */
#define C_ulKeyBlend        0x100u
#define C_ulKeyHw           0x200u      /* a resident element's draw (mtl_hw.m) */
#define C_ulVertexSize      sizeof(GLI_tdstTLVertex)
/* what the encoder's buffer tables hold, the constants where the translated shaders have them: the
   resident elements' vertex shader has the draw's data before them */
#define C_ulPushIndex       0
#define C_ulHwDataIndex     0
#define C_ulHwPushIndex     1
#define C_ulVertexIndex     2
#define C_ulEndVertexIndex  3           /* a morph's end element */
#define C_lAddressClampClamp 3          /* sampler of an address mode pair: bit 1 U clamps, bit 0 V clamps */

/* The shaders' constants (GLI_TLVertex.*: GLI_tdstPush) */
typedef struct GLI_tdstMTLPush_
{
    float a_xFogColor[4];
    float xScreenWidth;
    float xScreenHeight;
    float xAlphaRef;
    int   iHasTexture;
    int   iAlphaFormat;
    int   iColorOp;
    int   iAlphaOp;
    int   iColorKey;
    int   iAlphaTest;
    int   iFog;
    int   a_iUnused[2];         /* the size Metal gives it: a multiple of its widest member */
} GLI_tdstMTLPush;

typedef struct GLI_tdstMTLFrame_
{
    id<MTLBuffer>   a_hChunk[C_lNbChunks];
    long            lChunk;             /* the chunk being filled */
    NSUInteger      ulUsed;             /* bytes of it used */
} GLI_tdstMTLFrame;

static DWORD gs_a_ulRenderState[C_lNbRenderStates];
static DWORD gs_a_ulStageState[C_lNbStageStates];
static GLI_tdstMTLTexture *gs_p_stTexture = NULL;
static long gs_bStatesChanged = 1;      /* a device state changed since the last draw started */
long GLI_g_bMTLModernEnlarges = 0;      /* a render scale below 100 % is the modern renderer's work (fn_lGetRenderScale) */
long GLI_g_bMTLWithheld = 0;            /* the engine's draws are left out (GLI_MTL_fn_vWithholdDraws) */
void (*GLI_g_p_fn_vMTLModernClose)(void) = NULL;

/* the engine's screen, in pixels of its own */
static float gs_xScreenWidth = 640.0f;
static float gs_xScreenHeight = 480.0f;

static id<MTLFunction>          gs_hVertexShader = nil;
static id<MTLFunction>          gs_hFragmentShader = nil;
static id<MTLFunction>          gs_hHwVertexShader = nil;   /* the resident elements' */
static id<MTLRenderPipelineState> gs_a_hPipeline[C_lNbPipelines];
static id<MTLDepthStencilState> gs_a_hDepthState[2][MTLCompareFunctionAlways + 1];     /* by write, then test */
static id<MTLSamplerState>      gs_a_hSampler[C_lMTLNbSamplers];        /* address mode, then anisotropy */
static long                     gs_lFirstSampler = 0;   /* this frame's: C_lMTLNbAddressModes x 0 to 4 */
static id<MTLRenderPipelineState> gs_hScalePipeline = nil;
static GLI_tdstMTLTexture       gs_stWhite;         /* bound when a draw has no texture */
static GLI_tdstMTLTexture       gs_stBitmap;        /* the bitmap blits' texture */
static long                     gs_bBitmapReady = 0;    /* it holds a bitmap */
static GLI_tdstMTLFrame         gs_a_stFrame[C_lMTLNbFrames];
static long                     gs_lFrame = 0;

/* the target, the window's size in pixels times the render scale; its depth; with anti-aliasing the
   multisampled image that is drawn into and resolved into the target */
static id<MTLTexture>   gs_hTarget = nil;
static id<MTLTexture>   gs_hDepth = nil;
static id<MTLTexture>   gs_hMulti = nil;
static NSUInteger       gs_ulWidth = 0;
static NSUInteger       gs_ulHeight = 0;
static long             gs_lSamples = 1;        /* the count the images and pipelines are made with */
/* what the target was made for: the window, the options */
static NSUInteger       gs_ulWindowWidth = 0;
static NSUInteger       gs_ulWindowHeight = 0;
static long             gs_lScaleAsked = 100;
static long             gs_lSamplesAsked = 1;

#define C_lRenderScaleMax   200         /* % of the window */
#define C_lSamplesMax       8
#define C_ulTargetMax       16384u      /* the largest texture of every Mac's card */

/* the frame being recorded */
static dispatch_semaphore_t         gs_hFreeFrames = NULL;     /* counts the frames that may be opened */
static id<MTLCommandBuffer>         gs_hCommands = nil;        /* nil: none open */
static id<MTLRenderCommandEncoder>  gs_hEncoder = nil;         /* nil: outside a render pass */

/* clears asked for since the last render pass: the next one starts with them */
#define C_lClearColor   1
#define C_lClearDepth   2
static long          gs_lClearWaiting = 0;
static MTLClearColor gs_stClearColor;
static long          gs_bSamplesWaiting = 0;    /* the modern renderer drew samples that no render pass has resolved yet */

/* the bars around the world, asked for at the scene's start: drawn, with the states of that moment, when the
   render pass starts, which then may be after the modern renderer's (the Vulkan driver's gs_stBars) */
static long     gs_bKeepingBars = 0;
static struct
{
    DWORD               ulCount;            /* 0: none kept */
    GLI_tdstTLVertex    a_stVertex[GLI_BLACK_POLYGON_MAX_VERTICES];
    DWORD               a_ulRenderState[C_lNbRenderStates], a_ulStageState[C_lNbStageStates];
    GLI_tdstMTLTexture  *p_stTexture;
} gs_stBars;

/* what the encoder has bound (bValid 0: nothing known). None of these is kept alive by it: they
   are compared only, within one encoder, which keeps them */
static struct
{
    long                    bValid;
    unsigned long           ulPipeline;
    id<MTLDepthStencilState> hDepthState;
    id<MTLTexture>          hTexture;
    id<MTLSamplerState>     hSampler;
    id<MTLBuffer>           hVertexBuffer;
    id<MTLBuffer>           hElementBuffer; /* an element's at C_ulVertexIndex (nil: hVertexBuffer) */
    NSUInteger              ulElementOffset;
    id<MTLBuffer>           hEndBuffer;     /* at C_ulEndVertexIndex */
    NSUInteger              ulEndOffset;
    MTLCullMode             eCull;
    MTLScissorRect          stScissor;
    GLI_tdstMTLPush         stPush;
} gs_stBound;

/* the draw being extended */
static struct
{
    long            bOpen;
    DWORD           ulType;
    id<MTLBuffer>   hBuffer;
    NSUInteger      ulEnd;              /* where its vertices end in the buffer */
    NSUInteger      ulFirst;
    NSUInteger      ulCount;
} gs_stDraw;

#if defined(USE_PROFILER)
/* draws and vertices of the frame, plotted at each present */
static long gs_lNbDraws = 0;
static long gs_lNbVertices = 0;
#endif /* USE_PROFILER */

/* a shader compiled, retained; nil with SDL's error set */
static id<MTLFunction> fn_hCreateShader(const char *szSource, NSString *p_stName)
{
    NSError *p_stError = nil;
    id<MTLLibrary> hLibrary = [GLI_g_hMTLDevice newLibraryWithSource:[NSString stringWithUTF8String:szSource] options:nil error:&p_stError];
    id<MTLFunction> hShader;

    if ( hLibrary == nil )
    {
        SDL_SetError("a shader does not compile: %s", [p_stError.localizedDescription UTF8String]);
        return nil;
    }
    hShader = [hLibrary newFunctionWithName:p_stName];
    [hLibrary release];
    if ( hShader == nil )
    {
        SDL_SetError("a shader has no entry");
    }
    return hShader;
}

/* The samplers; the texture a draw without one has bound: the shaders do not read it */
static void fn_vCreateSamplers(void)
{
    MTLSamplerDescriptor *p_stSampler = [[[MTLSamplerDescriptor alloc] init] autorelease];
    static const unsigned int s_ulWhite = 0xffffffffu;
    long i;

    p_stSampler.magFilter = MTLSamplerMinMagFilterLinear;
    p_stSampler.minFilter = MTLSamplerMinMagFilterLinear;
    p_stSampler.mipFilter = MTLSamplerMipFilterLinear;
    for ( i = 0 ; i < C_lMTLNbSamplers ; i++ )
    {
        p_stSampler.maxAnisotropy = (NSUInteger)1 << (i / C_lMTLNbAddressModes);
        p_stSampler.sAddressMode = (i & 2) ? MTLSamplerAddressModeClampToEdge : MTLSamplerAddressModeRepeat;
        p_stSampler.tAddressMode = (i & 1) ? MTLSamplerAddressModeClampToEdge : MTLSamplerAddressModeRepeat;
        gs_a_hSampler[i] = [GLI_g_hMTLDevice newSamplerStateWithDescriptor:p_stSampler];
    }
    if ( GLI_fn_bCreateMTLTexture(&gs_stWhite, 1, 1, 1) )
    {
        GLI_fn_vFillMTLTexture(&gs_stWhite, 0, 1, 1, &s_ulWhite);
    }
}

/* the picture options' limits; the pipeline that fits a picture of another size to the window */
static void fn_vInitOptions(void)
{
    MTLRenderPipelineDescriptor *p_stPipeline = [[[MTLRenderPipelineDescriptor alloc] init] autorelease];
    id<MTLFunction> hVertex = fn_hCreateShader(gs_a_cScaleShaders, @"GLI_fn_stScaleVertex");
    id<MTLFunction> hFragment = fn_hCreateShader(gs_a_cScaleShaders, @"GLI_fn_v4ScaleFragment");
    NSError *p_stError = nil;
    long lSamples;

    p_stPipeline.vertexFunction = hVertex;
    p_stPipeline.fragmentFunction = hFragment;
    p_stPipeline.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    if ( hVertex != nil && hFragment != nil )
    {
        gs_hScalePipeline = [GLI_g_hMTLDevice newRenderPipelineStateWithDescriptor:p_stPipeline error:&p_stError];
    }
    [hVertex release];
    [hFragment release];
    if ( gs_hScalePipeline == nil )
    {
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliMTL: no render scale: %s", (p_stError != nil) ? [p_stError.localizedDescription UTF8String] : SDL_GetError());
    }
    for ( lSamples = C_lSamplesMax ; lSamples > 1 && ![GLI_g_hMTLDevice supportsTextureSampleCount:(NSUInteger)lSamples] ; )
    {
        lSamples /= 2;
    }
    GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityAnisotropy, 1L << (C_lMTLNbAnisotropies - 1));
    GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityRenderScale, (gs_hScalePipeline != nil) ? C_lRenderScaleMax : 100);
    GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityAntiAliasing, lSamples);
    GLD_PC_vSetQualityLimit(GLD_PC_C_lQualityModern, 1);
}

/* The render scale the engine asks for */
static long fn_lGetRenderScale(void)
{
    long lScale = GLD_PC_lGetQuality(GLD_PC_C_lQualityRenderScale);

    if ( lScale < 50 || gs_hScalePipeline == nil )
    {
        return 100;
    }
    if ( lScale < 100 && GLI_g_bMTLModernEnlarges )
    {
        return 100;
    }
    return (lScale > C_lRenderScaleMax) ? C_lRenderScaleMax : lScale;
}

/* what the modern renderer is to make of a target that kept the window's size */
static long fn_lGetWorldScale(void)
{
    long lScale = GLD_PC_lGetQuality(GLD_PC_C_lQualityRenderScale);

    return (GLI_g_bMTLModernEnlarges && gs_lScaleAsked == 100 && gs_hScalePipeline != nil && lScale >= 50 && lScale < 100) ? lScale : 100;
}

/* The samples the engine asks for; a count the card lacks (some have 4 and 8, not 2): the next it has */
static long fn_lGetSamples(void)
{
    long lAsked = GLD_PC_lGetQuality(GLD_PC_C_lQualityAntiAliasing);
    long lLimit = GLD_PC_lGetQualityLimit(GLD_PC_C_lQualityAntiAliasing);
    long lSamples;

    if ( lAsked <= 1 )
    {
        return 1;
    }
    for ( lSamples = 2 ; lSamples < lLimit ; lSamples *= 2 )
    {
        if ( lSamples >= lAsked && [GLI_g_hMTLDevice supportsTextureSampleCount:(NSUInteger)lSamples] )
        {
            return lSamples;
        }
    }
    return (lLimit > 1) ? lLimit : 1;
}

/* The first of the samplers with the anisotropy the engine asks for (0: the original's filter) */
static long fn_lGetFirstSampler(void)
{
    long lRatio = GLD_PC_lGetQuality(GLD_PC_C_lQualityAnisotropy);
    long lAnisotropy = 0;

    while ( lAnisotropy + 1 < C_lMTLNbAnisotropies && (2L << lAnisotropy) <= lRatio )
    {
        lAnisotropy++;
    }
    return lAnisotropy * C_lMTLNbAddressModes;
}

long __cdecl GLI_MTL_fn_bInitRenderer(void)
{
    gs_hFreeFrames = dispatch_semaphore_create(C_lMTLNbFrames);
    if ( gs_hFreeFrames == NULL )
    {
        SDL_SetError("no memory for the renderer");
        return 0;
    }
    @autoreleasepool
    {
        gs_hVertexShader = fn_hCreateShader(gs_a_cTLVertexShader, @"main0");
        gs_hFragmentShader = gs_hVertexShader != nil ? fn_hCreateShader(gs_a_cTLFragmentShader, @"main0") : nil;
        gs_hHwVertexShader = gs_hFragmentShader != nil ? fn_hCreateShader(gs_a_cHwElementShader, @"main0") : nil;
        if ( gs_hHwVertexShader == nil )
        {
            return 0;       /* the device closes, and the renderer with it */
        }
        fn_vCreateSamplers();
        fn_vInitOptions();
    }
    GLI_MTL_fn_vResetRenderStates();
    return 1;
}

static void fn_vDestroyTarget(void)
{
    [gs_hTarget release];
    gs_hTarget = nil;
    [gs_hDepth release];
    gs_hDepth = nil;
    [gs_hMulti release];
    gs_hMulti = nil;
    gs_ulWidth = 0;
    gs_ulHeight = 0;
}

/* the draw being extended, recorded */
static void fn_vCloseDraw(void)
{
    if ( gs_stDraw.bOpen )
    {
        [gs_hEncoder drawPrimitives:(gs_stDraw.ulType == GLI_D3DPT_LINELIST) ? MTLPrimitiveTypeLine : MTLPrimitiveTypeTriangle
                        vertexStart:gs_stDraw.ulFirst vertexCount:gs_stDraw.ulCount];
#if defined(USE_PROFILER)
        gs_lNbDraws++;
        gs_lNbVertices += (long)gs_stDraw.ulCount;
#endif /* USE_PROFILER */
        gs_stDraw.bOpen = 0;
    }
}

/* the render pass ended, its samples resolved; bLast: the frame's last, otherwise what it drew and
   its depth are kept for the next one */
static void fn_vEndRendering(long bLast)
{
    fn_vCloseDraw();
    if ( gs_hEncoder != nil )
    {
        [gs_hEncoder setColorStoreAction:(gs_hMulti == nil) ? MTLStoreActionStore : bLast ? MTLStoreActionMultisampleResolve
                                                            : MTLStoreActionStoreAndMultisampleResolve atIndex:0];
        [gs_hEncoder setDepthStoreAction:bLast ? MTLStoreActionDontCare : MTLStoreActionStore];
        [gs_hEncoder endEncoding];
        [gs_hEncoder release];
        gs_hEncoder = nil;
    }
}

/* the open frame to the card; its place is free again once it is drawn */
static void fn_vCommit(void)
{
    dispatch_semaphore_t hFreeFrames = gs_hFreeFrames;

    [gs_hCommands addCompletedHandler:^(id<MTLCommandBuffer> hDone)
    {
        if ( hDone.status == MTLCommandBufferStatusError )
        {
            SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliMTL: a frame failed: %s", [hDone.error.localizedDescription UTF8String]);
        }
        dispatch_semaphore_signal(hFreeFrames);
    }];
    [gs_hCommands commit];
}

static void fn_vDestroyPipelines(void)
{
    long i;

    for ( i = 0 ; i < C_lNbPipelines ; i++ )
    {
        [gs_a_hPipeline[i] release];
        gs_a_hPipeline[i] = nil;
    }
}

void __cdecl GLI_MTL_fn_vCloseRenderer(void)
{
    long i, j;

    if ( gs_hFreeFrames == NULL )
    {
        return;
    }
    @autoreleasepool
    {
        if ( gs_hCommands != nil )
        {
            fn_vEndRendering(0);
            fn_vCommit();
            [gs_hCommands release];
            gs_hCommands = nil;
        }
        /* every frame drawn; the count as it was made, which its release asks for */
        for ( i = 0 ; i < C_lMTLNbFrames ; i++ )
        {
            dispatch_semaphore_wait(gs_hFreeFrames, DISPATCH_TIME_FOREVER);
        }
        for ( i = 0 ; i < C_lMTLNbFrames ; i++ )
        {
            dispatch_semaphore_signal(gs_hFreeFrames);
        }
        GLI_g_bMTLWithheld = 0;
        gs_bSamplesWaiting = 0;
        if ( GLI_g_p_fn_vMTLModernClose != NULL )
        {
            GLI_g_p_fn_vMTLModernClose();
        }
        dispatch_release(gs_hFreeFrames);
        gs_hFreeFrames = NULL;
        fn_vDestroyTarget();
        gs_lClearWaiting = 0;
        for ( i = 0 ; i < C_lMTLNbFrames ; i++ )
        {
            for ( j = 0 ; j < C_lNbChunks ; j++ )
            {
                [gs_a_stFrame[i].a_hChunk[j] release];
            }
        }
        memset(gs_a_stFrame, 0, sizeof(gs_a_stFrame));
        gs_lFrame = 0;
        fn_vDestroyPipelines();
        gs_lSamples = 1;
        [gs_hScalePipeline release];
        gs_hScalePipeline = nil;
        for ( i = 0 ; i <= (long)MTLCompareFunctionAlways ; i++ )
        {
            for ( j = 0 ; j < 2 ; j++ )
            {
                [gs_a_hDepthState[j][i] release];
                gs_a_hDepthState[j][i] = nil;
            }
        }
        for ( i = 0 ; i < C_lMTLNbSamplers ; i++ )
        {
            [gs_a_hSampler[i] release];
            gs_a_hSampler[i] = nil;
        }
        GLI_fn_vDestroyMTLTexture(&gs_stWhite);
        GLI_fn_vDestroyMTLTexture(&gs_stBitmap);
        gs_bBitmapReady = 0;
        [gs_hVertexShader release];
        gs_hVertexShader = nil;
        [gs_hFragmentShader release];
        gs_hFragmentShader = nil;
        [gs_hHwVertexShader release];
        gs_hHwVertexShader = nil;
        GLI_MTL_fn_vCloseHwElements();
    }
}

static id<MTLTexture> fn_hCreateTarget(MTLPixelFormat eFormat, NSUInteger ulWidth, NSUInteger ulHeight, long lSamples)
{
    @autoreleasepool
    {
        MTLTextureDescriptor *p_stDescriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:eFormat
                                                                     width:ulWidth height:ulHeight mipmapped:NO];

        p_stDescriptor.usage = MTLTextureUsageRenderTarget;
        if ( lSamples > 1 )
        {
            p_stDescriptor.textureType = MTLTextureType2DMultisample;
            p_stDescriptor.sampleCount = (NSUInteger)lSamples;
        }
        else if ( eFormat == MTLPixelFormatBGRA8Unorm )
        {
            p_stDescriptor.usage |= MTLTextureUsageShaderRead;      /* the render scale reads it */
        }
        p_stDescriptor.storageMode = MTLStorageModePrivate;
        return [GLI_g_hMTLDevice newTextureWithDescriptor:p_stDescriptor];
    }
}

static NSUInteger fn_ulScaled(NSUInteger ulSize, long lScale)
{
    NSUInteger ulScaled = (ulSize * (NSUInteger)lScale + 50) / 100;

    return (ulScaled < 1) ? 1 : (ulScaled > C_ulTargetMax) ? C_ulTargetMax : ulScaled;
}

/* the images a frame is drawn into, at lScale % of the window with lSamples samples a pixel; the
   frames in flight keep the old ones, and the old pipelines, until they are drawn */
static long fn_bCreateTargets(long lScale, long lSamples)
{
    fn_vDestroyTarget();
    if ( lSamples != gs_lSamples )
    {
        fn_vDestroyPipelines();
        gs_lSamples = lSamples;
    }
    gs_ulWidth = fn_ulScaled(gs_ulWindowWidth, lScale);
    gs_ulHeight = fn_ulScaled(gs_ulWindowHeight, lScale);
    gs_hTarget = fn_hCreateTarget(MTLPixelFormatBGRA8Unorm, gs_ulWidth, gs_ulHeight, 1);
    gs_hDepth = fn_hCreateTarget(MTLPixelFormatDepth16Unorm, gs_ulWidth, gs_ulHeight, lSamples);
    if ( lSamples > 1 )
    {
        gs_hMulti = fn_hCreateTarget(MTLPixelFormatBGRA8Unorm, gs_ulWidth, gs_ulHeight, lSamples);
    }
    if ( gs_hTarget == nil || gs_hDepth == nil || (lSamples > 1 && gs_hMulti == nil) )
    {
        fn_vDestroyTarget();
        SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliMTL: no memory for a target of %ld %% of the window, %ld samples", lScale, lSamples);
        return 0;
    }
    SDL_Log("GliMTL: target %lux%lu, %ld samples", (unsigned long)gs_ulWidth, (unsigned long)gs_ulHeight, lSamples);
    return 1;
}

/* the target as the window's size and the options ask, while no frame is open; 0 while the window has no size */
static long fn_bFollowWindow(void)
{
    int iWidth = 0, iHeight = 0;

    if ( gs_hFreeFrames == NULL
         || !SDL_GetWindowSizeInPixels((SDL_Window *)GLI_MTL_g_p_stSDLWindow, &iWidth, &iHeight)
         || iWidth <= 0 || iHeight <= 0 )
    {
        return 0;
    }
    if ( gs_hTarget == nil || (NSUInteger)iWidth != gs_ulWindowWidth || (NSUInteger)iHeight != gs_ulWindowHeight
         || fn_lGetRenderScale() != gs_lScaleAsked || fn_lGetSamples() != gs_lSamplesAsked )
    {
        gs_ulWindowWidth = (NSUInteger)iWidth;
        gs_ulWindowHeight = (NSUInteger)iHeight;
        gs_lScaleAsked = fn_lGetRenderScale();
        gs_lSamplesAsked = fn_lGetSamples();
        /* too much for the card's memory: as the original */
        if ( !fn_bCreateTargets(gs_lScaleAsked, gs_lSamplesAsked) && !fn_bCreateTargets(100, 1) )
        {
            return 0;
        }
        GLI_g_hMTLLayer.drawableSize = CGSizeMake(iWidth, iHeight);
    }
    return 1;
}

/*
 ----------------------------------------------------------------------------------------
  Description : a frame open to be recorded, its target as the window's size and the options
                ask; 0 while the window has no size
 ----------------------------------------------------------------------------------------
 */
long __cdecl GLI_MTL_fn_bBeginFrame(void)
{
    if ( gs_hCommands != nil )
    {
        return 1;
    }
    if ( !fn_bFollowWindow() )
    {
        return 0;
    }
    gs_lFirstSampler = fn_lGetFirstSampler();
    GLI_MTL_fn_vReportHwElements();
    dispatch_semaphore_wait(gs_hFreeFrames, DISPATCH_TIME_FOREVER);
    @autoreleasepool
    {
        gs_hCommands = [[GLI_g_hMTLQueue commandBuffer] retain];
    }
    if ( gs_hCommands == nil )
    {
        dispatch_semaphore_signal(gs_hFreeFrames);
        return 0;
    }
    /* the frame that had these buffers is drawn: they are filled again */
    gs_a_stFrame[gs_lFrame].lChunk = 0;
    gs_a_stFrame[gs_lFrame].ulUsed = 0;
    /* a frame starts black, as a new back buffer */
    gs_lClearWaiting = C_lClearColor | C_lClearDepth;
    gs_stClearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);
    gs_bSamplesWaiting = 0;
    return 1;
}

/* the shaders move the vertices by half a pixel of the window (pixel centres on whole coordinates); at
   another render scale the target's pixels take half a target pixel instead, so its first column and
   row are covered as at the window's size (nothing moves at 1x) */
static float fn_xViewportShift(NSUInteger ulRender, NSUInteger ulWindow)
{
    return 0.5f - 0.5f * (float)ulRender / (float)ulWindow;
}

/* at another render scale the viewport and the screen the shaders divide by are larger by this factor,
   one pixel of the target: the same picture, but its last column and row do not lie on the viewport's
   edge, where some cards (Intel) no longer draw */
static float fn_xViewportRoom(NSUInteger ulRender, NSUInteger ulWindow)
{
    return (ulRender == ulWindow) ? 1.0f : (float)(ulRender + 1) / (float)ulRender;
}

static MTLViewport fn_stTargetViewport(void)
{
    MTLViewport stViewport = { fn_xViewportShift(gs_ulWidth, gs_ulWindowWidth), fn_xViewportShift(gs_ulHeight, gs_ulWindowHeight),
                               (float)gs_ulWidth * fn_xViewportRoom(gs_ulWidth, gs_ulWindowWidth),
                               (float)gs_ulHeight * fn_xViewportRoom(gs_ulHeight, gs_ulWindowHeight), 0.0, 1.0 };

    return stViewport;
}

static MTLScissorRect fn_stWholeTarget(void)
{
    MTLScissorRect stScissor = { 0, 0, gs_ulWidth, gs_ulHeight };

    return stScissor;
}

static void fn_vDrawKeptBars(void);

/* a render pass on the target: with the clears that wait, over what is there otherwise */
static void fn_vOpenRendering(void)
{
    if ( gs_hEncoder != nil )
    {
        return;
    }
    @autoreleasepool
    {
        MTLRenderPassDescriptor *p_stPass = [MTLRenderPassDescriptor renderPassDescriptor];

        p_stPass.colorAttachments[0].texture = (gs_hMulti != nil) ? gs_hMulti : gs_hTarget;
        p_stPass.colorAttachments[0].resolveTexture = (gs_hMulti != nil) ? gs_hTarget : nil;
        p_stPass.colorAttachments[0].loadAction = (gs_lClearWaiting & C_lClearColor) ? MTLLoadActionClear : MTLLoadActionLoad;
        p_stPass.colorAttachments[0].storeAction = MTLStoreActionUnknown;       /* fn_vEndRendering says */
        p_stPass.colorAttachments[0].clearColor = gs_stClearColor;
        p_stPass.depthAttachment.texture = gs_hDepth;
        p_stPass.depthAttachment.loadAction = (gs_lClearWaiting & C_lClearDepth) ? MTLLoadActionClear : MTLLoadActionLoad;
        p_stPass.depthAttachment.storeAction = MTLStoreActionUnknown;
        p_stPass.depthAttachment.clearDepth = 0.0;
        gs_hEncoder = [[gs_hCommands renderCommandEncoderWithDescriptor:p_stPass] retain];
    }
    gs_lClearWaiting = 0;
    gs_bSamplesWaiting = 0;     /* resolved at its end */
    /* an encoder starts with no culling and the whole target as its scissor */
    gs_stBound.bValid = 0;
    gs_stBound.hElementBuffer = nil;
    gs_stBound.hEndBuffer = nil;
    gs_stBound.eCull = MTLCullModeNone;
    gs_stBound.stScissor = fn_stWholeTarget();
    /* the front of the culled draws (GLI_C_lHwCullNegative culls the back), as the Vulkan driver's */
    [gs_hEncoder setFrontFacingWinding:MTLWindingCounterClockwise];
    if ( gs_ulWidth != gs_ulWindowWidth || gs_ulHeight != gs_ulWindowHeight )
    {
        [gs_hEncoder setViewport:fn_stTargetViewport()];
    }
    fn_vDrawKeptBars();
}

/*
 ----------------------------------------------------------------------------------------
  Description : clear of the whole target (Direct3D 6: viewport Clear2 on the client
                rect). The colour comes as 0x00BBGGRR; Z clears to 0 (GEQUAL test).
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_MTL_fn_vClearBuffers(long bZBuffer, long bColor, unsigned long ulColor)
{
    if ( !bZBuffer && !bColor )
    {
        return;
    }
    @autoreleasepool
    {
        if ( !GLI_MTL_fn_bBeginFrame() )
        {
            return;
        }
        fn_vEndRendering(0);
        if ( bColor )
        {
            gs_stClearColor = MTLClearColorMake((double)(ulColor & 0xff) / 255.0, (double)((ulColor >> 8) & 0xff) / 255.0,
                                                (double)((ulColor >> 16) & 0xff) / 255.0, 1.0);
            gs_lClearWaiting |= C_lClearColor;
            gs_stBars.ulCount = 0;
        }
        if ( bZBuffer )
        {
            gs_lClearWaiting |= C_lClearDepth;
        }
    }
}

/* a picture fitted to another image's size, with the linear filter: the target to the drawable; no encoder is open */
void __cdecl GLI_MTL_fn_vFitPicture(id<MTLTexture> hPicture, id<MTLTexture> hInto)
{
    MTLRenderPassDescriptor *p_stPass = [MTLRenderPassDescriptor renderPassDescriptor];
    id<MTLRenderCommandEncoder> hEncoder;

    p_stPass.colorAttachments[0].texture = hInto;
    p_stPass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    p_stPass.colorAttachments[0].storeAction = MTLStoreActionStore;
    hEncoder = [gs_hCommands renderCommandEncoderWithDescriptor:p_stPass];
    [hEncoder setRenderPipelineState:gs_hScalePipeline];
    [hEncoder setFragmentTexture:hPicture atIndex:0];
    [hEncoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [hEncoder endEncoding];
}

/* The frame's picture for the regression harness (GLI/Specif/GLI_Drivers.h): the image shown copied
   into a buffer behind the drawing, handed over once the frame is drawn; nil: none is wanted */
static id<MTLBuffer> fn_hRecordPicture(id<MTLTexture> hShown)
{
    NSUInteger ulWidth = hShown.width, ulHeight = hShown.height;
    id<MTLBuffer> hPicture;

    if ( GLI_g_p_fn_bPictureWanted == NULL || !GLI_g_p_fn_bPictureWanted() )
    {
        return nil;
    }
    hPicture = [GLI_g_hMTLDevice newBufferWithLength:ulWidth * ulHeight * 4 options:MTLResourceStorageModeShared];
    if ( hPicture != nil )
    {
        id<MTLBlitCommandEncoder> hBlit = [gs_hCommands blitCommandEncoder];

        [hBlit copyFromTexture:hShown sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                    sourceSize:MTLSizeMake(ulWidth, ulHeight, 1) toBuffer:hPicture destinationOffset:0
        destinationBytesPerRow:ulWidth * 4 destinationBytesPerImage:ulWidth * ulHeight * 4];
        [hBlit endEncoding];
    }
    return hPicture;
}

void __cdecl GLI_MTL_fn_vPresentFrame(long bSynchro, long bLowLatency)
{
    @autoreleasepool
    {
        id<CAMetalDrawable> hDrawable;
        id<MTLTexture> hShown;
        id<MTLBuffer> hPicture;

        GLI_g_bMTLWithheld = 0;
        if ( !GLI_MTL_fn_bBeginFrame() )
        {
            return;
        }
        if ( (gs_lClearWaiting & C_lClearColor) || gs_bSamplesWaiting || gs_stBars.ulCount != 0 )
        {
            fn_vOpenRendering();        /* nothing drawn: the clear alone (of the depth: not seen any more), the bars, or the samples to be resolved */
        }
        fn_vEndRendering(1);

        if ( GLI_g_hMTLLayer.displaySyncEnabled != (bSynchro != 0) )
        {
            GLI_g_hMTLLayer.displaySyncEnabled = (bSynchro != 0);
        }
        hShown = gs_hTarget;
        /* none: the window is not to be seen (it waited a second for one) */
        hDrawable = [GLI_g_hMTLLayer nextDrawable];
        if ( hDrawable != nil && (gs_ulWidth != gs_ulWindowWidth || gs_ulHeight != gs_ulWindowHeight) )
        {
            GLI_MTL_fn_vFitPicture(gs_hTarget, hDrawable.texture);
            hShown = hDrawable.texture;
        }
        else if ( hDrawable != nil && hDrawable.texture.width == gs_ulWidth && hDrawable.texture.height == gs_ulHeight )
        {
            id<MTLBlitCommandEncoder> hBlit = [gs_hCommands blitCommandEncoder];

            [hBlit copyFromTexture:gs_hTarget sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                        sourceSize:MTLSizeMake(gs_ulWidth, gs_ulHeight, 1) toTexture:hDrawable.texture
                  destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
            [hBlit endEncoding];
            hShown = hDrawable.texture;
        }
        hPicture = fn_hRecordPicture(hShown);
        if ( hDrawable != nil )
        {
            [gs_hCommands presentDrawable:hDrawable];
        }
        fn_vCommit();
        if ( hPicture != nil || bLowLatency )
        {
            [gs_hCommands waitUntilCompleted];
        }
        if ( hPicture != nil )
        {
            GLI_g_p_fn_vTakePicture((const unsigned char *)hPicture.contents, (long)hShown.width * 4, (long)hShown.width, (long)hShown.height);
            [hPicture release];
        }
        [gs_hCommands release];
        gs_hCommands = nil;
        gs_lFrame = (gs_lFrame + 1) % C_lMTLNbFrames;
    }
#if defined(USE_PROFILER)
    PRF_fn_vSetIndependantVariableName(0, "MTL draws");
    PRF_fn_vSetIndependantVariableName(1, "MTL vertices");
    PRF_fn_vSetIndependantVariable(0, gs_lNbDraws);
    PRF_fn_vSetIndependantVariable(1, gs_lNbVertices);
    gs_lNbDraws = 0;
    gs_lNbVertices = 0;
#endif /* USE_PROFILER */
}

/*
 ----------------------------------------------------------------------------------------
  Description : the states a new Direct3D 6 device starts with, then the ones the driver
                sets on it after creating it (GLI_MTL_CreateOrResetDevice of that driver)
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_MTL_fn_vResetRenderStates(void)
{
    memset(gs_a_ulRenderState, 0, sizeof(gs_a_ulRenderState));
    memset(gs_a_ulStageState, 0, sizeof(gs_a_ulStageState));
    gs_a_ulRenderState[GLI_D3DRS_ZWRITEENABLE] = 1;
    gs_a_ulRenderState[GLI_D3DRS_SRCBLEND] = GLI_D3DBLEND_ONE;
    gs_a_ulRenderState[GLI_D3DRS_DESTBLEND] = 1;            /* D3DBLEND_ZERO */
    gs_a_ulRenderState[GLI_D3DRS_ZENABLE] = 1;
    gs_a_ulRenderState[GLI_D3DRS_ZFUNC] = GLI_D3DCMP_GREATEREQUAL;
    gs_a_ulRenderState[GLI_D3DRS_DITHERENABLE] = 1;
    gs_a_ulRenderState[GLI_D3DRS_SPECULARENABLE] = 0;
    gs_a_ulRenderState[GLI_D3DRS_TEXTUREPERSPECTIVE] = 1;
    gs_a_ulRenderState[GLI_D3DRS_CULLMODE] = GLI_D3DCULL_NONE;
    gs_a_ulStageState[GLI_D3DTSS_COLORARG1] = GLI_D3DTA_TEXTURE;
    gs_a_ulStageState[GLI_D3DTSS_COLORARG2] = GLI_D3DTA_DIFFUSE;
    gs_a_ulStageState[GLI_D3DTSS_COLOROP] = GLI_D3DTOP_MODULATE;
    gs_a_ulStageState[GLI_D3DTSS_ALPHAARG1] = GLI_D3DTA_TEXTURE;
    gs_a_ulStageState[GLI_D3DTSS_ALPHAARG2] = GLI_D3DTA_DIFFUSE;
    gs_a_ulStageState[GLI_D3DTSS_ALPHAOP] = 2;              /* D3DTOP_SELECTARG1 */
    gs_a_ulStageState[GLI_D3DTSS_ADDRESSU] = GLI_D3DTADDRESS_WRAP;
    gs_a_ulStageState[GLI_D3DTSS_ADDRESSV] = GLI_D3DTADDRESS_WRAP;
    gs_a_ulRenderState[GLI_D3DRS_ALPHATESTENABLE] = 0;
    gs_a_ulRenderState[GLI_D3DRS_ALPHAFUNC] = GLI_D3DCMP_GREATEREQUAL;
    gs_a_ulRenderState[GLI_D3DRS_ALPHAREF] = 0xc0;
    gs_p_stTexture = NULL;
    gs_bStatesChanged = 1;
}

void __cdecl GLI_MTL_fn_vSetViewport(long lScreenWidth, long lScreenHeight)
{
    gs_xScreenWidth = (float)(lScreenWidth > 0 ? lScreenWidth : 1);
    gs_xScreenHeight = (float)(lScreenHeight > 0 ? lScreenHeight : 1);
    gs_bStatesChanged = 1;
}

/*
 ----------------------------------------------------------------------------------------
  Description : the four device calls of the shared files (GLI_DRV_M_*)
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_MTL_fn_vSetRenderState(DWORD ulState, DWORD ulValue)
{
    if ( ulState < C_lNbRenderStates )
    {
        if ( gs_a_ulRenderState[ulState] != ulValue )
        {
            gs_bStatesChanged = 1;
        }
        gs_a_ulRenderState[ulState] = ulValue;
    }
}

void __cdecl GLI_MTL_fn_vSetTextureStageState(DWORD ulStage, DWORD ulType, DWORD ulValue)
{
    if ( ulStage == 0 && ulType < C_lNbStageStates )
    {
        if ( gs_a_ulStageState[ulType] != ulValue )
        {
            gs_bStatesChanged = 1;
        }
        gs_a_ulStageState[ulType] = ulValue;
    }
}

void __cdecl GLI_MTL_fn_vSetTexture(DWORD ulStage, void *p_vTexture)
{
    if ( ulStage == 0 )
    {
        if ( gs_p_stTexture != (GLI_tdstMTLTexture *)p_vTexture )
        {
            gs_bStatesChanged = 1;
        }
        gs_p_stTexture = (GLI_tdstMTLTexture *)p_vTexture;
    }
}

/* bytes in the open frame's buffers, aligned on a vertex (so that lists that follow one another can
   be drawn as one); NULL when no memory can be had */
unsigned char *__cdecl GLI_MTL_fn_p_ucAllocFrameBytes(NSUInteger ulBytes, id<MTLBuffer> *p_hBuffer, NSUInteger *p_ulOffset)
{
    GLI_tdstMTLFrame *p_stFrame = &gs_a_stFrame[gs_lFrame];
    id<MTLBuffer> hBuffer = p_stFrame->a_hChunk[p_stFrame->lChunk];
    NSUInteger ulOffset = (p_stFrame->ulUsed + C_ulVertexSize - 1) / C_ulVertexSize * C_ulVertexSize;

    if ( hBuffer == nil || ulOffset + ulBytes > hBuffer.length )
    {
        if ( hBuffer != nil && p_stFrame->ulUsed != 0 )
        {
            if ( p_stFrame->lChunk + 1 >= C_lNbChunks )
            {
                return NULL;
            }
            p_stFrame->lChunk++;
            hBuffer = p_stFrame->a_hChunk[p_stFrame->lChunk];
        }
        if ( hBuffer == nil || hBuffer.length < ulBytes )
        {
            [hBuffer release];
            hBuffer = [GLI_g_hMTLDevice newBufferWithLength:(ulBytes > C_ulChunkSize ? ulBytes : C_ulChunkSize)
                                                    options:MTLResourceStorageModeShared];
            p_stFrame->a_hChunk[p_stFrame->lChunk] = hBuffer;
            if ( hBuffer == nil )
            {
                p_stFrame->ulUsed = 0;
                return NULL;
            }
        }
        ulOffset = 0;
    }
    p_stFrame->ulUsed = ulOffset + ulBytes;
    *p_hBuffer = hBuffer;
    *p_ulOffset = ulOffset;
    return (unsigned char *)hBuffer.contents + ulOffset;
}

static MTLBlendFactor fn_eBlendFactor(unsigned long ulD3DBlend)
{
    switch ( ulD3DBlend )
    {
    case 1:  return MTLBlendFactorZero;
    case 2:  return MTLBlendFactorOne;
    case 3:  return MTLBlendFactorSourceColor;
    case 4:  return MTLBlendFactorOneMinusSourceColor;
    case 5:  return MTLBlendFactorSourceAlpha;
    case 6:  return MTLBlendFactorOneMinusSourceAlpha;
    case 7:  return MTLBlendFactorDestinationAlpha;
    case 8:  return MTLBlendFactorOneMinusDestinationAlpha;
    case 9:  return MTLBlendFactorDestinationColor;
    case 10: return MTLBlendFactorOneMinusDestinationColor;
    default: return MTLBlendFactorOne;
    }
}

/* the pipeline of a key, made on first use; nil when it cannot be */
static id<MTLRenderPipelineState> fn_hGetPipeline(unsigned long ulKey)
{
    if ( gs_a_hPipeline[ulKey] == nil )
    {
        @autoreleasepool
        {
            MTLRenderPipelineDescriptor *p_stPipeline = [[[MTLRenderPipelineDescriptor alloc] init] autorelease];
            MTLVertexDescriptor *p_stVertex = [MTLVertexDescriptor vertexDescriptor];
            MTLRenderPipelineColorAttachmentDescriptor *p_stColor = p_stPipeline.colorAttachments[0];
            static const MTLVertexFormat a_eFormat[4] = { MTLVertexFormatFloat4, MTLVertexFormatUChar4Normalized,
                                                          MTLVertexFormatUChar4Normalized, MTLVertexFormatFloat2 };
            static const size_t a_ulOffset[4] = { offsetof(GLI_tdstTLVertex, sx), offsetof(GLI_tdstTLVertex, color),
                                                  offsetof(GLI_tdstTLVertex, specular), offsetof(GLI_tdstTLVertex, tu) };
            NSError *p_stError = nil;
            NSUInteger i;

            for ( i = 0 ; i < 4 ; i++ )
            {
                p_stVertex.attributes[i].format = a_eFormat[i];
                p_stVertex.attributes[i].offset = a_ulOffset[i];
                p_stVertex.attributes[i].bufferIndex = C_ulVertexIndex;
            }
            p_stVertex.layouts[C_ulVertexIndex].stride = C_ulVertexSize;
            p_stPipeline.vertexFunction = gs_hVertexShader;
            if ( ulKey & C_ulKeyHw )
            {
                /* a resident element's vertex (GLI_C_ulHwVertexBytes): position, normal, UV, tangent, point; then
                   the point and normal of a morph's end element (the start's for any other draw) */
                static const MTLVertexFormat a_eHwFormat[7] = { MTLVertexFormatFloat3, MTLVertexFormatFloat3, MTLVertexFormatFloat2,
                                                                MTLVertexFormatFloat4, MTLVertexFormatUInt, MTLVertexFormatFloat3, MTLVertexFormatFloat3 };
                static const NSUInteger a_ulHwOffset[7] = { 0, 12, 24, 32, 48, 0, 12 };

                for ( i = 0 ; i < 7 ; i++ )
                {
                    p_stVertex.attributes[i].format = a_eHwFormat[i];
                    p_stVertex.attributes[i].offset = a_ulHwOffset[i];
                    p_stVertex.attributes[i].bufferIndex = i < 5 ? C_ulVertexIndex : C_ulEndVertexIndex;
                }
                p_stVertex.layouts[C_ulVertexIndex].stride = GLI_C_ulHwVertexBytes;
                p_stVertex.layouts[C_ulEndVertexIndex].stride = GLI_C_ulHwVertexBytes;
                p_stPipeline.vertexFunction = gs_hHwVertexShader;
            }
            p_stPipeline.vertexDescriptor = p_stVertex;
            p_stPipeline.fragmentFunction = gs_hFragmentShader;
            p_stPipeline.depthAttachmentPixelFormat = MTLPixelFormatDepth16Unorm;
            p_stPipeline.rasterSampleCount = (NSUInteger)gs_lSamples;
            /* the target's alpha is not shown and keeps its clear value 1 (as a GL default framebuffer
               without alpha reads 1): colour channels only */
            p_stColor.pixelFormat = MTLPixelFormatBGRA8Unorm;
            p_stColor.writeMask = MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue;
            if ( ulKey & C_ulKeyBlend )
            {
                p_stColor.blendingEnabled = YES;
                p_stColor.sourceRGBBlendFactor = fn_eBlendFactor((ulKey >> 4) & 0xf);
                p_stColor.destinationRGBBlendFactor = fn_eBlendFactor(ulKey & 0xf);
                p_stColor.sourceAlphaBlendFactor = p_stColor.sourceRGBBlendFactor;
                p_stColor.destinationAlphaBlendFactor = p_stColor.destinationRGBBlendFactor;
            }
            gs_a_hPipeline[ulKey] = [GLI_g_hMTLDevice newRenderPipelineStateWithDescriptor:p_stPipeline error:&p_stError];
            if ( gs_a_hPipeline[ulKey] == nil )
            {
                SDL_LogError(SDL_LOG_CATEGORY_RENDER, "GliMTL: pipeline %03lx failed: %s", ulKey, [p_stError.localizedDescription UTF8String]);
            }
        }
    }
    return gs_a_hPipeline[ulKey];
}

/* D3DCMP_NEVER (1) .. D3DCMP_ALWAYS (8) are MTLCompareFunctionNever .. Always in the same order */
static id<MTLDepthStencilState> fn_hGetDepthState(long bTest, long bWrite, DWORD ulD3DCmp)
{
    MTLCompareFunction eCompare = (ulD3DCmp < 1 || ulD3DCmp > 8) ? MTLCompareFunctionAlways
                                                                 : (MTLCompareFunction)(MTLCompareFunctionNever + (ulD3DCmp - 1));

    if ( !bTest )
    {
        /* without the test nothing is written either */
        eCompare = MTLCompareFunctionAlways;
        bWrite = 0;
    }
    bWrite = bWrite != 0;
    if ( gs_a_hDepthState[bWrite][eCompare] == nil )
    {
        MTLDepthStencilDescriptor *p_stDepth = [[MTLDepthStencilDescriptor alloc] init];

        p_stDepth.depthCompareFunction = eCompare;
        p_stDepth.depthWriteEnabled = bWrite != 0;
        gs_a_hDepthState[bWrite][eCompare] = [GLI_g_hMTLDevice newDepthStencilStateWithDescriptor:p_stDepth];
        [p_stDepth release];
    }
    return gs_a_hDepthState[bWrite][eCompare];
}

static void fn_vSetCull(MTLCullMode eCull)
{
    if ( gs_stBound.eCull != eCull )
    {
        [gs_hEncoder setCullMode:eCull];
        gs_stBound.eCull = eCull;
    }
}

static void fn_vSetScissor(MTLScissorRect stScissor)
{
    if ( memcmp(&gs_stBound.stScissor, &stScissor, sizeof(stScissor)) != 0 )
    {
        [gs_hEncoder setScissorRect:stScissor];
        gs_stBound.stScissor = stScissor;
    }
}

/* what a draw binds, each part recorded only when it differs from what is bound; hVertexBuffer nil: the
   caller's (an element's); 0: it cannot be drawn */
static long fn_bBind(unsigned long ulPipeline, id<MTLDepthStencilState> hDepthState, id<MTLTexture> hTexture,
                     id<MTLSamplerState> hSampler, id<MTLBuffer> hVertexBuffer, const GLI_tdstMTLPush *p_stPush)
{
    long bValid = gs_stBound.bValid;
    /* the two vertex shaders have their constants in different places */
    long bPushMoves = !bValid || ((gs_stBound.ulPipeline ^ ulPipeline) & C_ulKeyHw) != 0;

    if ( !(ulPipeline & C_ulKeyHw) )
    {
        fn_vSetCull(MTLCullModeNone);
        fn_vSetScissor(fn_stWholeTarget());     /* the PC branch's vertices come clipped */
    }
    if ( !bValid || gs_stBound.ulPipeline != ulPipeline )
    {
        id<MTLRenderPipelineState> hPipeline = fn_hGetPipeline(ulPipeline);

        if ( hPipeline == nil )
        {
            return 0;
        }
        [gs_hEncoder setRenderPipelineState:hPipeline];
        gs_stBound.ulPipeline = ulPipeline;
    }
    if ( !bValid || gs_stBound.hDepthState != hDepthState )
    {
        [gs_hEncoder setDepthStencilState:hDepthState];
        gs_stBound.hDepthState = hDepthState;
    }
    if ( !bValid || gs_stBound.hTexture != hTexture )
    {
        [gs_hEncoder setFragmentTexture:hTexture atIndex:0];
        gs_stBound.hTexture = hTexture;
    }
    if ( !bValid || gs_stBound.hSampler != hSampler )
    {
        [gs_hEncoder setFragmentSamplerState:hSampler atIndex:0];
        gs_stBound.hSampler = hSampler;
    }
    if ( !bValid || gs_stBound.hVertexBuffer != hVertexBuffer )
    {
        if ( hVertexBuffer != nil )
        {
            [gs_hEncoder setVertexBuffer:hVertexBuffer offset:0 atIndex:C_ulVertexIndex];
            gs_stBound.hElementBuffer = nil;
        }
        gs_stBound.hVertexBuffer = hVertexBuffer;
    }
    if ( bPushMoves || memcmp(&gs_stBound.stPush, p_stPush, sizeof(*p_stPush)) != 0 )
    {
        [gs_hEncoder setVertexBytes:p_stPush length:sizeof(*p_stPush) atIndex:(ulPipeline & C_ulKeyHw) ? C_ulHwPushIndex : C_ulPushIndex];
        [gs_hEncoder setFragmentBytes:p_stPush length:sizeof(*p_stPush) atIndex:C_ulPushIndex];
        gs_stBound.stPush = *p_stPush;
    }
    gs_stBound.bValid = 1;
    return 1;
}

/* the device states bound for a draw (as the Vulkan driver applies them) */
static long fn_bApplyStates(unsigned long ulKey, id<MTLBuffer> hVertexBuffer)
{
    GLI_tdstMTLPush stPush;
    unsigned long ulPipeline = ulKey;
    DWORD ulFog = gs_a_ulRenderState[GLI_D3DRS_FOGCOLOR];
    GLI_tdstMTLTexture *p_stTexture = &gs_stWhite;
    long lAddress = 0;

    if ( gs_a_ulRenderState[GLI_D3DRS_ALPHABLENDENABLE] )
    {
        ulPipeline |= C_ulKeyBlend | ((gs_a_ulRenderState[GLI_D3DRS_SRCBLEND] & 0xf) << 4)
                   | (gs_a_ulRenderState[GLI_D3DRS_DESTBLEND] & 0xf);
    }
    memset(&stPush, 0, sizeof(stPush));
    stPush.a_xFogColor[0] = (float)((ulFog >> 16) & 0xff) / 255.0f;
    stPush.a_xFogColor[1] = (float)((ulFog >> 8) & 0xff) / 255.0f;
    stPush.a_xFogColor[2] = (float)(ulFog & 0xff) / 255.0f;
    stPush.a_xFogColor[3] = 1.0f;
    stPush.xScreenWidth = gs_xScreenWidth * fn_xViewportRoom(gs_ulWidth, gs_ulWindowWidth);
    stPush.xScreenHeight = gs_xScreenHeight * fn_xViewportRoom(gs_ulHeight, gs_ulWindowHeight);
    stPush.xAlphaRef = (float)(gs_a_ulRenderState[GLI_D3DRS_ALPHAREF] & 0xff) / 255.0f;
    stPush.iAlphaTest = gs_a_ulRenderState[GLI_D3DRS_ALPHATESTENABLE] != 0 &&
                        gs_a_ulRenderState[GLI_D3DRS_ALPHAFUNC] == GLI_D3DCMP_GREATEREQUAL;
    stPush.iColorOp = (int)gs_a_ulStageState[GLI_D3DTSS_COLOROP];
    stPush.iAlphaOp = (int)gs_a_ulStageState[GLI_D3DTSS_ALPHAOP];
    stPush.iFog = gs_a_ulRenderState[GLI_D3DRS_FOGENABLE] != 0;
    if ( gs_p_stTexture != NULL )
    {
        p_stTexture = gs_p_stTexture;
        lAddress = ((gs_a_ulStageState[GLI_D3DTSS_ADDRESSU] == GLI_D3DTADDRESS_CLAMP) ? 2 : 0)
                 | ((gs_a_ulStageState[GLI_D3DTSS_ADDRESSV] == GLI_D3DTADDRESS_CLAMP) ? 1 : 0);
        stPush.iHasTexture = 1;
        stPush.iAlphaFormat = p_stTexture->bAlphaFormat != 0;
        stPush.iColorKey = gs_a_ulRenderState[GLI_D3DRS_COLORKEYENABLE] != 0;
    }
    return fn_bBind(ulPipeline, fn_hGetDepthState((long)gs_a_ulRenderState[GLI_D3DRS_ZENABLE], (long)gs_a_ulRenderState[GLI_D3DRS_ZWRITEENABLE],
                                                  gs_a_ulRenderState[GLI_D3DRS_ZFUNC]),
                    p_stTexture->hTexture, gs_a_hSampler[gs_lFirstSampler + lAddress], hVertexBuffer, &stPush);
}

void __cdecl GLI_MTL_fn_vDrawPrimitive(DWORD ulType, DWORD ulVertexType, void *p_vVertices, DWORD ulCount, DWORD ulFlags)
{
    NSUInteger ulBytes = (NSUInteger)ulCount * C_ulVertexSize;
    NSUInteger ulOffset;
    id<MTLBuffer> hBuffer;
    unsigned char *p_ucData;

    (void)ulVertexType;     /* always D3DFVF_TLVERTEX */
    (void)ulFlags;          /* clip / light flags: the vertices are transformed and lit */

    if ( ulCount == 0 || GLI_g_bMTLWithheld || !GLI_MTL_fn_bBeginFrame() )
    {
        return;
    }
    if ( gs_bKeepingBars && gs_hEncoder == nil && ulType == GLI_D3DPT_TRIANGLELIST && ulCount <= GLI_BLACK_POLYGON_MAX_VERTICES )
    {
        memcpy(gs_stBars.a_stVertex, p_vVertices, ulBytes);
        memcpy(gs_stBars.a_ulRenderState, gs_a_ulRenderState, sizeof(gs_a_ulRenderState));
        memcpy(gs_stBars.a_ulStageState, gs_a_ulStageState, sizeof(gs_a_ulStageState));
        gs_stBars.p_stTexture = gs_p_stTexture;
        gs_stBars.ulCount = ulCount;
        return;
    }
    p_ucData = GLI_MTL_fn_p_ucAllocFrameBytes(ulBytes, &hBuffer, &ulOffset);
    if ( p_ucData == NULL )
    {
        return;
    }
    memcpy(p_ucData, p_vVertices, ulBytes);
    /* the same states and type, the vertices right after the draw's: it is extended */
    if ( gs_stDraw.bOpen && !gs_bStatesChanged && gs_stDraw.ulType == ulType
         && gs_stDraw.hBuffer == hBuffer && gs_stDraw.ulEnd == ulOffset )
    {
        gs_stDraw.ulCount += ulCount;
        gs_stDraw.ulEnd += ulBytes;
        return;
    }
    fn_vCloseDraw();
    fn_vOpenRendering();
    if ( !fn_bApplyStates(0, hBuffer) )
    {
        return;
    }
    gs_stDraw.bOpen = 1;
    gs_stDraw.ulType = ulType;
    gs_stDraw.hBuffer = hBuffer;
    gs_stDraw.ulFirst = ulOffset / C_ulVertexSize;
    gs_stDraw.ulCount = ulCount;
    gs_stDraw.ulEnd = ulOffset + ulBytes;
    gs_bStatesChanged = 0;
}

void __cdecl GLI_MTL_fn_vKeepBars(void (*p_fn_vDraw)(void))
{
    gs_bKeepingBars = 1;
    p_fn_vDraw();
    gs_bKeepingBars = 0;
}

static void fn_vDrawKeptBars(void)
{
    DWORD a_ulRenderState[C_lNbRenderStates], a_ulStageState[C_lNbStageStates];
    GLI_tdstMTLTexture *p_stTexture = gs_p_stTexture;
    DWORD ulCount = gs_stBars.ulCount;
    long bWithheld = GLI_g_bMTLWithheld;

    if ( ulCount == 0 )
    {
        return;
    }
    gs_stBars.ulCount = 0;
    memcpy(a_ulRenderState, gs_a_ulRenderState, sizeof(a_ulRenderState));
    memcpy(a_ulStageState, gs_a_ulStageState, sizeof(a_ulStageState));
    memcpy(gs_a_ulRenderState, gs_stBars.a_ulRenderState, sizeof(a_ulRenderState));
    memcpy(gs_a_ulStageState, gs_stBars.a_ulStageState, sizeof(a_ulStageState));
    gs_p_stTexture = gs_stBars.p_stTexture;
    GLI_g_bMTLWithheld = 0;
    gs_bStatesChanged = 1;
    GLI_MTL_fn_vDrawPrimitive(GLI_D3DPT_TRIANGLELIST, GLI_D3DFVF_TLVERTEX, gs_stBars.a_stVertex, ulCount, 0);
    fn_vCloseDraw();
    memcpy(gs_a_ulRenderState, a_ulRenderState, sizeof(a_ulRenderState));
    memcpy(gs_a_ulStageState, a_ulStageState, sizeof(a_ulStageState));
    gs_p_stTexture = p_stTexture;
    GLI_g_bMTLWithheld = bWithheld;
    gs_bStatesChanged = 1;
}

/* the clip window: the PC branch clips the triangles to its edges, which the vertex shaders and the
   viewport put at (edge + 0.5) * scale + the viewport's shift on the target; the pixels drawn of the clipped triangle are those whose centre
   lies on or right of (below) the first edge and left of (above) the second; 0: none */
static long fn_bGetClipRect(const float *a4_xClipWindow, MTLScissorRect *p_stRect)
{
    float xScaleX = (float)gs_ulWidth / gs_xScreenWidth;
    float xScaleY = (float)gs_ulHeight / gs_xScreenHeight;
    float xShiftX = fn_xViewportShift(gs_ulWidth, gs_ulWindowWidth);
    float xShiftY = fn_xViewportShift(gs_ulHeight, gs_ulWindowHeight);
    long lLeft = (long)SDL_ceilf((a4_xClipWindow[0] + 0.5f) * xScaleX + xShiftX - 0.5f);
    long lRight = (long)SDL_ceilf((a4_xClipWindow[1] + 0.5f) * xScaleX + xShiftX - 0.5f);
    long lTop = (long)SDL_ceilf((a4_xClipWindow[2] + 0.5f) * xScaleY + xShiftY - 0.5f);
    long lBottom = (long)SDL_ceilf((a4_xClipWindow[3] + 0.5f) * xScaleY + xShiftY - 0.5f);

    if ( lLeft < 0 ) lLeft = 0;
    if ( lTop < 0 ) lTop = 0;
    if ( lRight > (long)gs_ulWidth ) lRight = (long)gs_ulWidth;
    if ( lBottom > (long)gs_ulHeight ) lBottom = (long)gs_ulHeight;
    if ( lRight <= lLeft || lBottom <= lTop )
    {
        return 0;
    }
    p_stRect->x = (NSUInteger)lLeft;
    p_stRect->y = (NSUInteger)lTop;
    p_stRect->width = (NSUInteger)(lRight - lLeft);
    p_stRect->height = (NSUInteger)(lBottom - lTop);
    return 1;
}

/* a resident element's draw (mtl_hw.m), in the frame's order among the PC branch's */
long __cdecl GLI_MTL_fn_bDrawHwElement(const GLI_tdstMTLElement *p_stElement, const GLI_tdstMTLElement *p_stEnd,
                                       id<MTLBuffer> hData, NSUInteger ulDataOffset, long lCull, const float *a4_xClipWindow)
{
    MTLScissorRect stScissor;

    if ( !fn_bGetClipRect(a4_xClipWindow, &stScissor) )
    {
        return 1;
    }
    fn_vCloseDraw();
    fn_vOpenRendering();
    if ( !fn_bApplyStates(C_ulKeyHw, nil) )
    {
        return 0;
    }
    fn_vSetCull(lCull == GLI_C_lHwCullNegative ? MTLCullModeBack : lCull == GLI_C_lHwCullPositive ? MTLCullModeFront : MTLCullModeNone);
    fn_vSetScissor(stScissor);
    [gs_hEncoder setVertexBuffer:hData offset:ulDataOffset atIndex:C_ulHwDataIndex];
    if ( gs_stBound.hElementBuffer != p_stElement->hBuffer || gs_stBound.ulElementOffset != p_stElement->ulVertexOffset )
    {
        [gs_hEncoder setVertexBuffer:p_stElement->hBuffer offset:p_stElement->ulVertexOffset atIndex:C_ulVertexIndex];
        gs_stBound.hElementBuffer = p_stElement->hBuffer;
        gs_stBound.ulElementOffset = p_stElement->ulVertexOffset;
    }
    if ( gs_stBound.hEndBuffer != p_stEnd->hBuffer || gs_stBound.ulEndOffset != p_stEnd->ulVertexOffset )
    {
        [gs_hEncoder setVertexBuffer:p_stEnd->hBuffer offset:p_stEnd->ulVertexOffset atIndex:C_ulEndVertexIndex];
        gs_stBound.hEndBuffer = p_stEnd->hBuffer;
        gs_stBound.ulEndOffset = p_stEnd->ulVertexOffset;
    }
    [gs_hEncoder drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:p_stElement->ulNbIndices indexType:MTLIndexTypeUInt16
                           indexBuffer:p_stElement->hBuffer indexBufferOffset:p_stElement->ulIndexOffset];
    /* the next list is bound as a new draw */
    gs_bStatesChanged = 1;
#if defined(USE_PROFILER)
    gs_lNbDraws++;
    gs_lNbVertices += (long)p_stElement->ulNbIndices;
#endif /* USE_PROFILER */
    return 1;
}

/* the modern renderer (GliModern/) draws the world instead of the engine's draws */
void __cdecl GLI_MTL_fn_vWithholdDraws(long bWithhold)
{
    GLI_g_bMTLWithheld = bWithhold;
}

id<MTLSamplerState> __cdecl GLI_fn_hGetMTLSampler(long lSampler)
{
    return gs_a_hSampler[lSampler];
}

static void fn_vFillHandOver(GLI_tdstMTLHandOver *p_stFrame)
{
    p_stFrame->ulWidth = gs_ulWidth;
    p_stFrame->ulHeight = gs_ulHeight;
    p_stFrame->lWorldScale = fn_lGetWorldScale();
    p_stFrame->eColorFormat = MTLPixelFormatBGRA8Unorm;
    p_stFrame->lSamples = gs_lSamples;
}

/* the frame that comes, before a level's first: 0, not known yet (the window has no size, or a frame is open) */
long __cdecl GLI_MTL_fn_bGetTarget(GLI_tdstMTLHandOver *p_stFrame)
{
    if ( gs_hCommands != nil || !fn_bFollowWindow() )
    {
        return 0;
    }
    memset(p_stFrame, 0, sizeof(*p_stFrame));
    fn_vFillHandOver(p_stFrame);
    p_stFrame->bClear = 1;
    return 1;
}

void __cdecl GLI_MTL_fn_vHandOver(const float *a4_xClipWindow, long (*p_fn_bDraw)(const GLI_tdstMTLHandOver *p_stFrame))
{
    GLI_tdstMTLHandOver stFrame;

    if ( !GLI_MTL_fn_bBeginFrame() || !fn_bGetClipRect(a4_xClipWindow, &stFrame.stClipWindow) )
    {
        return;
    }
    fn_vEndRendering(0);
    fn_vFillHandOver(&stFrame);
    stFrame.hCommands = gs_hCommands;
    stFrame.stViewport = fn_stTargetViewport();
    stFrame.xScreenWidth = gs_xScreenWidth * fn_xViewportRoom(gs_ulWidth, gs_ulWindowWidth);
    stFrame.xScreenHeight = gs_xScreenHeight * fn_xViewportRoom(gs_ulHeight, gs_ulWindowHeight);
    stFrame.hTarget = gs_hTarget;
    stFrame.hColor = (gs_hMulti != nil) ? gs_hMulti : gs_hTarget;
    stFrame.lFrame = gs_lFrame;
    stFrame.lFirstSampler = gs_lFirstSampler;
    stFrame.bClear = (gs_lClearWaiting & C_lClearColor) != 0;
    stFrame.stClearColor = gs_stClearColor;
    @autoreleasepool
    {
        if ( p_fn_bDraw(&stFrame) )
        {
            gs_lClearWaiting &= ~C_lClearColor;
            gs_bSamplesWaiting = gs_hMulti != nil;
        }
    }
    gs_bStatesChanged = 1;
}

/* everything recorded so far, to the card and drawn; an open frame stays open */
void __cdecl GLI_MTL_fn_vFinishRecordedWork(void)
{
    long i;

    if ( gs_hFreeFrames == NULL )
    {
        return;
    }
    if ( gs_hCommands != nil )
    {
        fn_vEndRendering(0);
        @autoreleasepool
        {
            [gs_hCommands commit];
            [gs_hCommands waitUntilCompleted];      /* and the frames before it: one queue */
            [gs_hCommands release];
            gs_hCommands = [[GLI_g_hMTLQueue commandBuffer] retain];
        }
        return;
    }
    for ( i = 0 ; i < C_lMTLNbFrames ; i++ )
    {
        dispatch_semaphore_wait(gs_hFreeFrames, DISPATCH_TIME_FOREVER);
    }
    for ( i = 0 ; i < C_lMTLNbFrames ; i++ )
    {
        dispatch_semaphore_signal(gs_hFreeFrames);
    }
}

/* rows of the bitmap texture, copied in the frame's order (the rest of the texture is kept) */
static long fn_bCopyBitmapRows(const unsigned int *p_ulRows, long lWidth, long lFirstRow, long lNbRows)
{
    NSUInteger ulBytes = (NSUInteger)lWidth * (NSUInteger)lNbRows * 4;
    NSUInteger ulOffset;
    id<MTLBuffer> hBuffer;
    unsigned char *p_ucData = GLI_MTL_fn_p_ucAllocFrameBytes(ulBytes, &hBuffer, &ulOffset);

    if ( p_ucData == NULL )
    {
        return 0;
    }
    memcpy(p_ucData, p_ulRows, ulBytes);
    fn_vEndRendering(0);
    @autoreleasepool
    {
        id<MTLBlitCommandEncoder> hBlit = [gs_hCommands blitCommandEncoder];

        [hBlit copyFromBuffer:hBuffer sourceOffset:ulOffset sourceBytesPerRow:(NSUInteger)lWidth * 4 sourceBytesPerImage:ulBytes
                   sourceSize:MTLSizeMake((NSUInteger)lWidth, (NSUInteger)lNbRows, 1) toTexture:gs_stBitmap.hTexture
             destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, (NSUInteger)lFirstRow, 0)];
        [hBlit endEncoding];
    }
    gs_bBitmapReady = 1;
    return 1;
}

/* the bitmap texture drawn over the rectangle (inclusive corners) of the screen */
static void fn_vDrawBitmapQuad(long lLeft, long lTop, long lRight, long lBottom)
{
    GLI_tdstTLVertex a_stQuad[6];
    GLI_tdstMTLPush stPush;
    NSUInteger ulOffset;
    id<MTLBuffer> hBuffer;
    unsigned char *p_ucData;
    float xL = (float)lLeft - 0.5f, xT = (float)lTop - 0.5f;
    float xR = (float)lRight + 0.5f, xB = (float)lBottom + 0.5f;
    long i;

    p_ucData = GLI_MTL_fn_p_ucAllocFrameBytes(sizeof(a_stQuad), &hBuffer, &ulOffset);
    if ( p_ucData == NULL )
    {
        return;
    }
    memset(a_stQuad, 0, sizeof(a_stQuad));
    for ( i = 0 ; i < 6 ; i++ )
    {
        long bRight = i == 1 || i == 2 || i == 4, bBottom = i == 2 || i == 4 || i == 5;

        a_stQuad[i].sx = bRight ? xR : xL;
        a_stQuad[i].sy = bBottom ? xB : xT;
        a_stQuad[i].tu = bRight ? 1.0f : 0.0f;
        a_stQuad[i].tv = bBottom ? 1.0f : 0.0f;
        a_stQuad[i].rhw = 1.0f;
        a_stQuad[i].color = 0xffffffffu;
        a_stQuad[i].specular = 0xff000000u;
    }
    memcpy(p_ucData, a_stQuad, sizeof(a_stQuad));
    memset(&stPush, 0, sizeof(stPush));
    stPush.xScreenWidth = gs_xScreenWidth * fn_xViewportRoom(gs_ulWidth, gs_ulWindowWidth);
    stPush.xScreenHeight = gs_xScreenHeight * fn_xViewportRoom(gs_ulHeight, gs_ulWindowHeight);
    stPush.iHasTexture = 1;
    stPush.iColorOp = GLI_D3DTOP_SELECTARG1;
    stPush.iAlphaOp = GLI_D3DTOP_SELECTARG1;
    fn_vCloseDraw();
    fn_vOpenRendering();
    if ( fn_bBind(0, fn_hGetDepthState(0, 0, 0), gs_stBitmap.hTexture, gs_a_hSampler[gs_lFirstSampler + C_lAddressClampClamp], hBuffer, &stPush) )
    {
        [gs_hEncoder drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:ulOffset / C_ulVertexSize vertexCount:6];
    }
    /* the device states are bound again before the next draw */
    gs_bStatesChanged = 1;
}

/*
 ----------------------------------------------------------------------------------------
  Description : a bitmap drawn outside of the device states (GliDX6vf_State.h: vDrawBitmap,
                bDrawBitmapRows)
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_MTL_fn_vDrawBitmap(const unsigned int *p_ulRGBA, long lWidth, long lHeight,
                                    long lLeft, long lTop, long lRight, long lBottom)
{
    if ( !GLI_MTL_fn_bBeginFrame() )
    {
        return;
    }
    if ( gs_stBitmap.hTexture == nil || gs_stBitmap.lWidth != lWidth || gs_stBitmap.lHeight != lHeight )
    {
        /* what is recorded keeps the old one */
        GLI_fn_vDestroyMTLTexture(&gs_stBitmap);
        gs_bBitmapReady = 0;
        if ( !GLI_fn_bCreateMTLTexture(&gs_stBitmap, lWidth, lHeight, 1) )
        {
            return;
        }
    }
    if ( fn_bCopyBitmapRows(p_ulRGBA, lWidth, 0, lHeight) )
    {
        fn_vDrawBitmapQuad(lLeft, lTop, lRight, lBottom);
    }
}

long __cdecl GLI_MTL_fn_bDrawBitmapRows(const unsigned int *p_ulRows, long lWidth, long lHeight, long lFirstRow, long lNbRows,
                                        long lLeft, long lTop, long lRight, long lBottom)
{
    if ( !gs_bBitmapReady || gs_stBitmap.lWidth != lWidth || gs_stBitmap.lHeight != lHeight || !GLI_MTL_fn_bBeginFrame() )
    {
        return 0;
    }
    if ( lNbRows > 0 && !fn_bCopyBitmapRows(p_ulRows, lWidth, lFirstRow, lNbRows) )
    {
        return 0;
    }
    fn_vDrawBitmapQuad(lLeft, lTop, lRight, lBottom);
    return 1;
}
