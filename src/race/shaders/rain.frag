#version 440
layout(location = 0) in float vScreenY;
layout(location = 1) in vec2 vScreen;
layout(location = 0) out vec4 fragColour;
#include "frame.glsl"
#include "noise.glsl"

// Light rain over the view: thin pale streaks in four layers, nearer ones
// longer, faster and fewer (the last a fine far-off veil), slanting with the wind.
void main()
{
    vec2 at = vec2(vScreen.x * frame.cameraForward.w, vScreen.y);
    float seconds = frame.wind.x;
    float streaks = 0.0;
    for (int layer = 0; layer < 4; ++layer) {
        float depth = float(layer);
        float columns = 70.0 + 50.0 * depth;
        float across = at.x * columns + at.y * columns * (0.1 + 0.05 * frame.wind.y);
        float column = floor(across);
        float within = fract(across) - 0.5;
        float down = fract(at.y * (1.4 + 0.6 * depth) - seconds * (2.4 - 0.5 * depth) + hash12(vec2(column, depth + 3.0)));
        float length = 0.16 - 0.04 * depth;
        float falling = step(hash12(vec2(column, depth + 11.0)), 0.3 - 0.06 * depth);
        float streak = falling * (1.0 - smoothstep(0.03, 0.12, abs(within))) * smoothstep(0.0, 0.03, down)
            * (1.0 - smoothstep(length * 0.7, length, down));
        streaks = max(streaks, streak * (layer == 3 ? 0.3 : 0.55 - 0.13 * depth));
    }
    float alpha = streaks * 0.4 * frame.weather.y;
    fragColour = vec4(vec3(0.86, 0.89, 0.93) * alpha, alpha);
}
