#version 440
layout(location = 0) in vec3 position;   // world metres from you
layout(location = 1) in vec2 uv;         // on the face atlas
layout(location = 2) in vec2 front;      // the way its front faces (world x, z)
layout(location = 0) out vec2 vUv;
layout(location = 1) out float vDistance;
layout(location = 2) out float vFront;
layout(location = 3) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
void main()
{
    gl_Position = frame.viewProjection * vec4(position, 1.0);
    vec2 eye = vec2(frame.originEye.z - frame.originEye.x, -(frame.originEye.w - frame.originEye.y));
    vFront = dot(front, eye - position.xz);
    vUv = uv;
    vSunMap = sunMapPoint(position, 0.05);
    vDistance = length(position.xz - eye);
}
