#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in vec2 vMap;
layout(location = 2) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D cover;
layout(binding = 3) uniform sampler2D coverNormals;
#include "frame.glsl"
#include "shadow.glsl"
#include "noise.glsl"
#include "ground.glsl"
#include "toon.glsl"

// Alpha says what the colour is: 255 paint (lines, rails), 254 asphalt,
// 253 paving, below that the verge, which takes the ground's own cover and
// slope from the cover pictures.
void main()
{
    float pixelM = length(fwidth(vMap));
    float kind = floor(vColour.a * 255.0 + 0.5);
    vec3 colour = vColour.rgb;
    float shadowed = 1.0;
    if (kind < 252.5) {
        vec3 slope = coverNormal(vMap);
        shadowed = groundTakesShadow(slope);
        colour = coverColour(vMap) * groundLight(slope);
        colour = toonColour(groundDetail(colour, vMap, pixelM));
    } else if (kind < 253.5) {
        // Paving: flags in staggered rows, a darker joint between them, each flag its own shade.
        vec2 flag = vMap / vec2(0.9, 0.6);
        flag.x += 0.5 * mod(floor(flag.y), 2.0);
        vec2 within = abs(fract(flag) - 0.5);
        float shown = 1.0 - smoothstep(0.03, 0.12, pixelM);
        float joint = paintedStep(0.44, max(within.x * 0.67, within.y)) * shown;
        colour *= (0.94 + 0.12 * hash12(floor(flag)) * shown) * (1.0 - 0.22 * joint);
    } else if (kind < 254.5) {
        // Asphalt: mended patches of fresher, blacker tar with a pale seam
        // round them (so they read as repairs, not as shade), and fine grain close by.
        float patchNoise = valueNoise(vMap / vec2(1.3, 2.9) + 1.7);
        float patchShown = 1.0 - smoothstep(0.4, 2.0, pixelM);
        float mended = paintedStep(0.79, patchNoise) * patchShown;
        float seam = (paintedStep(0.775, patchNoise) - paintedStep(0.79, patchNoise)) * patchShown;
        float worn = paintedStep(0.66, valueNoise(vMap / 5.0 + 6.1)) * (1.0 - smoothstep(1.0, 4.0, pixelM));
        float grain = 0.5 * valueNoise(vMap / 0.21) + 0.5 * valueNoise(vMap / 0.09 + 4.4);
        float grainShown = 1.0 - smoothstep(0.03, 0.2, pixelM);
        colour = mix(colour, colour * vec3(0.87, 0.86, 0.85), mended);
        colour = mix(colour, colour * 1.14, 0.8 * seam);
        colour *= (1.0 + 0.04 * worn) * (1.0 + (grain - 0.5) * 0.12 * grainShown);
        // Cracks: thin dark lines wandering across the older stretches, close by.
        float crackShown = 1.0 - smoothstep(0.012, 0.04, pixelM);
        if (crackShown > 0.0) {
            vec2 warped = vMap + 1.4 * (vec2(valueNoise(vMap / 1.7 + 3.0), valueNoise(vMap / 1.7 + 9.0)) - 0.5)
                + 0.22 * (vec2(valueNoise(vMap / 0.23 + 5.0), valueNoise(vMap / 0.23 + 15.0)) - 0.5);
            float line = abs(valueNoise(warped / 0.9 + 31.0) - 0.5);
            float crack = (1.0 - smoothstep(0.008, 0.02, line)) * paintedStep(0.42, valueNoise(vMap / 6.0 + 55.0)) * (1.0 - mended);
            colour = mix(colour, colour * 0.58, crack * crackShown);
        }
    } else if (max(colour.r, max(colour.g, colour.b)) > 0.75) {
        // Road paint (not the grey rails): worn through in places by the tyres.
        float wear = paintedStep(0.64, valueNoise(vMap / vec2(0.2, 0.4) + 12.0) * 0.6 + valueNoise(vMap / 0.06 + 2.0) * 0.4);
        float wearShown = 1.0 - smoothstep(0.05, 0.3, pixelM);
        colour = mix(colour, colour * vec3(0.6, 0.6, 0.62), wear * wearShown * 0.6);
    }
    float awayM = length(vMap - frame.originEye.zw);
    // A wet road: darker, with the sky in it, most in the puddles and where
    // it is seen at a slant; the verge only darker.
    float wet = frame.weather.x;
    if (wet > 0.0) {
        if (kind > 252.5) {
            float away = length(vMap - frame.originEye.zw);
            float puddle = paintedStep(0.74, valueNoise(vMap / vec2(1.4, 2.6) + 77.0)) * (1.0 - smoothstep(0.3, 2.0, pixelM));
            float sheen = mix(0.08 + 0.2 * smoothstep(8.0, 150.0, away), 0.45, puddle);
            colour = mix(colour * 0.68, frame.skyHorizon.rgb * 0.72, sheen * wet);
            shadowed *= 1.0 - 0.5 * puddle * wet;
            // The rain landing: rings spreading in the puddles, small
            // splashes on the rest of the road.
            float hits = max(rainHits(vMap, 0.55, pixelM, frame.wind.x) * puddle,
                             0.6 * rainHits(vMap + 0.3, 0.3, pixelM, frame.wind.x * 1.4));
            colour = mix(colour, frame.skyHorizon.rgb * 1.05 + 0.05, 0.55 * hits * frame.weather.y);
        } else {
            colour *= 1.0 - 0.12 * wet;
        }
    }
    fragColour = vec4(aerial(sunShaded(colour, mix(1.0, sunLit(vSunMap), shadowed)), length(vMap - frame.originEye.zw)), 1.0);
}
