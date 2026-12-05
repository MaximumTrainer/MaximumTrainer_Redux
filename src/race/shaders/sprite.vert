#version 440
layout(location = 0) in vec3 corner;     // screen 0..1 (y down), depth in clip space
layout(location = 1) in vec2 atlasUv;    // its own place on the sprite atlas
layout(location = 0) out vec2 vUv;
#include "frame.glsl"
void main()
{
    gl_Position = frame.screen * vec4(corner.xy, 0.0, 1.0);
    gl_Position.z = corner.z * gl_Position.w;
    vUv = atlasUv;
}
