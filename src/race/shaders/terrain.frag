#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec2 vMap;
layout(location = 3) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D cover;
#include "frame.glsl"
#include "shadow.glsl"
#include "noise.glsl"
#include "ground.glsl"
#include "toon.glsl"

void main()
{
    float pixelM = length(fwidth(vMap));
    vec3 colour = vColour.rgb;
    if (vColour.a > 0.0)
        colour = coverColour(vMap) * (vColour.a * frame.roadside.w);
    colour = sunShaded(toonColour(groundDetail(colour, vMap, pixelM)), sunLit(vSunMap));
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(colour, frame.hazeColour.rgb, haze), 1.0);
}
