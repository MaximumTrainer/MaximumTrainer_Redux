#version 440
layout(location = 0) in vec3 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec4 vSunMap;
layout(location = 3) in vec3 vStone;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shadow.glsl"
#include "noise.glsl"
void main()
{
    // A face turned from the sun is in its own shade already.
    float lit = vStone.z > 0.0 ? mix(1.0, sunLit(vSunMap), vStone.z) : 1.0;
    // Stains and a fine grain, as on the houses' walls; none where a pixel spans more.
    float pixel = length(fwidth(vStone.xy));
    float mottle = 1.0;
    if (pixel < 1.2)
        mottle += (valueNoise(vec2(vStone.x / 1.9, vStone.y / 1.2) + 3.0) - 0.5) * 0.12 * (1.0 - smoothstep(0.3, 1.2, pixel));
    if (pixel < 0.12)
        mottle += (valueNoise(vStone.xy / 0.2) - 0.5) * 0.07 * (1.0 - smoothstep(0.03, 0.12, pixel));
    fragColour = vec4(aerial(sunShaded(min(vColour * mottle, vec3(1.0)), lit), vDistance), 1.0);
}
