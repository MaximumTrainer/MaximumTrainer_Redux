#version 440
layout(location = 0) in vec2 vUv;
layout(location = 1) in float vDistance;
layout(location = 2) in float vFront;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D faces;
#include "frame.glsl"
void main()
{
    vec4 texel = texture(faces, vUv);
    if (texel.a < 0.5)
        discard;
    // The back of a sign is bare metal.
    vec3 colour = vFront >= 0.0 ? texel.rgb / texel.a : vec3(0.55, 0.56, 0.58);
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(colour, frame.hazeColour.rgb, haze), 1.0);
}
