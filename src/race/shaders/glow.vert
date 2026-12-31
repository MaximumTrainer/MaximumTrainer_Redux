#version 440
layout(location = 0) in vec3 position;   // the square's corner, -1..1 in x and y
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 prop;       // a light: map metres east, north; ground elevation; kind
layout(location = 4) in float rise;      // and how high over that ground, but for a street lamp
layout(location = 0) out vec2 vCorner;
layout(location = 1) out float vStrength;
layout(location = 2) flat out float vBeam;
#include "frame.glsl"

// Of GpuShapes' prop kinds: 1 a street lamp, 101 a tunnel's lamp, 102 a
// lighthouse's lantern, 103 one of its beams (the second a half turn on).
// A light is a square facing you, a couple of metres across near by and never
// smaller than a few pixels far off; a beam a long one turned about its own length.
void main()
{
    float kind = floor(prop.w + 0.001);
    bool street = kind < 100.5, tunnel = kind == 101.0;
    float night = frame.grade.y;
    float rangeM = street ? 450.0 : tunnel ? 300.0 : 5000.0;
    float distance = length(prop.xy - frame.originEye.zw);
    vBeam = kind == 103.0 ? 1.0 : 0.0;
    vCorner = position.xy;
    if ((night < 0.01 && !tunnel) || distance > rangeM) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vStrength = 0.0;
        return;
    }
    vec3 head = lampHead(vec4(prop.xyz, 1.0));
    if (!street)
        head.y += rise - kLampHeadM;
    vStrength = (tunnel ? 0.55 + 0.45 * night : night) * (1.0 - smoothstep(0.6 * rangeM, rangeM, distance));
    const float kTurnSec = 12.0;
    float turned = 6.2832 * (fract(frame.wind.x / kTurnSec) + (prop.w - kind));
    vec3 along = vec3(cos(turned), 0.0, sin(turned));
    vec3 world;
    if (vBeam > 0.5) {
        const float kBeamM = 420.0;
        float out1 = 0.5 * (position.x + 1.0);
        vec3 middle = head + along * (1.2 + kBeamM * out1);
        vec3 across = cross(along, normalize(frame.eyeWorld.xyz - middle));
        world = middle + across / max(length(across), 0.05) * position.y * (1.6 + 24.0 * out1);
    } else {
        // A lantern flashes as a beam sweeps over you.
        vec2 toEye = normalize(frame.eyeWorld.xz - head.xz + vec2(1e-3));
        float flash = kind == 102.0 ? pow(abs(dot(along.xz, toEye)), 60.0) : 0.0;
        float leastM = tunnel ? 1.1 : street ? 1.4 : 7.0 + 12.0 * flash;
        float radius = max(leastM, distance * frame.props.y * (kind == 102.0 ? 16.0 + 16.0 * flash : 7.0));
        vStrength *= kind == 102.0 ? 4.0 + 4.0 * flash : 1.0;
        world = head + frame.cameraRight.xyz * position.x * radius + frame.cameraUp.xyz * position.y * radius;
    }
    gl_Position = frame.viewProjection * vec4(world, 1.0);
}
