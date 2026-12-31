const float kHorizonTreeM = 1200.0;   // gpushapes.h

float hash(vec2 point)
{
    return fract(sin(dot(point, vec2(12.9898, 78.233))) * 43758.5453);
}

void main()
{
    vec2 fromEye = tree.xy - frame.originEye.zw;
    float distance = length(fromEye);
    // Alpha 1 the near shape, 0 the far one, a half the distant one, a quarter
    // the horizon's (palms keep their far shape all the way).
    bool nearShape = colour.a > 0.75;
#ifdef OUTLINE
    if (!nearShape || distance > kOutlineM) {
#else
    int shape = nearShape ? 0 : colour.a > 0.375 ? 2 : colour.a > 0.125 ? 3 : 1;
    bool keepsFar = abs(picture - 8.0) < 0.5;
#ifdef DISTANT_FROM_M
    int wanted = (distance < DISTANT_FROM_M || keepsFar) ? 1 : 2;
#elif defined(MIRROR_LOD)
    int wanted = (distance < frame.props.w || keepsFar) ? 1 : 2;
#else
    int wanted = distance < frame.props.z ? 0 : (distance < frame.props.w || keepsFar) ? 1 : distance < kHorizonTreeM ? 2 : 3;
#endif
    if (distance > frame.cameraRight.w || shape != wanted) {
#endif
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        vSunMap = kNoSunMap;
        return;
    }
    // Every tree turned its own way, a little wider or slimmer, lighter or darker.
    float yaw = hash(tree.xy) * 6.2832;
    float wide = 0.85 + 0.3 * hash(tree.yx + 3.1);
    float tone = 0.88 + 0.24 * hash(tree.xy + 7.7);
    mat2 turn = mat2(cos(yaw), sin(yaw), -sin(yaw), cos(yaw));
    vec2 across = turn * position.xz * wide;
    vec2 flatNormal = turn * normal.xz;
    float up = (tree.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 foot = vec3(tree.x - frame.originEye.x, up, -(tree.y - frame.originEye.y));
    vec3 world = foot + vec3(across.x, position.y, across.y) * tree.w;
    // The trunk's foot goes on into the ground: the drawn ground between its
    // corners (and further off its coarser levels) can lie below the height
    // the tree was given, and a tree must never stand above it.
    if (position.y < 0.001)
        world.y -= 1.5;
    // Crowns sway a little in the wind; the trunk stays put.
    float sway = position.y * position.y * tree.w * frame.wind.w
        * (0.012 + 0.01 * sin(frame.wind.x * 0.9 + yaw * 5.0 + dot(tree.xy, vec2(0.03, 0.02))));
    world.xz += frame.wind.yz * sway;
    vec3 turned = normalize(vec3(flatNormal.x, normal.y, flatNormal.y));
#ifdef OUTLINE
    // The ink line: the back faces pushed out a pixel or two, drawn dark.
    // Pushed out from the shape's middle at that height as much as along the
    // face, so flat faces' outlines meet at the corners.
    vec3 outward = normalize(turned + normalize(vec3(across.x, 0.35 * (position.y - 0.55), across.y) + vec3(0.0, 0.001, 0.0)));
    // Two of the window's pixels, but no more than a small share of the tree:
    // a sapling or a tree further off had a border as heavy as a tall one's.
    const float kInkShare = 0.008;
    float inkM = min(2.0 * max(distance, 2.0) * frame.props.y * frame.skyBand.y, kInkShare * tree.w) * (1.0 - smoothstep(0.6 * kOutlineM, kOutlineM, distance));
    world += outward * inkM;
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    // Thinner than a pixel it would break into dots: lighter instead.
    float inkPixels = inkM / (max(distance, 2.0) * frame.props.y);
    vColour = toonColour(colour.rgb) * mix(0.75, 0.28, smoothstep(0.4, 1.2, inkPixels));
    vDistance = distance;
    vSunMap = kNoSunMap;
    return;
#endif
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    // A crown shades only other things, and the ground under it.
    vSunMap = sunMapPoint(world, 0.5 * tree.w);
    vec3 light = toonLight(turned);
    // Crowns lighter towards the top, where the sky reaches them.
    float crownTop = clamp(position.y, 0.0, 1.0);
    // Leaves, not bark, take a hue of their own: from cool blue-green to warm yellow-green.
    vec3 leaf = colour.rgb;
    float green = clamp((leaf.g - max(leaf.r, leaf.b)) * 5.0, 0.0, 1.0);
    float hue = hash(tree.xy + 13.1) * 2.0 - 1.0;
    vec3 shifted = hue < 0.0 ? mix(leaf, leaf * vec3(0.84, 0.98, 1.16), -hue) : mix(leaf, leaf * vec3(1.18, 1.08, 0.72), hue);
    leaf = mix(leaf, shifted, green);
    if (frame.birds.w > 0.5) {
        // Winter: every fir the same deep green, snow on what faces the sky.
        // (pines a warmer one, the spires a darker).
        vec3 deep = abs(picture - 14.0) < 0.5 ? vec3(0.27, 0.42, 0.22) : abs(picture - 16.0) < 0.5 ? vec3(0.11, 0.27, 0.26) : vec3(0.15, 0.35, 0.27);
        leaf = mix(leaf, mix(leaf * vec3(0.8, 0.88, 1.0), deep, 0.7), green);
#ifndef SNOW_BY_PIXEL
        leaf = mix(leaf, vec3(0.93, 0.95, 0.99), 0.6 * smoothstep(0.1, 0.5, turned.y));
#endif
    }
    vColour = toonColour(leaf) * light * tone * (0.9 + 0.2 * crownTop);
#ifdef SNOW_BY_PIXEL
    // GpuShapes' conifer: a skirt of branches every 0.14 of its height from 0.12 up.
    float hem = 1.0 - smoothstep(0.004, 0.01, abs(fract((position.y - 0.12) / 0.14 + 0.5) - 0.5) * 0.14);
    hem *= step(position.y, 0.8);
    if (abs(picture - 14.0) < 0.5)   // a pine's tufts have no hem: snow on their tops
        hem = 1.0 - smoothstep(0.1, 0.8, turned.y);
    vSnowOn = vec4(across.x * tree.w + tree.x, position.y * tree.w, across.y * tree.w + tree.y, frame.birds.w > 0.5 && turned.y > 0.05 && green > 0.0 ? hem : 2.0);
    vSnowLight = light * tone;
#endif
    vDistance = distance;
}
