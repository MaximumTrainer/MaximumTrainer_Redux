#version 440
layout(location = 0) in float vScreenY;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
void main()
{
    fragColour = vec4(frame.tint.rgb, 1.0);
}
