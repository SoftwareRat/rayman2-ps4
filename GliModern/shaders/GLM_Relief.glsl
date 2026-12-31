/*
 ----------------------------------------------------------------------------------------
  GLM_Relief.glsl : depth in a flat triangle: the way of the eye goes on under the surface until it
  meets the texture's height (GliVKvf.dll/src/texture/vk_relief.c: in its alpha, 195 to 255)
 ----------------------------------------------------------------------------------------
 */
const float C_xReliefNear = 25.0;       /* units before the camera from which it fades */
const float C_xReliefFar = 45.0;
const float C_xReliefSlant = 0.25;      /* the least slant it is followed at: along the surface it would swim */
const float C_xReliefShade = 0.45;      /* how much a slope towards the sky or away from it changes the painted light */
const float C_xReliefDark = 0.30;       /* less light at the bottom */

vec3 g_stTilt = vec3(0.0);              /* what the relief adds to the normal */
float g_xReliefLight = 1.0;

vec2  g_stReliefSize;       /* the texture's, in texels */
float g_xReliefLod;         /* its smaller picture the heights are read from */

/* a place past an end of a texture that does not go on there (C_ulReliefEnds): what lies behind the edge is its mirror image */
vec2 GLM_fn_vInside(vec2 _stUV)
{
    if ( (v_Draw.x & C_ulReliefEnds) != 0u )
    {
        float xHalf = 0.5 / g_stReliefSize.y;
        float xRow = floor(v_UV.y), xIn = abs(_stUV.y - xRow);

        _stUV.y = xRow + clamp(1.0 - abs(1.0 - xIn), xHalf, 1.0 - xHalf);
    }
    return _stUV;
}

/* from one named size: with the ways of the colour's reading each would be an anisotropic one, many times the work */
float GLM_fn_xHeight(vec2 _stUV)
{
    float xAlpha = textureLod(sampler2D(u_a_Texture[nonuniformEXT(v_Draw.y)], u_a_Sampler[nonuniformEXT((v_Draw.x >> C_ulSampler) & 3u)]), GLM_fn_vInside(_stUV), g_xReliefLod).a;

    return clamp((xAlpha * 255.0 - 195.0) / 60.0, 0.0, 1.0);
}

/* the texture's place that is seen here */
vec2 GLM_fn_vRelief(vec2 _stDx, vec2 _stDy)
{
    float xDepth = float(v_Draw.x >> C_ulReliefShift) / C_xReliefSteps * (1.0 - smoothstep(C_xReliefNear, C_xReliefFar, v_Position.z));
    vec3  stPx = dFdx(v_Position), stPy = dFdy(v_Position);
    vec3  stFace = cross(stPx, stPy);
    float xFace2 = dot(stFace, stFace);

    if ( xDepth <= 0.0 || xFace2 < 1e-24 )
        return v_UV;

    vec3  stEye = normalize(v_Position), stOut = stFace * inversesqrt(xFace2);
    if ( dot(stOut, stEye) > 0.0 )
        stOut = -stOut;
    /* how U and V grow along the surface, per unit */
    vec3  stAlongX = cross(stPy, stFace) / xFace2, stAlongY = cross(stFace, stPx) / xFace2;
    vec3  stGrowU = stAlongX * _stDx.x + stAlongY * _stDy.x, stGrowV = stAlongX * _stDx.y + stAlongY * _stDy.y;
    float xSlant = -dot(stOut, stEye);
    vec3  stSide = (stEye + stOut * xSlant) * (xDepth / max(xSlant, C_xReliefSlant));
    vec2  stWay = vec2(dot(stGrowU, stSide), dot(stGrowV, stSide));     /* from the top to the bottom */

    g_stReliefSize = vec2(textureSize(sampler2D(u_a_Texture[nonuniformEXT(v_Draw.y)], u_a_Sampler[0]), 0));
    vec2  stPixelX = _stDx * g_stReliefSize, stPixelY = _stDy * g_stReliefSize;
    /* by the pixel's longer way through the texture: sharper heights would speckle a groove's edge on a wall seen from its side */
    g_xReliefLod = max(0.5 * log2(max(max(dot(stPixelX, stPixelX), dot(stPixelY, stPixelY)), 1e-12)), 0.0);

    /* close enough together not to step over a seam: it would show twice */
    int   lSteps = int(clamp(length(stWay * g_stReliefSize) / 3.0, 8.0, 48.0));
    float xFlat = (v_Draw.x & C_ulReliefOut) != 0u ? 0.5 : 0.0;     /* so far down lies the triangle itself */
    vec2  stTop = v_UV - stWay * xFlat;
    float xStep = 1.0 / float(lSteps), xAt = 0.0, xAbove = 1.0 - GLM_fn_xHeight(stTop);

    /* most of a surface is its top: found by the first look */
    if ( xAbove > 0.5 / 60.0 )
    {
        float xOver = 0.0, xIn = 0.0;       /* the last place over the surface, xAbove it; so far under it is xAt */

        for ( int i = 1 ; i <= lSteps ; i++ )
        {
            xAt = float(i) * xStep;
            xIn = GLM_fn_xHeight(stTop + stWay * xAt) - (1.0 - xAt);
            if ( xIn >= 0.0 )
                break;
            xOver = xAt;
            xAbove = -xIn;
        }
        for ( int i = 0 ; i < 2 ; i++ )
        {
            float xMiddle = 0.5 * (xOver + xAt), xThere = GLM_fn_xHeight(stTop + stWay * xMiddle) - (1.0 - xMiddle);

            if ( xThere >= 0.0 ) { xAt = xMiddle; xIn = xThere; } else { xOver = xMiddle; xAbove = -xThere; }
        }
        /* between the two the surface is a straight line */
        xAt = mix(xOver, xAt, xAbove / max(xAbove + max(xIn, 0.0), 1e-4));
    }
    vec2  stUV = stTop + stWay * xAt;
    vec2  stTexel = exp2(g_xReliefLod) / g_stReliefSize;
    vec2  stGrow = vec2(GLM_fn_xHeight(stUV + vec2(stTexel.x, 0.0)) - GLM_fn_xHeight(stUV - vec2(stTexel.x, 0.0)),
                        GLM_fn_xHeight(stUV + vec2(0.0, stTexel.y)) - GLM_fn_xHeight(stUV - vec2(0.0, stTexel.y))) * 0.5 / stTexel;

    g_stTilt = -(stGrowU * stGrow.x + stGrowV * stGrow.y) * xDepth;
    g_stTilt /= max(1.0, length(g_stTilt));
    /* the painted light knows no relief: a slope towards the sky gets more, the bottom less */
    vec3 stTurned = normalize(stOut + g_stTilt);
    g_xReliefLight = (1.0 + C_xReliefShade * dot(stTurned - stOut, f.v_Up.xyz + 0.5 * vec3(-f.v_Up.y, f.v_Up.x, 0.0))) * mix(1.0 - C_xReliefDark, 1.0, min((1.0 - xAt) / (1.0 - xFlat), 1.0));
    return GLM_fn_vInside(stUV);
}
