#version 440
layout(location = 0) in vec4 map;        // map metres east, north; the ground's elevation; metres up from it
layout(location = 1) in vec3 normal;     // world axes
layout(location = 2) in vec4 colour;
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
layout(location = 3) out vec3 vStone;      // metres along the face and up it; how far it is in the sun
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"
void main()
{
    vec2 fromEye = map.xy - frame.originEye.zw;
    float up = (map.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z) + map.w;
    vec3 world = vec3(map.x - frame.originEye.x, up, -(map.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vec3 facing = normalize(normal);
    vec3 light = toonLight(facing);
    vColour = toonColour(colour.rgb) * light;
    vDistance = length(fromEye);
    vSunMap = wallSunMapPoint(world, facing, vDistance, 0.3);
    vec2 level = abs(facing.x) + abs(facing.z) > 0.01 ? normalize(vec2(-facing.z, facing.x)) : vec2(1.0, 0.0);
    vStone = vec3(abs(facing.y) > 0.8 ? map.xy : vec2(dot(vec2(map.x, -map.y), level), map.w),
                  smoothstep(0.02, 0.16, dot(facing, frame.toonSun.xyz)));
}
