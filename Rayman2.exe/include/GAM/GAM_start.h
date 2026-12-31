/*
 =======================================================================================
  Name        : GAM_start.h
  Description : A level started without the menu, for developers: R2_START_LEVEL=Learn_10
                in the environment (GAM/GAM_start.c)
 =======================================================================================
 */
#ifndef GAM_START_H
#define GAM_START_H

/* before each step: asks for the level once the menu plays */
void GAM_fn_vStartLevel(void);
/* 1: the level played was started this way, so it belongs to no save */
long GAM_fn_bIsLevelStarted(void);
/* a save is loaded or a new game begun: from now on there is one */
void GAM_fn_vForgetStartedLevel(void);

#endif /* GAM_START_H */
