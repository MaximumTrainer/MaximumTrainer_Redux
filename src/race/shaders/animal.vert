#version 440
layout(location = 0) in vec3 position;   // the animal's own metres: x to its right, y up from its feet, z to its nose
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;     // alpha: part * 16 (0 body, 1 head, 2 tail) after species * 64; white takes the coat
layout(location = 3) in vec4 home;       // map metres east, north; ground elevation; species + its own seed (fraction)
layout(location = 4) in vec4 coat;       // alpha below 0.9: patched black and white
layout(location = 5) in vec2 slope;      // the ground's rise a metre east and north there
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"
// Cows, sheep and goats out in the fields: wandering a few metres about
// their spot, heads down grazing most of the time, now and then looking up,
// tails swishing.
const float kShownM = 260.0;
const vec3 kNecks[3] = vec3[3](vec3(0.0, 1.15, 0.72), vec3(0.0, 0.78, 0.45), vec3(0.0, 0.74, 0.4));
const vec3 kTails[3] = vec3[3](vec3(0.0, 1.22, -0.74), vec3(0.0, 0.8, -0.5), vec3(0.0, 0.78, -0.44));

void hide()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vColour = vec3(0.0);
    vDistance = 0.0;
    vSunMap = kNoSunMap;
}

vec2 wander(float seconds, float seed)
{
    return vec2(sin(seconds * 0.021 + seed * 17.0) * 2.2 + sin(seconds * 0.047 + seed * 5.0) * 0.6,
                cos(seconds * 0.017 + seed * 11.0) * 2.2 + cos(seconds * 0.039 + seed * 3.0) * 0.6);
}

vec3 pitched(vec3 point, vec3 pivot, float angle)
{
    vec2 yz = point.yz - pivot.yz;
    yz = mat2(cos(angle), sin(angle), -sin(angle), cos(angle)) * yz;
    return vec3(point.x, pivot.y + yz.x, pivot.z + yz.y);
}

void main()
{
    int species = int(floor(home.w));
    float seed = fract(home.w);
    float code = floor(colour.a * 255.0 + 0.5);
    int part = int(floor(mod(code, 64.0) / 16.0));
    float seconds = frame.wind.x;
    vec2 here = home.xy + wander(seconds, seed);
    vec2 fromEyeAt = here - frame.originEye.zw;
    if (length(fromEyeAt) > kShownM) {
        hide();
        return;
    }
    vec2 walk = wander(seconds + 2.0, seed) - wander(seconds, seed);
    vec2 heading = normalize(walk + 0.01 * vec2(sin(seed * 40.0), cos(seed * 40.0)));
    vec2 right = vec2(heading.y, -heading.x);

    vec3 body = position;
    vec3 bodyNormal = normal;
    if (part == 1) {
        // Grazing most of the time, head down; now and then up to look round, chewing.
        float grazing = smoothstep(-0.3, 0.1, sin(seconds * 0.13 + seed * 23.0));
        float chew = 0.04 * sin(seconds * 6.0 + seed * 9.0) * grazing;
        float angle = 0.85 * grazing + chew - 0.12 * (1.0 - grazing) * sin(seconds * 0.7 + seed);
        body = pitched(body, kNecks[species], angle);
        bodyNormal = pitched(normal, vec3(0.0), angle);
    } else if (part == 2) {
        float swish = 0.45 * sin(seconds * 2.3 + seed * 13.0) * step(0.2, sin(seconds * 0.4 + seed * 7.0));
        vec3 root = kTails[species];
        vec2 xz = body.xz - root.xz;
        xz = mat2(cos(swish), -sin(swish), sin(swish), cos(swish)) * xz;
        body.xz = root.xz + xz;
    }
    vec2 placed = here + right * body.x + heading * body.z;
    vec2 eyeTo = placed - frame.originEye.zw;
    float up = (home.z + dot(slope, here - home.xy) - frame.params.x) * frame.params.y - dot(eyeTo, eyeTo) / (2.0 * frame.params.z) + body.y;
    vec3 world = vec3(placed.x - frame.originEye.x, up, -(placed.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vec2 normalMap = right * bodyNormal.x + heading * bodyNormal.z;
    vec3 worldNormal = normalize(vec3(normalMap.x, bodyNormal.y, -normalMap.y));
    vec3 painted = colour.rgb;
    if (min(painted.r, min(painted.g, painted.b)) > 0.99) {
        painted = coat.rgb;
        // A black and white cow: big soft-edged patches.
        if (coat.a < 0.9) {
            vec3 cell = floor(position * vec3(2.2, 2.4, 1.7) + seed * 31.0);
            float blotch = fract(sin(dot(cell, vec3(12.9898, 78.233, 37.719))) * 43758.5453);
            painted = blotch < 0.45 ? vec3(0.13, 0.12, 0.12) : painted;
        }
    }
    vColour = toonColour(painted) * toonLight(worldNormal);
    vDistance = length(fromEyeAt);
    vSunMap = sunMapPoint(world, 0.3);
}
