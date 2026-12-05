#version 440
layout(location = 0) in float vOut;
layout(location = 1) in float vStrength;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
void main()
{
    // Multiplied into the ground: darkest under the trunk, fading to nothing at the rim.
    float shade = 0.5 * vStrength * (1.0 - smoothstep(0.2, 1.0, vOut));
    fragColour = vec4(vec3(1.0 - shade), 1.0);
}
