#version 440
layout(location = 0) in vec3 position;   // the square's corner, -1..1 in x and y
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 prop;       // a lamp: map metres east, north; ground elevation; kind
layout(location = 4) in float rise;
layout(location = 0) out vec2 vCorner;
layout(location = 1) out float vStrength;
#include "frame.glsl"

const float kGlowRangeM = 450.0;
const float kLampHeadM = 4.55;   // the lamp's glass (GpuShapes::prop)

// The glow round a street lamp after dark: a square facing you, a couple
// of metres across near by and never smaller than a few pixels far off.
void main()
{
    vec2 fromEye = prop.xy - frame.originEye.zw;
    float distance = length(fromEye);
    if (frame.grade.y < 0.01 || distance > kGlowRangeM) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vCorner = vec2(0.0);
        vStrength = 0.0;
        return;
    }
    float up = (prop.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z) + kLampHeadM;
    vec3 head = vec3(prop.x - frame.originEye.x, up, -(prop.y - frame.originEye.y));
    float radius = max(1.4, distance * frame.props.y * 7.0);
    vec3 world = head + frame.cameraRight.xyz * position.x * radius + frame.cameraUp.xyz * position.y * radius;
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vCorner = position.xy;
    vStrength = frame.grade.y * (1.0 - smoothstep(0.6 * kGlowRangeM, kGlowRangeM, distance));
}
