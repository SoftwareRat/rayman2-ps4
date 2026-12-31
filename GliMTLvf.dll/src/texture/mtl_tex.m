/*
 ----------------------------------------------------------------------------------------
  mtl_tex.m : textures of the Metal driver: the engine's textures into Metal's. Not written
  yet: the engine keeps them, the driver holds none.
 ----------------------------------------------------------------------------------------
 */
#include "GliMTLvf/GliMTLvf.h"

void __cdecl GLI_MTL_DRV_vDownLoadTextures(long bRestore, long lTextureMode, int bReloading)
{
    (void)bRestore;
    (void)lTextureMode;
    (void)bReloading;
}

void __cdecl GLI_MTL_DRV_vUnLoadTextures(void)
{
}
