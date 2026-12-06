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

void main()
{
    // Derivatives before any branch: a face's neighbour may take another one.
    float alongPx = max(fwidth(vWall.x), 1e-4);
    float upPx = max(fwidth(vWall.y), 1e-4);
    float slopePx = max(fwidth(vLook.y), 1e-4);
    vec3 colour = vColour.rgb;
    float windows = vWall.w;
    // An iron railing: bars 0.6 m apart under a top rail, once a metre is 7 pixels.
    if (windows < -1.5 && 1.0 / alongPx >= 7.0) {
        float barM = abs(fract(vWall.x / 0.6 + 0.5) - 0.5) * 0.6;
        if (barM > 0.03 && vWall.y < vWall.z - 0.08)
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
        float stain = valueNoise(vec2(vWall.x / 2.3, vWall.y / 1.4) + vLook.w);
        float grain = valueNoise(vec2(vWall.x, vWall.y) / 0.18);
        colour *= 1.0 + (stain - 0.5) * 0.09 * (1.0 - smoothstep(0.3, 1.2, pixel))
            + (grain - 0.5) * 0.06 * (1.0 - smoothstep(0.03, 0.12, pixel));
        float plinth = clamp((1.55 - vWall.y) / upPx + 0.5, 0.0, 1.0);
        colour *= mix(1.0, 0.8, plinth) * mix(0.84, 1.0, smoothstep(1.0, 3.2, vWall.y));
    }
    float floors = vLook.x;
    if (windows >= 0.0 && floors >= 1.0) {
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
        float onFloors = band(upM, 2.0, min(2.0 + floors * kFloorM, vLook.w - 0.4), upPx);   // never cut by the roof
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
        colour = mix(colour, mix(mean, sharp, detail), onFloors);
        // A brownstone's or a plex's cornice along the top.
        if (vLook.z > 0.5 && upM > vLook.w - 0.7)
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
    // The golden hour: walls facing the sun warm, the others cooler (as toonLight()).
    if (windows > -1.5 && vWall.z > 0.0)
        colour *= mix(vec3(1.0), mix(vec3(0.88, 0.92, 1.06), vec3(1.12, 1.0, 0.82), smoothstep(-0.2, 0.3, vLook.y)), frame.grade.x);
    // Shadows cast on it; a wall turned from the sun is in its own shade already.
    float lit = sunLit(vSunMap);
    if (windows > -1.5 && vWall.z > 0.0)
        lit = mix(1.0, lit, smoothstep(-0.05, 0.15, vLook.y));
    colour = sunShaded(colour, lit);
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(colour, frame.hazeColour.rgb, haze), 1.0);
}
