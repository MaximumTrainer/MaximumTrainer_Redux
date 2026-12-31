#version 440
layout(location = 0) in float vScreenY;
layout(location = 1) in vec2 vScreen;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "noise.glsl"

// How much of an ellipse covers this point, softened over a pixel's width.
float cover(vec2 point, vec4 ellipse, float pixelDeg)
{
    vec2 scaled = (point - ellipse.xy) / ellipse.zw;
    float reach = length(scaled);
    float soft = pixelDeg / max(min(ellipse.z, ellipse.w), 0.001);
    return 1.0 - smoothstep(1.0 - soft, 1.0 + soft, reach);
}

// Value noise round the horizon: \a cells across the full circle of
// azimuth, so it meets itself with no seam behind you.
float horizonNoise(float azimuth, float y, float cells)
{
    float x = (azimuth + 180.0) / 360.0 * cells;
    float cell = floor(x);
    vec2 within = vec2(fract(x), fract(y));
    within = within * within * (3.0 - 2.0 * within);
    float row = floor(y);
    float next = mod(cell + 1.0, cells);
    return mix(mix(hash12(vec2(cell, row)), hash12(vec2(next, row)), within.x),
               mix(hash12(vec2(cell, row + 1.0)), hash12(vec2(next, row + 1.0)), within.x), within.y);
}

void main()
{
    vec2 ndc = vec2(2.0 * vScreen.x - 1.0, 1.0 - 2.0 * vScreen.y);
    vec3 right = normalize(cross(frame.cameraForward.xyz, frame.cameraUp.xyz));
    vec3 look = normalize(frame.cameraForward.xyz + right * (ndc.x * frame.cameraUp.w * frame.cameraForward.w)
                          + frame.cameraUp.xyz * (ndc.y * frame.cameraUp.w));
    float elevation = degrees(asin(clamp(look.y, -1.0, 1.0)));
    // Below the horizon, the haze of the land beyond the map: the sky fades
    // into it, or from a mountain top it began at a line, like a sea.
    const float kIntoHazeDeg = 2.5;
    if (elevation < -kIntoHazeDeg) {
        fragColour = vec4(frame.hazeColour.rgb, 1.0);
        return;
    }
    float azimuth = degrees(atan(look.x, -look.z));
    float pixelDeg = max(fwidth(elevation), 0.0005);
    float golden = frame.grade.x;
    float sunUp = frame.sun.w;

    // A painted sky, graded by how high you look rather than where on the
    // screen: the deep blue holds most of the way down, then a quick bright
    // band at the horizon, warmer and brighter on the sun's side.
    vec3 sunFlat = normalize(vec3(frame.sun.x, 0.0, frame.sun.z) + vec3(0.0001, 0.0, 0.0));
    vec3 lookFlat = normalize(vec3(look.x, 0.0, look.z) + vec3(0.0001, 0.0, 0.0));
    float sunward = 0.5 + 0.5 * dot(sunFlat, lookFlat);
    float height = clamp(elevation / 38.0, 0.0, 1.0);
    float toHorizon = pow(1.0 - height, 2.6);
    vec3 horizon = mix(frame.skyHorizon.rgb * vec3(0.95, 0.97, 1.03), frame.skyHorizon.rgb * vec3(1.04, 1.02, 0.97),
                       sunward * sunUp);
    vec3 colour = mix(frame.skyTop.rgb, horizon, toHorizon);
    // A warm haze low on the sky, warmest under the sun.
    float low = 1.0 - smoothstep(0.0, 14.0, elevation);
    vec3 warmHaze = mix(frame.skyHorizon.rgb, frame.sunColour.rgb, 0.35) * vec3(1.06, 1.0, 0.9);
    colour = mix(colour, warmHaze, low * low * (0.25 + 0.45 * sunward * sunward) * sunUp);
    // Opposite a low sun, a pink band over a cooler blue one (the Earth's shadow).
    float antiSun = (1.0 - sunward) * golden * sunUp;
    float belt = smoothstep(3.0, 7.0, elevation) * (1.0 - smoothstep(9.0, 18.0, elevation));
    colour = mix(colour, colour * vec3(0.86, 0.9, 1.02), antiSun * (1.0 - smoothstep(1.0, 4.0, elevation)) * 0.8);
    colour = mix(colour, mix(colour, vec3(1.0, 0.74, 0.78), 0.45), antiSun * belt);
    // Long thin brush strokes of high haze low on the sky, crisp-edged as paint.
    if (elevation > 1.5 && elevation < 16.0) {
        float strokes = horizonNoise(azimuth, elevation * 0.9, 32.0) * 0.7 + horizonNoise(azimuth, elevation * 2.3 + 7.0, 90.0) * 0.3;
        float stroke = smoothstep(0.6 - pixelDeg, 0.6 + pixelDeg, strokes) * smoothstep(1.5, 4.0, elevation)
            * (1.0 - smoothstep(8.0, 16.0, elevation));
        vec3 strokeColour = mix(frame.cloudTop.rgb, frame.sunColour.rgb, 0.3 + 0.4 * golden);
        colour = mix(colour, strokeColour, stroke * 0.22 * (0.6 + 0.4 * sunward));
    }

    // Northern lights over the snow on a clear night: slow green curtains, violet at their tops.
    float aurora = frame.birds.w * (1.0 - sunUp) * frame.grade.y * (1.0 - frame.weather.w);
    if (aurora > 0.01 && elevation > 0.0) {
        float drift = frame.wind.x * 0.06;
        for (int curtain = 0; curtain < 2; ++curtain) {
            float side = float(curtain);
            float sway = 3.5 * sin(radians(azimuth * 3.0) + drift + side * 2.1) + 2.5 * sin(radians(azimuth * 8.0) - drift * 1.7 + side);
            float above = elevation - (9.0 + 7.0 * side + sway);
            float tall = 13.0 + 5.0 * horizonNoise(azimuth, drift + side * 5.0, 24.0);
            float body = smoothstep(-1.2, 0.6, above) * exp(-max(above, 0.0) / tall * 2.2);
            float rays = 0.45 + 0.55 * horizonNoise(azimuth, drift * 2.0 + side * 9.0, 150.0);
            float reach = smoothstep(0.3, 0.7, horizonNoise(azimuth, drift * 0.5 + side * 3.0, 9.0));
            vec3 light = mix(vec3(0.16, 0.95, 0.55), vec3(0.55, 0.3, 0.9), smoothstep(0.25, 1.1, above / tall));
            colour += light * body * rays * reach * (0.8 - 0.3 * side) * aurora;
        }
    }

    float apart = degrees(acos(clamp(dot(look, frame.sun.xyz), -1.0, 1.0)));
    if (sunUp > 0.5) {
        // A wide soft glow round the sun, a faint painted halo, the bright disc.
        colour += frame.sunColour.rgb * 0.22 * exp(-apart / 18.0);
        colour += frame.sunColour.rgb * 0.07 * exp(-pow((apart - 6.5) / 1.1, 2.0));
        const float kDiscDeg = 1.4;
        float glow = max(0.0, 1.0 - apart / (7.0 * kDiscDeg)) * 0.59;
        colour = mix(colour, frame.sunColour.rgb, glow);
        colour = mix(colour, frame.sunColour.rgb, 1.0 - smoothstep(kDiscDeg - pixelDeg, kDiscDeg + pixelDeg, apart));
    }

    // Cartoon clouds: each puff lit on the side facing the sun, a cooler
    // shade on the other, a hard edge between; warm tops and pink
    // undersides when the sun is low, and a brighter rim near it.
    float sunElevation = degrees(asin(clamp(frame.sun.y, -1.0, 1.0)));
    float sunAzimuth = degrees(atan(frame.sun.x, -frame.sun.z));
    vec3 litTop = mix(frame.cloudTop.rgb, frame.cloudTop.rgb * frame.sunColour.rgb * 1.08, 0.7 * golden);
    vec3 under = mix(frame.cloudUnder.rgb, frame.cloudUnder.rgb * vec3(1.1, 0.82, 0.9), 0.6 * golden * sunUp);
    float nearSun = exp(-apart / 12.0) * sunUp;
    float narrowed = cos(radians(elevation));
    for (int cloud = 0; cloud < 18; ++cloud) {
        vec4 box = frame.clouds[cloud];
        if (abs(elevation - box.y) > box.w)
            continue;
        float across = (mod(azimuth - box.x + 540.0, 360.0) - 180.0) * narrowed;
        vec2 point = vec2(across, elevation - box.y);
        if (abs(point.x) > box.z)
            continue;
        vec2 sunPoint = vec2((mod(sunAzimuth - box.x + 540.0, 360.0) - 180.0) * narrowed, sunElevation - box.y);
        vec2 toSun = normalize(mix(vec2(0.0, 1.0), normalize(sunPoint + vec2(0.0, 0.001)), 0.55 * sunUp));
        colour = mix(colour, under, 0.8 * cover(point, frame.puffs[cloud * 6], pixelDeg));
        float puff = 0.0;
        float lit = 0.0;
        for (int part = 1; part < 6; ++part) {
            vec4 ellipse = frame.puffs[cloud * 6 + part];
            float inside = cover(point, ellipse, pixelDeg);
            float facing = dot((point - ellipse.xy) / max(ellipse.zw, vec2(0.001)), toSun);
            float soft = pixelDeg / max(min(ellipse.z, ellipse.w), 0.001);
            float sunny = smoothstep(-0.25 - soft, -0.25 + soft, facing);
            if (inside > puff - 0.001) {
                lit = mix(lit, sunny, inside);
                puff = max(puff, inside);
            }
        }
        vec3 shaded = mix(under, litTop, 0.45);
        vec3 cloudColour = mix(shaded, litTop, lit) + frame.sunColour.rgb * 0.25 * nearSun;
        colour = mix(colour, cloudColour, 0.92 * puff);
    }
    colour = mix(colour, frame.hazeColour.rgb, smoothstep(0.0, kIntoHazeDeg, -elevation));
    fragColour = vec4(colour, 1.0);
}
