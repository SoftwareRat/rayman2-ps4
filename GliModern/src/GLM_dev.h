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
} GLM_tdstPipelineDesc;

/* no constants, buffers, mixing or depth, all channels, one sample: the rest is to be filled in. With GLM_C_lShaderImageVertex it is
   for GLM_fn_vDrawWhole, else it reads the scene's data */
void GLM_fn_vInitPipeline(GLM_tdstPipelineDesc *_p_stDesc, long _lVertex, long _lFragment);
/* VK_NULL_HANDLE: it could not be made */
VkPipeline GLM_fn_hMakePipeline(const GLM_tdstPipelineDesc *_p_stDesc);
/* none is made for some time: what making them kept is dropped */
void GLM_fn_vPipelinesMade(void);
/* none made: nothing happens */
void GLM_fn_vDropPipeline(VkPipeline *_p_hPipeline);

/* until no frame in flight uses anything */
void GLM_fn_vWaitForDevice(void);

/* ---- The images, by their numbers (GLM_C_lImage*, GLM_priv.h) ------------------------ */
#define GLM_C_lNoImage          (-1)

long GLM_fn_bOpenImages(void);
long GLM_fn_bMakeImage(long _lImage, VkFormat _eFormat, VkImageUsageFlags _ulUsage, VkExtent2D _stExtent, VkSampleCountFlagBits _eSamples);
void GLM_fn_vDropImageOf(long _lImage);
long GLM_fn_bHasImage(long _lImage);
VkExtent2D GLM_fn_stGetExtent(long _lImage);
VkImageView GLM_fn_hGetView(long _lImage);
/* said before it is read, drawn into (what is in it is kept or not) or copied into, outside a rendering */
void GLM_fn_vUseImage(VkCommandBuffer _hCommands, long _lImage, long _bWrite, long _bKeep, long _bCopy);
/* the driver's target, _p_stWhole large, into an image as large as the frame */
void GLM_fn_vCopyTarget(const GLI_tdstVKHandOver *_p_stFrame, long _lImage, const VkExtent2D *_p_stWhole);
/* the images, and all that was made for them, the drawing over a target and the times */
void GLM_fn_vCloseImages(void);

/* ---- Renderings ---------------------------------------------------------------------- */
#define GLM_C_lLoadNothing      0       /* all of it is drawn over */
#define GLM_C_lLoadKeep         1
#define GLM_C_lLoadClear        2

typedef struct GLM_tdstRendering_
{
    long        a2_lColor[2];           /* images, GLM_C_lNoImage: none */
    const GLI_tdstVKHandOver *p_stDriver;   /* not NULL: into this frame's target of the driver in their place */
    long        lLoad;                  /* GLM_C_lLoad*, the colours */
    float       a4_xClear[4];
    long        lResolve;               /* the image the first one's samples are mixed into */
    long        bDropColor;             /* not needed after it: the samples, once mixed */
    long        lDepth;                 /* an image; cleared to xClearDepth */
    long        bDepthRead;             /* not cleared nor written, and the shaders may read it as well */
    float       xClearDepth;
    long        bDropDepth;
    long        lDepthResolve;          /* the image that gets the depth's first sample */
    VkExtent2D  stExtent;
    const VkRect2D *p_stClip;           /* drawn inside it only, NULL: everywhere; the clear is not held by it */
} GLM_tdstRendering;

/* one colour, nothing of it kept from before, no depth, drawn everywhere: the rest is to be filled in */
void GLM_fn_vInitRendering(GLM_tdstRendering *_p_stRendering, long _lColor, VkExtent2D _stExtent);
void GLM_fn_vBeginRendering(VkCommandBuffer _hCommands, const GLM_tdstRendering *_p_stRendering);
void GLM_fn_vEndRendering(VkCommandBuffer _hCommands);

/* over a whole target of _stExtent, in a rendering: three images read, four constants for the fragment shader */
void GLM_fn_vDrawWhole(VkCommandBuffer _hCommands, VkPipeline _hPipeline, const long *_a3_lImage, VkExtent2D _stExtent, const float *_a4_xConstants);

/* ---- The scene's data ---------------------------------------------------------------- */
/* a buffer for each frame in flight, written by the CPU. All its draws read it from the start to ulColors, and the three parts of it here;
   with it the textures, the shadow map, the glows, and the depth and the mirrored picture where something asks for them */
#define GLM_C_ulAlign           256u    /* where a part of it may start, on any device */
#define GLM_C_ulMaxConstants    112u    /* bytes: a draw's own (GLM_fn_vSetConstants) */

typedef struct GLM_tdstSceneRoom_
{
    uint32_t    ulLights, ulLightBytes;
    uint32_t    ulLists, ulListBytes;
    uint32_t    ulColors, ulColorBytes;
    uint32_t    ulBytes;                /* all of it */
} GLM_tdstSceneRoom;

/* once; 0: this device can not */
long GLM_fn_bMakeSceneData(const GLM_tdstSceneRoom *_p_stRoom);
unsigned char *GLM_fn_p_ucGetSceneData(long _lFrame);
/* the shadow map and the glows, once they are made */
long GLM_fn_bSetSceneMaps(void);
/* before the frame's first rendering; the samplers are the driver's, from _lFirst on */
void GLM_fn_vSetSceneSamplers(long _lFrame, long _lFirst);
void GLM_fn_vSetSceneTexture(long _lFrame, const GLI_tdstVKTexture *_p_stTexture);
/* _lMirror: GLM_C_lNoImage: nothing mirrors */
void GLM_fn_vSetSceneDepth(long _lFrame, long _lDepth, long _lMirror);
void GLM_fn_vCloseSceneData(void);

/* ---- Buffers in the card's memory ---------------------------------------------------- */
typedef struct GLM_tdstBuffer_
{
    VkBuffer        hBuffer;            /* none: VK_NULL_HANDLE */
    VkDeviceMemory  hMemory;
} GLM_tdstBuffer;

/* vertices, and indices of 16 bits */
long GLM_fn_bMakeBuffer(GLM_tdstBuffer *_p_stBuffer, size_t _ulBytes);
long GLM_fn_bHasBuffer(const GLM_tdstBuffer *_p_stBuffer);
/* where to write a part of it, sent by the next call or GLM_fn_vSendBuffers; NULL: it can not be */
void *GLM_fn_p_vFillBuffer(const GLM_tdstBuffer *_p_stBuffer, size_t _ulOffset, size_t _ulBytes);
void GLM_fn_vSendBuffers(void);
void GLM_fn_vDropBuffer(GLM_tdstBuffer *_p_stBuffer);

/* ---- Draws of the scene, into the rendering that was begun last ----------------------- */
/* the first one after GLM_fn_vBeginRendering */
void GLM_fn_vUseSceneData(long _lFrame);
void GLM_fn_vSetViewport(float _xLeft, float _xTop, float _xWidth, float _xHeight);
/* drawn inside it only, from here on */
void GLM_fn_vSetClip(const VkRect2D *_p_stClip);
void GLM_fn_vSetPipeline(VkPipeline _hPipeline);
/* for pipelines with GLM_C_ulSetsCull and GLM_C_ulSetsDepth */
void GLM_fn_vSetCull(long _lCull);      /* GLI_C_lHwCull* */
void GLM_fn_vSetDepth(long _bTest, long _bWrite);
/* at most GLM_C_ulMaxConstants, the same ones for both shaders */
void GLM_fn_vSetConstants(const void *_p_vConstants, uint32_t _ulBytes);
/* the vertices: the frame's scene data, or a buffer with its indices */
void GLM_fn_vSetCorners(uint32_t _ulOffset);
void GLM_fn_vSetBuffer(const GLM_tdstBuffer *_p_stBuffer, size_t _ulIndices);
void GLM_fn_vDraw(uint32_t _ulFirst, uint32_t _ulNb);
void GLM_fn_vDrawMany(uint32_t _ulNbVertices, uint32_t _ulFirst, uint32_t _ulNb);
void GLM_fn_vDrawManyIndexed(uint32_t _ulNbIndices, uint32_t _ulFirst, uint32_t _ulNb);
/* an element of the driver's; the second buffer has the vertices it morphs towards. _ulIndex: of its GLM_tdstDraw */
void GLM_fn_vDrawElement(const GLI_tdstVKElement *_p_stElement, VkBuffer _hEndBuffer, VkDeviceSize _ulEndOffset, uint32_t _ulIndex);

/* ---- The passes' times --------------------------------------------------------------- */
/* those of the frame these commands drew last are added, in ms; then all start again. 0: the device has none */
long GLM_fn_bStartTimes(const GLI_tdstVKHandOver *_p_stFrame, double *_d_dTime, long _lNbPasses);
void GLM_fn_vMarkTime(const GLI_tdstVKHandOver *_p_stFrame, long _lPass, long _bEnd);

#endif /* GLM_DEV_H */
