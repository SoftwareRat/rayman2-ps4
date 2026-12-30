/*
 ----------------------------------------------------------------------------------------
  GLM_motion.c : how far each pixel moved since the last picture. Most of the world stands still:
  its motion comes from the depth and the two cameras, in one step over the whole screen. What
  moved by itself is drawn over that once more, only where it is what the scene shows. Sprites and
  see-through triangles have the motion of what is behind them. Beside the motion: a mark where a
  texture is scrolled, whose motion is not known, and the depth.

  Without anti-aliasing's samples only: the depth is read pixel by pixel.
 ----------------------------------------------------------------------------------------
 */
#include "GLM_priv.h"
#include "SCT/SctScene.h"
#include "POS/PosProto.h"

#include <SDL3/SDL.h>
#include <string.h>

/* SPIR-V of shaders/ (generated at build time, CMakeLists.txt) */
#include "GliModern/GLM_MotionShader.h"

#define C_eMotionFormat     VK_FORMAT_R16G16B16A16_SFLOAT
#define C_lMaxMoved         2048

/* shaders/GLM_Motion.glsl; push constants, no more than GLM_tdstShadow has */
typedef struct GLM_tdstMotion_
{
    float a12_xLast[12];
    float a4_xLastProjection[4];
    float a4_xViewport[4];
    float xLastRatio;
    float xUnused;
    float a2_xAside[2];
} GLM_tdstMotion;

typedef struct GLM_tdstMoved_
{
    float             a12_xLast[12];
    float             xLastRatio;
    GLI_tdstVKElement stElement;
    VkBuffer          hEndBuffer;
    VkDeviceSize      ulEndOffset;
    uint32_t          ulIndex;
    VkCullModeFlags   ulCull;
} GLM_tdstMoved;

static VkPipeline       GLM_gs_a3_hMotionPipeline[3];       /* what stands still, what moved, see-through with a scrolled texture */
static GLM_tdstMoved    GLM_gs_a_stMoved[C_lMaxMoved];
static long             GLM_gs_lNbMoved = 0;
static GLI_tdstHwMatrix GLM_gs_stLastCamera;                /* world to camera, of the last picture */
static float            GLM_gs_a12_xToLast[12];            /* this picture's camera to the last one's */
static float            GLM_gs_a4_xLastProjection[4], GLM_gs_a4_xProjection[4], GLM_gs_a2_xAside[2];
static long             GLM_gs_bMotion = 0;                 /* this frame */
static long             GLM_gs_bLast = 0;                   /* there is a last picture to move */

/* R2_MOTION=1 to 3 in the environment, for tests: what GLM_Show.frag shows instead of the scene */
long GLM_fn_lShowsMotion(void)
{
    static long s_lShows = -1;

    if ( s_lShows < 0 )
    {
        const char *szValue = SDL_getenv("R2_MOTION");

        s_lShows = szValue != NULL && szValue[0] >= '1' && szValue[0] <= '3' ? szValue[0] - '0' : 0;
    }
    return s_lShows;
}

long GLM_fn_bHasMotion(const GLI_tdstVKHandOver *_p_stFrame)
{
    return (GLM_fn_lShowsMotion() != 0 && _p_stFrame->eSamples == VK_SAMPLE_COUNT_1_BIT) || GLM_fn_bSteadyAsked(_p_stFrame);
}

long GLM_fn_bIsMotionWanted(const GLI_tdstVKHandOver *_p_stFrame)
{
    (void)_p_stFrame;
    return GLM_gs_bMotion;
}

long GLM_fn_bIsLastWanted(const GLI_tdstVKHandOver *_p_stFrame)
{
    (void)_p_stFrame;
    return GLM_gs_bMotion && GLM_fn_lShowsMotion() != 0;
}

/*----------------------------------------------------------------------------------------*/
/* What is made on the device                                                              */
/*----------------------------------------------------------------------------------------*/
static VkShaderModule GLM_fn_hCreateMotionShader(const uint32_t *_p_ulCode, size_t _ulSize)
{
    VkShaderModuleCreateInfo stInfo;
    VkShaderModule hModule = VK_NULL_HANDLE;

    memset(&stInfo, 0, sizeof(stInfo));
    stInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    stInfo.codeSize = _ulSize;
    stInfo.pCode = _p_ulCode;
    M_VK(CreateShaderModule)(GLI_g_hVKDevice, &stInfo, NULL, &hModule);
    return hModule;
}

static long GLM_fn_bMakeMotionPipelines(VkPipelineLayout _hLayout, VkFormat _eDepthFormat)
{
    static const VkDynamicState a3_eDynamic[3] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE };
    static const VkVertexInputAttributeDescription a2_stAttribute[2] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 4, 1, VK_FORMAT_R32G32B32_SFLOAT, 0 } };
    static const VkVertexInputBindingDescription a2_stBinding[2] = { { 0, 52, VK_VERTEX_INPUT_RATE_VERTEX }, { 1, 52, VK_VERTEX_INPUT_RATE_VERTEX } };
    /* GLM_scene.c's GLM_tdstCorner */
    static const VkVertexInputAttributeDescription a2_stCornerAttribute[2] = { { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0 }, { 6, 0, VK_FORMAT_R32_UINT, 36 } };
    static const VkVertexInputBindingDescription stCornerBinding = { 0, GLM_C_ulCornerSize, VK_VERTEX_INPUT_RATE_VERTEX };
    static const VkColorComponentFlags a3_ulWritten[3] = { VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
                                                           VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT, VK_COLOR_COMPONENT_B_BIT };
    static const VkFormat eFormat = C_eMotionFormat;
    VkShaderModule a6_hShader[6];
    VkPipelineShaderStageCreateInfo a2_stStage[2];
    VkPipelineVertexInputStateCreateInfo stVertexInput;
    VkPipelineInputAssemblyStateCreateInfo stAssembly;
    VkPipelineViewportStateCreateInfo stViewport;
    VkPipelineRasterizationStateCreateInfo stRaster;
    VkPipelineMultisampleStateCreateInfo stMultisample;
    VkPipelineDepthStencilStateCreateInfo stDepth;
    VkPipelineColorBlendAttachmentState stBlendAttachment;
    VkPipelineColorBlendStateCreateInfo stBlend;
    VkPipelineDynamicStateCreateInfo stDynamic;
    VkPipelineRenderingCreateInfo stRendering;
    VkGraphicsPipelineCreateInfo stInfo;
    long i, bMade = 1;

    if ( GLM_gs_a3_hMotionPipeline[2] != VK_NULL_HANDLE )
    {
        return 1;
    }
    a6_hShader[0] = GLM_fn_hCreateMotionShader(GLM_gs_a_ulStillVertex, sizeof(GLM_gs_a_ulStillVertex));
    a6_hShader[1] = GLM_fn_hCreateMotionShader(GLM_gs_a_ulStillFragment, sizeof(GLM_gs_a_ulStillFragment));
    a6_hShader[2] = GLM_fn_hCreateMotionShader(GLM_gs_a_ulMovedVertex, sizeof(GLM_gs_a_ulMovedVertex));
    a6_hShader[3] = GLM_fn_hCreateMotionShader(GLM_gs_a_ulMovedFragment, sizeof(GLM_gs_a_ulMovedFragment));
    a6_hShader[4] = GLM_fn_hCreateMotionShader(GLM_gs_a_ulRestlessVertex, sizeof(GLM_gs_a_ulRestlessVertex));
    a6_hShader[5] = GLM_fn_hCreateMotionShader(GLM_gs_a_ulRestlessFragment, sizeof(GLM_gs_a_ulRestlessFragment));
    memset(a2_stStage, 0, sizeof(a2_stStage));
    a2_stStage[0].sType = a2_stStage[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    a2_stStage[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    a2_stStage[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    a2_stStage[0].pName = a2_stStage[1].pName = "main";
    memset(&stVertexInput, 0, sizeof(stVertexInput));
    stVertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    stVertexInput.pVertexBindingDescriptions = a2_stBinding;
    stVertexInput.pVertexAttributeDescriptions = a2_stAttribute;
    memset(&stAssembly, 0, sizeof(stAssembly));
    stAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    stAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    memset(&stViewport, 0, sizeof(stViewport));
    stViewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    stViewport.viewportCount = stViewport.scissorCount = 1;
    memset(&stRaster, 0, sizeof(stRaster));
    stRaster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    stRaster.polygonMode = VK_POLYGON_MODE_FILL;
    stRaster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    stRaster.lineWidth = 1.0f;
    memset(&stMultisample, 0, sizeof(stMultisample));
    stMultisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    stMultisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    memset(&stDepth, 0, sizeof(stDepth));
    stDepth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    memset(&stBlendAttachment, 0, sizeof(stBlendAttachment));
    memset(&stBlend, 0, sizeof(stBlend));
    stBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    stBlend.attachmentCount = 1;
    stBlend.pAttachments = &stBlendAttachment;
    memset(&stDynamic, 0, sizeof(stDynamic));
    stDynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    stDynamic.dynamicStateCount = 3;
    stDynamic.pDynamicStates = a3_eDynamic;
    memset(&stRendering, 0, sizeof(stRendering));
    stRendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    stRendering.colorAttachmentCount = 1;
    stRendering.pColorAttachmentFormats = &eFormat;
    stRendering.depthAttachmentFormat = _eDepthFormat;
    memset(&stInfo, 0, sizeof(stInfo));
    stInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    stInfo.pNext = &stRendering;
    stInfo.stageCount = 2;
    stInfo.pStages = a2_stStage;
    stInfo.pVertexInputState = &stVertexInput;
    stInfo.pInputAssemblyState = &stAssembly;
    stInfo.pViewportState = &stViewport;
    stInfo.pRasterizationState = &stRaster;
    stInfo.pMultisampleState = &stMultisample;
    stInfo.pDepthStencilState = &stDepth;
    stInfo.pColorBlendState = &stBlend;
    stInfo.pDynamicState = &stDynamic;
    stInfo.layout = _hLayout;
    for ( i = 0 ; i < 3 && bMade ; i++ )
    {
        a2_stStage[0].module = a6_hShader[2 * i];
        a2_stStage[1].module = a6_hShader[2 * i + 1];
        stVertexInput.vertexBindingDescriptionCount = stVertexInput.vertexAttributeDescriptionCount = i == 0 ? 0 : 2;
        stBlendAttachment.colorWriteMask = a3_ulWritten[i];
        stDepth.depthTestEnable = i == 0 ? VK_FALSE : VK_TRUE;
        stDepth.depthCompareOp = i == 1 ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_GREATER_OR_EQUAL;     /* the scene's own pixels, holes in a texture too */
        if ( i == 2 )
        {
            stVertexInput.vertexBindingDescriptionCount = 1;
            stVertexInput.pVertexBindingDescriptions = &stCornerBinding;
            stVertexInput.pVertexAttributeDescriptions = a2_stCornerAttribute;
        }
        bMade = a2_stStage[0].module != VK_NULL_HANDLE && a2_stStage[1].module != VK_NULL_HANDLE
                && M_VK(CreateGraphicsPipelines)(GLI_g_hVKDevice, VK_NULL_HANDLE, 1, &stInfo, NULL, &GLM_gs_a3_hMotionPipeline[i]) == VK_SUCCESS;
    }
    for ( i = 0 ; i < 6 ; i++ )
    {
        M_VK(DestroyShaderModule)(GLI_g_hVKDevice, a6_hShader[i], NULL);
    }
    return bMade;
}

long GLM_fn_bMakeMotion(const GLI_tdstVKHandOver *_p_stFrame, VkPipelineLayout _hLayout, VkFormat _eColorFormat, VkFormat _eDepthFormat)
{
    if ( _p_stFrame->eSamples != VK_SAMPLE_COUNT_1_BIT )
    {
        GLM_fn_vDropImageOf(GLM_C_lImageMotion);        /* the driver waited for its new target */
        GLM_fn_vDropImageOf(GLM_C_lImageLast);
    }
    if ( !GLM_fn_bHasMotion(_p_stFrame) )
    {
        return 1;
    }
    return GLM_fn_bMakeImage(GLM_C_lImageMotion, C_eMotionFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                             _p_stFrame->stExtent, VK_SAMPLE_COUNT_1_BIT)
           && (GLM_fn_lShowsMotion() == 0
               || (GLM_fn_bMakeImage(GLM_C_lImageLast, _eColorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                     _p_stFrame->stExtent, VK_SAMPLE_COUNT_1_BIT)
                   && GLM_fn_bMakeImagePipeline(GLM_C_lTargetShow, _p_stFrame->eColorFormat, VK_FORMAT_UNDEFINED, VK_SAMPLE_COUNT_1_BIT)))
           && GLM_fn_bMakeMotionPipelines(_hLayout, _eDepthFormat);
}

void GLM_fn_vCloseMotion(void)
{
    long i;

    for ( i = 0 ; i < 3 ; i++ )
    {
        M_VK(DestroyPipeline)(GLI_g_hVKDevice, GLM_gs_a3_hMotionPipeline[i], NULL);
        GLM_gs_a3_hMotionPipeline[i] = VK_NULL_HANDLE;
    }
    GLM_gs_bMotion = GLM_gs_bLast = 0;
}

/*----------------------------------------------------------------------------------------*/
/* The frame                                                                               */
/*----------------------------------------------------------------------------------------*/
/* _a16_xB after _a16_xA, by rows */
static void GLM_fn_vMulRows(float *_a12_xOut, const float *_a16_xA, const float *_a16_xB)
{
    long lRow, lColumn;

    for ( lRow = 0 ; lRow < 3 ; lRow++ )
    {
        for ( lColumn = 0 ; lColumn < 4 ; lColumn++ )
        {
            _a12_xOut[4 * lRow + lColumn] = _a16_xB[lRow] * _a16_xA[4 * lColumn] + _a16_xB[4 + lRow] * _a16_xA[4 * lColumn + 1]
                                            + _a16_xB[8 + lRow] * _a16_xA[4 * lColumn + 2] + (lColumn == 3 ? _a16_xB[12 + lRow] : 0.0f);
        }
    }
}

/* before the scene's objects, _a4_xProjection as it is before the picture is moved aside; _p_stScene NULL: there is none, the picture is no one's last */
void GLM_fn_vStartMotion(const GLI_tdstVKHandOver *_p_stFrame, const SCT_tdstScene *_p_stScene, const float *_a4_xProjection, const float *_a2_xAside)
{
    POS_tdstCompletePosition stWorld;
    GLI_tdstHwMatrix stToWorld;

    GLM_gs_lNbMoved = 0;
    GLM_gs_bMotion = _p_stScene != NULL && GLM_fn_bHasMotion(_p_stFrame);
    if ( !GLM_gs_bMotion )
    {
        GLM_gs_bLast = 0;
        return;
    }
    memcpy(GLM_gs_a4_xLastProjection, GLM_gs_bLast && !_p_stScene->bCameraCut ? GLM_gs_a4_xProjection : _a4_xProjection, sizeof(GLM_gs_a4_xLastProjection));
    memcpy(GLM_gs_a2_xAside, _a2_xAside, sizeof(GLM_gs_a2_xAside));
    memcpy(GLM_gs_a4_xProjection, _a4_xProjection, sizeof(GLM_gs_a4_xProjection));
    GLI_fn_vHwMatrixOfPosition(&GLM_gs_stLastCamera, (POS_tdstCompletePosition *)&_p_stScene->stPreviousCamera);
    POS_fn_vInvertIsoMatrix(&stWorld, (POS_tdstCompletePosition *)&_p_stScene->stCamera);
    GLI_fn_vHwMatrixOfPosition(&stToWorld, &stWorld);
    GLM_fn_vMulRows(GLM_gs_a12_xToLast, stToWorld.a16_xValue, GLM_gs_stLastCamera.a16_xValue);
    GLM_gs_bLast = 1;
}

/* how far the points were on their way from this draw's element to its end. The handles of the last draw are compared,
   never followed: what they named may be gone */
static float GLM_fn_xLastRatio(const SCT_tdstSceneElement *_p_stElement)
{
    GLI_tdxHandleToHwElement hStart = _p_stElement->hHwElement, hEnd = _p_stElement->hHwEnd;
    GLI_tdxHandleToHwElement hLast = _p_stElement->hPreviousElement, hLastEnd = _p_stElement->hPreviousEnd;

    if ( hEnd == NULL )
    {
        return 0.0f;
    }
    if ( hLast == hStart )
    {
        return hLastEnd == hEnd ? _p_stElement->xPreviousRatio : 0.0f;
    }
    if ( hLast == hEnd )
    {
        return hLastEnd == hStart ? 1.0f - _p_stElement->xPreviousRatio : 1.0f;
    }
    return hLastEnd == hEnd ? 1.0f : 0.0f;      /* from a third shape: the one of the two it was at or near */
}

/* an opaque element the frame draws, with _a12_xCamera; nothing where only the camera moved. _bRestless: its texture is scrolled */
void GLM_fn_vAddMoved(const SCT_tdstSceneObject *_p_stObject, const SCT_tdstSceneElement *_p_stElement, long _bRestless, const float *_a12_xCamera,
                      const GLI_tdstVKElement *_p_stPlace, VkBuffer _hEndBuffer, VkDeviceSize _ulEndOffset, uint32_t _ulIndex, VkCullModeFlags _ulCull)
{
    GLM_tdstMoved *p_stMoved = &GLM_gs_a_stMoved[GLM_gs_lNbMoved];
    float xLastRatio = GLM_fn_xLastRatio(_p_stElement);
    long bTurned = (_p_stObject->ulFlags & SCT_C_ulSceneLookAt) != 0;
    long lRow;

    if ( !GLM_gs_bMotion || GLM_gs_lNbMoved == C_lMaxMoved || (_p_stObject->ulFlags & SCT_C_ulSceneNoPrevious)
         || (!bTurned && !_bRestless && (_p_stElement->hHwEnd == NULL || xLastRatio == _p_stElement->xRatio)
             && memcmp(&_p_stObject->stMatrix, &_p_stObject->stPreviousMatrix, sizeof(_p_stObject->stMatrix)) == 0) )
    {
        return;
    }
    GLM_fn_vMulRows(p_stMoved->a12_xLast, _p_stObject->stPreviousMatrix.a16_xValue, GLM_gs_stLastCamera.a16_xValue);
    if ( bTurned )
    {
        /* it was turned to the camera then as it is now */
        for ( lRow = 0 ; lRow < 3 ; lRow++ )
        {
            memcpy(&p_stMoved->a12_xLast[4 * lRow], &_a12_xCamera[4 * lRow], 3 * sizeof(float));
        }
    }
    p_stMoved->xLastRatio = xLastRatio;
    p_stMoved->stElement = *_p_stPlace;
    p_stMoved->hEndBuffer = _hEndBuffer;
    p_stMoved->ulEndOffset = _ulEndOffset;
    p_stMoved->ulIndex = _ulIndex;
    p_stMoved->ulCull = _ulCull;
    GLM_gs_lNbMoved++;
}

void GLM_fn_vRecordMotion(const GLI_tdstVKHandOver *_p_stFrame, VkPipelineLayout _hLayout, VkDescriptorSet _hSet, VkBuffer _hCorners, VkDeviceSize _ulCorners, uint32_t _ulNbCorners)
{
    VkCommandBuffer hCommands = _p_stFrame->hCommands;
    const VkShaderStageFlags ulStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkRenderingAttachmentInfo stColor, stDepth;
    VkRenderingInfo stInfo;
    GLM_tdstMotion stMotion;
    long i;

    memset(&stColor, 0, sizeof(stColor));
    stColor.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    stColor.imageView = GLM_fn_hGetView(GLM_C_lImageMotion);
    stColor.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    stColor.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;       /* outside the clip window: none */
    stColor.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    memset(&stDepth, 0, sizeof(stDepth));
    stDepth.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    stDepth.imageView = GLM_fn_hGetView(GLM_C_lImageDepth);
    stDepth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;      /* read by the shader too */
    stDepth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    stDepth.storeOp = VK_ATTACHMENT_STORE_OP_NONE;
    memset(&stInfo, 0, sizeof(stInfo));
    stInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    stInfo.renderArea.extent = _p_stFrame->stExtent;
    stInfo.layerCount = 1;
    stInfo.colorAttachmentCount = 1;
    stInfo.pColorAttachments = &stColor;
    stInfo.pDepthAttachment = &stDepth;
    M_VK(CmdBeginRendering)(hCommands, &stInfo);
    M_VK(CmdSetScissor)(hCommands, 0, 1, &_p_stFrame->stClipWindow);
    M_VK(CmdSetViewport)(hCommands, 0, 1, &_p_stFrame->stViewport);
    M_VK(CmdBindDescriptorSets)(hCommands, VK_PIPELINE_BIND_POINT_GRAPHICS, _hLayout, 0, 1, &_hSet, 0, NULL);
    memset(&stMotion, 0, sizeof(stMotion));
    memcpy(stMotion.a12_xLast, GLM_gs_a12_xToLast, sizeof(stMotion.a12_xLast));
    memcpy(stMotion.a4_xLastProjection, GLM_gs_a4_xLastProjection, sizeof(stMotion.a4_xLastProjection));
    memcpy(stMotion.a2_xAside, GLM_gs_a2_xAside, sizeof(stMotion.a2_xAside));
    stMotion.a4_xViewport[0] = _p_stFrame->stViewport.x;
    stMotion.a4_xViewport[1] = _p_stFrame->stViewport.y;
    stMotion.a4_xViewport[2] = _p_stFrame->stViewport.width;
    stMotion.a4_xViewport[3] = _p_stFrame->stViewport.height;
    M_VK(CmdBindPipeline)(hCommands, VK_PIPELINE_BIND_POINT_GRAPHICS, GLM_gs_a3_hMotionPipeline[0]);
    M_VK(CmdSetCullMode)(hCommands, VK_CULL_MODE_NONE);
    M_VK(CmdPushConstants)(hCommands, _hLayout, ulStages, 0, sizeof(stMotion), &stMotion);
    M_VK(CmdDraw)(hCommands, 3, 1, 0, 0);
    if ( GLM_gs_lNbMoved != 0 )
    {
        M_VK(CmdBindPipeline)(hCommands, VK_PIPELINE_BIND_POINT_GRAPHICS, GLM_gs_a3_hMotionPipeline[1]);
    }
    for ( i = 0 ; i < GLM_gs_lNbMoved ; i++ )
    {
        const GLM_tdstMoved *p_stMoved = &GLM_gs_a_stMoved[i];
        VkBuffer a2_hBuffer[2];
        VkDeviceSize a2_ulOffset[2];

        memcpy(stMotion.a12_xLast, p_stMoved->a12_xLast, sizeof(stMotion.a12_xLast));
        stMotion.xLastRatio = p_stMoved->xLastRatio;
        a2_hBuffer[0] = p_stMoved->stElement.hBuffer;
        a2_hBuffer[1] = p_stMoved->hEndBuffer;
        a2_ulOffset[0] = p_stMoved->stElement.ulVertexOffset;
        a2_ulOffset[1] = p_stMoved->ulEndOffset;
        M_VK(CmdPushConstants)(hCommands, _hLayout, ulStages, 0, sizeof(stMotion), &stMotion);
        M_VK(CmdSetCullMode)(hCommands, p_stMoved->ulCull);
        M_VK(CmdBindVertexBuffers)(hCommands, 0, 2, a2_hBuffer, a2_ulOffset);
        M_VK(CmdBindIndexBuffer)(hCommands, p_stMoved->stElement.hBuffer, p_stMoved->stElement.ulIndexOffset, VK_INDEX_TYPE_UINT16);
        M_VK(CmdDrawIndexed)(hCommands, p_stMoved->stElement.ulNbIndices, 1, 0, 0, p_stMoved->ulIndex);
    }
    if ( _ulNbCorners != 0 )
    {
        M_VK(CmdBindPipeline)(hCommands, VK_PIPELINE_BIND_POINT_GRAPHICS, GLM_gs_a3_hMotionPipeline[2]);
        M_VK(CmdSetCullMode)(hCommands, VK_CULL_MODE_NONE);
        M_VK(CmdBindVertexBuffers)(hCommands, 0, 1, &_hCorners, &_ulCorners);
        M_VK(CmdDraw)(hCommands, _ulNbCorners, 1, 0, 0);
    }
    M_VK(CmdEndRendering)(hCommands);
}

/* the finished scene is the next picture's last one */
void GLM_fn_vRecordLast(const GLI_tdstVKHandOver *_p_stFrame)
{
    VkRenderingAttachmentInfo stColor;
    VkRenderingInfo stInfo;

    memset(&stColor, 0, sizeof(stColor));
    stColor.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    stColor.imageView = GLM_fn_hGetView(GLM_C_lImageLast);
    stColor.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    stColor.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    stColor.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    memset(&stInfo, 0, sizeof(stInfo));
    stInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    stInfo.renderArea.extent = _p_stFrame->stExtent;
    stInfo.layerCount = 1;
    stInfo.colorAttachmentCount = 1;
    stInfo.pColorAttachments = &stColor;
    M_VK(CmdBeginRendering)(_p_stFrame->hCommands, &stInfo);
    M_VK(CmdSetScissor)(_p_stFrame->hCommands, 0, 1, &stInfo.renderArea);
    GLM_fn_vDrawImage(_p_stFrame->hCommands, GLM_C_lTargetScene, GLM_C_lImageScene);
    M_VK(CmdEndRendering)(_p_stFrame->hCommands);
}
