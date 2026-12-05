// Value noise for the shaders: a hash with no sin(), steady on every GPU.
float hash12(vec2 point)
{
    vec3 p3 = fract(vec3(point.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float valueNoise(vec2 point)
{
    vec2 cell = floor(point);
    vec2 within = fract(point);
    within = within * within * (3.0 - 2.0 * within);
    return mix(mix(hash12(cell), hash12(cell + vec2(1.0, 0.0)), within.x),
               mix(hash12(cell + vec2(0.0, 1.0)), hash12(cell + vec2(1.0, 1.0)), within.x), within.y);
}
