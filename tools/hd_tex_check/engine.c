/* What PC_ConcatFile.c, TmpMem.c and PC_TexPack.c need of the engine, for tools/hd_tex_check: the temporary block is the
   C heap, with its requests counted. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "FIL/FIL_Pub.h"
#include "MMG/CpaMmg.h"
#include "ERM/CpaError.h"

long g_lPoolRequests = 0;       /* requests to the block that are not freed yet */

void *fn_p_vGenAlloc(unsigned long ulSize, unsigned char ucChannel)
{
    (void)ucChannel;
    g_lPoolRequests++;
    return malloc(ulSize);
}

void fn_vGenFree(void *p_vMemBlock, unsigned char ucChannel)
{
    (void)ucChannel;
    g_lPoolRequests--;
    free(p_vMemBlock);
}

unsigned char g_ucTMPModuleId, g_ucFILModuleId, TMP_g_ucMemoryBlock;
struct tdstBlockInfoPriv_ *g_a_p_stMmgModuleBlocksInfo[C_ucNbOfMaxModule];

void Mmg_fn_v_SetModeAlloc(unsigned char ucModuleId, unsigned char ucNewMode, unsigned char ucChannel)
{
    (void)ucModuleId; (void)ucNewMode; (void)ucChannel;
}

unsigned long FIL_fn_ulGetFileSize(char *p_szFileName)
{
    (void)p_szFileName;
    return 0;       /* a picture that is not in the container is not on the disk either */
}

struct GLI_tdstTexture_ *GLI_gs_aDEFTableOfTextureAlreadyRead[1024];
unsigned long GLI_gs_aDEFTableOfTextureMemoryChannels[1024];
long g_lReloadRequests = 0;

void GLI_fn_vRequestTexturesReload(void)
{
    g_lReloadRequests++;
}

/* only named by functions the check does not call */
#define M_UNUSED(_szName) \
    void szNever_##_szName(void) __asm__(M_SYMBOL(_szName)); \
    void szNever_##_szName(void) { fprintf(stderr, #_szName " called\n"); abort(); }
#ifdef __APPLE__
#define M_SYMBOL(_szName) "_" #_szName
#else
#define M_SYMBOL(_szName) #_szName
#endif

M_UNUSED(Mmg_fn_vInitSpecificBlock)
M_UNUSED(FIL_fn_bValidatePath)
M_UNUSED(Erm_fn_ClearLastError)
M_UNUSED(Erm_fn_v_UpdateLastError)
