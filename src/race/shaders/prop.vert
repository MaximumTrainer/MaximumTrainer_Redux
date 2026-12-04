#version 440
layout(location = 0) in vec2 corner;     // -0.5..0.5 across, 0..1 up
layout(location = 1) in vec4 prop;       // map metres east, north; ground elevation; kind (0 a post, 1 a lamp)
layout(location = 0) out vec2 vLocal;    // metres from the middle, metres up
layout(location = 1) out float vDistance;
layout(location = 2) flat out float vKind;
layout(location = 3) out float vPixelM;  // metres one pixel spans there
#include "frame.glsl"
void main()
{
    vec2 fromEye = prop.xy - frame.originEye.zw;
    float distance = length(fromEye);
    float up = (prop.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 foot = vec3(prop.x - frame.originEye.x, up, -(prop.y - frame.originEye.y));
    bool lamp = prop.w > 0.5;
    float pixelM = max(distance, 1.0) * frame.props.y;
    // Never thinner than a pixel and a bit, as the CPU drew them.
    float width = max(lamp ? 0.44 : 0.1, 1.2 * pixelM);
    float height = lamp ? 4.9 : 1.0;
    vec3 position = foot + frame.cameraRight.xyz * (corner.x * width) + vec3(0.0, corner.y * height, 0.0);
    gl_Position = distance > frame.props.x ? vec4(2.0, 2.0, 2.0, 1.0) : frame.viewProjection * vec4(position, 1.0);
    vLocal = vec2(corner.x * width, corner.y * height);
    vDistance = distance;
    vKind = prop.w;
    vPixelM = pixelM;
}
