#version 440
layout(location = 0) in float vScreenY;
layout(location = 1) in vec2 vScreen;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
layout(binding = 1) uniform sampler2D scene;
// Below High: the view, drawn at fewer pixels, stretched onto the screen and
// sharpened back (contrast-adaptive, as AMD's CAS: flat areas get more,
// edges less, so nothing rings), the more the smaller it was drawn.
void main()
{
    vec2 pixel = vec2(dFdx(vScreen.x), abs(dFdy(vScreen.y)));
    vec2 within = gl_FragCoord.xy * pixel;
    vec2 texel = 1.0 / vec2(textureSize(scene, 0));
    vec3 middle = texture(scene, within).rgb;
    vec3 up = texture(scene, within - vec2(0.0, texel.y)).rgb;
    vec3 down = texture(scene, within + vec2(0.0, texel.y)).rgb;
    vec3 left = texture(scene, within - vec2(texel.x, 0.0)).rgb;
    vec3 right = texture(scene, within + vec2(texel.x, 0.0)).rgb;
    vec3 lowest = min(middle, min(min(up, down), min(left, right)));
    vec3 highest = max(middle, max(max(up, down), max(left, right)));
    vec3 room = sqrt(clamp(min(lowest, 1.0 - highest) / max(highest, vec3(1.0e-4)), 0.0, 1.0));
    float stretch = texel.x / pixel.x;   // 1.33 at Medium, 1.8 at Low
    float sharpness = clamp((stretch - 1.0) * 0.9, 0.0, 1.0);
    vec3 weight = room * (-1.0 / mix(8.0, 5.0, sharpness));
    vec3 sharpened = (middle + (up + down + left + right) * weight) / (1.0 + 4.0 * weight);
    fragColour = vec4(clamp(sharpened, 0.0, 1.0), 1.0);
}
