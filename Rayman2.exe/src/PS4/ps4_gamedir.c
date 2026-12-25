/*
 =======================================================================================
  Name        : ps4_gamedir.c
  Description : PlayStation 4 game data folder discovery (OpenOrbis)

  Searches standard PS4 locations for Rayman 2's GOG PC Data/Game.dsb folder
  (case-insensitively), stores the resolved root for U_files.c relative path
  resolution, and displays a native PS4 MsgDialog if the game data is not installed yet.
 =======================================================================================
 */
#if defined(PS4)

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "GAM/GAM_gamedir.h"
#include "PS4/ps4_platform.h"

#define C_lMaxGameDir   512

static char gs_szGameRoot[C_lMaxGameDir] = "/data/rayman2";
static int  gs_bChdirWorks = 0;

int PS4_fn_bHasWorkingChdir(void)
{
    return gs_bChdirWorks;
}

int PS4_fn_bEnsureDirectoryRecursive(const char *szPath)
{
    char   szTmp[C_lMaxGameDir];
    size_t ulLen;
    char  *p_cSlash;
    struct stat stStat;

    if ( szPath == NULL || szPath[0] == '\0' )
    {
        return 0;
    }
    if ( stat(szPath, &stStat) == 0 )
    {
        return S_ISDIR(stStat.st_mode) ? 1 : 0;
    }
    snprintf(szTmp, sizeof(szTmp), "%s", szPath);
    ulLen = strlen(szTmp);
    while ( ulLen > 1 && szTmp[ulLen - 1] == '/' )
    {
        szTmp[--ulLen] = '\0';
    }
    for ( p_cSlash = szTmp + 1 ; *p_cSlash != '\0' ; p_cSlash++ )
    {
        if ( *p_cSlash == '/' )
        {
            *p_cSlash = '\0';
            if ( stat(szTmp, &stStat) != 0 )
            {
                mkdir(szTmp, 0777);
            }
            *p_cSlash = '/';
        }
    }
    if ( mkdir(szTmp, 0777) == 0 || errno == EEXIST )
    {
        return stat(szTmp, &stStat) == 0 && S_ISDIR(stStat.st_mode);
    }
    return 0;
}

const char *PS4_fn_szGetGameRoot(void)
{
    return gs_szGameRoot;
}

static int fn_bFindCaseInsensitive(const char *szDir, const char *szTarget, int bWantDir,
                                   char *szOut, size_t ulOutSize)
{
    DIR           *p_stDir;
    struct dirent *p_stEntry;
    struct stat    stStat;
    char           szFull[C_lMaxGameDir];

    p_stDir = opendir(szDir);
    if ( p_stDir == NULL )
    {
        return 0;
    }
    while ( (p_stEntry = readdir(p_stDir)) != NULL )
    {
        if ( strcasecmp(p_stEntry->d_name, szTarget) != 0 )
        {
            continue;
        }
        snprintf(szFull, sizeof(szFull), "%s/%s", szDir, p_stEntry->d_name);
        if ( stat(szFull, &stStat) == 0 )
        {
            int bIsDir = S_ISDIR(stStat.st_mode) ? 1 : 0;
            if ( bIsDir == bWantDir )
            {
                if ( szOut != NULL && ulOutSize > 0 )
                {
                    snprintf(szOut, ulOutSize, "%s", szFull);
                }
                closedir(p_stDir);
                return 1;
            }
        }
    }
    closedir(p_stDir);
    return 0;
}

static int fn_bHoldsData(const char *szFolder)
{
    char szDataDir[C_lMaxGameDir];

    if ( !fn_bFindCaseInsensitive(szFolder, "Data", 1, szDataDir, sizeof(szDataDir)) )
    {
        return 0;
    }
    return fn_bFindCaseInsensitive(szDataDir, "Game.dsb", 0, NULL, 0);
}

int GAM_fn_bSetGameFolder(void)
{
    static const char *const a_szCandidates[] =
    {
        "/data/rayman2",
        "/data/Rayman2",
        "/app0/assets/rayman2",
        "/app0",
        "/mnt/usb0/rayman2",
        "/mnt/usb0/Rayman2",
        "/mnt/usb1/rayman2",
        "/mnt/usb1/Rayman2"
    };
    size_t i;

    /* Ensure the default /data/rayman2 directory exists for logs, saves, and easy FTP drop-in */
    PS4_fn_bEnsureDirectoryRecursive("/data/rayman2");

    for ( i = 0 ; i < sizeof(a_szCandidates) / sizeof(a_szCandidates[0]) ; i++ )
    {
        if ( fn_bHoldsData(a_szCandidates[i]) )
        {
            int iChdirRc;
            snprintf(gs_szGameRoot, sizeof(gs_szGameRoot), "%s", a_szCandidates[i]);
            iChdirRc = chdir(gs_szGameRoot);
            /* Always resolve relative paths explicitly against gs_szGameRoot in U_files.c:
               PS4's sandboxed chdir() can return 0 without affecting open()/stat() cwd. */
            gs_bChdirWorks = 0;
            PS4_fn_vLog("Game data folder found: %s (chdir_rc=%d)", gs_szGameRoot, iChdirRc);
            return 1;
        }
    }

    PS4_fn_vLogError("No Rayman 2 Data/Game.dsb found in /data/rayman2, /app0/assets/rayman2, or USB");
    PS4_fn_iShowMessageDialog(
        0,
        "Rayman 2: Game Data Not Found",
        "Copy the Data folder from your PC (GOG) copy of Rayman 2: The Great Escape to:\n\n"
        "  /data/rayman2/Data/\n"
        "  or USB drive:  rayman2/Data/\n\n"
        "Required file: Data/Game.dsb\n\n"
        "Once copied via FTP or USB, relaunch Rayman 2."
    );
    return 0;
}

#endif /* PS4 */
