#version 440
layout(location = 0) in vec3 position;   // world metres from you
layout(location = 1) in vec4 colour;
layout(location = 0) out vec4 vColour;
layout(location = 1) out vec2 vMap;
layout(location = 2) out vec4 vSunMap;
layout(location = 3) out vec3 vWorld;
#include "frame.glsl"
#include "shadowspace.glsl"
void main()
{
    gl_Position = frame.viewProjection * vec4(position, 1.0);
    vColour = colour;
    vWorld = position;
    // The verge (alpha under 253) lies on the ground, its slices straight
    // over the land's curve: clear of the ground's own depth, or its edge
    // takes a dashed line of shade, longer the lower the sun.
    vSunMap = sunMapPoint(position, colour.a < 252.5 / 255.0 ? 2.0 : 0.0);
    vMap = vec2(position.x + frame.originEye.x, frame.originEye.y - position.z);
}
