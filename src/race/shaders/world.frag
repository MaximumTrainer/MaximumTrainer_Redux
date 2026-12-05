#version 440
layout(location = 0) in vec4 vColour;
layout(location = 0) out vec4 fragColour;
void main()
{
    fragColour = vColour;
}
