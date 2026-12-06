#version 440
layout(location = 0) out vec4 fragColour;
// The shadow map's pass: the depth the sun sees, packed into rgb (WebGL and
// old OpenGL have no float or depth textures to draw into).
void main()
{
    vec3 packed = fract(gl_FragCoord.z * vec3(1.0, 255.0, 65025.0));
    packed.xy -= packed.yz / 255.0;
    fragColour = vec4(packed, 1.0);
}
