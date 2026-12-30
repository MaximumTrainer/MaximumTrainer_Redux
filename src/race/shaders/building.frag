#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec4 vWall;
layout(location = 3) in vec4 vLook;
layout(location = 4) in vec4 vShutter;
layout(location = 5) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shadow.glsl"
#include "noise.glsl"

const float kFloorM = 3.4;

// 1 inside lo..hi, 0 outside, ramping over one pixel at each edge.
float band(float value, float lo, float hi, float pixel)
{
    return clamp((value - lo) / pixel + 0.5, 0.0, 1.0) * clamp((hi - value) / pixel + 0.5, 0.0, 1.0);
}

// How much of a pixel (\a pixel wide, centred on \a value) lies in [lo, hi]:
// exact for a strip of any width, so even a pixel-wide window never shimmers.
float boxBand(float value, float lo, float hi, float pixel)
{
    return clamp((min(value + 0.5 * pixel, hi) - max(value - 0.5 * pixel, lo)) / pixel, 0.0, 1.0);
}

float hashOf(vec2 point)
{
    return fract(sin(dot(point, vec2(127.1, 311.7))) * 43758.5453);
}

// A tower's facade: columns of windows between piers, a spandrel under
// each floor, a shopfront at the foot and a crown at the top. Its glass
// holds the sky, lighter up high, with a broad sheen sweeping across; at
// night whole runs of offices are lit rather than scattered windows. Up
// close every window is drawn, further off a floor's runs, far off the
// facade's mean, so it never shimmers.
vec3 towerFacade(vec3 wallColour, float alongM, float upM, float wallM, float topM, float sun, float alongPx, float upPx)
{
    const float kShopM = 4.6;
    // The building's identity from whole numbers, so every pixel of it agrees:
    // its height to half a metre and its own colour (not its stained one).
    vec3 paint = floor(vColour.rgb * 255.0 + 0.5);
    float id = hashOf(vec2(floor(topM * 2.0 + 0.5), mod(dot(paint, vec3(1.0, 7.0, 31.0)), 4096.0)));
    bool glassy = topM > 110.0 || id < 0.4;
    float columnM = wallM / max(1.0, floor(wallM / (glassy ? 1.5 : 1.9) + 0.5));
    float column = floor(alongM / columnM);
    float acrossM = (fract(alongM / columnM) - 0.5) * columnM;   // from the column's middle
    float storey = floor((upM - kShopM) / kFloorM);
    float inStoreyM = upM - kShopM - storey * kFloorM;

    // The glass: the sky's horizon up high, deeper lower down, a sheen across.
    float high = smoothstep(0.0, max(topM, 20.0), upM);
    vec3 deep = glassy ? vec3(0.17, 0.25, 0.34) : vec3(0.2, 0.24, 0.29);
    vec3 glass = mix(deep, frame.skyHorizon.rgb * 0.92, (glassy ? 0.3 : 0.18) + (glassy ? 0.4 : 0.2) * high);
    float sweep = fract((alongM * 0.8 + upM * 0.55) / (0.9 * topM + 30.0) + id);
    float sheenPx = max(alongPx, upPx) / (0.9 * topM + 30.0);
    float sheen = band(sweep, 0.3, 0.4, sheenPx) + 0.6 * band(sweep, 0.46, 0.49, sheenPx);
    glass = mix(glass, min(frame.skyHorizon.rgb * 1.12 + 0.06, vec3(1.0)), (glassy ? 0.5 : 0.25) * sheen);
    glass *= 1.0 + 0.12 * sun;

    // At night offices lit in runs eight windows long along a floor, a few
    // blinds down in each, more of them in some sections (eight floors by
    // sixteen windows) than others: from afar a section glows a little
    // brighter or dimmer.
    float run = floor(column / 8.0);
    float sectionLit = 0.18 + 0.3 * hashOf(vec2(floor(storey / 8.0), floor(column / 16.0) + id * 53.0));
    float runLit = step(hashOf(vec2(run + id * 17.0, storey)), sectionLit);
    float windowLit = runLit * step(0.15, hashOf(vec2(column + id * 31.0, storey + 0.5)));
    vec3 lamp = glassy ? vec3(1.6, 1.5, 1.15) : vec3(2.0, 1.5, 0.75);
    float night = frame.grade.y;

    vec3 pier = wallColour * (glassy ? 1.06 : 1.0);
    vec3 spandrel = glassy ? wallColour * vec3(0.72, 0.76, 0.84) : wallColour * 0.86;
    float glassShare;
    vec3 sharp;
    if (upM < kShopM) {
        // The shopfront: tall windows in a dark frame under a sign band.
        float pane = band(abs(acrossM), -1.0, 0.5 * columnM - 0.1, alongPx) * band(upM, 0.35, 3.3, upPx);
        vec3 shopFrame = wallColour * 0.32;
        vec3 shopGlass = mix(glass * 0.8, vec3(1.9, 1.5, 0.85), night * 0.75);
        sharp = mix(upM < 3.6 ? shopFrame : wallColour * 0.7, shopGlass, pane);
        glassShare = 0.0;
        return mix(mix(shopFrame, shopGlass, 0.7), sharp, smoothstep(2.0, 5.0, columnM / alongPx));
    }
    if (upM > topM - 2.6) {
        // The crown: a lighter cornice over a dark line, or a solid parapet on glass.
        if (glassy)
            return spandrel * 0.92;
        float line = band(upM, topM - 2.6, topM - 2.35, upPx) * smoothstep(2.0, 4.0, 0.25 / upPx);
        return mix(wallColour * 1.12, wallColour * 0.45, line);
    }
    float windowHalfM = glassy ? 0.5 * columnM - 0.06 : 0.3 * columnM;
    float fromSillM = glassy ? 0.85 : 0.95;
    float toHeadM = glassy ? kFloorM : 2.85;
    float pane = band(abs(acrossM), -1.0, windowHalfM, alongPx) * band(inStoreyM, fromSillM, toHeadM, upPx);
    float tone = 0.94 + 0.12 * hashOf(vec2(column, storey + id));
    vec3 lit = mix(glass * tone, lamp * (0.85 + 0.15 * tone), windowLit * night);
    // Masonry: a stone sill under each window, every third pier a little bolder.
    vec3 wallHere = glassy ? spandrel : pier;
    if (!glassy) {
        float sill = band(abs(acrossM), -1.0, windowHalfM + 0.08, alongPx) * band(inStoreyM, fromSillM - 0.14, fromSillM, upPx);
        float bold = mod(column, 3.0) < 0.5 ? band(abs(acrossM), 0.5 * columnM - 0.22, 1.0, alongPx) : 0.0;
        wallHere = mix(mix(pier, wallColour * 1.1, sill), wallColour * 0.9, bold);
    }
    sharp = mix(wallHere, lit, pane);
    // A floor's mean: its runs lit or not, the wall and glass in their shares.
    glassShare = (2.0 * windowHalfM / columnM) * ((toHeadM - fromSillM) / kFloorM);
    vec3 runGlass = mix(glass, lamp * 0.85, runLit * 0.85 * night);
    vec3 wallMean = glassy ? spandrel : pier;
    vec3 floorMean = mix(wallMean, runGlass, glassShare);
    vec3 facadeMean = mix(wallMean, mix(glass, lamp * 0.85, sectionLit * night), glassShare);
    float windowDetail = smoothstep(6.0, 12.0, min(columnM / alongPx, kFloorM / upPx / 1.6));
    float runDetail = smoothstep(3.0, 6.0, min(8.0 * columnM / alongPx, kFloorM / upPx));
    return mix(mix(facadeMean, floorMean, runDetail), sharp, windowDetail);
}

void main()
{
    // Derivatives before any branch: a face's neighbour may take another one.
    float alongPx = max(fwidth(vWall.x), 1e-4);
    float upPx = max(fwidth(vWall.y), 1e-4);
    float slopePx = max(fwidth(vLook.y), 1e-4);
    vec3 colour = vColour.rgb;
    float windows = vWall.w;
    // An iron railing: bars 0.6 m apart under a top rail. Far off a solid
    // panel; from 3 to 7 pixels a metre its gaps open by an ordered dither,
    // so it turns into bars gradually rather than all at once.
    float openShare = smoothstep(3.0, 7.0, 1.0 / alongPx);
    if (windows < -3.5) {
        // A planter's timber box under geraniums: leaves, and blooms in the
        // paint's colour, over a ragged top; from afar their mean.
        float light = max(vColour.r, max(vColour.g, vColour.b)) / 0.863;
        float upM = vWall.y - (vWall.z - 0.62);
        vec2 at = vec2(vWall.x, vWall.y) / 0.13;
        float pixel = max(alongPx, upPx);
        float shown = 1.0 - smoothstep(0.03, 0.08, pixel);
        float ragged = 0.5 + 0.12 * (valueNoise(vec2(vWall.x / 0.16, 3.0)) * 2.0 - 1.0) * shown;
        if (upM > ragged)
            discard;
        const vec3 kLeaf = vec3(0.25, 0.43, 0.17);
        vec3 plant = mix(kLeaf * light, vColour.rgb, 0.45);
        if (shown > 0.0) {
            // Clumps of blossom and leaf, each with its own middle, size and shade.
            float nearest = 9.0;
            vec2 clump = vec2(0.0);
            for (int across = -1; across <= 1; ++across)
                for (int up = -1; up <= 1; ++up) {
                    vec2 cell = floor(at) + vec2(across, up);
                    vec2 middle = cell + 0.15 + 0.7 * vec2(hash12(cell), hash12(cell + 17.0));
                    float away = length(at - middle) * (0.75 + 0.5 * hash12(cell + 41.0));
                    if (away < nearest) {
                        nearest = away;
                        clump = cell;
                    }
                }
            float shade = 0.82 + 0.3 * hash12(clump + 31.0) - 0.3 * smoothstep(0.35, 0.75, nearest);
            vec3 near = (hash12(clump + 5.0) < 0.55 ? vColour.rgb : kLeaf * light) * shade;
            plant = mix(plant, near, shown);
        }
        colour = mix(vec3(0.36, 0.25, 0.17) * light, plant, clamp((upM - 0.2) / upPx + 0.5, 0.0, 1.0));
    } else if (windows < -2.5) {
        // A balcony's boards, a gap between each, under a stout rail.
        float open = smoothstep(9.0, 16.0, 1.0 / alongPx);
        float fromBoardM = abs(fract(vWall.x / 0.3) - 0.5) * 0.3;
        float underRailM = vWall.z - vWall.y;
        bool gap = fromBoardM > 0.115 && underRailM > 0.12 && underRailM < 0.9;
        const float kGapShare = 0.23;
        if (gap)
            colour *= mix(1.0 - kGapShare * 0.6, 0.0, open);
        if (gap && open > 0.5)
            discard;
        if (underRailM <= 0.12)
            colour *= 1.14;
    } else if (windows < -1.5 && openShare > 0.0) {
        float barM = abs(fract(vWall.x / 0.6 + 0.5) - 0.5) * 0.6;
        ivec2 cell = ivec2(gl_FragCoord.xy) % 4;
        const float kBayer[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
        float threshold = (kBayer[cell.y * 4 + cell.x] + 0.5) / 16.0;
        if (barM > 0.03 && vWall.y < vWall.z - 0.08 && threshold < openShare)
            discard;
        if (vWall.y >= vWall.z - 0.08)
            colour = vec3(0.204, 0.212, 0.227);
    }
    // A tiled roof: rounded tiles in rows up the slope, each row's lower
    // edge in shadow; it all fades to the roof's mean colour with distance.
    if (vWall.z < -0.5) {
        float tilePx = 0.5 / max(alongPx, slopePx);
        float shown = smoothstep(2.0, 5.0, tilePx);
        float across = fract(vWall.x / 0.5);
        float rounded = 0.86 + 0.24 * sin(across * 3.14159);
        float row = fract(vLook.y / 0.6);
        float lip = 1.0 - 0.28 * (1.0 - smoothstep(0.0, 0.18, row));
        float mean = 0.86 + 0.24 * 0.6366 - 0.28 * 0.09;
        colour *= mix(mean, rounded * lip, shown);
    }
    // Plaster: a few broad stains and a fine grain on the walls, fading
    // out where a pixel spans more than they do; darker at the foot, with a
    // plinth, so a house stands on the ground.
    if (windows > -1.5 && vWall.z > 0.0) {
        float pixel = max(alongPx, upPx);
        float mottle = 1.0;
        if (pixel < 1.2)
            mottle += (valueNoise(vec2(vWall.x / 2.3, vWall.y / 1.4) + vLook.w) - 0.5) * 0.09 * (1.0 - smoothstep(0.3, 1.2, pixel));
        if (pixel < 0.12)
            mottle += (valueNoise(vec2(vWall.x, vWall.y) / 0.18) - 0.5) * 0.06 * (1.0 - smoothstep(0.03, 0.12, pixel));
        colour *= mottle;
        // Brick: courses with pale joints, each brick its own shade, a little
        // larger than life; from further off only the wall's own mottle.
        if (vLook.z > 7.5) {
            // Timber: upright boards, each its own shade, a dark joint between.
            const float kBoardM = 0.24;
            float shown = 1.0 - smoothstep(0.04, 0.12, alongPx);
            float board = vWall.x / kBoardM;
            float joint = smoothstep(0.42 - alongPx / kBoardM, 0.47, abs(fract(board) - 0.5));
            float streak = valueNoise(vec2(vWall.x / 0.03, vWall.y / 1.1)) * (1.0 - smoothstep(0.01, 0.03, alongPx));
            colour *= 1.0 + ((hash12(vec2(floor(board), 7.0)) - 0.5) * 0.24 + (streak - 0.5) * 0.12) * shown;
            colour *= 1.0 - mix(0.1, 0.5 * joint, shown);
        } else if (vLook.z > 3.5) {
            const vec2 kBrickM = vec2(0.36, 0.12);
            float course = floor(vWall.y / kBrickM.y);
            vec2 brick = vec2(vWall.x / kBrickM.x + 0.5 * mod(course, 2.0), vWall.y / kBrickM.y);
            vec2 within = abs(fract(brick) - 0.5);
            float shown = 1.0 - smoothstep(0.02, 0.07, pixel);
            float joint = max(smoothstep(0.44 - upPx / kBrickM.y, 0.47, within.y), smoothstep(0.47 - alongPx / kBrickM.x, 0.49, within.x));
            colour *= 1.0 + (hash12(floor(brick)) - 0.5) * 0.26 * shown;
            colour = mix(colour, colour * 0.75 + vec3(0.17, 0.155, 0.135), 0.55 * joint * shown);
        }
        float plinth = clamp((1.55 - vWall.y) / upPx + 0.5, 0.0, 1.0);
        colour *= mix(1.0, 0.8, plinth) * mix(0.84, 1.0, smoothstep(1.0, 3.2, vWall.y));
    }
    float floors = vLook.x;
    if (abs(windows) < 0.5 && floors >= 1.0 && vWall.z > 0.0) {
        colour = towerFacade(colour, vWall.x, vWall.y, vWall.z, vLook.w, vLook.y, alongPx, upPx);
    } else if (windows >= 0.0 && floors >= 1.0) {
        float alongM = vWall.x;
        float upM = vWall.y;
        float wallM = vWall.z;
        // Window and shutter edges are smoothed over a pixel, and where a
        // window is only a few pixels the wall takes their mean colour, so
        // nothing shimmers as the camera moves.
        float cellM = windows > 0.0 ? wallM / windows : wallM;
        float cellPx = cellM / alongPx;
        float floorPx = kFloorM / upPx;
        float detail = smoothstep(3.0, 7.0, windows > 0.0 ? min(cellPx / 1.5, floorPx / 2.5) : floorPx / 2.5);
        float floorIndex = floor((upM - 2.0) / kFloorM);
        float inFloor = upM - 2.0 - floorIndex * kFloorM;   // 0..1.4: the window's height
        if (inFloor > 2.4)
            inFloor -= kFloorM;   // just under the next window up
        float onFloors = band(upM, 1.66, min(1.6 + floors * kFloorM, vLook.w - 0.4), upPx);   // never cut by the roof
        float fromMiddle = windows > 0.0 ? abs(fract(alongM / cellM) - 0.5) * cellM : 0.0;
        float sun = vLook.y;
        vec3 glass = min(vec3(0.31, 0.365, 0.42) * (1.0 + 0.18 * sun), vec3(1.0));
        // After dark about a third of the windows are lit, the same ones every night.
        float cell = windows > 0.0 ? floor(alongM / cellM) : floor(alongM / 2.5);
        float seed = fract(cell * 0.6180339 + floorIndex * 0.4142136 + fract(vWall.z * 0.137 + vLook.w * 0.071));
        float lit = step(fract(seed * 97.31 + seed * seed * 41.7), 0.35);
        glass = mix(glass, vec3(2.0, 1.5, 0.7), lit * frame.grade.y);
        vec3 shutterColour = min(vShutter.rgb * (1.0 + 0.15 * sun), vec3(1.0));
        bool shutters = vShutter.a > 0.5;
        float glassShare = band(fromMiddle, -1.0, 0.6, alongPx) * band(inFloor, 0.0, 1.4, upPx);
        float shutterShare = shutters
            ? band(fromMiddle, 0.65, 1.15, alongPx) * band(inFloor, -0.1, 1.5, upPx) : 0.0;
        // A painted frame round each window and a stone sill under it, its underside in shadow.
        vec3 frameColour = min(vec3(0.93, 0.91, 0.86) * (0.92 + 0.14 * sun), vec3(1.0));
        float frameShare = windows > 0.0 ? band(fromMiddle, -1.0, 0.72, alongPx) * band(inFloor, -0.1, 1.5, upPx) : 0.0;
        float sillShare = windows > 0.0 ? band(fromMiddle, -1.0, 0.82, alongPx) * band(inFloor, -0.24, -0.1, upPx) : 0.0;
        float sillShadow = windows > 0.0 ? band(fromMiddle, -1.0, 0.82, alongPx) * band(inFloor, -0.34, -0.24, upPx) : 0.0;
        vec3 framed = mix(colour * (1.0 - 0.35 * sillShadow), frameColour, max(frameShare, sillShare));
        vec3 sharp = mix(mix(framed, shutterColour, shutterShare * (1.0 - frameShare)), glass, glassShare);
        // The mean of a whole cell: 1.2 m of glass and 1 m of shutters in each, 1.4 m (1.6 m) of every 3.4 m floor.
        float meanGlass = (windows > 0.0 ? min(1.2 / cellM, 1.0) : 1.0) * (1.4 / kFloorM);
        float meanShutter = shutters && windows > 0.0 ? min(1.0 / cellM, 1.0) * (1.6 / kFloorM) : 0.0;
        vec3 mean = mix(mix(colour, shutterColour, meanShutter), glass, meanGlass);
        // Further off, before the mean: each window a dark block with its
        // shutters, filtered exactly over the pixel, so a hillside of houses
        // far away still has its rows of windows.
        vec3 blocks = mean;
        if (windows > 0.0) {
            float acrossM = (fract(alongM / cellM) - 0.5) * cellM;
            float upWindow = boxBand(inFloor, 0.0, 1.4, upPx);
            float glassBlock = boxBand(acrossM, -0.6, 0.6, alongPx) * upWindow;
            float shutterBlock = shutters
                ? (boxBand(acrossM, -1.15, -0.65, alongPx) + boxBand(acrossM, 0.65, 1.15, alongPx)) * boxBand(inFloor, -0.1, 1.5, upPx)
                : 0.0;
            blocks = mix(mix(colour, shutterColour, shutterBlock), glass, glassBlock);
        }
        float blockDetail = smoothstep(0.7, 1.4, min(1.2 / alongPx, 1.4 / upPx));
        // Each wall's front door, under one of its windows, which it takes
        // the place of on the ground floor: a doorway to 2.15 m with a glazed
        // fanlight over it, a painted frame, two panels and a stone step.
        // The door matches the shutters, has its own paint, or is plain wood.
        float doorCell = floor(fract(wallM * 0.1137 + vLook.w * 0.0731) * max(windows, 1.0));
        // Where a shop has the ground floor, its windows and door give way to it.
        bool shopBelow = mod(vLook.z + 0.25, 4.0) > 1.75;
        float doorColumn = windows > 0.0 && cell == doorCell && !shopBelow ? 1.0 : 0.0;
        // It stands on the ground in front of it, whatever slope the house is on.
        float doorUp = upM - vColour.a;
        if (vColour.a + 2.9 > vLook.w)
            doorColumn = 0.0;
        float doorway = doorColumn * band(fromMiddle, -1.0, 0.72, alongPx) * band(doorUp, -1.0, 2.72, upPx);
        float windowFootM = upM - inFloor;
        float windowGone = max(doorColumn * band(fromMiddle, -1.0, 1.2, alongPx) * step(windowFootM, vColour.a + 3.1),
                               shopBelow ? band(upM, -1.0, 3.6, upPx) : 0.0);
        colour = mix(colour, mix(mix(mean, blocks, blockDetail), sharp, detail), onFloors * (1.0 - windowGone));
        if (doorColumn > 0.0) {
            vec3 wood = shutters ? vShutter.rgb * 0.78 : vShutter.a > 0.2 ? vShutter.rgb : vec3(0.36, 0.25, 0.17);
            float leaf = band(fromMiddle, -1.0, 0.56, alongPx) * band(doorUp, 0.12, 2.15, upPx);
            float fanlight = band(fromMiddle, -1.0, 0.56, alongPx) * band(doorUp, 2.25, 2.6, upPx);
            float panel = band(abs(fromMiddle - 0.27), -1.0, 0.17, alongPx)
                * (band(doorUp, 0.35, 1.0, upPx) + band(doorUp, 1.15, 1.95, upPx));
            vec3 door = mix(frameColour, wood * (1.0 - 0.18 * panel), leaf);
            door = mix(door, glass, fanlight);
            float doorStep = band(fromMiddle, -1.0, 0.8, alongPx) * band(doorUp, -1.0, 0.12, upPx);
            door = mix(door, vec3(0.78, 0.76, 0.72) * (0.92 + 0.14 * sun), doorStep);
            float doorMean = 0.55 * 1.12 / cellM;
            vec3 far = mix(colour, wood, min(doorMean, 1.0));
            colour = mix(colour, mix(far, door, detail), doorway);
            // After dark most doors have a lamp over them, lighting the wall round it.
            float hasLamp = step(fract(doorCell * 0.618 + wallM * 0.0917), 0.6);
            float night = frame.grade.y * hasLamp;
            if (night > 0.0) {
                vec2 fromLamp = vec2(fromMiddle, doorUp - 2.92);
                float pool = exp(-dot(fromLamp, fromLamp) / 0.55);
                colour = mix(colour, colour + vec3(1.1, 0.75, 0.35) * 0.55, pool * night);
                float lantern = band(fromMiddle, -1.0, 0.09, alongPx) * band(doorUp, 2.8, 3.06, upPx);
                colour = mix(colour, vec3(2.0, 1.5, 0.75), lantern * night * detail);
            }
        }
        // A brownstone's or a plex's cornice along the top.
        if (mod(vLook.z + 0.25, 2.0) > 0.75 && upM > vLook.w - 0.7)
            colour = vColour.rgb * 0.59;
    }
    // Ink along a wall's corners and under its eaves, about a pixel wide.
    if (windows > -1.5 && vWall.z > 0.0) {
        float corner = 1.0 - band(vWall.x, 1.2 * alongPx, vWall.z - 1.2 * alongPx, alongPx);
        float eave = clamp((vWall.y - (vLook.w - 1.2 * upPx)) / upPx + 0.5, 0.0, 1.0);
        colour = mix(colour, vColour.rgb * 0.3, 0.75 * max(corner, eave) * (1.0 - smoothstep(150.0, 300.0, vDistance)));
    }
    // A roof's lower edge in a dark line too, its slope coordinate starting at the eave.
    if (vWall.z < -0.5) {
        float edge = 1.0 - clamp((vLook.y - 1.4 * slopePx) / slopePx + 0.5, 0.0, 1.0);
        colour = mix(colour, vColour.rgb * 0.35, 0.7 * edge * (1.0 - smoothstep(150.0, 300.0, vDistance)));
    }
    // The sky reaches a wall's foot less: darker towards the ground.
    if (windows > -1.5 && vWall.z > 0.0)
        colour *= mix(0.76, 1.0, smoothstep(0.7, 2.6, vWall.y));
    // Shadows cast on it; a wall turned from the sun is in its own shade already.
    float takes = (windows > -1.5 || windows < -3.5) && vWall.z > -0.5 ? smoothstep(-0.05, 0.15, vLook.y) : 1.0;
    float lit = takes > 0.0 ? mix(1.0, sunLit(vSunMap), takes) : 1.0;
    colour = sunShaded(colour, lit);
    fragColour = vec4(aerial(colour, vDistance), 1.0);
}
