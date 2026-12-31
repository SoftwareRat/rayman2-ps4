/*
 ----------------------------------------------------------------------------------------
  GLM_devVK.c : the modern renderer's device layer (GLM_dev.h) with Vulkan
 ----------------------------------------------------------------------------------------
 */
#include "GLM_dev.h"

#include <string.h>

/* SPIR-V of shaders/ (generated at build time, CMakeLists.txt) */
#include "GliModern/GLM_Shaders.h"
#include "GliModern/GLM_PassShaders.h"
#include "GliModern/GLM_ShadowShader.h"
#include "GliModern/GLM_GlowShader.h"
#include "GliModern/GLM_MotionShader.h"
#include "GliModern/GLM_GrassShader.h"

#define M_stCode(a_ul)  { a_ul, sizeof(a_ul) }
static const struct
{
    const uint32_t *p_ulCode;
    size_t          ulSize;
} GLM_gs_a_stShaderCode[GLM_C_lNbShaders] =
{
    M_stCode(GLM_gs_a_ulSceneVertex), M_stCode(GLM_gs_a_ulSceneFragment),
    M_stCode(GLM_gs_a_ulShadeVertex), M_stCode(GLM_gs_a_ulShadeFragment),
    M_stCode(GLM_gs_a_ulShadowVertex), M_stCode(GLM_gs_a_ulShadowFragment),
    M_stCode(GLM_gs_a_ulGlowVertex), M_stCode(GLM_gs_a_ulGlowFragment),
    M_stCode(GLM_gs_a_ulImageVertex), M_stCode(GLM_gs_a_ulImageFragment),
    M_stCode(GLM_gs_a_ulToneFragment), M_stCode(GLM_gs_a_ulBloomFragment), M_stCode(GLM_gs_a_ulShowFragment),
    M_stCode(GLM_gs_a_ulSteadyFragment), M_stCode(GLM_gs_a_ulEnlargeFragment),
    M_stCode(GLM_gs_a_ulStillVertex), M_stCode(GLM_gs_a_ulStillFragment),
    M_stCode(GLM_gs_a_ulMovedVertex), M_stCode(GLM_gs_a_ulMovedFragment),
    M_stCode(GLM_gs_a_ulRestlessVertex), M_stCode(GLM_gs_a_ulRestlessFragment),
    M_stCode(GLM_gs_a_ulGrassVertex), M_stCode(GLM_gs_a_ulGrassFragment)
};
static VkShaderModule GLM_gs_a_hShader[GLM_C_lNbShaders];       /* until GLM_fn_vPipelinesMade */
static long GLM_gs_bShaders = 0;        /* there are some */

/*----------------------------------------------------------------------------------------*/
/* Pipelines                                                                               */
/*----------------------------------------------------------------------------------------*/
static VkShaderModule GLM_fn_hGetShader(long _lShader)
{
    VkShaderModule *p_hModule = &GLM_gs_a_hShader[_lShader];

    if ( *p_hModule == VK_NULL_HANDLE )
    {
        VkShaderModuleCreateInfo stInfo;

        GLM_gs_bShaders = 1;
        memset(&stInfo, 0, sizeof(stInfo));
        stInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        stInfo.codeSize = GLM_gs_a_stShaderCode[_lShader].ulSize;
        stInfo.pCode = GLM_gs_a_stShaderCode[_lShader].p_ulCode;
        if ( M_VK(CreateShaderModule)(GLI_g_hVKDevice, &stInfo, NULL, p_hModule) != VK_SUCCESS )
        {
            *p_hModule = VK_NULL_HANDLE;
        }
    }
    return *p_hModule;
}

void GLM_fn_vPipelinesMade(void)
{
    long i;

    for ( i = 0 ; i < GLM_C_lNbShaders && GLM_gs_bShaders ; i++ )
    {
        M_VK(DestroyShaderModule)(GLI_g_hVKDevice, GLM_gs_a_hShader[i], NULL);
        GLM_gs_a_hShader[i] = VK_NULL_HANDLE;
    }
    GLM_gs_bShaders = 0;
}

void GLM_fn_vInitPipeline(GLM_tdstPipelineDesc *_p_stDesc, long _lVertex, long _lFragment, VkPipelineLayout _hLayout)
{
    memset(_p_stDesc, 0, sizeof(*_p_stDesc));
    _p_stDesc->lVertex = _lVertex;
    _p_stDesc->lFragment = _lFragment;
    _p_stDesc->hLayout = _hLayout;
    _p_stDesc->lNbColors = 1;
    _p_stDesc->eSamples = VK_SAMPLE_COUNT_1_BIT;
    _p_stDesc->ulChannels = GLM_C_ulChannelsAll;
}

/* the shaders and their constants; how many stages, 0: one could not be made */
static uint32_t GLM_fn_ulFillStages(VkPipelineShaderStageCreateInfo *_a2_stStage, const GLM_tdstPipelineDesc *_p_stDesc, const VkSpecializationInfo *_p_stConstants)
{
    uint32_t i, ulNbStages = _p_stDesc->lFragment == GLM_C_lNoShader ? 1 : 2;

    memset(_a2_stStage, 0, 2 * sizeof(_a2_stStage[0]));
    for ( i = 0 ; i < ulNbStages ; i++ )
    {
        _a2_stStage[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        _a2_stStage[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
        _a2_stStage[i].module = GLM_fn_hGetShader(i == 0 ? _p_stDesc->lVertex : _p_stDesc->lFragment);
        _a2_stStage[i].pName = "main";
        _a2_stStage[i].pSpecializationInfo = _p_stConstants;
        if ( _a2_stStage[i].module == VK_NULL_HANDLE )
        {
            return 0;
        }
    }
    return ulNbStages;
}

static void GLM_fn_vFillMix(VkPipelineColorBlendAttachmentState *_p_stBlend, long _lMix)
{
    /* without mixing no blending: some devices read the pixel first for it */
    static const struct { VkBlendFactor eSource, eThere; VkBlendOp eOp; } s_a_stMix[] = {
        { VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_ZERO, VK_BLEND_OP_ADD },
        { VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE, VK_BLEND_OP_ADD },
        { VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD },
        { VK_BLEND_FACTOR_ZERO, VK_BLEND_FACTOR_SRC_COLOR, VK_BLEND_OP_ADD },
        { VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_MIN } };

    _p_stBlend->blendEnable = _lMix != GLM_C_lMixNone ? VK_TRUE : VK_FALSE;
    _p_stBlend->srcColorBlendFactor = _p_stBlend->srcAlphaBlendFactor = s_a_stMix[_lMix].eSource;
    _p_stBlend->dstColorBlendFactor = _p_stBlend->dstAlphaBlendFactor = s_a_stMix[_lMix].eThere;
    _p_stBlend->colorBlendOp = _p_stBlend->alphaBlendOp = s_a_stMix[_lMix].eOp;
}

VkPipeline GLM_fn_hMakePipeline(const GLM_tdstPipelineDesc *_p_stDesc)
{
    static const VkFormat s_a_eType[GLM_C_lNbTypes] = { VK_FORMAT_R32G32_SFLOAT, VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT,
                                                        VK_FORMAT_R32_UINT, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SNORM };
    static const VkCompareOp s_a3_eDepth[3] = { VK_COMPARE_OP_GREATER_OR_EQUAL, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS };
    VkSpecializationMapEntry a_stEntry[GLM_C_lMaxConstants];
    VkSpecializationInfo stConstants;
    VkPipelineShaderStageCreateInfo a2_stStage[2];
    VkVertexInputAttributeDescription a_stAttribute[8];
    VkVertexInputBindingDescription a2_stBinding[2];
    VkPipelineVertexInputStateCreateInfo stVertexInput;
    VkPipelineInputAssemblyStateCreateInfo stAssembly;
    VkPipelineViewportStateCreateInfo stViewport;
    VkPipelineRasterizationStateCreateInfo stRaster;
    VkPipelineMultisampleStateCreateInfo stMultisample;
    VkPipelineDepthStencilStateCreateInfo stDepth;
    VkPipelineColorBlendAttachmentState a2_stBlend[2];
    VkPipelineColorBlendStateCreateInfo stBlend;
    VkDynamicState a5_eDynamic[5];
    VkPipelineDynamicStateCreateInfo stDynamic;
    VkPipelineRenderingCreateInfo stRendering;
    VkGraphicsPipelineCreateInfo stInfo;
    VkPipeline hPipeline = VK_NULL_HANDLE;
    uint32_t i;

    for ( i = 0 ; i < GLM_C_lMaxConstants ; i++ )
    {
        a_stEntry[i].constantID = i;
        a_stEntry[i].offset = i * (uint32_t)sizeof(uint32_t);
        a_stEntry[i].size = sizeof(uint32_t);
    }
    stConstants.mapEntryCount = (uint32_t)_p_stDesc->lNbConstants;
    stConstants.pMapEntries = a_stEntry;
    stConstants.dataSize = (size_t)_p_stDesc->lNbConstants * sizeof(uint32_t);
    stConstants.pData = _p_stDesc->a6_ulConstant;

    memset(&stInfo, 0, sizeof(stInfo));
    stInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    stInfo.stageCount = GLM_fn_ulFillStages(a2_stStage, _p_stDesc, _p_stDesc->lNbConstants != 0 ? &stConstants : NULL);
    stInfo.pStages = a2_stStage;
    if ( stInfo.stageCount == 0 || _p_stDesc->lNbAttributes > (long)(sizeof(a_stAttribute) / sizeof(a_stAttribute[0])) )
    {
        return VK_NULL_HANDLE;
    }

    memset(&stVertexInput, 0, sizeof(stVertexInput));
    stVertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    for ( i = 0 ; i < 2 && _p_stDesc->a2_ulStride[i] != 0 ; i++ )
    {
        a2_stBinding[i].binding = i;
        a2_stBinding[i].stride = _p_stDesc->a2_ulStride[i];
        a2_stBinding[i].inputRate = _p_stDesc->bPerInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX;
    }
    stVertexInput.vertexBindingDescriptionCount = i;
    stVertexInput.pVertexBindingDescriptions = a2_stBinding;
    for ( i = 0 ; i < (uint32_t)_p_stDesc->lNbAttributes ; i++ )
    {
        a_stAttribute[i].location = _p_stDesc->d_stAttribute[i].ulLocation;
        a_stAttribute[i].binding = _p_stDesc->d_stAttribute[i].ulBuffer;
        a_stAttribute[i].format = s_a_eType[_p_stDesc->d_stAttribute[i].lType];
        a_stAttribute[i].offset = _p_stDesc->d_stAttribute[i].ulOffset;
    }
    stVertexInput.vertexAttributeDescriptionCount = i;
    stVertexInput.pVertexAttributeDescriptions = a_stAttribute;

    memset(&stAssembly, 0, sizeof(stAssembly));
    stAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    stAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    memset(&stViewport, 0, sizeof(stViewport));
    stViewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    stViewport.viewportCount = stViewport.scissorCount = 1;
    memset(&stRaster, 0, sizeof(stRaster));
    stRaster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    stRaster.polygonMode = VK_POLYGON_MODE_FILL;
    stRaster.cullMode = VK_CULL_MODE_NONE;
    stRaster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;   /* as the driver's (vk_draw.c) */
    stRaster.lineWidth = 1.0f;
    memset(&stMultisample, 0, sizeof(stMultisample));
    stMultisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    stMultisample.rasterizationSamples = _p_stDesc->eSamples;
    stMultisample.alphaToCoverageEnable = _p_stDesc->bCoverage ? VK_TRUE : VK_FALSE;
    memset(&stDepth, 0, sizeof(stDepth));
    stDepth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    stDepth.depthTestEnable = _p_stDesc->bDepthTest ? VK_TRUE : VK_FALSE;
    stDepth.depthWriteEnable = _p_stDesc->bDepthWrite ? VK_TRUE : VK_FALSE;
    stDepth.depthCompareOp = s_a3_eDepth[_p_stDesc->lDepth];
    memset(a2_stBlend, 0, sizeof(a2_stBlend));
    a2_stBlend[0].colorWriteMask = (VkColorComponentFlags)_p_stDesc->ulChannels;    /* the same bits */
    GLM_fn_vFillMix(&a2_stBlend[0], _p_stDesc->lMix);
    a2_stBlend[1] = a2_stBlend[0];
    memset(&stBlend, 0, sizeof(stBlend));
    stBlend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    stBlend.attachmentCount = (uint32_t)_p_stDesc->lNbColors;
    stBlend.pAttachments = a2_stBlend;

    memset(&stDynamic, 0, sizeof(stDynamic));
    stDynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    stDynamic.pDynamicStates = a5_eDynamic;
    a5_eDynamic[stDynamic.dynamicStateCount++] = VK_DYNAMIC_STATE_VIEWPORT;
    a5_eDynamic[stDynamic.dynamicStateCount++] = VK_DYNAMIC_STATE_SCISSOR;
    if ( _p_stDesc->ulSets & GLM_C_ulSetsCull )
    {
        a5_eDynamic[stDynamic.dynamicStateCount++] = VK_DYNAMIC_STATE_CULL_MODE;
    }
    if ( _p_stDesc->ulSets & GLM_C_ulSetsDepth )
    {
        a5_eDynamic[stDynamic.dynamicStateCount++] = VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE;
        a5_eDynamic[stDynamic.dynamicStateCount++] = VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE;
    }
    memset(&stRendering, 0, sizeof(stRendering));
    stRendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    stRendering.colorAttachmentCount = (uint32_t)_p_stDesc->lNbColors;
    stRendering.pColorAttachmentFormats = _p_stDesc->a2_eColorFormat;
    stRendering.depthAttachmentFormat = _p_stDesc->eDepthFormat;
    stInfo.pNext = &stRendering;
    stInfo.pVertexInputState = &stVertexInput;
    stInfo.pInputAssemblyState = &stAssembly;
    stInfo.pViewportState = &stViewport;
    stInfo.pRasterizationState = &stRaster;
    stInfo.pMultisampleState = &stMultisample;
    stInfo.pDepthStencilState = &stDepth;
    stInfo.pColorBlendState = &stBlend;
    stInfo.pDynamicState = &stDynamic;
    stInfo.layout = _p_stDesc->hLayout;
    if ( M_VK(CreateGraphicsPipelines)(GLI_g_hVKDevice, VK_NULL_HANDLE, 1, &stInfo, NULL, &hPipeline) != VK_SUCCESS )
    {
        return VK_NULL_HANDLE;
    }
    return hPipeline;
}
