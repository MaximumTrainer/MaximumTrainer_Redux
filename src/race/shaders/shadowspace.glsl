// What a receiver hands its fragment shader for the sun's shadow (sunLit()):
// its world point (xyz) and how far its own shape stands towards the sun
// (w), so it shades itself only where its toon light already does.
vec4 sunMapPoint(vec3 world, float ownM)
{
    return vec4(world, ownM);
}

// For what never takes a shadow.
const vec4 kNoSunMap = vec4(0.0, 0.0, 0.0, -1.0);
