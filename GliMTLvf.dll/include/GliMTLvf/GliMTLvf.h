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

typedef struct GLI_tdstMTLTexture_
{
    id<MTLTexture>  hTexture;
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
int __cdecl GLI_MTL_CreateOrResetDevice(HWND hwnd, LONG width, LONG height, LONG bpp);
int __cdecl GLI_MTL_ReleaseDeviceObjects(int releaseDirectDraw);
void __cdecl GLI_MTL_fn_vSetRenderState(DWORD ulState, DWORD ulValue);
void __cdecl GLI_MTL_fn_vSetTextureStageState(DWORD ulStage, DWORD ulType, DWORD ulValue);
void __cdecl GLI_MTL_fn_vSetTexture(DWORD ulStage, void *p_vTexture);
void __cdecl GLI_MTL_fn_vDrawPrimitive(DWORD ulType, DWORD ulVertexType, void *p_vVertices, DWORD ulCount, DWORD ulFlags);

#endif /* GLIMTLVF_H */
