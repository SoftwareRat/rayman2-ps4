/*
 =======================================================================================
  Name        : ps4_userdir.c
  Description : PlayStation 4 persistent user folder with native libSceSaveData support

  Mounts the console's native PS4 SaveData volume (/savedata0) via sceSaveDataMount2
  for SaveGame and Options so saves integrate natively with the PS4 OS (Application
  Saved Data Management, USB backup, etc.), with automatic fallback to /data/rayman2/user
  if SaveData mounting is unavailable on a given firmware/HEN configuration.
 =======================================================================================
 */
#if defined(PS4) && defined(RAYMAN2_USER_FOLDER)

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <utime.h>

#include <orbis/SaveData.h>
#include <orbis/Sysmodule.h>
#include <orbis/UserService.h>

#include "GAM/GAM_userdir.h"
#include "FIL/Specif/PC_File.h"
#include "FIL/Specif/PC_Ini.h"
#include "LDR/Specif/u_files.h"
#include "PS4/ps4_platform.h"

#define C_lMaxFolder        160
#define C_szPS4UserBase     "/data/rayman2/user"
#define C_szPS4LogBase      "/data/rayman2/logs"
#define C_szPS4SaveDirName  "RAYMAN2SAVE"

typedef struct PS4_tdstUserOrbisStat_
{
    uint32_t        st_dev;
    uint32_t        st_ino;
    uint16_t        st_mode;
    uint16_t        st_nlink;
    uint32_t        st_uid;
    uint32_t        st_gid;
    uint32_t        st_rdev;
    struct timespec st_atim;
    struct timespec st_mtim;
    struct timespec st_ctim;
    int64_t         st_size;
    int64_t         st_blocks;
    uint32_t        st_blksize;
    uint32_t        st_flags;
    uint32_t        st_gen;
    int32_t         st_lspare;
    struct timespec st_birthtim;
    uint8_t         a_ucPad[16];
} PS4_tdstUserOrbisStat;

static int                     gs_bInited = 0;
static int                     gs_bSaveMountTried = 0;
static int                     gs_bSaveDataMounted = 0;
static OrbisSaveDataMountPoint gs_stSaveMountPoint;
static char                    gs_szSaveBase[C_lMaxFolder] = C_szPS4UserBase;
static char                    gs_a_szFolder[GAM_C_lNbUserFolders][C_lMaxFolder];

const char *PS4_fn_szGetUserRoot(void)
{
    return gs_szSaveBase;
}

static void fn_vTryMountNativeSaveData(void)
{
    int32_t                  iModRc;
    int32_t                  iInitRc;
    int32_t                  iUserId = -1;
    OrbisSaveDataDirName     stDirName;
    OrbisSaveDataMount2      stMount2;
    OrbisSaveDataMount       stMount1;
    union
    {
        OrbisSaveDataMountResult stResult;
        uint8_t                  a_ucPad[64];
    } uResult;
    int32_t                  iMountRc = -1;

    if ( gs_bSaveDataMounted || gs_bSaveMountTried )
    {
        return;
    }
    gs_bSaveMountTried = 1;

    sceUserServiceInitialize(NULL);

    iModRc = sceSysmoduleLoadModuleInternal(ORBIS_SYSMODULE_INTERNAL_SAVE_DATA);
    if ( iModRc < 0 && iModRc != (int32_t)0x805A1002 )
    {
        PS4_fn_vLog("PS4 SaveData: LoadModuleInternal failed (0x%08x), using %s", (unsigned)iModRc, C_szPS4UserBase);
        return;
    }

    iInitRc = sceSaveDataInitialize3(0);
    if ( iInitRc < 0 && iInitRc != (int32_t)0x809F0002 ) /* already initialized */
    {
        PS4_fn_vLog("PS4 SaveData: Initialize3 failed (0x%08x), using %s", (unsigned)iInitRc, C_szPS4UserBase);
        return;
    }

    if ( sceUserServiceGetInitialUser(&iUserId) < 0 || iUserId < 0 )
    {
        PS4_fn_vLog("PS4 SaveData: no initial user, using %s", C_szPS4UserBase);
        return;
    }

    memset(&stDirName, 0, sizeof(stDirName));
    snprintf(stDirName.data, sizeof(stDirName.data), "%s", C_szPS4SaveDirName);

    /* 1. Try sceSaveDataMount2 (CREATE2, then CREATE, then RDWR) */
    {
        static const uint32_t c_a_ulModes[3] = {
            ORBIS_SAVE_DATA_MOUNT_MODE_RDWR | ORBIS_SAVE_DATA_MOUNT_MODE_CREATE2,
            ORBIS_SAVE_DATA_MOUNT_MODE_RDWR | ORBIS_SAVE_DATA_MOUNT_MODE_CREATE,
            ORBIS_SAVE_DATA_MOUNT_MODE_RDWR
        };
        int i;

        for ( i = 0 ; i < 3 ; i++ )
        {
            memset(&stMount2, 0, sizeof(stMount2));
            stMount2.userId    = iUserId;
            stMount2.dirName   = &stDirName;
            stMount2.blocks    = ORBIS_SAVE_DATA_BLOCKS_MIN2; /* 96 blocks = 3 MiB */
            stMount2.mountMode = c_a_ulModes[i];

            memset(&uResult, 0, sizeof(uResult));
            iMountRc = sceSaveDataMount2(&stMount2, &uResult.stResult);
            if ( iMountRc >= 0 && uResult.stResult.mountPathName[0] != '\0' )
            {
                break;
            }
            PS4_fn_vLog("PS4 SaveData: Mount2(mode=%u) rc=0x%08x",
                        (unsigned)c_a_ulModes[i], (unsigned)iMountRc);
        }
    }

    /* 2. Fallback to sceSaveDataMount if Mount2 failed */
    if ( iMountRc < 0 || uResult.stResult.mountPathName[0] == '\0' )
    {
        static const uint32_t c_a_ulModes[3] = {
            ORBIS_SAVE_DATA_MOUNT_MODE_RDWR | ORBIS_SAVE_DATA_MOUNT_MODE_CREATE2,
            ORBIS_SAVE_DATA_MOUNT_MODE_RDWR | ORBIS_SAVE_DATA_MOUNT_MODE_CREATE,
            ORBIS_SAVE_DATA_MOUNT_MODE_RDWR
        };
        int i;

        for ( i = 0 ; i < 3 ; i++ )
        {
            memset(&stMount1, 0, sizeof(stMount1));
            stMount1.userId      = iUserId;
            stMount1.titleId     = NULL;
            stMount1.dirName     = stDirName.data;
            stMount1.fingerprint = NULL;
            stMount1.blocks      = ORBIS_SAVE_DATA_BLOCKS_MIN2;
            stMount1.mountMode   = c_a_ulModes[i];

            memset(&uResult, 0, sizeof(uResult));
            iMountRc = sceSaveDataMount(&stMount1, &uResult.stResult);
            if ( iMountRc >= 0 && uResult.stResult.mountPathName[0] != '\0' )
            {
                break;
            }
            PS4_fn_vLog("PS4 SaveData: Mount(mode=%u) rc=0x%08x",
                        (unsigned)c_a_ulModes[i], (unsigned)iMountRc);
        }
    }

    if ( iMountRc < 0 || uResult.stResult.mountPathName[0] == '\0' )
    {
        PS4_fn_vLog("PS4 SaveData: native mount unavailable (last=0x%08x), using %s",
                    (unsigned)iMountRc, C_szPS4UserBase);
        return;
    }

    memset(&gs_stSaveMountPoint, 0, sizeof(gs_stSaveMountPoint));
    snprintf(gs_stSaveMountPoint.data, sizeof(gs_stSaveMountPoint.data), "%s", uResult.stResult.mountPathName);
    snprintf(gs_szSaveBase, sizeof(gs_szSaveBase), "%s", uResult.stResult.mountPathName);
    gs_bSaveDataMounted = 1;

    /* Set native PS4 SaveData title/subtitle metadata shown in PS4 Settings */
    {
        OrbisSaveDataParam stParam;
        memset(&stParam, 0, sizeof(stParam));
        snprintf(stParam.title, sizeof(stParam.title), "Rayman 2: The Great Escape");
        snprintf(stParam.subtitle, sizeof(stParam.subtitle), "Save Data");
        snprintf(stParam.details, sizeof(stParam.details), "Rayman 2 PS4 Port Save Slots & Options");
        sceSaveDataSetParam(&gs_stSaveMountPoint, ORBIS_SAVE_DATA_PARAM_TYPE_ALL, &stParam, sizeof(stParam));
    }

    PS4_fn_vLog("PS4 SaveData: native save volume mounted at %s", gs_szSaveBase);
}

void PS4_fn_vShutdownSaveData(void)
{
    if ( gs_bSaveDataMounted )
    {
        sceSaveDataUmount(&gs_stSaveMountPoint);
        gs_bSaveDataMounted = 0;
        PS4_fn_vLog("PS4 SaveData: unmounted %s cleanly", gs_stSaveMountPoint.data);
    }
}

static const char *fn_szGameFolder(long lKind)
{
    if ( lKind == GAM_C_lUserLog )
        return "logs";
    return (lKind == GAM_C_lUserIni) ? "." : fn_szGetGameDataPath();
}

static void fn_vInitFolders(long lKind)
{
    long i;

    if ( !gs_bInited )
    {
        snprintf(gs_a_szFolder[GAM_C_lUserIni],     C_lMaxFolder, "%s", C_szPS4UserBase);
        snprintf(gs_a_szFolder[GAM_C_lUserOptions], C_lMaxFolder, "%s", gs_szSaveBase);
        snprintf(gs_a_szFolder[GAM_C_lUserSave],    C_lMaxFolder, "%s", gs_szSaveBase);
        snprintf(gs_a_szFolder[GAM_C_lUserLog],     C_lMaxFolder, "%s", C_szPS4LogBase);

        for ( i = 0 ; i < GAM_C_lNbUserFolders ; i++ )
        {
            PS4_fn_bEnsureDirectoryRecursive(gs_a_szFolder[i]);
        }
        gs_bInited = 1;
    }

    /* Defer native PS4 SaveData mount until Save/Options are requested (after log file
       and UserService are ready). */
    if ( !gs_bSaveMountTried && (lKind == GAM_C_lUserSave || lKind == GAM_C_lUserOptions) )
    {
        fn_vTryMountNativeSaveData();
        if ( gs_bSaveDataMounted )
        {
            snprintf(gs_a_szFolder[GAM_C_lUserOptions], C_lMaxFolder, "%s", gs_szSaveBase);
            snprintf(gs_a_szFolder[GAM_C_lUserSave],    C_lMaxFolder, "%s", gs_szSaveBase);
        }
    }
}

static void fn_vCopyTree(const char *szFrom, const char *szTo)
{
    PS4_tdstUserOrbisStat stInfo;

    if ( stat(szFrom, (struct stat *)&stInfo) != 0 )
        return;

    if ( S_ISDIR(stInfo.st_mode) )
    {
        DIR           *p_stDir;
        struct dirent *p_stEntry;

        if ( !PS4_fn_bEnsureDirectoryRecursive(szTo) )
            return;

        p_stDir = opendir(szFrom);
        if ( p_stDir != NULL )
        {
            while ( (p_stEntry = readdir(p_stDir)) != NULL )
            {
                char szChildFrom[LDR_C_lMaxPath];
                char szChildTo[LDR_C_lMaxPath];

                if ( strcmp(p_stEntry->d_name, ".") == 0 || strcmp(p_stEntry->d_name, "..") == 0 )
                    continue;
                snprintf(szChildFrom, sizeof(szChildFrom), "%s/%s", szFrom, p_stEntry->d_name);
                snprintf(szChildTo, sizeof(szChildTo), "%s/%s", szTo, p_stEntry->d_name);
                fn_vCopyTree(szChildFrom, szChildTo);
            }
            closedir(p_stDir);
        }
    }
    else if ( S_ISREG(stInfo.st_mode) )
    {
        FIL_fn_bCopyFile(szFrom, szTo, 1);
    }
}

char *GAM_fn_szGetUserFolder(long lKind)
{
    if ( lKind < 0 || lKind >= GAM_C_lNbUserFolders )
        lKind = GAM_C_lUserIni;
    fn_vInitFolders(lKind);
    return gs_a_szFolder[lKind];
}

void GAM_fn_vGetUserPath(long lKind, const char *szName, char *szPath)
{
    char                  szGame[260];
    char                  szSystemTo[LDR_C_lMaxPath];
    char                  szSystemFrom[LDR_C_lMaxPath];
    PS4_tdstUserOrbisStat stStat;

    strcpy(szPath, GAM_fn_szGetUserFolder(lKind));
    strcat(szPath, szName);

    LDR_fn_szSystemPath(szPath, szSystemTo);
    if ( stat(szSystemTo, (struct stat *)&stStat) == 0 )
    {
        return;
    }

    /* If native SaveData is mounted, first migrate any existing saves/options from /data/rayman2/user */
    if ( gs_bSaveDataMounted && (lKind == GAM_C_lUserSave || lKind == GAM_C_lUserOptions) )
    {
        snprintf(szGame, sizeof(szGame), "%s%s", C_szPS4UserBase, szName);
        LDR_fn_szSystemPath(szGame, szSystemFrom);
        if ( stat(szSystemFrom, (struct stat *)&stStat) == 0 )
        {
            fn_vCopyTree(szSystemFrom, szSystemTo);
            return;
        }
    }

    snprintf(szGame, sizeof(szGame), "%s%s", fn_szGameFolder(lKind), szName);
    LDR_fn_szSystemPath(szGame, szSystemFrom);
    fn_vCopyTree(szSystemFrom, szSystemTo);
}

#endif /* PS4 && RAYMAN2_USER_FOLDER */
