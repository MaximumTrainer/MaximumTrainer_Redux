#version 440
layout(location = 0) in vec2 vUv;
layout(location = 1) in float vDistance;
layout(location = 2) in float vFront;
layout(location = 3) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D faces;
#include "frame.glsl"
#include "shadow.glsl"
void main()
{
    vec4 texel = texture(faces, vUv);
    // Lying on the road (no front, vFront 0) it is seen at a grazing angle:
    // the picture would be sampled for the blurred direction, and thin
    // letters fade out. A sharper level by how much more blurred that is
    // (a bias, not an explicit level, which old GLSL lacks).
    if (vFront == 0.0) {
        float sharper = max(min(length(dFdx(vUv)), length(dFdy(vUv))), 1e-9);
        float longer = max(length(dFdx(vUv)), length(dFdy(vUv)));
        texel = texture(faces, vUv, -log2(clamp(longer / sharper, 1.0, 8.0)));
    }
    if (texel.a < 0.5)
        discard;
    // The back of a sign is bare metal.
    vec3 colour = vFront >= 0.0 ? texel.rgb / texel.a : vec3(0.55, 0.56, 0.58);
    colour = sunShaded(colour, sunLit(vSunMap));
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(colour, frame.hazeColour.rgb, haze), 1.0);
}
