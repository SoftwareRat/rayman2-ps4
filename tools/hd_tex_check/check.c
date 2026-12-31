/* Checks for textures larger than the level data says (docs/DEVIATIONS.md 116), without game data:
   FIL_fn_bGetGFSizeInConcatFile, the picture decode's bounds and the temporary memory's large requests.
   tools/hd_tex_check.py writes the container and builds this with the engine's own files. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FIL/FIL_Pub.h"
#include "TMP/TmpMem.h"

extern long g_lPoolRequests;     /* tools/hd_tex_check/engine.c */
void *TMP_fnp_vMalloc(unsigned long ulSize);
void TMP_fn_vFree(void **p_vPointer);
static int gs_iFailed = 0;

static void fn_vCheck(int bOk, const char *szWhat)
{
    printf("%s  %s\n", bOk ? "ok    " : "FAILED", szWhat);
    if (!bOk)
        gs_iFailed++;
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
    return gs_iFailed != 0;
}
