#version 440
layout(location = 0) in vec3 mapPosition;   // map metres east, north; elevation in metres
layout(location = 1) in vec4 colour;
layout(location = 2) in vec4 normal;        // each axis -1..1 as 0..1
layout(location = 0) out vec4 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec2 vMap;
layout(location = 3) out vec4 vSunMap;
layout(location = 4) out vec3 vNormal;
#include "frame.glsl"
#include "shadowspace.glsl"
void main()
{
    vec2 fromEye = mapPosition.xy - frame.originEye.zw;
    // Climbs drawn steeper than they are, and the ground curving away with the Earth.
    float up = (mapPosition.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 world = vec3(mapPosition.x - frame.originEye.x, up, -(mapPosition.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vColour = colour;
    vDistance = length(fromEye);
    vMap = mapPosition.xy;
    vSunMap = sunMapPoint(world, 0.0);
    vNormal = normal.xyz * 2.0 - 1.0;
}
