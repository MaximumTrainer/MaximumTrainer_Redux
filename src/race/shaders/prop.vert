#version 440
layout(location = 0) in vec3 position;   // the post's or lamp's own metres
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 prop;       // map metres east, north; ground elevation; kind (0 a post, 1 a lamp)
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
#include "frame.glsl"

float hash(vec2 point)
{
    return fract(sin(dot(point, vec2(12.9898, 78.233))) * 43758.5453);
}

void main()
{
    vec2 fromEye = prop.xy - frame.originEye.zw;
    float distance = length(fromEye);
    if (distance > frame.props.x) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        return;
    }
    float yaw = hash(prop.xy) * 6.2832;
    mat2 turn = mat2(cos(yaw), sin(yaw), -sin(yaw), cos(yaw));
    // Never thinner than a pixel and a bit, so far posts do not flicker away.
    float thinnest = prop.w > 0.5 ? 0.15 : 0.1;
    float widen = max(1.0, 1.2 * max(distance, 1.0) * frame.props.y / thinnest);
    vec2 across = turn * position.xz * widen;
    vec2 flatNormal = turn * normal.xz;
    float up = (prop.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 foot = vec3(prop.x - frame.originEye.x, up, -(prop.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(foot + vec3(across.x, position.y, across.y), 1.0);
    vec3 turned = normalize(vec3(flatNormal.x, normal.y, flatNormal.y));
    vec3 sun = normalize(vec3(-0.45, 0.77, -0.45));
    float light = 0.42 + 0.18 * (0.5 + 0.5 * turned.y) + 0.5 * max(dot(turned, sun), 0.0);
    vColour = colour.rgb * (0.25 + light);   // painted white, bright even in shade
    vDistance = distance;
}
