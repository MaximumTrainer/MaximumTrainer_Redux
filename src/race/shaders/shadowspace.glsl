// What a receiver hands its fragment shader for the sun's shadow (sunLit()):
// its world point (xyz) and how far its own shape stands towards the sun
// (w), so it shades itself only where its toon light already does.
vec4 sunMapPoint(vec3 world, float ownM)
{
    return vec4(world, ownM);
}

// For what never takes a shadow.
const vec4 kNoSunMap = vec4(0.0, 0.0, 0.0, -1.0);

// A wall's point for its shadow, a texel of the cascade it is seen in off its face:
// on a wall the sun only skims, the map's steps drew stripes that crawled as you rode.
vec4 wallSunMapPoint(vec3 world, vec3 normal, float distanceM, float ownM)
{
    float offM = 0.12 + 0.75 * smoothstep(50.0, 75.0, distanceM) + 3.5 * smoothstep(420.0, 500.0, distanceM);
    return vec4(world + normal * offM, ownM);
}
