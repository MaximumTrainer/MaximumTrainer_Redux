#version 440
layout(location = 0) in vec2 vCorner;
layout(location = 1) in float vStrength;
layout(location = 2) flat in float vBeam;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
void main()
{
    if (vBeam > 0.5) {
        // A lighthouse's beam: brightest along its middle, thinning out over the sea.
        float out1 = 0.5 * (vCorner.x + 1.0);
        float middle = 1.0 - vCorner.y * vCorner.y;
        fragColour = vec4(vec3(1.0, 0.93, 0.74) * middle * middle * pow(1.0 - out1, 1.6) * 1.25 * vStrength, 0.0);
        return;
    }
    // Added to what is behind: warm, brightest at the glass, fading out round it.
    float out2 = dot(vCorner, vCorner);
    float glow = exp(-out2 * 4.5) * (1.0 - smoothstep(0.7, 1.0, out2));
    fragColour = vec4(vec3(1.0, 0.8, 0.5) * glow * 0.6 * vStrength, 0.0);
}
