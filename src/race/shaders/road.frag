#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in vec2 vMap;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D cover;
#include "frame.glsl"
#include "noise.glsl"
#include "ground.glsl"
#include "toon.glsl"

// Alpha says what the colour is: 255 paint (lines, rails), 254 asphalt,
// 253 paving, below that the verge, which takes the ground's own cover and
// light from the cover picture.
void main()
{
    float pixelM = length(fwidth(vMap));
    float kind = floor(vColour.a * 255.0 + 0.5);
    vec3 colour = vColour.rgb;
    if (kind < 252.5) {
        colour = coverColour(vMap) * (coverLight(vMap) * frame.roadside.w);
        colour = toonColour(groundDetail(colour, vMap, pixelM));
        float haze = 1.0 - exp(-length(vMap - frame.originEye.zw) / frame.params.w);
        colour = mix(colour, frame.hazeColour.rgb, haze);
    } else if (kind < 253.5) {
        // Paving: stone a little uneven, darker in the gaps between flags.
        float stone = valueNoise(vMap / 0.6 + 9.2);
        float stain = valueNoise(vMap / 4.1 + 2.6);
        float shown = 1.0 - smoothstep(0.05, 0.3, pixelM);
        colour *= 1.0 + (stain - 0.5) * 0.10 + (stone - 0.5) * 0.12 * shown;
    } else if (kind < 254.5) {
        // Asphalt: worn patches and fine grain, the grain fading out with distance.
        float blotch = valueNoise(vMap / 5.3 + 1.7);
        float grain = 0.5 * valueNoise(vMap / 0.21) + 0.5 * valueNoise(vMap / 0.09 + 4.4);
        float grainShown = 1.0 - smoothstep(0.03, 0.2, pixelM);
        float blotchShown = 1.0 - smoothstep(1.0, 4.0, pixelM);
        colour *= 1.0 + (blotch - 0.5) * 0.12 * blotchShown + (grain - 0.5) * 0.14 * grainShown;
    }
    fragColour = vec4(colour, 1.0);
}
