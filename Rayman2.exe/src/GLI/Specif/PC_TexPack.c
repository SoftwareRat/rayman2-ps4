/* The HD texture pack (docs/DEVIATIONS.md 117): a second container beside Textures.cnt, open as long as that
   one, so that Port Options can change between the two while the game runs. */
#include "cpa_std.h"

#include <stdio.h>
#include <string.h>

#include "FIL/FIL_Pub.h"
#include "GLI/Texture.h"
#include "GLI/Specif/PC_Texture.h"
#include "GLI/Specif/textu_st.h"
#include "GLI/Specif/PC_DisplayMode.h"
#include "GLI/Specif/PC_TexPack.h"

#define C_lNbSlots          1024
#define C_szPackSuffix      "HD"
#define C_lMaxNameLength    260     /* FIL_fn_vOpenConcatFile's buffer */

extern struct GLI_tdstTexture_ *GLI_gs_aDEFTableOfTextureAlreadyRead[C_lNbSlots];
extern unsigned long GLI_gs_aDEFTableOfTextureMemoryChannels[C_lNbSlots];

static struct FIL_tdstConcatFile_ *gs_hPack = NULL;
static long gs_lWanted = 0;     /* the setting */
static long gs_lLoaded = -1;    /* what the textures were last loaded with; -1: none loaded yet */

/* A load changes a texture's capabilities by what its picture holds (alpha), and the next load starts from
   them. The other container's picture has to start from the level data's. */
typedef struct
{
    struct GLI_tdstTexture_ *p_stTexture;
    char                     szFileName[128];
    unsigned long            ulLevelCaps;
    unsigned long            ulLoadedCaps;
} tdstKeptCaps;

static tdstKeptCaps gs_a_stKept[C_lNbSlots];

/* The player puts the pack there, so it may be any file (empty, a zip, a web page); FIL_fn_vOpenConcatFile
   trusts the counts and the length it reads. */
static int fn_bIsContainer(FILE *p_stFile)
{
    unsigned int  ulNumberOfPath, ulNumberOfFile, ulNameLength;
    unsigned char a_ucFlags[3];

    return fread(&ulNumberOfPath, 4, 1, p_stFile) == 1
        && fread(&ulNumberOfFile, 4, 1, p_stFile) == 1
        && fread(a_ucFlags, sizeof(a_ucFlags), 1, p_stFile) == 1
        && fread(&ulNameLength, 4, 1, p_stFile) == 1
        && ulNumberOfPath != 0 && ulNumberOfPath <= 0xFFFF
        && ulNumberOfFile != 0 && ulNumberOfFile <= 0xFFFF
        && ulNameLength < C_lMaxNameLength;
}

void GLI_fn_vOpenTexturePack(const char *p_szTexturesPath)
{
    char        szPath[260];
    const char *p_cDot = strrchr(p_szTexturesPath, '.');
    FILE       *p_stFile;
    int         bContainer;

    GLI_fn_vCloseTexturePack();
    if (p_cDot == NULL || strlen(p_szTexturesPath) + sizeof(C_szPackSuffix) > sizeof(szPath))
        return;
    sprintf(szPath, "%.*s" C_szPackSuffix "%s", (int)(p_cDot - p_szTexturesPath), p_szTexturesPath, p_cDot);
    p_stFile = fopen(szPath, "rb");
    if (p_stFile == NULL)
        return;
    bContainer = fn_bIsContainer(p_stFile);
    fclose(p_stFile);
    if (bContainer)
        gs_hPack = FIL_fn_vOpenConcatFile(szPath);
}

void GLI_fn_vCloseTexturePack(void)
{
    FIL_fn_vCloseConcatFile(&gs_hPack);
}

long GLI_fn_lHasTexturePack(void)
{
    return gs_hPack != NULL;
}

long GLI_fn_lGetHdTextures(void)
{
    return gs_lWanted && gs_hPack != NULL;
}

void GLI_fn_vSetHdTextures(long lHdTextures)
{
    gs_lWanted = lHdTextures != 0;
    if (gs_lLoaded >= 0 && GLI_fn_lGetHdTextures() != gs_lLoaded)
        GLI_fn_vRequestTexturesReload();
}

struct FIL_tdstConcatFile_ *GLI_fn_hContainerOfPicture(struct FIL_tdstConcatFile_ *p_stOriginal, const char *p_szPicture)
{
    unsigned long ulWidth, ulHeight;

    if (gs_lLoaded > 0 && FIL_fn_bGetGFSizeInConcatFile(gs_hPack, p_szPicture, &ulWidth, &ulHeight))
        return gs_hPack;
    return p_stOriginal;
}

static struct GLI_tdstTexture_ *fn_p_stTextureOfSlot(long lSlot)
{
    if (GLI_gs_aDEFTableOfTextureMemoryChannels[lSlot] == GLI_TEXIsUnallocated)
        return NULL;
    return GLI_gs_aDEFTableOfTextureAlreadyRead[lSlot];
}

void GLI_fn_vBeforeTexturesLoad(void)
{
    long lChanged = GLI_fn_lGetHdTextures() != gs_lLoaded;
    long lSlot;

    gs_lLoaded = GLI_fn_lGetHdTextures();
    for (lSlot = 0; lSlot < C_lNbSlots; lSlot++)
    {
        struct GLI_tdstTexture_ *p_stTexture = fn_p_stTextureOfSlot(lSlot);
        tdstKeptCaps            *p_stKept = &gs_a_stKept[lSlot];

        if (p_stTexture != NULL && p_stKept->p_stTexture == p_stTexture
            && p_stKept->ulLoadedCaps == p_stTexture->ulTextureCaps
            && strcmp(p_stKept->szFileName, p_stTexture->szFileName) == 0)
        {
            if (lChanged)
                p_stTexture->ulTextureCaps = p_stKept->ulLevelCaps;
            continue;
        }
        /* a texture just read from the level data */
        p_stKept->p_stTexture = p_stTexture;
        if (p_stTexture == NULL)
            continue;
        strcpy(p_stKept->szFileName, p_stTexture->szFileName);
        p_stKept->ulLevelCaps = p_stTexture->ulTextureCaps;
    }
}

void GLI_fn_vAfterTexturesLoad(void)
{
    long lSlot;

    for (lSlot = 0; lSlot < C_lNbSlots; lSlot++)
    {
        struct GLI_tdstTexture_ *p_stTexture = fn_p_stTextureOfSlot(lSlot);

        if (p_stTexture != NULL)
            gs_a_stKept[lSlot].ulLoadedCaps = p_stTexture->ulTextureCaps;
    }
}
