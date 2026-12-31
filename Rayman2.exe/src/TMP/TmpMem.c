#include "GLI/Memory.h"
#include "MMG/CpaMmg.h"

#include <stdlib.h>
#include <string.h>

#include "ERM/CpaError.h"

#include "TMP/ErmTmp.h"
#include "TMP/MmgTmp.h"
#include "TMP/TmpMem.h"

void TMP_fn_vCreateFixMemory(unsigned long _ulSize)
{
 Mmg_M_InitBlock(TMP,E_ucTMPFixMemory,_ulSize);
 TMP_g_ucMemoryBlock = E_ucTMPFixMemory;
}

void TMP_fn_vCreateLevelMemory(unsigned long _ulSize)
{
 Mmg_M_InitBlock(TMP,E_ucTMPLevelMemory,_ulSize);
 TMP_g_ucMemoryBlock = E_ucTMPLevelMemory;
}

/* The level data sets the size of the temporary block for the original textures. Large requests come from the
   C heap, so that larger textures fit. */
#define TMP_C_ulLargeAlloc   0x10000UL
#define TMP_C_lNbLargeAllocs 64

static void *gs_a_p_vLargeAlloc[TMP_C_lNbLargeAllocs];

static void *fn_p_vLargeAlloc(unsigned long ulSize)
{
 long lIndex;

 for (lIndex = 0; lIndex < TMP_C_lNbLargeAllocs; lIndex++)
 {
  if (gs_a_p_vLargeAlloc[lIndex] == NULL)
  {
   gs_a_p_vLargeAlloc[lIndex] = calloc(1, ulSize);
   return gs_a_p_vLargeAlloc[lIndex];
  }
 }
 return NULL;
}

static int fn_bLargeFree(void *p_vPointer)
{
 long lIndex;

 for (lIndex = 0; lIndex < TMP_C_lNbLargeAllocs; lIndex++)
 {
  if (gs_a_p_vLargeAlloc[lIndex] == p_vPointer)
  {
   gs_a_p_vLargeAlloc[lIndex] = NULL;
   free(p_vPointer);
   return 1;
  }
 }
 return 0;
}

/* 0x4B9A98 */
static __inline void *TMP_fnp_vRealMalloc(unsigned long ulSize)
{
 void *p_vPointer = NULL;
 static unsigned char ucDynamicAlloc = FALSE;

 if (ulSize >= TMP_C_ulLargeAlloc && (p_vPointer = fn_p_vLargeAlloc(ulSize)) != NULL)
 {
  return p_vPointer;
 }

 Mmg_M_SetModeAlloc4Ch(TMP,(unsigned char)TMP_g_ucMemoryBlock,C_ucMmgDefaultChannel);

 if (ucDynamicAlloc||(p_vPointer = Mmg_fn_p_vAlloc4Ch(ulSize,C_ucMmgDefaultChannel))==NULL)
 {
  M_TMPWarningError(E_uwTMPMallocFailed);
 }

 memset(p_vPointer,0,ulSize);

 return (p_vPointer);
}

void *TMP_fnp_vMalloc(unsigned long ulSize)
{
 void *Var;

 Var = TMP_fnp_vRealMalloc(ulSize);

 return(Var);
}

void TMP_fn_vFree(void **p_vPointer)
{
 if (*p_vPointer==NULL)
 {
  M_TMPInformationError(E_uwTMPFreeNullPointer);
 }

 if (*p_vPointer != NULL && fn_bLargeFree(*p_vPointer))
 {
  *p_vPointer = NULL;
  return;
 }

 Mmg_M_SetModeAlloc4Ch(TMP,(unsigned char)TMP_g_ucMemoryBlock,C_ucMmgDefaultChannel);

 Mmg_fn_vFree4Ch(*p_vPointer,C_ucMmgDefaultChannel);
 *p_vPointer = NULL;
}
