#version 440
layout(location = 0) in vec2 vCorner;
layout(location = 1) in float vStrength;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
void main()
{
    // Added to what is behind: warm, brightest at the glass, fading out round it.
    float out2 = dot(vCorner, vCorner);
    float glow = exp(-out2 * 4.5) * (1.0 - smoothstep(0.7, 1.0, out2));
    fragColour = vec4(vec3(1.0, 0.8, 0.5) * glow * 0.6 * vStrength, 0.0);
}
