/*
 =======================================================================================
  Name        : GLI_skins.c
  Description : Another geometry for a body part, put in its place as it is drawn
                (docs/PLAN.md "Skins")

  The engine's objects are never changed: collisions, morphs and scripts keep the original's.
  Only the two places that choose a visual set's geometry ask here, the draw (GLI/VisuaSet.c)
  and the modern renderer's list (SCT/SctScene.c). The one skin there is: the part itself,
  rounder (GLI/GLI_smooth.c), made when it is first drawn.
  Rayman's parts are loose objects without bones. A morph between two of them is a temporary
  copy, which was never loaded and so is not known here: it is drawn as the original's.
 =======================================================================================
 */

#include "GLI/GLI_skins.h"
#include "GLI/GLI_smooth.h"
#include "GLI/GLI_hwdrv.h"
#include "GLI/GLI_Defn.h"
#include "GLI/mater_st.h"
#include "GLI/Specif/textu_st.h"
#include "GLI/Texture.h"
#include "GMT/GmtFunct.h"

#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_log.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* how the names of Rayman's textures begin; other folders have a ray_..., too (webs,
   plates, the icons of the screen), and one in this folder is a pirate's head */
#define C_szRaymanTexture   "textures_personnages\\divers\\ray_"
#define C_szPirateTexture   "textures_personnages\\divers\\ray_pira"

typedef struct tdstSkin_
{
    GEO_tdstGeometricObject *p_stObject;
    SNA_tdxWideAddress      xSource;
    GLI_tdstSmoothObject    *p_stSmooth;    /* NULL: not made yet, or bRefused */
    long                    bRefused;
} tdstSkin;

static tdstSkin *gs_d_stSkin = NULL;
static long     gs_lNbSkins = 0, gs_lMaxSkins = 0;
static long     gs_lRaymanSkin = GLI_C_lSkinOriginal;

long GLI_fn_lGetRaymanSkin(void)
{
    return gs_lRaymanSkin;
}

void GLI_fn_vSetRaymanSkin(long _lSkin)
{
    gs_lRaymanSkin = _lSkin >= 0 && _lSkin < GLI_C_lNbSkins ? _lSkin : GLI_C_lSkinOriginal;
}

static ACP_tdxHandleOfMaterial fn_hMaterialOfElement(const GEO_tdstGeometricObject *_p_stObject, long _lElement)
{
    const GEO_tdstElementIndexedTriangles *p_stElement = (const GEO_tdstElementIndexedTriangles *)_p_stObject->d_stListOfElements[_lElement];

    if (_p_stObject->d_xListOfElementsTypes[_lElement] != GEO_C_xElementIndexedTriangles || p_stElement == NULL || p_stElement->hMaterial == NULL)
        return NULL;
    return GMT_fn_hGetVisualMaterial(p_stElement->hMaterial);
}

static const GLI_tdstTexture *fn_p_stTextureOfElement(const GEO_tdstGeometricObject *_p_stObject, long _lElement)
{
    ACP_tdxHandleOfMaterial hMaterial = fn_hMaterialOfElement(_p_stObject, _lElement);

    return hMaterial != NULL ? hMaterial->p_stTexture : NULL;
}

static long fn_bIsRaymanTexture(const GLI_tdstTexture *_p_stTexture)
{
    return SDL_strncasecmp(_p_stTexture->szFileName, C_szRaymanTexture, sizeof(C_szRaymanTexture) - 1) == 0
           && SDL_strncasecmp(_p_stTexture->szFileName, C_szPirateTexture, sizeof(C_szPirateTexture) - 1) != 0;
}

/* a texture's name without its folder */
static const char *fn_szTextureName(const GLI_tdstTexture *_p_stTexture)
{
    const char *szName = _p_stTexture->szFileName, *p_c;

    for (p_c = szName; *p_c != 0; p_c++)
    {
        if (*p_c == '\\' || *p_c == '/')
            szName = p_c + 1;
    }
    return szName;
}

void GLI_fn_vLoadSkinObject(GEO_tdstGeometricObject *_p_stObject, SNA_tdxWideAddress _xSource)
{
    const GLI_tdstTexture *p_stTexture;
    tdstSkin *d_stNew;
    long i;

    if (_p_stObject == NULL || _p_stObject->d_xListOfElementsTypes == NULL || _p_stObject->d_stListOfElements == NULL)
        return;
    for (i = 0; i < _p_stObject->xNbElements; i++)
    {
        p_stTexture = fn_p_stTextureOfElement(_p_stObject, i);
        if (p_stTexture != NULL && fn_bIsRaymanTexture(p_stTexture))
            break;
    }
    if (i >= _p_stObject->xNbElements)
        return;
    if (gs_lNbSkins == gs_lMaxSkins)
    {
        long lMax = gs_lMaxSkins != 0 ? 2 * gs_lMaxSkins : 128;

        d_stNew = (tdstSkin *)realloc(gs_d_stSkin, (size_t)lMax * sizeof(tdstSkin));
        if (d_stNew == NULL)
            return;
        gs_d_stSkin = d_stNew;
        gs_lMaxSkins = lMax;
    }
    memset(&gs_d_stSkin[gs_lNbSkins], 0, sizeof(tdstSkin));
    gs_d_stSkin[gs_lNbSkins].p_stObject = _p_stObject;
    gs_d_stSkin[gs_lNbSkins++].xSource = _xSource;
}

void GLI_fn_vForgetSkinRange(SNA_tdxWideAddress _xBase, unsigned long _ulSize)
{
    long i, lNbKept = 0;

    for (i = 0; i < gs_lNbSkins; i++)
    {
        if (gs_d_stSkin[i].xSource - _xBase < _ulSize)
            GLI_fn_vFreeSmoothObject(gs_d_stSkin[i].p_stSmooth);
        else
            gs_d_stSkin[lNbKept++] = gs_d_stSkin[i];
    }
    gs_lNbSkins = lNbKept;
}

/* a line per part in the file the environment names, R2_SKIN_REPORT */
static void fn_vReport(const tdstSkin *_p_stSkin)
{
    static long s_bStarted = 0;
    const GLI_tdstSmoothObject *p_stSmooth = _p_stSkin->p_stSmooth;
    const GEO_tdstGeometricObject *p_stObject = _p_stSkin->p_stObject;
    const char *szFile = getenv("R2_SKIN_REPORT");
    FILE *p_stFile;
    long i;

    if (szFile == NULL)
        return;
    p_stFile = fopen(szFile, s_bStarted ? "a" : "w");
    if (p_stFile == NULL)
    {
        SDL_Log("GLI: the skin report %s cannot be written", szFile);
        return;
    }
    s_bStarted = 1;
    if (p_stSmooth != NULL)
        fprintf(p_stFile, "%08lx points %d -> %d triangles %ld -> %ld pieces %ld", (unsigned long)_p_stSkin->xSource, p_stObject->xNbPoints,
                p_stSmooth->stObject.xNbPoints, p_stSmooth->lNbTrianglesBefore, p_stSmooth->lNbTriangles, p_stSmooth->lSegments);
    else
        fprintf(p_stFile, "%08lx points %d kept", (unsigned long)_p_stSkin->xSource, p_stObject->xNbPoints);
    for (i = 0; i < p_stObject->xNbElements; i++)
    {
        const GLI_tdstTexture *p_stTexture = fn_p_stTextureOfElement(p_stObject, i);

        if (p_stTexture != NULL)
            fprintf(p_stFile, " %s:%d", fn_szTextureName(p_stTexture), ((const GEO_tdstElementIndexedTriangles *)p_stObject->d_stListOfElements[i])->xNbFaces);
    }
    fprintf(p_stFile, "\n");
    fclose(p_stFile);
}

/* Made for a part that is drawn for the first time; elements with a see-through texture stay as they are, for the
   list their triangles are sorted in */
static void fn_vMakeSkin(tdstSkin *_p_stSkin)
{
    const GEO_tdstGeometricObject *p_stObject = _p_stSkin->p_stObject;
    unsigned char *d_bKeep = (unsigned char *)calloc((size_t)p_stObject->xNbElements, 1);
    long i;

    if (d_bKeep != NULL)
    {
        for (i = 0; i < p_stObject->xNbElements; i++)
        {
            const GLI_tdstTexture *p_stTexture = fn_p_stTextureOfElement(p_stObject, i);

            d_bKeep[i] = p_stTexture != NULL && (p_stTexture->ulTextureCaps & (GLI_C_lAlphaTexture | GLI_C_lAddTransparencyTexture)) != 0;
        }
        _p_stSkin->p_stSmooth = GLI_fn_p_stMakeSmoothObject(p_stObject, d_bKeep, GLI_C_lSmoothSegments);
        free(d_bKeep);
    }
    _p_stSkin->bRefused = _p_stSkin->p_stSmooth == NULL;
    if (_p_stSkin->p_stSmooth != NULL)
        GLI_fn_vHwLoadSkin(&_p_stSkin->p_stSmooth->stObject, _p_stSkin->p_stSmooth->d_bOwned, _p_stSkin->xSource);
    fn_vReport(_p_stSkin);
}

GEO_tdstGeometricObject *GLI_fn_p_stGetSkin(GEO_tdstGeometricObject *_p_stObject)
{
    long i;

    if (gs_lRaymanSkin != GLI_C_lSkinSmooth || _p_stObject == NULL)
        return _p_stObject;
    for (i = 0; i < gs_lNbSkins && gs_d_stSkin[i].p_stObject != _p_stObject; i++)
        ;
    if (i == gs_lNbSkins)
        return _p_stObject;
    if (gs_d_stSkin[i].p_stSmooth == NULL && !gs_d_stSkin[i].bRefused)
        fn_vMakeSkin(&gs_d_stSkin[i]);
    return gs_d_stSkin[i].p_stSmooth != NULL ? &gs_d_stSkin[i].p_stSmooth->stObject : _p_stObject;
}

/* the entry of a skin; NULL: the object is none */
static const tdstSkin *fn_p_stFindSkin(const GEO_tdstGeometricObject *_p_stSkin)
{
    long i;

    for (i = 0; gs_lRaymanSkin == GLI_C_lSkinSmooth && i < gs_lNbSkins; i++)
    {
        if (gs_d_stSkin[i].p_stSmooth != NULL && &gs_d_stSkin[i].p_stSmooth->stObject == _p_stSkin)
            return &gs_d_stSkin[i];
    }
    return NULL;
}

const GEO_tdstGeometricObject *GLI_fn_p_stGetSkinned(const GEO_tdstGeometricObject *_p_stObject)
{
    const tdstSkin *p_stSkin = fn_p_stFindSkin(_p_stObject);

    return p_stSkin != NULL ? p_stSkin->p_stObject : _p_stObject;
}

void GLI_fn_vSetSkinColors(struct ISI_tdstColor_ *_d_stDest, const struct ISI_tdstColor_ *_d_stColor, const GEO_tdstGeometricObject *_p_stSkin)
{
    const tdstSkin *p_stSkin = fn_p_stFindSkin(_p_stSkin);
    long i, j;

    for (i = 0; p_stSkin != NULL && i < _p_stSkin->xNbPoints; i++)
    {
        const GLI_tdstSmoothSource *p_stSource = &p_stSkin->p_stSmooth->d_stSource[i];
        MTH_tdxReal xRed = 0.0f, xGreen = 0.0f, xBlue = 0.0f, xAlpha = 0.0f;

        for (j = 0; j < 3; j++)
        {
            const ISI_tdstColor *p_stColor = &_d_stColor[p_stSource->a3_xPoint[j]];

            xRed += p_stSource->a3_xWeight[j] * p_stColor->xRed;
            xGreen += p_stSource->a3_xWeight[j] * p_stColor->xGreen;
            xBlue += p_stSource->a3_xWeight[j] * p_stColor->xBlue;
            xAlpha += p_stSource->a3_xWeight[j] * p_stColor->xAlpha;
        }
        _d_stDest[i].xRed = (ISI_tdxColorComp)xRed;
        _d_stDest[i].xGreen = (ISI_tdxColorComp)xGreen;
        _d_stDest[i].xBlue = (ISI_tdxColorComp)xBlue;
        _d_stDest[i].xAlpha = (ISI_tdxColorComp)xAlpha;
    }
}
