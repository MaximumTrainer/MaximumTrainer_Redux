#version 440
layout(location = 0) in vec2 vUv;
layout(location = 1) in float vDistance;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D atlas;
#include "frame.glsl"
void main()
{
    vec4 texel = texture(atlas, vUv);
    if (texel.a < 0.5)
        discard;
    vec3 colour = texel.rgb / texel.a;
    // As the CPU drew it: veiled towards the haze, never all the way.
    float veil = min(0.9, (1.0 - exp(-vDistance / frame.params.w)) * 0.85);
    fragColour = vec4(mix(colour, frame.hazeColour.rgb, veil), 1.0);
}
