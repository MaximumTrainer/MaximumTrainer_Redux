#version 440
layout(location = 0) in vec3 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shadow.glsl"
void main()
{
    // Veiled towards the haze, never all the way.
    float veil = min(0.9, (1.0 - exp(-vDistance / frame.params.w)) * 0.85);
    fragColour = vec4(mix(sunShaded(min(vColour, vec3(1.0)), sunLit(vSunMap)), frame.hazeColour.rgb, veil), 1.0);
}
