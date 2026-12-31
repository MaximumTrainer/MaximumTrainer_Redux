#version 440
layout(location = 0) in vec3 mapPosition;   // map metres east, north; the building's base elevation
layout(location = 1) in vec4 colour;        // the wall's or the roof's paint
layout(location = 2) in vec4 wall;          // metres along the wall, metres up from its foot, its length (a railing: its top), windows across (-1 plain, -2 a railing, -3 a boarded one)
layout(location = 3) in vec4 look;          // floors, a roof's slope metres, a cornice (1), a shop below (+2), brick (+4), timber boards (+8), storeys the shop takes over the ground floor (+16 each), the wall's full height
layout(location = 4) in vec4 shutter;       // shutter colour, alpha 0 for none
layout(location = 5) in vec4 normal;        // the face's normal, each axis -1..1 as 0..1; a wall's door step, -3..9 metres up as 0..254/255, 1 for no door
layout(location = 0) out vec4 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vWall;
layout(location = 3) out vec4 vLook;          // as look, a wall's sun (-1..1) in y
layout(location = 4) out vec4 vShutter;
layout(location = 5) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"
void main()
{
    vec2 fromEye = mapPosition.xy - frame.originEye.zw;
    // The wall starts a metre under its base, so it never floats on a slope.
    float up = (mapPosition.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z)
        + wall.y - 1.0;
    vec3 world = vec3(mapPosition.x - frame.originEye.x, up, -(mapPosition.y - frame.originEye.y));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vec3 facing = normal.xyz * 2.0 - 1.0;
    // The far side of a house: out past the far plane, its corners in their places, as a wall seen along its face
    // may have some of them hidden and others not. (Not what is a single sheet: awnings, balconies, stairs.)
    if (wall.w >= 0.0 && wall.z > 0.0 && frame.shadow.z < 0.5 && dot(facing, world - frame.eyeWorld.xyz) > 0.2)
        gl_Position.z = 2.0 * gl_Position.w;
    vec3 paint = frame.birds.w > 0.5 && facing.y > 0.3 ? vec3(0.93, 0.95, 0.99) : colour.rgb;   // snow on the roofs
    vColour = vec4(paint * toonLight(facing), normal.a > 0.999 ? 99.0 : normal.a * (12.0 * 255.0 / 254.0) - 3.0);
    vDistance = length(fromEye);
    vWall = wall;
    vLook = look;
    if (wall.z >= 0.0)
        vLook.y = dot(facing, frame.toonSun.xyz);
    vShutter = shutter;
    vSunMap = wallSunMapPoint(world, facing, vDistance, 0.15);
}
