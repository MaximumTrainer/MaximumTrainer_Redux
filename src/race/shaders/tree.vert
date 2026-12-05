#version 440
layout(location = 0) in vec3 position;   // the tree's own metres, one metre tall
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;     // alpha: 1 the near shape, 0 the far one
layout(location = 3) in vec4 tree;       // map metres east, north; ground elevation; height in metres
layout(location = 4) in float picture;
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
#include "frame.glsl"

const float kDetailM = 260.0;   // the near shape this close

float hash(vec2 point)
{
    return fract(sin(dot(point, vec2(12.9898, 78.233))) * 43758.5453);
}

void main()
{
    vec2 fromEye = tree.xy - frame.originEye.zw;
    float distance = length(fromEye);
    bool nearShape = colour.a > 0.5;
    if (distance > frame.cameraRight.w || nearShape != (distance < kDetailM)) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        return;
    }
    // Every tree turned its own way, a little wider or slimmer, lighter or darker.
    float yaw = hash(tree.xy) * 6.2832;
    float wide = 0.85 + 0.3 * hash(tree.yx + 3.1);
    float tone = 0.88 + 0.24 * hash(tree.xy + 7.7);
    mat2 turn = mat2(cos(yaw), sin(yaw), -sin(yaw), cos(yaw));
    vec2 across = turn * position.xz * wide;
    vec2 flatNormal = turn * normal.xz;
    float up = (tree.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 foot = vec3(tree.x - frame.originEye.x, up, -(tree.y - frame.originEye.y));
    vec3 world = foot + vec3(across.x, position.y, across.y) * tree.w;
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vec3 turned = normalize(vec3(flatNormal.x, normal.y, flatNormal.y));
    vec3 sun = normalize(vec3(-0.45, 0.77, -0.45));
    float light = 0.42 + 0.18 * (0.5 + 0.5 * turned.y) + 0.5 * max(dot(turned, sun), 0.0);
    vColour = colour.rgb * light * tone;
    vDistance = distance;
}
