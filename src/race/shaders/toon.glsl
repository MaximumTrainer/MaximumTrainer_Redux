// Toon light, the course's one lighting rule: a face is in the sun or in
// shade, with a narrow soft band between, and the sky a little brighter on
// faces turned up. Every shaded model (trees, posts, landmarks, buildings) uses
// it; the riders follow the same numbers on the CPU (toonLight()). In the golden
// hour the sun turns warm and the shade cooler (frame.grade.x). The light
// comes from the real sun (frame.toonSun).

// The shade is a cool, slightly blue tone rather than a darker copy.
vec3 toonLight(vec3 normal)
{
    float facing = dot(normal, frame.toonSun.xyz);
    // Under a grey sky the light is flat: both sides near the same.
    float overcast = frame.weather.w;
    float sunny = mix(smoothstep(0.02, 0.16, facing), 0.6, 0.85 * overcast);
    float sky = 0.5 + 0.5 * normal.y;
    // A brighter rim of the sunlit side, for the painted look.
    float glint = 0.08 * smoothstep(0.55, 0.85, facing) * (1.0 - overcast);
    float golden = frame.grade.x;
    vec3 shade = mix(vec3(0.6, 0.64, 0.76), vec3(0.5, 0.55, 0.78), 0.7 * golden) + 0.1 * sky;
    vec3 sun = vec3(1.0 + 0.06 * sky + glint) * mix(vec3(1.0), vec3(1.14, 1.0, 0.8), golden);
    return mix(shade, sun, sunny);
}

// The ground's light, for its slope: flat ground as it is, slopes turned
// to the sun a little brighter, those turned well away in the cool shade.
vec3 groundLight(vec3 normal)
{
    float flatFacing = max(frame.toonSun.y, 0.2);
    float facing = dot(normal, frame.toonSun.xyz) / flatFacing;
    float sunny = mix(smoothstep(0.3, 0.6, facing), 0.75, 0.85 * frame.weather.w);
    float golden = frame.grade.x;
    vec3 shade = mix(vec3(0.72, 0.76, 0.86), vec3(0.64, 0.69, 0.88), 0.7 * golden);
    vec3 sun = vec3(clamp(0.9 + 0.1 * facing, 0.9, 1.12)) * mix(vec3(1.0), vec3(1.07, 1.0, 0.9), golden);
    return mix(shade, sun, sunny);
}

// Colours a touch richer than they were given, as a painted scene.
vec3 toonColour(vec3 colour)
{
    float grey = dot(colour, vec3(0.299, 0.587, 0.114));
    // Duller under a grey sky.
    return max(mix(vec3(grey), colour, mix(1.18, 0.8, frame.weather.w)), vec3(0.0));
}
