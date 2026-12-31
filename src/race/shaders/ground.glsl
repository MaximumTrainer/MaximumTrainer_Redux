// The ground's colour: the cover picture blended softly across its cells,
// then painted with light and dark patches at a few sizes. Detail too fine
// for the pixel it falls in fades out instead of shimmering.
vec3 coverColour(vec2 map)
{
    float step = frame.roadside.z;
    vec2 wander = vec2(valueNoise(map / 9.0), valueNoise(map / 9.0 + 17.3)) - 0.5;
    wander += 0.5 * (vec2(valueNoise(map / 3.1 + 5.1), valueNoise(map / 3.1 + 41.7)) - 0.5);
    vec2 at = (map + wander * step * 0.8 - frame.roadside.xy) / step - 0.5;
    vec2 base = floor(at);
    vec2 share = smoothstep(0.1, 0.9, at - base);
    ivec2 size = textureSize(cover, 0) - 1;
    ivec2 cell = ivec2(base);
    vec3 southWest = texelFetch(cover, clamp(cell, ivec2(0), size), 0).rgb;
    vec3 southEast = texelFetch(cover, clamp(cell + ivec2(1, 0), ivec2(0), size), 0).rgb;
    vec3 northWest = texelFetch(cover, clamp(cell + ivec2(0, 1), ivec2(0), size), 0).rgb;
    vec3 northEast = texelFetch(cover, clamp(cell + ivec2(1, 1), ivec2(0), size), 0).rgb;
    return mix(mix(southWest, southEast, share.x), mix(northWest, northEast, share.x), share.y);
}

// The ground's normal there (coverNormals), blended between cell middles
// as the mesh blends between its corners. Needs coverNormals bound.
vec3 coverNormal(vec2 map)
{
    vec2 at = (map - frame.roadside.xy) / frame.roadside.z - 0.5;
    vec2 base = floor(at);
    vec2 share = at - base;
    ivec2 size = textureSize(coverNormals, 0) - 1;
    ivec2 cell = ivec2(base);
    vec3 southWest = texelFetch(coverNormals, clamp(cell, ivec2(0), size), 0).rgb;
    vec3 southEast = texelFetch(coverNormals, clamp(cell + ivec2(1, 0), ivec2(0), size), 0).rgb;
    vec3 northWest = texelFetch(coverNormals, clamp(cell + ivec2(0, 1), ivec2(0), size), 0).rgb;
    vec3 northEast = texelFetch(coverNormals, clamp(cell + ivec2(1, 1), ivec2(0), size), 0).rgb;
    return normalize(mix(mix(southWest, southEast, share.x), mix(northWest, northEast, share.x), share.y) * 2.0 - 1.0);
}

// A step from 0 to 1 at \a edge, as sharp as the pixel allows: crisp up
// close, softening (never flickering) where the pattern shrinks below a pixel.
float paintedStep(float edge, float value)
{
    float soft = max(fwidth(value), 0.004);
    return smoothstep(edge - soft, edge + soft, value);
}

// Scree, from close to far: stones a hand or two across, each
// its own shade with a dark gap round it; patches of cooler rubble; grass tufts.
// \a loose (0..1): the small broken stones of a bare summit, hardly any grass.
vec3 scree(vec3 colour, vec2 map, float pixelM, float loose)
{
    vec3 painted = colour * vec3(0.98, 1.0, 1.03);
    float rubble = paintedStep(0.6, valueNoise(map / 6.5 + 23.0) * 0.7 + valueNoise(map / 2.2 + 9.0) * 0.3);
    painted = mix(painted, colour * vec3(0.8, 0.84, 0.93), rubble * (1.0 - smoothstep(1.0, 6.0, pixelM)));
    float stonesShown = 1.0 - smoothstep(0.015, mix(0.04, 0.07, loose), pixelM);
    // Too far off to tell the stones apart, as grey as they are on average.
    painted *= mix(1.0, 0.84, loose * (1.0 - stonesShown));
    if (stonesShown > 0.0) {
        vec2 at = map / mix(0.24, 0.13, loose);
        vec2 cell = floor(at);
        float nearest = 8.0, second = 8.0;
        vec2 nearestCell = cell;
        for (int y = -1; y <= 1; ++y)
            for (int x = -1; x <= 1; ++x) {
                vec2 other = cell + vec2(float(x), float(y));
                vec2 middle = other + vec2(hash12(other), hash12(other + 5.7)) * 0.8 + 0.1;
                float away = length(at - middle);
                if (away < nearest) {
                    second = nearest;
                    nearest = away;
                    nearestCell = other;
                } else if (away < second) {
                    second = away;
                }
            }
        float shade = mix(0.82, 0.7, loose) + mix(0.26, 0.48, loose) * hash12(nearestCell + 2.3);
        float gap = 1.0 - smoothstep(0.02, 0.07, second - nearest);
        // Loose stones lie apart, each its own size, smaller ones in the shade between.
        gap = mix(gap, smoothstep(0.0, 0.08, nearest - 0.3 - 0.25 * hash12(nearestCell + 7.9)), loose);
        painted = mix(painted, painted * shade * (1.0 - mix(0.2, 0.36, loose) * gap), stonesShown);
    }
    // Loose stones too small to tell apart still leave the slope speckled.
    float speckled = loose * (1.0 - smoothstep(0.3, 1.2, pixelM));
    if (speckled > 0.0)
        painted *= 1.0 + 0.45 * speckled * (0.55 * valueNoise(map / 0.34 + 14.0) + 0.45 * valueNoise(map / 0.8 + 51.0) - 0.5);
    float tuft = paintedStep(mix(0.84, 0.93, loose), valueNoise(map / 1.6 + 90.0)) * (1.0 - smoothstep(0.1, 0.6, pixelM));
    return mix(painted, vec3(0.5, 0.56, 0.34), tuft * 0.85);
}

// How much of the sun a passing cloud takes there (0..1): few, big,
// soft-edged shadows drifting with the wind. Kept off the ground near you,
// where the trees and riders would be left out of them.
float cloudShade(vec2 map, float distanceM)
{
    if (distanceM <= 150.0)
        return 0.0;
    vec2 drift = vec2(frame.wind.y, -frame.wind.z) * frame.wind.x * 8.0;
    float clouds = valueNoise((map - drift) / 850.0 + 3.7) * 0.65 + valueNoise((map - drift) / 310.0 + 19.0) * 0.35;
    return smoothstep(0.6, 0.68, clouds) * smoothstep(150.0, 400.0, distanceM) * 0.75;
}

// pixelM: how many metres of ground one pixel spans there.
// Painted, not photographed: the cover colour in two or three flat tones
// with crisp, wandering edges (sunlit and shaded patches), and short light
// strokes of grass close by. \a place: where on the map it is, for the broad
// washes; \a map differs from it on a steep face, painted from the side.
vec3 landDetail(vec3 colour, vec2 map, vec2 place, float pixelM)
{
    vec2 warp = vec2(valueNoise(map / 13.0 + 3.1), valueNoise(map / 13.0 + 8.7)) - 0.5;
    float big = 0.65 * valueNoise((map + warp * 14.0) / 34.0) + 0.35 * valueNoise((map + warp * 6.0) / 11.0 + 5.3);
    float sunny = paintedStep(0.56, big);
    float shady = 0.0;
    if (pixelM < 5.0) {
        float small = 0.6 * valueNoise((map + warp * 5.0) / 7.5 + 21.0) + 0.4 * valueNoise(map / 2.9 + 1.7);
        shady = paintedStep(0.66, 1.0 - small) * (1.0 - sunny) * (1.0 - smoothstep(1.5, 5.0, pixelM));
    }
    vec3 warm = colour * vec3(1.13, 1.1, 0.88);
    vec3 cool = colour * vec3(0.84, 0.88, 0.94);
    float greenness = clamp((colour.g - max(colour.r, colour.b)) * 6.0, 0.0, 1.0);
    vec3 painted = mix(colour, mix(colour * 1.08, warm, greenness), sunny);
    painted = mix(painted, cool, shady);
    // Grass strokes: short dashes leaning one way, lighter than the ground.
    // Turf: clumps of blades, dark at the root and light at the tip, clover here and there.
    // As the cobbles, seen a long way up the road: a pixel there covers many
    // clumps along the way but few across it, so four looks along its length.
    // A clump too small for its pixel gives way to a wider one rather than to
    // plain green, and those far off to their average: no edge rides ahead of you.
    float strokeShown = (1.0 - smoothstep(0.08, 0.5, pixelM)) * greenness;
    if (strokeShown > 0.0) {
        vec2 strokeSpace = vec2(map.x * 0.8 + map.y * 0.6, -map.x * 0.6 + map.y * 0.8) * vec2(2.6, 0.75);
        painted = mix(painted, painted * vec3(1.12, 1.12, 1.0), paintedStep(0.78, valueNoise(strokeSpace + 13.0)) * strokeShown * 0.8);
    }
    if (greenness > 0.0) {
        const vec2 kAverage = vec2(0.27, 0.19);   // how much of the turf is dark, and light
        vec2 tone = kAverage;
        float lush = 0.775;
        float turfShown = 1.0 - smoothstep(1.5, 6.0, pixelM);
        if (turfShown > 0.0) {
            float broad = valueNoise(map / 5.3 + 77.0);
            float bladesShown = 1.0 - smoothstep(0.06, 0.3, pixelM);
            float clumpsShown = 1.0 - smoothstep(0.5, 1.6, pixelM);
            float blades = bladesShown > 0.0 ? valueNoise(map / 0.23 + 57.0) : 0.0;
            if (bladesShown < 1.0)
                blades = mix(valueNoise(map / 1.9 + 11.0), blades, bladesShown);
            float clumps = broad;
            if (clumpsShown > 0.0) {
                float close = 0.0;
                if (pixelM > 0.15) {
                    vec2 pixelX = dFdx(map), pixelY = dFdy(map);
                    vec2 pixelLong = dot(pixelX, pixelX) > dot(pixelY, pixelY) ? pixelX : pixelY;
                    for (int look = 0; look < 4; ++look)
                        close += 0.25 * valueNoise((map + pixelLong * ((float(look) + 0.5) / 4.0 - 0.5)) / 0.62 + 33.0);
                    // Averaged clumps lose their contrast: some back.
                    close = 0.5 + (close - 0.5) * (1.0 + 0.6 * smoothstep(0.15, 0.6, pixelM));
                } else {
                    close = valueNoise(map / 0.62 + 33.0);
                }
                clumps = mix(broad, close, clumpsShown);
            }
            float clump = 0.6 * clumps + 0.4 * blades;
            tone = mix(kAverage, vec2(paintedStep(0.6, clump), paintedStep(0.64, 1.0 - clump)), turfShown);
            lush = mix(0.775, 0.55 + 0.45 * smoothstep(0.35, 0.65, broad), turfShown);
        }
        tone *= lush * greenness;
        painted = mix(painted, painted * vec3(0.8, 0.86, 0.84), tone.x);
        painted = mix(painted, painted * vec3(1.15, 1.12, 0.94), tone.y);
        vec2 cloverCell = floor(map / 0.5);
        if (pixelM < 0.1 && hash12(cloverCell + 13.0) >= 0.93) {
            vec2 off = map / 0.5 - cloverCell - 0.3 - 0.4 * vec2(hash12(cloverCell + 3.0), hash12(cloverCell + 8.0));
            float clover = smoothstep(0.5, 0.6, valueNoise(map / 7.0 + 63.0));
            painted = mix(painted, vec3(0.95, 0.95, 0.88), clover * (1.0 - smoothstep(0.08, 0.12, length(off))) * (1.0 - smoothstep(0.03, 0.1, pixelM)));
        }
    }
    // A faint broad swell under it all, so a field is never one flat colour.
    painted *= 0.96 + 0.08 * valueNoise(place / 90.0);
    // Fields of colour, as a painter blocks them in: grass turns warm
    // meadow, dry ochre or deep cool green over wide wandering patches
    // with soft edges, so no two slopes are the same lime.
    if (greenness > 0.0) {
        vec2 fieldWarp = vec2(valueNoise(place / 60.0 + 11.0), valueNoise(place / 60.0 + 29.0)) - 0.5;
        vec2 fieldAt = (place + fieldWarp * 90.0) / 140.0;
        float meadow = smoothstep(0.52, 0.62, valueNoise(fieldAt + 3.3));
        float ochre = smoothstep(0.66, 0.74, valueNoise(fieldAt * 0.7 + 47.0));
        // Mown lawns (greener than a meadow) hardly dry out: there it read as mustard.
        ochre *= mix(0.25, 1.0, smoothstep(0.71, 0.76, colour.r / max(colour.g, 1e-3)));
        float deep = smoothstep(0.55, 0.65, valueNoise(fieldAt * 1.3 + 71.0)) * (1.0 - meadow);
        // Tinted from a softened colour, so a bright green never turns neon.
        vec3 soft = mix(vec3(dot(painted, vec3(0.3, 0.55, 0.15))), painted, 0.7);
        vec3 fields = painted;
        fields = mix(fields, soft * vec3(1.12, 1.06, 0.66), meadow);
        fields = mix(fields, soft * vec3(1.3, 1.02, 0.58), ochre);
        fields = mix(fields, soft * vec3(0.74, 0.9, 0.98), deep);
        painted = mix(painted, fields, greenness);
        // Far off, past the tufts, a wildflower drift shows as a soft wash of its colour.
        float drift = pixelM <= 0.08 ? 0.0 : smoothstep(0.64, 0.74, valueNoise((place + fieldWarp * 30.0) / 22.0 + 91.0)) * greenness * (1.0 - deep);
        if (drift > 0.0) {
            float kind = hash12(floor(place / 40.0) + 7.0);
            vec3 petal = kind < 0.4 ? vec3(0.97, 0.95, 0.88) : kind < 0.75 ? vec3(0.98, 0.84, 0.25) : vec3(0.74, 0.62, 0.96);
            painted = mix(painted, petal * max(colour.g, max(colour.r, colour.b)) * 1.6, drift * 0.3 * smoothstep(0.08, 0.2, pixelM));
        }
    }
    // Bare rock and limestone (pale, a touch redder than green, unlike town
    // grey; snow is bluish): broken scree, cool rubble patches, grass tufts.
    // Tested on the cover itself: the colour here is already lit.
    float stone = 0.0;
    float loose = 0.0;
    if (dot(colour, vec3(0.3, 0.55, 0.15)) > 0.45 && greenness < 0.5) {
        vec3 cover = coverColour(place);
        stone = smoothstep(0.5, 0.56, dot(cover, vec3(0.3, 0.55, 0.15))) * smoothstep(0.004, 0.011, cover.r - cover.g)
            * smoothstep(-0.01, 0.02, cover.r - cover.b);
        loose = smoothstep(0.76, 0.8, dot(cover, vec3(0.3, 0.55, 0.15)));
    }
    if (stone > 0.0)
        painted = mix(painted, scree(painted, map, pixelM, loose), stone);
    return painted;
}

// \a wet: how much of it is water, from the cover before it was lit (grey
// rock in shade is bluer than it is red, as water is).
vec3 groundDetail(vec3 colour, vec2 map, float pixelM, float wet)
{
    // Water, Wind Waker style: a flat saturated blue with crisp white foam
    // drifting on it, a foam line breaking where it meets the shore (the
    // cover blends from land to water there), sparkles near by, and the
    // sky's horizon in it the further off it is.
    // Well out on the water none of the land shows.
    vec3 painted = colour;
    if (wet < 0.7)
        painted = landDetail(colour, map, map, pixelM);
    if (wet > 0.0) {
        float water = paintedStep(0.35, wet);
        float seconds = frame.wind.x;
        vec2 drift = vec2(frame.wind.y, -frame.wind.z) * seconds;
        // Turquoise in the shallows by the shore, a deep saturated blue out
        // from it.
        vec3 deep = colour * vec3(0.7, 0.88, 1.18);
        deep = mix(vec3(dot(deep, vec3(0.3, 0.55, 0.15))), deep, 1.35);
        vec3 shallow = colour * vec3(0.78, 1.1, 1.05) + vec3(0.0, 0.07, 0.05);
        vec3 sea = mix(shallow, deep, smoothstep(0.45, 0.9, wet));
        // Under a grey sky and after dark it loses its blue, as the sky does.
        float gloom = max(frame.weather.w * 0.6, frame.grade.y * 0.65);
        sea = mix(sea, dot(sea, vec3(0.3, 0.55, 0.15)) * vec3(0.78, 1.0, 1.2), gloom) * (1.0 - 0.3 * frame.grade.y);
        float near = 1.0 - smoothstep(0.6, 4.0, pixelM);
        float foamA = valueNoise((map + drift * 0.35) / vec2(7.0, 3.0));
        float foamB = valueNoise((map - drift * 0.22) / vec2(4.0, 9.0) + 31.0);
        // Foam and whitecaps come with the wind: a sheltered basin has none.
        float windy = smoothstep(0.3, 0.9, frame.wind.w);
        float foam = paintedStep(0.8, foamA * 0.55 + foamB * 0.45) * near * windy;
        // The surf: a white rim just inside the shore, breathing in and out.
        float reach = 0.5 + 0.08 * sin(seconds * 1.3 + dot(map, vec2(0.11, 0.07)));
        float surf = (1.0 - paintedStep(reach, wet)) * near;
        // A cell's own value, so hard-edged: smoothed by its jump at the cell's
        // edge, every cell drew an outline. Only where a cell is a few pixels
        // across its narrower way: nearer (or at a slant, near) it is a white tile.
        float pixelAcross = min(length(dFdx(map)), length(dFdy(map)));
        float glint = step(0.93, hash12(floor(map / 0.8)) * (0.6 + 0.4 * sin(seconds * 3.0 + hash12(floor(map / 0.8) + 7.0) * 6.28)))
            * smoothstep(0.15, 0.25, pixelAcross) * (1.0 - smoothstep(0.1, 0.5, pixelM)) * paintedStep(0.9, wet);
        // Wavelets: streaks across the line of sight, crests catching the sky,
        // troughs deeper, all drifting towards you; gone where they would
        // shrink below a pixel.
        // Across the view's own line, not each pixel's: by that the
        // pattern ran on along every ray from the eye, streaks fanning out
        // from under the camera wherever the water was close.
        vec2 fromEye = map - frame.originEye.zw;
        float away = length(fromEye);
        vec2 viewAhead = vec2(frame.cameraForward.x, -frame.cameraForward.z);
        vec2 look = viewAhead / max(length(viewAhead), 1e-3);
        vec2 side = vec2(-look.y, look.x);
        vec2 waveAt = vec2(dot(map, side) / 14.0, dot(map, look) / 3.0) + vec2(seconds * 0.03, -seconds * 0.3);
        float wave = valueNoise(waveAt) * 0.6 + valueNoise(waveAt * vec2(2.1, 2.6) + 7.0) * 0.4;
        float waveShown = 1.0 - smoothstep(0.2, 1.2, pixelM);
        vec3 surface = mix(sea, mix(sea, frame.skyHorizon.rgb, 0.4), smoothstep(0.55, 0.75, wave) * 0.3 * waveShown);
        surface = mix(surface, sea * 0.86, smoothstep(0.6, 0.8, 1.0 - wave) * 0.4 * waveShown);
        // Along the shore the bank is mirrored in it: a dark band of its
        // colour, broken into wobbling strokes.
        float bank = smoothstep(0.55, 0.62, wet) * (1.0 - smoothstep(0.8, 0.98, wet));
        float wobble = valueNoise(vec2(dot(map, side) / 2.5, dot(map, look) / 0.6 - seconds * 0.5) + 41.0);
        vec3 mirrored = mix(colour, sea, 0.35) * vec3(0.6, 0.68, 0.72);
        surface = mix(surface, mirrored, bank * paintedStep(0.3, wobble * 0.5 + bank * 0.5) * 0.75);
        // Further out, where the foam is too fine to draw, whitecaps: short
        // strokes across the line of sight, drifting with the wind.
        float midRange = smoothstep(0.25, 0.7, pixelM) * (1.0 - smoothstep(1.4, 2.6, pixelM));
        vec2 capAt = vec2(dot(map + drift * 0.4, side) / 12.0, dot(map + drift * 0.4, look) / 5.0);
        float cap = paintedStep(0.84, valueNoise(capAt + 53.0) * 0.7 + valueNoise(capAt * 3.1 + 11.0) * 0.3) * midRange * windy;
        vec3 calm = mix(surface, vec3(0.97, 0.99, 1.0), max(max(max(foam * 0.85, surf), glint), cap * 0.8));
        calm = mix(calm, frame.skyHorizon.rgb, 0.25 * smoothstep(200.0, 3000.0, away));
        painted = mix(painted, calm, max(water, surf * paintedStep(0.12, wet)));
    }
    // Grass the cover blended towards nearby water stays grass, not teal: the shore is the surf line.
    float teal = clamp((painted.g - painted.r) * 6.0, 0.0, 1.0) * (1.0 - paintedStep(0.35, wet));
    painted.b = mix(painted.b, min(painted.b, 0.55 * painted.g), teal);
    return painted;
}

// Raindrops landing on the ground at \a map (metres): a small ring that
// spreads and fades where each drop hits, about a third of the cells hit at once.
// \a cellM sets how far apart drops land; 0..1, shown only where a cell spans
// a few pixels.
float rainHits(vec2 map, float cellM, float pixelM, float seconds)
{
    float shown = 1.0 - smoothstep(cellM * 0.08, cellM * 0.25, pixelM);
    if (shown <= 0.0)
        return 0.0;
    vec2 scaled = map / cellM;
    vec2 cell = floor(scaled);
    vec2 within = fract(scaled) - 0.5;
    float seed = hash12(cell + 17.0);
    float clock = seconds * (1.1 + 0.5 * seed) + seed * 7.0;
    float life = fract(clock);
    // Each landing somewhere new in the cell, and only some cells at a time.
    vec2 drop = cell + floor(clock) * vec2(3.7, 1.3);
    float landing = step(hash12(drop + 5.0), 0.3);
    vec2 centre = (vec2(hash12(drop + 3.0), hash12(drop + 9.0)) - 0.5) * 0.6;
    float reach = 0.04 + 0.3 * sqrt(life);
    float ring = landing * (1.0 - smoothstep(0.0, 0.035, abs(length(within - centre) - reach)));
    return ring * (1.0 - life) * (1.0 - life) * shown;
}

const vec3 kSnow = vec3(0.93, 0.95, 0.99);

// Winter: fresh snow in soft drifts, blue in their hollows, glittering close
// by; over water ice, swept bare in places, with cracks running through it.
vec3 winterGround(vec2 map, float pixelM, float water)
{
    vec2 warp = vec2(valueNoise(map / 13.0 + 3.1), valueNoise(map / 13.0 + 8.7)) - 0.5;
    float big = 0.65 * valueNoise((map + warp * 14.0) / 38.0) + 0.35 * valueNoise((map + warp * 6.0) / 12.0 + 5.3);
    float small = valueNoise((map + warp * 5.0) / vec2(6.5, 3.2) + 21.0);
    vec3 painted = kSnow * mix(0.955, 1.02, smoothstep(0.35, 0.65, big));
    painted = mix(painted, painted * vec3(0.86, 0.91, 0.99), smoothstep(0.6, 0.74, small) * (1.0 - smoothstep(1.5, 5.0, pixelM)));
    float glitter = step(0.985, hash12(floor(map / 0.07))) * (1.0 - smoothstep(0.02, 0.05, pixelM));
    painted += 0.07 * glitter;
    if (water > 0.0) {
        vec3 ice = mix(vec3(0.5, 0.7, 0.82), vec3(0.62, 0.8, 0.88), valueNoise(map / 21.0 + 4.0));
        float line = abs(valueNoise((map + warp * 9.0) / 9.0 + 31.0) - 0.5);
        float crackShown = 1.0 - smoothstep(0.3, 1.6, pixelM);
        ice = mix(ice, vec3(0.88, 0.95, 0.99), (1.0 - smoothstep(0.004, 0.012 + fwidth(line), line)) * crackShown * 0.8);
        // Snow blown over it in long drifts.
        float drifted = paintedStep(0.52, 0.6 * valueNoise((map + warp * 20.0) / vec2(46.0, 17.0) + 61.0) + 0.4 * valueNoise(map / vec2(13.0, 5.0) + 71.0));
        painted = mix(painted, ice, water * (1.0 - drifted));
    }
    return painted;
}
