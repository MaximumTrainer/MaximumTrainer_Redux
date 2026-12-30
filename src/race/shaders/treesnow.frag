#version 440
layout(location = 0) in vec3 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec4 vSunMap;
layout(location = 3) in vec4 vSnowOn;
layout(location = 4) in vec3 vSnowLight;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shadow.glsl"
#include "noise.glsl"
void main()
{
    vec3 colour = vColour;
    if (frame.birds.w > 0.5 && vSnowOn.w < 1.5) {
        // Snow lies on each skirt of branches down to a ragged edge, the needles dark below it.
        vec2 at = vec2(vSnowOn.x + 0.7 * vSnowOn.y, vSnowOn.z - 0.6 * vSnowOn.y);
        float edge = 0.6 + 0.75 * (0.7 * valueNoise(at / 0.8) + 0.3 * valueNoise(at / 0.27 + 9.0) - 0.35);
        float soft = max(fwidth(vSnowOn.w + edge), 0.01);
        float snow = 1.0 - smoothstep(edge - soft, edge + soft, vSnowOn.w);
        colour = mix(colour, vec3(0.93, 0.95, 0.99) * vSnowLight, snow);
    }
    fragColour = vec4(aerial(sunShaded(min(colour, vec3(1.0)), sunLit(vSunMap)), vDistance), 1.0);
}
