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

// A step from 0 to 1 at \a edge, as sharp as the pixel allows: crisp up
// close, softening (never flickering) where the pattern shrinks below a pixel.
float paintedStep(float edge, float value)
{
    float soft = max(fwidth(value), 0.004);
    return smoothstep(edge - soft, edge + soft, value);
}

// pixelM: how many metres of ground one pixel spans there.
// Painted, not photographed: the cover colour in two or three flat tones
// with crisp, wandering edges (sunlit and shaded patches), and short light
// strokes of grass close by.
vec3 groundDetail(vec3 colour, vec2 map, float pixelM)
{
    vec2 warp = vec2(valueNoise(map / 13.0 + 3.1), valueNoise(map / 13.0 + 8.7)) - 0.5;
    float big = 0.65 * valueNoise((map + warp * 14.0) / 34.0) + 0.35 * valueNoise((map + warp * 6.0) / 11.0 + 5.3);
    float small = 0.6 * valueNoise((map + warp * 5.0) / 7.5 + 21.0) + 0.4 * valueNoise(map / 2.9 + 1.7);
    float sunny = paintedStep(0.56, big);
    float shady = paintedStep(0.66, 1.0 - small) * (1.0 - sunny) * (1.0 - smoothstep(1.5, 5.0, pixelM));
    vec3 warm = colour * vec3(1.13, 1.1, 0.88);
    vec3 cool = colour * vec3(0.84, 0.88, 0.94);
    float greenness = clamp((colour.g - max(colour.r, colour.b)) * 6.0, 0.0, 1.0);
    vec3 painted = mix(colour, mix(colour * 1.08, warm, greenness), sunny);
    painted = mix(painted, cool, shady);
    // Grass strokes: short dashes leaning one way, lighter than the ground, only close by.
    vec2 strokeSpace = vec2(map.x * 0.8 + map.y * 0.6, -map.x * 0.6 + map.y * 0.8) * vec2(2.6, 0.75);
    float stroke = valueNoise(strokeSpace + 13.0);
    float strokeShown = (1.0 - smoothstep(0.05, 0.2, pixelM)) * greenness;
    painted = mix(painted, painted * vec3(1.12, 1.12, 1.0), paintedStep(0.78, stroke) * strokeShown * 0.8);
    // A faint broad swell under it all, so a field is never one flat colour.
    painted *= 0.96 + 0.08 * valueNoise(map / 90.0);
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
