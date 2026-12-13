#version 440
layout(location = 0) in vec2 screenPosition;   // 0..1, y down
layout(location = 0) out float vScreenY;
layout(location = 1) out vec2 vScreen;
#include "frame.glsl"
// sky.vert at the far end of the depth range: the view's sky is drawn after
// what stands in front of it and shades only the pixels nothing else covered.
// Just short of 1, so rounding never clips it (nothing is drawn that far off).
void main()
{
    vec4 position = frame.screen * vec4(screenPosition, 0.0, 1.0);
    gl_Position = vec4(position.xy, 0.999999 * position.w, position.w);
    vScreenY = screenPosition.y;
    vScreen = screenPosition;
}
