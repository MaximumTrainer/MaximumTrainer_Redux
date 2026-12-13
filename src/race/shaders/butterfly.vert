#version 440
layout(location = 0) in vec3 position;   // the butterfly's own metres: x to its right wing tip, z to its head
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;     // clear on the body
layout(location = 3) in vec4 home;       // map metres east, north; ground elevation; its own seed
layout(location = 4) in vec4 wings;      // the wings' colour
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"
// Butterflies over the flowers by the road: each wanders a couple of metres
// round its own drift, bobbing over the tufts, its wings beating fast.
const float kShownM = 60.0;
const float kScale = 2.6;   // a touch large, as a cartoon draws them
vec2 wander(float seconds, float seed)
{
    return vec2(sin(seconds * 0.53 + seed * 7.0) * 1.6 + sin(seconds * 1.37 + seed * 3.0) * 0.6,
                sin(seconds * 0.71 + seed * 11.0) * 1.6 + cos(seconds * 1.83 + seed * 5.0) * 0.6);
}
void main()
{
    float seconds = frame.wind.x;
    float seed = home.w;
    vec2 here = home.xy + wander(seconds, seed);
    vec2 fromEye = here - frame.originEye.zw;
    float distance = length(fromEye);
    // They keep to shelter under cloud, nearly half of them on a grey day,
    // and all of them in the rain (out again as a shower passes).
    float flying = 1.0 - max(frame.weather.y, 0.6 * frame.weather.w);
    if (distance > kShownM || fract(seed * 0.618) >= flying) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        vSunMap = kNoSunMap;
        return;
    }
    vec2 heading = normalize(wander(seconds + 0.1, seed) - wander(seconds, seed) + vec2(1e-4));
    vec2 right = vec2(heading.y, -heading.x);
    // The wings beat about their hinge on the body, from nearly flat to nearly closed.
    float beat = 0.5 + 0.5 * sin(seconds * 17.0 + seed * 20.0);
    float lift = 0.15 + 1.1 * beat;
    vec3 body = position;
    float reach = abs(position.x);
    if (reach > 0.001)
        body = vec3(sign(position.x) * reach * cos(lift), reach * sin(lift), position.z);
    body *= kScale;
    float height = 0.6 + 0.7 * (0.5 + 0.5 * sin(seconds * 0.9 + seed * 13.0)) + 0.06 * sin(seconds * 9.0 + seed) - 0.03 * beat;
    vec2 placed = here + right * body.x + heading * body.z;
    fromEye = placed - frame.originEye.zw;
    float up = (home.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z) + height + body.y;
    vec3 world = vec3(placed.x - frame.originEye.x, up, -(placed.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vSunMap = kNoSunMap;
    vec3 painted = colour.a < 0.5 ? vec3(0.12, 0.1, 0.09) : wings.rgb * (0.85 + 0.15 * beat);
    vColour = toonColour(painted);
    vDistance = distance;
}
