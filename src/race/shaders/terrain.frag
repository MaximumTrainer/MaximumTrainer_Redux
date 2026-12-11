#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec2 vMap;
layout(location = 3) in vec4 vSunMap;
layout(location = 4) in vec3 vNormal;
layout(location = 5) in float vUp;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D cover;
layout(binding = 3) uniform sampler2D coverNormals;
#include "frame.glsl"
#include "shadow.glsl"
#include "noise.glsl"
#include "ground.glsl"
#include "toon.glsl"
#ifndef IN_MIRROR
#include "mirror.glsl"
#endif

// A dry-stone retaining wall, as the steep cuts and banks along an alpine
// road are faced: courses of pale limestone blocks, each its own shade,
// with dark joints, laid level whatever the face's lean.
vec3 stoneWall(vec3 normal, vec2 map, float up, float pixelM)
{
    vec2 across = normalize(vec2(normal.z, normal.x) + vec2(1e-4, 0.0));
    // Measured from a mark a few metres off, not the map's far corner: the
    // normal turns a little across a triangle, and kilometres out that
    // slid the joints metres, twisting the blocks into diamonds and slabs.
    const float kAnchorM = 4.0;
    float alongM = dot(map - floor(map / kAnchorM) * kAnchorM, across);
    float course = floor(up / 0.55);
    vec2 block = vec2(floor((alongM + hash12(vec2(course, 3.1)) * 1.3) / 1.1), course);
    vec2 within = vec2(fract((alongM + hash12(vec2(course, 3.1)) * 1.3) / 1.1), fract(up / 0.55));
    vec3 stone = vec3(0.71, 0.68, 0.6) * (0.82 + 0.3 * hash12(block + 7.7));
    stone = mix(stone, stone * vec3(1.02, 0.97, 0.88), step(0.7, hash12(block + 1.9)));
    // How many blocks a pixel spans, the longer way: at a slant the courses
    // crowd together long before the pixel's size says so, and each block's
    // own shade would flicker as you ride past.
    vec2 blocksAPixel = fwidth(vec2(alongM / 1.1, up / 0.55));
    float crowded = max(blocksAPixel.x, blocksAPixel.y);
    stone = mix(stone, vec3(0.64, 0.61, 0.54), max(smoothstep(0.06, 0.25, pixelM), smoothstep(0.12, 0.35, crowded)));
    float jointShown = (1.0 - smoothstep(0.03, 0.08, pixelM)) * (1.0 - smoothstep(0.06, 0.14, crowded));
    float joint = max(1.0 - smoothstep(0.0, 0.07, within.y), 1.0 - smoothstep(0.0, 0.05, min(within.x, 1.0 - within.x)));
    return mix(stone, stone * 0.55, joint * jointShown);
}

// Forest seen from afar: a canopy of crowns, each lit on the sun's side
// with dark gaps between, blending into a mottled tone where they shrink
// below a pixel. Close by, where the real trees stand, the ground is left be.
vec3 forestCanopy(vec3 colour, vec2 map, float pixelM, float distanceM, float conifer)
{
    float crownM = mix(8.0, 5.0, conifer);
    vec2 at = map / crownM;
    vec2 cell = floor(at);
    float nearest = 8.0;
    vec2 offset = vec2(0.0);
    vec2 nearestCell = cell;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            vec2 other = cell + vec2(float(x), float(y));
            vec2 middle = other + vec2(hash12(other), hash12(other + 5.7)) * 0.8 + 0.1;
            float away = length(at - middle);
            if (away < nearest) {
                nearest = away;
                offset = at - middle;
                nearestCell = other;
            }
        }
    vec2 sunWay = normalize(vec2(frame.toonSun.x, -frame.toonSun.z) + vec2(1e-4, 0.0));
    float crown = 1.0 - smoothstep(0.42, 0.62, nearest);
    float sunSide = clamp(dot(offset / max(nearest, 1e-3), sunWay) * nearest * 2.2, -1.0, 1.0);
    vec3 tint = mix(vec3(0.86, 0.98, 1.1), vec3(1.14, 1.08, 0.76), hash12(nearestCell + 2.1));
    vec3 crowns = colour * tint * mix(0.62, 1.0 + 0.22 * sunSide, crown);
    float average = 0.86 + 0.14 * valueNoise(map / 60.0 + 4.0);
    vec3 far = colour * average * mix(vec3(1.0), vec3(0.94, 1.0, 1.06), valueNoise(map / 23.0 + 9.0));
    vec3 canopy = mix(crowns, far, smoothstep(0.25, 0.6, pixelM / crownM));
    return mix(colour, canopy, smoothstep(150.0, 400.0, distanceM));
}

// Bare rock where the hillside is too steep to hold soil: pale limestone
// in flat painted tones, laid in strata along the slope, with dark cracks
// down it and ledges where a little grass holds.
vec3 rockFace(vec3 normal, vec2 map, float up, float pixelM)
{
    vec2 across = normalize(vec2(normal.z, normal.x) + vec2(1e-4, 0.0));
    float alongM = dot(map, across);
    // Strata and patches fade to their average once a pixel spans a few,
    // or a far face shimmers as you ride (the noise changes within a pixel).
    vec2 strataAt = vec2(alongM / 40.0, up / 2.6);
    vec2 strataAPixel = fwidth(strataAt);
    float strataShown = 1.0 - smoothstep(0.2, 0.5, max(strataAPixel.x, strataAPixel.y));
    float stratum = mix(0.5, paintedStep(0.5, valueNoise(strataAt)), strataShown);
    vec3 rock = mix(vec3(0.53, 0.52, 0.49), vec3(0.62, 0.6, 0.55), stratum);
    vec2 patchAt = map / 11.0 + 3.7;
    vec2 patchAPixel = fwidth(patchAt);
    float patchShown = 1.0 - smoothstep(0.2, 0.5, max(patchAPixel.x, patchAPixel.y));
    rock = mix(rock, rock * vec3(0.92, 0.94, 1.0), mix(0.38, paintedStep(0.62, valueNoise(patchAt)), patchShown));
    float crack = paintedStep(0.86, valueNoise(vec2(alongM / 2.2, up / 14.0) + 19.0)) * (1.0 - smoothstep(0.3, 1.5, pixelM))
        * (1.0 - smoothstep(0.15, 0.4, fwidth(alongM / 2.2)));
    return mix(rock, rock * 0.62, crack);
}

void main()
{
    // A pixel's size on the surface itself: on a steep face the map moves
    // little from pixel to pixel while the face climbs.
    vec3 drawn = vec3(vMap.x, vUp, -vMap.y);
    float pixelM = length(fwidth(drawn));
    vec3 colour = vColour.rgb;
    if (vColour.a > 0.0)
        colour = coverColour(vMap);
    vec3 normal = normalize(vNormal);
    // Open water (its cover is blue above all), for its reflections below.
    float waterHere = paintedStep(0.35, clamp((colour.b - max(colour.r, colour.g)) * 8.0, 0.0, 1.0));
    // Forest and conifer covers: deep, saturated greens (their cover colours).
    float coverLight = dot(colour, vec3(0.3, 0.55, 0.15));
    float forest = smoothstep(0.42, 0.37, coverLight) * clamp((colour.g - max(colour.r, colour.b)) * 6.0, 0.0, 1.0);
    float conifer = smoothstep(0.31, 0.28, coverLight);
    // Too steep for soil (drawn half as steep again: about 40 degrees for
    // real), bare rock, with a ragged edge; meadows on a steep alp stay green.
    float ragged = valueNoise(vMap / 7.0 + 61.0) - 0.5;
    float cliff = smoothstep(0.6, 0.5, normal.y + 0.12 * ragged);
    // Not on a bank the road was cut into (alpha under 248: its height over
    // the road): that is a grassy bank over its retaining wall.
    float kindHere = vColour.a * 255.0;
    cliff *= kindHere > 4.0 && kindHere < 247.5 ? 0.0 : 1.0;
    // Snow over the high peaks, on what is gentle enough to hold it.
    float realM = vUp / frame.params.y + frame.params.x;
    float snowLine = 2850.0 + 160.0 * (valueNoise(vMap / 300.0 + 7.0) - 0.5) + 60.0 * ragged;
    float snow = paintedStep(snowLine, realM) * smoothstep(0.42, 0.55, normal.y);
    if (cliff > 0.0)
        colour = mix(colour, rockFace(normal, vMap, vUp, pixelM), cliff);
    if (snow > 0.0)
        colour = mix(colour, vec3(0.92, 0.94, 0.98), snow);
    forest *= (1.0 - cliff) * (1.0 - snow);
    colour *= groundLight(normal);
    float sunny = groundTakesShadow(normal);
    // The ground's painted strokes and patches are for the ground seen from
    // above; laid on a steep face they draw out into streaks down it (rock
    // and walls carry their own).
    float steepFace = smoothstep(0.6, 0.4, normal.y);
    if (steepFace < 1.0)
        colour = mix(groundDetail(colour, vMap, pixelM), colour, steepFace);
    colour *= 1.0 - 0.12 * frame.weather.x;
    if (frame.weather.y > 0.0)
        colour = mix(colour, colour * 0.7 + frame.skyHorizon.rgb * 0.35, 0.4 * frame.weather.y * rainHits(vMap, 0.35, pixelM, frame.wind.x * 1.2));
    if (forest > 0.0)
        colour = mix(colour, forestCanopy(colour, vMap, pixelM, vDistance, conifer), forest);
    // Along the road (alpha: metres over the road beneath, 128 level, four
    // steps a metre), what is too steep to stand is a retaining wall for its
    // first few metres up or down; higher, a grassy bank. A ragged noise
    // edge keeps the grid's triangles out of the wall's outline.
    float kind = vColour.a * 255.0;
    if (kind > 4.0 && kind < 250.0) {
        const float kWallHighM = 2.2;
        float aboveRoadM = abs(kind - 128.0) / 4.0;
        float ragged = valueNoise(vMap / 2.3 + vec2(0.0, vUp * 0.4)) - 0.5;
        // Steep by its corners' normals, for a ragged outline, and by the
        // triangle's own face, so a gentle slope at a cliff's foot, whose
        // corners lean with the cliff, stays grass.
        vec3 face = normalize(cross(dFdx(drawn), dFdy(drawn)));
        float steep = smoothstep(0.55, 0.45, normal.y) * smoothstep(0.75, 0.65, abs(face.y));
        float low = 1.0 - smoothstep(kWallHighM - 0.3, kWallHighM + 0.3, aboveRoadM + 1.2 * ragged);
        float faced = smoothstep(0.45, 0.6, steep + 0.3 * ragged);
        // A crisp, ragged edge (about a pixel wide), not a smear.
        float wallShare = faced * low;
        float wall = clamp((wallShare - 0.5) / max(fwidth(wallShare), 1e-3) + 0.5, 0.0, 1.0);
        // Above it, too steep for a grassy bank (an upper leg of a hairpin
        // over a lower one): the mountain's own limestone.
        float bare = (1.0 - low) * smoothstep(0.6, 0.48, normal.y + 0.1 * ragged);
        if (bare > 0.0)
            colour = mix(colour, rockFace(normal, vMap, vUp, pixelM) * groundLight(normal), bare);
        if (wall > 0.0)
            colour = mix(colour, stoneWall(normal, vMap, vUp, pixelM) * groundLight(normal), wall);
    }
    vec3 ground = toonColour(colour);
    colour = sunShaded(ground, mix(1.0, sunLit(vSunMap) * (1.0 - cloudShade(vMap, vDistance)), sunny));
    if (frame.grade.y > 0.01)
        colour += ground * lampPools(vec3(vMap.x - frame.originEye.x, vUp, -(vMap.y - frame.originEye.y)), normal);
#ifndef IN_MIRROR
    // Water mirrors the world: the banks, trees and houses and the sky, traced
    // in the scene drawn at half size, most at a slant (water's Fresnel), on
    // a surface stirred by two sets of wavelets drifting with the wind; the
    // sun's path glitters on it. Foam and surf stay white.
    if (waterHere > 0.0 && frame.mirror.x > 0.5) {
        vec3 world = vec3(vMap.x - frame.originEye.x, vUp, -(vMap.y - frame.originEye.y));
        float seconds = frame.wind.x;
        vec2 drift = vec2(frame.wind.y, -frame.wind.z) * seconds;
        vec2 waveA = vec2(valueNoise((vMap + drift * 0.6) / 1.7), valueNoise((vMap + drift * 0.6) / 1.7 + 13.0)) - 0.5;
        vec2 waveB = vec2(valueNoise((vMap - drift * 0.35) / 0.6 + 29.0), valueNoise((vMap - drift * 0.35) / 0.6 + 47.0)) - 0.5;
        // Wavelets under a pixel, and seen at a slant, read as a calmer mirror.
        float calmFar = 1.0 - smoothstep(0.05, 0.6, pixelM);
        vec2 tilt = (waveA * 0.08 + waveB * 0.03 * calmFar) * (0.15 + 0.85 * calmFar) * (0.6 + 0.6 * frame.wind.w);
        vec3 surface = normalize(vec3(tilt.x, 1.0, -tilt.y));
        vec3 view = normalize(world - frame.eyeWorld.xyz);
        vec3 bounce = reflect(view, surface);
        bounce.y = abs(bounce.y);
        float facing = clamp(dot(-view, surface), 0.0, 1.0);
        float fresnel = 0.02 + 0.98 * pow(1.0 - facing, 5.0);
        vec3 mirrored = mirrorTraceSteps(world + vec3(0.0, 0.02, 0.0), bounce, 0.15, 0.5, 1.25, 0.4);
        float foam = smoothstep(0.82, 0.95, min(colour.r, min(colour.g, colour.b)));
        // Painted water keeps its own blue under the mirror image, which takes its tint.
        float reflectance = clamp(0.1 + 0.9 * fresnel, 0.0, 0.6) * (1.0 - 0.45 * smoothstep(150.0, 1200.0, vDistance))
            * waterHere * (1.0 - foam);
        vec3 tinted = mirrored * mix(vec3(1.0), colour / max(max(colour.r, colour.g), max(colour.b, 0.05)), 0.45);
        colour = mix(colour, tinted, reflectance);
        // The sun's path: a broad lobe of twinkling points, not a smooth band.
        float sunPath = pow(max(dot(bounce, frame.sun.xyz), 0.0), 120.0) * frame.sun.w * (1.0 - frame.weather.w);
        vec2 sparkCell = floor(vMap / 0.6);
        float twinkle = step(0.86, hash12(sparkCell + floor(seconds * 3.0 + hash12(sparkCell) * 3.0) * 0.37));
        float sparkAcross = min(length(dFdx(vMap)), length(dFdy(vMap)));
        float sparkleShown = smoothstep(0.12, 0.2, sparkAcross) * (1.0 - smoothstep(0.15, 0.6, pixelM));
        colour += frame.sunColour.rgb * paintedStep(0.3, sunPath) * twinkle * sparkleShown * 0.9 * waterHere * (1.0 - foam);
    }
#endif
    // Open water keeps its blue further into the haze than the land does.
    fragColour = vec4(aerial(colour, vDistance * (1.0 - 0.35 * waterHere)), 1.0);
}
