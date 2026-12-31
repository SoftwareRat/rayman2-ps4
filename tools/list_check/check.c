/* tools/list_check.py: the sorted list of see-through triangles (GliShared/src/clip), driven without a renderer */
#include "GliDX6vf/GliDX6vf.h"
#include "GliDX6vf/GliDX6vf_State.h"
#include "GliDX6vf/clip_staging.h"
#include "GliDX6vf/GLI_DX6Constants.h"
#include "GLI.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int s_iChecks = 0, s_iFailed = 0;
#define M_CHECK(_b) do { s_iChecks++; if (!(_b)) { s_iFailed++; printf("line %d: %s\n", __LINE__, #_b); } } while (0)

struct GLI_tdstInternalGlobalValuesFor3dEngine_ *GLI_BIG_GLOBALS;

#define C_lMaxDrawn     (2 * GLI_C_lZListeNbNodes)
#define C_lTriangleSize 0x60
#define C_lSpriteSize   0x80
#define C_ulTriangle    0x2u    /* the draw mask's bit of a node that holds a triangle */

static float    s_a_fDrawn[C_lMaxDrawn];    /* the number in each drawn triangle's first corner */
static long     s_lNbDrawn, s_lNbDraws, s_lLongest;

static void __cdecl fn_vDraw(DWORD _ulType, DWORD _ulVertexType, void *_p_vVertices, DWORD _ulCount, DWORD _ulFlags)
{
    const unsigned char *p_ucVertices = (const unsigned char *)_p_vVertices;
    DWORD i;

    (void)_ulType; (void)_ulVertexType; (void)_ulFlags;
    s_lNbDraws++;
    if ((long)_ulCount > s_lLongest)
        s_lLongest = (long)_ulCount;
    for (i = 0; i < _ulCount / 3 && s_lNbDrawn < C_lMaxDrawn; i++)
        memcpy(&s_a_fDrawn[s_lNbDrawn++], p_ucVertices + i * C_lTriangleSize, sizeof(float));
}

/* the rest of the renderer, which only sets states here */
void GLI_ApplyViewingListInitialRenderState(void) {}
void GLI_ApplyViewingListNodeRenderState(GLI_tdstInternalGlobalValuesFor3dEngine *ctx) { (void)ctx; }
void __cdecl GLI_vSetGlobalAlpha(MTH_tdxReal a) { (void)a; }

static void fn_vSend(long _lNumber, long _bSprite, float _fKey)
{
    GLI_tdstZListe *p_stList = (GLI_tdstZListe *)GLI_BIG_GLOBALS->p_TheZListe;
    long lSize = _bSprite ? C_lSpriteSize : C_lTriangleSize;
    float fNumber = (float)_lNumber;
    unsigned int ulKey;

    memcpy(&ulKey, &_fKey, sizeof(ulKey));
    memset(p_stList->p_ucAllocCursor, 0, (size_t)lSize);
    memcpy(p_stList->p_ucAllocCursor, &fNumber, sizeof(fNumber));
    if (_bSprite)   /* its second triangle begins with the fourth corner */
        memcpy(p_stList->p_ucAllocCursor + 0x60, &fNumber, sizeof(fNumber));
    GLI_BIG_GLOBALS->lCurrentDrawMask = _bSprite ? 0 : (long)C_ulTriangle;
    GLI_InsertListNode(ulKey);
    p_stList->p_ucAllocCursor += lSize;
}

/* _lNb of one kind with the same states at one depth, drawn last one first */
static void fn_vCheckRow(long _lNb, long _bSprite)
{
    long i, lEach = _bSprite ? 2 : 1, bInOrder = 1;

    s_lNbDrawn = s_lNbDraws = s_lLongest = 0;
    for (i = 0; i < _lNb; i++)
        fn_vSend(i, _bSprite, 0.01f);
    GLI_DRV_xSendListToViewport(NULL);
    M_CHECK(s_lNbDrawn == _lNb * lEach);
    M_CHECK(s_lLongest * (long)(C_lTriangleSize / 3) <= GLI_STAGING_BUFFER_SIZE);
    M_CHECK(s_lNbDraws == (_lNb * lEach * C_lTriangleSize + GLI_STAGING_BUFFER_SIZE - 1) / GLI_STAGING_BUFFER_SIZE);
    for (i = 0; i < s_lNbDrawn; i++)
        bInOrder = bInOrder && s_a_fDrawn[i] == (float)(_lNb - 1 - i / lEach);
    M_CHECK(bInOrder);
}

/* what does not fit is left out */
static void fn_vCheckFull(void)
{
    GLI_tdstZListe *p_stList = (GLI_tdstZListe *)GLI_BIG_GLOBALS->p_TheZListe;
    float fKey = 0.01f;
    long i, j;

    s_lNbDrawn = s_lNbDraws = s_lLongest = 0;
    GLI_BIG_GLOBALS->lCurrentDrawMask = (long)C_ulTriangle;
    GLI_BIG_GLOBALS->lClippingModeMask = -1;
    for (i = 0; i < GLI_C_lZListeNbNodes + 5; i++)
    {
        GLI_ResetStagingCursor();
        memset(GLI_g_StagingBuffer, 0, C_lTriangleSize);
        for (j = 0; j < 3; j++)
            memcpy(GLI_g_StagingBuffer + 0x20 * j + 0x0c, &fKey, sizeof(fKey));
        GLI_AppendTrianglePipelineTerminal();
        (*GLI_g_PipelineLabels[GLI_g_PipelineCount - 1])();
        GLI_g_PipelineCount = 0;
    }
    M_CHECK(p_stList->p_stNodeCursor - p_stList->a_stNode == GLI_C_lZListeNbNodes);
    GLI_DRV_xSendListToViewport(NULL);
    M_CHECK(s_lNbDrawn == GLI_C_lZListeNbNodes);
}

int main(void)
{
    static const GLI_tdstDriverDevice s_stDevice = { .vDrawPrimitive = fn_vDraw };
    GLI_tdstZListe *p_stList = (GLI_tdstZListe *)calloc(1, sizeof(GLI_tdstZListe));

    GLI_BIG_GLOBALS = (GLI_tdstInternalGlobalValuesFor3dEngine *)calloc(1, sizeof(*GLI_BIG_GLOBALS));
    p_stList->p_ucAllocBase = (unsigned char *)malloc(GLI_C_lZListeDataSize);
    GLI_BIG_GLOBALS->p_TheZListe = (void *)p_stList;
    GLI_g_p_stDevice = &s_stDevice;
    GLI_DRV_xClearViewingList();
    fn_vCheckRow(1, 0);
    fn_vCheckRow(1000, 0);
    fn_vCheckRow(1001, 0);
    fn_vCheckRow(GLI_C_lZListeNbNodes, 0);
    fn_vCheckRow(500, 1);
    fn_vCheckRow(501, 1);
    fn_vCheckFull();
    printf("list_check: %d checks, %d failed\n", s_iChecks, s_iFailed);
    return s_iFailed != 0;
}
