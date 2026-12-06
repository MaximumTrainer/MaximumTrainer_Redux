#version 440
layout(location = 0) in vec3 position;   // the unit disc
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 tree;       // map metres east, north; ground elevation; height in metres
layout(location = 4) in float picture;
layout(location = 0) out float vOut;     // 0 at the middle, 1 at the rim
layout(location = 1) out float vStrength;
#include "frame.glsl"
#include "shadowspace.glsl"

const float kShadowRangeM = 180.0;

void main()
{
    vec2 fromEye = tree.xy - frame.originEye.zw;
    float distance = length(fromEye);
    if (distance > kShadowRangeM) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vOut = 1.0;
        vStrength = 0.0;
        return;
    }
    // Under the crown, pushed a little away from the sun.
    float radius = tree.w * 0.34;
    // Further in the golden hour, when the sun is low.
    vec2 away = -normalize(frame.sun.xz + vec2(1e-4)) * tree.w * (0.12 + 0.45 * frame.grade.x) * frame.sun.w;
    vec2 spot = position.xz * radius + away;
    float up = (tree.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z) + 0.12;
    vec3 world = vec3(tree.x - frame.originEye.x + spot.x, up, -(tree.y - frame.originEye.y) + spot.y);
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vOut = length(position.xz);
    // Where the sun's shadow map reaches, the tree casts its own shape there instead.
    vec2 edge = abs(sunMapPoint(world, 0.0).xy - 0.5) * 2.0;
    float mapped = frame.shadow.x * (1.0 - smoothstep(0.8, 0.97, max(edge.x, edge.y)));
    vStrength = (1.0 - smoothstep(kShadowRangeM * 0.6, kShadowRangeM, distance)) * (1.0 - mapped);
}
