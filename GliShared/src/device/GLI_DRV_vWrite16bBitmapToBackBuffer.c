/*
 ----------------------------------------------------------------------------------------
  GLI_DRV_vWrite16bBitmapToBackBuffer.c : the 16-bit bitmap blit (loading screens, videos)
  of the drivers whose back buffer the CPU does not reach: the bitmap widened to bytes R, G, B, A,
  drawn by the driver's device layer (vDrawBitmap, bDrawBitmapRows).
 ----------------------------------------------------------------------------------------
 */
#include "GliDX6vf/GliDX6vf.h"
#include "GliDX6vf/GliDX6vf_State.h"
#include "GLI/PixFmt.h"

#include <stdlib.h>
#include <string.h>

/* 565 pixels widened to 8 bits per channel */
static void fn_vWiden565(const unsigned short *p_usSrc, unsigned int *p_ulDst, long lNbPixels)
{
    long i;

    for ( i = 0 ; i < lNbPixels ; i++ )
    {
        unsigned long ulP = p_usSrc[i];
        unsigned long ulR = (ulP >> 11) & 0x1f, ulG = (ulP >> 5) & 0x3f, ulB = ulP & 0x1f;

        ulR = (ulR << 3) | (ulR >> 2);
        ulG = (ulG << 2) | (ulG >> 4);
        ulB = (ulB << 3) | (ulB >> 2);
        p_ulDst[i] = 0xff000000u | (ulB << 16) | (ulG << 8) | ulR;
    }
}

/* The 16-bit bitmap blit redraws a whole loading screen for every progress bar refresh, where
   only the bar's rows change. The last two stretched bitmaps are kept: each new one is compared
   with the one before, and only the rows that differ are widened and sent to the driver's bitmap
   texture, which holds the rest already (same texels as a whole upload). */
static unsigned short *gs_a_d_usStretch[2] = { NULL, NULL };
static long gs_lStretchSize = 0;        /* pixels each buffer holds */
static long gs_lStretchLast = 0;        /* the buffer of the last bitmap drawn */
static long gs_lStretchWidth = 0;       /* its size (0: the texture does not hold it) */
static long gs_lStretchHeight = 0;

/* a new device: its bitmap texture holds nothing yet */
void __cdecl GLI_fn_vForgetStretchedBitmap(void)
{
    gs_lStretchWidth = 0;
}

/* the 16-bit blit through the kept stretches; 0 when the buffers cannot be had (the caller
   then takes the blit's own path) */
static long fn_bWrite16bChangedRows(void *pSrc, long lW, long lH, long lDW, long lDH,
                                    long lDestLeft, long lDestTop, long lDestRight, long lDestBottom)
{
    unsigned short *p_usNew, *p_usOld;
    unsigned int *d_ulRGBA;
    long lNew, lFirst, lLast;

    if ( gs_lStretchSize < lDW * lDH )
    {
        free(gs_a_d_usStretch[0]);
        free(gs_a_d_usStretch[1]);
        gs_a_d_usStretch[0] = (unsigned short *)malloc((size_t)lDW * (size_t)lDH * 2);
        gs_a_d_usStretch[1] = (unsigned short *)malloc((size_t)lDW * (size_t)lDH * 2);
        gs_lStretchSize = lDW * lDH;
        gs_lStretchWidth = 0;
        if ( gs_a_d_usStretch[0] == NULL || gs_a_d_usStretch[1] == NULL )
        {
            free(gs_a_d_usStretch[0]);
            free(gs_a_d_usStretch[1]);
            gs_a_d_usStretch[0] = gs_a_d_usStretch[1] = NULL;
            gs_lStretchSize = 0;
            return 0;
        }
    }
    lNew = 1 - gs_lStretchLast;
    p_usNew = gs_a_d_usStretch[lNew];
    p_usOld = gs_a_d_usStretch[gs_lStretchLast];
    GLD_fn_vBlitStretched16b(lDW, lDH, p_usNew, lDW, lW, lH, pSrc);

    if ( gs_lStretchWidth == lDW && gs_lStretchHeight == lDH )
    {
        for ( lFirst = 0 ; lFirst < lDH ; lFirst++ )
        {
            if ( memcmp(p_usNew + lFirst * lDW, p_usOld + lFirst * lDW, (size_t)lDW * 2) != 0 )
            {
                break;
            }
        }
        for ( lLast = lDH - 1 ; lLast > lFirst ; lLast-- )
        {
            if ( memcmp(p_usNew + lLast * lDW, p_usOld + lLast * lDW, (size_t)lDW * 2) != 0 )
            {
                break;
            }
        }
        d_ulRGBA = NULL;
        if ( lFirst < lDH )
        {
            d_ulRGBA = (unsigned int *)malloc((size_t)lDW * (size_t)(lLast - lFirst + 1) * 4);
        }
        if ( lFirst == lDH || d_ulRGBA != NULL )
        {
            long lNbRows = (lFirst < lDH) ? lLast - lFirst + 1 : 0;
            long bDrawn;

            if ( lNbRows > 0 )
            {
                fn_vWiden565(p_usNew + lFirst * lDW, d_ulRGBA, lDW * lNbRows);
            }
            bDrawn = GLI_g_p_stDevice->bDrawBitmapRows(d_ulRGBA, lDW, lDH, lFirst, lNbRows,
                                            lDestLeft, lDestTop, lDestRight, lDestBottom);
            free(d_ulRGBA);
            if ( bDrawn )
            {
                gs_lStretchLast = lNew;
                return 1;
            }
        }
    }

    /* the whole bitmap */
    gs_lStretchWidth = 0;
    d_ulRGBA = (unsigned int *)malloc((size_t)lDW * (size_t)lDH * 4);
    if ( d_ulRGBA == NULL )
    {
        return 1;
    }
    fn_vWiden565(p_usNew, d_ulRGBA, lDW * lDH);
    GLI_g_p_stDevice->vDrawBitmap(d_ulRGBA, lDW, lDH, lDestLeft, lDestTop, lDestRight, lDestBottom);
    free(d_ulRGBA);
    gs_lStretchLast = lNew;
    gs_lStretchWidth = lDW;
    gs_lStretchHeight = lDH;
    return 1;
}

/*
 ----------------------------------------------------------------------------------------
  Description : a bitmap into the back buffer (loading screens, videos). Direct3D 6: in a
                32-bit mode the source is 24-bit (B, G, R) copied to the top left corner;
                in a 16-bit mode a 565 source stretched over the destination rectangle by
                the engine's BlitStretched16b. Here the same pixels, drawn as a quad.
 ----------------------------------------------------------------------------------------
 */
void __cdecl
GLI_DRV_vWrite16bBitmapToBackBuffer(void *pSrc, long lW, long lH,
                                    long lDestLeft, long lDestTop,
                                    long lDestRight, long lDestBottom)
{
    unsigned int *d_ulRGBA;
    long lDW, lDH, i;

    if ( GLI_g_SavedBpp == 0x20 )
    {
        const unsigned char *p_ucSrc = (const unsigned char *)pSrc;

        d_ulRGBA = (unsigned int *)malloc((size_t)lW * (size_t)lH * 4);
        if ( d_ulRGBA == NULL )
        {
            return;
        }
        for ( i = 0 ; i < lW * lH ; i++ )
        {
            d_ulRGBA[i] = 0xff000000u | ((unsigned long)p_ucSrc[0] << 16) |
                          ((unsigned long)p_ucSrc[1] << 8) | (unsigned long)p_ucSrc[2];
            p_ucSrc += 3;
        }
        GLI_g_p_stDevice->vDrawBitmap(d_ulRGBA, lW, lH, 0, 0, lW - 1, lH - 1);
        free(d_ulRGBA);
        gs_lStretchWidth = 0;   /* the bitmap texture holds this bitmap now */
        return;
    }

    lDW = (lDestRight - lDestLeft) + 1;
    lDH = (lDestBottom - lDestTop) + 1;
    if ( lDW <= 0 || lDH <= 0 )
    {
        return;
    }
    if ( fn_bWrite16bChangedRows(pSrc, lW, lH, lDW, lDH, lDestLeft, lDestTop, lDestRight, lDestBottom) )
    {
        return;
    }
    d_ulRGBA = (unsigned int *)malloc((size_t)lDW * (size_t)lDH * 4);
    if ( d_ulRGBA == NULL )
    {
        return;
    }
    /* the engine stretches the 565 source into the 16-bit buffer (first half of the
       32-bit one, as wide as the destination), then each pixel is widened to 8 bits (from the
       last, so that no 16-bit pixel is overwritten before it is read) */
    GLD_fn_vBlitStretched16b(lDW, lDH, (unsigned short *)d_ulRGBA, lDW, lW, lH, pSrc);
    for ( i = lDW * lDH - 1 ; i >= 0 ; i-- )
    {
        fn_vWiden565((unsigned short *)d_ulRGBA + i, d_ulRGBA + i, 1);
    }
    GLI_g_p_stDevice->vDrawBitmap(d_ulRGBA, lDW, lDH, lDestLeft, lDestTop, lDestRight, lDestBottom);
    free(d_ulRGBA);
}
