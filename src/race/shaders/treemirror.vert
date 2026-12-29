#version 440
layout(location = 0) in vec3 position;   // the tree's own metres, one metre tall
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;     // alpha: 1 the near shape, 0 the far one
layout(location = 3) in vec4 tree;       // map metres east, north; ground elevation; height in metres
layout(location = 4) in float picture;
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"

// The wet road's reflections and the sun shafts' mask: half size and blurred, the far shape will do up close.
#define MIRROR_LOD 1

#include "treebody.glsl"
