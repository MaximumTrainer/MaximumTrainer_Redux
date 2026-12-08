// Sun shafts as light scattered by the air: along each pixel's view ray,
// up to what it meets, the stretches the sun's shadow map says are in the
// sun light the haze; those in the shade of a tree, a house or a ridge do
// not, and the shade between reads as beams. Brightest looking into a low
// sun (the haze throws its light on forwards). Needs frame.glsl first.

const float kShaftReachM = 140.0;

// The haze's light thrown towards \a cosine of the sun's way (Henyey-Greenstein,
// g 0.65), 1 looking straight at the sun.
float shaftPhase(float cosine)
{
    const float g = 0.65;
    float denominator = 1.0 + g * g - 2.0 * g * cosine;
    return pow((1.0 - g) * (1.0 - g) / denominator, 1.5);
}

// How strong the haze's light is: a low sun's, none at noon or night.
float shaftStrength()
{
    float elevation = degrees(asin(clamp(frame.sun.y, -1.0, 1.0)));
    float low = 1.0 - smoothstep(22.0, 48.0, elevation);
    float up = smoothstep(0.5, 4.0, elevation);
    return low * up * frame.sun.w * frame.shadow.x;
}

// The eye, world metres from you.
vec3 shaftEye()
{
    return vec3(frame.originEye.z - frame.originEye.x, frame.birds.z, -(frame.originEye.w - frame.originEye.y));
}

// The way the pixel at \a screen (0..1, y down) looks.
vec3 shaftLook(vec2 screen)
{
    vec2 ndc = vec2(2.0 * screen.x - 1.0, 1.0 - 2.0 * screen.y);
    vec3 right = normalize(cross(frame.cameraForward.xyz, frame.cameraUp.xyz));
    return normalize(frame.cameraForward.xyz + right * (ndc.x * frame.cameraUp.w * frame.cameraForward.w)
                     + frame.cameraUp.xyz * (ndc.y * frame.cameraUp.w));
}
