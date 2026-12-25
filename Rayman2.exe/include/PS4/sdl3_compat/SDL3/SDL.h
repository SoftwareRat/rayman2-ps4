#pragma once
/* Minimal SDL3 compatibility shim for native PlayStation 4 (OpenOrbis) builds.
   Allows shared upstream files that unconditionally include <SDL3/...> to compile
   cleanly without scattering #ifdef PS4 guards across upstream sources. */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "PS4/ps4_platform.h"

typedef uint8_t  Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef uint64_t Uint64;
typedef int8_t   Sint8;
typedef int16_t  Sint16;
typedef int32_t  Sint32;
typedef int64_t  Sint64;

typedef struct SDL_Window        SDL_Window;
typedef struct SDL_AudioStream   SDL_AudioStream;
typedef struct SDL_IOStream      SDL_IOStream;
typedef struct SDL_Mutex         SDL_Mutex;
typedef struct SDL_Thread        SDL_Thread;
typedef struct SDL_DisplayMode   SDL_DisplayMode;
typedef uint32_t                 SDL_AudioDeviceID;
typedef uint32_t                 SDL_DisplayID;
typedef uint64_t                 SDL_ThreadID;
typedef void (*SDL_FunctionPointer)(void);

typedef enum SDL_LogCategory_
{
    SDL_LOG_CATEGORY_APPLICATION = 0,
    SDL_LOG_CATEGORY_ERROR,
    SDL_LOG_CATEGORY_ASSERT,
    SDL_LOG_CATEGORY_SYSTEM,
    SDL_LOG_CATEGORY_AUDIO,
    SDL_LOG_CATEGORY_VIDEO,
    SDL_LOG_CATEGORY_RENDER,
    SDL_LOG_CATEGORY_INPUT,
    SDL_LOG_CATEGORY_TEST
} SDL_LogCategory;

#ifndef SDL_Log
#define SDL_Log(...)                    PS4_fn_vLog(__VA_ARGS__)
#endif
#ifndef SDL_LogInfo
#define SDL_LogInfo(cat, ...)           do { (void)(cat); PS4_fn_vLog(__VA_ARGS__); } while (0)
#endif
#ifndef SDL_LogWarn
#define SDL_LogWarn(cat, ...)           do { (void)(cat); PS4_fn_vLog(__VA_ARGS__); } while (0)
#endif
#ifndef SDL_LogError
#define SDL_LogError(cat, ...)          do { (void)(cat); PS4_fn_vLogError(__VA_ARGS__); } while (0)
#endif

static __inline Uint64 SDL_GetTicks(void)            { return (Uint64)PS4_fn_ullGetTicksMs(); }
static __inline Uint64 SDL_GetTicksNS(void)          { return (Uint64)PS4_fn_ullGetTicksMs() * 1000000ULL; }
static __inline Uint64 SDL_GetPerformanceCounter(void)   { return (Uint64)PS4_fn_ullGetPerfCounter(); }
static __inline Uint64 SDL_GetPerformanceFrequency(void) { return (Uint64)PS4_fn_ullGetPerfFrequency(); }
static __inline void   SDL_Delay(Uint32 ms)          { PS4_fn_vDelayMs(ms); }
static __inline double SDL_floor(double x)           { return floor(x); }
static __inline void   SDL_free(void *p)             { free(p); }
static __inline const char *SDL_GetError(void)       { return PS4_fn_szGetLastError(); }

static __inline SDL_Mutex *SDL_CreateMutex(void)
{
    union {
        pthread_mutexattr_t stAttr;
        void               *p_vOrbisPtr;
        uint64_t            a_ullPad[4];
    } uAttr;
    pthread_mutex_t *p_stMtx = (pthread_mutex_t *)calloc(1, sizeof(pthread_mutex_t));
    if ( p_stMtx == NULL ) return NULL;
    memset(&uAttr, 0, sizeof(uAttr));
    pthread_mutexattr_init(&uAttr.stAttr);
    pthread_mutexattr_settype(&uAttr.stAttr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(p_stMtx, &uAttr.stAttr);
    pthread_mutexattr_destroy(&uAttr.stAttr);
    return (SDL_Mutex *)p_stMtx;
}

static __inline void SDL_DestroyMutex(SDL_Mutex *p_stMtx)
{
    if ( p_stMtx != NULL ) {
        pthread_mutex_destroy((pthread_mutex_t *)p_stMtx);
        free(p_stMtx);
    }
}

static __inline void SDL_LockMutex(SDL_Mutex *p_stMtx)
{
    if ( p_stMtx != NULL ) pthread_mutex_lock((pthread_mutex_t *)p_stMtx);
}

static __inline void SDL_UnlockMutex(SDL_Mutex *p_stMtx)
{
    if ( p_stMtx != NULL ) pthread_mutex_unlock((pthread_mutex_t *)p_stMtx);
}

static __inline bool SDL_TryLockMutex(SDL_Mutex *p_stMtx)
{
    return (p_stMtx != NULL) ? (pthread_mutex_trylock((pthread_mutex_t *)p_stMtx) == 0) : false;
}

typedef struct SDL_AtomicInt { int value; } SDL_AtomicInt;

static __inline int SDL_SetAtomicInt(SDL_AtomicInt *a, int v)
{
    return __atomic_exchange_n(&a->value, v, __ATOMIC_SEQ_CST);
}

static __inline int SDL_GetAtomicInt(SDL_AtomicInt *a)
{
    return __atomic_load_n(&a->value, __ATOMIC_SEQ_CST);
}

static __inline int SDL_AddAtomicInt(SDL_AtomicInt *a, int v)
{
    return __atomic_fetch_add(&a->value, v, __ATOMIC_SEQ_CST);
}

static __inline int SDL_strcasecmp(const char *a, const char *b)
{
    return strcasecmp(a, b);
}

static __inline size_t SDL_strlcpy(char *dst, const char *src, size_t maxlen)
{
    size_t srclen = strlen(src);
    if ( maxlen > 0 ) {
        size_t copy = (srclen < maxlen - 1) ? srclen : (maxlen - 1);
        memcpy(dst, src, copy);
        dst[copy] = '\0';
    }
    return srclen;
}
