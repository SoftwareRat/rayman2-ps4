/*
 ----------------------------------------------------------------------------------------
  GLM_steady.c : smooth edges from several pictures (temporal anti-aliasing). The camera is moved
  by a part of a pixel from frame to frame, and each frame is mixed with those before it,
  moved to where they are now (GLM_motion.c). Two images take turns: the last result is read, the
  new one written. The bloom and the output go on with the new one.

  In the place of anti-aliasing's samples, not beside them.
 ----------------------------------------------------------------------------------------
 */
#include "GLM_priv.h"
#include "SCT/SctScene.h"
#include "GLI/GLD.h"

#include <SDL3/SDL.h>
#include <string.h>

#define C_eSteadyFormat     VK_FORMAT_R16G16B16A16_SFLOAT   /* a tenth of a colour's step must not be lost */
#define C_lNbPlaces         8       /* in a pixel, one after the other */
#define C_xLastShare        0.9f
#define C_xLastMoving       0.6f    /* where a pixel moves fast: each step between pixels blurs a little */
#define C_xDetail           -1.0f   /* a texture's level, one finer: the pictures together have the samples for it */

static long         GLM_gs_bSteady = 0;         /* this frame */
static long         GLM_gs_bSteadyLast = 0;     /* there is a result before it */
static long         GLM_gs_lSteady = 0;         /* which of the two is written */
static unsigned long GLM_gs_ulPlace = 0;
static VkExtent2D   GLM_gs_stSteadyExtent;

/* Port Options' setting; R2_TAA=0 or 1 in the environment goes first */
long GLM_fn_bSteadyAsked(const GLI_tdstVKHandOver *_p_stFrame)
{
    static long s_lAsked = -2;      /* -1: nothing in the environment */

    if ( s_lAsked == -2 )
    {
        const char *szValue = SDL_getenv("R2_TAA");

        s_lAsked = szValue == NULL ? -1 : szValue[0] != '0';
    }
    return _p_stFrame->eSamples == VK_SAMPLE_COUNT_1_BIT && !GLM_fn_bShowsMap()
           && (s_lAsked >= 0 ? s_lAsked : GLD_PC_lGetQuality(GLD_PC_C_lQualitySteady) != 0);
}

long GLM_fn_bIsSteadyWanted(const GLI_tdstVKHandOver *_p_stFrame)
{
    (void)_p_stFrame;
    return GLM_gs_bSteady;
}

/* the finished scene */
long GLM_fn_lGetPicture(void)
{
    return GLM_gs_bSteady ? GLM_C_lImageSteady + GLM_gs_lSteady : GLM_C_lImageScene;
}

long GLM_fn_bMakeSteady(const GLI_tdstVKHandOver *_p_stFrame)
{
    long i;

    if ( _p_stFrame->eSamples != VK_SAMPLE_COUNT_1_BIT )
    {
        GLM_gs_bSteadyLast = 0;
        GLM_fn_vDropImageOf(GLM_C_lImageSteady);        /* the driver waited for its new target */
        GLM_fn_vDropImageOf(GLM_C_lImageSteady + 1);
        return 1;
    }
    if ( !GLM_fn_bSteadyAsked(_p_stFrame) )
    {
        return 1;
    }
    if ( GLM_gs_stSteadyExtent.width != _p_stFrame->stExtent.width || GLM_gs_stSteadyExtent.height != _p_stFrame->stExtent.height )
    {
        GLM_gs_bSteadyLast = 0;
        GLM_gs_stSteadyExtent = _p_stFrame->stExtent;
    }
    for ( i = 0 ; i < 2 ; i++ )
    {
        if ( !GLM_fn_bMakeImage(GLM_C_lImageSteady + i, C_eSteadyFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                _p_stFrame->stExtent, VK_SAMPLE_COUNT_1_BIT) )
        {
            return 0;
        }
    }
    return GLM_fn_bMakeImagePipeline(GLM_C_lTargetSteady, C_eSteadyFormat, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT);
}

/* added to a texture's level of detail in this frame */
float GLM_fn_xSteadyDetail(void)
{
    return GLM_gs_bSteady ? C_xDetail : 0.0f;
}

/* before the scene is gathered: how far this picture is moved aside, in the target's pixels */
void GLM_fn_vStartSteady(const GLI_tdstVKHandOver *_p_stFrame, const SCT_tdstScene *_p_stScene, float *_a2_xAside)
{
    /* Halton's rows for 2 and 3, less the middle */
    static const float a_a2_xPlace[C_lNbPlaces][2] = {
        { 0.0f, -0.16667f }, { -0.25f, 0.16667f }, { 0.25f, -0.38889f }, { -0.375f, -0.05556f },
        { 0.125f, 0.27778f }, { -0.125f, -0.27778f }, { 0.375f, 0.05556f }, { -0.4375f, 0.38889f } };

    GLM_gs_bSteady = _p_stScene != NULL && GLM_fn_bSteadyAsked(_p_stFrame);
    _a2_xAside[0] = _a2_xAside[1] = 0.0f;
    if ( !GLM_gs_bSteady )
    {
        GLM_gs_bSteadyLast = 0;
        return;
    }
    if ( _p_stScene->bCameraCut )
    {
        GLM_gs_bSteadyLast = 0;
    }
    GLM_gs_lSteady = 1 - GLM_gs_lSteady;
    memcpy(_a2_xAside, a_a2_xPlace[GLM_gs_ulPlace++ % C_lNbPlaces], 2 * sizeof(float));
}

void GLM_fn_vRecordSteady(const GLI_tdstVKHandOver *_p_stFrame)
{
    VkCommandBuffer hCommands = _p_stFrame->hCommands;
    long lLast = GLM_C_lImageSteady + 1 - GLM_gs_lSteady;
    VkRenderingAttachmentInfo stColor;
    VkRenderingInfo stInfo;

    GLM_fn_vUseImage(hCommands, lLast, 0, 0, 0);
    GLM_fn_vUseImage(hCommands, GLM_fn_lGetPicture(), 1, 0, 0);
    memset(&stColor, 0, sizeof(stColor));
    stColor.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    stColor.imageView = GLM_fn_hGetView(GLM_fn_lGetPicture());
    stColor.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    stColor.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    stColor.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    memset(&stInfo, 0, sizeof(stInfo));
    stInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    stInfo.renderArea.extent = _p_stFrame->stExtent;
    stInfo.layerCount = 1;
    stInfo.colorAttachmentCount = 1;
    stInfo.pColorAttachments = &stColor;
    M_VK(CmdBeginRendering)(hCommands, &stInfo);
    M_VK(CmdSetScissor)(hCommands, 0, 1, &stInfo.renderArea);
    GLM_fn_vDrawOverThird(hCommands, GLM_C_lTargetSteady, GLM_C_lImageScene, GLM_C_lImageMotion, lLast, _p_stFrame->stExtent,
                         GLM_gs_bSteadyLast ? C_xLastShare : 0.0f, (GLM_gs_ulPlace & 1) ? C_xLastMoving : -C_xLastMoving);
    M_VK(CmdEndRendering)(hCommands);
    GLM_gs_bSteadyLast = 1;
}

void GLM_fn_vCloseSteady(void)
{
    GLM_gs_bSteady = GLM_gs_bSteadyLast = 0;
}
