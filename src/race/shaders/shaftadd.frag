#version 440
layout(location = 0) in float vScreenY;
layout(location = 1) in vec2 vScreen;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "shafts.glsl"
layout(binding = 1) uniform sampler2D rays;
// The sunlit haze added onto the view, in the sun's colour, softened over
// the quarter-screen pixels it was worked out in.
void main()
{
    vec2 within = gl_FragCoord.xy * vec2(dFdx(vScreen.x), abs(dFdy(vScreen.y)));
    vec2 texel = 1.0 / vec2(textureSize(rays, 0));
    float air = 0.25 * (texture(rays, within + vec2(-0.75, -0.25) * texel).r + texture(rays, within + vec2(0.75, 0.25) * texel).r
                        + texture(rays, within + vec2(0.25, -0.75) * texel).r + texture(rays, within + vec2(-0.25, 0.75) * texel).r);
    float light = air * shaftPhase(dot(shaftLook(vScreen), normalize(frame.sun.xyz))) * shaftStrength();
    fragColour = vec4(frame.sunColour.rgb * vec3(1.0, 0.92, 0.78) * light * 0.38, 0.0);
}
