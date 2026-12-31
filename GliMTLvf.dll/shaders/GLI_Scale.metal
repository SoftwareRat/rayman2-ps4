/*
 ----------------------------------------------------------------------------------------
  GLI_Scale.metal : the picture drawn at another size than the window's, fitted to it with a
  linear filter (the Vulkan driver's blit): one triangle over the whole target.
 ----------------------------------------------------------------------------------------
 */
#include <metal_stdlib>
using namespace metal;

struct GLI_tdstScaleVertex
{
    float4 v4_Position [[position]];
    float2 v2_UV;
};

vertex GLI_tdstScaleVertex GLI_fn_stScaleVertex(uint ulVertex [[vertex_id]])
{
    float2 v2_UV = float2((ulVertex & 1u) != 0u ? 2.0 : 0.0, (ulVertex & 2u) != 0u ? 2.0 : 0.0);
    GLI_tdstScaleVertex stOut;

    stOut.v4_Position = float4(v2_UV.x * 2.0 - 1.0, 1.0 - v2_UV.y * 2.0, 0.0, 1.0);
    stOut.v2_UV = v2_UV;
    return stOut;
}

fragment float4 GLI_fn_v4ScaleFragment(GLI_tdstScaleVertex stIn [[stage_in]], texture2d<float> hPicture [[texture(0)]])
{
    constexpr sampler stLinear(coord::normalized, address::clamp_to_edge, filter::linear);

    return float4(hPicture.sample(stLinear, stIn.v2_UV).rgb, 1.0);
}
