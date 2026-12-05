#version 440
layout(location = 0) in vec3 vColour;
layout(location = 1) in float vDistance;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
void main()
{
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(min(vColour, vec3(1.0)), frame.hazeColour.rgb, haze), 1.0);
}
