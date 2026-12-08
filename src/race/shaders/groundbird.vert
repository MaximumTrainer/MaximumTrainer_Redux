#version 440
layout(location = 0) in vec3 position;   // the gull's own metres (as gull.vert): x to its right wing, z to its beak
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 home;       // map metres east, north; ground elevation; its own seed
layout(location = 4) in vec4 unused;
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"
// Birds on the verge: pecking and hopping, their wings folded, until you
// come close; then they burst up and fly off away from you, flapping hard.
// Small brown birds inland, gulls by the sea (frame.birds.y 0).
const float kShownM = 70.0;
const float kStartleFarM = 16.0;   // the eye this far off (5 m behind you): still on the ground
const float kStartleNearM = 6.0;   // this close: well away
void main()
{
    vec2 toHome = home.xy - frame.originEye.zw;
    float fromEye = length(toHome);
    if (fromEye > kShownM) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        vSunMap = kNoSunMap;
        return;
    }
    float seconds = frame.wind.x;
    float seed = home.w;
    bool gull = frame.birds.y < 0.5;
    float flown = 1.0 - smoothstep(kStartleNearM, kStartleFarM, fromEye);
    // Away from you, each a little its own way.
    float swerve = (fract(seed * 7.31) - 0.5) * 1.4;
    vec2 away = normalize(toHome + vec2(1e-3));
    away = mat2(cos(swerve), sin(swerve), -sin(swerve), cos(swerve)) * away;
    float idleYaw = fract(seed * 3.17) * 6.2832 + 0.6 * sin(seconds * 0.3 + seed);
    vec2 idleHeading = vec2(sin(idleYaw), cos(idleYaw));
    vec2 heading = normalize(mix(idleHeading, away, smoothstep(0.0, 0.15, flown)));
    vec2 right = vec2(heading.y, -heading.x);

    vec3 body = position;
    float reach = abs(position.x);
    float side = sign(position.x);
    if (flown > 0.001) {
        // Wings beating hard, as gull.vert bends them.
        float beat = sin(seconds * (gull ? 12.0 : 24.0) + seed * 9.0);
        float shoulder = 0.6 * beat;
        float elbow = 0.35 * beat;
        if (reach > 0.06) {
            float inner = min(reach, 0.45) - 0.06;
            vec2 bent = vec2(0.06 + inner * cos(shoulder), inner * sin(shoulder));
            if (reach > 0.45)
                bent += (reach - 0.45) * vec2(cos(shoulder + elbow), sin(shoulder + elbow));
            vec2 folded = vec2(0.06 + (reach - 0.06) * 0.12, 0.02);
            bent = mix(folded, bent, smoothstep(0.0, 0.1, flown));
            body.x = side * bent.x;
            body.y += bent.y;
        }
    } else if (reach > 0.06) {
        // Folded along its sides.
        body.x = side * (0.06 + (reach - 0.06) * 0.12);
        body.y += 0.02;
        body.z -= (reach - 0.06) * 0.25;
    }
    // On the ground: now and then a peck (tipped forward) or a little hop.
    float peck = smoothstep(0.75, 0.95, sin(seconds * 2.3 + seed * 5.0)) * (1.0 - flown);
    float hop = max(0.0, sin(seconds * 9.0 + seed * 3.0)) * step(0.85, sin(seconds * 0.9 + seed * 2.0)) * (1.0 - flown);
    float pitch = 0.5 * peck - 0.35 * flown;
    body.yz = mat2(cos(pitch), -sin(pitch), sin(pitch), cos(pitch)) * body.yz;
    body *= gull ? 0.55 : 0.4;
    float liftM = (gull ? 0.1 : 0.05) + 0.12 * hop + flown * flown * 7.0;
    vec2 placed = home.xy + away * (flown * flown * 16.0) + right * body.x + heading * body.z;
    vec2 eyeTo = placed - frame.originEye.zw;
    float up = (home.z - frame.params.x) * frame.params.y - dot(eyeTo, eyeTo) / (2.0 * frame.params.z) + liftM + body.y;
    vec3 world = vec3(placed.x - frame.originEye.x, up, -(placed.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vSunMap = kNoSunMap;
    vec3 feathers = colour.rgb;
    if (!gull)
        feathers = colour.r > 0.9 && colour.b < 0.4 ? vec3(0.55, 0.45, 0.3) : feathers * vec3(0.42, 0.36, 0.3);
    vColour = toonColour(feathers) * mix(0.82, 1.0, toonLight(vec3(0.0, 1.0, 0.0)).g);
    vDistance = fromEye;
}
