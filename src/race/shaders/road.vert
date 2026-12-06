#version 440
layout(location = 0) in vec3 position;   // world metres from you
layout(location = 1) in vec4 colour;
layout(location = 0) out vec4 vColour;
layout(location = 1) out vec2 vMap;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
void main()
{
    gl_Position = frame.viewProjection * vec4(position, 1.0);
    vColour = colour;
    vSunMap = sunMapPoint(position, 0.0);
    vMap = vec2(position.x + frame.originEye.x, frame.originEye.y - position.z);
}
