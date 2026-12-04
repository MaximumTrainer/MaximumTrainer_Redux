#version 440
layout(location = 0) in float vScreenY;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
void main()
{
    // Sky down to the horizon, the haze of the land beyond the map below it.
    if (vScreenY >= frame.skyBand.x) {
        fragColour = vec4(frame.hazeColour.rgb, 1.0);
        return;
    }
    float t = clamp((vScreenY - frame.skyBand.y) / max(frame.skyBand.x - frame.skyBand.y, 0.0001), 0.0, 1.0);
    fragColour = vec4(mix(frame.skyTop.rgb, frame.skyHorizon.rgb, t), 1.0);
}
