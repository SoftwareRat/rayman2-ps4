/*
 ----------------------------------------------------------------------------------------
  GLM_Restless.vert : the see-through triangles with a scrolled texture (water), at the same place on
  the screen as GLM_Scene.vert's; the others become nothing
 ----------------------------------------------------------------------------------------
 */
#version 450
#extension GL_GOOGLE_include_directive : require
#include "GLM_Scene.glsl"
#include "GLM_Place.glsl"
layout(location = 0) in vec3 a_Position;    /* in camera space */
layout(location = 6) in uint a_Draw;

void main()
{
    GLM_tdstDraw d = f.a_stDraw[a_Draw];
    vec3 cam = a_Position;

    if ( (d.ulFlags & C_ulWave) != 0u )
        cam = GLM_fn_vWave(cam);
    gl_Position = (d.ulFlags & C_ulRestless) != 0u ? GLM_fn_vToScreen(cam, d.xDepthOffset) : vec4(2.0, 2.0, 2.0, 1.0);
}
