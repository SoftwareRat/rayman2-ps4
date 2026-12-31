/*
 ----------------------------------------------------------------------------------------
  mtl_draw.m : rendering of the Metal driver, as vk_draw.c is the Vulkan driver's: the device
  calls of the shared files (GLI_DRV_M_*) under the states kept here.

  In work: frames, clears and the flip are here; the triangle and line lists are not drawn yet.

  Frames: C_lMTLNbFrames in flight. A frame opens on the first thing recorded after a present and
  is presented at the flip. It is drawn into a colour target of the driver's own, of the window's
  size, and copied into the layer's drawable at the flip: the drawable is asked for as late as it
  can be, since the wait for one is the wait for the screen. Depth: 16 bits, Direct3D's [0, 1]
  (Metal's own), cleared to 0 with a GEQUAL test.
 ----------------------------------------------------------------------------------------
 */
#include "GliMTLvf/GliMTLvf.h"
#include "GliDX6vf/GLI_DX6Constants.h"
#include "GLI/Specif/GLI_Drivers.h"

#include <SDL3/SDL.h>
#include <string.h>

/* Render states kept as the device keeps them, by state number */
#define C_lNbRenderStates   0x100
#define C_lNbStageStates    0x20

static DWORD gs_a_ulRenderState[C_lNbRenderStates];
static DWORD gs_a_ulStageState[C_lNbStageStates];
static void *gs_p_vTexture = NULL;

/* the engine's screen, in pixels of its own */
static float gs_xScreenWidth = 640.0f;
static float gs_xScreenHeight = 480.0f;

/* the target and its depth, of the window's size in pixels */
static id<MTLTexture>   gs_hTarget = nil;
static id<MTLTexture>   gs_hDepth = nil;
static NSUInteger       gs_ulWidth = 0;
static NSUInteger       gs_ulHeight = 0;

/* the frame being recorded */
static dispatch_semaphore_t         gs_hFreeFrames = NULL;     /* counts the frames that may be opened */
static id<MTLCommandBuffer>         gs_hCommands = nil;        /* nil: none open */
static id<MTLRenderCommandEncoder>  gs_hEncoder = nil;         /* nil: outside a render pass */

/* clears asked for since the last render pass: the next one starts with them */
#define C_lClearColor   1
#define C_lClearDepth   2
static long          gs_lClearWaiting = 0;
static MTLClearColor gs_stClearColor;

long __cdecl GLI_MTL_fn_bInitRenderer(void)
{
    gs_hFreeFrames = dispatch_semaphore_create(C_lMTLNbFrames);
    if ( gs_hFreeFrames == NULL )
    {
        SDL_SetError("no memory for the renderer");
        return 0;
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
    gs_ulWidth = 0;
    gs_ulHeight = 0;
}

/* the render pass ended, what it drew kept */
static void fn_vEndRendering(void)
{
    if ( gs_hEncoder != nil )
    {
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

void __cdecl GLI_MTL_fn_vCloseRenderer(void)
{
    long i;

    if ( gs_hFreeFrames == NULL )
    {
        return;
    }
    @autoreleasepool
    {
        if ( gs_hCommands != nil )
        {
            fn_vEndRendering();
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
        dispatch_release(gs_hFreeFrames);
        gs_hFreeFrames = NULL;
        fn_vDestroyTarget();
        gs_lClearWaiting = 0;
    }
}

static id<MTLTexture> fn_hCreateTarget(MTLPixelFormat eFormat, NSUInteger ulWidth, NSUInteger ulHeight)
{
    MTLTextureDescriptor *p_stDescriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:eFormat
                                                                 width:ulWidth height:ulHeight mipmapped:NO];

    p_stDescriptor.usage = MTLTextureUsageRenderTarget;
    p_stDescriptor.storageMode = MTLStorageModePrivate;
    return [GLI_g_hMTLDevice newTextureWithDescriptor:p_stDescriptor];
}

/*
 ----------------------------------------------------------------------------------------
  Description : a frame open to be recorded, its target of the window's size; 0 while the
                window has none
 ----------------------------------------------------------------------------------------
 */
static long fn_bBeginFrame(void)
{
    int iWidth = 0, iHeight = 0;

    if ( gs_hCommands != nil )
    {
        return 1;
    }
    if ( gs_hFreeFrames == NULL
         || !SDL_GetWindowSizeInPixels((SDL_Window *)GLI_MTL_g_p_stSDLWindow, &iWidth, &iHeight)
         || iWidth <= 0 || iHeight <= 0 )
    {
        return 0;
    }
    if ( gs_hTarget == nil || (NSUInteger)iWidth != gs_ulWidth || (NSUInteger)iHeight != gs_ulHeight )
    {
        /* the frames in flight keep the old ones until they are drawn */
        fn_vDestroyTarget();
        gs_hTarget = fn_hCreateTarget(MTLPixelFormatBGRA8Unorm, (NSUInteger)iWidth, (NSUInteger)iHeight);
        gs_hDepth = fn_hCreateTarget(MTLPixelFormatDepth16Unorm, (NSUInteger)iWidth, (NSUInteger)iHeight);
        if ( gs_hTarget == nil || gs_hDepth == nil )
        {
            fn_vDestroyTarget();
            return 0;
        }
        gs_ulWidth = (NSUInteger)iWidth;
        gs_ulHeight = (NSUInteger)iHeight;
        GLI_g_hMTLLayer.drawableSize = CGSizeMake(iWidth, iHeight);
        SDL_Log("GliMTL: target %dx%d", iWidth, iHeight);
    }
    dispatch_semaphore_wait(gs_hFreeFrames, DISPATCH_TIME_FOREVER);
    gs_hCommands = [[GLI_g_hMTLQueue commandBuffer] retain];
    if ( gs_hCommands == nil )
    {
        dispatch_semaphore_signal(gs_hFreeFrames);
        return 0;
    }
    /* a frame starts black, as a new back buffer */
    gs_lClearWaiting = C_lClearColor | C_lClearDepth;
    gs_stClearColor = MTLClearColorMake(0.0, 0.0, 0.0, 1.0);
    return 1;
}

/* a render pass on the target: with the clears that wait, over what is there otherwise */
static void fn_vOpenRendering(void)
{
    MTLRenderPassDescriptor *p_stPass;

    if ( gs_hEncoder != nil )
    {
        return;
    }
    p_stPass = [MTLRenderPassDescriptor renderPassDescriptor];
    p_stPass.colorAttachments[0].texture = gs_hTarget;
    p_stPass.colorAttachments[0].loadAction = (gs_lClearWaiting & C_lClearColor) ? MTLLoadActionClear : MTLLoadActionLoad;
    p_stPass.colorAttachments[0].storeAction = MTLStoreActionStore;
    p_stPass.colorAttachments[0].clearColor = gs_stClearColor;
    p_stPass.depthAttachment.texture = gs_hDepth;
    p_stPass.depthAttachment.loadAction = (gs_lClearWaiting & C_lClearDepth) ? MTLLoadActionClear : MTLLoadActionLoad;
    p_stPass.depthAttachment.storeAction = MTLStoreActionStore;
    p_stPass.depthAttachment.clearDepth = 0.0;
    gs_hEncoder = [[gs_hCommands renderCommandEncoderWithDescriptor:p_stPass] retain];
    gs_lClearWaiting = 0;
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
        if ( !fn_bBeginFrame() )
        {
            return;
        }
        fn_vEndRendering();
        if ( bColor )
        {
            gs_stClearColor = MTLClearColorMake((double)(ulColor & 0xff) / 255.0, (double)((ulColor >> 8) & 0xff) / 255.0,
                                                (double)((ulColor >> 16) & 0xff) / 255.0, 1.0);
            gs_lClearWaiting |= C_lClearColor;
        }
        if ( bZBuffer )
        {
            gs_lClearWaiting |= C_lClearDepth;
        }
    }
}

/* The frame's picture for the regression harness (GLI/Specif/GLI_Drivers.h): the image shown copied
   into a buffer behind the drawing, handed over once the frame is drawn; nil: none is wanted */
static id<MTLBuffer> fn_hRecordPicture(id<MTLBlitCommandEncoder> hBlit, id<MTLTexture> hShown)
{
    id<MTLBuffer> hPicture;

    if ( GLI_g_p_fn_bPictureWanted == NULL || !GLI_g_p_fn_bPictureWanted() )
    {
        return nil;
    }
    hPicture = [GLI_g_hMTLDevice newBufferWithLength:gs_ulWidth * gs_ulHeight * 4 options:MTLResourceStorageModeShared];
    if ( hPicture != nil )
    {
        [hBlit copyFromTexture:hShown sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                    sourceSize:MTLSizeMake(gs_ulWidth, gs_ulHeight, 1) toBuffer:hPicture destinationOffset:0
        destinationBytesPerRow:gs_ulWidth * 4 destinationBytesPerImage:gs_ulWidth * gs_ulHeight * 4];
    }
    return hPicture;
}

void __cdecl GLI_MTL_fn_vPresentFrame(long bSynchro, long bLowLatency)
{
    @autoreleasepool
    {
        id<MTLBlitCommandEncoder> hBlit;
        id<CAMetalDrawable> hDrawable;
        id<MTLTexture> hShown;
        id<MTLBuffer> hPicture;

        if ( !fn_bBeginFrame() )
        {
            return;
        }
        if ( gs_lClearWaiting != 0 )
        {
            fn_vOpenRendering();        /* nothing drawn: the clear alone */
        }
        fn_vEndRendering();

        if ( GLI_g_hMTLLayer.displaySyncEnabled != (bSynchro != 0) )
        {
            GLI_g_hMTLLayer.displaySyncEnabled = (bSynchro != 0);
        }
        hBlit = [gs_hCommands blitCommandEncoder];
        hShown = gs_hTarget;
        /* none: the window is not to be seen (it waited a second for one) */
        hDrawable = [GLI_g_hMTLLayer nextDrawable];
        if ( hDrawable != nil && hDrawable.texture.width == gs_ulWidth && hDrawable.texture.height == gs_ulHeight )
        {
            [hBlit copyFromTexture:gs_hTarget sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                        sourceSize:MTLSizeMake(gs_ulWidth, gs_ulHeight, 1) toTexture:hDrawable.texture
                  destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
            hShown = hDrawable.texture;
        }
        hPicture = fn_hRecordPicture(hBlit, hShown);
        [hBlit endEncoding];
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
            GLI_g_p_fn_vTakePicture((const unsigned char *)hPicture.contents, (long)gs_ulWidth * 4, (long)gs_ulWidth, (long)gs_ulHeight);
            [hPicture release];
        }
        [gs_hCommands release];
        gs_hCommands = nil;
    }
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
    gs_p_vTexture = NULL;
}

void __cdecl GLI_MTL_fn_vSetViewport(long lScreenWidth, long lScreenHeight)
{
    gs_xScreenWidth = (float)(lScreenWidth > 0 ? lScreenWidth : 1);
    gs_xScreenHeight = (float)(lScreenHeight > 0 ? lScreenHeight : 1);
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
        gs_a_ulRenderState[ulState] = ulValue;
    }
}

void __cdecl GLI_MTL_fn_vSetTextureStageState(DWORD ulStage, DWORD ulType, DWORD ulValue)
{
    if ( ulStage == 0 && ulType < C_lNbStageStates )
    {
        gs_a_ulStageState[ulType] = ulValue;
    }
}

void __cdecl GLI_MTL_fn_vSetTexture(DWORD ulStage, void *p_vTexture)
{
    if ( ulStage == 0 )
    {
        gs_p_vTexture = p_vTexture;
    }
}

/* not drawn yet */
void __cdecl GLI_MTL_fn_vDrawPrimitive(DWORD ulType, DWORD ulVertexType, void *p_vVertices, DWORD ulCount, DWORD ulFlags)
{
    (void)ulType;
    (void)ulVertexType;
    (void)p_vVertices;
    (void)ulCount;
    (void)ulFlags;
}

/* not drawn yet */
void __cdecl GLI_MTL_fn_vDrawBitmap(const unsigned int *p_ulRGBA, long lWidth, long lHeight,
                                    long lLeft, long lTop, long lRight, long lBottom)
{
    (void)p_ulRGBA;
    (void)lWidth;
    (void)lHeight;
    (void)lLeft;
    (void)lTop;
    (void)lRight;
    (void)lBottom;
}

long __cdecl GLI_MTL_fn_bDrawBitmapRows(const unsigned int *p_ulRows, long lWidth, long lHeight, long lFirstRow, long lNbRows,
                                        long lLeft, long lTop, long lRight, long lBottom)
{
    (void)p_ulRows;
    (void)lWidth;
    (void)lHeight;
    (void)lFirstRow;
    (void)lNbRows;
    (void)lLeft;
    (void)lTop;
    (void)lRight;
    (void)lBottom;
    return 0;
}
