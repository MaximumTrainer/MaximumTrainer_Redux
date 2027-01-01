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
#define NOISE_TABLE
#include "noise.glsl"
#include "ground.glsl"
#include "toon.glsl"
#ifndef IN_MIRROR
#include "mirror.glsl"
#endif


// Forest seen from afar: a canopy of crowns, each lit on the sun's side
// with dark gaps between, blending into a mottled tone where they shrink
// below a pixel. Close by, where the real trees stand, the ground is left be.
// \a ground shows until the canopy takes over.
vec3 forestCanopy(vec3 colour, vec3 ground, vec2 map, float pixelM, float distanceM, float conifer)
{
    if (distanceM <= 150.0)
        return ground;
    float crownM = mix(8.0, 5.0, conifer);
    float blurred = smoothstep(0.25, 0.6, pixelM / crownM);
    float average = 0.86 + 0.14 * valueNoise(map / 60.0 + 4.0);
    vec3 canopy = colour * average * mix(vec3(1.0), vec3(0.94, 1.0, 1.06), valueNoise(map / 23.0 + 9.0));
    float snowed = 0.32;
    if (frame.birds.w > 0.5) {   // snowier and barer stands, or a far mountainside of woods is one flat grey
        float stands = 0.55 * valueNoise(map / 210.0 + 15.0) + 0.45 * valueNoise(map / 62.0 + 37.0);
        snowed += 0.5 * (smoothstep(0.32, 0.68, stands) - 0.45);
    }
    if (blurred < 1.0) {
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
        canopy = mix(crowns, canopy, blurred);
        snowed = mix(0.28 + 0.2 * sunSide * crown, snowed, blurred);
    }
    if (frame.birds.w > 0.5)   // snow on the crowns, most on the sunny side of each
        canopy = mix(canopy, kSnow * 0.93, snowed);
    return mix(ground, canopy, smoothstep(150.0, 400.0, distanceM));
}

// Bare rock where the hillside is too steep to hold soil: pale limestone
// in flat painted tones, laid in strata along the slope, with dark cracks
// down it and ledges where a little grass holds.
// \a side: along the face and up it, in metres.
vec3 rockPaint(vec3 normal, vec2 side, float pixelM)
{
    float alongM = side.x;
    float up = side.y;
    // Strata and patches fade to their average once a pixel spans a few,
    // or a far face shimmers as you ride (the noise changes within a pixel).
    vec2 strataAt = vec2(alongM / 40.0, up / 2.6);
    if (frame.birds.w > 0.5)   // bent and broken: snow picks out every ledge, and straight ones made a chessboard
        strataAt += vec2(1.1 * valueNoise(vec2(alongM / 19.0, up / 7.0) + 5.0), 2.4 * valueNoise(vec2(alongM / 33.0, up / 15.0) + 27.0));
    vec2 strataAPixel = fwidth(strataAt);
    float strataShown = 1.0 - smoothstep(0.2, 0.5, max(strataAPixel.x, strataAPixel.y));
    float stratum = mix(0.5, paintedStep(0.5, valueNoise(strataAt)), strataShown);
    vec3 rock = mix(vec3(0.53, 0.52, 0.49), vec3(0.62, 0.6, 0.55), stratum);
    vec2 patchAt = side / 11.0 + 3.7;
    vec2 patchAPixel = fwidth(patchAt);
    float patchShown = 1.0 - smoothstep(0.2, 0.5, max(patchAPixel.x, patchAPixel.y));
    rock = mix(rock, rock * vec3(0.92, 0.94, 1.0), mix(0.38, paintedStep(0.62, valueNoise(patchAt)), patchShown));
    float crack = paintedStep(0.86, valueNoise(vec2(alongM / 2.2, up / 14.0) + 19.0)) * (1.0 - smoothstep(0.3, 1.5, pixelM))
        * (1.0 - smoothstep(0.15, 0.4, fwidth(alongM / 2.2)));
    rock = mix(rock, rock * 0.62, crack);
    // Close by it is broken into facets, each catching the light its own way, as the rock faces along a cutting.
    float facetsShown = 1.0 - smoothstep(0.06, 0.4, pixelM);
    if (facetsShown > 0.0) {
        vec2 facetAt = (side + 0.9 * (vec2(valueNoise(side / 2.3 + 7.0), valueNoise(side / 2.3 + 31.0)) - 0.5)) / vec2(2.7, 1.9);
        vec2 cell = floor(facetAt);
        float nearest = 8.0, second = 8.0;
        vec2 facet = cell;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                vec2 other = cell + vec2(float(x), float(y));
                float away = length(facetAt - other - 0.1 - 0.8 * vec2(hash12(other), hash12(other + 5.7)));
                if (away < nearest) {
                    second = nearest;
                    nearest = away;
                    facet = other;
                } else if (away < second) {
                    second = away;
                }
            }
        float tone = hash12(facet + 11.0);
        vec3 broken = rock * mix(vec3(0.74, 0.76, 0.84), vec3(1.1, 1.08, 1.02), floor(tone * 5.0) / 4.0);
        float edge = 1.0 - smoothstep(0.02, 0.02 + max(0.7 * pixelM, 0.012), second - nearest);
        broken *= 1.0 - 0.3 * edge * step(0.45, hash12(facet + 23.0));
        rock = mix(rock, broken, facetsShown);
    }
    if (frame.birds.w > 0.5) {   // snow on its ledges
        float ledge = mix(0.4, paintedStep(0.6, valueNoise(strataAt * vec2(1.54, 0.76) + 41.0)), strataShown);
        rock = mix(rock * vec3(0.86, 0.88, 0.94), kSnow, ledge * smoothstep(0.15, 0.4, normal.y));
    }
    return rock;
}

// A steep face is painted from the side, not from above, where the paint
// would draw out into streaks down it: from the east or west and from the
// north or south, blended where it faces between the two.
vec2 fromEast()
{
    return vec2(vMap.y, vUp);
}

vec2 fromNorth()
{
    return vec2(vMap.x, vUp);
}

float facesEast(vec3 normal)
{
    float east = normal.x * normal.x;
    return smoothstep(0.35, 0.65, east / max(east + normal.z * normal.z, 1e-5));
}

vec3 rockFace(vec3 normal, float pixelM)
{
    float east = facesEast(normal);
    vec3 rock = vec3(0.0);
    if (east > 0.0)
        rock += east * rockPaint(normal, fromEast(), pixelM);
    if (east < 1.0)
        rock += (1.0 - east) * rockPaint(normal, fromNorth(), pixelM);
    return rock;
}

vec3 steepDetail(vec3 colour, vec3 normal, float pixelM)
{
    float east = facesEast(normal);
    vec3 painted = vec3(0.0);
    if (east > 0.0)
        painted += east * landDetail(colour, fromEast(), vMap, pixelM);
    if (east < 1.0)
        painted += (1.0 - east) * landDetail(colour, fromNorth(), vMap, pixelM);
    return painted;
}

float steepNoise(vec3 normal, float sizeM, float offset)
{
    return mix(valueNoise(fromNorth() / sizeM + offset), valueNoise(fromEast() / sizeM + offset), facesEast(normal));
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
    float wet = clamp((colour.b - max(colour.r, colour.g)) * 8.0, 0.0, 1.0);
    float waterHere = paintedStep(0.35, wet);
    // Forest and conifer covers: deep, saturated greens (their cover colours).
    float coverLight = dot(colour, vec3(0.3, 0.55, 0.15));
    // The far grid's cells are wide: a clearing in snowy woods has a ragged edge, not its cell's.
    if (frame.birds.w > 0.5 && vColour.a == 0.0)
        coverLight += 0.5 * smoothstep(0.32, 0.45, coverLight)
            * (0.6 * valueNoise(vMap / 75.0 + 51.0) + 0.4 * valueNoise(vMap / 24.0 + 9.0) - 0.62);
    float forest = smoothstep(0.42, 0.37, coverLight) * clamp((colour.g - max(colour.r, colour.b)) * 6.0, 0.0, 1.0);
    float conifer = smoothstep(0.31, 0.28, coverLight);
    // Too steep for soil (drawn half as steep again: about 40 degrees for
    // real), bare rock, with a ragged edge; meadows on a steep alp stay green.
    const float kGentle = 0.66;   // no rock on ground lying flatter, however ragged its edge
    float realM = vUp / frame.params.y + frame.params.x;
    float ragged = normal.y < kGentle || realM > 2700.0 ? steepNoise(normal, 7.0, 61.0) - 0.5 : 0.0;
    float cliff = 1.0 - paintedStep(0.55, normal.y + 0.2 * ragged);
    // Not on a bank the road was cut into (alpha under 248: its height over
    // the road): that is a grassy bank over a rock cut.
    float kindHere = vColour.a * 255.0;
    cliff *= kindHere > 4.0 && kindHere < 247.5 ? 0.0 : 1.0;
    // Snow over the high peaks, on what is gentle enough to hold it.
    float snow = 0.0;
    if (realM > 2700.0) {
        float snowLine = 2850.0 + 160.0 * (valueNoise(vMap / 300.0 + 7.0) - 0.5) + 60.0 * ragged;
        snow = paintedStep(snowLine, realM) * smoothstep(0.42, 0.55, normal.y);
    }
    bool winter = frame.birds.w > 0.5;
    vec3 crowns = colour;
    if (winter)
        colour = winterGround(vMap, pixelM, waterHere);
    if (cliff > 0.0)
        colour = mix(colour, rockFace(normal, pixelM), cliff);
    if (snow > 0.0)
        colour = mix(colour, vec3(0.92, 0.94, 0.98), snow);
    forest *= (1.0 - cliff) * (1.0 - snow);
    vec3 light = groundLight(normal);
    colour *= light;
    float sunny = groundTakesShadow(normal);
    // Between two legs of a hairpin the bank may be one cell wide: its corners
    // lean with the flat ground above and below it, the face itself stands up.
    float kind = vColour.a * 255.0;
    bool alongRoad = kind > 4.0 && kind < 250.0;
    vec3 face = alongRoad ? normalize(cross(dFdx(drawn), dFdy(drawn))) : normal;
    float lean = mix(normal.y, min(normal.y, abs(face.y)), smoothstep(0.62, 0.45, abs(face.y)));
    float steepFace = smoothstep(0.78, 0.62, lean);
    if (!winter && cliff < 1.0) {   // rock carries its own
        vec3 bare = colour;
        if (steepFace < 1.0)
            colour = groundDetail(bare, vMap, pixelM, wet);
        if (steepFace > 0.0)
            colour = mix(colour, steepDetail(bare, normal, pixelM), steepFace);
        colour = mix(colour, bare, cliff);
    }
    colour *= 1.0 - 0.12 * frame.weather.x;
    if (frame.weather.y > 0.0 && !winter)
        colour = mix(colour, colour * 0.7 + frame.skyHorizon.rgb * 0.35, 0.4 * frame.weather.y * rainHits(vMap, 0.35, pixelM, frame.wind.x * 1.2));
    if (forest > 0.0)
        colour = mix(colour, forestCanopy(winter ? crowns * light : colour, colour, vMap, pixelM, vDistance, conifer), forest);
    // Along the road (alpha: metres over the road beneath, 128 level, four
    // steps a metre), what is too steep to stand is cut rock for its first
    // few metres up or down; higher, a grassy bank, or bare rock where too
    // steep for one. A ragged noise edge keeps the grid's triangles out of
    // the cut's outline.
    if (alongRoad && lean < kGentle) {
        const float kWallHighM = 2.2;
        float aboveRoadM = abs(kind - 128.0) / 4.0;
        float ragged = steepNoise(normal, 2.3, 0.0) - 0.5;
        // Steep by its corners' normals, for a ragged outline, and by the
        // triangle's own face, so a gentle slope at a cliff's foot, whose
        // corners lean with the cliff, stays grass.
        float steep = smoothstep(0.66, 0.5, lean) * smoothstep(0.84, 0.7, abs(face.y));
        float low = 1.0 - smoothstep(kWallHighM - 0.3, kWallHighM + 0.3, aboveRoadM + 1.2 * ragged);
        float faced = smoothstep(0.45, 0.6, steep + 0.3 * ragged);
        // A crisp, ragged edge (about a pixel wide), not a smear.
        float wallShare = faced * low;
        float wall = clamp((wallShare - 0.5) / max(fwidth(wallShare), 1e-3) + 0.5, 0.0, 1.0);
        // Above it, too steep for a grassy bank (an upper leg of a hairpin
        // over a lower one): the mountain's own limestone.
        // Broken up in lumps of a few metres and ledges of a few hands: smooth cut-outs of it stood in an even lawn.
        float broken = 0.3 * (steepNoise(normal, 6.0, 43.0) - 0.5) + 0.22 * ragged + 0.14 * (steepNoise(normal, 0.8, 17.0) - 0.5);
        float bare = paintedStep(kWallHighM, aboveRoadM + 1.2 * ragged) * (1.0 - paintedStep(0.64, lean + broken));
        float rock = min(1.0, wall + bare);
        if (rock > 0.0)
            colour = mix(colour, rockFace(normal, pixelM) * groundLight(normal), rock);
    }
    vec3 ground = toonColour(colour);
    float lit = 1.0;
    if (sunny > 0.0)
        lit = mix(1.0, sunLit(vSunMap) * (1.0 - cloudShade(vMap, vDistance)), sunny);
    colour = sunShaded(ground, lit);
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
        vec3 mirrored = mirrorTraceSteps(world + vec3(0.0, 0.02, 0.0), bounce, 0.15, 2.5, 0.4, 2500.0);
        float foam = winter ? 0.75 : smoothstep(0.82, 0.95, min(colour.r, min(colour.g, colour.b)));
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
