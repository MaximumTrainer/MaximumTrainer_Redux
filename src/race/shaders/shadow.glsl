// The sun's shadow map: what the sun sees, the nearest depth packed in rgb.
// Needs frame.glsl first.
layout(binding = 2) uniform sampler2D sunDepth;

float sunDepthAt(vec2 at)
{
    return dot(texture(sunDepth, at).rgb, vec3(1.0, 1.0 / 255.0, 1.0 / 65025.0));
}

// How much of the sun reaches a point (sunMapPoint()): 1 all of it, 0 none;
// softened over a texel each way, and fading out towards the map's edge.
float sunLit(vec4 sunMap)
{
    vec2 edge = abs(sunMap.xy - 0.5) * 2.0;
    float reach = frame.shadow.x * (1.0 - smoothstep(0.8, 0.97, max(edge.x, edge.y)));
    if (reach <= 0.0 || sunMap.z >= 1.0)
        return 1.0;
    float depth = sunMap.z - frame.shadow.z - sunMap.w * frame.shadow.w;
    float lit = 0.0;
    for (int across = -1; across <= 1; ++across)
        for (int up = -1; up <= 1; ++up)
            lit += depth > sunDepthAt(sunMap.xy + vec2(float(across), float(up)) * frame.shadow.y) ? 0.0 : 1.0;
    return mix(1.0, lit / 9.0, reach);
}

// A colour in the shade cast on it: the toon shade's cool tone (toonLight()).
vec3 sunShaded(vec3 colour, float lit)
{
    vec3 shade = mix(vec3(0.62, 0.66, 0.8), vec3(0.55, 0.6, 0.84), 0.7 * frame.grade.x);
    return colour * mix(shade, vec3(1.0), lit);
}
