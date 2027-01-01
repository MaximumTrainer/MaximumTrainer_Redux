// Bare rock, on the ground and on the verges that lie over it: where the two cross, no seam shows.
// Needs vMap, and groundUp(): the drawn height over the sea, in metres.
// Bare rock where the hillside is too steep to hold soil: pale limestone
// in flat painted tones, laid in strata along the slope, with dark cracks
// down it and ledges where a little grass holds.
// \a side: along the face and up it, in metres.
vec3 rockPaint(vec3 normal, vec2 side, float pixelM)
{
    float alongM = side.x;
    float up = side.y;
    // Strata and patches fade to their average once a pixel spans a few,
    // or a far face shimmers as you ride (the noise changes within a pixel).
    vec2 strataAt = vec2(alongM / 40.0, up / 2.6);
    if (frame.birds.w > 0.5)   // bent and broken: snow picks out every ledge, and straight ones made a chessboard
        strataAt += vec2(1.1 * valueNoise(vec2(alongM / 19.0, up / 7.0) + 5.0), 2.4 * valueNoise(vec2(alongM / 33.0, up / 15.0) + 27.0));
    vec2 strataAPixel = fwidth(strataAt);
    float strataShown = 1.0 - smoothstep(0.2, 0.5, max(strataAPixel.x, strataAPixel.y));
    float stratum = mix(0.5, paintedStep(0.5, valueNoise(strataAt)), strataShown);
    vec3 rock = mix(vec3(0.53, 0.52, 0.49), vec3(0.62, 0.6, 0.55), stratum);
    vec2 patchAt = side / 11.0 + 3.7;
    vec2 patchAPixel = fwidth(patchAt);
    float patchShown = 1.0 - smoothstep(0.2, 0.5, max(patchAPixel.x, patchAPixel.y));
    rock = mix(rock, rock * vec3(0.92, 0.94, 1.0), mix(0.38, paintedStep(0.62, valueNoise(patchAt)), patchShown));
    float crack = paintedStep(0.86, valueNoise(vec2(alongM / 2.2, up / 14.0) + 19.0)) * (1.0 - smoothstep(0.3, 1.5, pixelM))
        * (1.0 - smoothstep(0.15, 0.4, fwidth(alongM / 2.2)));
    rock = mix(rock, rock * 0.62, crack);
    // Close by it is broken into facets, each catching the light its own way, as the rock faces along a cutting.
    float facetsShown = 1.0 - smoothstep(0.06, 0.4, pixelM);
    if (facetsShown > 0.0) {
        vec2 facetAt = (side + 0.9 * (vec2(valueNoise(side / 2.3 + 7.0), valueNoise(side / 2.3 + 31.0)) - 0.5)) / vec2(2.7, 1.9);
        vec2 cell = floor(facetAt);
        float nearest = 8.0, second = 8.0;
        vec2 facet = cell;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                vec2 other = cell + vec2(float(x), float(y));
                float away = length(facetAt - other - 0.1 - 0.8 * vec2(hash12(other), hash12(other + 5.7)));
                if (away < nearest) {
                    second = nearest;
                    nearest = away;
                    facet = other;
                } else if (away < second) {
                    second = away;
                }
            }
        float tone = hash12(facet + 11.0);
        vec3 broken = rock * mix(vec3(0.74, 0.76, 0.84), vec3(1.1, 1.08, 1.02), floor(tone * 5.0) / 4.0);
        float edge = 1.0 - smoothstep(0.02, 0.02 + max(0.7 * pixelM, 0.012), second - nearest);
        broken *= 1.0 - 0.3 * edge * step(0.45, hash12(facet + 23.0));
        rock = mix(rock, broken, facetsShown);
    }
    if (frame.birds.w > 0.5) {   // snow on its ledges
        float ledge = mix(0.4, paintedStep(0.6, valueNoise(strataAt * vec2(1.54, 0.76) + 41.0)), strataShown);
        rock = mix(rock * vec3(0.86, 0.88, 0.94), kSnow, ledge * smoothstep(0.15, 0.4, normal.y));
    }
    return rock;
}

// A steep face is painted from the side, not from above, where the paint
// would draw out into streaks down it: from the east or west and from the
// north or south, blended where it faces between the two.
// By its height over the sea: over your own, it would slide as you climb.
vec2 fromEast()
{
    return vec2(vMap.y, groundUp());
}

vec2 fromNorth()
{
    return vec2(vMap.x, groundUp());
}

float facesEast(vec3 normal)
{
    float east = normal.x * normal.x;
    return smoothstep(0.35, 0.65, east / max(east + normal.z * normal.z, 1e-5));
}

vec3 rockFace(vec3 normal, float pixelM)
{
    float east = facesEast(normal);
    vec3 rock = vec3(0.0);
    if (east > 0.0)
        rock += east * rockPaint(normal, fromEast(), pixelM);
    if (east < 1.0)
        rock += (1.0 - east) * rockPaint(normal, fromNorth(), pixelM);
    return rock;
}
