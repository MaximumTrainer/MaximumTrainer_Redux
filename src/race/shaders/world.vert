#version 440
layout(location = 0) in vec3 position;   // world metres from you
layout(location = 1) in vec4 colour;
layout(location = 0) out vec4 vColour;
layout(location = 1) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
void main()
{
    gl_Position = frame.viewProjection * vec4(position, 1.0);
    vColour = colour;
    // A rider's or fan's body: never shaded by itself, only by others.
    vSunMap = sunMapPoint(position, 0.6);
}
