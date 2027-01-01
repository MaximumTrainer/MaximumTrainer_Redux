#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in vec2 vMap;
layout(location = 2) in vec4 vSunMap;
layout(location = 3) in vec3 vWorld;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D cover;
layout(binding = 3) uniform sampler2D coverNormals;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "shadow.glsl"
#define NOISE_TABLE
#include "noise.glsl"
#include "ground.glsl"
#include "toon.glsl"
#include "mirror.glsl"

// Alpha says what the colour is: 255 paint (lines, rails), 254 asphalt,
// 253 paving, 252 cobbles, 251 old asphalt, 129 a stone wall, 128 a rail or a fence, below that the verge,
// which takes the ground's own cover and slope from the cover pictures.
const float kCobbleWay = 3.14159265 / 32.0;   // as kCobbleWays in raceview_road.cpp

// Cobbles at a point of the map, their joints softened over \a blurM metres:
// rectangular setts in rows across the road, which runs along \a ahead.
vec3 cobbleColour(vec2 map, vec2 ahead, vec3 colour, float blurM)
{
    const float kRowM = 0.135;
    const float kLongM = 0.19;
    // Laid by hand and sunk since: no row is quite straight.
    float along = dot(map, ahead) + 0.05 * (valueNoise(map / 0.9 + 17.0) - 0.5);
    float across = dot(map, vec2(-ahead.y, ahead.x));
    float row = floor(along / kRowM);
    float place = across / kLongM + hash12(vec2(row, 3.0));
    float cell = floor(place);
    // Each joint a little off its place, so no two setts are the same length.
    float here = 0.4 * (hash12(vec2(cell, row)) - 0.5);
    float next = 1.0 + 0.4 * (hash12(vec2(cell + 1.0, row)) - 0.5);
    float at = place - cell;
    if (at < here) {
        cell -= 1.0;
        at += 1.0;
        next = 1.0 + here;
        here = 0.4 * (hash12(vec2(cell, row)) - 0.5);
    } else if (at > next) {
        cell += 1.0;
        at -= 1.0;
        here = next - 1.0;
        next = 1.0 + 0.4 * (hash12(vec2(cell + 1.0, row)) - 0.5);
    }
    vec2 stone = vec2(cell, row);
    vec2 halfM = vec2(0.5 * (next - here) * kLongM, 0.5 * kRowM);
    vec2 fromMiddle = vec2((at - here) * kLongM - halfM.x, along - (row + 0.5) * kRowM);
    // How far inside its worn, rounded edge, in metres.
    const float kRoundM = 0.03;
    vec2 corner = abs(fromMiddle) - (halfM - kRoundM);
    float insideM = kRoundM - length(max(corner, 0.0)) - min(max(corner.x, corner.y), 0.0);
    float softM = clamp(0.5 * blurM, 0.003, 0.05);
    float jointM = 0.007 + 0.005 * hash12(stone + 23.0);
    float joint = 1.0 - smoothstep(jointM - softM, jointM + softM, insideM);
    float shade = hash12(stone + 11.0);
    float hue = hash12(stone + 5.0);
    vec3 stoneColour = colour * (0.82 + 0.3 * shade);
    stoneColour *= hue < 0.15 ? vec3(1.06, 0.99, 0.92) : hue > 0.8 ? vec3(0.94, 0.98, 1.05) : vec3(1.0);
    // Each stone's worn dome: lit on the side to the sun, darker down the other.
    vec2 dome = fromMiddle / halfM;
    vec2 sun = vec2(frame.toonSun.x, -frame.toonSun.z);
    stoneColour *= 1.05 - 0.1 * dot(dome, dome) + 0.11 * dot(dome, vec2(dot(sun, vec2(-ahead.y, ahead.x)), dot(sun, ahead)));
    float grassy = paintedStep(0.72, valueNoise(map / 1.4 + 60.0));
    vec3 jointColour = mix(colour * vec3(0.56, 0.51, 0.45), vec3(0.36, 0.42, 0.24), 0.6 * grassy);
    return mix(stoneColour, jointColour, 0.85 * joint);
}

// A wall's face at a point: \a at is along it and up it, in metres. Rough
// stones in uneven courses, pale mortar between.
vec3 rubbleColour(vec2 at, vec3 colour, float blurM)
{
    const vec2 kStoneM = vec2(0.31, 0.15);
    vec2 grid = at / kStoneM + vec2(1.1, 0.75) * vec2(valueNoise(at / 0.37 + 3.0) - 0.5, valueNoise(at / 0.3 + 12.0) - 0.5);
    grid.x += 0.5 * mod(floor(grid.y), 2.0) + 0.35 * hash12(vec2(floor(grid.y), 4.0));
    vec2 stone = floor(grid);
    vec2 within = abs(fract(grid) - 0.5);
    float soft = clamp(blurM / kStoneM.y, 0.03, 0.4);
    float edge = max(within.x * 0.92 + 0.04, within.y);
    float joint = smoothstep(0.42 - soft, 0.42 + soft, edge);
    float shown = 1.0 - smoothstep(0.08, 0.3, blurM);
    float shade = hash12(stone + 11.0);
    float hue = hash12(stone + 5.0);
    vec3 stoneColour = colour * (0.86 + 0.22 * shade);
    stoneColour *= hue < 0.15 ? vec3(1.04, 0.98, 0.9) : hue > 0.8 ? vec3(0.96, 0.98, 1.03) : vec3(1.0);
    return mix(colour * 0.95, mix(stoneColour, colour * 0.68, 0.75 * joint), shown);
}

void main()
{
    float pixelM = length(fwidth(vMap));
    vec2 pixelRight = dFdx(vMap);
    vec2 pixelUp = dFdy(vMap);
    bool upIsLong = dot(pixelUp, pixelUp) > dot(pixelRight, pixelRight);
    vec2 pixelLong = upIsLong ? pixelUp : pixelRight;
    vec2 pixelShort = upIsLong ? pixelRight : pixelUp;
    float kind = floor(vColour.a * 255.0 + 0.5);
    vec3 colour = vColour.rgb;
    float shadowed = 1.0;
    bool asphalt = kind == 254.0 || kind == 251.0;
    bool barrier = kind > 64.0 && kind < 250.5;
    if (kind < 64.0) {
        vec3 slope = coverNormal(vMap);
        shadowed = groundTakesShadow(slope);
        vec3 unlit = coverColour(vMap);
        float wet = clamp((unlit.b - max(unlit.r, unlit.g)) * 8.0, 0.0, 1.0);
        colour = unlit * groundLight(slope);
        if (frame.birds.w > 0.5)
            colour = toonColour(winterGround(vMap, pixelM, 0.0) * groundLight(slope));
        else
            colour = toonColour(groundDetail(colour, vMap, pixelM, wet));
        // Falling sheer to another leg of a hairpin, it is the wall that holds the road up.
        vec3 face = normalize(cross(dFdx(vWorld), dFdy(vWorld)));
        float walled = frame.birds.w > 0.5 ? 0.0 : 1.0 - smoothstep(0.42, 0.5, abs(face.y));
        if (walled > 0.0) {
            vec2 at = vec2(abs(face.x) > abs(face.z) ? vMap.y : vMap.x, vWorld.y + frame.params.x * frame.params.y);
            vec3 wall = rubbleColour(at / 1.6, vec3(0.57, 0.55, 0.5), length(fwidth(at)) / 1.6);
            wall = mix(wall, wall * vec3(0.66, 0.74, 0.5), 0.5 * paintedStep(0.62, valueNoise(at / vec2(1.3, 2.1) + 8.0)));   // moss
            colour = mix(colour, toonColour(wall * groundLight(normalize(vec3(face.x, abs(face.y), face.z) * vec3(sign(face.y), 1.0, sign(face.y))))), walled);
        }
    } else if (kind > 251.5 && kind < 252.5) {
        // Flemish cobbles: domed setts in rows, no two the same size, sunk joints of
        // dirt and here and there grass. Blue says which way the road runs there; far off only the lots they were laid in.
        // Up the road a pixel covers many stones along the way but few across
        // it: four looks along its length keep them apart much further off.
        float way = floor(vColour.b * 255.0 + 0.5) * kCobbleWay;
        vec2 ahead = vec2(cos(way), sin(way));
        colour.b = colour.g * 1.01;
        bool stretched = pixelM > 0.05;
        float shown = 1.0 - smoothstep(0.25, 0.9, pixelM);
        vec3 distant = colour * 0.9;
        vec3 close = distant;
        if (shown > 0.0) {
            float blur = stretched ? max(length(pixelShort), 0.25 * length(pixelLong)) : pixelM;
            if (stretched) {
                close = vec3(0.0);
                for (int look = 0; look < 4; ++look)
                    close += 0.25 * cobbleColour(vMap + pixelLong * ((float(look) + 0.5) / 4.0 - 0.5), ahead, colour, blur);
                // Averaged stones lose their contrast; give some back, so they still read as stone.
                close = max(mix(distant, close, 1.0 + 0.7 * smoothstep(0.05, 0.3, pixelM)), 0.35 * colour);
            } else {
                close = cobbleColour(vMap, ahead, colour, blur);
            }
        }
        // Stones laid in lots, each a little lighter or darker, seen from near and far alike.
        vec2 lot = vMap / vec2(0.62, 0.5);
        float lots = valueNoise(lot) * 0.6 + valueNoise(vMap / 1.7 + 8.0) * 0.4;
        float sunk = paintedStep(0.7, valueNoise(vMap / vec2(2.2, 3.1) + 21.0));   // a patch relaid, darker
        colour = mix(distant, close, shown) * (0.86 + 0.28 * lots) * (1.0 - 0.09 * sunk);
    } else if (kind == 129.0) {
        // A stone wall: along it and up it, by the way it faces; its top only weathered.
        vec3 across = normalize(cross(dFdx(vWorld), dFdy(vWorld)));
        if (abs(across.y) < 0.7) {
            // Of four fixed ways across the map the nearest to its own: its own, worked
            // out per pixel, jittered the stones by metres so far from the map's middle.
            vec2 way = vec2(abs(across.z), across.x * -sign(across.z));
            float along = way.x > 0.924 ? vMap.x : way.x < 0.383 ? vMap.y : way.y > 0.0 ? (vMap.x - vMap.y) * 0.7071 : (vMap.x + vMap.y) * 0.7071;
            vec2 at = vec2(along, vWorld.y + frame.params.x * frame.params.y);
            colour = rubbleColour(at, colour, length(fwidth(at)));
        } else {
            colour *= 0.94 + 0.12 * valueNoise(vMap / 0.3);
        }
    } else if (!asphalt && kind > 128.5 && kind < 253.5) {
        // Paving: flags in staggered rows, a darker joint between them, each flag its own shade.
        vec2 flag = vMap / vec2(0.9, 0.6);
        flag.x += 0.5 * mod(floor(flag.y), 2.0);
        vec2 within = abs(fract(flag) - 0.5);
        float shown = 1.0 - smoothstep(0.03, 0.12, pixelM);
        float joint = paintedStep(0.44, max(within.x * 0.67, within.y)) * shown;
        colour *= (0.94 + 0.12 * hash12(floor(flag)) * shown) * (1.0 - 0.22 * joint);
    } else if (asphalt) {
        // Asphalt: fine grain close by. Most of the road is only that; the
        // old stretches (251) are blotched and cracked too.
        float grainShown = 1.0 - smoothstep(0.03, 0.2, pixelM);
        if (grainShown > 0.0) {
            float grain = 0.5 * valueNoise(vMap / 0.21) + 0.5 * valueNoise(vMap / 0.09 + 4.4);
            colour *= 1.0 + (grain - 0.5) * 0.12 * grainShown;
        }
        // Cracks: thin dark lines wandering here and there across it. Far off a crack is thinner than a pixel: drawn a pixel wide and paler
        // instead, so it shows down the road, not only under the wheels.
        // Faded by the pixel's area, not its long side, which on a road seen
        // edge-on grows fast: by that the cracks came in 10 m ahead.
        float pixelArea = sqrt(length(dFdx(vMap)) * length(dFdy(vMap)));
        float crackShown = 1.0 - smoothstep(0.12, 0.6, pixelArea);
        if (kind < 253.5 && crackShown > 0.0) {
            vec2 warped = vMap + 1.4 * (vec2(valueNoise(vMap / 1.7 + 3.0), valueNoise(vMap / 1.7 + 9.0)) - 0.5)
                + 0.22 * (vec2(valueNoise(vMap / 0.23 + 5.0), valueNoise(vMap / 0.23 + 15.0)) - 0.5);
            float line = abs(valueNoise(warped / 0.9 + 31.0) - 0.5);
            float lineAPixel = fwidth(line);
            const float kCrackWidth = 0.009;
            float drawn = max(kCrackWidth, 0.6 * lineAPixel);
            float edge = max(0.6 * lineAPixel, 0.006);
            float crack = (1.0 - smoothstep(drawn - edge, drawn + edge, line)) * mix(1.0, kCrackWidth / drawn, 0.7)
                * paintedStep(0.68, valueNoise(vMap / 9.0 + 55.0))
                * smoothstep(0.46, 0.58, valueNoise(vMap / 1.6 + 71.0));   // broken off, or they close into rings
            colour = mix(colour, colour * 0.76, crack * crackShown);
            float blotch = paintedStep(0.6, valueNoise(vMap / 5.0 + 6.1));
            colour *= 1.0 - 0.05 * blotch * crackShown;
        }
        if (frame.birds.w > 0.5) {
            // Powder blown over the ploughed road, in thin streaks and in the lee of the banks.
            vec2 streakAt = vec2(dot(vMap, vec2(frame.wind.y, -frame.wind.z)) / 5.0, dot(vMap, vec2(frame.wind.z, frame.wind.y)) / 0.8);
            float powder = smoothstep(0.6, 0.85, 0.6 * valueNoise(streakAt + 17.0) + 0.4 * valueNoise(vMap / 9.0 + 35.0));
            colour = mix(colour, kSnow * 0.9, (0.45 + 0.3 * frame.weather.y) * powder);
        }
    } else if (!barrier && max(colour.r, max(colour.g, colour.b)) > 0.75) {
        // Road paint (not the grey rails): worn through in places by the tyres.
        float wear = paintedStep(0.64, valueNoise(vMap / vec2(0.2, 0.4) + 12.0) * 0.6 + valueNoise(vMap / 0.06 + 2.0) * 0.4);
        float wearShown = 1.0 - smoothstep(0.05, 0.3, pixelM);
        colour = mix(colour, colour * vec3(0.6, 0.6, 0.62), wear * wearShown * 0.6);
    }
    // A wet road: darker, the world mirrored in it (sharp in the puddles,
    // smeared on the film over the asphalt), most where it is seen at a
    // slant; the rain landing in rings; the verge only darker.
    float wet = frame.weather.x;
    vec3 mirrored = vec3(0.0);
    float reflectance = 0.0;
    if (wet > 0.0) {
        if (kind > 250.5) {
            float puddle = paintedStep(0.74, valueNoise(vMap / vec2(1.4, 2.6) + 77.0)) * (1.0 - smoothstep(0.3, 2.0, pixelM));
            colour *= mix(1.0, mix(0.68, 0.5, puddle), wet);
            shadowed *= 1.0 - 0.5 * puddle * wet;
            vec3 view = normalize(vWorld - frame.eyeWorld.xyz);
            float hits = puddle > 0.0 ? rainHits(vMap, 0.55, pixelM, frame.wind.x) * puddle : 0.0;
            hits = max(hits, 0.6 * rainHits(vMap + 0.3, 0.3, pixelM, frame.wind.x * 1.4));
            // The surface's slope: ripples where the drops land, the film's own
            // unevenness. Costly, so left out where nobody sees it: finer than a
            // pixel, or looking down at a road that hardly mirrors there.
            float slant = smoothstep(0.03, 0.08, pow(1.0 - clamp(-view.y, 0.0, 1.0), 5.0));
            float rippled = slant * (1.0 - smoothstep(0.1, 0.35, pixelM)) * frame.weather.y;
            float unevenShown = slant * (1.0 - smoothstep(0.3, 0.9, pixelM));
            vec2 tilt = vec2(0.0);
            if (rippled > 0.0) {
                float seconds = frame.wind.x;
                vec2 ripple = vec2(valueNoise(vMap / 0.35 + vec2(seconds * 0.7, 0.0)), valueNoise(vMap / 0.35 + vec2(0.0, seconds * 0.6) + 9.0)) - 0.5;
                tilt += ripple * 0.05 * rippled * (0.4 + hits);
            }
            if (unevenShown > 0.0) {
                vec2 uneven = vec2(valueNoise(vMap / 0.8 + 3.0), valueNoise(vMap / 0.8 + 41.0)) - 0.5;
                tilt += uneven * mix(0.06, 0.008, puddle) * unevenShown;
            }
            vec3 normal = normalize(vec3(tilt.x, 1.0, -tilt.y));
            vec3 bounce = reflect(view, normal);
            bounce.y = abs(bounce.y);
            // Water's Fresnel (Schlick, n = 1.33): little straight down, most at a slant.
            float facing = clamp(dot(-view, normal), 0.0, 1.0);
            float fresnel = 0.02 + 0.98 * pow(1.0 - facing, 5.0);
            reflectance = wet * mix(0.55, 1.0, puddle) * fresnel;
            float smear = 1.0 - puddle;
            mirrored = mirrorSky(bounce);
            // Looking down at it the road mirrors a few hundredths of the light: the sky alone will do.
            if (frame.mirror.x > 0.5 && slant > 0.0)
                mirrored = mix(mirrored, mirrorTrace(vWorld + vec3(0.0, 0.02, 0.0), bounce, smear), slant);
            mirrored = mix(mirrored, frame.skyHorizon.rgb * 1.05 + 0.05, 0.55 * hits * frame.weather.y);
            if (frame.grade.y > 0.01)
                mirrored += 1.2 * lampGlints(vWorld, bounce, mix(450.0, 4000.0, puddle));
            reflectance = max(reflectance, 0.55 * hits * frame.weather.y);
        } else {
            colour *= 1.0 - 0.12 * wet;
        }
    }
    vec3 normal = vec3(0.0, 1.0, 0.0);
    float sunny;
    if (barrier) {
        // A thin upright sheet: lit only on its side to the sun, and reading
        // the shadow map from clear of itself, or it speckles with its own shade.
        normal = normalize(cross(dFdx(vWorld), dFdy(vWorld)));
        if (dot(normal, frame.eyeWorld.xyz - vWorld) < 0.0)
            normal = -normal;
        float clearM = 0.06 + 0.005 / gl_FragCoord.w;
        float facing = smoothstep(0.02, 0.16, dot(normal, frame.toonSun.xyz));
        sunny = mix(1.0, facing, frame.shadow.x) * sunLit(sunMapPoint(vWorld + normal * clearM, 0.0));
    } else {
        // The road casts nothing and the ground lies under it, so near you it needs
        // none of the map's bias, which leaves a gap between a tyre and its shadow.
        float close = vSunMap.w == 0.0 ? 1.0 - smoothstep(0.6, 0.85, 1.0 / (gl_FragCoord.w * frame.cascadeFar.x)) : 0.0;
        vec4 sunMap = vSunMap;
        sunMap.w -= close * clamp(frame.cascadeBias.x / max(frame.cascadeDepth.x, 1e-6) - 0.01, 0.0, 0.45);
        sunny = mix(1.0, sunLit(sunMap), shadowed);
    }
    vec3 lit = sunShaded(colour, sunny);
    if (frame.grade.y > 0.01)
        lit += colour * lampPools(vWorld, normal);
    lit = mix(lit, mirrored, clamp(reflectance, 0.0, 1.0));
    fragColour = vec4(aerial(lit, length(vMap - frame.originEye.zw)), 1.0);
}
