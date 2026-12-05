#version 440
layout(location = 0) in vec2 screenPosition;   // 0..1, y down
layout(location = 0) out float vScreenY;
layout(location = 1) out vec2 vScreen;
#include "frame.glsl"
void main()
{
    gl_Position = frame.screen * vec4(screenPosition, 0.0, 1.0);
    vScreenY = screenPosition.y;
    vScreen = screenPosition;
}
