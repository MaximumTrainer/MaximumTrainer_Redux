#version 440
layout(location = 0) in vec3 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shadow.glsl"
void main()
{
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(sunShaded(min(vColour, vec3(1.0)), sunLit(vSunMap)), frame.hazeColour.rgb, haze), 1.0);
}
