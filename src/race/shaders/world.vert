#version 440
layout(location = 0) in vec3 position;   // world metres from you
layout(location = 1) in vec4 colour;
layout(location = 0) out vec4 vColour;
#include "frame.glsl"
void main()
{
    gl_Position = frame.viewProjection * vec4(position, 1.0);
    vColour = colour;
}
