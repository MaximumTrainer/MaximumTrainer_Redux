#version 440
layout(location = 0) in float vScreenY;
layout(location = 1) in vec2 vScreen;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
layout(binding = 1) uniform sampler2D overlay;
// The cards, painted by the RaceView at the widget's pixels (premultiplied).
void main()
{
    fragColour = texture(overlay, vScreen);
}
