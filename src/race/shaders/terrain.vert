#version 440
layout(location = 0) in vec3 mapPosition;   // map metres east, north; elevation in metres
layout(location = 1) in vec4 colour;
layout(location = 2) in vec4 normal;        // each axis -1..1 as 0..1; w: a skirt corner's drop, 2 m a step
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
    // A skirt hangs in the ground's view only: in the sun's it would cast a line of shade.
    float drop = frame.shadow.z > 0.5 ? 0.0 : normal.w * 255.0 * 2.0;
    float up = (mapPosition.z - drop - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 world = vec3(mapPosition.x - frame.originEye.x, up, -(mapPosition.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vColour = colour;
    vDistance = length(fromEye);
    vMap = mapPosition.xy;
    vNormal = normal.xyz * 2.0 - 1.0;
    // A slope turning from the sun meets its rays at a graze, where the
    // map's texels would shade it in stripes: it is in the toon shade there
    // anyway (groundLight()), so it stands clear of its own depth.
    float facing = dot(vNormal, frame.toonSun.xyz) / max(frame.toonSun.y, 0.2);
    vSunMap = sunMapPoint(world, mix(4.0, 0.0, smoothstep(0.5, 1.0, facing)));
}
