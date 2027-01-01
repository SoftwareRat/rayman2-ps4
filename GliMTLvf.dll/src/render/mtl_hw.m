/*
 ----------------------------------------------------------------------------------------
  mtl_hw.m : the hardware transform-and-lighting entry points of the Metal driver, as the
  Vulkan driver's (vk_hw.c).

  Elements: each indexed-triangle element the engine loads becomes resident: its vertices and
  its 16-bit indices in chunks shared by many elements, each with a list of its free ranges.
  Written by the CPU where they lie: a card with memory of its own gets a copy there.
  Draws: the camera and the object's matrix kept as set, each element drawn with the device
  states the PC branch's material selection set, transformed and lit by GLI_HwElement.vert, in
  the frame's order among the PC branch's draws. The driver's z-sorted list (transparent draws,
  added to the frame at its end) stays on the PC branch.
 ----------------------------------------------------------------------------------------
 */
#include "GliMTLvf/GliMTLvf.h"
#include "GliDX6vf/GLI_HwShared.h"

#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

#define C_ulHwChunkSize         0x1000000u  /* 16 MB, larger for a larger element */
#define C_ulHwAlign             16u
#define C_lHwMaxChunks          256

/* a buffer holding elements' vertices and indices */
typedef struct GLI_tdstHwChunk_
{
    id<MTLBuffer>    hBuffer;
    GLI_tdstHwRanges stFree;        /* its free ranges */
} GLI_tdstHwChunk;

/* a resident element: one range of a chunk, the vertices then the indices */
struct GLI_tdstHwElement_
{
    long                lChunk;
    uint64_t            ulOffset;
    uint64_t            ulSize;
    GLI_tdstMTLElement  stPlace;
};

static GLI_tdstHwChunk gs_a_stChunk[C_lHwMaxChunks];
static long gs_lNbChunks = 0;
static long gs_bFreedSinceIdle = 0;     /* a range freed: recorded draws may still read it */

/* the log's counts: resident now, and made since the last report */
static long gs_lNbElements = 0;
static long gs_lNbVertices = 0;
static long gs_lNbTriangles = 0;
static long gs_lNewElements = 0;
static long gs_lNewWithoutNormals = 0;
static long gs_lNewRefused = 0;

/* the camera and the object of the next draws */
static GLI_tdstHwCamera gs_stCamera;
static GLI_tdstHwObject gs_stObject;

static GLI_tdstHwObjectLight gs_a_stObjectLight[GLI_C_lHwMaxObjectLights];
static long gs_lNbObjectLights = 0;

/* a range of any chunk, a new chunk made when none has room; the chunk's index, -1: none */
static long fn_lAllocRange(uint64_t ulSize, uint64_t *p_ulOffset)
{
    GLI_tdstHwChunk *p_stChunk;
    uint64_t ulChunkSize = ulSize > C_ulHwChunkSize ? ulSize : C_ulHwChunkSize;
    long lChunk;

    if ( gs_bFreedSinceIdle )
    {
        GLI_MTL_fn_vFinishRecordedWork();
        gs_bFreedSinceIdle = 0;
    }
    for ( lChunk = 0 ; lChunk < gs_lNbChunks ; lChunk++ )
    {
        if ( GLI_fn_bHwTakeRange(&gs_a_stChunk[lChunk].stFree, ulSize, p_ulOffset) )
        {
            return lChunk;
        }
    }
    if ( gs_lNbChunks == C_lHwMaxChunks )
    {
        return -1;
    }
    p_stChunk = &gs_a_stChunk[gs_lNbChunks];
    p_stChunk->hBuffer = [GLI_g_hMTLDevice newBufferWithLength:ulChunkSize options:MTLResourceStorageModeManaged];
    if ( p_stChunk->hBuffer == nil )
    {
        return -1;
    }
    if ( !GLI_fn_bHwInitRanges(&p_stChunk->stFree, ulChunkSize) )
    {
        [p_stChunk->hBuffer release];
        p_stChunk->hBuffer = nil;
        return -1;
    }
    GLI_fn_bHwTakeRange(&p_stChunk->stFree, ulSize, p_ulOffset);
    return gs_lNbChunks++;
}

/* the element's place filled; 0: refused, the PC branch draws it */
static long fn_bLoadElement(struct GLI_tdstHwElement_ *p_stHw, const GLI_tdstHwElementDesc *p_stElement)
{
    uint64_t ulVertexBytes, ulIndexBytes;
    unsigned char *p_ucData;
    long lIndex;

    if ( GLI_g_hMTLDevice == nil || p_stElement == NULL || p_stElement->lNbVertices <= 0
         || p_stElement->lNbTriangles <= 0 || p_stElement->d_xPosition == NULL || p_stElement->d_xUV == NULL
         || p_stElement->d_uwIndex == NULL )
    {
        return 0;
    }
    for ( lIndex = 0 ; lIndex < 3 * p_stElement->lNbTriangles ; lIndex++ )
    {
        if ( p_stElement->d_uwIndex[lIndex] >= p_stElement->lNbVertices )
        {
            return 0;
        }
    }
    ulVertexBytes = (uint64_t)p_stElement->lNbVertices * GLI_C_ulHwVertexBytes;
    ulIndexBytes = (uint64_t)p_stElement->lNbTriangles * 3 * sizeof(unsigned short);
    p_stHw->ulSize = (ulVertexBytes + ulIndexBytes + (C_ulHwAlign - 1)) & ~(uint64_t)(C_ulHwAlign - 1);
    p_stHw->lChunk = fn_lAllocRange(p_stHw->ulSize, &p_stHw->ulOffset);
    if ( p_stHw->lChunk < 0 )
    {
        return 0;
    }
    p_stHw->stPlace.hBuffer = gs_a_stChunk[p_stHw->lChunk].hBuffer;
    p_stHw->stPlace.ulVertexOffset = p_stHw->ulOffset;
    p_stHw->stPlace.ulIndexOffset = p_stHw->ulOffset + ulVertexBytes;
    p_stHw->stPlace.ulNbIndices = 3 * (NSUInteger)p_stElement->lNbTriangles;
    p_stHw->stPlace.ulNbVertices = (NSUInteger)p_stElement->lNbVertices;

    p_ucData = (unsigned char *)p_stHw->stPlace.hBuffer.contents + p_stHw->ulOffset;
    GLI_fn_vHwBuildVertices(p_stElement, (float *)(void *)p_ucData);
    memcpy(p_ucData + ulVertexBytes, p_stElement->d_uwIndex, ulIndexBytes);
    [p_stHw->stPlace.hBuffer didModifyRange:NSMakeRange(p_stHw->ulOffset, p_stHw->ulSize)];
    return 1;
}

/* ---- entry points ------------------------------------------------------------------ */

GLI_tdxHandleToHwElement __cdecl GLI_MTL_DRV_xLoadElementIndexedTriangles(const GLI_tdstHwElementDesc *p_stElement)
{
    struct GLI_tdstHwElement_ *p_stHw = (struct GLI_tdstHwElement_ *)calloc(1, sizeof(struct GLI_tdstHwElement_));

    if ( p_stHw == NULL || !fn_bLoadElement(p_stHw, p_stElement) )
    {
        free(p_stHw);
        gs_lNewRefused++;
        return NULL;
    }
    gs_lNbElements++;
    gs_lNbVertices += p_stElement->lNbVertices;
    gs_lNbTriangles += p_stElement->lNbTriangles;
    gs_lNewElements++;
    if ( p_stElement->d_xNormal == NULL )
    {
        gs_lNewWithoutNormals++;
    }
    return p_stHw;
}

/* whether the element's chunk is there (the device closes with elements resident, which the
   engine frees after it) */
static long fn_bIsResident(GLI_tdxHandleToHwElement hElement)
{
    return hElement != NULL && hElement->lChunk < gs_lNbChunks && gs_a_stChunk[hElement->lChunk].hBuffer == hElement->stPlace.hBuffer;
}

void __cdecl GLI_MTL_DRV_vFreeElement(GLI_tdxHandleToHwElement hElement)
{
    if ( fn_bIsResident(hElement) )
    {
        GLI_fn_vHwGiveRange(&gs_a_stChunk[hElement->lChunk].stFree, hElement->ulOffset, hElement->ulSize);
        gs_bFreedSinceIdle = 1;
        gs_lNbElements--;
        gs_lNbVertices -= (long)hElement->stPlace.ulNbVertices;
        gs_lNbTriangles -= (long)(hElement->stPlace.ulNbIndices / 3);
    }
    free(hElement);
}

long __cdecl GLI_MTL_fn_bGetElement(GLI_tdxHandleToHwElement hElement, GLI_tdstMTLElement *p_stPlace)
{
    if ( !fn_bIsResident(hElement) )
    {
        return 0;
    }
    *p_stPlace = hElement->stPlace;
    return 1;
}

void __cdecl GLI_MTL_fn_vReportHwElements(void)
{
    unsigned long ulBytes = 0;
    long lChunk;

    if ( gs_lNewElements == 0 && gs_lNewRefused == 0 )
    {
        return;
    }
    for ( lChunk = 0 ; lChunk < gs_lNbChunks ; lChunk++ )
    {
        ulBytes += gs_a_stChunk[lChunk].hBuffer.length;
    }
    SDL_Log("GliMTL: %ld elements resident (%ld vertices, %ld triangles, %ld chunks, %lu MB); "
            "%ld new, %ld of them without the object's normals, %ld refused",
            gs_lNbElements, gs_lNbVertices, gs_lNbTriangles, gs_lNbChunks, ulBytes >> 20,
            gs_lNewElements, gs_lNewWithoutNormals, gs_lNewRefused);
    gs_lNewElements = 0;
    gs_lNewWithoutNormals = 0;
    gs_lNewRefused = 0;
}

void __cdecl GLI_MTL_fn_vCloseHwElements(void)
{
    long lChunk;

    for ( lChunk = 0 ; lChunk < gs_lNbChunks ; lChunk++ )
    {
        [gs_a_stChunk[lChunk].hBuffer release];
        GLI_fn_vHwCloseRanges(&gs_a_stChunk[lChunk].stFree);
    }
    memset(gs_a_stChunk, 0, sizeof(gs_a_stChunk));
    gs_lNbChunks = 0;
    gs_bFreedSinceIdle = 0;
    gs_lNbElements = gs_lNbVertices = gs_lNbTriangles = 0;
}

/* materials and the scene's lights: the engine gives them with each draw */

void __cdecl GLI_MTL_DRV_vSetMaterial(long lIndex, const GLI_tdstHwMaterial *p_stMaterial)
{
    (void)lIndex;
    (void)p_stMaterial;
}

void __cdecl GLI_MTL_DRV_vFreeMaterials(void)
{
}

void __cdecl GLI_MTL_DRV_vSetCamera(const GLI_tdstHwCamera *p_stCamera)
{
    if ( p_stCamera != NULL )
    {
        gs_stCamera = *p_stCamera;
    }
}

void __cdecl GLI_MTL_DRV_vSetLights(long lNbLights, const GLI_tdstHwLight *d_stLight)
{
    (void)lNbLights;
    (void)d_stLight;
}

void __cdecl GLI_MTL_DRV_vSetObjectMatrix(const GLI_tdstHwObject *p_stObject)
{
    if ( p_stObject != NULL )
    {
        gs_stObject = *p_stObject;
    }
}

void __cdecl GLI_MTL_DRV_vSetObjectLights(long lNbLights, const GLI_tdstHwObjectLight *d_stLight)
{
    if ( lNbLights < 0 || d_stLight == NULL )
    {
        lNbLights = 0;
    }
    if ( lNbLights > GLI_C_lHwMaxObjectLights )
    {
        lNbLights = GLI_C_lHwMaxObjectLights;
    }
    memcpy(gs_a_stObjectLight, d_stLight, (size_t)lNbLights * sizeof(GLI_tdstHwObjectLight));
    gs_lNbObjectLights = lNbLights;
}

/* an element's draw, a morph's when hEnd is not NULL (its ratio xRatio) */
static long fn_bSendElement(GLI_tdxHandleToHwElement hElement, GLI_tdxHandleToHwElement hEnd, float xRatio,
                            long lMaterial, const GLI_tdstHwDraw *p_stDraw)
{
    GLI_tdstHwDrawData *p_stData;
    id<MTLBuffer> hData;
    NSUInteger ulDataOffset;

    /* the PC branch draws what this cannot (GLI_fn_bHwDrawable); the end element's vertices are in the
       start's order (the engine checked their faces) */
    if ( !fn_bIsResident(hElement) || !GLI_fn_bHwDrawable(lMaterial, p_stDraw)
         || (hEnd != NULL && (!fn_bIsResident(hEnd) || hEnd->stPlace.ulNbVertices != hElement->stPlace.ulNbVertices))
         || !GLI_MTL_fn_bBeginFrame() )
    {
        return 0;
    }
    if ( GLI_g_bMTLWithheld )
    {
        return 1;       /* the modern renderer draws it */
    }
    p_stData = (GLI_tdstHwDrawData *)(void *)GLI_MTL_fn_p_ucAllocFrameBytes(GLI_fn_ulHwDrawDataBytes(p_stDraw, gs_lNbObjectLights), &hData, &ulDataOffset);
    if ( p_stData == NULL )
    {
        return 0;
    }
    GLI_fn_vHwBuildDrawData(p_stData, &gs_stCamera, &gs_stObject, gs_a_stObjectLight, gs_lNbObjectLights, p_stDraw);
    if ( hEnd != NULL )
    {
        memcpy(&p_stData->a4_ulLights[3], &xRatio, sizeof(float));
    }
    return GLI_MTL_fn_bDrawHwElement(&hElement->stPlace, hEnd != NULL ? &hEnd->stPlace : &hElement->stPlace,
                                     hData, ulDataOffset, p_stDraw->lCull, gs_stCamera.a4_xClipWindow);
}

long __cdecl GLI_MTL_DRV_xSendElementIndexedTriangles(GLI_tdxHandleToHwElement hElement, long lMaterial,
                                                      const GLI_tdstHwDraw *p_stDraw)
{
    return fn_bSendElement(hElement, NULL, 0.0f, lMaterial, p_stDraw);
}

/* a morph's element: hStart's points and normals moved towards hEnd's by xRatio (hwdrv_st.h) */
long __cdecl GLI_MTL_DRV_xSendElementMorphTriangles(GLI_tdxHandleToHwElement hStart, GLI_tdxHandleToHwElement hEnd,
                                                    float xRatio, long lMaterial, const GLI_tdstHwDraw *p_stDraw)
{
    return fn_bSendElement(hStart, hEnd, xRatio, lMaterial, p_stDraw);
}
