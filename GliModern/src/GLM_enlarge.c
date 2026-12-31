/*
 ----------------------------------------------------------------------------------------
  GLM_enlarge.c : the world drawn smaller than the window and enlarged along its edges, where the
  render scale is below 100 %. The driver's target stays as large as the window, so what the driver
  draws over the world (text, displays) is as sharp as ever. All passes up to the output work on the
  smaller frame made here; the output goes into an image of its own, and shaders/GLM_Enlarge.frag
  (after FidelityFX Super Resolution 1) brings it to the driver's target.
 ----------------------------------------------------------------------------------------
 */
#include "GLM_priv.h"

#include <SDL3/SDL.h>
#include <string.h>

#define C_eSmallFormat  VK_FORMAT_A2B10G10R10_UNORM_PACK32      /* the enlarging wants 0 to 1 */

static GLI_tdstVKHandOver GLM_gs_stWhole;       /* the driver's frame */
static long               GLM_gs_lScale = 100;  /* % of it the world is drawn at */

/* The render scale below 100 % is Modern's (the driver keeps its target large); R2_FSR=0 in the environment: the driver's, stretched evenly, for comparisons */
void GLM_fn_vAskEnlarge(long _bOn)
{
    static long s_bAsked = -1;

    if ( s_bAsked < 0 )
    {
        const char *szValue = SDL_getenv("R2_FSR");

        s_bAsked = szValue == NULL || szValue[0] != '0';
    }
    GLI_g_bVKModernEnlarges = _bOn && s_bAsked && !GLM_fn_bShowsMap() && GLM_fn_lShowsMotion() == 0;
}

/* the frame the world is drawn in, from the driver's */
void GLM_fn_vShrinkFrame(GLI_tdstVKHandOver *_p_stSmall, const GLI_tdstVKHandOver *_p_stFrame)
{
    const VkRect2D *p_stClip = &_p_stFrame->stClipWindow;
    uint32_t ulScale = (uint32_t)_p_stFrame->lWorldScale;
    VkRect2D *p_stSmall = &_p_stSmall->stClipWindow;

    if ( GLM_gs_lScale != _p_stFrame->lWorldScale )
    {
        GLM_gs_lScale = _p_stFrame->lWorldScale;
        M_VK(DeviceWaitIdle)(GLI_g_hVKDevice);      /* the images are made again, and the driver has no reason to wait */
    }
    GLM_gs_stWhole = *_p_stFrame;
    *_p_stSmall = *_p_stFrame;
    if ( ulScale == 100 )
    {
        return;
    }
    _p_stSmall->stExtent.width = SDL_max((_p_stFrame->stExtent.width * ulScale + 50) / 100, 1u);
    _p_stSmall->stExtent.height = SDL_max((_p_stFrame->stExtent.height * ulScale + 50) / 100, 1u);
    /* the driver moves its vertices by half a pixel of the window; no more than that, and a pixel's middle is where the enlarging looks for it */
    _p_stSmall->stViewport.x = _p_stSmall->stViewport.y = 0.0f;
    _p_stSmall->stViewport.width = (float)_p_stSmall->stExtent.width;
    _p_stSmall->stViewport.height = (float)_p_stSmall->stExtent.height;
    /* outwards: what the large window shows of a pixel is drawn */
    p_stSmall->offset.x = (int32_t)((uint32_t)p_stClip->offset.x * _p_stSmall->stExtent.width / _p_stFrame->stExtent.width);
    p_stSmall->offset.y = (int32_t)((uint32_t)p_stClip->offset.y * _p_stSmall->stExtent.height / _p_stFrame->stExtent.height);
    p_stSmall->extent.width = (((uint32_t)p_stClip->offset.x + p_stClip->extent.width) * _p_stSmall->stExtent.width + _p_stFrame->stExtent.width - 1)
                              / _p_stFrame->stExtent.width - (uint32_t)p_stSmall->offset.x;
    p_stSmall->extent.height = (((uint32_t)p_stClip->offset.y + p_stClip->extent.height) * _p_stSmall->stExtent.height + _p_stFrame->stExtent.height - 1)
                               / _p_stFrame->stExtent.height - (uint32_t)p_stSmall->offset.y;
}

const GLI_tdstVKHandOver *GLM_fn_p_stGetWholeFrame(void)
{
    return &GLM_gs_stWhole;
}

long GLM_fn_bIsEnlargeWanted(const GLI_tdstVKHandOver *_p_stFrame)
{
    (void)_p_stFrame;
    return GLM_gs_lScale != 100;
}

/* what the output is drawn into, and its pipelines */
long GLM_fn_bMakeEnlarge(const GLI_tdstVKHandOver *_p_stFrame)
{
    long bEnlarge = GLM_fn_bIsEnlargeWanted(_p_stFrame);
    VkFormat eFormat = bEnlarge ? C_eSmallFormat : _p_stFrame->eColorFormat;
    VkSampleCountFlagBits eSamples = bEnlarge ? VK_SAMPLE_COUNT_1_BIT : _p_stFrame->eSamples;

    if ( !GLM_fn_bMakeImagePipeline(GLM_C_lTargetDriver, eFormat, VK_FORMAT_UNDEFINED, eSamples)
         || !GLM_fn_bMakeImagePipeline(GLM_C_lTargetTone, eFormat, VK_FORMAT_UNDEFINED, eSamples) )
    {
        return 0;
    }
    if ( !bEnlarge )
    {
        GLM_fn_vDropImageOf(GLM_C_lImageSmall);
        return 1;
    }
    return GLM_fn_bMakeImage(GLM_C_lImageSmall, C_eSmallFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                             _p_stFrame->stExtent, VK_SAMPLE_COUNT_1_BIT)
           && GLM_fn_bMakeImagePipeline(GLM_C_lTargetEnlarge, _p_stFrame->eColorFormat, VK_FORMAT_UNDEFINED, _p_stFrame->eSamples);
}

/* added to a texture's level of detail: as fine as at the window's size */
float GLM_fn_xEnlargeDetail(void)
{
    return SDL_logf((float)GLM_gs_lScale / 100.0f) / SDL_logf(2.0f);
}

void GLM_fn_vRecordEnlarge(const GLI_tdstVKHandOver *_p_stFrame)
{
    VkCommandBuffer hCommands = GLM_gs_stWhole.hCommands;
    VkRenderingAttachmentInfo stColor;
    VkRenderingInfo stInfo;

    (void)_p_stFrame;
    memset(&stColor, 0, sizeof(stColor));
    stColor.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    stColor.imageView = GLM_gs_stWhole.hColorView;
    stColor.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    stColor.loadOp = GLM_gs_stWhole.bClear ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
    stColor.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    memcpy(stColor.clearValue.color.float32, GLM_gs_stWhole.a4_xClearColor, sizeof(GLM_gs_stWhole.a4_xClearColor));
    memset(&stInfo, 0, sizeof(stInfo));
    stInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    stInfo.renderArea.extent = GLM_gs_stWhole.stExtent;     /* the clear goes beyond the clip window (the scissor) */
    stInfo.layerCount = 1;
    stInfo.colorAttachmentCount = 1;
    stInfo.pColorAttachments = &stColor;
    M_VK(CmdBeginRendering)(hCommands, &stInfo);
    M_VK(CmdSetScissor)(hCommands, 0, 1, &GLM_gs_stWhole.stClipWindow);
    GLM_fn_vDrawOver(hCommands, GLM_C_lTargetEnlarge, GLM_C_lImageSmall, -1, GLM_gs_stWhole.stExtent, 0.0f, 0.0f);
    M_VK(CmdEndRendering)(hCommands);
}
