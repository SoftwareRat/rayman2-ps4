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
    long              lCull;            /* GLI_C_lHwCull* */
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

/* the whole picture as the camera moved, then what moved by itself, then the triangles with a scrolled texture, which only mark it */
static long GLM_fn_bMakeMotionPipelines(VkFormat _eDepthFormat)
{
    static const GLM_tdstAttribute a2_stAttribute[2] = { { 0, 0, GLM_C_lType3Floats, 0 }, { 4, 1, GLM_C_lType3Floats, 0 } };
    /* GLM_scene.c's GLM_tdstCorner */
    static const GLM_tdstAttribute a2_stCornerAttribute[2] = { { 0, 0, GLM_C_lType3Floats, 0 }, { 6, 0, GLM_C_lTypeWord, 36 } };
    static const uint32_t a3_ulWritten[3] = { GLM_C_ulChannelsAll, 7u, 4u };
    long i;

    for ( i = 0 ; i < 3 ; i++ )
    {
        GLM_tdstPipelineDesc stDesc;

        if ( GLM_gs_a3_hMotionPipeline[i] != VK_NULL_HANDLE )
        {
            continue;
        }
        GLM_fn_vInitPipeline(&stDesc, GLM_C_lShaderStillVertex + 2 * i, GLM_C_lShaderStillFragment + 2 * i);
        stDesc.a2_eColorFormat[0] = C_eMotionFormat;
        stDesc.eDepthFormat = _eDepthFormat;
        stDesc.ulChannels = a3_ulWritten[i];
        stDesc.ulSets = GLM_C_ulSetsCull;
        stDesc.bDepthTest = i != 0;
        stDesc.lDepth = i == 1 ? GLM_C_lDepthSame : GLM_C_lDepthNearer;     /* the scene's own pixels, holes in a texture too */
        if ( i != 0 )
        {
            stDesc.d_stAttribute = i == 1 ? a2_stAttribute : a2_stCornerAttribute;
            stDesc.lNbAttributes = 2;
            stDesc.a2_ulStride[0] = i == 1 ? GLM_C_ulElementSize : GLM_C_ulCornerSize;
            stDesc.a2_ulStride[1] = i == 1 ? GLM_C_ulElementSize : 0;
        }
        GLM_gs_a3_hMotionPipeline[i] = GLM_fn_hMakePipeline(&stDesc);
        if ( GLM_gs_a3_hMotionPipeline[i] == VK_NULL_HANDLE )
        {
            return 0;
        }
    }
    return 1;
}

long GLM_fn_bMakeMotion(const GLI_tdstVKHandOver *_p_stFrame, VkFormat _eColorFormat, VkFormat _eDepthFormat)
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
           && GLM_fn_bMakeMotionPipelines(_eDepthFormat);
}

void GLM_fn_vCloseMotion(void)
{
    long i;

    for ( i = 0 ; i < 3 ; i++ )
    {
        GLM_fn_vDropPipeline(&GLM_gs_a3_hMotionPipeline[i]);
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
                      const GLI_tdstVKElement *_p_stPlace, VkBuffer _hEndBuffer, VkDeviceSize _ulEndOffset, uint32_t _ulIndex, long _lCull)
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
    p_stMoved->lCull = _lCull;
    GLM_gs_lNbMoved++;
}

void GLM_fn_vRecordMotion(const GLI_tdstVKHandOver *_p_stFrame, uint32_t _ulCorners, uint32_t _ulNbCorners)
{
    GLM_tdstRendering stRendering;
    GLM_tdstMotion stMotion;
    long i;

    GLM_fn_vInitRendering(&stRendering, GLM_C_lImageMotion, _p_stFrame->stExtent);
    stRendering.lLoad = GLM_C_lLoadClear;       /* outside the clip window: none */
    stRendering.lDepth = GLM_C_lImageDepth;
    stRendering.bDepthRead = 1;                 /* by the shader too */
    stRendering.p_stClip = &_p_stFrame->stClipWindow;
    GLM_fn_vBeginRendering(_p_stFrame->hCommands, &stRendering);
    GLM_fn_vUseSceneData(_p_stFrame->lFrame);
    GLM_fn_vSetViewport(_p_stFrame->stViewport.x, _p_stFrame->stViewport.y, _p_stFrame->stViewport.width, _p_stFrame->stViewport.height);
    memset(&stMotion, 0, sizeof(stMotion));
    memcpy(stMotion.a12_xLast, GLM_gs_a12_xToLast, sizeof(stMotion.a12_xLast));
    memcpy(stMotion.a4_xLastProjection, GLM_gs_a4_xLastProjection, sizeof(stMotion.a4_xLastProjection));
    memcpy(stMotion.a2_xAside, GLM_gs_a2_xAside, sizeof(stMotion.a2_xAside));
    stMotion.a4_xViewport[0] = _p_stFrame->stViewport.x;
    stMotion.a4_xViewport[1] = _p_stFrame->stViewport.y;
    stMotion.a4_xViewport[2] = _p_stFrame->stViewport.width;
    stMotion.a4_xViewport[3] = _p_stFrame->stViewport.height;
    GLM_fn_vSetPipeline(GLM_gs_a3_hMotionPipeline[0]);
    GLM_fn_vSetCull(GLI_C_lHwCullNone);
    GLM_fn_vSetConstants(&stMotion, sizeof(stMotion));
    GLM_fn_vDraw(0, 3);
    if ( GLM_gs_lNbMoved != 0 )
    {
        GLM_fn_vSetPipeline(GLM_gs_a3_hMotionPipeline[1]);
    }
    for ( i = 0 ; i < GLM_gs_lNbMoved ; i++ )
    {
        const GLM_tdstMoved *p_stMoved = &GLM_gs_a_stMoved[i];

        memcpy(stMotion.a12_xLast, p_stMoved->a12_xLast, sizeof(stMotion.a12_xLast));
        stMotion.xLastRatio = p_stMoved->xLastRatio;
        GLM_fn_vSetConstants(&stMotion, sizeof(stMotion));
        GLM_fn_vSetCull(p_stMoved->lCull);
        GLM_fn_vDrawElement(&p_stMoved->stElement, p_stMoved->hEndBuffer, p_stMoved->ulEndOffset, p_stMoved->ulIndex);
    }
    if ( _ulNbCorners != 0 )
    {
        GLM_fn_vSetPipeline(GLM_gs_a3_hMotionPipeline[2]);
        GLM_fn_vSetCull(GLI_C_lHwCullNone);
        GLM_fn_vSetCorners(_ulCorners);
        GLM_fn_vDraw(0, _ulNbCorners);
    }
    GLM_fn_vEndRendering(_p_stFrame->hCommands);
}

/* the finished scene is the next picture's last one */
void GLM_fn_vRecordLast(const GLI_tdstVKHandOver *_p_stFrame)
{
    GLM_tdstRendering stRendering;

    GLM_fn_vInitRendering(&stRendering, GLM_C_lImageLast, _p_stFrame->stExtent);
    GLM_fn_vBeginRendering(_p_stFrame->hCommands, &stRendering);
    GLM_fn_vDrawImage(_p_stFrame->hCommands, GLM_C_lTargetScene, GLM_C_lImageScene);
    GLM_fn_vEndRendering(_p_stFrame->hCommands);
}
