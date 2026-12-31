/*
 =======================================================================================
  Name        : GAM_start.c
  Description : R2_START_LEVEL=NAME in the environment: the level NAME, asked for as the
                game does once the menu plays, with the real clock, input, sound and
                settings (the regression harness has its own of all these).

  It starts as in a game just begun: nothing collected. No save was loaded, so there is
  no current slot (0), and what the scripts then ask for (save, erase, name, a slot's
  name) clears the first save there is and takes its place. So while a level started this
  way is played, none of these touches a save, until the menu loads one or begins a new
  game.
 =======================================================================================
 */
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL_log.h>

#include "AI.h"
#include "GAM.h"
#include "GAM/Basic.h"
#include "GAM/GAM_start.h"

#define C_szMenuLevel       "Menu"
#define C_lSettleSteps      60      /* the menu's first steps set the game up */

static long gs_bAsked = 0;
static long gs_bStarted = 0;

void GAM_fn_vStartLevel(void)
{
    static long s_lSteps = 0;
    const char *szLevel;
    long        i;

    if (gs_bAsked)
        return;
    szLevel = getenv("R2_START_LEVEL");
    if (szLevel == NULL || szLevel[0] == '\0')
    {
        gs_bAsked = 1;
        return;
    }
    if (g_stEngineStructure.eEngineMode != EM_ModePlaying || _stricmp(g_stEngineStructure.szLevelName, C_szMenuLevel) != 0)
    {
        s_lSteps = 0;
        return;
    }
    if (++s_lSteps < C_lSettleSteps)
        return;
    gs_bAsked = 1;
    for (i = 0; i < g_stEngineStructure.ucNumberOfLevels; i++)
    {
        if (_stricmp(g_stEngineStructure.a_szLevelName[i], szLevel) == 0)
        {
            gs_bStarted = 1;
            GAM_fn_vAskToChangeLevel(g_stEngineStructure.a_szLevelName[i], FALSE);
            return;
        }
    }
    SDL_Log("R2_START_LEVEL: the game has no level %s", szLevel);
}

long GAM_fn_bIsLevelStarted(void)
{
    return gs_bStarted && _stricmp(g_stEngineStructure.szLevelName, C_szMenuLevel) != 0;
}

void GAM_fn_vForgetStartedLevel(void)
{
    gs_bStarted = 0;
}
