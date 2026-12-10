// Screen-space reflections on the wet road: the mirrored ray marched across
// the scene drawn at half size (colour and depth, before the road), its hit
// found to a fine step, blurred along the view's up as wet asphalt smears
// a reflection; where the ray leaves the picture, the sky it would meet.
layout(binding = 4) uniform sampler2D mirrorColour;
layout(binding = 5) uniform sampler2D mirrorDepth;

vec2 mirrorUv(vec3 world)
{
    vec4 clip = frame.viewProjection * vec4(world, 1.0);
    vec2 ndc = clip.xy / clip.w;
    return vec2(0.5 + 0.5 * ndc.x, 0.5 + 0.5 * ndc.y * frame.mirror.w);
}

// How far along the view the scene stands at uv (metres).
float mirrorSceneDepthM(vec2 uv)
{
    float z = 2.0 * texture(mirrorDepth, uv).r - 1.0;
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
vec3 mirrorTrace(vec3 from, vec3 direction, float smear)
{
    vec3 eye = frame.eyeWorld.xyz;
    vec3 forward = frame.cameraForward.xyz;
    float lastM = 0.0;
    float travelM = 0.12;
    vec2 lastUv = vec2(-1.0);
    bool hit = false;
    for (int step = 0; step < 36; ++step) {
        vec3 at = from + direction * travelM;
        float depthM = dot(at - eye, forward);
        if (depthM < frame.mirror.y)
            break;
        vec2 uv = mirrorUv(at);
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0)
            break;
        float behindM = depthM - mirrorSceneDepthM(uv);
        if (behindM > 0.0 && behindM < 0.5 + 0.03 * depthM + (travelM - lastM)) {
            // Narrowed down between the last step in front and this one.
            float frontM = lastM;
            float backM = travelM;
            for (int refine = 0; refine < 5; ++refine) {
                float midM = 0.5 * (frontM + backM);
                vec3 mid = from + direction * midM;
                if (dot(mid - eye, forward) > mirrorSceneDepthM(mirrorUv(mid)))
                    backM = midM;
                else
                    frontM = midM;
            }
            lastUv = mirrorUv(from + direction * backM);
            hit = true;
            break;
        }
        lastUv = uv;
        lastM = travelM;
        travelM = travelM * 1.2 + 0.08;
    }
    vec3 sky = mirrorSky(direction);
    if (lastUv.x < 0.0)
        return sky;
    // Wet asphalt stretches a reflection up and down the picture; a puddle keeps it sharp.
    float spread = mix(0.002, 0.03, smear);
    vec3 seen = vec3(0.0);
    for (int tap = -2; tap <= 2; ++tap)
        seen += texture(mirrorColour, lastUv + vec2(0.0, spread * float(tap) * 0.5)).rgb;
    seen *= 0.2;
    vec2 edge = min(lastUv, 1.0 - lastUv);
    float inside = smoothstep(0.0, 0.08, min(edge.x, edge.y));
    // Off the picture, or the open sky behind: the sky in the scene where the ray left it.
    float sceneSky = step(frame.mirror.z * 0.5, mirrorSceneDepthM(lastUv));
    if (!hit && sceneSky < 0.5)
        return sky;
    return mix(sky, seen, inside);
}
