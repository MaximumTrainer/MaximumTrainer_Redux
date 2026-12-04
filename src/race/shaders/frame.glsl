layout(std140, binding = 0) uniform Frame {
    mat4 viewProjection;   // world (metres from you: x east, y up, z south) to clip space
    mat4 screen;           // screen (0..1, y down) to clip space
    vec4 originEye;        // your map point (x east, y north), the eye's map point
    vec4 params;           // your elevation, elevation scale, Earth radius, haze distance
    vec4 hazeColour;
    vec4 skyTop;
    vec4 skyHorizon;
    vec4 skyBand;          // the horizon and the top of the view, as screen fractions
    vec4 cameraRight;      // across the view, level (xyz); how far trees are drawn (w)
    vec4 treeRect[9];      // each tree picture's place in the atlas: u0, v0 (top), u1, v1
    vec4 treeShape[9];     // its width over its height (x)
    vec4 props;            // how far posts and lamps are drawn, metres a pixel spans 1 m away
    vec4 tint;             // the whole view is multiplied by it: dawn, dusk, night
} frame;
