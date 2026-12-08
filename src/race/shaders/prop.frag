#version 440
layout(location = 0) in vec3 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shadow.glsl"
void main()
{
    fragColour = vec4(aerial(sunShaded(min(vColour, vec3(1.0)), sunLit(vSunMap)), vDistance), 1.0);
}
