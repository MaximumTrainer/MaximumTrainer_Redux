#version 440
layout(location = 0) in vec2 corner;     // -0.5..0.5 across, 0..1 up
layout(location = 1) in vec4 tree;       // map metres east, north; ground elevation; height in metres
layout(location = 2) in float picture;
layout(location = 0) out vec2 vUv;
layout(location = 1) out float vDistance;
#include "frame.glsl"
void main()
{
    int index = int(picture + 0.5);
    vec2 fromEye = tree.xy - frame.originEye.zw;
    float distance = length(fromEye);
    float up = (tree.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 foot = vec3(tree.x - frame.originEye.x, up, -(tree.y - frame.originEye.y));
    float width = tree.w * frame.treeShape[index].x;
    vec3 position = foot + frame.cameraRight.xyz * (corner.x * width) + vec3(0.0, corner.y * tree.w, 0.0);
    gl_Position = distance > frame.cameraRight.w ? vec4(2.0, 2.0, 2.0, 1.0) : frame.viewProjection * vec4(position, 1.0);
    vec4 rect = frame.treeRect[index];
    vUv = vec2(mix(rect.x, rect.z, corner.x + 0.5), mix(rect.w, rect.y, corner.y));
    vDistance = distance;
}
