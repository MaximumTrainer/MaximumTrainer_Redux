#version 440
layout(location = 0) in float vScreenY;
layout(location = 1) in vec2 vScreen;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"

// How much of an ellipse covers this point, softened over a pixel's width.
float cover(vec2 point, vec4 ellipse, float pixelDeg)
{
    vec2 scaled = (point - ellipse.xy) / ellipse.zw;
    float reach = length(scaled);
    float soft = pixelDeg / max(min(ellipse.z, ellipse.w), 0.001);
    return 1.0 - smoothstep(1.0 - soft, 1.0 + soft, reach);
}

float segmentDistance(vec2 point, vec2 from, vec2 to)
{
    vec2 along = to - from;
    float share = clamp(dot(point - from, along) / dot(along, along), 0.0, 1.0);
    return length(point - from - along * share);
}

// Gulls: three loose flocks wheeling slowly round the sky, wings beating
// then gliding. Distances in degrees of sky.
float birds(float azimuth, float elevation, float pixelDeg)
{
    float seconds = frame.wind.x;
    float most = 0.0;
    for (int bird = 0; bird < 12; ++bird) {
        float flock = float(bird / 4);
        float own = float(bird);
        float centre = flock * 120.0 + 35.0 + 18.0 * sin(seconds * 0.021 + flock * 2.0);
        float circle = seconds * (0.09 + 0.02 * flock) + own * 1.7;
        float atAzimuth = centre + 6.0 * cos(circle) + 3.0 * sin(own * 2.3);
        float atElevation = 4.0 + 1.5 * flock + 1.5 * sin(circle) + 1.0 * cos(own * 1.9);
        float span = 0.9 + 0.35 * fract(own * 0.37);
        vec2 point = vec2((mod(azimuth - atAzimuth + 540.0, 360.0) - 180.0) * cos(radians(elevation)), elevation - atElevation);
        if (abs(point.x) > 2.0 * span || abs(point.y) > 2.0 * span)
            continue;
        float beat = sin(seconds * 7.0 + own * 2.1);
        float flapping = step(0.0, sin(seconds * 0.6 + own));   // flap a while, then glide
        float lift = mix(0.15, beat * 0.45, flapping) * span;
        vec2 elbow = vec2(0.45 * span, 0.18 * span + lift * 0.5);
        vec2 tip = vec2(span, -0.05 * span + lift);
        vec2 mirrored = vec2(abs(point.x), point.y);
        float distance = min(segmentDistance(mirrored, vec2(0.0), elbow), segmentDistance(mirrored, elbow, tip));
        float thick = max(0.09 * span, 0.7 * pixelDeg);
        most = max(most, 1.0 - smoothstep(thick - pixelDeg, thick + pixelDeg, distance));
    }
    return most;
}

void main()
{
    // Sky down to the horizon, the haze of the land beyond the map below it.
    if (vScreenY >= frame.skyBand.x) {
        fragColour = vec4(frame.hazeColour.rgb, 1.0);
        return;
    }
    float t = clamp((vScreenY - frame.skyBand.y) / max(frame.skyBand.x - frame.skyBand.y, 0.0001), 0.0, 1.0);
    // Painted sky: the deep blue holds most of the way down, then a quick bright band at the horizon.
    vec3 colour = mix(frame.skyTop.rgb, frame.skyHorizon.rgb, t * t * (1.6 - 0.6 * t));

    vec2 ndc = vec2(2.0 * vScreen.x - 1.0, 1.0 - 2.0 * vScreen.y);
    vec3 right = normalize(cross(frame.cameraForward.xyz, frame.cameraUp.xyz));
    vec3 look = normalize(frame.cameraForward.xyz + right * (ndc.x * frame.cameraUp.w * frame.cameraForward.w)
                          + frame.cameraUp.xyz * (ndc.y * frame.cameraUp.w));
    float elevation = degrees(asin(clamp(look.y, -1.0, 1.0)));
    float azimuth = degrees(atan(look.x, -look.z));
    float pixelDeg = max(fwidth(elevation), 0.0005);

    // A warm haze low on the sky, warmest under the sun.
    vec3 sunFlat = normalize(vec3(frame.sun.x, 0.0, frame.sun.z) + vec3(0.0001, 0.0, 0.0));
    vec3 lookFlat = normalize(vec3(look.x, 0.0, look.z) + vec3(0.0001, 0.0, 0.0));
    float sunward = 0.5 + 0.5 * dot(sunFlat, lookFlat);
    float low = 1.0 - smoothstep(0.0, 14.0, elevation);
    vec3 warmHaze = mix(frame.skyHorizon.rgb, frame.sunColour.rgb, 0.35) * vec3(1.06, 1.0, 0.9);
    colour = mix(colour, warmHaze, low * low * (0.25 + 0.45 * sunward * sunward) * frame.sun.w);
    if (frame.sun.w > 0.5) {
        float apart = degrees(acos(clamp(dot(look, frame.sun.xyz), -1.0, 1.0)));
        // A wide soft glow round the sun under the bright one.
        colour += frame.sunColour.rgb * 0.22 * exp(-apart / 18.0);
        const float kDiscDeg = 1.4;
        float glow = max(0.0, 1.0 - apart / (7.0 * kDiscDeg)) * 0.59;
        colour = mix(colour, frame.sunColour.rgb, glow);
        colour = mix(colour, frame.sunColour.rgb, 1.0 - smoothstep(kDiscDeg - pixelDeg, kDiscDeg + pixelDeg, apart));
    }

    for (int cloud = 0; cloud < 18; ++cloud) {
        vec4 box = frame.clouds[cloud];
        float across = (mod(azimuth - box.x + 540.0, 360.0) - 180.0) * cos(radians(elevation));
        vec2 point = vec2(across, elevation - box.y);
        if (abs(point.x) > box.z || abs(point.y) > box.w)
            continue;
        colour = mix(colour, frame.cloudUnder.rgb, 0.8 * cover(point, frame.puffs[cloud * 6], pixelDeg));
        // Cartoon puffs: each lit on its upper side, a cooler shade under it, a hard edge between.
        float puff = 0.0;
        float lit = 0.0;
        for (int part = 1; part < 6; ++part) {
            vec4 ellipse = frame.puffs[cloud * 6 + part];
            float inside = cover(point, ellipse, pixelDeg);
            float up = (point.y - ellipse.y) / max(ellipse.w, 0.001);
            float soft = pixelDeg / max(ellipse.w, 0.001);
            float sunny = smoothstep(-0.25 - soft, -0.25 + soft, up);
            if (inside > puff - 0.001) {
                lit = mix(lit, sunny, inside);
                puff = max(puff, inside);
            }
        }
        vec3 shaded = mix(frame.cloudUnder.rgb, frame.cloudTop.rgb, 0.45);
        colour = mix(colour, mix(shaded, frame.cloudTop.rgb, lit), 0.92 * puff);
    }
    colour = mix(colour, vec3(0.2, 0.23, 0.3), 0.85 * birds(azimuth, elevation, pixelDeg));
    fragColour = vec4(colour, 1.0);
}
