#pragma once
/*
 =======================================================================================
  Name        : GAM_skinscreen.h
  Description : The character select screen in the place of the menu's skin page
                (GAM/GAM_skinscreen.c)
 =======================================================================================
 */

struct GLD_tdstViewportAttributes_;

#ifdef RAYMAN2_WIDE_LEVELS
/* Each draw of the fixed view, before its texts: opens the screen when the page is there, acts on
   the keys, and draws the character */
void GAM_fn_vDrawSkinScreen(struct GLD_tdstViewportAttributes_ *p_stVpt);

/* Whether the screen's texts are written and not the menu's */
int GAM_fn_bIsSkinScreenShown(void);
void GAM_fn_vWriteSkinScreen(struct GLD_tdstViewportAttributes_ *p_stVpt);
#else
#define GAM_fn_vDrawSkinScreen(p_stVpt)     ((void)0)
#define GAM_fn_bIsSkinScreenShown()         (0)
#define GAM_fn_vWriteSkinScreen(p_stVpt)    ((void)0)
#endif /* RAYMAN2_WIDE_LEVELS */
