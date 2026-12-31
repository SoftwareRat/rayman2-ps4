/*
 ----------------------------------------------------------------------------------------
  GLM_devVK.c : the modern renderer's device layer (GLM_dev.h) with Vulkan
 ----------------------------------------------------------------------------------------
 */
#include "GLM_priv.h"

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

typedef struct GLM_tdstImage_
{
    VkImage               hImage;
    VkDeviceMemory        hMemory;
    VkImageView           hView;
    VkDescriptorSet       hSet;             /* it alone, for GLM_fn_vDrawWhole; none: never read */
    VkFormat              eFormat;
    VkExtent2D            stExtent;
    VkSampleCountFlagBits eSamples;
    VkImageLayout         eLayout;          /* what it was used for last */
    VkPipelineStageFlags2 ulStage;
    VkAccessFlags2        ulAccess;
} GLM_tdstImage;

static GLM_tdstImage         GLM_gs_a_stImage[GLM_C_lNbImages];
static VkDescriptorSetLayout GLM_gs_hImageSetLayout = VK_NULL_HANDLE;
static VkDescriptorPool      GLM_gs_hImagePool = VK_NULL_HANDLE;
static VkPipelineLayout      GLM_gs_hImageLayout = VK_NULL_HANDLE;
static VkSampler             GLM_gs_hImageSampler = VK_NULL_HANDLE;     /* in every set: between pixels, none beyond the edge */

/* the passes' times */
static VkQueryPool           GLM_gs_a_hTimes[C_lVKNbFrames];
static uint32_t              GLM_gs_a_ulTimed[C_lVKNbFrames];       /* the passes that ran, a bit each */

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

void GLM_fn_vDropPipeline(VkPipeline *_p_hPipeline)
{
    M_VK(DestroyPipeline)(GLI_g_hVKDevice, *_p_hPipeline, NULL);
    *_p_hPipeline = VK_NULL_HANDLE;
}

void GLM_fn_vWaitForDevice(void)
{
    M_VK(DeviceWaitIdle)(GLI_g_hVKDevice);
}

/*----------------------------------------------------------------------------------------*/
/* The images                                                                              */
/*----------------------------------------------------------------------------------------*/
static void GLM_fn_vDropImage(GLM_tdstImage *_p_stImage)
{
    if ( _p_stImage->hSet != VK_NULL_HANDLE )
    {
        M_VK(FreeDescriptorSets)(GLI_g_hVKDevice, GLM_gs_hImagePool, 1, &_p_stImage->hSet);
    }
    M_VK(DestroyImageView)(GLI_g_hVKDevice, _p_stImage->hView, NULL);
    M_VK(DestroyImage)(GLI_g_hVKDevice, _p_stImage->hImage, NULL);
    M_VK(FreeMemory)(GLI_g_hVKDevice, _p_stImage->hMemory, NULL);
    memset(_p_stImage, 0, sizeof(*_p_stImage));
}

/* made again only where the driver's target changed, for which the driver waited for the device */
long GLM_fn_bMakeImage(long _lImage, VkFormat _eFormat, VkImageUsageFlags _ulUsage, VkExtent2D _stExtent, VkSampleCountFlagBits _eSamples)
{
    GLM_tdstImage *p_stImage = &GLM_gs_a_stImage[_lImage];
    VkImageAspectFlags ulAspect = (_ulUsage & VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT) ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;

    if ( p_stImage->hView != VK_NULL_HANDLE && p_stImage->eFormat == _eFormat && p_stImage->eSamples == _eSamples
         && p_stImage->stExtent.width == _stExtent.width && p_stImage->stExtent.height == _stExtent.height )
    {
        return 1;
    }
    GLM_fn_vDropImage(p_stImage);
    if ( !GLI_fn_bCreateVKImage(_eFormat, _ulUsage, ulAspect, (long)_stExtent.width, (long)_stExtent.height, 1, (long)_eSamples,
                                &p_stImage->hImage, &p_stImage->hMemory, &p_stImage->hView) )
    {
        return 0;
    }
    p_stImage->eFormat = _eFormat;
    p_stImage->stExtent = _stExtent;
    p_stImage->eSamples = _eSamples;
    p_stImage->eLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if ( _ulUsage & VK_IMAGE_USAGE_SAMPLED_BIT )
    {
        VkDescriptorSetAllocateInfo stAlloc;
        VkDescriptorImageInfo stInfo;
        VkWriteDescriptorSet stWrite;

        memset(&stAlloc, 0, sizeof(stAlloc));
        stAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        stAlloc.descriptorPool = GLM_gs_hImagePool;
        stAlloc.descriptorSetCount = 1;
        stAlloc.pSetLayouts = &GLM_gs_hImageSetLayout;
        if ( M_VK(AllocateDescriptorSets)(GLI_g_hVKDevice, &stAlloc, &p_stImage->hSet) != VK_SUCCESS )
        {
            p_stImage->hSet = VK_NULL_HANDLE;
            return 0;
        }
        memset(&stInfo, 0, sizeof(stInfo));
        stInfo.imageView = p_stImage->hView;
        stInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        memset(&stWrite, 0, sizeof(stWrite));
        stWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        stWrite.dstSet = p_stImage->hSet;
        stWrite.descriptorCount = 1;
        stWrite.descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        stWrite.pImageInfo = &stInfo;
        M_VK(UpdateDescriptorSets)(GLI_g_hVKDevice, 1, &stWrite, 0, NULL);
    }
    return 1;
}

long GLM_fn_bHasImage(long _lImage)
{
    return GLM_gs_a_stImage[_lImage].hImage != VK_NULL_HANDLE;
}

VkExtent2D GLM_fn_stGetExtent(long _lImage)
{
    return GLM_gs_a_stImage[_lImage].stExtent;
}

VkImageView GLM_fn_hGetView(long _lImage)
{
    return GLM_gs_a_stImage[_lImage].hView;
}

/* the barrier from an image's last use to this one; what a pass writes it writes whole, so nothing is kept, or it says so. The scene's
   depth is read as an attachment and by the shader at once */
void GLM_fn_vUseImage(VkCommandBuffer _hCommands, long _lImage, long _bWrite, long _bKeep, long _bCopy)
{
    GLM_tdstImage *p_stImage = &GLM_gs_a_stImage[_lImage];
    long bDepth = _lImage == GLM_C_lImageDepth || _lImage == GLM_C_lImageDepthOne || _lImage == GLM_C_lImageShadow;
    VkImageLayout eLayout;
    VkPipelineStageFlags2 ulStage;
    VkAccessFlags2 ulAccess;

    if ( !_bWrite )
    {
        eLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        ulStage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        ulAccess = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        if ( _lImage == GLM_C_lImageDepth )
        {
            eLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
            ulStage |= VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
            ulAccess |= VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        }
        if ( p_stImage->eLayout == eLayout )
        {
            return;
        }
    }
    else if ( _bCopy )
    {
        eLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        ulStage = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        ulAccess = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    }
    else if ( bDepth )
    {
        eLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        ulStage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
        ulAccess = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        if ( _lImage == GLM_C_lImageDepthOne )
        {
            ulStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;      /* resolved into: a depth too counts as a colour there */
            ulAccess = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
        }
    }
    else
    {
        eLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ulStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
        ulAccess = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    }
    GLI_fn_vVKImageBarrier(_hCommands, p_stImage->hImage, bDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT,
                           _bWrite && !_bKeep ? VK_IMAGE_LAYOUT_UNDEFINED : p_stImage->eLayout, eLayout,
                           p_stImage->ulStage, p_stImage->ulAccess, ulStage, ulAccess);
    p_stImage->eLayout = eLayout;
    p_stImage->ulStage = ulStage;
    p_stImage->ulAccess = _bWrite ? ulAccess : 0;       /* after a read only the order counts */
}

void GLM_fn_vDropImageOf(long _lImage)
{
    GLM_fn_vDropImage(&GLM_gs_a_stImage[_lImage]);
}

/* what the driver drew so far into an image of the frame's size */
void GLM_fn_vCopyTarget(const GLI_tdstVKHandOver *_p_stFrame, long _lImage, const VkExtent2D *_p_stWhole)
{
    VkImageCopy stCopy;

    GLI_fn_vVKImageBarrier(_p_stFrame->hCommands, _p_stFrame->hTargetImage, VK_IMAGE_ASPECT_COLOR_BIT,
                           VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    memset(&stCopy, 0, sizeof(stCopy));
    stCopy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    stCopy.srcSubresource.layerCount = 1;
    stCopy.dstSubresource = stCopy.srcSubresource;
    stCopy.extent.width = _p_stFrame->stExtent.width;
    stCopy.extent.height = _p_stFrame->stExtent.height;
    stCopy.extent.depth = 1;
    if ( _p_stWhole->width != _p_stFrame->stExtent.width || _p_stWhole->height != _p_stFrame->stExtent.height )
    {
        VkImageBlit stBlit;

        memset(&stBlit, 0, sizeof(stBlit));
        stBlit.srcSubresource = stBlit.dstSubresource = stCopy.srcSubresource;
        stBlit.srcOffsets[1].x = (int32_t)_p_stWhole->width;
        stBlit.srcOffsets[1].y = (int32_t)_p_stWhole->height;
        stBlit.dstOffsets[1].x = (int32_t)_p_stFrame->stExtent.width;
        stBlit.dstOffsets[1].y = (int32_t)_p_stFrame->stExtent.height;
        stBlit.srcOffsets[1].z = stBlit.dstOffsets[1].z = 1;
        M_VK(CmdBlitImage)(_p_stFrame->hCommands, _p_stFrame->hTargetImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           GLM_gs_a_stImage[_lImage].hImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &stBlit, VK_FILTER_LINEAR);
    }
    else
    {
        M_VK(CmdCopyImage)(_p_stFrame->hCommands, _p_stFrame->hTargetImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           GLM_gs_a_stImage[_lImage].hImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &stCopy);
    }
    GLI_fn_vVKImageBarrier(_p_stFrame->hCommands, _p_stFrame->hTargetImage, VK_IMAGE_ASPECT_COLOR_BIT,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                           VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, 0, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
}

/*----------------------------------------------------------------------------------------*/
/* Renderings                                                                              */
/*----------------------------------------------------------------------------------------*/
void GLM_fn_vInitRendering(GLM_tdstRendering *_p_stRendering, long _lColor, VkExtent2D _stExtent)
{
    memset(_p_stRendering, 0, sizeof(*_p_stRendering));
    _p_stRendering->a2_lColor[0] = _lColor;
    _p_stRendering->a2_lColor[1] = _p_stRendering->lResolve = _p_stRendering->lDepth = _p_stRendering->lDepthResolve = GLM_C_lNoImage;
    _p_stRendering->stExtent = _stExtent;
}

static void GLM_fn_vFillAttachment(VkRenderingAttachmentInfo *_p_stOut, VkImageView _hView, VkImageLayout _eLayout)
{
    memset(_p_stOut, 0, sizeof(*_p_stOut));
    _p_stOut->sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    _p_stOut->imageView = _hView;
    _p_stOut->imageLayout = _eLayout;
}

void GLM_fn_vBeginRendering(VkCommandBuffer _hCommands, const GLM_tdstRendering *_p_stRendering)
{
    static const VkAttachmentLoadOp s_a3_eLoad[3] = { VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_LOAD_OP_CLEAR };
    VkRenderingAttachmentInfo a2_stColor[2], stDepth;
    VkRenderingInfo stInfo;

    memset(&stInfo, 0, sizeof(stInfo));
    stInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    stInfo.renderArea.extent = _p_stRendering->stExtent;
    stInfo.layerCount = 1;
    stInfo.pColorAttachments = a2_stColor;
    while ( stInfo.colorAttachmentCount < 2 && (_p_stRendering->a2_lColor[stInfo.colorAttachmentCount] != GLM_C_lNoImage
                                                || (stInfo.colorAttachmentCount == 0 && _p_stRendering->p_stDriver != NULL)) )
    {
        VkRenderingAttachmentInfo *p_stColor = &a2_stColor[stInfo.colorAttachmentCount];

        GLM_fn_vFillAttachment(p_stColor, _p_stRendering->p_stDriver != NULL ? _p_stRendering->p_stDriver->hColorView
                                          : GLM_fn_hGetView(_p_stRendering->a2_lColor[stInfo.colorAttachmentCount]), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        p_stColor->loadOp = s_a3_eLoad[_p_stRendering->lLoad];
        p_stColor->storeOp = _p_stRendering->bDropColor ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        memcpy(p_stColor->clearValue.color.float32, _p_stRendering->a4_xClear, sizeof(_p_stRendering->a4_xClear));
        stInfo.colorAttachmentCount++;
    }
    if ( _p_stRendering->lResolve != GLM_C_lNoImage )
    {
        a2_stColor[0].resolveMode = VK_RESOLVE_MODE_AVERAGE_BIT;
        a2_stColor[0].resolveImageView = GLM_fn_hGetView(_p_stRendering->lResolve);
        a2_stColor[0].resolveImageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }
    if ( _p_stRendering->lDepth != GLM_C_lNoImage )
    {
        GLM_fn_vFillAttachment(&stDepth, GLM_fn_hGetView(_p_stRendering->lDepth),
                               _p_stRendering->bDepthRead ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);
        stDepth.loadOp = _p_stRendering->bDepthRead ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
        stDepth.storeOp = _p_stRendering->bDepthRead ? VK_ATTACHMENT_STORE_OP_NONE
                          : _p_stRendering->bDropDepth ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        stDepth.clearValue.depthStencil.depth = _p_stRendering->xClearDepth;
        if ( _p_stRendering->lDepthResolve != GLM_C_lNoImage )
        {
            stDepth.resolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
            stDepth.resolveImageView = GLM_fn_hGetView(_p_stRendering->lDepthResolve);
            stDepth.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
        }
        stInfo.pDepthAttachment = &stDepth;
    }
    M_VK(CmdBeginRendering)(_hCommands, &stInfo);
    M_VK(CmdSetScissor)(_hCommands, 0, 1, _p_stRendering->p_stClip != NULL ? _p_stRendering->p_stClip : &stInfo.renderArea);
}

void GLM_fn_vEndRendering(VkCommandBuffer _hCommands)
{
    M_VK(CmdEndRendering)(_hCommands);
}

/* what draws an image over a whole target needs: a set for each image, three of them to a draw, four floats */
long GLM_fn_bOpenImages(void)
{
    VkSamplerCreateInfo stSampler;
    VkDescriptorSetLayoutBinding a2_stBinding[2];
    VkDescriptorSetLayoutCreateInfo stSetLayout;
    VkDescriptorPoolSize a2_stSize[2];
    VkDescriptorPoolCreateInfo stPool;
    VkDescriptorSetLayout a3_hSetLayout[3];
    VkPushConstantRange stRange;
    VkPipelineLayoutCreateInfo stLayout;

    if ( GLM_gs_hImageLayout != VK_NULL_HANDLE )
    {
        return 1;
    }
    memset(&stSampler, 0, sizeof(stSampler));
    stSampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    stSampler.magFilter = stSampler.minFilter = VK_FILTER_LINEAR;
    stSampler.addressModeU = stSampler.addressModeV = stSampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if ( M_VK(CreateSampler)(GLI_g_hVKDevice, &stSampler, NULL, &GLM_gs_hImageSampler) != VK_SUCCESS )
    {
        return 0;
    }
    memset(a2_stBinding, 0, sizeof(a2_stBinding));
    a2_stBinding[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    a2_stBinding[1].binding = 1;
    a2_stBinding[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    a2_stBinding[1].pImmutableSamplers = &GLM_gs_hImageSampler;
    a2_stBinding[0].descriptorCount = a2_stBinding[1].descriptorCount = 1;
    a2_stBinding[0].stageFlags = a2_stBinding[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    memset(&stSetLayout, 0, sizeof(stSetLayout));
    stSetLayout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    stSetLayout.bindingCount = 2;
    stSetLayout.pBindings = a2_stBinding;
    a2_stSize[0].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    a2_stSize[1].type = VK_DESCRIPTOR_TYPE_SAMPLER;
    a2_stSize[0].descriptorCount = a2_stSize[1].descriptorCount = GLM_C_lNbImages;
    memset(&stPool, 0, sizeof(stPool));
    stPool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    stPool.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    stPool.maxSets = GLM_C_lNbImages;
    stPool.poolSizeCount = 2;
    stPool.pPoolSizes = a2_stSize;
    if ( M_VK(CreateDescriptorSetLayout)(GLI_g_hVKDevice, &stSetLayout, NULL, &GLM_gs_hImageSetLayout) != VK_SUCCESS
         || M_VK(CreateDescriptorPool)(GLI_g_hVKDevice, &stPool, NULL, &GLM_gs_hImagePool) != VK_SUCCESS )
    {
        return 0;
    }
    a3_hSetLayout[0] = a3_hSetLayout[1] = a3_hSetLayout[2] = GLM_gs_hImageSetLayout;
    stRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    stRange.offset = 0;
    stRange.size = 4 * sizeof(float);
    memset(&stLayout, 0, sizeof(stLayout));
    stLayout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    stLayout.setLayoutCount = 3;
    stLayout.pSetLayouts = a3_hSetLayout;
    stLayout.pushConstantRangeCount = 1;
    stLayout.pPushConstantRanges = &stRange;
    return M_VK(CreatePipelineLayout)(GLI_g_hVKDevice, &stLayout, NULL, &GLM_gs_hImageLayout) == VK_SUCCESS;
}

VkPipelineLayout GLM_fn_hGetImageLayout(void)
{
    return GLM_gs_hImageLayout;
}

void GLM_fn_vDrawWhole(VkCommandBuffer _hCommands, VkPipeline _hPipeline, const long *_a3_lImage, VkExtent2D _stExtent, const float *_a4_xConstants)
{
    VkDescriptorSet a3_hSet[3];
    VkViewport stViewport;
    long i;

    for ( i = 0 ; i < 3 ; i++ )
    {
        a3_hSet[i] = GLM_gs_a_stImage[_a3_lImage[i]].hSet;
    }
    memset(&stViewport, 0, sizeof(stViewport));
    stViewport.width = (float)_stExtent.width;
    stViewport.height = (float)_stExtent.height;
    stViewport.maxDepth = 1.0f;
    M_VK(CmdSetViewport)(_hCommands, 0, 1, &stViewport);
    M_VK(CmdBindPipeline)(_hCommands, VK_PIPELINE_BIND_POINT_GRAPHICS, _hPipeline);
    M_VK(CmdBindDescriptorSets)(_hCommands, VK_PIPELINE_BIND_POINT_GRAPHICS, GLM_gs_hImageLayout, 0, 3, a3_hSet, 0, NULL);
    M_VK(CmdPushConstants)(_hCommands, GLM_gs_hImageLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4 * sizeof(float), _a4_xConstants);
    M_VK(CmdDraw)(_hCommands, 3, 1, 0, 0);
}

/*----------------------------------------------------------------------------------------*/
/* The passes' times                                                                       */
/*----------------------------------------------------------------------------------------*/
long GLM_fn_bStartTimes(const GLI_tdstVKHandOver *_p_stFrame, double *_d_dTime, long _lNbPasses)
{
    VkQueryPool *p_hTimes = &GLM_gs_a_hTimes[_p_stFrame->lFrame];
    long lPass;

    if ( *p_hTimes == VK_NULL_HANDLE )
    {
        VkQueryPoolCreateInfo stInfo;

        memset(&stInfo, 0, sizeof(stInfo));
        stInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        stInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        stInfo.queryCount = 2 * GLM_C_lMaxPasses;
        if ( M_VK(CreateQueryPool)(GLI_g_hVKDevice, &stInfo, NULL, p_hTimes) != VK_SUCCESS )
        {
            *p_hTimes = VK_NULL_HANDLE;
            return 0;
        }
    }
    for ( lPass = 0 ; lPass < _lNbPasses ; lPass++ )
    {
        uint64_t a2_ulTime[2];

        if ( (GLM_gs_a_ulTimed[_p_stFrame->lFrame] & (1u << lPass))
             && M_VK(GetQueryPoolResults)(GLI_g_hVKDevice, *p_hTimes, (uint32_t)(2 * lPass), 2, sizeof(a2_ulTime), a2_ulTime,
                                          sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS )
        {
            _d_dTime[lPass] += (double)(a2_ulTime[1] - a2_ulTime[0]) * GLI_g_stVKDeviceProperties.limits.timestampPeriod * 1e-6;
        }
    }
    GLM_gs_a_ulTimed[_p_stFrame->lFrame] = 0;
    M_VK(CmdResetQueryPool)(_p_stFrame->hCommands, *p_hTimes, 0, 2 * GLM_C_lMaxPasses);
    return 1;
}

void GLM_fn_vMarkTime(const GLI_tdstVKHandOver *_p_stFrame, long _lPass, long _bEnd)
{
    M_VK(CmdWriteTimestamp2)(_p_stFrame->hCommands, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                             GLM_gs_a_hTimes[_p_stFrame->lFrame], (uint32_t)(2 * _lPass + (_bEnd ? 1 : 0)));
    if ( _bEnd )
    {
        GLM_gs_a_ulTimed[_p_stFrame->lFrame] |= 1u << _lPass;
    }
}

void GLM_fn_vCloseImages(void)
{
    long i;

    for ( i = 0 ; i < GLM_C_lNbImages ; i++ )
    {
        GLM_fn_vDropImage(&GLM_gs_a_stImage[i]);
    }
    for ( i = 0 ; i < C_lVKNbFrames ; i++ )
    {
        M_VK(DestroyQueryPool)(GLI_g_hVKDevice, GLM_gs_a_hTimes[i], NULL);
        GLM_gs_a_hTimes[i] = VK_NULL_HANDLE;
        GLM_gs_a_ulTimed[i] = 0;
    }
    M_VK(DestroyDescriptorPool)(GLI_g_hVKDevice, GLM_gs_hImagePool, NULL);
    M_VK(DestroyPipelineLayout)(GLI_g_hVKDevice, GLM_gs_hImageLayout, NULL);
    M_VK(DestroyDescriptorSetLayout)(GLI_g_hVKDevice, GLM_gs_hImageSetLayout, NULL);
    M_VK(DestroySampler)(GLI_g_hVKDevice, GLM_gs_hImageSampler, NULL);
    GLM_gs_hImageSampler = VK_NULL_HANDLE;
    GLM_gs_hImagePool = VK_NULL_HANDLE;
    GLM_gs_hImageLayout = VK_NULL_HANDLE;
    GLM_gs_hImageSetLayout = VK_NULL_HANDLE;
}
