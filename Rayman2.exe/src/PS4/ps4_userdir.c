/*
 =======================================================================================
  Name        : ps4_userdir.c
  Description : PlayStation 4 persistent user folder for ubi.ini, options, saves, and logs
 =======================================================================================
 */
#if defined(PS4) && defined(RAYMAN2_USER_FOLDER)

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <utime.h>

#include "GAM/GAM_userdir.h"
#include "FIL/Specif/PC_File.h"
#include "FIL/Specif/PC_Ini.h"
#include "LDR/Specif/u_files.h"
#include "PS4/ps4_platform.h"

#define C_lMaxFolder        160
#define C_szPS4UserBase     "/data/rayman2/user"
#define C_szPS4LogBase      "/data/rayman2/logs"

static int  gs_bInited = 0;
static char gs_a_szFolder[GAM_C_lNbUserFolders][C_lMaxFolder];

const char *PS4_fn_szGetUserRoot(void)
{
    return C_szPS4UserBase;
}

static const char *fn_szGameFolder(long lKind)
{
    if ( lKind == GAM_C_lUserLog )
        return "logs";
    return (lKind == GAM_C_lUserIni) ? "." : fn_szGetGameDataPath();
}

static void fn_vInitFolders(void)
{
    long lKind;

    if ( gs_bInited )
        return;

    snprintf(gs_a_szFolder[GAM_C_lUserIni],     C_lMaxFolder, "%s", C_szPS4UserBase);
    snprintf(gs_a_szFolder[GAM_C_lUserOptions], C_lMaxFolder, "%s", C_szPS4UserBase);
    snprintf(gs_a_szFolder[GAM_C_lUserSave],    C_lMaxFolder, "%s", C_szPS4UserBase);
    snprintf(gs_a_szFolder[GAM_C_lUserLog],     C_lMaxFolder, "%s", C_szPS4LogBase);

    for ( lKind = 0 ; lKind < GAM_C_lNbUserFolders ; lKind++ )
    {
        PS4_fn_bEnsureDirectoryRecursive(gs_a_szFolder[lKind]);
    }
    gs_bInited = 1;
}

static void fn_vCopyFolderTime(const char *szFrom, const char *szTo)
{
    struct stat    stFrom;
    struct utimbuf stTimes;

    if ( stat(szFrom, &stFrom) != 0 )
        return;
    stTimes.actime = stFrom.st_atime;
    stTimes.modtime = stFrom.st_mtime;
    utime(szTo, &stTimes);
}

static void fn_vCopyTree(const char *szFrom, const char *szTo)
{
    struct stat stInfo;

    if ( stat(szFrom, &stInfo) != 0 )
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
        fn_vCopyFolderTime(szFrom, szTo);
    }
    else if ( S_ISREG(stInfo.st_mode) )
    {
        FIL_PC_M_bCopyFile(szFrom, szTo, 1);
    }
}

char *GAM_fn_szGetUserFolder(long lKind)
{
    fn_vInitFolders();
    if ( lKind < 0 || lKind >= GAM_C_lNbUserFolders )
        lKind = GAM_C_lUserIni;
    return gs_a_szFolder[lKind];
}

void GAM_fn_vGetUserPath(long lKind, const char *szName, char *szPath)
{
    char        szGame[260];
    char        szSystemTo[LDR_C_lMaxPath];
    char        szSystemFrom[LDR_C_lMaxPath];
    struct stat stStat;

    strcpy(szPath, GAM_fn_szGetUserFolder(lKind));
    strcat(szPath, szName);

    LDR_fn_szSystemPath(szPath, szSystemTo);
    if ( stat(szSystemTo, &stStat) == 0 )
    {
        return;
    }
    snprintf(szGame, sizeof(szGame), "%s%s", fn_szGameFolder(lKind), szName);
    LDR_fn_szSystemPath(szGame, szSystemFrom);
    fn_vCopyTree(szSystemFrom, szSystemTo);
}

#endif /* PS4 && RAYMAN2_USER_FOLDER */
