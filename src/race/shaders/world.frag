#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shadow.glsl"
void main()
{
    // Premultiplied: the shade darkens the colour, never the opacity.
    fragColour = vec4(sunShaded(vColour.rgb, sunLit(vSunMap)), vColour.a);
}
