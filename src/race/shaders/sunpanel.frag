#version 440
layout(location = 0) in vec2 vUv;
layout(binding = 1) uniform sampler2D faces;
// A sign or banner in the sun's pass: only its painted part casts.
void main()
{
    if (texture(faces, vUv).a < 0.5)
        discard;
}
