// Where a world point lies on the sun's shadow map: its picture (xy, 0..1)
// and depth (z); w is how far the receiver's own shape stands towards the
// sun, so it shades itself only where its toon light already does.
vec4 sunMapPoint(vec3 world, float ownM)
{
    return vec4((frame.sunShadow * vec4(world, 1.0)).xyz, ownM);
}

// For what never takes a shadow: in front of everything the sun sees.
const vec4 kNoSunMap = vec4(0.5, 0.5, -10.0, 0.0);
