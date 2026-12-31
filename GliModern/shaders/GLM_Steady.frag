/*
 ----------------------------------------------------------------------------------------
  GLM_Steady.frag : the scene mixed with the pictures before it (GLM_steady.c). Each picture is
  drawn a part of a pixel aside, so together they have the edges between the pixels.

  The last picture is taken from where the pixel was (GLM_motion.c), at an edge from where the
  nearer of its sides was, and limited to the colours around the pixel now: what moved without
  a motion of its own (sparks, scrolled textures) or came into sight leaves nothing behind.

  The reads are what it costs: the four pixels beside it give the colours' limits (sharper than
  eight, too), and of the corners two are looked at for an edge, the other two in the next picture.
 ----------------------------------------------------------------------------------------
 */
#version 450
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 0, binding = 0) uniform texture2D u_Scene;
layout(set = 1, binding = 0) uniform texture2D u_Motion;    /* z: 1 where a texture is scrolled, w: the depth */
layout(set = 2, binding = 0) uniform texture2D u_Last;
layout(set = 2, binding = 1) uniform sampler u_Linear;
layout(push_constant) uniform GLM_tdstOver
{
    vec2  v_Pixel;          /* 1 / the size drawn into */
    float xLast;            /* the last picture's share; 0: there is none */
    float xLastMoving;      /* its share where the pixel moves fast; negative in every other picture */
} p;
layout(location = 0) out vec4 o_Color;

const float C_xRestless = 0.5;      /* of the last picture's share, where a texture is scrolled */
const float C_xSpread = 1.25;       /* how far from the mean of the colours around it, in standard deviations */

vec3 GLM_fn_vToLuma(vec3 c)
{
    return vec3(dot(c, vec3(0.25, 0.5, 0.25)), dot(c, vec3(0.5, 0.0, -0.5)), dot(c, vec3(-0.25, 0.5, -0.25)));
}

vec3 GLM_fn_vFromLuma(vec3 c)
{
    return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

/* between the pixels by a cubic curve (Catmull-Rom) in five reads: a straight line would blur a moving picture more with each frame */
vec3 GLM_fn_vReadLast(vec2 stAt)
{
    vec2 stMiddle = floor(stAt - 0.5) + 0.5;
    vec2 t = stAt - stMiddle;
    vec2 w0 = t * (-0.5 + t * (1.0 - 0.5 * t));
    vec2 w1 = 1.0 + t * t * (-2.5 + 1.5 * t);
    vec2 w2 = t * (0.5 + t * (2.0 - 1.5 * t));
    vec2 w3 = t * t * (-0.5 + 0.5 * t);
    vec2 w12 = w1 + w2;
    vec2 a = (stMiddle - 1.0) * p.v_Pixel, b = (stMiddle + w2 / w12) * p.v_Pixel, c = (stMiddle + 2.0) * p.v_Pixel;
    vec4 stSum = vec4(textureLod(sampler2D(u_Last, u_Linear), b, 0.0).rgb, 1.0) * (w12.x * w12.y);

    stSum += vec4(textureLod(sampler2D(u_Last, u_Linear), vec2(b.x, a.y), 0.0).rgb, 1.0) * (w12.x * w0.y);
    stSum += vec4(textureLod(sampler2D(u_Last, u_Linear), vec2(a.x, b.y), 0.0).rgb, 1.0) * (w0.x * w12.y);
    stSum += vec4(textureLod(sampler2D(u_Last, u_Linear), vec2(c.x, b.y), 0.0).rgb, 1.0) * (w3.x * w12.y);
    stSum += vec4(textureLod(sampler2D(u_Last, u_Linear), vec2(b.x, c.y), 0.0).rgb, 1.0) * (w12.x * w3.y);
    return max(stSum.rgb / stSum.a, 0.0);
}

void main()
{
    ivec2 stHere = ivec2(gl_FragCoord.xy), stEnd = textureSize(u_Scene, 0) - 1;
    vec3  stNow = texelFetch(u_Scene, stHere, 0).rgb;

    o_Color = vec4(stNow, 1.0);
    if ( p.xLast <= 0.0 )
        return;

    vec3  stColor = GLM_fn_vToLuma(stNow), stSum = stColor, stSum2 = stColor * stColor;
    vec4  stMotion = texelFetch(u_Motion, stHere, 0);
    float xRestless = stMotion.z;

    int   lSide = p.xLastMoving < 0.0 ? -1 : 1;

    for ( int i = -1 ; i <= 1 ; i += 2 )
    {
        vec3 a = GLM_fn_vToLuma(texelFetch(u_Scene, clamp(stHere + ivec2(i, 0), ivec2(0), stEnd), 0).rgb);
        vec3 b = GLM_fn_vToLuma(texelFetch(u_Scene, clamp(stHere + ivec2(0, i), ivec2(0), stEnd), 0).rgb);
        vec4 stCorner = texelFetch(u_Motion, clamp(stHere + ivec2(i, i * lSide), ivec2(0), stEnd), 0);

        stSum += a + b;
        stSum2 += a * a + b * b;
        if ( stCorner.w > stMotion.w )
            stMotion = stCorner;
    }

    vec2 stFrom = gl_FragCoord.xy - stMotion.xy;

    if ( any(lessThan(stFrom, vec2(0.0))) || any(greaterThan(stFrom * p.v_Pixel, vec2(1.0))) )
        return;
    vec3  stMean = stSum / 5.0, stSpread = sqrt(max(stSum2 / 5.0 - stMean * stMean, 0.0)) * C_xSpread + 1.0 / 512.0;
    vec3  stLast = GLM_fn_vToLuma(GLM_fn_vReadLast(stFrom));
    vec3  stAway = abs((stLast - stMean) / stSpread);
    float xAway = max(stAway.x, max(stAway.y, stAway.z));

    if ( xAway > 1.0 )
        stLast = stMean + (stLast - stMean) / xAway;
    /* read between its pixels, a moving picture loses a little each time: less of it, and it loses less */
    float xShare = mix(p.xLast, abs(p.xLastMoving), clamp(length(gl_FragCoord.xy - stFrom) / 8.0, 0.0, 1.0));

    xShare *= 1.0 - (1.0 - C_xRestless) * xRestless;
    /* a very bright pixel counts less, or it would flicker at its edge */
    float xNew = (1.0 - xShare) / (1.0 + max(stColor.x, 0.0)), xOld = xShare / (1.0 + max(stLast.x, 0.0));

    o_Color = vec4(max(GLM_fn_vFromLuma((stColor * xNew + stLast * xOld) / (xNew + xOld)), 0.0), 1.0);
}
