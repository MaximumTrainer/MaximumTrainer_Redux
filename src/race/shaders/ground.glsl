// The ground's colour: the cover picture blended softly across its cells,
// then painted with light and dark patches at a few sizes. Detail too fine
// for the pixel it falls in fades out instead of shimmering.
vec3 coverColour(vec2 map)
{
    float step = frame.roadside.z;
    vec2 wander = vec2(valueNoise(map / 9.0), valueNoise(map / 9.0 + 17.3)) - 0.5;
    wander += 0.5 * (vec2(valueNoise(map / 3.1 + 5.1), valueNoise(map / 3.1 + 41.7)) - 0.5);
    vec2 at = (map + wander * step * 0.8 - frame.roadside.xy) / step - 0.5;
    vec2 base = floor(at);
    vec2 share = smoothstep(0.1, 0.9, at - base);
    ivec2 size = textureSize(cover, 0) - 1;
    ivec2 cell = ivec2(base);
    vec3 southWest = texelFetch(cover, clamp(cell, ivec2(0), size), 0).rgb;
    vec3 southEast = texelFetch(cover, clamp(cell + ivec2(1, 0), ivec2(0), size), 0).rgb;
    vec3 northWest = texelFetch(cover, clamp(cell + ivec2(0, 1), ivec2(0), size), 0).rgb;
    vec3 northEast = texelFetch(cover, clamp(cell + ivec2(1, 1), ivec2(0), size), 0).rgb;
    return mix(mix(southWest, southEast, share.x), mix(northWest, northEast, share.x), share.y);
}

// The land's light the ground mesh has there: the cover picture's alpha,
// blended between cell middles as the mesh blends between its corners.
float coverLight(vec2 map)
{
    vec2 at = (map - frame.roadside.xy) / frame.roadside.z - 0.5;
    vec2 base = floor(at);
    vec2 share = at - base;
    ivec2 size = textureSize(cover, 0) - 1;
    ivec2 cell = ivec2(base);
    float southWest = texelFetch(cover, clamp(cell, ivec2(0), size), 0).a;
    float southEast = texelFetch(cover, clamp(cell + ivec2(1, 0), ivec2(0), size), 0).a;
    float northWest = texelFetch(cover, clamp(cell + ivec2(0, 1), ivec2(0), size), 0).a;
    float northEast = texelFetch(cover, clamp(cell + ivec2(1, 1), ivec2(0), size), 0).a;
    return mix(mix(southWest, southEast, share.x), mix(northWest, northEast, share.x), share.y);
}

// pixelM: how many metres of ground one pixel spans there.
vec3 groundDetail(vec3 colour, vec2 map, float pixelM)
{
    float broad = 0.6 * valueNoise(map / 47.0) + 0.4 * valueNoise(map / 16.0 + 3.7);
    float blotch = valueNoise(map / 3.7 + 11.1);
    float tuft = 0.6 * valueNoise(map / 0.9 + 7.9) + 0.4 * valueNoise(map / 0.37 + 2.3);
    float blotchShown = 1.0 - smoothstep(0.8, 3.5, pixelM);
    float tuftShown = 1.0 - smoothstep(0.08, 0.45, pixelM);
    float shade = (broad - 0.5) * 0.24 + (blotch - 0.5) * 0.14 * blotchShown + (tuft - 0.5) * 0.16 * tuftShown;
    // Sunny patches of grass turn a little golden.
    vec3 warm = colour * vec3(1.07, 1.05, 0.84);
    float greenness = clamp((colour.g - max(colour.r, colour.b)) * 6.0, 0.0, 1.0);
    vec3 painted = mix(colour, warm, greenness * clamp((broad - 0.45) * 2.0, 0.0, 1.0)) * (1.0 + shade);
    // Water lies flat and calm: long soft ripples instead of grass patches,
    // and the sky's horizon in it the further off it is.
    float water = clamp((colour.b - max(colour.r, colour.g)) * 8.0, 0.0, 1.0);
    if (water > 0.0) {
        float ripple = valueNoise(vec2(map.x / 9.0, map.y / 2.2)) * 0.6 + valueNoise(map / 23.0 + 5.0) * 0.4;
        vec3 calm = colour * (0.94 + 0.12 * ripple * (1.0 - smoothstep(1.0, 6.0, pixelM)));
        float away = length(map - frame.originEye.zw);
        calm = mix(calm, frame.skyHorizon.rgb, 0.55 * smoothstep(40.0, 700.0, away));
        painted = mix(painted, calm, water);
    }
    return painted;
}
