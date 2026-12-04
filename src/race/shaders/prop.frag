#version 440
layout(location = 0) in vec2 vLocal;
layout(location = 1) in float vDistance;
layout(location = 2) flat in float vKind;
layout(location = 3) in float vPixelM;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
void main()
{
    vec3 colour;
    float across = abs(vLocal.x);
    if (vKind < 0.5) {
        // A white post with a red top.
        colour = vLocal.y > 0.8 ? vec3(0.937, 0.294, 0.247) : vec3(1.0);
    } else {
        // An iron pole and its lantern.
        vec3 iron = vec3(0.180, 0.192, 0.212);
        if (vLocal.y < 4.2) {
            if (across > max(0.07, 0.6 * vPixelM))
                discard;
            colour = iron;
        } else {
            if (across > max(0.22, 0.6 * vPixelM))
                discard;
            colour = across < 0.15 && vLocal.y > 4.35 && vLocal.y < 4.8 ? vec3(0.957, 0.902, 0.722) : iron;
        }
    }
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(colour, frame.hazeColour.rgb, haze), 1.0);
}
