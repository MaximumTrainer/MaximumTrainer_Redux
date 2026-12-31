#version 440
layout(location = 0) in vec3 position;   // the post's or lamp's own metres
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 colour;
layout(location = 3) in vec4 prop;       // map metres east, north; ground elevation; kind and facing (see main)
layout(location = 4) in float rise;      // up a metre along its own length (x): sheared, its posts stay upright
layout(location = 0) out vec3 vColour;
layout(location = 1) out float vDistance;
layout(location = 2) out vec4 vSunMap;
#include "frame.glsl"
#include "shadowspace.glsl"
#include "toon.glsl"

float hash(vec2 point)
{
    return fract(sin(dot(point, vec2(12.9898, 78.233))) * 43758.5453);
}

// \a yz turned about \a pivot (height, z): what hangs from it swings forward, towards -z.
vec2 swung(vec2 yz, vec2 pivot, float angle)
{
    vec2 from = yz - pivot;
    return pivot + vec2(from.x * cos(angle) - from.y * sin(angle), from.x * sin(angle) + from.y * cos(angle));
}

void main()
{
    // The whole number is the kind: 0 a post, 1 a lamp, 2 a fence, 3 a hay
    // bale, 4 and 5 café tables, 6 a boat (seen from further: out on open water),
    // 7 and 8 boulders (white limestone, grey rock), 9 and 10 outcrops (the same),
    // 11 a length of vine row, 12 and 13 stones in the grass (grey, limestone),
    // 14 a fallen log by its stump, 15 a snow pole, 16 to 23 a
    // mountain village (bench, flower tub, trough, firewood, market stalls (two),
    // bikes, a length of stone wall), 24 to 29 Flanders (a length of hedge, a chip
    // stand, a beer table, a window box of geraniums, a post box, another beer table), 30 to 32 shoppers,
    // 33 to 40 the Riviera (scooters, a potted lemon tree, an ice cream cart, an
    // agave, bougainvillea, a glasshouse, oleanders (two)), 41 to 46 the
    // Ventoux (lavender, camper vans (two), pétanque, a cairn, beehives), 47 to 62 a park (who sits on a bench (two),
    // picnics (two), a dock of bikes, drummers, a food truck, a squirrel, a hot dog cart, a crêpe
    // stand, a saxophone player, chess, a walker with three dogs, a painter, a Morris column, a fountain),
    // 63 to 67 a rowing basin (racked shells, a stand, a coach on land and in a launch, geese,
    // two more stands), 70 to 74 more of the park (a bench, a reader on it, walkers: two together, with
    // a dog, with two), 75 to 77 more of 11's vines, 78 to 81 round a frozen lake (a fire by the road, its smoke, skaters, a log cabin, a fishing hut), 82 to
    // 86 racehorses with their jockeys, their rail, a rowing boat, swans, a windmill's sails,
    // 87 a chimney's smoke, 88 cross-country skiers, 89 a snowplough, 90 a lodge's lit windows,
    // 91 a horse and carriage, 92 an avenue's traffic, 93 and 94 the crowd's barriers
    // (bars, cloth), 95 and 96 hot-air balloons, 97 paragliders,
    // 98 to 100 Mallorca (a tussock of càrritx, a mastic bush, a llaüt at its mooring),
    // 104 to 110 five metres of a road cut into rock (glow.vert draws 101 to 103). Its fraction, if any, the way it faces.
    float kind = floor(prop.w + 0.001);
    float facing = prop.w - kind;
    vec2 fromEye = prop.xy - frame.originEye.zw;
    float distance = length(fromEye);
    float reach = kind > 103.5 ? 1.0 : kind > 99.5 ? 2.0 : kind > 97.5 ? 0.35 : kind > 94.5 ? 3.0 : kind > 92.5 ? 0.35 : kind == 86.0 ? 2.0 : kind == 84.0 || kind == 85.0 || kind == 88.0 || kind == 89.0 || kind == 91.0 ? 0.5 : kind > 77.5 ? 1.0 : kind > 74.5 ? 0.5 : kind == 38.0 ? 1.0 : (kind > 62.5 && kind < 69.5) || (kind > 40.5 && kind < 43.5) || kind == 53.0 ? 0.5 : kind > 5.5 && kind < 10.5 ? 2.0 : (kind > 11.5 && kind < 13.5) || kind == 54.0 ? 0.15 : (kind > 13.5 && kind < 14.5) || (kind > 15.5 && kind < 22.5) || kind > 25.5 ? 0.35 : kind > 1.5 && (kind < 14.5 || kind > 15.5) ? 0.5 : 1.0;
    // Who is out for the fine weather goes home as the rain comes, each in their own time: from the benches,
    // the picnics, the beer tables, the pétanque, the drums, the saxophone, the chess and the easel.
    bool fairWeather = (kind > 46.5 && kind < 50.5) || kind == 26.0 || kind == 29.0 || kind == 44.0 || kind == 52.0 || kind == 57.0 || kind == 58.0 || kind == 60.0 || kind == 71.0 || (kind > 94.5 && kind < 97.5);
    // The sun's cascades end nearer than the view: each kind shows as far in them, or its shadow came up as you did.
    const float kPropRangeM = 600.0;
    float shownM = frame.shadow.z > 0.5 ? min(reach * kPropRangeM, frame.props.x) : reach * frame.props.x;
    if (distance > shownM || (fairWeather && frame.weather.y > 0.1 + 0.4 * hash(prop.xy + 3.0))) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
        vColour = vec3(0.0);
        vDistance = 0.0;
        vSunMap = kNoSunMap;
        return;
    }
    float yaw = facing > 0.005 ? (facing - 0.01) / 0.44 * 6.2832 : hash(prop.xy) * 6.2832;
    mat2 turn = mat2(cos(yaw), sin(yaw), -sin(yaw), cos(yaw));
    // Never thinner than a pixel and a bit, so far posts do not flicker away.
    float thinnest = kind > 0.5 ? 0.15 : 0.1;
    float widen = kind > 1.5 && (kind < 14.5 || kind > 15.5) ? 1.0 : max(1.0, 1.2 * max(distance, 1.0) * frame.props.y / thinnest);
    // People (GpuShapes' marketGoer): shifting their weight, their hands at work.
    vec3 at = position;
    vec2 normal2 = normal.xz;
    bool walks = kind == 59.0 || (kind > 71.5 && kind < 74.5);
    const float kWalkM = 8.0;   // either way from where they are set out (raceview_road.cpp's kWalkM)
    bool sits = (kind > 46.5 && kind < 50.5) || kind == 58.0 || kind == 71.0;
    float walked = walks ? fract(frame.wind.x * 1.15 / (4.0 * kWalkM) + hash(prop.xy)) * 4.0 * kWalkM : 0.0;
    if (kind == 88.0) {
        // Skiers in file: one leg and the other arm forward, a push and a glide. RaceView moves them along their trail.
        float code = floor(colour.a * 255.0 + 0.5);
        float skier = floor(code / 8.0);
        float part = code - 8.0 * skier;
        float stride = frame.wind.x * 4.4 + skier * 1.7;
        float push = (part == 1.0 || part == 4.0 ? 1.0 : -1.0) * sin(stride);
        if (part > 2.5)
            at.x += (0.35 * push - 0.18) * clamp((1.34 - at.y) / 0.3, 0.0, 1.0);
        else if (part > 0.5)
            at.x += 0.36 * push * max(0.84 - at.y, 0.0) / 0.84;
        else
            at.y += 0.02 * sin(2.0 * stride);
        at.y += 0.09;   // on the groomed snow
    } else if (kind == 82.0) {
        // Racehorses at the gallop: which one, and what of it moves, in the paint's alpha (GpuShapes' raceHorses).
        const float kHalfStraightM = 75.0, kBendM = 20.0, kGallopMps = 13.0;   // racescenery.h's kTrack...
        float code = floor(colour.a * 255.0 + 0.5);
        float horse = floor(code / 8.0);
        float leg = code - 8.0 * horse;
        float middle = horse < 0.5 ? 6.0 : horse < 1.5 ? 4.6 : horse < 2.5 ? 1.8 : horse < 3.5 ? 0.4 : horse < 4.5 ? -3.4 : horse < 5.5 ? -4.8 : horse < 6.5 ? -6.6 : -9.6;
        float stride = frame.wind.x * 14.0 + horse * 2.1;
        if (leg > 0.5) {
            // The hind pair, then the front pair, each a little apart.
            float swing = stride + (leg > 2.5 ? 2.6 : 0.0) + (mod(leg, 2.0) < 0.5 ? 0.6 : 0.0);
            float below = max(1.15 - at.y, 0.0);
            at.x += below * 0.72 * sin(swing);
            at.y += below * 0.34 * max(cos(swing), 0.0);
        }
        at.y += 0.07 * sin(stride + 0.8) + (position.x - middle) * 0.05 * cos(stride);
        // Round the oval: the near straight, the bend, the far straight, the other bend.
        float lap = 4.0 * kHalfStraightM + 6.2832 * kBendM;
        float gap = 1.1 * sin(frame.wind.x * 0.21 + 2.4 * horse);   // they change places
        float run = mod(frame.wind.x * kGallopMps + 335.0 + at.x + gap, lap);
        float out_ = kBendM + at.z;
        float bend = 3.14159 * kBendM;
        float about = run < 2.0 * kHalfStraightM ? 0.0
            : run < 2.0 * kHalfStraightM + bend ? (run - 2.0 * kHalfStraightM) / kBendM
            : run < 4.0 * kHalfStraightM + bend ? 3.14159 : (run - 4.0 * kHalfStraightM) / kBendM;
        float straight = run < 2.0 * kHalfStraightM ? run - kHalfStraightM
            : run < 2.0 * kHalfStraightM + bend ? kHalfStraightM
            : run < 4.0 * kHalfStraightM + bend ? 3.0 * kHalfStraightM + bend - run : -kHalfStraightM;
        at.xz = vec2(straight + out_ * sin(about), out_ * cos(about));
        normal2 = vec2(normal.x * cos(about) + normal.z * sin(about), normal.z * cos(about) - normal.x * sin(about));
    } else if (kind == 92.0) {
        // Each car on its way (GpuShapes' avenueTraffic): off one end and in at the other, where the next stretch's comes up.
        if (colour.a < 0.95) {
            float car = floor(colour.a * 255.0 / 8.0 + 0.1);
            float middle = car < 0.5 ? -78.0 : car < 1.5 ? -52.0 : car < 2.5 ? -30.0 : car < 3.5 ? 6.0 : car < 4.5 ? 34.0 : 58.0;
            at.x += mod(middle + 7.5 * frame.wind.x + 90.0, 180.0) - 90.0 - middle;
        }
    } else if (kind == 97.0) {
        // Round and round in the lift, one above the other, leaning into the turn.
        float pilot = floor(colour.a * 255.0 / 8.0 + 0.1);
        float round = (pilot < 0.5 ? 0.17 : -0.14) * frame.wind.x + 2.6 * pilot;
        float way = pilot < 0.5 ? 1.0 : -1.0;
        at *= 1.6;   // larger than life, to be seen from the road
        float lean = 0.32 * way;
        at.yz = vec2(at.y * cos(lean) - at.z * sin(lean), at.z * cos(lean) + at.y * sin(lean));
        float radius = 34.0 + 16.0 * pilot;
        mat2 going = mat2(cos(round), sin(round), -sin(round), cos(round));
        at.xz = going * vec2(at.x * way, at.z - radius);
        normal2 = going * normal2;
        at.y += 26.0 * pilot + 4.0 * sin(0.11 * frame.wind.x + 2.0 * pilot);
    } else if (kind > 94.5 && kind < 96.5) {
        // Drifting along, up a little, down a little.
        at.x += 40.0 * sin(0.013 * frame.wind.x + 6.0 * hash(prop.xy));
        at.y += 5.0 * sin(0.05 * frame.wind.x + 9.0 * hash(prop.yx));
    } else if (kind == 91.0 && colour.a < 0.05) {
        // A horse and carriage at the trot (GpuShapes' horseCarriage), as fast as RaceView moves them: diagonal legs together.
        const float kTrotMps = 3.2, kHorseX = 2.2;
        float part = floor(colour.a * 255.0 + 0.5);
        float gone = kTrotMps * frame.wind.x + 5.0 * floor(prop.z);
        float stride = 2.86 * gone;
        float bob = 0.028 * sin(2.0 * stride);
        if (part < 4.5) {
            bool hind = part > 2.5;
            float own = stride + (part == 1.0 || part == 4.0 ? 0.0 : 3.14159);
            float knee = (hind ? 0.8 : 1.25) * pow(max(cos(own + 0.5), 0.0), 2.0);
            float legX = kHorseX + (hind ? -0.66 : 0.5);
            vec2 leg = vec2(at.y, -at.x);   // swung() forwards is towards -y
            leg = swung(leg, vec2(0.6, -legX - (hind ? -0.1 : 0.0)), -knee * smoothstep(0.68, 0.54, position.y));
            leg = swung(leg, vec2(1.15, -legX), 0.46 * sin(own));
            at.xy = vec2(-leg.y, leg.x + 0.5 * bob);
        } else if (part < 7.5) {
            at.y += bob;
            if (part == 6.0) {
                vec2 neck = swung(vec2(at.y, -at.x), vec2(1.45, -kHorseX - 0.5), 0.05 * sin(2.0 * stride + 0.9) + 0.07 * sin(frame.wind.x * 0.7));
                at.xy = vec2(-neck.y, neck.x);
            } else if (part == 7.0) {
                at.z += 0.13 * sin(stride) * max(1.45 - position.y, 0.0);
                at.x -= 0.1 * max(1.4 - position.y, 0.0);
            }
        } else {
            vec2 hub = part < 8.5 ? vec2(-0.35, 0.42) : vec2(-2.15, 0.56);
            float rolled = -gone / hub.y;
            at.xy = hub + mat2(cos(rolled), sin(rolled), -sin(rolled), cos(rolled)) * (at.xy - hub);
        }
    } else if (walks) {
        // Out walking (GpuShapes' marketGoer and dog): what moves is in the paint's alpha.
        float code = floor(colour.a * 255.0 + 0.5);
        if (code < 16.0) {
            float who = floor(code / 8.0);
            float part = code - 8.0 * who;
            vec2 middle = kind != 72.0 ? vec2(0.0, 0.5) : who < 0.5 ? vec2(-0.35, 0.5) : vec2(0.35, 0.42);   // where they stand
            const float kHipM = 0.82, kSwing = 0.42;   // 4.6: two steps of that swing, so no foot slides
            float stride = walked * 4.6 + 1.1 * who;
            float own = stride + (part == 1.0 || part == 4.0 ? 0.0 : 3.14159);   // each leg with the other arm
            if (part < 2.5) {
                float knee = 0.07 + 0.95 * pow(max(cos(own + 0.45), 0.0), 2.0);
                at.yz = swung(at.yz, vec2(0.43, middle.y), -knee * smoothstep(0.5, 0.36, position.y));
                at.yz = swung(at.yz, vec2(kHipM, middle.y), kSwing * sin(own));
            } else if (part < 4.5) {
                at.yz = swung(at.yz, vec2(1.0, middle.y), (0.3 + 0.25 * sin(own)) * smoothstep(1.06, 0.94, position.y));
                at.yz = swung(at.yz, vec2(1.26, middle.y), 0.4 * sin(own));
            } else {
                // The shoulders turn against the hips; now and then a look aside.
                float look = 0.6 * smoothstep(0.3, 0.8, abs(sin(frame.wind.x * 0.31 + 9.0 * hash(prop.xy) + 1.4 * who))) * (who < 0.5 ? -1.0 : 1.0);
                float about = 0.09 * sin(stride) * smoothstep(0.85, 1.2, position.y) + look * smoothstep(1.36, 1.46, position.y);
                at.xz = middle + mat2(cos(about), sin(about), -sin(about), cos(about)) * (at.xz - middle);
            }
            at.y -= kHipM * (1.0 - cos(kSwing * sin(stride)));
            at.x += 0.02 * cos(stride) * smoothstep(0.0, 0.8, position.y);
        } else if (code < 20.0) {
            float own = walked * 11.0 + (code < 18.5 ? 0.0 : 3.14159);
            float below = max(0.36 - position.y, 0.0);
            at.z -= sin(own) * below * 0.6;
            at.y += max(cos(own), 0.0) * below * 0.25;
        } else if (code < 30.0) {
            at.x += 0.45 * sin(frame.wind.x * 13.0 + 9.0 * hash(prop.xy) + code) * max(position.y - 0.5 * (0.6 + (code - 20.0) / 20.0), 0.0);
        }
    } else if (kind == 27.0) {
        at.x += 0.012 * sin(frame.wind.x * 1.7 + 6.0 * hash(prop.xy) + 9.0 * position.x) * smoothstep(0.2, 0.4, position.y);
    } else if (sits && colour.a < 0.95) {
        // Sitting (GpuShapes' sitter) at a picnic, on a bench, over a book or at chess: a bite, a sip, a page, a move now
        // and then, a chat between.
        float code = floor(colour.a * 255.0 + 0.5);
        float who = floor(code / 8.0);
        float part = code - 8.0 * who;
        bool picnic = kind < 50.5 && kind > 48.5, reads = kind == 71.0, chess = kind == 58.0;
        // Where, which way they face, how high.
        vec4 seat = picnic ? (who < 0.5 ? vec4(-0.85, 0.3, -1.0, 0.03) : vec4(0.9, 0.35, 0.9, 0.03))
            : chess ? (who < 0.5 ? vec4(-0.85, 0.0, -1.5708, 0.44) : vec4(0.85, 0.0, 1.5708, 0.44))
            : reads ? vec4(-0.4, 0.0, -0.05, 0.46)
            : kind == 48.0 ? vec4(0.3, 0.0, 0.1, 0.46) : who < 0.5 ? vec4(-0.35, 0.0, 0.15, 0.46) : vec4(0.35, 0.0, -0.15, 0.46);
        mat2 own = mat2(cos(seat.z), sin(seat.z), -sin(seat.z), cos(seat.z));
        vec3 from = vec3(at.x - seat.x, at.y - seat.w, at.z - seat.y);
        from.xz = own * from.xz;
        float seconds = frame.wind.x + 40.0 * hash(prop.xy) + 4.3 * who;
        float meal = fract(seconds / (8.5 + 1.7 * who));
        float lift = 0.0, reaches = 0.0, sweeps = 0.0;
        float talks = 0.0;
        if (reads) {
            float leafed = fract(seconds / 6.5);
            sweeps = smoothstep(0.0, 0.08, leafed) - smoothstep(0.2, 0.32, leafed);
            if (part == 7.0) {
                float over = 3.0 * smoothstep(0.07, 0.19, leafed);
                from.xz = vec2(0.0, from.z) + from.x * vec2(cos(over), sin(over));
            }
        } else if (chess) {
            const float kMoveSec = 11.0;
            float moves = (frame.wind.x + 40.0 * hash(prop.xy)) / kMoveSec + 0.5 * who;
            float move = fract(moves);
            reaches = smoothstep(0.0, 0.1, move) - smoothstep(0.22, 0.33, move);
            if (part == 7.0) {
                float done = smoothstep(0.1, 0.21, move);
                bool back = mod(floor(moves), 2.0) > 0.5;
                from.z -= 0.1 * (back ? 1.0 - done : done);
                from.y += 0.05 * sin(3.14159 * done);
                reaches = 0.0;
            }
        } else {
            bool holds = picnic || kind == 48.0 || who > 0.5;
            lift = holds ? smoothstep(0.0, 0.1, meal) - smoothstep(0.2 + 0.06 * who, 0.33 + 0.06 * who, meal) : 0.0;
            talks = kind == 48.0 ? 0.0 : smoothstep(0.6, 0.66, meal) * (1.0 - smoothstep(0.92, 1.0, meal));
        }
        const vec2 kShoulder = vec2(0.53, 0.05), kElbow = vec2(0.3, -0.04);
        bool right = part < 2.5;
        if (part < 4.5) {
            // Up to the mouth, or a hand held up in talk; at chess a chin on the left one; out over the board.
            float wave = right ? lift : chess ? 0.93 * (1.0 - reaches) * (1.0 - 0.7 * who) : 0.35 * talks * (0.6 + 0.4 * sin(seconds * 4.7));
            float out_ = right ? reaches : 0.0;
            if (part == 2.0 || part == 4.0) {
                float along = clamp((-0.04 - from.z) / 0.23, 0.0, 1.3);
                from.x -= (right ? 0.1 : -0.1) * wave * along + (right ? 0.2 * sweeps * along : 0.0);
                from.y += right ? 0.09 * sweeps * along : 0.0;
                from.yz = swung(from.yz, kElbow, 1.24 * wave - 0.7 * out_);
            }
            from.yz = swung(from.yz, kShoulder, 0.91 * wave + 1.03 * out_);
        }
        if (part == 6.0) {
            // Turned to the other one, or down to the food, the page, the board; tipped back for a sip.
            float glance = smoothstep(-0.2, 0.5, sin(seconds * 0.43)) * (1.0 - lift);
            float look = picnic ? (who < 0.5 ? 1.0 : -1.0) * (0.15 + 0.65 * glance)
                : kind == 47.0 ? (who < 0.5 ? -0.75 : 0.75) * glance
                : kind == 48.0 ? 0.7 * sin(seconds * 0.31) * (1.0 - lift) : reads ? 0.5 * smoothstep(0.6, 0.9, sin(seconds * 0.37)) : 0.0;
            float down = reads ? 0.3 - 0.3 * smoothstep(0.6, 0.9, sin(seconds * 0.37)) : chess ? 0.3 - 0.25 * smoothstep(0.5, 0.9, sin(seconds * 0.4)) : 0.0;
            float chews = picnic ? smoothstep(0.2, 0.3, meal) * (1.0 - smoothstep(0.5, 0.6, meal)) : 0.0;
            mat2 about = mat2(cos(look), sin(look), -sin(look), cos(look));
            from.xz = about * (from.xz - vec2(0.0, 0.04)) + vec2(0.0, 0.04);
            from.yz = swung(from.yz, vec2(0.61, 0.05), 0.22 * lift * (picnic ? who : 1.0) - down - 0.05 * talks * sin(seconds * 5.1));
            from.y += 0.006 * chews * sin(seconds * 9.0);
        }
        if (part < 6.5)
            from.z -= (0.04 * lift + 0.2 * reaches + (chess ? 0.06 : 0.0)) * clamp(from.y / 0.6, 0.0, 1.2);
        from.y += seat.w;
        at = vec3(0.0, from.y, 0.0);
        at.xz = transpose(own) * from.xz + seat.xy;
    } else if (kind == 91.0 && colour.a < 0.95) {
        // Riding in the carriage: jogged a little by the trot, swaying from the seat, now and then a look around.
        bool coachman = position.x > -1.2;
        float who = coachman ? 0.0 : position.z < 0.0 ? 1.0 : 2.0;
        float seat = coachman ? 1.39 : 1.2;
        float gone = 3.2 * frame.wind.x + 5.0 * floor(prop.z);
        float upM = max(position.y - seat, 0.0);
        vec2 neck = coachman ? vec2(-0.52, 0.0) : vec2(-2.09, who < 1.5 ? -0.26 : 0.26);
        float looks = 0.6 * smoothstep(0.35, 0.8, abs(sin(frame.wind.x * 0.23 + 2.1 * who))) * (who == 1.0 ? -1.0 : 1.0) * smoothstep(0.58, 0.64, upM);
        at.xz = neck + mat2(cos(looks), sin(looks), -sin(looks), cos(looks)) * (at.xz - neck);
        at.y += 0.005 * sin(5.72 * gone + who) * smoothstep(0.0, 0.2, upM);
        at.z += 0.016 * upM * sin(frame.wind.x * 0.9 + 1.7 * who);
    } else if (colour.a < 0.95) {
        // Body and arms in step: each paint's alpha is 200 or 130 and the person's own rhythm.
        bool arm = colour.a < 0.7;
        float rhythm = (colour.a * 255.0 - (arm ? 130.0 : 200.0)) * 0.38 + hash(prop.xy) * 6.2832;
        at.xz += vec2(sin(frame.wind.x * 1.3 + rhythm), 0.6 * sin(frame.wind.x * 0.9 + 2.0 * rhythm)) * (kind == 64.0 || kind == 68.0 || kind == 69.0 ? 0.02 : 0.045 * position.y);
        if (arm)
            at.y += clamp((1.22 - position.y) / 0.27, 0.0, 1.2) * 0.2 * (0.5 + 0.5 * sin(frame.wind.x * 2.6 + rhythm + 3.0 * position.x));
    }
    bool smoke = kind == 87.0 || (kind == 78.0 && position.y > 9.0);
    float risen = 0.0;
    if (smoke) {
        // The fire's smoke: puffs rising one after another, growing, leaning with the wind, then gone.
        const float kPuffs = 9.0;
        float puff = floor(position.y - 9.5);
        risen = fract(puff / kPuffs + frame.wind.x * 0.09 + hash(prop.xy));
        float size = (0.55 + 2.1 * risen) * (1.0 - smoothstep(0.72, 1.0, risen));
        vec3 own = vec3(position.x, position.y - 10.0 - puff, position.z) * size;
        at = own + vec3(0.25 * sin(puff * 2.4 + 5.0 * risen), 1.6 + 5.2 * risen, 0.25 * cos(puff * 1.7 + 4.0 * risen));
    }
    if (kind == 84.0 || kind == 85.0) {
        // Afloat: slowly round a small circle, rocking a little.
        float round = (kind == 84.0 ? -0.1 : 0.08) * frame.wind.x + 6.2832 * hash(prop.xy);
        at.y += 0.03 * sin(frame.wind.x * 1.1 + 9.0 * hash(prop.xy)) + at.z * 0.03 * sin(frame.wind.x * 0.9);
        at.z += kind == 84.0 ? 3.5 : -2.5;
        mat2 going = mat2(cos(round), sin(round), -sin(round), cos(round));
        at.xz = going * at.xz;
        normal2 = going * normal2;
    }
    vec3 normal3 = normal;
    if (kind == 86.0) {
        float round = -0.55 * frame.wind.x;
        mat2 going = mat2(cos(round), sin(round), -sin(round), cos(round));
        at.xy = going * at.xy;
        at.y += 11.6;
        normal3.xy = going * normal.xy;
        normal2 = normal3.xz;
    }
    if (kind == 79.0) {
        // Skaters going round and round, pushing off from side to side.
        float stride = frame.wind.x * 2.2 + 9.0 * hash(prop.xy) + 0.6 * floor(colour.a * 255.0 / 8.0);
        at.x += 0.09 * sin(stride) * min(position.y, 1.2);
        float round = frame.wind.x * 0.42 + 6.2832 * hash(prop.xy);
        mat2 going = mat2(cos(round), sin(round), -sin(round), cos(round));
        at.xz = going * at.xz;
        normal2 = going * normal2;
    }
    float slopeAt = kind == 27.0 || kind == 82.0 || kind == 87.0 ? 0.0 : kind == 92.0 || kind == 88.0 || kind == 91.0 ? at.x : kind > 94.5 && kind < 103.5 ? 0.0 : position.x;
    if (kind == 87.0)   // from the top of its chimney
        at.y += rise - 1.2;
    if (walks) {
        // Out along the road, round, and back.
        const float kTurnM = 0.7;
        float about = 3.14159 * (smoothstep(-kTurnM, kTurnM, walked) + smoothstep(2.0 * kWalkM - kTurnM, 2.0 * kWalkM + kTurnM, walked)
                                 + smoothstep(4.0 * kWalkM - kTurnM, 4.0 * kWalkM + kTurnM, walked) - 1.0);
        mat2 heading = mat2(cos(about), sin(about), -sin(about), cos(about));
        at.xz = heading * vec2(-at.z, at.x);
        normal2 = heading * vec2(-normal.z, normal.x);
        at.x += walked < 2.0 * kWalkM ? walked - kWalkM : 3.0 * kWalkM - walked;
        slopeAt = at.x;
    }
    vec2 across = turn * at.xz * widen;
    vec2 flatNormal = turn * normal2;
    float up = (prop.z - frame.params.x) * frame.params.y - dot(fromEye, fromEye) / (2.0 * frame.params.z);
    vec3 foot = vec3(prop.x - frame.originEye.x, up, -(prop.y - frame.originEye.y));
    vec3 world = foot + vec3(across.x, at.y + slopeAt * rise * frame.params.y, across.y);
    if (smoke)
        world.xz += frame.wind.yz * (3.5 * risen * risen * (0.4 + frame.wind.w));
    gl_Position = frame.viewProjection * vec4(world, 1.0);
    vSunMap = sunMapPoint(world, 0.3);
    vec3 turned = normalize(vec3(flatNormal.x, normal3.y, flatNormal.y));
    vec3 light = toonLight(turned);
    // Posts and lamps are painted, bright even in shade; the rest is wood, straw and cloth.
    vColour = colour.rgb * (kind < 1.5 ? 0.25 + light : 0.08 + light);
    // Geraniums: red, pink, vermilion or white, each house its own.
    if (kind == 27.0 && colour.a < 0.1)
        vColour *= rise < 0.5 ? vec3(0.86, 0.13, 0.17) : rise < 1.5 ? vec3(0.9, 0.3, 0.53) : rise < 2.5 ? vec3(0.9, 0.23, 0.12) : vec3(0.95, 0.92, 0.9);
    // Snow on what faces the sky and stands still.
    if (frame.birds.w > 0.5 && colour.a > 0.95 && kind > 1.5 && !smoke)
        vColour = mix(vColour, vec3(0.93, 0.95, 0.99) * (0.08 + light), smoothstep(0.45, 0.75, normal.y));
    // A street lamp's glass glows after dark.
    if (kind == 1.0 && position.y > 4.3 && colour.r > 0.9)
        vColour = mix(vColour, vec3(1.7, 1.4, 0.8), frame.grade.y);
    // A snowplough's beacon, turning.
    if (kind == 89.0 && colour.r > 0.99 && colour.b < 0.1)
        vColour = mix(vec3(0.75, 0.32, 0.04), vec3(2.2, 1.2, 0.25), smoothstep(0.2, 0.9, sin(frame.wind.x * 7.0)));
    // The fire, and the cabin's lamplit window.
    if ((kind == 78.0 || kind == 80.0 || kind == 90.0) && colour.r > 0.95 && colour.b < 0.5)
        vColour = colour.rgb * (kind == 90.0 ? 1.35 + 0.6 * frame.grade.y : kind == 78.0 ? 1.15 + 0.15 * sin(frame.wind.x * 11.0 + 9.0 * position.y) : 1.0 + 0.6 * frame.grade.y);
    vDistance = distance;
}
