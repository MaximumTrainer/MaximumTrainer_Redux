// The sun's shadow atlas: four cascades, each a square of it holding the
// depth the sun sees over a slice of the view. The card compares a depth
// with it and blends the answer between texels. Needs frame.glsl first.
layout(binding = 2) uniform sampler2DShadow sunDepth;

// How much of the sun cascade \a cascade sees reaching a world point: four
// compared, blended taps half a texel apart (a tent three texels wide),
// kept inside the cascade's own square.
float cascadeLit(int cascade, vec3 world, float ownM)
{
    vec3 at = (frame.sunShadow[cascade] * vec4(world, 1.0)).xyz;
    if (at.z >= 1.0)
        return 1.0;
    float texel = frame.shadow.y;
    float depth = at.z - frame.cascadeBias[cascade] - ownM * frame.cascadeDepth[cascade];
    // The point's own square of the atlas: taps never reach a neighbour's.
    vec2 square = floor(clamp(at.xy, 0.0, 0.9999) * 2.0) * 0.5;
    vec2 lowest = square + 1.5 * texel;
    vec2 highest = square + 0.5 - 1.5 * texel;
    float lit = 0.0;
    for (int across = 0; across < 2; ++across)
        for (int up = 0; up < 2; ++up) {
            vec2 tap = clamp(at.xy + (vec2(float(across), float(up)) - 0.5) * texel, lowest, highest);
            lit += texture(sunDepth, vec3(tap, depth));
        }
    return lit / 4.0;
}

// How much of lamp \a index's light reaches a world point (toLamp: to its
// glass) past what its map in the atlas saw: offset towards the lamp
// against acne, blended taps, and fading out where its view ends.
float lampLit(int index, vec3 world, vec3 normal, vec3 toLamp)
{
    float reach = length(toLamp.xz) / max(toLamp.y, 0.01) / 2.75;   // tan 70 degrees: the map's edge
    if (toLamp.y <= 0.05 || reach >= 0.97)
        return 1.0;
    float distanceM = length(toLamp);
    vec3 from = world + normal * (0.04 + 0.004 * distanceM) + toLamp / distanceM * (0.06 + 0.006 * distanceM);
    vec4 clip = frame.sunShadow[index] * vec4(from, 1.0);
    vec3 at = clip.xyz / clip.w;
    if (at.z >= 1.0)
        return 1.0;
    vec2 square = floor(clamp(at.xy, 0.0, 0.9999) * 2.0) * 0.5;
    vec2 lowest = square + 1.5 * frame.shadow.y;
    vec2 highest = square + 0.5 - 1.5 * frame.shadow.y;
    float lit = 0.0;
    for (int across = 0; across < 2; ++across)
        for (int up = 0; up < 2; ++up) {
            vec2 tap = clamp(at.xy + (vec2(float(across), float(up)) - 0.5) * 1.5 * frame.shadow.y, lowest, highest);
            lit += texture(sunDepth, vec3(tap, at.z));
        }
    return mix(lit / 4.0, 1.0, smoothstep(0.8, 0.97, reach));
}

// How much of the sun reaches a receiver (sunMapPoint()): 1 all of it, 0
// none. The cascade by the fragment's depth in the view, blending into the
// next over the last tenth of its slice; the last fades out at its end.
float sunLit(vec4 sunMap)
{
    if (frame.shadow.x <= 0.0 || sunMap.w < -0.5)
        return 1.0;
    float viewDepth = 1.0 / gl_FragCoord.w;
    if (viewDepth >= frame.cascadeFar.w)
        return 1.0;
    int cascade = viewDepth < frame.cascadeFar.x ? 0 : viewDepth < frame.cascadeFar.y ? 1 : viewDepth < frame.cascadeFar.z ? 2 : 3;
    float far = frame.cascadeFar[cascade];
    float lit = cascadeLit(cascade, sunMap.xyz, sunMap.w);
    // The last cascade fades out over its far half, into the haze, so where
    // it ends (always as far ahead of you) never shows as an edge.
    float blend = cascade < 3 ? smoothstep(0.9 * far, far, viewDepth) : smoothstep(0.5 * far, far, viewDepth);
    if (blend > 0.0)
        lit = mix(lit, cascade < 3 ? cascadeLit(cascade + 1, sunMap.xyz, sunMap.w) : 1.0, blend);
    // Shadows strengthen as the sun climbs off the horizon (shadow.x, 0..1).
    return mix(1.0, lit, frame.shadow.x);
}

// A colour in the shade cast on it: the toon shade's cool tone (toonLight()),
// and in the sun a touch warm, as a painter lights a scene.
vec3 sunShaded(vec3 colour, float lit)
{
    vec3 shade = mix(vec3(0.62, 0.66, 0.8), vec3(0.55, 0.6, 0.84), 0.7 * frame.grade.x);
    vec3 sunlight = mix(vec3(1.0), vec3(1.04, 1.01, 0.93), frame.sun.w);
    return colour * mix(shade, sunlight, lit);
}

// How much the ground takes cast shadows, by its slope: none once it is in
// the toon shade, nor where the real sun only skims it (the toon light stays
// higher), where a post or a tuft would cast a shadow tens of metres long.
float groundTakesShadow(vec3 normal)
{
    return smoothstep(0.3, 0.6, dot(normal, frame.toonSun.xyz) / max(frame.toonSun.y, 0.2))
        * smoothstep(0.04, 0.18, dot(normal, frame.sun.xyz));
}

// How much of its cast shadow a flat face shows, for the one drawn at
// \a world: none where the sun only skims it or it looks away, as the map's own
// texels would cut it into teeth that slide as you ride. The ground's light shades it there.
float faceTakesShadow(vec3 world)
{
    vec3 face = normalize(cross(dFdx(world), dFdy(world)));
    face *= dot(face, frame.eyeWorld.xyz - world) < 0.0 ? -1.0 : 1.0;
    return smoothstep(0.04, 0.2, dot(face, frame.sun.xyz));
}
