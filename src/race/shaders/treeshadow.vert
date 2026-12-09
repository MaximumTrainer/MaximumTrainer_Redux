#version 440
layout(location = 0) in vec3 position;   // the unit disc
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 tree;       // map metres east, north; ground elevation; height in metres
layout(location = 4) in float picture;
layout(location = 5) in vec3 ground;      // its rise a metre east and north; how evenly it lies
layout(location = 0) out float vOut;     // 0 at the middle, 1 at the rim
layout(location = 1) out float vStrength;
#include "frame.glsl"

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
    // Without the sun's shadows: under the crown, pushed a little away from
    // the sun, further in the golden hour. With them the tree casts its own
    // shape, and this is only a light shade round the trunk's foot.
    float mapped = frame.shadow.x;
    float radius = tree.w * mix(0.34, 0.14, mapped);
    vec2 away = -normalize(frame.sun.xz + vec2(1e-4)) * tree.w * (0.12 + 0.45 * frame.grade.x) * frame.sun.w * (1.0 - mapped);
    vec2 spot = position.xz * radius + away;
    // Laid along the slope; none where the ground breaks over a crest or into
    // a hollow, where a flat disc would hang in the air.
    float rise = dot(vec2(spot.x, -spot.y), ground.xy);
    float up = (tree.z + rise - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z) + 0.12;
    vec3 world = vec3(tree.x - frame.originEye.x + spot.x, up, -(tree.y - frame.originEye.y) + spot.y);
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vOut = length(position.xz);
    vStrength = (1.0 - smoothstep(kShadowRangeM * 0.6, kShadowRangeM, distance)) * mix(1.0, 0.7, mapped) * ground.z;
}
