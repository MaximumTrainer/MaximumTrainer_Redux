#version 440
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D layer;
void main()
{
    vec4 texel = texture(layer, vUv);
    if (texel.a < 0.004)
        discard;
    fragColour = texel;   // premultiplied
}
