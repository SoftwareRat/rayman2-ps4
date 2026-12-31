#pragma once
/*
 =======================================================================================
  Name        : HieShow.h
  Description : Rayman as he is set to look, alone and turning in his idle, in front of all of
                the scene (HIE/HieShow.c)
 =======================================================================================
 */
#include "HIE/HieSpObj.h"

struct GLD_tdstViewportAttributes_;

/* Whether this level has what he is made of; without it there is nothing to show */
long HIE_fn_bCanShowRayman(void);

/**********************************************************************************************/
/* Name: HIE_fn_vShowRayman */
/* Goal: Draws him in a superimposed view, before the texts. _xSeconds: since the last draw. */
/*       _xTurn: in radians, 0: he looks at the player. _xAside: his place, from the middle (0) */
/*       to the right edge of the view (1). Needs no actor and changes none */
/**********************************************************************************************/
void HIE_fn_vShowRayman(struct GLD_tdstViewportAttributes_ *_p_stVpt, MTH_tdxReal _xSeconds, MTH_tdxReal _xTurn, MTH_tdxReal _xAside);
