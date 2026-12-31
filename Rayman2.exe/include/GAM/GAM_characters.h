#pragma once
/*
 =======================================================================================
  Name        : GAM_characters.h
  Description : Who can be played, and the skins (GLI/GLI_skins.h) each of them has
                (GAM/GAM_characters.c)
 =======================================================================================
 */

long GAM_fn_lGetNbCharacters(void);
const char *GAM_fn_szGetCharacterTitle(long lCharacter);

/* At least one each. lNumber: from 0, the character's own count */
long GAM_fn_lGetNbCharacterSkins(long lCharacter);
long GAM_fn_lGetSkinOfCharacter(long lCharacter, long lNumber);

/* In a language of the game; one it does not have is English */
const char *GAM_fn_szGetCharacterSkinTitle(long lCharacter, long lNumber, long lLanguage);

/* What is drawn now */
long GAM_fn_lGetCharacter(void);
long GAM_fn_lGetCharacterSkin(void);

/* A skin as ubi.ini names it; a name there is none for is the original */
const char *GAM_fn_szGetSkinName(long lSkin);
long GAM_fn_lFindSkin(const char *szName);
