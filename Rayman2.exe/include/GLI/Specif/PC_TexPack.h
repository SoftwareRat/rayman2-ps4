/* The HD texture pack: Data/TexturesHD.cnt beside Textures.cnt (docs/DEVIATIONS.md 117) */
#ifndef GLI_SPECIF_PC_TEXPACK_H
#define GLI_SPECIF_PC_TEXPACK_H

/* ubi.ini key in the section [RAYMAN2]: 1 the pack's pictures, 0 (default) the original's */
#define GLI_C_szIniHdTextures   "HdTextures"

struct FIL_tdstConcatFile_;

/* p_szTexturesPath: Textures.cnt's; the pack beside it is optional */
void GLI_fn_vOpenTexturePack(const char *p_szTexturesPath);
void GLI_fn_vCloseTexturePack(void);
long GLI_fn_lHasTexturePack(void);

long GLI_fn_lGetHdTextures(void);
/* A change loads the textures again before the next frame (GLI_PC_fn_bApplyDeferredMode) */
void GLI_fn_vSetHdTextures(long lHdTextures);

/* The container a picture is read from: the pack while it is on and has the picture, else p_stOriginal */
struct FIL_tdstConcatFile_ *GLI_fn_hContainerOfPicture(struct FIL_tdstConcatFile_ *p_stOriginal, const char *p_szPicture);

/* Around a load of every texture (GLI_vComputeTextures) */
void GLI_fn_vBeforeTexturesLoad(void);
void GLI_fn_vAfterTexturesLoad(void);

#endif
