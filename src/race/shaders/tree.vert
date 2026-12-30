#version 440
layout(location = 0) in vec3 position;   // the tree's own metres, one metre tall
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;     // alpha: 1 the near shape, 0 the far one
layout(location = 3) in vec4 tree;       // map metres east, north; ground elevation; height in metres
layout(location = 4) in float picture;
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
layout(location = 3) out vec4 vSnowOn;   // where on the tree (metres), 1 at a branch's hem to 0 where it meets the next
layout(location = 4) out vec3 vSnowLight;
#define SNOW_BY_PIXEL 1
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"

#include "treebody.glsl"
