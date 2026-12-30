/*
 ----------------------------------------------------------------------------------------
  GLM_Restless.frag : the mark of a scrolled texture; only z is written
 ----------------------------------------------------------------------------------------
 */
#version 450
layout(location = 0) out vec4 o_Motion;
void main()
{
    o_Motion = vec4(0.0, 0.0, 1.0, 0.0);
}
