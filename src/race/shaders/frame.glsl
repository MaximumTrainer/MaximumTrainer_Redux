layout(std140, binding = 0) uniform Frame {
    mat4 viewProjection;   // world (metres from you: x east, y up, z south) to clip space
    mat4 screen;           // screen (0..1, y down) to clip space
    vec4 originEye;        // your map point (x east, y north), the eye's map point
    vec4 params;           // your elevation, elevation scale, Earth radius, haze distance
    vec4 hazeColour;
    vec4 skyTop;
    vec4 skyHorizon;
    vec4 skyBand;          // the horizon and the top of the view, as screen fractions
} frame;
