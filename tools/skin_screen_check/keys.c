/* The select screen's keys check (tools/skin_screen_check.py): IPT_fn_vPollMenuKeys of IPT/Specif/sdl_ipt.c with the
   entries of the game's data that a keyboard and a gamepad reach a menu through */
#include "../../Rayman2.exe/src/IPT/Specif/sdl_ipt.c"

#include <stdio.h>

#define C_lMaxWords    12
#define C_lOn          1

enum { eAxisX, eAxisY, eUp, eDown, eRight, eLeft, eEscapeOrStart, eBackspaceOrB, eEnterOrA, eJumpOrA, eLeftOrA, eRightOrB, eAnyOfFive, eShoot, eNbEntries };

static const struct { long lNb; unsigned short a_uwWord[C_lMaxWords]; } gs_a_stData[eNbEntries] =
{
    { 5, { 0xf010, 0, IPT_E_JoyXValue, 0xff92, 0x6e } }, { 5, { 0xf010, 0, IPT_E_JoyYValue, 0xff92, 0x6e } },
    { 2, { 0xf006, 0xc8 } }, { 2, { 0xf006, 0xd0 } }, { 2, { 0xf006, 0xcd } }, { 2, { 0xf006, 0xcb } },
    { 6, { 0xf002, 0xf006, 0x01, 0xf01a, 0, 0x0d } }, { 6, { 0xf002, 0xf006, 0x0e, 0xf01a, 0, 0x0b } },
    { 9, { 0xf002, 0xf002, 0xf006, 0x1c, 0xf006, 0x39, 0xf01a, 0, 0x0a } }, { 9, { 0xf002, 0xf002, 0xf006, 0x1e, 0xf006, 0x48, 0xf01a, 0, 0x0a } },
    { 6, { 0xf002, 0xf006, 0xcb, 0xf01a, 0, 0x0a } }, { 6, { 0xf002, 0xf006, 0xcd, 0xf01a, 0, 0x0b } },
    { 11, { 0xf002, 0xf002, 0xf002, 0xf002, 0xf006, 0x1c, 0xf01a, 0, 0x0a, 0xf006, 0xcb } }, { 2, { 0xf006, 0x4f } }
};

static IPT_tdstKeyWordElement gs_a_stWord[eNbEntries][C_lMaxWords];
static IPT_tdstEntryElement gs_a_stEntry[eNbEntries];
static int gs_iFailed = 0, gs_iChecks = 0;

#define M_CHECK(bCond) \
    do { gs_iChecks++; if (!(bCond)) { gs_iFailed++; printf("FAILED line %d: %s\n", __LINE__, #bCond); } } while (0)

/* the engine's side of the gamepad page's rebinding, which is not checked here */
IPT_tdstInput IPT_g_hInputStructure;
unsigned long IPT_g_ulPadAndJoyButtonFlag[32];
void IPT_fn_vActivateEntryElement(IPT_tdxHandleToEntryElement _hEntryElement) { }
void IPT_fn_vDesactivateEntryElement(IPT_tdxHandleToEntryElement _hEntryElement) { }
unsigned char IPT_fn_bChangeIPTValue(IPT_tdxHandleToEntryElement _hElement, unsigned char ucWhichTest) { return IPT_C_FALSE; }
void GAM_fn_vReadStringInUbiIniFile(char *_szKey, char *_szID, unsigned long _ulSize, char *_szBuffer) { _szBuffer[0] = '\0'; }
void GAM_fn_vWriteStringInUbiIniFile(char *_szKey, char *_szID, char *_szBuffer) { }

/* one step: the entries of ulOn are on, the axes always, as the engine has them */
static unsigned long fn_ulStep(unsigned long ulOn, float xX, float xY)
{
    long i;

    for (i = 0; i < eNbEntries; i++)
        gs_a_stEntry[i].lState = i <= eAxisY || ((ulOn >> i) & 1) ? C_lOn : C_lNotPressed;
    gs_a_stEntry[eAxisX].xAnalogicValue = xX;
    gs_a_stEntry[eAxisY].xAnalogicValue = xY;
    IPT_fn_vPollMenuKeys();
    return IPT_fn_ulTakeMenuKeys();
}

static unsigned long fn_ulPress(unsigned long ulOn, float xX, float xY)
{
    fn_ulStep(0, 0.0f, 0.0f);
    return fn_ulStep(ulOn, xX, xY);
}

#define M_On(eEntry) (1ul << (eEntry))

int main(void)
{
    const unsigned long ulPadA = M_On(eEnterOrA) | M_On(eJumpOrA) | M_On(eLeftOrA) | M_On(eAnyOfFive);
    const unsigned long ulPadB = M_On(eBackspaceOrB) | M_On(eRightOrB);
    long i, w;

    for (i = 0; i < eNbEntries; i++)
    {
        for (w = 0; w < C_lMaxWords; w++)
            gs_a_stWord[i][w].u_ElementUnion.swKeyWord = (short)gs_a_stData[i].a_uwWord[w];
        gs_a_stEntry[i].ulNumberOfKeyWordElement = (unsigned long)gs_a_stData[i].lNb;
        gs_a_stEntry[i].d_stKeyWordElementArray = gs_a_stWord[i];
        gs_a_stEntry[i].bIsActivate = IPT_C_TRUE;
    }
    IPT_g_hInputStructure.ulNumberOfEntryElement = eNbEntries;
    IPT_g_hInputStructure.d_stEntryElementArray = gs_a_stEntry;

    /* not held: the game keeps its entries */
    M_CHECK(fn_ulPress(M_On(eUp), 0.0f, 0.0f) == 0 && gs_a_stEntry[eUp].lState == C_lOn);

    /* what opened the screen does not act in it */
    IPT_fn_vHoldMenuKeys(TRUE);
    M_CHECK(fn_ulStep(ulPadA, 0.0f, 80.0f) == 0);

    M_CHECK(fn_ulPress(M_On(eUp), 0.0f, 0.0f) == IPT_C_ulMenuUp && gs_a_stEntry[eUp].lState == C_lNotPressed);
    M_CHECK(fn_ulPress(M_On(eDown), 0.0f, 0.0f) == IPT_C_ulMenuDown);
    M_CHECK(fn_ulPress(M_On(eLeft) | M_On(eLeftOrA) | M_On(eAnyOfFive), 0.0f, 0.0f) == IPT_C_ulMenuLeft);
    M_CHECK(fn_ulPress(M_On(eRight) | M_On(eRightOrB), 0.0f, 0.0f) == IPT_C_ulMenuRight);
    M_CHECK(fn_ulPress(M_On(eEnterOrA) | M_On(eAnyOfFive), 0.0f, 0.0f) == IPT_C_ulMenuConfirm);
    M_CHECK(fn_ulPress(M_On(eEscapeOrStart), 0.0f, 0.0f) == IPT_C_ulMenuBack);
    M_CHECK(fn_ulPress(M_On(eShoot), 0.0f, 0.0f) == 0);

    M_CHECK(fn_ulPress(ulPadA, 0.0f, 0.0f) == IPT_C_ulMenuConfirm);
    M_CHECK(fn_ulPress(ulPadB, 0.0f, 0.0f) == IPT_C_ulMenuBack);
    M_CHECK(fn_ulPress(0, 0.0f, -100.0f) == IPT_C_ulMenuUp);
    M_CHECK(fn_ulPress(0, 0.0f, 100.0f) == IPT_C_ulMenuDown);
    M_CHECK(fn_ulPress(0, -100.0f, 0.0f) == IPT_C_ulMenuLeft);
    M_CHECK(fn_ulPress(0, 100.0f, 0.0f) == IPT_C_ulMenuRight);

    /* a stick held a little off its place, and one that trembles where it counts as pressed: one step */
    M_CHECK(fn_ulPress(0, 0.0f, 40.0f) == 0);
    M_CHECK(fn_ulPress(0, 0.0f, 51.0f) == IPT_C_ulMenuDown && fn_ulStep(0, 0.0f, 45.0f) == 0 && fn_ulStep(0, 0.0f, 51.0f) == 0);
    M_CHECK(fn_ulStep(0, 0.0f, 20.0f) == 0 && fn_ulStep(0, 0.0f, 51.0f) == IPT_C_ulMenuDown);
    M_CHECK(fn_ulStep(0, 0.0f, -100.0f) == IPT_C_ulMenuUp);

    /* let go: the press that closed the screen stays from the game until it ends */
    fn_ulPress(ulPadB, 0.0f, 0.0f);
    IPT_fn_vHoldMenuKeys(FALSE);
    M_CHECK(fn_ulStep(ulPadB, 0.0f, 0.0f) == 0 && gs_a_stEntry[eBackspaceOrB].lState == C_lNotPressed);
    fn_ulStep(0, 0.0f, 0.0f);
    fn_ulStep(ulPadB, 0.0f, 0.0f);
    M_CHECK(gs_a_stEntry[eBackspaceOrB].lState == C_lOn && gs_a_stEntry[eAxisY].lState == C_lOn);

    printf("skin_screen_check, keys: %d checks, %d failed\n", gs_iChecks, gs_iFailed);
    return gs_iFailed != 0;
}
