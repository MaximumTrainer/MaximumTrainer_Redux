#version 440
layout(location = 0) in float vScreenY;
layout(location = 1) in vec2 vScreen;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
layout(binding = 1) uniform sampler2D scene;
// Below High: the view, drawn at fewer pixels, stretched smoothly onto the screen.
void main()
{
    vec2 within = gl_FragCoord.xy * vec2(dFdx(vScreen.x), abs(dFdy(vScreen.y)));
    fragColour = vec4(texture(scene, within).rgb, 1.0);
}
