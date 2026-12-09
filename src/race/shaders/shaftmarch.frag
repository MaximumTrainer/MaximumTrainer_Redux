#version 440
layout(location = 0) in float vScreenY;
layout(location = 1) in vec2 vScreen;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shadow.glsl"
#include "shafts.glsl"
layout(binding = 1) uniform sampler2D standing;
// The share of the air along this pixel's ray, up to what it meets, that
// the sun reaches (shafts.glsl).
const int kSteps = 32;
void main()
{
    vec3 look = shaftLook(vScreen);
    vec3 forward = normalize(frame.cameraForward.xyz);
    float ahead = max(dot(look, forward), 0.05);
    float rayM = min(texelFetch(standing, ivec2(gl_FragCoord.xy), 0).r / ahead, kShaftReachM);
    // Each pixel starts a different fraction of a step along: grain, not bands.
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float stepM = rayM / float(kSteps);
    vec3 eye = shaftEye();
    float lit = 0.0;
    for (int at = 0; at < kSteps; ++at) {
        float alongM = (float(at) + jitter) * stepM;
        float viewDepth = alongM * ahead;
        int cascade = viewDepth < frame.cascadeFar.x ? 0 : viewDepth < frame.cascadeFar.y ? 1 : viewDepth < frame.cascadeFar.z ? 2 : 3;
        lit += cascadeLit(cascade, eye + look * alongM, 0.0);
    }
    fragColour = vec4(vec3(lit * stepM / kShaftReachM), 1.0);
}
