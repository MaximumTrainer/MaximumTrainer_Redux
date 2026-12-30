layout(std140, binding = 0) uniform Frame {
    mat4 viewProjection;   // world (metres from you: x east, y up, z south) to clip space
    mat4 screen;           // screen (0..1, y down) to clip space
    vec4 originEye;        // your map point (x east, y north), the eye's map point
    vec4 params;           // your elevation, elevation scale, Earth radius, haze distance
    vec4 hazeColour;
    vec4 skyTop;
    vec4 skyHorizon;
    vec4 skyBand;          // the horizon, as a screen fraction (x); the view drawn at this share of the window's pixels (y)
    vec4 cameraRight;      // across the view, level (xyz); how far trees are drawn (w)
    vec4 props;            // how far posts and lamps are drawn, metres a pixel spans 1 m away, how near a tree has its near shape, how far off its distant one
    vec4 tint;             // the whole view is multiplied by it: dawn, dusk, night
    vec4 cameraUp;         // the camera's up (xyz), tan of half the view's height (w)
    vec4 cameraForward;    // where it looks (xyz), the view's width over its height (w)
    vec4 sun;              // towards the sun (xyz), 1 when it is up (w)
    vec4 sunColour;
    vec4 cloudTop;
    vec4 cloudUnder;
    vec4 clouds[18];       // degrees: azimuth, elevation, half the width and height around it
    vec4 puffs[108];       // six to a cloud, the shade under it first: offset azimuth, elevation, radii, in degrees
    vec4 roadside;         // the fine ground grid: its south-west corner (map metres), a cell's size, the most light (w)
    vec4 wind;             // seconds (wrapping), the way it blows (world x, z), how hard (0..1)
    vec4 birds;            // the share of squares with a flock, the kind (0 gulls, 1 small birds); z: the eye's height; w: 1 under winter's snow
    vec4 grade;            // golden hour (x: warm sun, cool shade), night (y: windows and lamps lit), 0..1
    mat4 sunShadow[4];     // world to each cascade's square of the sun's shadow atlas (xy, 0..1) and its depth (z)
    vec4 cascadeFar;       // view depth (metres) where each cascade ends
    vec4 cascadeBias;      // each cascade's depth bias
    vec4 cascadeDepth;     // each cascade's depth a metre
    vec4 shadow;           // shadows on (x), a texel of the atlas (y), 1 in the shadow pass (z); after dark, how many lamps cast into the atlas (w)
    vec4 toonSun;          // towards the toon light (xyz): the sun, kept between 12 and 65 degrees up; moonlight at night
    vec4 birdGround[3];    // the highest ground in each of gull.vert's nine squares round you, metres
    vec4 weather;          // the road wet (x), rain falling (y), morning mist (z), a grey sky (w), 0..1
    vec4 mirror;           // the wet road's reflections drawn (x), near and far planes (y, z), a projected y to a texture's v (w)
    vec4 eyeWorld;         // the eye (xyz), world metres from you
    mat4 mirrorView;       // world to clip space as the reflections' picture was drawn: this frame's, or on a dry day the last one's
    vec4 mirrorEye;        // its eye (xyz)
    vec4 mirrorForward;    // where it looked (xyz)
    vec4 lamps[12];        // after dark, the lamps nearest the eye: map metres east, north, ground elevation, how lit (w, 0 unused)
} frame;

const float kLampHeadM = 4.55;   // the lamp's glass above its foot (GpuShapes::prop)
const vec3 kLampLight = vec3(1.0, 0.76, 0.46);

// A lamp's glass in the world (as glow.vert places it).
vec3 lampHead(vec4 lamp)
{
    vec2 fromEye = lamp.xy - frame.originEye.zw;
    float up = (lamp.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z) + kLampHeadM;
    return vec3(lamp.x - frame.originEye.x, up, -(lamp.y - frame.originEye.y));
}

float lampLit(int index, vec3 world, vec3 normal, vec3 toLamp);

// The light the nearest lamps throw on a surface: a warm pool round each
// foot, falling off with the square of the distance and gone by 24 m;
// shaded where something stands between (lampLit(), shadow.glsl).
vec3 lampPools(vec3 world, vec3 normal)
{
    float light = 0.0;
    for (int index = 0; index < 12; ++index) {
        vec4 lamp = frame.lamps[index];
        if (lamp.w <= 0.0)
            continue;
        vec3 toLamp = lampHead(lamp) - world;
        float distanceSq = dot(toLamp, toLamp);
        float facing = max(dot(normal, toLamp * inversesqrt(max(distanceSq, 1e-4))), 0.0);
        float pool = lamp.w * facing * 45.0 / (distanceSq + 6.0) * (1.0 - smoothstep(16.0 * 16.0, 24.0 * 24.0, distanceSq));
        if (index < int(frame.shadow.w) && pool > 0.004)
            pool *= lampLit(index, world, normal, toLamp);
        light += pool;
    }
    return kLampLight * light;
}

// A wet surface mirrors each lamp's glass: a highlight round where the
// reflected ray meets it, sharp on standing water, a long smear on the
// rippled film (the lobe stretches towards you at a slant).
vec3 lampGlints(vec3 world, vec3 bounce, float sharpness)
{
    vec3 glints = vec3(0.0);
    for (int index = 0; index < 12; ++index) {
        vec4 lamp = frame.lamps[index];
        if (lamp.w <= 0.0)
            continue;
        vec3 toLamp = lampHead(lamp) - world;
        float distanceM = length(toLamp);
        float aligned = max(dot(bounce, toLamp / max(distanceM, 1e-3)), 0.0);
        glints += kLampLight * lamp.w * pow(aligned, sharpness) * (1.0 - smoothstep(90.0, 140.0, distanceM));
    }
    return glints;
}

// Distance as a painter shows it: crisp up close, then colours cool and
// lose their saturation before fading into the haze (params.w: the
// distance at which about two thirds of a colour is gone).
vec3 aerial(vec3 colour, float distanceM)
{
    float far = max(0.0, distanceM - 60.0);
    // Far ranges never quite vanish: they stand as silhouettes, paler the
    // further back they are, so ridge stands behind ridge, not all one wash.
    // In cloud, rain or fog (a shorter haze) the near ranges go back into the murk.
    float clearAir = clamp((frame.params.w - 500.0) / 800.0, 0.0, 1.0);
    float haze = min(1.0 - exp(-far / frame.params.w), mix(mix(0.85, 0.42, clearAir), 0.95, smoothstep(1500.0, 40000.0, far)));
    float grey = dot(colour, vec3(0.3, 0.55, 0.15));
    vec3 cooled = mix(colour, vec3(grey) * vec3(0.92, 0.98, 1.1), min(1.0, haze * 1.6) * 0.55);
    return mix(cooled, frame.hazeColour.rgb, haze);
}
