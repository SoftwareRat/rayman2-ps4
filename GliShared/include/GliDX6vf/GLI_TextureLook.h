/*
 ----------------------------------------------------------------------------------------
  GLI_TextureLook.h : what the modern renderer (GliModern/) wants to know of a texture
  beside its texels: kept by the driver that loads it, without anything of its device.
 ----------------------------------------------------------------------------------------
 */
#ifndef GLI_TEXTURELOOK_H
#define GLI_TEXTURELOOK_H

/* what it shows */
#define GLI_C_lSurfaceOther     0
#define GLI_C_lSurfaceGlows     1       /* triangles with it give light: a beam, a flame */
#define GLI_C_lSurfaceMetal     2
#define GLI_C_lSurfaceWet       3       /* wet stone, ice, running water */
#define GLI_C_lSurfaceWater     4       /* water that stands or flows along */
#define GLI_C_lSurfaceGrass     5       /* ground that grass grows on */
#define GLI_C_lSurfaceBark      6       /* of a trunk, standing or fallen */
#define GLI_C_lSurfaceBank      7       /* beside a river, with leaves painted where the grass ends */
#define GLI_C_lSurfaceMoss      8       /* GLI_C_lSurfaceGrass, with a pale path painted in it that has none */
#define GLI_C_lSurfaceAutumn    9       /* GLI_C_lSurfaceGrass, all of it, but brown */
#define M_bSurfaceGrows(l)      ((l) == GLI_C_lSurfaceGrass || ((l) >= GLI_C_lSurfaceMoss && (l) <= GLI_C_lSurfaceAutumn))

/* the heights in its alpha */
typedef struct GLI_tdstRelief_
{
    float           xDepth;             /* units of the world from top to bottom, 0: none */
    long            bEnds;              /* mirrored above and below, not repeated */
    long            bOut;               /* half of it comes out of the surface */
} GLI_tdstRelief;

typedef struct GLI_tdstTextureLook_
{
    float           a3_xMean[3];        /* the mean of its colours times their alpha, 0 to 1: what a glowing one lights */
    long            lSurface;           /* GLI_C_lSurface* */
    unsigned char   *d_ucTexels;        /* of an M_bSurfaceGrows one, RGBA, else NULL */
    long            lWidth, lHeight;    /* of d_ucTexels */
    GLI_tdstRelief  stRelief;
} GLI_tdstTextureLook;

/* of a loaded GLI_tdstTexture, NULL: not loaded; the drivers' own structures (p_stSpecParam) begin with it */
#define M_p_stLookOfTexture(p_stTexture)    ((const GLI_tdstTextureLook *)(p_stTexture)->p_stSpecParam)

#endif /* GLI_TEXTURELOOK_H */
