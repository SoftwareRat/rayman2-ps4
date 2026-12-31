/*
 =======================================================================================
  Name        : HieShow.c
  Description : Rayman as he is set to look, alone and turning in his idle

  The menus have no Rayman to show: the Menu level's main actor is another one, and in the
  pause he stands still in whatever he was doing. So his idle is played here from the
  family's own animation, into matrices of this file: no actor, state or channel of the
  game is touched.
 =======================================================================================
 */

#include <math.h>
#include <string.h>
#include "GAM.h"
#include "SPO.h"
#include "HIE/HieSpObj.h"
#include "HIE/HieShow.h"
#include "SPO/HieDraw.h"
#include "SPO/HieMtStk.h"
#include "POS.h"
#include "GAM/Family.h"
#include "GAM/ObjsTbls.h"
#include "GAM/STRUCTUR/State.h"
#include "GAM/STRUCTUR/Anim_s.h"
#include "GAM/PlayAnim.h"
#include "GAM/PlayAnim/Interpol/a3x_mem.h"
#include "GAM/PlayAnim/Interpol/a3x_cach.h"
#include "GLD/GLD_Pub.h"
#include "GLI/light_st.h"
#include "GLI/light.h"
#include "GLI/watrplan.h"
#include "GLI/Camera.h"
#include "GLI/Vpt3D.h"

#define C_lNbRaymanStates   312     /* no other family of the game has as many */
#define C_lIdleState        0
#define C_lMaxChannels      64
#define C_lMaxFathers       16      /* how deep his channels hang on each other */

/* where he stands before the camera, in the game's units; he is about 2 high */
#define C_xDistance         3.2f
#define C_xFeet             0.27f   /* under the middle, of the distance */
#define C_xLean             0.3f    /* radians to the player: seen a little from above, else the nose hides the eyes */

typedef struct tdstPart_
{
    long                     bUsed;
    long                     lFather;       /* a channel; -1: none */
    void                     *hObject;      /* NULL: moves its children only */
    MTH3D_tdstVector         *p_stZoom;
    POS_tdstCompletePosition stMatrix;      /* in the father's */
} tdstPart;

static tdstPart gs_a_stPart[C_lMaxChannels];
static MTH_tdxReal gs_xTime = 0.0f;
static GLI_tdstLight gs_stAmbient, gs_stLamp;

static tdxHandleToFamilyList fn_hRaymanFamily(void)
{
    tdxHandleToFamilyList hFamily;
    long i;

    LST2_M_DynamicForEachElementOf(&g_stEngineStructure.hFamilyList, hFamily, i)
    {
        if ((long)LST2_M_StaticGetNumberOfElements(&hFamily->hForStateArray) == C_lNbRaymanStates)
            return hFamily;
    }
    return NULL;
}

static const tdstAnim3d *fn_p_stIdleOf(tdxHandleToFamilyList _hFamily)
{
    tdxHandleToState hState;
    long i;

    LST2_M_StaticForEachElementOf(&_hFamily->hForStateArray, hState, i)
    {
        if (i == C_lIdleState)
            return hState->p_stAnim;
    }
    return NULL;
}

long HIE_fn_bCanShowRayman(void)
{
    tdxHandleToFamilyList hFamily = fn_hRaymanFamily();
    const tdstAnim3d *p_stAnim = hFamily != NULL ? fn_p_stIdleOf(hFamily) : NULL;

    return p_stAnim != NULL && p_stAnim->uwNumberOfFrames != 0 && p_stAnim->ucFrameRate != 0 && hFamily->h_DefaultObjectsTable != NULL;
}

/* gs_a_stPart from the idle at gs_xTime; a morph between two parts (his eyes) shows the first */
static void fn_vPoseParts(void)
{
    tdxHandleToFamilyList hFamily = fn_hRaymanFamily();
    const tdstAnim3d *p_stAnim = fn_p_stIdleOf(hFamily);
    const tdstObjectsTablesList *p_stTable = hFamily->h_DefaultObjectsTable;
    MTH_tdxReal xFrame = fmodf(gs_xTime * (MTH_tdxReal)p_stAnim->ucFrameRate, (MTH_tdxReal)p_stAnim->uwNumberOfFrames);
    unsigned short uwFrame = (unsigned short)xFrame;
    tdstA3dGENERAL *p_stGeneral = fn_p_GetA3dGENERAL(p_stAnim->uwNumOfA3dGENERAL, uwFrame);
    const tdstOnlyFrame *p_stFrame = &p_stOnlyFrames[p_stGeneral->uwNumOfFirstOnlyFrame + (unsigned short)(uwFrame - p_stGeneral->uwStartFrame)];
    tdstChannel *p_stChannel = &p_stChannels[p_stGeneral->uwNumOfFirstChannel];
    long i;

    memset(gs_a_stPart, 0, sizeof(gs_a_stPart));
    for (i = 0; i < p_stGeneral->uwNumberOfChannels; i++, p_stChannel++)
    {
        unsigned short uwNTTO = p_stFrames[p_stChannel->uwNumOfFirstFrame + p_stFrame->uwNumOfSavedFrame].uwNumOfNTTO;
        tdstPart *p_stPart;

        if (p_stChannel->uwChannelNumber >= C_lMaxChannels)
            continue;
        p_stPart = &gs_a_stPart[p_stChannel->uwChannelNumber];
        p_stPart->bUsed = 1;
        p_stPart->lFather = -1;
        PLA_fn_vGetChannelMatrix(p_stGeneral, p_stChannel, uwFrame, xFrame - (MTH_tdxReal)uwFrame, &p_stPart->stMatrix);
        if (uwNTTO != SEB_Invalid && (p_stNTTO[uwNTTO].uwTypeOfObject & 0x00FF) == TE_GraphicObject
            && p_stNTTO[uwNTTO].ucNumberInTable < p_stTable->wNumberOfElement)
        {
            const tdstObjectsTableElement *p_stElement = &p_stTable->d_stObjectsTable[p_stNTTO[uwNTTO].ucNumberInTable];

            if (p_stElement->wTypeOfTarget == C_wTdO_PhysicalObject)
            {
                p_stPart->hObject = p_stElement->h_Target;
                p_stPart->p_stZoom = p_stElement->p_stCustomZoom;
            }
        }
    }
    for (i = 0; i < p_stFrame->uwHierarchyNbCouples; i++)
    {
        const tdstHierarchy *p_stCouple = &p_stHierarchies[p_stFrame->uwNumOfFirstHierarchyCouple + i];

        if (p_stCouple->uwChild < C_lMaxChannels && p_stCouple->uwFather < C_lMaxChannels)
            gs_a_stPart[p_stCouple->uwChild].lFather = p_stCouple->uwFather;
    }
}

static void fn_vSendModule(struct GLD_tdstViewportAttributes_ *_p_stVpt, POS_tdstCompletePosition *_p_stMatrix, unsigned long _ulType, void *_p_vObject,
                           long _lDrawMask)
{
    HIE_tdstSuperObject stModule;
    POS_tdstCompletePosition stGlobal;

    memset(&stModule, 0, sizeof(stModule));
    stModule.ulTypeOfLinkedObject = _ulType;
    stModule.hLinkedObject.p_Void = _p_vObject;
    stModule.hLocalMatrix = _p_stMatrix;
    stModule.hGlobalMatrix = &stGlobal;
    stModule.lLastComputeFrame = HIE_fn_lGetGlobalMatrixFrameCounter() - 1;
    if (stModule.lLastComputeFrame == HIE_C_lCounterNotValid)
        stModule.lLastComputeFrame--;
    stModule.lDrawModeMask = _lDrawMask;
    stModule.fTransparenceLevel = 255.0f;
    HIE_fn_vSendCharacterModulesToViewPort(_p_stVpt, &stModule, _lDrawMask);
}

static void fn_vSendParts(struct GLD_tdstViewportAttributes_ *_p_stVpt, const POS_tdstCompletePosition *_p_stPlace)
{
    long i;

    fn_vPoseParts();
    for (i = 0; i < C_lMaxChannels; i++)
    {
        const tdstPart *p_stPart = &gs_a_stPart[i];
        POS_tdstCompletePosition stMatrix = p_stPart->stMatrix, stSum;
        long lFather, lDepth, lDrawMask = GLI_C_lAllIsEnable;

        if (!p_stPart->bUsed || p_stPart->hObject == NULL)
            continue;
        if (p_stPart->p_stZoom != NULL)
        {
            POS_tdstCompletePosition stZoom;
            MTH3D_tdstVector stI = { p_stPart->p_stZoom->xX, 0.0f, 0.0f }, stJ = { 0.0f, p_stPart->p_stZoom->xY, 0.0f }, stK = { 0.0f, 0.0f, p_stPart->p_stZoom->xZ };

            POS_fn_vSetIdentityMatrix(&stZoom);
            POS_fn_vSetScaleMatrix(&stZoom, &stI, &stJ, &stK);
            POS_fn_vMulMatrixMatrix(&stSum, &stMatrix, &stZoom);
            stMatrix = stSum;
            if (stI.xX * stJ.xY * stK.xZ < 0.0f)
                lDrawMask &= ~GLI_C_lNotInvertBackfaces;
        }
        for (lFather = p_stPart->lFather, lDepth = 0; lFather >= 0 && lDepth < C_lMaxFathers; lFather = gs_a_stPart[lFather].lFather, lDepth++)
        {
            if (!gs_a_stPart[lFather].bUsed)
                break;
            POS_fn_vMulMatrixMatrix(&stSum, &gs_a_stPart[lFather].stMatrix, &stMatrix);
            stMatrix = stSum;
        }
        POS_fn_vMulMatrixMatrix(&stSum, (POS_tdstCompletePosition *)_p_stPlace, &stMatrix);
        fn_vSendModule(_p_stVpt, &stSum, HIE_C_ulPO, p_stPart->hObject, lDrawMask);
    }
}

static void fn_vSetLight(GLI_tdstLight *_p_stLight, long _lType, MTH_tdxReal _xR, MTH_tdxReal _xG, MTH_tdxReal _xB)
{
    memset(_p_stLight, 0, sizeof(*_p_stLight));
    _p_stLight->lTypeOfLight = _lType;
    _p_stLight->b_lOnOff = 1;
    _p_stLight->bValid = 1;
    _p_stLight->ucObjectLighted = GLI_C_LightMap | GLI_C_LightPerso;
    _p_stLight->ucIsAlpha = 2;      /* its colour only */
    _p_stLight->stColor.xR = _xR;
    _p_stLight->stColor.xG = _xG;
    _p_stLight->stColor.xB = _xB;
    POS_fn_vSetIdentityMatrix(&_p_stLight->stMatrix);
}

/* the axis a parallel light shines along is its matrix's K */
static void fn_vAimLight(GLI_tdstLight *_p_stLight, const POS_tdstCompletePosition *_p_stFromCamera, MTH_tdxReal _xX, MTH_tdxReal _xY, MTH_tdxReal _xZ)
{
    MTH3D_tdstVector stI = { 1.0f, 0.0f, 0.0f }, stJ = { 0.0f, 1.0f, 0.0f }, stK, stAxis;
    MTH_tdxReal xLength = sqrtf(_xX * _xX + _xY * _xY + _xZ * _xZ);

    stAxis.xX = _xX / xLength;
    stAxis.xY = _xY / xLength;
    stAxis.xZ = _xZ / xLength;
    POS_fn_vMulMatrixVector(&stK, (POS_tdstCompletePosition *)_p_stFromCamera, &stAxis);
    POS_fn_vSetRotationMatrix(&_p_stLight->stMatrix, &stI, &stJ, &stK);
}

static void fn_vLean(MTH3D_tdstVector *_p_stAxis)
{
    MTH_tdxReal xSin = sinf(C_xLean), xCos = cosf(C_xLean), xY = _p_stAxis->xY;

    _p_stAxis->xY = xY * xCos + _p_stAxis->xZ * xSin;
    _p_stAxis->xZ = _p_stAxis->xZ * xCos - xY * xSin;
}

void HIE_fn_vShowRayman(struct GLD_tdstViewportAttributes_ *_p_stVpt, MTH_tdxReal _xSeconds, MTH_tdxReal _xTurn, MTH_tdxReal _xAside)
{
    GLI_tdstCamera *p_stCamera = ((GLI_tdstSpecificAttributesFor3D *)_p_stVpt->p_vSpecificToXD)->p_stCam;
    POS_tdstCompletePosition stBefore, stFromCamera, stPlace;
    MTH_tdxReal xEdge = -p_stCamera->stNormPlaneRight.xZ / p_stCamera->stNormPlaneRight.xX;
    /* he faces the player, not the way the camera looks */
    MTH_tdxReal xAngle = _xTurn + atanf(_xAside * xEdge), xSin = sinf(xAngle), xCos = cosf(xAngle);
    /* the camera's space: X to the left of the picture, Y up, Z away from the player; an actor looks along -Y */
    MTH3D_tdstVector stI = { -xCos, 0.0f, -xSin }, stJ = { -xSin, 0.0f, xCos }, stK = { 0.0f, 1.0f, 0.0f }, stAt;
    char cFog = GLI_cGlobalFogIsOn, cSinus = GLI_fn_SinusEffect_vGetState();

    gs_xTime += _xSeconds;
    stAt.xX = -_xAside * xEdge * C_xDistance;
    stAt.xY = -C_xFeet * C_xDistance;
    stAt.xZ = C_xDistance;
    fn_vLean(&stI);
    fn_vLean(&stJ);
    fn_vLean(&stK);
    POS_fn_vSetIdentityMatrix(&stBefore);
    POS_fn_vSetRotationMatrix(&stBefore, &stI, &stJ, &stK);
    POS_fn_vSetTranslationVector(&stBefore, &stAt);
    POS_fn_vInvertMatrix(&stFromCamera, &p_stCamera->stMatrix);
    POS_fn_vMulMatrixMatrix(&stPlace, &stFromCamera, &stBefore);

    fn_vSetLight(&gs_stAmbient, GLI_C_lAmbientLight, 0.55f, 0.55f, 0.6f);
    fn_vSetLight(&gs_stLamp, GLI_C_lParallelLight, 0.6f, 0.58f, 0.5f);
    fn_vAimLight(&gs_stLamp, &stFromCamera, 0.5f, -0.6f, 0.8f);
    /* a level's fog and waves are the scene's */
    GLI_cGlobalFogIsOn = 0;
    GLI_vFogOff();
    GLI_fn_SinusEffect_vSetState(0);
    HIE_fn_vInitMatrixStack();
    HIE_fn_bInitCameraMatrixStack(_p_stVpt);
    GLI_xSetViewportLightsOnOff(0);
    GLI_vAddLightToViewport(_p_stVpt, &gs_stAmbient);
    GLI_vAddLightToViewport(_p_stVpt, &gs_stLamp);
    GLI_vResetTableOfActiveLightsForChar(1);
    fn_vSendParts(_p_stVpt, &stPlace);
    GLI_vPopLightsInViewport(_p_stVpt, 2);
    GLI_xSetViewportLightsOnOff(1);
    GLI_fn_SinusEffect_vSetState(cSinus);
    GLI_cGlobalFogIsOn = cFog;
    if (cFog)
        GLI_vFogOn();
}
