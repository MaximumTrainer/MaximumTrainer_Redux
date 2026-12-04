#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec4 vWall;
layout(location = 3) in vec4 vLook;
layout(location = 4) in vec4 vShutter;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"

const float kFloorM = 3.4;

void main()
{
    vec3 colour = vColour.rgb;
    float windows = vWall.w;
    // An iron railing: bars 0.6 m apart under a top rail, once a metre is 7 pixels.
    if (windows < -1.5 && 1.0 / max(fwidth(vWall.x), 1e-4) >= 7.0) {
        float barM = abs(fract(vWall.x / 0.6 + 0.5) - 0.5) * 0.6;
        if (barM > 0.03 && vWall.y < vWall.z - 0.08)
            discard;
        if (vWall.y >= vWall.z - 0.08)
            colour = vec3(0.204, 0.212, 0.227);
    }
    float floors = vLook.x;
    if (windows >= 0.0 && floors >= 1.0) {
        float alongM = vWall.x;
        float upM = vWall.y;
        float wallM = vWall.z;
        // Windows grow out of the wall as they come closer, as the CPU drew them.
        float metresPerPx = max(fwidth(upM), 1e-4);
        float floorPx = kFloorM / metresPerPx;
        float cellM = windows > 0.0 ? wallM / windows : wallM;
        float cellPx = cellM / max(fwidth(alongM), 1e-4);
        float tall = windows > 0.0 ? clamp((floorPx - 4.0) / 6.0, 0.0, 1.0) : clamp((floorPx - 3.0) / 4.0, 0.0, 1.0);
        float wide = windows > 0.0 ? clamp((cellPx - 4.0) / 8.0, 0.0, 1.0) : 1.0;
        float shown = min(tall, wide);
        float floorIndex = floor((upM - 2.0) / kFloorM);
        float inFloor = upM - 2.0 - floorIndex * kFloorM;   // 0..1.4: the window's height
        bool onFloor = floorIndex >= 0.0 && floorIndex < floors;
        float fromMiddle = windows > 0.0 ? abs(fract(alongM / cellM) - 0.5) * cellM : 0.0;
        float sun = vLook.y;
        if (shown > 0.0 && onFloor) {
            if (inFloor < 1.4 && fromMiddle < 0.6) {
                vec3 glass = min(vec3(0.31, 0.365, 0.42) * (1.0 + 0.18 * sun), vec3(1.0));
                colour = mix(colour, glass, shown);
            } else if (vShutter.a > 0.5 && metresPerPx < 1.0 / 1.5 && fromMiddle > 0.65 && fromMiddle < 1.15
                       && inFloor > -0.1 && inFloor < 1.5) {
                colour = mix(colour, min(vShutter.rgb * (1.0 + 0.15 * sun), vec3(1.0)), shown);
            }
        }
        // A brownstone's or a plex's cornice along the top.
        if (vLook.z > 0.5 && upM > vLook.w - 0.7)
            colour = vColour.rgb * 0.59;
    }
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(colour, frame.hazeColour.rgb, haze), 1.0);
}
