#include "GliDX6vf/GliDX6vf.h"
#include "GliDX6vf/GliDX6vf_State.h"

unsigned long __cdecl GLI_ulGetTextureMemoryCost(char formatClass, char plane, unsigned int height, unsigned int width)
{
    signed char heightClass;
    signed char widthClass;

    heightClass = (signed char)GLI_lFindFirstSetBit(height);
    widthClass = (signed char)GLI_lFindFirstSetBit(width);
    if (heightClass > 8 || widthClass > 8)      /* the table ends at 256 x 256 */
        return (unsigned long)height * width * 4 * (plane != 0 ? 4 : 3) / 3;
    /* FIX(BUGS.md#39) */
    return (&GLI_g_TextureMemoryCostTable[0][0][0][0])[
        (int)plane * 0x51 + (int)formatClass * 0xa2 + (int)heightClass * 9 + (int)widthClass];
}
