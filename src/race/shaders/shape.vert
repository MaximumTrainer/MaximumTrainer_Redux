#version 440
layout(location = 0) in vec4 map;        // map metres east, north; the ground's elevation; metres up from it
layout(location = 1) in vec3 normal;     // world axes
layout(location = 2) in vec4 colour;
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
#include "frame.glsl"
void main()
{
    vec2 fromEye = map.xy - frame.originEye.zw;
    float up = (map.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z) + map.w;
    vec3 world = vec3(map.x - frame.originEye.x, up, -(map.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vec3 sun = normalize(vec3(-0.45, 0.77, -0.45));
    vec3 facing = normalize(normal);
    float light = 0.42 + 0.18 * (0.5 + 0.5 * facing.y) + 0.5 * max(dot(facing, sun), 0.0);
    vColour = colour.rgb * light;
    vDistance = length(fromEye);
}
