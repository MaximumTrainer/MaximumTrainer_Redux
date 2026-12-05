#version 440
layout(location = 0) in vec3 position;   // the gull's own metres: x to its right wing, y up, z to its beak
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
#include "frame.glsl"
#include "toon.glsl"

// Gulls as in a cel-shaded sea game: white, black wing tips, a yellow beak,
// wheeling in small flocks over the land round you, gliding and now and then
// beating their wings. Each instance is one gull: nine squares of the map
// round you, four gulls in each that has a flock.
const float kSquareM = 90.0;
const int kGullsPerFlock = 4;

float hash(vec2 point)
{
    return fract(sin(dot(point, vec2(12.9898, 78.233))) * 43758.5453);
}

void hide()
{
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vColour = vec3(0.0);
    vDistance = 0.0;
}

void main()
{
    int flock = gl_InstanceIndex / kGullsPerFlock;
    float own = float(gl_InstanceIndex % kGullsPerFlock);
    vec2 square = floor(frame.originEye.zw / kSquareM) + vec2(float(flock % 3) - 1.0, float(flock / 3) - 1.0);
    if (hash(square) > 0.6) {
        hide();
        return;
    }
    float seconds = frame.wind.x;
    vec2 centre = (square + 0.25 + 0.5 * vec2(hash(square + 1.3), hash(square + 7.1))) * kSquareM;
    float turnWay = hash(square + 3.3) > 0.5 ? 1.0 : -1.0;
    float radius = 12.0 + 12.0 * hash(square + 5.9) + 3.0 * own;
    float angle = turnWay * seconds * (5.5 / radius) + own * 0.9 + hash(square) * 6.28;
    vec2 map = centre + radius * vec2(cos(angle), sin(angle));
    vec2 heading = turnWay * vec2(-sin(angle), cos(angle));
    float height = 8.0 + 7.0 * hash(square + 9.4) + 2.0 * own + 1.5 * sin(seconds * 0.4 + own);

    // Wings: a beat for a few seconds, then a long glide with them held a little up.
    float beating = smoothstep(0.55, 0.75, sin(seconds * 0.35 + own * 1.7 + hash(square) * 6.0));
    float beat = sin(seconds * 9.0 + own * 2.0);
    float shoulder = mix(0.12, 0.55 * beat, beating);
    float elbow = mix(-0.1, 0.35 * beat, beating);
    vec3 body = position;
    float reach = abs(position.x);
    float side = sign(position.x);
    if (reach > 0.06) {
        float inner = min(reach, 0.45) - 0.06;
        vec2 bent = vec2(0.06 + inner * cos(shoulder), inner * sin(shoulder));
        if (reach > 0.45)
            bent += (reach - 0.45) * vec2(cos(shoulder + elbow), sin(shoulder + elbow));
        body.x = side * bent.x;
        body.y += bent.y;
    }
    // Banked into the turn.
    float bank = -turnWay * 0.35;
    body.xy = mat2(cos(bank), sin(bank), -sin(bank), cos(bank)) * body.xy;
    const float kSize = 2.4;
    body *= kSize;
    vec2 right = vec2(heading.y, -heading.x);
    vec2 placed = map + right * body.x + heading * body.z;
    vec2 fromEye = placed - frame.originEye.zw;
    vDistance = length(fromEye);
    if (vDistance > 420.0) {
        hide();
        return;
    }
    float up = height - dot(fromEye, fromEye) / (2.0 * frame.params.z) + body.y;
    vec3 world = vec3(placed.x - frame.originEye.x, up, -(placed.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vColour = toonColour(colour.rgb) * mix(0.82, 1.0, toonLight(normalize(vec3(0.0, 1.0, 0.0))).g);
}
