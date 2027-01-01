/*
 ----------------------------------------------------------------------------------------
  GliMTLvf.h : the Metal renderer driver (macOS).

  Linked into the exe, in the Vulkan driver's form; its entry points are in the table
  GLI_g_stDriverMTL (GLI/Specif/GLI_Drivers.h). GliShared/ has what the drivers share (clip
  pipeline, render states, texture formats and costs, common functions and data); this folder
  is the device layer: device creation and reset, flips, clears, texture download and the
  device calls of GliDX6vf_State.h (GLI_DRV_M_*).
  The window comes from SDL (GAM/sdl_main.c), its Metal layer too (SDL_Metal_*).

  Every card with Metal 2 has to do: what a newer one has is asked for at run time, with a way
  without it.
 ----------------------------------------------------------------------------------------
 */
#ifndef GLIMTLVF_H
#define GLIMTLVF_H

/* The engine's BOOL is an int, Objective-C's a byte: Apple's headers get theirs under another name */
#define BOOL    tdObjCBool
#import <Metal/Metal.h>
#import <QuartzCore/CAMetalLayer.h>
#undef BOOL

#include <stddef.h>

#include "GliDX6vf/GliDX6vf.h"
#include "GliDX6vf/GliDX6vf_State.h"
#include "GliDX6vf/GLI_TextureLook.h"
#include "GLI/Specif/PC_DevInfo.h"
#include "GLI/hwdrv_st.h"
#include "GLI/Init_Gli.h"
#include "GLI/GLD.h"
#include "GLI/Texture.h"
#include "GLI/Specif/PC_Texture.h"
#include "GLI/Specif/PC_DisplayMode.h"
#include "GLD/Specif/DevVpt.h"

/* ---- A texture as the driver keeps it (the engine's texture holds a pointer to it where
   the Direct3D 6 driver keeps its texture interface, offset 0x10) ------------------------ */
#define C_lMTLNbAddressModes    4       /* U wrap / clamp x V wrap / clamp */
/* the texture filter's anisotropy: 1 (the original's), 2, 4, 8, 16 (GLD_PC_C_lQualityAnisotropy) */
#define C_lMTLNbAnisotropies    5
#define C_lMTLNbSamplers        (C_lMTLNbAddressModes * C_lMTLNbAnisotropies)

typedef struct GLI_tdstMTLTexture_
{
    GLI_tdstTextureLook stLook;         /* the first one: M_p_stLookOfTexture */
    id<MTLTexture>  hTexture;
    long            lSlot;              /* the engine's, below C_lNbSlots */
    long            lWidth, lHeight;
    long            bAlphaFormat;       /* the pixel format the engine chose has alpha bits */
} GLI_tdstMTLTexture;

/* ---- Device (mtl_dev.m) ------------------------------------------------------------ */
extern void                *GLI_MTL_g_p_stSDLWindow;   /* the SDL window the layer belongs to */
extern id<MTLDevice>        GLI_g_hMTLDevice;
extern id<MTLCommandQueue>  GLI_g_hMTLQueue;
extern CAMetalLayer        *GLI_g_hMTLLayer;            /* the window's: its drawables are shown */

long __cdecl GLI_fn_bHasUsableMTLDevice(void);
long __cdecl GLI_fn_bCreateMTLDevice(HWND hWnd);
void __cdecl GLI_fn_vDestroyMTLDevice(void);
void __cdecl GLI_MTL_fn_vSwapBuffers(long bSynchro);

/* ---- Rendering (mtl_draw.m) -------------------------------------------------------- */
#define C_lMTLNbFrames          2       /* frames in flight */

long __cdecl GLI_MTL_fn_bInitRenderer(void);
void __cdecl GLI_MTL_fn_vCloseRenderer(void);
void __cdecl GLI_MTL_fn_vResetRenderStates(void);
void __cdecl GLI_MTL_fn_vSetViewport(long lScreenWidth, long lScreenHeight);
void __cdecl GLI_MTL_fn_vClearBuffers(long bZBuffer, long bColor, unsigned long ulColor);
void __cdecl GLI_MTL_fn_vDrawBitmap(const unsigned int *p_ulRGBA, long lWidth, long lHeight,
                                    long lLeft, long lTop, long lRight, long lBottom);
long __cdecl GLI_MTL_fn_bDrawBitmapRows(const unsigned int *p_ulRows, long lWidth, long lHeight, long lFirstRow, long lNbRows,
                                        long lLeft, long lTop, long lRight, long lBottom);
/* the frame presented (bSynchro: at the vertical blank; bLowLatency: returns once it is drawn) */
void __cdecl GLI_MTL_fn_vPresentFrame(long bSynchro, long bLowLatency);

/* a frame open to be recorded; 0: none can be */
long __cdecl GLI_MTL_fn_bBeginFrame(void);
unsigned char *__cdecl GLI_MTL_fn_p_ucAllocFrameBytes(NSUInteger ulBytes, id<MTLBuffer> *p_hBuffer, NSUInteger *p_ulOffset);
void __cdecl GLI_MTL_fn_vFinishRecordedWork(void);

/* ---- The modern renderer (GliModern/) in the driver's frame (mtl_draw.m), as the Vulkan driver has it ---- */
/* what it is given to draw the world into */
typedef struct GLI_tdstMTLHandOver_
{
    id<MTLCommandBuffer>  hCommands;    /* no encoder is open on it, and none is left open */
    NSUInteger            ulWidth, ulHeight;    /* of the target, at the render scale */
    long                  lWorldScale;  /* % of it the world is to be drawn at, and enlarged (GLI_g_bMTLModernEnlarges) */
    MTLScissorRect        stClipWindow; /* the world's part of it */
    MTLViewport           stViewport;   /* the driver's (half a pixel, the render scale) */
    float                 xScreenWidth, xScreenHeight;  /* the pixels the engine projects to; both larger than the target by the same factor at a render scale */
    id<MTLTexture>        hTarget;      /* the target without samples, to be copied from or read; drawn so far where bClear is 0 */
    id<MTLTexture>        hColor;       /* what is drawn into: with lSamples samples, which the driver resolves later, else the target itself */
    long                  lFrame;       /* the frame in flight, below C_lMTLNbFrames */
    long                  lFirstSampler;    /* this frame's samplers: C_lMTLNbAddressModes from here (GLI_fn_hGetMTLSampler) */
    MTLPixelFormat        eColorFormat;
    long                  lSamples;
    long                  bClear;       /* nothing drawn yet: the whole target is to be cleared to stClearColor */
    MTLClearColor         stClearColor;
} GLI_tdstMTLHandOver;
extern long GLI_g_bMTLModernEnlarges;               /* below 100 % the render scale is the modern renderer's: the target keeps the window's size */
extern void (*GLI_g_p_fn_vMTLModernClose)(void);    /* called before the device closes, every frame drawn; NULL: nothing to drop */
extern long GLI_g_bMTLWithheld;
/* the engine's draws taken and left out, until 0 or the next present */
void __cdecl GLI_MTL_fn_vWithholdDraws(long bWithhold);
/* p_fn_bDraw draws the world into the frame's target inside the clip window (left, right, top, bottom in the screen's pixels),
   outside the driver's render pass, which goes on after it. Returns 0 when it left the target as it was */
void __cdecl GLI_MTL_fn_vHandOver(const float *a4_xClipWindow, long (*p_fn_bDraw)(const GLI_tdstMTLHandOver *p_stFrame));
/* what is known of the frame before it opens (size, format, samples), to make things for it early; 0: nothing yet */
long __cdecl GLI_MTL_fn_bGetTarget(GLI_tdstMTLHandOver *p_stFrame);
id<MTLSamplerState> __cdecl GLI_fn_hGetMTLSampler(long lSampler);
/* hPicture into all of hInto (BGRA8), larger or smaller, with the linear filter */
void __cdecl GLI_MTL_fn_vFitPicture(id<MTLTexture> hPicture, id<MTLTexture> hInto);

/* ---- Hardware branch (mtl_hw.m) ---------------------------------------------------- */
/* where a resident element's vertices (GliDX6vf/GLI_HwShared.h) and indices (16 bits) are */
typedef struct GLI_tdstMTLElement_
{
    id<MTLBuffer>   hBuffer;
    NSUInteger      ulVertexOffset, ulIndexOffset;
    NSUInteger      ulNbVertices, ulNbIndices;
} GLI_tdstMTLElement;
/* 0: it is none */
long __cdecl GLI_MTL_fn_bGetElement(GLI_tdxHandleToHwElement hElement, GLI_tdstMTLElement *p_stPlace);
/* p_stEnd: a morph's end element, for any other draw the element itself; hData: the draw's data */
long __cdecl GLI_MTL_fn_bDrawHwElement(const GLI_tdstMTLElement *p_stElement, const GLI_tdstMTLElement *p_stEnd,
                                       id<MTLBuffer> hData, NSUInteger ulDataOffset, long lCull, const float *a4_xClipWindow);
/* the resident elements' summary to the log when elements were made since the last one */
void __cdecl GLI_MTL_fn_vReportHwElements(void);
/* every resident element's memory freed (the device closes) */
void __cdecl GLI_MTL_fn_vCloseHwElements(void);

/* ---- Textures (mtl_tex.m) ----------------------------------------------------------- */
/* bytes R, G, B, A; what is recorded with one keeps it until it is drawn */
long __cdecl GLI_fn_bCreateMTLTexture(GLI_tdstMTLTexture *p_stTexture, long lWidth, long lHeight, long lNbLevels);
void __cdecl GLI_fn_vFillMTLTexture(GLI_tdstMTLTexture *p_stTexture, long lLevel, long lWidth, long lHeight, const unsigned int *p_ulTexels);
void __cdecl GLI_fn_vDestroyMTLTexture(GLI_tdstMTLTexture *p_stTexture);

/* ---- Entry points (GLI_g_stDriverMTL, mtl_drv.m) and what the shared files call ---- */
void __cdecl GLI_MTL_DRV_xInitDriver(void *hWnd, unsigned long ulWidth, unsigned long ulHeight, unsigned long ulBpp);
long __cdecl GLI_MTL_DRV_fnl_EnumModes(char *szDriverName, char *szDeviceName);
int __cdecl GLI_MTL_DRV_bLockDevice(void **pp_vVirtualScreen, long *p_lPitch);
int __cdecl GLI_MTL_DRV_bUnlockDevice(void);
void __cdecl GLI_MTL_DRV_vPrepareForGliFullScreen(void *hWnd);
int __cdecl GLI_MTL_DRV_bBeginScene(void);
int __cdecl GLI_MTL_DRV_bEndScene(void);
void __cdecl GLI_MTL_DRV_vFlipDevice(void);
void __cdecl GLI_MTL_DRV_vFlipDeviceWithSyncro(void);
void __cdecl GLI_MTL_DRV_vClearDevice(int bZBuffer, int bColorBuffer, unsigned long ulColor);
void __cdecl GLI_MTL_DRV_vDownLoadTextures(long bRestore, long lTextureMode, int bReloading);
void __cdecl GLI_MTL_DRV_vUnLoadTextures(void);
GLI_tdxHandleToHwElement __cdecl GLI_MTL_DRV_xLoadElementIndexedTriangles(const GLI_tdstHwElementDesc *p_stElement);
void __cdecl GLI_MTL_DRV_vFreeElement(GLI_tdxHandleToHwElement hElement);
void __cdecl GLI_MTL_DRV_vSetMaterial(long lIndex, const GLI_tdstHwMaterial *p_stMaterial);
void __cdecl GLI_MTL_DRV_vFreeMaterials(void);
void __cdecl GLI_MTL_DRV_vSetCamera(const GLI_tdstHwCamera *p_stCamera);
void __cdecl GLI_MTL_DRV_vSetLights(long lNbLights, const GLI_tdstHwLight *d_stLight);
void __cdecl GLI_MTL_DRV_vSetObjectMatrix(const GLI_tdstHwObject *p_stObject);
void __cdecl GLI_MTL_DRV_vSetObjectLights(long lNbLights, const GLI_tdstHwObjectLight *d_stLight);
long __cdecl GLI_MTL_DRV_xSendElementIndexedTriangles(GLI_tdxHandleToHwElement hElement, long lMaterial, const GLI_tdstHwDraw *p_stDraw);
long __cdecl GLI_MTL_DRV_xSendElementMorphTriangles(GLI_tdxHandleToHwElement hStart, GLI_tdxHandleToHwElement hEnd,
                                                    float xRatio, long lMaterial, const GLI_tdstHwDraw *p_stDraw);
int __cdecl GLI_MTL_CreateOrResetDevice(HWND hwnd, LONG width, LONG height, LONG bpp);
int __cdecl GLI_MTL_ReleaseDeviceObjects(int releaseDirectDraw);
void __cdecl GLI_MTL_fn_vSetRenderState(DWORD ulState, DWORD ulValue);
void __cdecl GLI_MTL_fn_vSetTextureStageState(DWORD ulStage, DWORD ulType, DWORD ulValue);
void __cdecl GLI_MTL_fn_vSetTexture(DWORD ulStage, void *p_vTexture);
void __cdecl GLI_MTL_fn_vDrawPrimitive(DWORD ulType, DWORD ulVertexType, void *p_vVertices, DWORD ulCount, DWORD ulFlags);
/* p_fn_vDraw's one draw (GLI_DrawBlackPolygons) kept until the frame's render pass starts */
void __cdecl GLI_MTL_fn_vKeepBars(void (*p_fn_vDraw)(void));

#endif /* GLIMTLVF_H */
