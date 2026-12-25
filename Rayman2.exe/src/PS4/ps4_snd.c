/*
 =======================================================================================
  Name        : ps4_snd.c
  Description : Native PlayStation 4 sound module synchronization and threading (pthreads)
 =======================================================================================
 */
#if defined(PS4)

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include <orbis/libkernel.h>

#include "SND/sdl_snd.h"
#include "PS4/ps4_platform.h"

#define C_ulAllPcmFormats       0xFFF

typedef struct SND_tdstWaitableSnd_
{
    int           bEvent;       /* 0: recursive lock, 1: manual-reset event */
    unsigned long ulOwner;      /* lock: owner thread id (0: free) */
    unsigned long ulDepth;      /* lock: recursion depth */
    int           bSet;         /* event: signaled */
} SND_tdstWaitableSnd;

typedef struct SND_tdstThreadSnd_
{
    SND_tdpfnThreadProcSnd pfnProc;
    void                  *pvParam;
} SND_tdstThreadSnd;

static pthread_mutex_t gs_stGuard;
static pthread_cond_t  gs_stChanged;
static int             gs_bSyncInited = 0;

static void fn_vEnsureSync(void)
{
    if ( !gs_bSyncInited )
    {
        pthread_mutex_init(&gs_stGuard, NULL);
        pthread_cond_init(&gs_stChanged, NULL);
        gs_bSyncInited = 1;
    }
}

static void *fn_hCreateWaitable(int bEvent, unsigned long ulOwner)
{
    SND_tdstWaitableSnd *p_stObject = (SND_tdstWaitableSnd *)calloc(1, sizeof(SND_tdstWaitableSnd));

    if ( p_stObject == NULL )
        return NULL;
    p_stObject->bEvent = bEvent;
    p_stObject->ulOwner = ulOwner;
    p_stObject->ulDepth = (ulOwner != 0) ? 1 : 0;
    return p_stObject;
}

static int fn_bTakeWaitable(SND_tdstWaitableSnd *p_stObject, unsigned long ulThread)
{
    if ( p_stObject->bEvent )
        return p_stObject->bSet;
    if ( p_stObject->ulDepth != 0 && p_stObject->ulOwner != ulThread )
        return 0;
    p_stObject->ulOwner = ulThread;
    p_stObject->ulDepth++;
    return 1;
}

void *SND_fn_hCreateLockSnd(int bOwned)
{
    return fn_hCreateWaitable(0, bOwned ? SND_fn_ulGetCurrentThreadIdSnd() : 0);
}

int SND_fn_bReleaseLockSnd(void *hLock)
{
    SND_tdstWaitableSnd *p_stLock = (SND_tdstWaitableSnd *)hLock;
    int bDone = 0;

    if ( p_stLock == NULL )
        return 0;
    fn_vEnsureSync();
    pthread_mutex_lock(&gs_stGuard);
    if ( p_stLock->ulDepth != 0 && p_stLock->ulOwner == SND_fn_ulGetCurrentThreadIdSnd() )
    {
        if ( --p_stLock->ulDepth == 0 )
            p_stLock->ulOwner = 0;
        bDone = 1;
    }
    pthread_cond_broadcast(&gs_stChanged);
    pthread_mutex_unlock(&gs_stGuard);
    return bDone;
}

int SND_fn_bDeleteLockSnd(void *hLock)
{
    if ( hLock == NULL )
        return 0;
    free(hLock);
    return 1;
}

void *SND_fn_hCreateManualEventSnd(void)
{
    return fn_hCreateWaitable(1, 0);
}

static int fn_bSetEventState(void *hEvent, int bSet)
{
    if ( hEvent == NULL )
        return 0;
    fn_vEnsureSync();
    pthread_mutex_lock(&gs_stGuard);
    ((SND_tdstWaitableSnd *)hEvent)->bSet = bSet;
    pthread_cond_broadcast(&gs_stChanged);
    pthread_mutex_unlock(&gs_stGuard);
    return 1;
}

int SND_fn_bSetEventSnd(void *hEvent)
{
    return fn_bSetEventState(hEvent, 1);
}

int SND_fn_bResetEventSnd(void *hEvent)
{
    return fn_bSetEventState(hEvent, 0);
}

int SND_fn_bDeleteEventSnd(void *hEvent)
{
    return SND_fn_bDeleteLockSnd(hEvent);
}

static void fn_vAddTimeout(struct timespec *p_stTs, unsigned long ulRemainingMs)
{
    struct timespec stNow;
    uint64_t        ullNs;

    clock_gettime(CLOCK_REALTIME, &stNow);
    ullNs = (uint64_t)stNow.tv_nsec + (uint64_t)(ulRemainingMs % 1000UL) * 1000000ULL;
    p_stTs->tv_sec = stNow.tv_sec + (time_t)(ulRemainingMs / 1000UL) + (time_t)(ullNs / 1000000000ULL);
    p_stTs->tv_nsec = (long)(ullNs % 1000000000ULL);
}

unsigned long SND_fn_ulWaitAnySnd(unsigned long ulNb, void **a_hObjects, unsigned long ulMs)
{
    unsigned long ulThread = SND_fn_ulGetCurrentThreadIdSnd();
    uint64_t      ullStart = PS4_fn_ullGetTicksMs();
    uint64_t      ullElapsed;
    unsigned long ulIndex;

    fn_vEnsureSync();
    pthread_mutex_lock(&gs_stGuard);
    for ( ;; )
    {
        for ( ulIndex = 0 ; ulIndex < ulNb ; ulIndex++ )
        {
            if ( a_hObjects[ulIndex] != NULL
                 && fn_bTakeWaitable((SND_tdstWaitableSnd *)a_hObjects[ulIndex], ulThread) )
            {
                pthread_mutex_unlock(&gs_stGuard);
                return ulIndex;
            }
        }
        if ( ulMs == SND_C_ulWaitForeverSnd )
        {
            pthread_cond_wait(&gs_stChanged, &gs_stGuard);
            continue;
        }
        ullElapsed = PS4_fn_ullGetTicksMs() - ullStart;
        if ( ullElapsed >= ulMs )
            break;
        {
            struct timespec stDeadline;
            unsigned long   ulRem = (unsigned long)(ulMs - ullElapsed);
            int             iRc;
            if ( ulRem > 50UL )
                ulRem = 50UL;
            fn_vAddTimeout(&stDeadline, ulRem);
            iRc = pthread_cond_timedwait(&gs_stChanged, &gs_stGuard, &stDeadline);
            if ( iRc != 0 && iRc != ETIMEDOUT )
            {
                pthread_mutex_unlock(&gs_stGuard);
                sceKernelUsleep(1000);
                pthread_mutex_lock(&gs_stGuard);
            }
        }
    }
    pthread_mutex_unlock(&gs_stGuard);
    return SND_C_ulWaitTimedOutSnd;
}

unsigned long SND_fn_ulWaitOneSnd(void *hObject, unsigned long ulMs)
{
    return SND_fn_ulWaitAnySnd(1, &hObject, ulMs);
}

void SND_fn_vInitCriticalSectionSnd(void **p_hCs)
{
    *p_hCs = SND_fn_hCreateLockSnd(0);
}

void SND_fn_vDeleteCriticalSectionSnd(void **p_hCs)
{
    SND_fn_bDeleteLockSnd(*p_hCs);
    *p_hCs = NULL;
}

void SND_fn_vEnterCriticalSectionSnd(void **p_hCs)
{
    SND_fn_ulWaitOneSnd(*p_hCs, SND_C_ulWaitForeverSnd);
}

void SND_fn_vLeaveCriticalSectionSnd(void **p_hCs)
{
    SND_fn_bReleaseLockSnd(*p_hCs);
}

void SND_fn_vSleepSnd(unsigned long ulMs)
{
    PS4_fn_vDelayMs((uint32_t)ulMs);
}

unsigned long SND_fn_ulGetCurrentThreadIdSnd(void)
{
    return (unsigned long)(uintptr_t)pthread_self();
}

unsigned long SND_fn_ulGetLastErrorSnd(void)
{
    return (unsigned long)errno;
}

static void *fn_p_vRunThread(void *pvData)
{
    SND_tdstThreadSnd stThread = *(SND_tdstThreadSnd *)pvData;

    free(pvData);
    stThread.pfnProc(stThread.pvParam);
    return NULL;
}

void *SND_fn_hCreateThreadSnd(SND_tdpfnThreadProcSnd pfnProc, void *pvParam, unsigned long *p_ulId)
{
    SND_tdstThreadSnd *p_stThread = (SND_tdstThreadSnd *)malloc(sizeof(SND_tdstThreadSnd));
    pthread_t          stTid;
    pthread_attr_t     stAttr;
    int                iRc;

    if ( p_stThread == NULL )
        return NULL;
    p_stThread->pfnProc = pfnProc;
    p_stThread->pvParam = pvParam;
    pthread_attr_init(&stAttr);
    pthread_attr_setstacksize(&stAttr, 512 * 1024);
    iRc = pthread_create(&stTid, &stAttr, fn_p_vRunThread, p_stThread);
    pthread_attr_destroy(&stAttr);
    if ( iRc != 0 )
    {
        free(p_stThread);
        return NULL;
    }
    if ( p_ulId != NULL )
        *p_ulId = (unsigned long)(uintptr_t)stTid;
    pthread_detach(stTid);
    return (void *)(uintptr_t)stTid;
}

void SND_fn_vAssertBoxSnd(const char *szText, const char *szCaption)
{
    PS4_fn_vLogError("SND Assert [%s]: %s", szCaption ? szCaption : "SND", szText ? szText : "");
}

void SND_fn_vBreakSnd(void)
{
    PS4_fn_vLogError("SND_fn_vBreakSnd called");
}

int SND_fn_bGetOsVersionSnd(SND_tdstOsVersionSnd *p_stVersion)
{
    p_stVersion->dwPlatformId = SND_C_ulPlatformWin32NTSnd;
    return 1;
}

unsigned long SND_fn_ulGetDeviceCapsSnd(SND_tdstDeviceCapsSnd *p_stCaps)
{
    p_stCaps->dwFormats = C_ulAllPcmFormats;
    return 0;
}

#endif /* PS4 */
