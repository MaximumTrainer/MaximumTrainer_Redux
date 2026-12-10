#version 440
layout(location = 0) in vec3 position;   // a leaf in its own x, z, the tip to +z
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 home;       // map metres east, north; ground elevation; a leaf: the crown's height, a petal: below 0
layout(location = 4) in vec4 tint;
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"
// Leaves fluttering down from the trees in the woods by the road, drifting
// with the wind and tumbling, then lying still on the ground a good while (till
// you have passed) before another falls; and in a gust a few petals lifted
// off a flower drift and carried along.
const float kShownM = 45.0;

void hide()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vColour = vec3(0.0);
    vDistance = 0.0;
    vSunMap = kNoSunMap;
}

void main()
{
    vec2 fromEyeAt = home.xy - frame.originEye.zw;
    if (length(fromEyeAt) > kShownM) {
        hide();
        return;
    }
    float seconds = frame.wind.x;
    float seed = fract(sin(dot(home.xy, vec2(12.9898, 78.233))) * 43758.5453);
    vec2 downwind = vec2(frame.wind.y, -frame.wind.z);
    vec2 across = vec2(downwind.y, -downwind.x);
    bool petal = home.w < 0.0;
    float heightM;
    vec2 drift;
    float size;
    float clock = seconds;   // what turns it: a leaf's stops when it lands
    float lying = 0.0;
    if (petal) {
        float cycleS = 14.0 + 8.0 * seed;
        float phase = fract(seconds / cycleS + seed);
        if (phase > 0.4) {
            hide();
            return;
        }
        float flight = phase / 0.4;
        heightM = 0.3 + 1.8 * sin(3.14159 * flight) * (0.6 + 0.4 * seed);
        drift = downwind * 9.0 * flight + across * 0.7 * sin(seconds * 1.7 + seed * 9.0);
        size = 0.1 * smoothstep(0.0, 0.08, flight) * (1.0 - smoothstep(0.9, 1.0, flight));
    } else {
        float cycleS = 30.0 + 20.0 * seed;
        float phase = fract(seconds / cycleS + seed);
        float falling = min(phase / 0.3, 1.0);
        // To the ground where it lands (tint alpha: that ground over the tree's foot, -4..4 m).
        heightM = mix(home.w, 0.03 + (tint.a - 0.5) * 8.0, falling);
        // Side to side as it falls, the swing dying away on the ground.
        float swing = (1.0 - step(1.0, falling)) * 0.9 * sin(seconds * 2.2 + seed * 11.0);
        drift = downwind * 4.5 * falling + across * swing;
        size = 0.22 * smoothstep(0.0, 0.02, phase) * (1.0 - smoothstep(0.97, 1.0, phase));
        clock = seconds - max(phase - 0.3, 0.0) * cycleS;
        lying = smoothstep(0.26, 0.3, phase);
    }
    // Tumbling: rocked side to side and turned about the upright.
    float spin = clock * (petal ? 4.0 : 2.4) + seed * 30.0;
    float roll = (petal ? 1.2 : 0.9) * sin(clock * 3.1 + seed * 7.0);
    vec3 own = vec3(position.x, position.z, 0.0) * size;
    own.xy = mat2(cos(roll), sin(roll), -sin(roll), cos(roll)) * own.xy;
    own.xz = mat2(cos(spin), sin(spin), -sin(spin), cos(spin)) * own.xz;
    // Settling flat as it lands, still at the heading it came down at.
    vec3 laid = vec3(position.x, 0.0, position.z) * size;
    laid.xz = mat2(cos(spin), sin(spin), -sin(spin), cos(spin)) * laid.xz;
    own = mix(own, laid, lying);
    vec2 placed = home.xy + drift + vec2(own.x, -own.z);
    vec2 eyeTo = placed - frame.originEye.zw;
    float up = (home.z - frame.params.x) * frame.params.y - dot(eyeTo, eyeTo) / (2.0 * frame.params.z) + heightM + own.y;
    vec3 world = vec3(placed.x - frame.originEye.x, up, -(placed.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vColour = toonColour(tint.rgb) * colour.rgb * mix(0.85, 1.0, toonLight(vec3(0.0, 1.0, 0.0)).g);
    vDistance = length(eyeTo);
    vSunMap = sunMapPoint(world, 0.1);
}
