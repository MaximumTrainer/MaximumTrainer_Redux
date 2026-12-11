#version 440
layout(location = 0) in vec3 position;   // the tuft's own metres across; y 0 at the foot, 1 at the tips
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 grass;      // map metres east, north; ground elevation; height in metres
layout(location = 4) in vec4 ground;     // the ground's colour there
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"

const float kGrassFarM = 140.0;   // tufts shrink away towards this

float hash(vec2 point)
{
    return fract(sin(dot(point, vec2(12.9898, 78.233))) * 43758.5453);
}

void main()
{
    vec2 fromEye = grass.xy - frame.originEye.zw;
    float distance = length(fromEye);
    float shown = 1.0 - smoothstep(0.5 * kGrassFarM, kGrassFarM, distance);
    bool head = colour.a < 0.5;
    if (shown <= 0.0 || (head && ground.a > 0.99)) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        vSunMap = kNoSunMap;
        return;
    }
    float seed = hash(grass.xy);
    float yaw = seed * 6.2832;
    mat2 turn = mat2(cos(yaw), sin(yaw), -sin(yaw), cos(yaw));
    // Never thinner than about a pixel, so far blades do not flicker.
    float widen = max(1.0, 1.1 * max(distance, 1.0) * frame.props.y / 0.05);
    // The blades widen, the foot barely: spread wide it hangs off a slope.
    vec2 across = turn * position.xz * mix(min(widen, 1.4), min(widen, 3.0), position.y);
    float tall = grass.w * shown * position.y;
    // The wind: slow waves rolling across the field, and each tuft's own flutter.
    vec2 windWay = frame.wind.yz;
    float wave = sin(dot(grass.xy, vec2(windWay.x, -windWay.y)) * 0.18 - frame.wind.x * 1.7);
    float flutter = sin(frame.wind.x * 4.3 + seed * 31.0) * 0.25;
    float lean = position.y * position.y * grass.w * frame.wind.w * (0.35 + 0.3 * wave + flutter * 0.4);
    float up = (grass.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 foot = vec3(grass.x - frame.originEye.x, up, -(grass.y - frame.originEye.y));
    vec3 world = foot + vec3(across.x + windWay.x * lean, tall, across.y + windWay.y * lean);
    // In the sun's view a tuft stands still, and lower the lower the sun
    // (none under about 10 degrees), so its shadow is a steady dab, not
    // long fingers swaying across the field.
    if (frame.shadow.z > 0.5)
        world = foot + vec3(across.x, tall * clamp((frame.sun.y - 0.17) / 0.25, 0.0, 1.0), across.y);
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vSunMap = sunMapPoint(world, 0.05);
    // Dark at the root, sunlit and a little golden at the tips, as painted grass.
    vec3 base = toonColour(ground.rgb);
    vec3 tip = base * vec3(1.22, 1.2, 0.95) + vec3(0.03, 0.03, 0.0);
    vColour = mix(base * 0.62, tip, position.y) * (0.92 + 0.16 * hash(grass.yx)) * (0.95 + 0.1 * wave * position.y);
    if (head) {
        int kind = int(ground.a * 255.0 / 60.0);
        vec3 petals = kind == 0 ? vec3(0.98, 0.96, 0.9) : kind == 1 ? vec3(1.0, 0.82, 0.22) : vec3(0.7, 0.52, 0.94);
        vColour = petals * (0.9 + 0.2 * hash(grass.xy + 3.3));
    }
    // Far off a tuft takes the ground's colour, so it grows out of the field
    // rather than appearing on it.
    vColour = mix(vColour, base, smoothstep(0.35 * kGrassFarM, 0.85 * kGrassFarM, distance));
    vDistance = distance;
}
