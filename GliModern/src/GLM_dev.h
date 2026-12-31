#ifndef GLM_DEV_H
#define GLM_DEV_H
/*
 ----------------------------------------------------------------------------------------
  GLM_dev.h : the modern renderer's device layer: what its passes ask of the graphics
  card, in its own words. GLM_devVK.c answers with Vulkan.
 ----------------------------------------------------------------------------------------
 */
#include "GliVKvf/GliVKvf.h"

/* the shaders (shaders/), built in */
#define GLM_C_lShaderSceneVertex        0
#define GLM_C_lShaderSceneFragment      1
#define GLM_C_lShaderShadeVertex        2
#define GLM_C_lShaderShadeFragment      3
#define GLM_C_lShaderShadowVertex       4
#define GLM_C_lShaderShadowFragment     5
#define GLM_C_lShaderGlowVertex         6
#define GLM_C_lShaderGlowFragment       7
#define GLM_C_lShaderImageVertex        8
#define GLM_C_lShaderImageFragment      9
#define GLM_C_lShaderToneFragment       10
#define GLM_C_lShaderBloomFragment      11
#define GLM_C_lShaderShowFragment       12
#define GLM_C_lShaderSteadyFragment     13
#define GLM_C_lShaderEnlargeFragment    14
#define GLM_C_lShaderStillVertex        15
#define GLM_C_lShaderStillFragment      16
#define GLM_C_lShaderMovedVertex        17
#define GLM_C_lShaderMovedFragment      18
#define GLM_C_lShaderRestlessVertex     19
#define GLM_C_lShaderRestlessFragment   20
#define GLM_C_lShaderGrassVertex        21
#define GLM_C_lShaderGrassFragment      22
#define GLM_C_lNbShaders                23
#define GLM_C_lNoShader                 (-1)

/* what a vertex shader reads of a buffer */
#define GLM_C_lType2Floats      0
#define GLM_C_lType3Floats      1
#define GLM_C_lType4Floats      2
#define GLM_C_lTypeWord         3
#define GLM_C_lType4Bytes       4       /* 0 to 1 */
#define GLM_C_lType4SignedBytes 5       /* -1 to 1 */
#define GLM_C_lNbTypes          6

typedef struct GLM_tdstAttribute_
{
    uint32_t    ulLocation, ulBuffer;
    long        lType;
    uint32_t    ulOffset;
} GLM_tdstAttribute;

#define GLM_C_ulElementSize     52      /* a resident element's vertex */

/* how a pixel is mixed with what is there */
#define GLM_C_lMixNone          0
#define GLM_C_lMixAdd           1
#define GLM_C_lMixOver          2       /* the shader's colour has its alpha in it */
#define GLM_C_lMixTimes         3       /* what is there times the shader's colour */
#define GLM_C_lMixLeast         4       /* the lesser of the two */

/* the depth is 1 at the camera's near plane and 0 far away, the shadow map's the other way round */
#define GLM_C_lDepthNearer      0       /* nearer or the same */
#define GLM_C_lDepthSame        1
#define GLM_C_lDepthLess        2

#define GLM_C_ulChannelsAll     15u     /* R 1, G 2, B 4, A 8 */

#define GLM_C_ulSetsCull        1u      /* said while drawing, not here */
#define GLM_C_ulSetsDepth       2u

#define GLM_C_lMaxConstants     6

typedef struct GLM_tdstPipelineDesc_
{
    long        lVertex, lFragment;                 /* GLM_C_lShader* */
    uint32_t    a6_ulConstant[GLM_C_lMaxConstants]; /* the shaders' constant_id 0, 1, .. */
    long        lNbConstants;
    const GLM_tdstAttribute *d_stAttribute;
    long        lNbAttributes;
    uint32_t    a2_ulStride[2];                     /* of the buffers read, 0: none */
    long        bPerInstance;
    VkFormat    a2_eColorFormat[2];
    long        lNbColors;
    VkFormat    eDepthFormat;
    VkSampleCountFlagBits eSamples;
    long        lMix;
    uint32_t    ulChannels;                         /* those written */
    long        bCoverage;                          /* the alpha says how many samples */
    long        bDepthTest, bDepthWrite, lDepth;
    uint32_t    ulSets;                             /* GLM_C_ulSets* */
    VkPipelineLayout hLayout;
} GLM_tdstPipelineDesc;

/* no constants, buffers, mixing or depth, all channels, one sample: the rest is to be filled in */
void GLM_fn_vInitPipeline(GLM_tdstPipelineDesc *_p_stDesc, long _lVertex, long _lFragment, VkPipelineLayout _hLayout);
/* VK_NULL_HANDLE: it could not be made */
VkPipeline GLM_fn_hMakePipeline(const GLM_tdstPipelineDesc *_p_stDesc);
/* none is made for some time: what making them kept is dropped */
void GLM_fn_vPipelinesMade(void);

#endif /* GLM_DEV_H */
