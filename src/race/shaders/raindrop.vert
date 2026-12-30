#version 440
layout(location = 0) in vec2 corner;   // across the streak (-1..1), along it (0 at the drop, 1 at its tail)
layout(location = 1) in vec4 drop;     // where in its box (0..1: east, up, north), the box: 0 near, 1 middle, 2 far
layout(location = 0) out vec2 vCorner;
layout(location = 1) out float vAlpha;
layout(location = 2) out vec3 vColour;
#include "frame.glsl"
// Rain falling in the world: each drop a short streak in one of three boxes
// ahead of the eye (a few metres, tens of metres, a few hundred), wrapped so
// the boxes follow you: rain behind your back would cost as much as what you see. Nearer drops are fewer and brighter; far ones are
// drawn at least a pixel wide (and fainter for it), so the rain reaches out
// to the hills. The depth test hides what stands behind a wall or a hill.
const vec3 kBoxM[3] = vec3[3](vec3(11.3, 12.0, 11.3), vec3(49.5, 40.0, 49.5), vec3(226.0, 160.0, 226.0));
const float kStrength[3] = float[3](0.3, 0.3, 0.32);

void main()
{
    int box = int(drop.w + 0.5);
    vec3 size = kBoxM[box];
    float seconds = frame.wind.x;
    vec2 eyeMap = frame.originEye.zw;
    vec3 eye = vec3(eyeMap.x - frame.originEye.x, frame.birds.z, -(eyeMap.y - frame.originEye.y));
    // Falling about 8.5 m/s, blown along the wind, each drop at its own pace.
    float pace = 0.85 + 0.3 * fract(drop.x * 37.1 + drop.z * 11.3);
    // Under winter's snow it falls as flakes: slowly, drifting about.
    bool snow = frame.birds.w > 0.5;
    vec2 blown = vec2(frame.wind.y, frame.wind.z) * (snow ? 1.4 : 3.0) * frame.wind.w;
    vec3 fall = vec3(blown.x, snow ? -1.3 : -8.5, blown.y) * pace;
    // Where it is: its place in the box, carried down and along, wrapped round the eye.
    vec3 travelled = fall * seconds;
    if (snow)
        travelled.xz += 0.35 * vec2(sin(seconds * 0.9 + drop.x * 91.0), cos(seconds * 0.7 + drop.z * 73.0));
    vec2 onMap = drop.xz * size.xz + vec2(travelled.x, -travelled.z);
    vec2 ahead = normalize(vec2(frame.cameraForward.x, -frame.cameraForward.z) + vec2(1e-5, 0.0));
    vec2 middle = 0.32 * size.xz * ahead;
    vec2 fromMiddle = mod(onMap - eyeMap - middle, size.xz) - 0.5 * size.xz;
    vec2 fromEyeMap = fromMiddle + middle;
    float upM = mod(drop.y * size.y + travelled.y - eye.y, size.y) - 0.5 * size.y;
    vec3 head = eye + vec3(fromEyeMap.x, upM, -fromEyeMap.y);
    float distanceM = length(head - eye);
    // The streak the eye sees in a moment: longer far off, so it stays a streak.
    float exposure = 0.03 + 0.0006 * distanceM;
    vec3 tail = head - fall * exposure;
    vec3 along = tail - head;
    vec3 toEye = normalize(eye - head);
    vec3 across = normalize(cross(along, toEye));
    float pixelM = max(distanceM, 0.5) * frame.props.y;
    float widthM = max(0.004, 0.9 * pixelM);
    vec3 world = mix(head, tail, corner.y) + across * (corner.x * widthM);
    if (snow) {
        widthM = max(0.022, 1.3 * pixelM);
        world = head + frame.cameraRight.xyz * (corner.x * widthM) + frame.cameraUp.xyz * ((corner.y * 2.0 - 1.0) * widthM);
    }
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    // Thinner than a pixel shows as fainter; faded out at the box's edge so
    // nothing pops as the boxes follow you, and into the haze far off.
    float edge = 1.0 - smoothstep(0.38, 0.5, max(abs(fromMiddle.x) / size.x, max(abs(upM) / size.y, abs(fromMiddle.y) / size.z)));
    float near = smoothstep(2.0, 5.0, distanceM);
    float haze = 1.0 - exp(-max(0.0, distanceM - 60.0) / frame.params.w);
    vAlpha = kStrength[box] * frame.weather.y * edge * near * (1.0 - 0.6 * haze) * min(1.0, 0.004 / widthM + 0.55);
    vColour = mix(vec3(0.8, 0.84, 0.9), frame.hazeColour.rgb * 1.15, 0.5 * haze);
    if (snow) {
        vAlpha = min(1.0, vAlpha * 3.0);
        vColour = mix(vec3(0.97, 0.98, 1.0), frame.hazeColour.rgb * 1.15, 0.4 * haze);
    }
    vCorner = corner;
}
