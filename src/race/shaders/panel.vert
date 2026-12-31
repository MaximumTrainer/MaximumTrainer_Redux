#version 440
layout(location = 0) in vec3 position;   // world metres from you
layout(location = 1) in vec2 uv;         // on the face atlas
layout(location = 2) in vec2 front;      // the way its front faces (world x, z of a unit vector)
layout(location = 3) in float opacity;
layout(location = 0) out vec2 vUv;
layout(location = 1) out float vDistance;
layout(location = 2) out float vFront;
layout(location = 3) out vec4 vSunMap;
layout(location = 5) out float vOpacity;
layout(location = 4) out float vSunSide;   // its front towards the sun (+) or away (-); 0 lying flat
#include "frame.glsl"
#include "shadowspace.glsl"
void main()
{
    gl_Position = frame.viewProjection * vec4(position, 1.0);
    vec2 eye = vec2(frame.originEye.z - frame.originEye.x, -(frame.originEye.w - frame.originEye.y));
    vFront = dot(front, eye - position.xz);
    vUv = uv;
    vOpacity = opacity;
    vDistance = length(position.xz - eye);
    // A sign is a thin sheet that casts its own shadow: read the shadow a
    // little off its sunny side, or with the sun low across it, it shades
    // itself in stripes. Its other side is in its own shade (panel.frag).
    // A bib leans with the rider's back: what is missing to one is upwards.
    vec3 facing = length(front) > 0.0 ? vec3(front.x, sqrt(max(0.0, 1.0 - dot(front, front))), front.y) : vec3(0.0);
    vSunSide = dot(facing, frame.sun.xyz);
    vec3 sunward = facing * (vSunSide >= 0.0 ? 1.0 : -1.0);
    vSunMap = sunMapPoint(position + sunward * (0.1 + 0.004 * vDistance), 0.05);
}
