#version 440
// Light added onto the scene (sun shafts): the colour as it is, premultiplied.
layout(location = 0) in vec4 vColour;
layout(location = 1) in vec4 vSunMap;
layout(location = 0) out vec4 fragColour;
void main()
{
    fragColour = vColour;
}
