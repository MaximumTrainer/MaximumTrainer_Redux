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
// surface (0 a still puddle, 1 a film on the asphalt). The ray is a straight
// line on the picture, looked at every \a stepPx of its pixels: a shallow one
// far off covers a few dozen, one under your wheels the whole height.
// minRiseM: what the ray meets standing lower than that over its start is
// the surface itself (0: anything counts). reachM: how far the ray is followed.
vec3 mirrorTraceSteps(vec3 from, vec3 direction, float smear, float stepPx, float minRiseM, float reachM)
{
    vec3 eye = frame.mirrorEye.xyz;
    vec3 forward = frame.mirrorForward.xyz;
    float fromDepthM = dot(from - eye, forward);
    float alongDepth = dot(direction, forward);
    // Towards the eye, only as far as its near plane.
    float endM = alongDepth < 0.0 ? min(reachM, 0.98 * max(fromDepthM - frame.mirror.y, 0.0) / -alongDepth) : reachM;
    vec4 fromClip = frame.mirrorView * vec4(from, 1.0);
    vec4 endClip = frame.mirrorView * vec4(from + direction * endM, 1.0);
    vec2 fromUv = mirrorUv(fromClip);
    vec2 across = mirrorUv(endClip) - fromUv;
    // As much of the line as lies in the picture.
    vec2 toEdge = (step(vec2(0.0), across) - fromUv) / mix(across, vec2(1e-6), lessThan(abs(across), vec2(1e-6)));
    float shown = clamp(min(toEdge.x, toEdge.y), 0.0, 1.0);
    const int kMostSteps = 18;
    int steps = clamp(int(shown * length(across * vec2(textureSize(mirrorColour, 0))) / stepPx) + 1, 4, kMostSteps);
    float lastShare = 0.0;
    float lastDepthM = fromDepthM;
    vec2 lastUv = vec2(-1.0);
    bool hit = false;
    for (int step = 1; step <= steps && shown > 0.0; ++step) {
        // Evenly along the picture; how far along the ray that is.
        float share = shown * float(step) / float(steps);
        float travelM = endM * share * fromClip.w / mix(endClip.w, fromClip.w, share);
        float depthM = fromDepthM + alongDepth * travelM;
        vec2 uv = fromUv + across * share;
        float sceneM = mirrorSceneDepthM(uv);
        float behindM = depthM - sceneM;
        // What the picture holds there lies on the eye's line through the
        // ray's point: its height, to tell the surface itself from what stands on it.
        float sceneUp = eye.y + (from.y + direction.y * travelM - eye.y) * sceneM / depthM - from.y;
        if (behindM > 0.0 && behindM < 0.5 + 0.03 * depthM + abs(depthM - lastDepthM) && (minRiseM <= 0.0 || sceneUp >= minRiseM)) {
            // Narrowed down between the last step in front and this one.
            float front = lastShare;
            float back = share;
            for (int refine = 0; refine < 4; ++refine) {
                float middle = 0.5 * (front + back);
                float middleM = endM * middle * fromClip.w / mix(endClip.w, fromClip.w, middle);
                if (fromDepthM + alongDepth * middleM > mirrorSceneDepthM(fromUv + across * middle))
                    back = middle;
                else
                    front = middle;
            }
            lastUv = fromUv + across * back;
            hit = true;
            break;
        }
        lastUv = uv;
        lastShare = share;
        lastDepthM = depthM;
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
    return mirrorTraceSteps(from, direction, smear, 6.0, 0.0, 260.0);   // the trees are mirrored to 250 m
}
