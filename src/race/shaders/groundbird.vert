#version 440
layout(location = 0) in vec3 position;   // the gull's own metres (as gull.vert): x to its right wing, z to its beak
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 home;       // map metres east, north; ground elevation; its own seed
layout(location = 4) in vec4 slope;      // the ground's rise a metre east (x) and north (y), -1..1 as 0..1
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"
// Birds in the fields beside the road: pecking and hopping in the grass,
// then now and then a short bounding flight (a few flaps, a glide) to a new
// spot a few metres off. Plump songbirds inland (the gull's shape, its wings
// cut short and its body filled out), gulls by the sea (frame.birds.y 0).
const float kShownM = 70.0;
const float kRoamM = 5.0;
const float kFlyingShare = 0.3;
float hash(float value)
{
    return fract(sin(value * 12.9898) * 43758.5453);
}
vec2 spotAt(float seed, float visit)
{
    float key = seed * 17.0 + visit * 3.7;
    return home.xy + (vec2(hash(key), hash(key + 1.3)) - 0.5) * 2.0 * kRoamM;
}
void main()
{
    float seconds = frame.wind.x;
    float seed = home.w;
    bool gull = frame.birds.y < 0.5;
    float visitS = (gull ? 10.0 : 7.0) + fract(seed * 5.31) * 5.0;
    float visits = seconds / visitS + fract(seed * 1.73);
    float visit = floor(visits);
    float along = fract(visits);
    float flight = clamp((along - (1.0 - kFlyingShare)) / kFlyingShare, 0.0, 1.0);
    bool flying = flight > 0.0 && flight < 1.0;
    vec2 from = spotAt(seed, visit);
    vec2 to = spotAt(seed, visit + 1.0);
    vec2 here = mix(from, to, smoothstep(0.0, 1.0, flight));
    vec2 fromEyeAt = here - frame.originEye.zw;
    float fromEye = length(fromEyeAt);
    if (fromEye > kShownM) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        vSunMap = kNoSunMap;
        return;
    }
    float idleYaw = fract(seed * 3.17 + visit * 0.37) * 6.2832 + 0.6 * sin(seconds * 0.3 + seed);
    vec2 heading = flying ? normalize(to - from + vec2(1e-3)) : vec2(sin(idleYaw), cos(idleYaw));
    vec2 right = vec2(heading.y, -heading.x);

    vec3 body = position;
    float reach = abs(position.x);
    float side = sign(position.x);
    if (!gull) {
        // A songbird: wings a third of the gull's, a round body and a short tail.
        if (reach > 0.06)
            body.x = side * (0.06 + (reach - 0.06) * 0.32);
        else
            body.xy *= 1.9;
        body.z *= body.z < 0.0 ? 0.6 : 0.8;
        reach = abs(body.x);
    }
    if (flying) {
        // Bounding: a burst of wing beats, then a glide with the wings half folded.
        float flapping = step(0.0, sin(flight * 6.2832 * 2.0 + seed));
        float beat = sin(seconds * (gull ? 9.0 : 16.0) + seed * 9.0) * flapping;
        float shoulder = 0.45 * beat + 0.15 * (1.0 - flapping);
        if (reach > 0.06) {
            float spread = mix(0.6, 1.0, flapping);
            float inner = (reach - 0.06) * spread;
            body.x = side * (0.06 + inner * cos(shoulder));
            body.y += inner * sin(shoulder);
        }
    } else if (reach > 0.06) {
        // Folded along its sides.
        body.x = side * (0.06 + (reach - 0.06) * 0.2);
        body.y += 0.02;
        body.z -= (reach - 0.06) * 0.3;
    }
    float onGround = flying ? 0.0 : 1.0;
    float peck = smoothstep(0.75, 0.95, sin(seconds * 2.3 + seed * 5.0)) * onGround;
    float hop = max(0.0, sin(seconds * 9.0 + seed * 3.0)) * step(0.85, sin(seconds * 0.9 + seed * 2.0)) * onGround;
    float pitch = 0.5 * peck;
    body.yz = mat2(cos(pitch), -sin(pitch), sin(pitch), cos(pitch)) * body.yz;
    body *= gull ? 0.55 : 0.5;   // a touch large, as a cartoon draws them
    float arcM = sin(3.14159 * flight) * (gull ? 2.5 : 1.4) + (flying ? 0.15 * sin(flight * 6.2832 * 2.0 + seed) : 0.0);
    float liftM = (gull ? 0.1 : 0.06) + 0.1 * hop + arcM;
    vec2 placed = here + right * body.x + heading * body.z;
    vec2 eyeTo = placed - frame.originEye.zw;
    float groundM = home.z + dot(here - home.xy, slope.xy * 2.0 - 1.0);
    float up = (groundM - frame.params.x) * frame.params.y - dot(eyeTo, eyeTo) / (2.0 * frame.params.z) + liftM + body.y;
    vec3 world = vec3(placed.x - frame.originEye.x, up, -(placed.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vSunMap = kNoSunMap;
    vec3 feathers = colour.rgb;
    if (!gull) {
        // Warm brown back and wings, a buff breast, an orange-yellow beak.
        bool beak = colour.r > 0.9 && colour.b < 0.4;
        bool breast = position.y < -0.005 && abs(position.x) < 0.07;
        feathers = beak ? vec3(0.95, 0.7, 0.3) : breast ? vec3(0.86, 0.72, 0.55) : vec3(0.52, 0.38, 0.25);
    }
    vColour = toonColour(feathers) * mix(0.82, 1.0, toonLight(vec3(0.0, 1.0, 0.0)).g);
    vDistance = fromEye;
}
