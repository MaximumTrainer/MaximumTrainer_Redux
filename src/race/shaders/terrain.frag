#version 440
layout(location = 0) in vec4 vColour;
layout(location = 1) in float vDistance;
layout(location = 2) in vec2 vMap;
layout(location = 0) out vec4 fragColour;
layout(binding = 1) uniform sampler2D cover;
#include "frame.glsl"

float hash(vec2 point)
{
    return fract(sin(dot(point, vec2(12.9898, 78.233))) * 43758.5453);
}

float noise(vec2 point)
{
    vec2 cell = floor(point);
    vec2 within = fract(point);
    within = within * within * (3.0 - 2.0 * within);
    return mix(mix(hash(cell), hash(cell + vec2(1.0, 0.0)), within.x),
               mix(hash(cell + vec2(0.0, 1.0)), hash(cell + vec2(1.0, 1.0)), within.x), within.y);
}

void main()
{
    vec3 colour = vColour.rgb;
    if (vColour.a > 0.0) {
        // Along the road: each cell's own cover, its edges wandering a few
        // metres so town, grass and wood meet unevenly instead of blending.
        float step = frame.roadside.z;
        vec2 wander = vec2(noise(vMap / 7.0), noise(vMap / 7.0 + 17.3)) - 0.5;
        wander += 0.35 * (vec2(noise(vMap / 2.3 + 5.1), noise(vMap / 2.3 + 41.7)) - 0.5);
        vec2 at = (vMap + wander * step * 0.9 - frame.roadside.xy) / step;
        ivec2 size = textureSize(cover, 0);
        ivec2 cell = clamp(ivec2(floor(at)), ivec2(0), size - 1);
        colour = texelFetch(cover, cell, 0).rgb * (vColour.a * frame.roadside.w);
    }
    float haze = 1.0 - exp(-vDistance / frame.params.w);
    fragColour = vec4(mix(colour, frame.hazeColour.rgb, haze), 1.0);
}
