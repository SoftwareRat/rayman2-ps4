/*
 =======================================================================================
  Name        : GAM_characters.c
  Description : Who can be played, and the skins each of them has

  A row per skin: whose it is, its name in ubi.ini and its titles. The menu's lists and
  the setting are made from this table alone. The rows of one character follow each other.
 =======================================================================================
 */
#include "GAM/GAM_characters.h"
#include "GLI/GLI_skins.h"

#include <SDL3/SDL_stdinc.h>

#define C_lNbLanguages  5

static const char *const gs_a_szCharacter[] = { "RAYMAN" };
#define C_lNbCharacters ((long)(sizeof(gs_a_szCharacter) / sizeof(gs_a_szCharacter[0])))

typedef struct tdstCharacterSkin_
{
    long       lCharacter;
    const char *szName;
    const char *a_szTitle[C_lNbLanguages];
} tdstCharacterSkin;

static const tdstCharacterSkin gs_a_stSkin[GLI_C_lNbSkins] =
{
    [GLI_C_lSkinOriginal] = { 0, "original", { "ORIGINAL", "ORIGINAL", "ORIGINAL", "ORIGINALE", "ORIGINAL" } },
    [GLI_C_lSkinSmooth] = { 0, "smooth", { "SMOOTH", "ARRONDI", "SUAVIZADO", "LEVIGATO", "RUND" } }
};

long GAM_fn_lGetNbCharacters(void)
{
    return C_lNbCharacters;
}

const char *GAM_fn_szGetCharacterTitle(long lCharacter)
{
    return gs_a_szCharacter[lCharacter];
}

long GAM_fn_lGetNbCharacterSkins(long lCharacter)
{
    long lSkin, lNb = 0;

    for (lSkin = 0; lSkin < GLI_C_lNbSkins; lSkin++)
        lNb += gs_a_stSkin[lSkin].lCharacter == lCharacter;
    return lNb;
}

long GAM_fn_lGetSkinOfCharacter(long lCharacter, long lNumber)
{
    long lSkin;

    for (lSkin = 0; lSkin < GLI_C_lNbSkins; lSkin++)
    {
        if (gs_a_stSkin[lSkin].lCharacter == lCharacter && lNumber-- == 0)
            return lSkin;
    }
    return GLI_C_lSkinOriginal;
}

const char *GAM_fn_szGetCharacterSkinTitle(long lCharacter, long lNumber, long lLanguage)
{
    if (lLanguage < 0 || lLanguage >= C_lNbLanguages)
        lLanguage = 0;
    return gs_a_stSkin[GAM_fn_lGetSkinOfCharacter(lCharacter, lNumber)].a_szTitle[lLanguage];
}

long GAM_fn_lGetCharacter(void)
{
    return gs_a_stSkin[GLI_fn_lGetRaymanSkin()].lCharacter;
}

long GAM_fn_lGetCharacterSkin(void)
{
    long lCharacter = GAM_fn_lGetCharacter(), lNumber = 0;

    while (GAM_fn_lGetSkinOfCharacter(lCharacter, lNumber) != GLI_fn_lGetRaymanSkin())
        lNumber++;
    return lNumber;
}

const char *GAM_fn_szGetSkinName(long lSkin)
{
    return gs_a_stSkin[lSkin].szName;
}

long GAM_fn_lFindSkin(const char *szName)
{
    long lSkin;

    for (lSkin = 0; lSkin < GLI_C_lNbSkins; lSkin++)
    {
        if (SDL_strcasecmp(gs_a_stSkin[lSkin].szName, szName) == 0)
            return lSkin;
    }
    return GLI_C_lSkinOriginal;
}
