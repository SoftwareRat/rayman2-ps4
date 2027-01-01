/*
 ----------------------------------------------------------------------------------------
  mtl_tex.m : textures of the Metal driver: the engine's textures into Metal's, their texels
  packed and widened as tex_convert.c does it (format choice, colour key).
 ----------------------------------------------------------------------------------------
 */
#include "GliMTLvf/GliMTLvf.h"
#include "PRF.h"
#include "GLI.h"
#include "GliDX6vf/GLI_TexConvert.h"

#include <stdlib.h>
#include <string.h>

long __cdecl GLI_fn_bCreateMTLTexture(GLI_tdstMTLTexture *p_stTexture, long lWidth, long lHeight, long lNbLevels)
{
    @autoreleasepool
    {
        MTLTextureDescriptor *p_stDescriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm
                                                                     width:(NSUInteger)lWidth height:(NSUInteger)lHeight mipmapped:NO];

        p_stDescriptor.mipmapLevelCount = (NSUInteger)lNbLevels;
        p_stDescriptor.usage = MTLTextureUsageShaderRead;
        /* the card's own layout, and its own memory where it has some; filled by the CPU before it is drawn with */
        p_stDescriptor.storageMode = MTLStorageModeManaged;
        p_stTexture->hTexture = [GLI_g_hMTLDevice newTextureWithDescriptor:p_stDescriptor];
    }
    p_stTexture->lWidth = lWidth;
    p_stTexture->lHeight = lHeight;
    return p_stTexture->hTexture != nil;
}

void __cdecl GLI_fn_vFillMTLTexture(GLI_tdstMTLTexture *p_stTexture, long lLevel, long lWidth, long lHeight, const unsigned int *p_ulTexels)
{
    [p_stTexture->hTexture replaceRegion:MTLRegionMake2D(0, 0, (NSUInteger)lWidth, (NSUInteger)lHeight) mipmapLevel:(NSUInteger)lLevel
                               withBytes:p_ulTexels bytesPerRow:(NSUInteger)lWidth * 4];
}

void __cdecl GLI_fn_vDestroyMTLTexture(GLI_tdstMTLTexture *p_stTexture)
{
    [p_stTexture->hTexture release];
    p_stTexture->hTexture = nil;
}

/*
 ----------------------------------------------------------------------------------------
  Description : every texture the engine has read, into Metal (Direct3D 6: a surface per
                texture in the selected format, its mip levels, then Load into the device)
 ----------------------------------------------------------------------------------------
 */
void __cdecl GLI_MTL_DRV_vDownLoadTextures(long bRestore, long lTextureMode, int bReloading)
{
    tdstGliCaps *p_stCaps = &GLI_g_stCaps;
    unsigned long ulProgressStep = (unsigned long)GLI_gs_lNumberOfTextureToCreate / 10;
    unsigned long ulProgressNext = ulProgressStep;
    long bUseMipMap = (p_stCaps->ulTextureCaps & E_TEX_SupportMipMap) != 0;
    long lSlot;

    (void)bRestore;
    (void)lTextureMode;     /* where the Direct3D 6 driver puts its surfaces */

    if ( GLI_g_hMTLDevice == nil )
    {
        return;
    }
    PRF_fn_vStartChrono(PRF_C_ulFctDrvTexture, PRF_C_pvMisc);

    for ( lSlot = 0 ; lSlot < C_lNbSlots ; lSlot++ )
    {
        unsigned char *p_ucTexture;
        GLI_tdstMTLTexture *p_stMTLTexture;
        tdstPixelFormat stFormat;
        unsigned int *d_ulPixels;
        long lWidth, lHeight, lLevels, lLevel;
        unsigned char *p_ucColorTable = NULL;
        const unsigned char *p_ucKey, *p_ucSource;
        float *d_xRelief;       /* NULL while Modern graphics is off */

        if ( GLI_gs_aDEFTableOfTextureMemoryChannels[lSlot] == C_ulSlotEmpty )
        {
            continue;
        }
        p_ucTexture = (unsigned char *)GLI_gs_aDEFTableOfTextureAlreadyRead[lSlot];
        if ( p_ucTexture == NULL )
        {
            continue;
        }

        GLI_xLoadTextureInTexelField((struct GLI_tdstTexture_ *)p_ucTexture, GLI_gs_p_ConvertBufferMipMapping, bReloading);

        GLI_vSelectPixelFormatForTexture(M_TexUL(p_ucTexture, C_lTexCaps), &stFormat);
        lWidth = M_TexUW(p_ucTexture, C_lTexWidth);
        lHeight = M_TexUW(p_ucTexture, C_lTexHeight);
        lLevels = (bUseMipMap && *(long *)(p_ucTexture + C_lTexNbLod) != 0)
                  ? *(long *)(p_ucTexture + C_lTexNbLod) : 0;
        if ( M_TexUL(p_ucTexture, C_lTexCaps) & C_ulTexPaletteTexture )
        {
            p_ucColorTable = *(unsigned char **)(p_ucTexture + C_lTexColorTable);
        }

        d_ulPixels = (unsigned int *)malloc((size_t)lWidth * (size_t)lHeight * 4);
        p_stMTLTexture = (GLI_tdstMTLTexture *)calloc(1, sizeof(GLI_tdstMTLTexture));
        if ( d_ulPixels == NULL || p_stMTLTexture == NULL
             || !GLI_fn_bCreateMTLTexture(p_stMTLTexture, lWidth, lHeight, lLevels + 1) )
        {
            free(d_ulPixels);
            free(p_stMTLTexture);
            GLI_vTextureLoadError(p_ucTexture, 0, "Create surface failed");
            continue;
        }
        p_stMTLTexture->lSlot = lSlot;
        p_stMTLTexture->bAlphaFormat = stFormat.ulAMask != 0;
        p_ucKey = (M_TexUL(p_ucTexture, C_lTexCaps) & C_ulTexNZTexture) ? p_ucTexture + C_lTexChromaKey : NULL;
        p_ucSource = *(const unsigned char **)(p_ucTexture + C_lTexBitmap);
        GLI_fn_vMakeTextureLook(&p_stMTLTexture->stLook, (const struct GLI_tdstTexture_ *)p_ucTexture, p_ucSource, lWidth, lHeight,
                                p_stMTLTexture->bAlphaFormat, p_ucKey);
        d_xRelief = GLI_fn_d_xMakeRelief((const struct GLI_tdstTexture_ *)p_ucTexture, p_ucSource, lWidth, lHeight, p_ucKey, &p_stMTLTexture->stLook.stRelief);

        GLI_fn_vConvertTextureLevel(*(unsigned int **)(p_ucTexture + C_lTexBitmap), d_ulPixels, lWidth,
                                    lHeight, &stFormat, p_ucTexture);
        if ( d_xRelief != NULL )
        {
            GLI_fn_vStoreRelief(d_ulPixels, d_xRelief, lWidth, lHeight);
        }
        GLI_fn_vFillMTLTexture(p_stMTLTexture, 0, lWidth, lHeight, d_ulPixels);

        /* mip levels: the engine halves its conversion buffer in place, level by level */
        for ( lLevel = 1 ; lLevel <= lLevels ; lLevel++ )
        {
            if ( p_ucColorTable != NULL )
            {
                GLI_vDivideBitmapSurfaceBy2Palette(GLI_gs_p_ConvertBufferMipMapping, p_ucColorTable, lHeight, lWidth);
            }
            else if ( M_TexUL(p_ucTexture, C_lTexCaps) & C_ulTexNZTexture )
            {
                GLI_vDivideBitmapSurfaceBy2NonZero(GLI_gs_p_ConvertBufferMipMapping, GLI_gs_p_ConvertBufferMipMapping,
                                                    lHeight, lWidth, M_TexUL(p_ucTexture, C_lTexChromaKey));
            }
            else
            {
                GLI_vDivideBitmapSurfaceBy2(GLI_gs_p_ConvertBufferMipMapping, GLI_gs_p_ConvertBufferMipMapping,
                                             lHeight, lWidth);
            }
            if ( d_xRelief != NULL )
            {
                GLI_fn_vHalveRelief(d_xRelief, lWidth, lHeight);
            }
            lWidth = lWidth > 1 ? lWidth >> 1 : 1;
            lHeight = lHeight > 1 ? lHeight >> 1 : 1;
            GLI_fn_vConvertTextureLevel((const unsigned int *)GLI_gs_p_ConvertBufferMipMapping, d_ulPixels,
                                        lWidth, lHeight, &stFormat, p_ucTexture);
            if ( d_xRelief != NULL )
            {
                GLI_fn_vStoreRelief(d_ulPixels, d_xRelief, lWidth, lHeight);
            }
            GLI_fn_vFillMTLTexture(p_stMTLTexture, lLevel, lWidth, lHeight, d_ulPixels);
        }
        free(d_ulPixels);
        free(d_xRelief);

        *(GLI_tdstMTLTexture **)(p_ucTexture + C_lTexSpecParam) = p_stMTLTexture;
        M_TexI(p_ucTexture, C_lTexAvailable) = 1;

        if ( (unsigned long)lSlot >= ulProgressNext )
        {
            VIG_fn_vAddToProgressBar(1);
            ulProgressNext += ulProgressStep;
        }
    }
    PRF_fn_vStopChrono(PRF_C_ulFctDrvTexture, PRF_C_pvMisc);
}

void __cdecl GLI_MTL_DRV_vUnLoadTextures(void)
{
    long lSlot;

    GLI_MTL_fn_vSetTexture(0, NULL);
    for ( lSlot = 0 ; lSlot < C_lNbSlots ; lSlot++ )
    {
        unsigned char *p_ucTexture;
        GLI_tdstMTLTexture *p_stMTLTexture;

        if ( GLI_gs_aDEFTableOfTextureMemoryChannels[lSlot] == C_ulSlotEmpty )
        {
            continue;
        }
        p_ucTexture = (unsigned char *)GLI_gs_aDEFTableOfTextureAlreadyRead[lSlot];
        if ( p_ucTexture == NULL || M_TexI(p_ucTexture, C_lTexAvailable) == 0 )
        {
            continue;
        }
        p_stMTLTexture = *(GLI_tdstMTLTexture **)(p_ucTexture + C_lTexSpecParam);
        if ( p_stMTLTexture != NULL )
        {
            GLI_fn_vDestroyMTLTexture(p_stMTLTexture);
            GLI_fn_vFreeTextureLook(&p_stMTLTexture->stLook);
            free(p_stMTLTexture);
            *(GLI_tdstMTLTexture **)(p_ucTexture + C_lTexSpecParam) = NULL;
            M_TexI(p_ucTexture, C_lTexAvailable) = 0;
        }
    }
}
