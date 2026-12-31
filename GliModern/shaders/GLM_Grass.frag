/*
 ----------------------------------------------------------------------------------------
  GLM_Grass.frag : a blade of grass: its colour, the played actor's shadow, the fog
 ----------------------------------------------------------------------------------------
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "GLM_Scene.glsl"
layout(set = 0, binding = 4) uniform sampler2DShadow u_ShadowMap;
layout(location = 0) in vec3 v_Color;
layout(location = 1) in float v_Fog;
layout(location = 2) flat in vec4 v_FogColor;
layout(location = 3) flat in vec4 v_Tile;
layout(location = 4) flat in float v_Dark;
layout(location = 0) out vec4 o_Color;

void main()
{
    vec3 stColor = v_Color;

    if ( v_Dark > 0.0 )
    {
        vec3 t = v_Tile.xyz / v_Tile.w;

        stColor *= 1.0 - v_Dark * (1.0 - textureLod(u_ShadowMap, vec3(f.stGrassShadow.v_Atlas.xy + clamp(t.xy, -0.995, 0.995) * f.stGrassShadow.v_Atlas.zw, min(t.z, 1.0)), 0.0));
    }
    o_Color = vec4(mix(v_FogColor.rgb, min(stColor, 1.0), clamp(v_Fog, v_FogColor.a, 1.0)), 1.0);
}
