/* Checks for textures larger than the level data says and for the HD texture pack (docs/DEVIATIONS.md 116,
   117), without game data: FIL_fn_bGetGFSizeInConcatFile, the picture decode's bounds, the temporary memory's
   large requests and GLI/Specif/PC_TexPack.c.
   tools/hd_tex_check.py writes the container and builds this with the engine's own files. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FIL/FIL_Pub.h"
#include "TMP/TmpMem.h"
#include "GLI/Texture.h"
#include "GLI/Specif/PC_Texture.h"
#include "GLI/Specif/textu_st.h"
#include "GLI/Specif/PC_TexPack.h"

extern long g_lPoolRequests;     /* tools/hd_tex_check/engine.c */
extern long g_lReloadRequests;
extern struct GLI_tdstTexture_ *GLI_gs_aDEFTableOfTextureAlreadyRead[1024];
extern unsigned long GLI_gs_aDEFTableOfTextureMemoryChannels[1024];
void *TMP_fnp_vMalloc(unsigned long ulSize);
void TMP_fn_vFree(void **p_vPointer);
static int gs_iFailed = 0;

static void fn_vCheck(int bOk, const char *szWhat)
{
    printf("%s  %s\n", bOk ? "ok    " : "FAILED", szWhat);
    if (!bOk)
        gs_iFailed++;
}

/* A load as GLI_vComputeTextures does one: the picture gives or takes the alpha capability */
static void fn_vLoad(GLI_tdstTexture *p_stTexture, unsigned long ulCapsAfter)
{
    GLI_fn_vBeforeTexturesLoad();
    p_stTexture->ulTextureCaps = ulCapsAfter;
    GLI_fn_vAfterTexturesLoad();
}

/* szFile: Textures.cnt's path; the pack beside it has big.gf only */
static void fn_vCheckPack(const char *szFile)
{
    FIL_tdxHandleToConcatFile hOriginal = FIL_fn_vOpenConcatFile((char *)szFile);
    static GLI_tdstTexture stTexture;
    static const char *const a_szBad[] = { "Empty.cnt", "Page.cnt" };
    static const char *const a_szBadWhat[] = { "an empty file is no pack", "a web page is no pack" };
    char szBad[260];
    long i;

    for (i = 0; i < 1024; i++)
        GLI_gs_aDEFTableOfTextureMemoryChannels[i] = GLI_TEXIsUnallocated;
    GLI_gs_aDEFTableOfTextureMemoryChannels[3] = 0;
    GLI_gs_aDEFTableOfTextureAlreadyRead[3] = (struct GLI_tdstTexture_ *)&stTexture;
    strcpy(stTexture.szFileName, "dir\\big.tga");
    stTexture.ulTextureCaps = GLI_C_lTGATexture | GLI_C_lAddTransparencyTexture;

    GLI_fn_vOpenTexturePack("no/such/Textures.cnt");
    GLI_fn_vSetHdTextures(1);
    fn_vCheck(!GLI_fn_lHasTexturePack() && !GLI_fn_lGetHdTextures(), "no pack: the setting stays off");
    GLI_fn_vSetHdTextures(0);

    for (i = 0; i < 2; i++)
    {
        sprintf(szBad, "%.*s%s", (int)(strrchr(szFile, '.') - szFile), szFile, a_szBad[i]);
        GLI_fn_vOpenTexturePack(szBad);
        fn_vCheck(!GLI_fn_lHasTexturePack(), a_szBadWhat[i]);
    }

    GLI_fn_vOpenTexturePack(szFile);
    fn_vCheck(GLI_fn_lHasTexturePack() && !GLI_fn_lGetHdTextures(), "the pack is found and off");
    GLI_fn_vSetHdTextures(1);
    fn_vCheck(g_lReloadRequests == 0, "set before the first load: nothing to load again");
    GLI_fn_vSetHdTextures(0);
    fn_vLoad(&stTexture, stTexture.ulTextureCaps);
    fn_vCheck(GLI_fn_hContainerOfPicture(hOriginal, "dir\\big.gf") == hOriginal, "off: the original's picture");

    GLI_fn_vSetHdTextures(1);
    fn_vCheck(g_lReloadRequests == 1 && GLI_fn_hContainerOfPicture(hOriginal, "dir\\big.gf") == hOriginal,
              "a change asks for a load and waits for it");
    fn_vLoad(&stTexture, GLI_C_lTGATexture | GLI_C_lAlphaTexture);
    fn_vCheck(GLI_fn_hContainerOfPicture(hOriginal, "dir\\big.gf") != hOriginal, "on: the pack's picture");
    fn_vCheck(GLI_fn_hContainerOfPicture(hOriginal, "dir\\overrun.gf") == hOriginal, "a picture the pack lacks: the original's");
    GLI_fn_vBeforeTexturesLoad();
    fn_vCheck(stTexture.ulTextureCaps == (GLI_C_lTGATexture | GLI_C_lAlphaTexture), "a load without a change keeps the capabilities");
    GLI_fn_vAfterTexturesLoad();

    GLI_fn_vSetHdTextures(0);
    GLI_fn_vBeforeTexturesLoad();
    fn_vCheck(stTexture.ulTextureCaps == (GLI_C_lTGATexture | GLI_C_lAddTransparencyTexture),
              "switched back: the level data's capabilities");
    GLI_fn_vAfterTexturesLoad();

    /* another level's texture in the same place */
    strcpy(stTexture.szFileName, "dir\\other.tga");
    stTexture.ulTextureCaps = GLI_C_lTGATexture | GLI_C_lNZTexture;
    GLI_fn_vSetHdTextures(1);
    GLI_fn_vBeforeTexturesLoad();
    fn_vCheck(stTexture.ulTextureCaps == (GLI_C_lTGATexture | GLI_C_lNZTexture), "a new texture keeps its own capabilities");
    GLI_fn_vAfterTexturesLoad();

    GLI_fn_vCloseTexturePack();
    fn_vCheck(!GLI_fn_lHasTexturePack(), "the pack is closed");
    FIL_fn_vCloseConcatFile(&hOriginal);
}

int main(int argc, char **argv)
{
    FIL_tdxHandleToConcatFile hFile;
    FIL_tdstGF    stGF;
    unsigned long ulWidth = 0, ulHeight = 0;
    unsigned char *p_ucBitMap;
    void          *p_vLarge, *p_vSmall;
    long           lBefore, i;
    char           szName[260];

    if (argc != 2 || (hFile = FIL_fn_vOpenConcatFile(argv[1])) == NULL)
        return 2;

    fn_vCheck(FIL_fn_bGetGFSizeInConcatFile(hFile, "dir\\big.gf", &ulWidth, &ulHeight) && ulWidth == 512 && ulHeight == 256,
              "size of a picture");
    fn_vCheck(FIL_fn_bGetGFSizeInConcatFile(hFile, "DIR/Big.gf", &ulWidth, &ulHeight) && ulWidth == 512,
              "slash and case of the name do not matter");
    fn_vCheck(!FIL_fn_bGetGFSizeInConcatFile(hFile, "other\\big.gf", &ulWidth, &ulHeight), "same name in another folder: not found");
    fn_vCheck(!FIL_fn_bGetGFSizeInConcatFile(hFile, "dir\\none.gf", &ulWidth, &ulHeight), "missing picture: not found");
    fn_vCheck(!FIL_fn_bGetGFSizeInConcatFile(hFile, "dir\\short.gf", &ulWidth, &ulHeight), "file shorter than a header: not found");
    fn_vCheck(!FIL_fn_bGetGFSizeInConcatFile(NULL, "dir\\big.gf", &ulWidth, &ulHeight), "no container: not found");

    strcpy(szName, "dir\\big.gf");
    FIL_fn_vLoadGFFromConcatFileWithoutInvertPicture(hFile, "", szName, &stGF);
    p_ucBitMap = stGF.p_ucBitMap;
    fn_vCheck(p_ucBitMap != NULL && p_ucBitMap[0] == 10 && p_ucBitMap[1] == 20 && p_ucBitMap[512 * 256 * 3 - 1] == 30,
              "the picture's pixels");
    FIL_fn_vFreeBMP(&p_ucBitMap);

    strcpy(szName, "dir\\overrun.gf");      /* a run of 255 in a picture of 4 pixels: the address sanitizer watches */
    FIL_fn_vLoadGFFromConcatFileWithoutInvertPicture(hFile, "", szName, &stGF);
    p_ucBitMap = stGF.p_ucBitMap;
    fn_vCheck(p_ucBitMap != NULL && p_ucBitMap[0] == 7 && p_ucBitMap[11] == 7, "a run past the picture's end is cut");
    FIL_fn_vFreeBMP(&p_ucBitMap);
    FIL_fn_vCloseConcatFile(&hFile);

    lBefore = g_lPoolRequests;
    p_vLarge = TMP_fnp_vMalloc(0x10000);
    for (i = 0; i < 0x10000 && ((unsigned char *)p_vLarge)[i] == 0; i++)
        ;
    fn_vCheck(g_lPoolRequests == lBefore && i == 0x10000, "a large request leaves the block alone and is zeroed");
    p_vSmall = TMP_fnp_vMalloc(0xFFFF);
    fn_vCheck(g_lPoolRequests == lBefore + 1, "a small request comes from the block");
    TMP_fn_vFree(&p_vLarge);
    fn_vCheck(p_vLarge == NULL && g_lPoolRequests == lBefore + 1, "the large one is freed on its own");
    TMP_fn_vFree(&p_vSmall);
    fn_vCheck(p_vSmall == NULL && g_lPoolRequests == lBefore, "the small one goes back to the block");
    fn_vCheckPack(argv[1]);
    return gs_iFailed != 0;
}
