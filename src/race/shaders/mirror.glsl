// Screen-space reflections on the wet road: the mirrored ray marched across
// the scene drawn at half size (colour and depth, before the road), its hit
// found to a fine step, blurred along the view's up as wet asphalt smears
// a reflection; where the ray leaves the picture, the sky it would meet.
layout(binding = 4) uniform sampler2D mirrorColour;
layout(binding = 5) uniform sampler2D mirrorDepth;

vec2 mirrorUv(vec4 clip)
{
    vec2 ndc = clip.xy / clip.w;
    return vec2(0.5 + 0.5 * ndc.x, 0.5 + 0.5 * ndc.y * frame.mirror.w);
}

// How far along the view the scene stands at uv (metres).
float mirrorSceneDepthM(vec2 uv)
{
    float z = 2.0 * textureLod(mirrorDepth, uv, 0.0).r - 1.0;
    float nearM = frame.mirror.y;
    float farM = frame.mirror.z;
    return 2.0 * nearM * farM / (farM + nearM - z * (farM - nearM));
}

vec3 mirrorSky(vec3 direction)
{
    return mix(frame.skyHorizon.rgb, frame.skyTop.rgb, smoothstep(0.0, 0.6, direction.y));
}

// The reflection seen at a road point along a ray; smear: how rough the
// surface (0 a still puddle, 1 a film on the asphalt).
// growth: how much longer each step than the last (the road's reflections
// are near; a lake's far bank may be a kilometre off). minRiseM: what the
// ray meets standing lower than that over its start is the surface itself
// (0: anything counts). reachM: how far the ray is followed.
vec3 mirrorTraceSteps(vec3 from, vec3 direction, float smear, float firstM, float growth, float minRiseM, float reachM)
{
    vec3 eye = frame.eyeWorld.xyz;
    vec3 forward = frame.cameraForward.xyz;
    // On the picture the ray is a straight line: worked out once, not at every step.
    vec4 fromClip = frame.viewProjection * vec4(from, 1.0);
    vec4 alongClip = frame.viewProjection * vec4(direction, 0.0);
    float fromDepthM = dot(from - eye, forward);
    float alongDepth = dot(direction, forward);
    float lastM = 0.0;
    float travelM = firstM;
    vec2 lastUv = vec2(-1.0);
    bool hit = false;
    for (int step = 0; step < 36; ++step) {
        float depthM = fromDepthM + alongDepth * travelM;
        if (depthM < frame.mirror.y || travelM > reachM)
            break;
        vec2 uv = mirrorUv(fromClip + alongClip * travelM);
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
            break;
        float sceneM = mirrorSceneDepthM(uv);
        float behindM = depthM - sceneM;
        // What the picture holds there lies on the eye's line through the
        // ray's point: its height, to tell the surface itself from what stands on it.
        float sceneUp = eye.y + (from.y + direction.y * travelM - eye.y) * sceneM / depthM - from.y;
        if (behindM > 0.0 && behindM < 0.5 + 0.03 * depthM + (travelM - lastM) && (minRiseM <= 0.0 || sceneUp >= minRiseM)) {
            // Narrowed down between the last step in front and this one.
            float frontM = lastM;
            float backM = travelM;
            for (int refine = 0; refine < 5; ++refine) {
                float midM = 0.5 * (frontM + backM);
                if (fromDepthM + alongDepth * midM > mirrorSceneDepthM(mirrorUv(fromClip + alongClip * midM)))
                    backM = midM;
                else
                    frontM = midM;
            }
            lastUv = mirrorUv(fromClip + alongClip * backM);
            hit = true;
            break;
        }
        lastUv = uv;
        lastM = travelM;
        travelM = travelM * growth + 0.08;
    }
    vec3 sky = mirrorSky(direction);
    if (lastUv.x < 0.0)
        return sky;
    // Wet asphalt stretches a reflection up and down the picture; a puddle keeps it sharp.
    float spread = mix(0.002, 0.03, smear);
    vec3 seen = vec3(0.0);
    for (int tap = -2; tap <= 2; ++tap)
        seen += textureLod(mirrorColour, lastUv + vec2(0.0, spread * float(tap) * 0.5), 0.0).rgb;
    seen *= 0.2;
    vec2 edge = min(lastUv, 1.0 - lastUv);
    float inside = smoothstep(0.0, 0.08, min(edge.x, edge.y));
    // Off the picture, or the open sky behind: the sky in the scene where the ray left it.
    float sceneSky = step(frame.mirror.z * 0.5, mirrorSceneDepthM(lastUv));
    if (!hit && sceneSky < 0.5)
        return sky;
    return mix(sky, seen, inside);
}

vec3 mirrorTrace(vec3 from, vec3 direction, float smear)
{
    return mirrorTraceSteps(from, direction, smear, 0.12, 1.3, 0.0, 260.0);   // the trees are mirrored to 250 m
}
