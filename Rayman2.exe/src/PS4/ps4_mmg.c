/*
 =======================================================================================
  Name        : ps4_mmg.c
  Description : Native PlayStation 4 recursive MMG lock and thread ID (pthreads)
 =======================================================================================
 */
#if defined(PS4)

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "MMG/Specif/PC_CpaMmg.h"
#include "MMG/CpaMmg.h"

struct SDL_Mutex
{
    pthread_mutex_t stMutex;
};

void __cdecl MMG_fn_vCreateCriticalSection(void)
{
    struct SDL_Mutex *p_stLock;
    /* OpenOrbis <bits/alltypes.h> defines pthread_mutexattr_t as 4 bytes, whereas
       Sony Orbis libkernel writes an 8-byte pointer. Pad to 32 bytes to prevent
       corrupting saved registers on the stack. */
    union
    {
        pthread_mutexattr_t stAttr;
        void               *p_vOrbisPtr;
        uint64_t            a_ullPad[4];
    } uAttr;

    if ( g_csMmg != NULL )
    {
        return;
    }
    p_stLock = (struct SDL_Mutex *)calloc(1, sizeof(struct SDL_Mutex));
    if ( p_stLock == NULL )
    {
        return;
    }
    memset(&uAttr, 0, sizeof(uAttr));
    pthread_mutexattr_init(&uAttr.stAttr);
    pthread_mutexattr_settype(&uAttr.stAttr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&p_stLock->stMutex, &uAttr.stAttr);
    pthread_mutexattr_destroy(&uAttr.stAttr);
    g_csMmg = p_stLock;
}

void __cdecl MMG_fn_vEnterCriticalSection(void)
{
    if ( g_csMmg != NULL )
    {
        pthread_mutex_lock(&g_csMmg->stMutex);
    }
}

void __cdecl MMG_fn_vLeaveCriticalSection(void)
{
    if ( g_csMmg != NULL )
    {
        pthread_mutex_unlock(&g_csMmg->stMutex);
    }
}

void __cdecl MMG_fn_vDeleteCriticalSection(void)
{
    if ( g_csMmg != NULL )
    {
        pthread_mutex_destroy(&g_csMmg->stMutex);
        free(g_csMmg);
        g_csMmg = NULL;
    }
}

unsigned long __cdecl MMG_fn_ulGetCurrentThreadId(void)
{
    return (unsigned long)(uintptr_t)pthread_self();
}

#endif /* PS4 */
