#version 440
layout(location = 0) in vec3 mapPosition;   // map metres east, north; the building's base elevation
layout(location = 1) in vec4 colour;        // the wall, lit by the sun, or the roof
layout(location = 2) in vec4 wall;          // metres along the wall, metres up from its foot, its length (a railing: its top), windows across (-1 plain, -2 a railing)
layout(location = 3) in vec4 look;          // floors, sun on the wall (-1..1), a cornice (1), the wall's full height
layout(location = 4) in vec4 shutter;       // shutter colour, alpha 0 for none
layout(location = 0) out vec4 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vWall;
layout(location = 3) out vec4 vLook;
layout(location = 4) out vec4 vShutter;
layout(location = 5) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
void main()
{
    vec2 fromEye = mapPosition.xy - frame.originEye.zw;
    // The wall starts a metre under its base, so it never floats on a slope.
    float up = (mapPosition.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z)
        + wall.y - 1.0;
    vec3 world = vec3(mapPosition.x - frame.originEye.x, up, -(mapPosition.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vColour = colour;
    vDistance = length(fromEye);
    vWall = wall;
    vLook = look;
    vShutter = shutter;
    vSunMap = sunMapPoint(world, 0.15);
}
