#version 440
layout(location = 0) in vec2 vCorner;
layout(location = 1) in float vAlpha;
layout(location = 2) in vec3 vColour;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
void main()
{
    // Soft across the streak, fading towards its tail.
    float across = 1.0 - vCorner.x * vCorner.x;
    float along = 1.0 - 0.6 * vCorner.y;
    float alpha = vAlpha * across * along;
    fragColour = vec4(vColour * alpha, alpha);
}
