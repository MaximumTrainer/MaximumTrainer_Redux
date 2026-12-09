#version 440
layout(location = 0) out vec4 fragColour;
// How far ahead the ground, a tree or a building stands, for the sun shafts.
void main()
{
    fragColour = vec4(1.0 / gl_FragCoord.w);
}
