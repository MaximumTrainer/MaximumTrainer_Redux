#version 440
layout(location = 0) in vec4 apron;      // map metres east, north; ground elevation; 0 at the wall, 1 at the rim
layout(location = 0) out float vOut;
layout(location = 1) out float vStrength;
#include "frame.glsl"

const float kApronRangeM = 260.0;

// The shade on the ground round a building's walls, where they hide the sky.
void main()
{
    vec2 fromEye = apron.xy - frame.originEye.zw;
    float distance = length(fromEye);
    float up = (apron.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z) + 0.1;
    vec3 world = vec3(apron.x - frame.originEye.x, up, -(apron.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vOut = apron.w;
    vStrength = 0.75 * (1.0 - smoothstep(kApronRangeM * 0.6, kApronRangeM, distance));
}
