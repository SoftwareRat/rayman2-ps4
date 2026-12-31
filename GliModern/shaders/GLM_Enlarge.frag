/*
 ----------------------------------------------------------------------------------------
  GLM_Enlarge.frag : a smaller picture to the target's size. Where there is an edge along it, by the
  first step of AMD's FidelityFX Super Resolution 1 (EASU), read pixel by pixel instead of by
  gathers; where the four pixels around are alike by Catmull and Rom's curve, which costs less than
  half and looks the same there. Its second step, which sharpens, is left out: it costs more than it
  brings (docs/PLAN.md).

  Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.

  Permission is hereby granted, free of charge, to any person obtaining a copy
  of this software and associated documentation files (the "Software"), to deal
  in the Software without restriction, including without limitation the rights
  to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
  copies of the Software, and to permit persons to whom the Software is
  furnished to do so, subject to the following conditions:

  The above copyright notice and this permission notice shall be included in
  all copies or substantial portions of the Software.

  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
  IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
  FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
  AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
  LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
  OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
  THE SOFTWARE.
 ----------------------------------------------------------------------------------------
 */
#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 0) uniform texture2D u_Image;
layout(set = 0, binding = 1) uniform sampler u_Linear;
layout(push_constant) uniform GLM_tdstOver
{
    vec2  v_Pixel;          /* 1 / the size drawn into */
    float xFirst;
    float xSecond;
} p;
layout(location = 0) out vec4 o_Color;

const float C_xEdge = 32.0 / 255.0;     /* the four differ by less: no edge */

/* where the picture changes around one of the four pixels, and whether it is an edge or a thin line; a above, b left, d right, e below */
void GLM_fn_vAddWay(inout vec2 _v_Way, inout float _xEdge, float _xShare, float a, float b, float c, float d, float e)
{
    vec2 v_Way = vec2(d - b, e - a);
    vec2 v_Most = max(abs(vec2(d, e) - c), abs(c - vec2(b, a)));
    vec2 v_Edge = clamp(abs(v_Way) / max(v_Most, 1e-5), 0.0, 1.0);

    _v_Way += v_Way * _xShare;
    _xEdge += dot(v_Edge, v_Edge) * _xShare;
}

/* one pixel's part: Lanczos' curve with two lobes, turned and stretched along the edge */
void GLM_fn_vAddPixel(inout vec4 _v_Sum, vec2 _v_Off, vec2 _v_Way, vec2 _v_Stretch, float _xLobe, float _xEnd, vec3 _v_Color)
{
    vec2  v = vec2(dot(_v_Off, _v_Way), dot(_v_Off, vec2(-_v_Way.y, _v_Way.x))) * _v_Stretch;
    float d2 = min(dot(v, v), _xEnd);
    float xBase = 2.0 / 5.0 * d2 - 1.0, xWindow = _xLobe * d2 - 1.0;
    float w = (25.0 / 16.0 * xBase * xBase - (25.0 / 16.0 - 1.0)) * xWindow * xWindow;

    _v_Sum += vec4(_v_Color, 1.0) * w;
}

ivec2 g_stAt, g_stEnd;

vec3 GLM_fn_vRead(int x, int y)
{
    return texelFetch(u_Image, clamp(g_stAt + ivec2(x, y), ivec2(0), g_stEnd), 0).rgb;
}

float GLM_fn_xLuma(vec3 c)
{
    return c.g + 0.5 * (c.r + c.b);
}

/* Catmull and Rom's curve, five reads between pixels */
vec4 GLM_fn_vCurve(vec2 v_Size, vec2 v_In)
{
    vec2 v1 = vec2(g_stAt) + 0.5, t = v_In;
    vec2 w0 = t * (-0.5 + t * (1.0 - 0.5 * t)), w1 = 1.0 + t * t * (-2.5 + 1.5 * t), w2 = t * (0.5 + t * (2.0 - 1.5 * t)), w3 = t * t * (-0.5 + 0.5 * t);
    vec2 w12 = w1 + w2, a = (v1 - 1.0) / v_Size, m = (v1 + w2 / w12) / v_Size, z = (v1 + 2.0) / v_Size;
    vec4 r = vec4(textureLod(sampler2D(u_Image, u_Linear), m, 0.0).rgb, 1.0) * w12.x * w12.y;
    r += vec4(textureLod(sampler2D(u_Image, u_Linear), vec2(m.x, a.y), 0.0).rgb, 1.0) * w12.x * w0.y;
    r += vec4(textureLod(sampler2D(u_Image, u_Linear), vec2(m.x, z.y), 0.0).rgb, 1.0) * w12.x * w3.y;
    r += vec4(textureLod(sampler2D(u_Image, u_Linear), vec2(a.x, m.y), 0.0).rgb, 1.0) * w0.x * w12.y;
    r += vec4(textureLod(sampler2D(u_Image, u_Linear), vec2(z.x, m.y), 0.0).rgb, 1.0) * w3.x * w12.y;
    return vec4(clamp(r.rgb / r.w, 0.0, 1.0), 1.0);
}

void main()
{
    vec2 v_Size = vec2(textureSize(u_Image, 0));
    vec2 v_At = gl_FragCoord.xy * p.v_Pixel * v_Size - 0.5;
    vec2 v_In = fract(v_At);

    g_stAt = ivec2(floor(v_At));
    g_stEnd = ivec2(v_Size) - 1;
    /*    b c
        e f g h
        i j k l
          n o    */
    vec3 f = GLM_fn_vRead(0, 0), g = GLM_fn_vRead(1, 0), j = GLM_fn_vRead(0, 1), k = GLM_fn_vRead(1, 1);
    vec3 v_Least = min(min(f, g), min(j, k)), v_Most = max(max(f, g), max(j, k)), v_Spread = v_Most - v_Least;

    if ( max(v_Spread.r, max(v_Spread.g, v_Spread.b)) < C_xEdge )
    {
        o_Color = GLM_fn_vCurve(v_Size, v_In);
        return;
    }
    vec3 b = GLM_fn_vRead(0, -1), c = GLM_fn_vRead(1, -1);
    vec3 e = GLM_fn_vRead(-1, 0), h = GLM_fn_vRead(2, 0);
    vec3 i = GLM_fn_vRead(-1, 1), l = GLM_fn_vRead(2, 1);
    vec3 n = GLM_fn_vRead(0, 2), o = GLM_fn_vRead(1, 2);
    float xB = GLM_fn_xLuma(b), xC = GLM_fn_xLuma(c), xE = GLM_fn_xLuma(e), xF = GLM_fn_xLuma(f), xG = GLM_fn_xLuma(g), xH = GLM_fn_xLuma(h);
    float xI = GLM_fn_xLuma(i), xJ = GLM_fn_xLuma(j), xK = GLM_fn_xLuma(k), xL = GLM_fn_xLuma(l), xN = GLM_fn_xLuma(n), xO = GLM_fn_xLuma(o);
    vec2  v_Way = vec2(0.0);
    float xEdge = 0.0;

    GLM_fn_vAddWay(v_Way, xEdge, (1.0 - v_In.x) * (1.0 - v_In.y), xB, xE, xF, xG, xJ);
    GLM_fn_vAddWay(v_Way, xEdge, v_In.x * (1.0 - v_In.y), xC, xF, xG, xH, xK);
    GLM_fn_vAddWay(v_Way, xEdge, (1.0 - v_In.x) * v_In.y, xF, xI, xJ, xK, xN);
    GLM_fn_vAddWay(v_Way, xEdge, v_In.x * v_In.y, xG, xJ, xK, xL, xO);

    float xWay = dot(v_Way, v_Way);

    v_Way = xWay < 1.0 / 32768.0 ? vec2(1.0, 0.0) : v_Way * inversesqrt(xWay);
    xEdge *= 0.5;
    xEdge *= xEdge;

    float xDiagonal = 1.0 / max(abs(v_Way.x), abs(v_Way.y));
    vec2  v_Stretch = vec2(1.0 + (xDiagonal - 1.0) * xEdge, 1.0 - 0.5 * xEdge);
    float xLobe = 0.5 + (1.0 / 4.0 - 0.04 - 0.5) * xEdge;
    float xEnd = 1.0 / xLobe;
    vec4  v_Sum = vec4(0.0);

    GLM_fn_vAddPixel(v_Sum, vec2( 0.0, -1.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, b);
    GLM_fn_vAddPixel(v_Sum, vec2( 1.0, -1.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, c);
    GLM_fn_vAddPixel(v_Sum, vec2(-1.0,  0.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, e);
    GLM_fn_vAddPixel(v_Sum, vec2( 0.0,  0.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, f);
    GLM_fn_vAddPixel(v_Sum, vec2( 1.0,  0.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, g);
    GLM_fn_vAddPixel(v_Sum, vec2( 2.0,  0.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, h);
    GLM_fn_vAddPixel(v_Sum, vec2(-1.0,  1.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, i);
    GLM_fn_vAddPixel(v_Sum, vec2( 0.0,  1.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, j);
    GLM_fn_vAddPixel(v_Sum, vec2( 1.0,  1.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, k);
    GLM_fn_vAddPixel(v_Sum, vec2( 2.0,  1.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, l);
    GLM_fn_vAddPixel(v_Sum, vec2( 0.0,  2.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, n);
    GLM_fn_vAddPixel(v_Sum, vec2( 1.0,  2.0) - v_In, v_Way, v_Stretch, xLobe, xEnd, o);
    /* no brighter or darker than the four around it: else a line beside each edge */
    o_Color = vec4(clamp(v_Sum.rgb / v_Sum.w, v_Least, v_Most), 1.0);
}
