#version 440
layout(location = 0) in vec3 mapPosition;   // map metres east, north; elevation in metres
layout(location = 1) in vec4 colour;
layout(location = 2) in vec4 normal;        // each axis -1..1 as 0..1; w: a skirt corner's drop, 2 m a step
layout(location = 0) out vec4 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec2 vMap;
layout(location = 3) out vec4 vSunMap;
layout(location = 4) out vec3 vNormal;
layout(location = 5) out float vUp;          // drawn metres up, for what is laid in courses
#include "frame.glsl"
#include "shadowspace.glsl"
void main()
{
    vec2 fromEye = mapPosition.xy - frame.originEye.zw;
    // Climbs drawn steeper than they are, and the ground curving away with the Earth.
    // A skirt hangs in the ground's view only: in the sun's it would cast a line of shade.
    // Its full depth only where the tile beside may be drawn coarser (from
    // 1.5 km); nearer, every tile has full detail and a skirt only bridges
    // the fine grid's seam with the road's, or a deep one would hang in the
    // air where a tile's edge crosses a steep bank.
    float drop = frame.shadow.z > 0.5 ? 0.0 : normal.w * 255.0 * 2.0;
    drop = mix(min(drop, 2.0), drop, smoothstep(1400.0, 1480.0, length(fromEye)));
    float up = (mapPosition.z - drop - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 world = vec3(mapPosition.x - frame.originEye.x, up, -(mapPosition.y - frame.originEye.y));
    vNormal = normal.xyz * 2.0 - 1.0;
    // In the sun's view the ground sits a few of its texels down its own
    // normal, more where the rays graze it: a smooth hill then never shades
    // its own sunny side in bands that slide as the cascades follow you,
    // while a ridge still shades the valley behind it.
    if (frame.shadow.z > 0.5) {
        vec3 sunWay = normalize(vec3(frame.viewProjection[0][2], frame.viewProjection[1][2], frame.viewProjection[2][2]));
        float texelM = 4.0 * frame.shadow.y / length(vec3(frame.viewProjection[0][0], frame.viewProjection[1][0], frame.viewProjection[2][0]));
        vec3 facingNormal = normalize(vNormal);
        float graze = sqrt(max(0.0, 1.0 - pow(dot(facingNormal, sunWay), 2.0)));
        world -= facingNormal * texelM * (1.0 + 4.0 * graze);
    }
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    // Ground further towards the sun than the sun's view begins still casts
    // its shadow, pressed flat onto the view's near side (shadow.w): a low
    // sun's ridge kilometres off would otherwise shade the valley only while
    // the cascade, following you, happens to reach it.
    if (frame.shadow.z > 0.5)
        gl_Position.z = max(gl_Position.z, frame.shadow.w * gl_Position.w);
    vColour = colour;
    vUp = (mapPosition.z - frame.params.x) * frame.params.y;
    vDistance = length(fromEye);
    vMap = mapPosition.xy;
    // A slope turning from the sun meets its rays at a graze, where the
    // map's texels would shade it in stripes: it is in the toon shade there
    // anyway (groundLight()), so it stands clear of its own depth.
    float facing = dot(vNormal, frame.toonSun.xyz) / max(frame.toonSun.y, 0.2);
    vSunMap = sunMapPoint(world, mix(4.0, 0.0, smoothstep(0.5, 1.0, facing)));
}
