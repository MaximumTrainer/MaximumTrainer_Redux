// Value noise for the shaders: a hash with no sin(), steady on every GPU.
float hash12(vec2 point)
{
    vec3 p3 = fract(vec3(point.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

#ifdef NOISE_TABLE
// The hash of 256 by 256 cells, going round: each texel its cell's and those
// of the cells east, north and both, so one fetch does (the ground asks for
// some forty noises a pixel).
layout(binding = 6) uniform sampler2D noiseTable;
#endif

float valueNoise(vec2 point)
{
    vec2 cell = floor(point);
    vec2 within = point - cell;
    within = within * within * (3.0 - 2.0 * within);
#ifdef NOISE_TABLE
    vec4 corners = texelFetch(noiseTable, ivec2(cell - 256.0 * floor(cell / 256.0)), 0);
    vec2 across = mix(corners.xz, corners.yw, within.x);
    return mix(across.x, across.y, within.y);
#endif
    return mix(mix(hash12(cell), hash12(cell + vec2(1.0, 0.0)), within.x),
               mix(hash12(cell + vec2(0.0, 1.0)), hash12(cell + vec2(1.0, 1.0)), within.x), within.y);
}
