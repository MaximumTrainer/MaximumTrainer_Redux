// Toon light, the course's one lighting rule: a face is in the sun or in
// shade, with a narrow soft band between, and the sky a little brighter on
// faces turned up. Every shaded model (trees, posts, landmarks) uses it; the
// riders and the buildings follow the same numbers on the CPU. In the golden
// hour the sun turns warm and the shade cooler (frame.grade.x).
const vec3 kToonSun = vec3(-0.4594, 0.7862, -0.4594);   // normalize(-0.45, 0.77, -0.45)

// The shade is a cool, slightly blue tone rather than a darker copy.
vec3 toonLight(vec3 normal)
{
    float facing = dot(normal, kToonSun);
    float sunny = smoothstep(0.02, 0.16, facing);
    float sky = 0.5 + 0.5 * normal.y;
    // A brighter rim of the sunlit side, for the painted look.
    float glint = 0.08 * smoothstep(0.55, 0.85, facing);
    float golden = frame.grade.x;
    vec3 shade = mix(vec3(0.6, 0.64, 0.76), vec3(0.5, 0.55, 0.78), 0.7 * golden) + 0.1 * sky;
    vec3 sun = vec3(1.0 + 0.06 * sky + glint) * mix(vec3(1.0), vec3(1.14, 1.0, 0.8), golden);
    return mix(shade, sun, sunny);
}

// Colours a touch richer than they were given, as a painted scene.
vec3 toonColour(vec3 colour)
{
    float grey = dot(colour, vec3(0.299, 0.587, 0.114));
    return max(mix(vec3(grey), colour, 1.18), vec3(0.0));
}
