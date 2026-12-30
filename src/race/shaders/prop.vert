#version 440
layout(location = 0) in vec3 position;   // the post's or lamp's own metres
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 prop;       // map metres east, north; ground elevation; kind and facing (see main)
layout(location = 4) in float rise;      // up a metre along its own length (x): sheared, its posts stay upright
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"

float hash(vec2 point)
{
    return fract(sin(dot(point, vec2(12.9898, 78.233))) * 43758.5453);
}

void main()
{
    // The whole number is the kind: 0 a post, 1 a lamp, 2 a fence, 3 a hay
    // bale, 4 and 5 café tables, 6 a boat (seen from further: out on open water),
    // 7 and 8 boulders (white limestone, grey rock), 9 and 10 outcrops (the same),
    // 11 a length of vine row, 12 and 13 stones in the grass (grey, limestone),
    // 14 a fallen log by its stump, 15 a snow pole, 16 to 23 a
    // mountain village (bench, flower tub, trough, firewood, market stalls (two),
    // bikes, a length of stone wall), 24 to 29 Flanders (a length of hedge, a chip
    // stand, a beer table, a heap of beet, a post box, another beer table), 30 to 32 shoppers,
    // 33 to 40 the Riviera (scooters, a potted lemon tree, an ice cream cart, an
    // agave, bougainvillea, a glasshouse, oleanders (two)), 41 to 46 the
    // Ventoux (lavender, camper vans (two), pétanque, a cairn, beehives), 47 to 62 a park (benches (two),
    // picnics (two), a dock of bikes, drummers, a food truck, a squirrel, a hot dog cart, a crêpe
    // stand, a saxophone player, chess, a dog walker, a painter, a Morris column, a fountain),
    // 63 to 67 a rowing basin (racked shells, a stand, a coach on land and in a launch, geese,
    // two more stands). Its fraction, if any, the way it faces.
    float kind = floor(prop.w + 0.001);
    float facing = prop.w - kind;
    vec2 fromEye = prop.xy - frame.originEye.zw;
    float distance = length(fromEye);
    float reach = kind == 38.0 ? 1.0 : kind > 62.5 || (kind > 40.5 && kind < 43.5) || kind == 53.0 ? 0.5 : kind > 5.5 && kind < 10.5 ? 2.0 : (kind > 11.5 && kind < 13.5) || kind == 54.0 ? 0.15 : (kind > 13.5 && kind < 14.5) || (kind > 15.5 && kind < 22.5) || kind > 25.5 && kind != 27.0 ? 0.35 : kind > 1.5 && (kind < 14.5 || kind > 15.5) ? 0.5 : 1.0;
    if (distance > reach * frame.props.x) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        vSunMap = kNoSunMap;
        return;
    }
    float yaw = facing > 0.005 ? (facing - 0.01) / 0.44 * 6.2832 : hash(prop.xy) * 6.2832;
    mat2 turn = mat2(cos(yaw), sin(yaw), -sin(yaw), cos(yaw));
    // Never thinner than a pixel and a bit, so far posts do not flicker away.
    float thinnest = kind > 0.5 ? 0.15 : 0.1;
    float widen = kind > 1.5 && (kind < 14.5 || kind > 15.5) ? 1.0 : max(1.0, 1.2 * max(distance, 1.0) * frame.props.y / thinnest);
    // People (GpuShapes' marketGoer): shifting their weight, their hands at work.
    vec3 at = position;
    if (colour.a < 0.95) {
        // Body and arms in step: each paint's alpha is 200 or 130 and the person's own rhythm.
        bool arm = colour.a < 0.7;
        float rhythm = (colour.a * 255.0 - (arm ? 130.0 : 200.0)) * 0.38 + hash(prop.xy) * 6.2832;
        at.xz += vec2(sin(frame.wind.x * 1.3 + rhythm), 0.6 * sin(frame.wind.x * 0.9 + 2.0 * rhythm)) * (kind == 64.0 || kind > 67.5 ? 0.02 : 0.045 * position.y);
        if (arm)
            at.y += clamp((1.22 - position.y) / 0.27, 0.0, 1.2) * 0.2 * (0.5 + 0.5 * sin(frame.wind.x * 2.6 + rhythm + 3.0 * position.x));
    }
    vec2 across = turn * at.xz * widen;
    vec2 flatNormal = turn * normal.xz;
    float up = (prop.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 foot = vec3(prop.x - frame.originEye.x, up, -(prop.y - frame.originEye.y));
    vec3 world = foot + vec3(across.x, at.y + position.x * rise * frame.params.y, across.y);
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vSunMap = sunMapPoint(world, 0.3);
    vec3 turned = normalize(vec3(flatNormal.x, normal.y, flatNormal.y));
    vec3 light = toonLight(turned);
    // Posts and lamps are painted, bright even in shade; the rest is wood, straw and cloth.
    vColour = colour.rgb * (kind < 1.5 ? 0.25 + light : 0.08 + light);
    // A street lamp's glass glows after dark.
    if (kind == 1.0 && position.y > 4.3 && colour.r > 0.9)
        vColour = mix(vColour, vec3(1.7, 1.4, 0.8), frame.grade.y);
    vDistance = distance;
}
