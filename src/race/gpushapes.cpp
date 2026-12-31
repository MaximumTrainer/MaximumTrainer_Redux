#include "gpushapes.h"

#include "racescenery.h"

#include <array>

#include <QByteArrayView>
#include <QHash>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <vector>

namespace GpuShapes {

namespace {

quint32 pack(const QColor &colour)
{
    return static_cast<quint32>(colour.red()) | (static_cast<quint32>(colour.green()) << 8)
        | (static_cast<quint32>(colour.blue()) << 16) | (static_cast<quint32>(colour.alpha()) << 24);
}

// Two axes square to \a along.
std::pair<QVector3D, QVector3D> across(const QVector3D &along)
{
    const QVector3D helper = std::abs(along.y()) < 0.9f ? QVector3D(0, 1, 0) : QVector3D(1, 0, 0);
    const QVector3D first = QVector3D::crossProduct(along, helper).normalized();
    return {first, QVector3D::crossProduct(along, first)};
}

// The same dice on every run, so every tree of a kind is the same tree.
class Dice
{
public:
    explicit Dice(quint32 seed) : m_state(seed * 2654435761u + 1u) {}
    float next()   // 0..1
    {
        m_state = m_state * 1664525u + 1013904223u;
        return static_cast<float>(m_state >> 8) / static_cast<float>(1u << 24);
    }
    float between(float low, float high) { return low + (high - low) * next(); }

private:
    quint32 m_state;
};

QColor shade(const QColor &colour, Dice &dice, int spread)
{
    return colour.lighter(100 + static_cast<int>(dice.between(-1.0f, 1.0f) * static_cast<float>(spread)));
}

// A crown of leafy balls round \a centre, within \a radii.
void crown(Builder &shapes, Dice &dice, const QVector3D &centre, const QVector3D &radii, const QColor &leaves, int balls)
{
    constexpr int rings = 4;
    constexpr int segments = 7;
    shapes.ball(centre, radii * 0.78f, shade(leaves, dice, 8), rings, segments);
    for (int ball = 1; ball < balls; ++ball) {
        const float around = dice.between(0.0f, 2.0f * static_cast<float>(M_PI));
        const float height = dice.between(-0.55f, 0.75f);
        const float out = std::sqrt(std::max(0.0f, 1.0f - height * height)) * 0.62f;
        const QVector3D at = centre
            + QVector3D(std::cos(around) * out * radii.x(), height * 0.6f * radii.y(), std::sin(around) * out * radii.z());
        const float size = dice.between(0.38f, 0.52f);
        shapes.ball(at, radii * size, shade(leaves, dice, 16), rings, segments);
    }
}

void broadleaf(Builder &shapes, bool near, const QColor &bark, const QColor &leaves, float trunkTop,
               const QVector3D &crownCentre, const QVector3D &crownRadii, quint32 seed)
{
    Dice dice(seed);
    shapes.tube({0, 0, 0}, {0, trunkTop, 0}, 0.032f, 0.022f, bark, near ? 6 : 4);
    if (near) {   // two boughs into the crown
        shapes.tube({0, trunkTop * 0.8f, 0}, {0.12f, trunkTop + 0.12f, 0.03f}, 0.016f, 0.01f, bark, 4);
        shapes.tube({0, trunkTop * 0.85f, 0}, {-0.1f, trunkTop + 0.1f, -0.05f}, 0.015f, 0.01f, bark, 4);
    }
    crown(shapes, dice, crownCentre, crownRadii, leaves, 9);
}

// A birch: a slender white trunk banded with dark marks, leaning a little,
// and a light, narrow crown of small clumps up its top half.
void birch(Builder &shapes, bool near)
{
    Dice dice(131);
    const QColor bark(0xe6, 0xe2, 0xd6);
    const QColor mark(0x3a, 0x36, 0x33);
    const QColor leaves(0x84, 0xa6, 0x48);
    constexpr float kTop = 0.86f;
    constexpr float kLean = 0.05f;
    auto trunkAt = [](float up) { return QVector3D(kLean * up * up, up, 0); };
    constexpr int pieces = 9;
    for (int piece = 0; piece < pieces; ++piece) {
        const float from = kTop * static_cast<float>(piece) / static_cast<float>(pieces);
        const float to = kTop * static_cast<float>(piece + 1) / static_cast<float>(pieces);
        const float fromRadius = 0.021f - 0.011f * from;
        const float toRadius = 0.021f - 0.011f * to;
        // Each piece white, with a short dark band at its top.
        const float band = to - (to - from) * dice.between(0.1f, 0.22f);
        if (!near) {
            if (piece % 3 == 0)
                shapes.tube(trunkAt(from), trunkAt(from + kTop / 3.0f), fromRadius, fromRadius - 0.011f * kTop / 3.0f, bark, 4);
            continue;
        }
        shapes.tube(trunkAt(from), trunkAt(band), fromRadius, toRadius, bark, 6);
        shapes.tube(trunkAt(band), trunkAt(to), toRadius * 1.02f, toRadius, mark, 6);
    }
    // One airy, narrow crown: clumps that overlap round the trunk, widest a
    // third of the way up, each with a softer one drooping under it as a birch's twigs do.
    constexpr int clumps = 11;
    for (int clump = 0; clump < clumps; ++clump) {
        const float share = static_cast<float>(clump) / static_cast<float>(clumps - 1);
        const float up = 0.42f + 0.46f * share;
        const float around = 2.4f * static_cast<float>(clump) + dice.between(-0.3f, 0.3f);
        const float wide = share < 0.3f ? 0.75f + 0.25f * share / 0.3f : 1.0f - 0.75f * (share - 0.3f) / 0.7f;
        const QVector3D out(std::cos(around), 0, std::sin(around));
        const QVector3D at = trunkAt(std::min(up, kTop)) + out * (0.095f * wide) + QVector3D(0, std::max(0.0f, up - kTop), 0);
        const float size = (0.062f + 0.055f * wide) * dice.between(0.92f, 1.08f);
        const QColor green = shade(leaves, dice, 14);
        shapes.ball(at, QVector3D(size, size * 1.05f, size), green, near ? 4 : 3, 7);
        if (share < 0.8f)
            shapes.ball(at + out * (size * 0.4f) - QVector3D(0, size * 0.62f, 0), QVector3D(size * 0.62f, size * 0.8f, size * 0.62f),
                        green.darker(107), 4, 7);
    }
}

void conifer(Builder &shapes, const QColor &needles, float slim, quint32 seed)
{
    Dice dice(seed);
    shapes.tube({0, 0, 0}, {0, 0.2f, 0}, 0.028f, 0.024f, QColor(0x5b, 0x40, 0x2c), 4);
    constexpr int tiers = 5;
    for (int tier = 0; tier < tiers; ++tier) {
        const float share = static_cast<float>(tier) / static_cast<float>(tiers);
        const float base = 0.12f + share * 0.7f;
        const float radius = slim * (0.34f - share * 0.27f);
        const float height = 0.34f - share * 0.08f;
        shapes.cone({0, base, 0}, radius, height, shade(needles, dice, 10), 9);
    }
}

void palm(Builder &shapes)
{
    const QColor bark(0x8a, 0x6a, 0x48);
    const QColor fronds(0x4f, 0x7a, 0x32);
    constexpr float kTop = 0.84f;
    constexpr int rings = 7;
    for (int ring = 0; ring < rings; ++ring) {
        const float from = kTop * static_cast<float>(ring) / static_cast<float>(rings);
        const float to = kTop * static_cast<float>(ring + 1) / static_cast<float>(rings);
        const float lean = 0.04f;   // a palm's trunk curves a little
        shapes.tube({lean * from * from, from, 0}, {lean * to * to, to, 0}, 0.042f - 0.012f * from, 0.04f - 0.012f * to,
                    ring % 2 == 0 ? bark : bark.darker(115), 6);
    }
    const QVector3D top(0.04f * kTop * kTop, kTop, 0);
    shapes.ball(top, QVector3D(0.05f, 0.05f, 0.05f), fronds.darker(130), 3, 5);
    constexpr int count = 11;
    Dice dice(91);
    for (int frond = 0; frond < count; ++frond) {
        const float around = 2.0f * static_cast<float>(M_PI) * (static_cast<float>(frond) + dice.next() * 0.4f)
            / static_cast<float>(count);
        const QVector3D out(std::cos(around), 0, std::sin(around));
        const QVector3D side = QVector3D::crossProduct(out, QVector3D(0, 1, 0));
        const float lift = dice.between(-0.04f, 0.06f);
        // Up and out from the crown, then arching down.
        const QVector3D spine[] = {top, top + out * 0.14f + QVector3D(0, 0.07f + lift, 0),
                                   top + out * 0.28f + QVector3D(0, 0.02f + lift, 0),
                                   top + out * 0.38f + QVector3D(0, -0.12f + lift, 0)};
        const float widths[] = {0.015f, 0.065f, 0.055f, 0.005f};
        const QColor colour = shade(fronds, dice, 12);
        for (int piece = 0; piece + 1 < 4; ++piece)
            shapes.leaf(spine[piece] - side * widths[piece], spine[piece] + side * widths[piece],
                        spine[piece + 1] + side * widths[piece + 1], spine[piece + 1] - side * widths[piece + 1], colour);
    }
}

void stonePine(Builder &shapes, bool near)
{
    Dice dice(57);
    const QColor bark(0x7a, 0x52, 0x36);
    const QColor needles(0x2f, 0x55, 0x2a);
    shapes.tube({0, 0, 0}, {0.02f, 0.72f, 0}, 0.03f, 0.02f, bark, near ? 6 : 4);
    for (const QVector3D &end : {QVector3D(0.22f, 0.86f, 0.05f), QVector3D(-0.2f, 0.85f, -0.06f), QVector3D(0.0f, 0.86f, 0.2f)})
        shapes.tube({0.02f, 0.66f, 0}, end, 0.016f, 0.01f, bark, 4);
    // A flat umbrella of needles.
    constexpr int balls = 9;
    shapes.ball({0, 0.9f, 0}, QVector3D(0.24f, 0.07f, 0.24f), needles, 4, 8);
    for (int ball = 1; ball < balls; ++ball) {
        const float around = dice.between(0.0f, 2.0f * static_cast<float>(M_PI));
        const float out = dice.between(0.12f, 0.28f);
        shapes.ball({std::cos(around) * out, 0.88f + dice.between(-0.02f, 0.04f), std::sin(around) * out},
                    QVector3D(0.14f, 0.06f, 0.14f), shade(needles, dice, 14), 4, 7);
    }
}

// An Aleppo pine: a slim grey-red trunk that leans and forks, its light
// green needles in loose clouds up its boughs, no two sides alike.
void aleppoPine(Builder &shapes, bool near)
{
    Dice dice(113);
    const QColor bark(0x86, 0x6c, 0x58);
    const QColor needles(0x5c, 0x76, 0x3e);
    const int sides = near ? 7 : 4;
    const QVector3D low(0.035f, 0.26f, 0.01f), fork(0.015f, 0.46f, -0.015f), top(0.07f, 0.84f, 0.02f);
    shapes.tube({0, 0, 0}, low, 0.023f, 0.0185f, bark, sides);
    shapes.ball(low, {0.0185f, 0.02f, 0.0185f}, bark, 3, sides);
    shapes.tube(low, fork, 0.0185f, 0.015f, bark, sides);
    shapes.tube(fork, top, 0.015f, 0.006f, bark, sides);
    struct Bough { QVector3D from, end; float size; };
    const std::array<Bough, 9> boughs{{{low, {-0.2f, 0.42f, 0.07f}, 0.105f}, {fork, {0.25f, 0.53f, 0.08f}, 0.125f}, {fork, {-0.05f, 0.56f, -0.24f}, 0.12f},
                                       {fork, {-0.21f, 0.63f, -0.03f}, 0.125f}, {fork, {0.06f, 0.6f, 0.23f}, 0.12f}, {{0.03f, 0.6f, 0}, {0.21f, 0.73f, -0.1f}, 0.12f},
                                       {{0.03f, 0.62f, 0}, {-0.1f, 0.79f, 0.1f}, 0.12f}, {{0.05f, 0.72f, 0.01f}, {0.13f, 0.86f, 0.08f}, 0.11f}, {top, {0.04f, 0.91f, -0.02f}, 0.105f}}};
    for (const Bough &bough : boughs) {
        shapes.tube(bough.from, bough.end, 0.0085f, 0.004f, bark, near ? 4 : 3);
        const QColor leaves = shade(needles, dice, 9);
        shapes.ball(bough.end + QVector3D(0, 0.012f, 0), QVector3D(1.22f, 0.86f, 1.22f) * bough.size, leaves, 4, 7);
        // A smaller cloud beside each, and a shaded one tucked under.
        const float around = dice.between(0.0f, 2.0f * static_cast<float>(M_PI));
        const QVector3D aside(std::cos(around) * bough.size * 0.85f, dice.between(-0.01f, 0.035f), std::sin(around) * bough.size * 0.85f);
        shapes.ball(bough.end + aside, QVector3D(0.94f, 0.66f, 0.94f) * bough.size, shade(needles, dice, 13), 4, 6);
        if (near)
            shapes.ball(bough.end - aside * 0.7f - QVector3D(0, 0.03f, 0), QVector3D(0.8f, 0.5f, 0.8f) * bough.size, leaves.darker(118), 3, 6);
    }
    // What joins them: the shaded inside of the crown.
    shapes.ball({0.02f, 0.68f, 0}, {0.19f, 0.2f, 0.18f}, needles.darker(130), 4, 7);
}

void olive(Builder &shapes, bool near)
{
    Dice dice(23);
    const QColor bark(0x6b, 0x5d, 0x4f);
    shapes.tube({0, 0, 0}, {0.04f, 0.4f, 0}, 0.075f, 0.05f, bark, near ? 7 : 4);
    shapes.tube({0.03f, 0.3f, 0}, {0.16f, 0.52f, 0.04f}, 0.035f, 0.02f, bark, near ? 5 : 3);
    shapes.tube({0.03f, 0.3f, 0}, {-0.12f, 0.5f, -0.05f}, 0.035f, 0.02f, bark, near ? 5 : 3);
    crown(shapes, dice, {0.02f, 0.64f, 0}, QVector3D(0.34f, 0.24f, 0.34f), QColor(0x6f, 0x7a, 0x55), 10);
}

void cypress(Builder &shapes)
{
    Dice dice(77);
    const QColor green(0x2c, 0x5a, 0x2e);
    shapes.tube({0, 0, 0}, {0, 0.08f, 0}, 0.018f, 0.016f, QColor(0x5b, 0x40, 0x2c), 4);
    shapes.ball({0, 0.5f, 0}, QVector3D(0.08f, 0.47f, 0.08f), green, 7, 8);
    for (int ball = 0; ball < 4; ++ball)
        shapes.ball({dice.between(-0.025f, 0.025f), 0.3f + 0.12f * static_cast<float>(ball), dice.between(-0.025f, 0.025f)},
                    QVector3D(0.065f, 0.2f, 0.065f) * (1.0f - 0.15f * static_cast<float>(ball)), shade(green, dice, 12), 4, 6);
}

// A pollard willow: a stout gnarled trunk cut off at head height, its knuckled
// head sprouting a mop of thin upright shoots.
void pollardWillow(Builder &shapes, bool near)
{
    Dice dice(211);
    const QColor bark(0x6a, 0x5e, 0x4c);
    const QColor leaves(0x8f, 0xa8, 0x5c);
    constexpr float kHead = 0.42f;
    shapes.tube({0, 0, 0}, {0.015f, kHead * 0.55f, 0.01f}, 0.085f, 0.065f, bark, near ? 8 : 5);
    shapes.tube({0.015f, kHead * 0.55f, 0.01f}, {0, kHead, 0}, 0.065f, 0.095f, bark, near ? 8 : 5);
    shapes.ball({0, kHead, 0}, QVector3D(0.12f, 0.07f, 0.12f), bark.darker(112), near ? 4 : 3, near ? 8 : 5);
    // The shoots: upright sheaves of leaves fanning out of the head, the outer
    // ones lower and leaning out, bare wood showing at their feet.
    shapes.ball({0, 0.63f, 0}, QVector3D(0.17f, 0.19f, 0.17f), leaves.darker(112), 4, 7);
    auto sheaf = [&](float around, float out, float up, float tall) {
        const QVector3D way(std::cos(around), 0, std::sin(around));
        shapes.tube(QVector3D(0, kHead + 0.02f, 0) + way * 0.08f, QVector3D(0, up - 0.4f * tall, 0) + way * out, 0.014f, 0.008f, bark, 3);
        shapes.ball(QVector3D(0, up, 0) + way * out, QVector3D(0.095f, tall, 0.095f) * dice.between(0.9f, 1.1f), shade(leaves, dice, 14), 4, 6);
    };
    for (int shoot = 0; shoot < 8; ++shoot)
        sheaf(0.785f * static_cast<float>(shoot) + dice.between(-0.15f, 0.15f), 0.21f, 0.61f + dice.between(-0.03f, 0.03f), 0.14f);
    for (int shoot = 0; shoot < 5; ++shoot)
        sheaf(1.257f * static_cast<float>(shoot) + 0.4f, 0.11f, 0.76f + dice.between(-0.03f, 0.03f), 0.17f);
    sheaf(0.0f, 0.0f, 0.83f, 0.16f);
}

// A poplar of the Scheldt valley: a tall bare trunk, a high narrow crown.
void poplar(Builder &shapes, bool near)
{
    Dice dice(307);
    const QColor bark(0x8c, 0x86, 0x76);
    const QColor leaves(0x6c, 0x92, 0x42);
    shapes.tube({0, 0, 0}, {0.01f, 0.86f, 0}, 0.022f, 0.008f, bark, near ? 6 : 4);
    constexpr int clumps = 9;
    for (int clump = 0; clump < clumps; ++clump) {
        const float share = static_cast<float>(clump) / static_cast<float>(clumps - 1);
        const float around = 2.4f * static_cast<float>(clump);
        const float out = 0.055f * (1.0f - 0.7f * share);
        const float wide = (0.105f - 0.06f * share) * dice.between(0.9f, 1.1f);
        shapes.ball({std::cos(around) * out, 0.42f + 0.48f * share, std::sin(around) * out},
                    QVector3D(wide, 0.12f, wide), shade(leaves, dice, 12), 5, 7);
    }
}

} // namespace

void Builder::add(const QVector3D &position, const QVector3D &normal, const QColor &colour)
{
    vertices.append({position.x(), position.y(), position.z(), normal.x(), normal.y(), normal.z(), pack(colour)});
}

void Builder::flatTriangle(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QColor &colour)
{
    const QVector3D normal = QVector3D::crossProduct(b - a, c - a).normalized();
    add(a, normal, colour);
    add(b, normal, colour);
    add(c, normal, colour);
}

void Builder::tube(const QVector3D &from, const QVector3D &to, float fromRadius, float toRadius, const QColor &colour,
                   int sides)
{
    const QVector3D axis = to - from;
    if (axis.lengthSquared() < 1e-10f)
        return;
    const QVector3D along = axis.normalized();
    const auto [first, second] = across(along);
    // The sides lean in as the tube narrows: a cone's normals tip up.
    const float slope = (fromRadius - toRadius) / axis.length();
    auto direction = [&](int step) {
        const float angle = 2.0f * static_cast<float>(M_PI) * static_cast<float>(step) / static_cast<float>(sides);
        return first * std::cos(angle) + second * std::sin(angle);
    };
    for (int step = 0; step < sides; ++step) {
        const QVector3D outA = direction(step);
        const QVector3D outB = direction(step + 1);
        const QVector3D a = from + outA * fromRadius, b = from + outB * fromRadius;
        const QVector3D c = to + outB * toRadius, d = to + outA * toRadius;
        const QVector3D normalA = (outA + along * slope).normalized();
        const QVector3D normalB = (outB + along * slope).normalized();
        add(a, normalA, colour);
        add(b, normalB, colour);
        add(c, normalB, colour);
        add(a, normalA, colour);
        add(c, normalB, colour);
        add(d, normalA, colour);
        if (fromRadius > 0.0f) {
            add(from, -along, colour);
            add(b, -along, colour);
            add(a, -along, colour);
        }
        if (toRadius > 0.0f) {
            add(to, along, colour);
            add(d, along, colour);
            add(c, along, colour);
        }
    }
}

void Builder::body(const QVector<Section> &sections, const QColor &colour, int sides, float yaw)
{
    const QVector3D aside(std::cos(yaw), 0, -std::sin(yaw)), back(std::sin(yaw), 0, std::cos(yaw));
    auto turnOf = [&](int step) { return -2.0f * static_cast<float>(M_PI) * static_cast<float>(step) / static_cast<float>(sides); };
    auto point = [&](qsizetype ring, int step) {
        const Section &section = sections.at(ring);
        return section.middle + aside * (std::cos(turnOf(step)) * section.acrossR) + back * (std::sin(turnOf(step)) * section.deepR);
    };
    auto normal = [&](qsizetype ring, int step) {
        const QVector3D up = point(std::min(ring + 1, sections.size() - 1), step) - point(std::max<qsizetype>(ring - 1, 0), step);
        const Section &section = sections.at(ring);
        const QVector3D round = aside * (std::sin(turnOf(step)) * section.acrossR) - back * (std::cos(turnOf(step)) * section.deepR);
        return QVector3D::crossProduct(round, up).normalized();
    };
    for (int step = 0; step < sides; ++step) {
        for (qsizetype ring = 0; ring + 1 < sections.size(); ++ring) {
            add(point(ring, step), normal(ring, step), colour);
            add(point(ring, step + 1), normal(ring, step + 1), colour);
            add(point(ring + 1, step + 1), normal(ring + 1, step + 1), colour);
            add(point(ring, step), normal(ring, step), colour);
            add(point(ring + 1, step + 1), normal(ring + 1, step + 1), colour);
            add(point(ring + 1, step), normal(ring + 1, step), colour);
        }
        const qsizetype top = sections.size() - 1;
        const QVector3D up(0, 1, 0);
        add(sections.first().middle, -up, colour);
        add(point(0, step + 1), -up, colour);
        add(point(0, step), -up, colour);
        add(sections.last().middle, up, colour);
        add(point(top, step), up, colour);
        add(point(top, step + 1), up, colour);
    }
}

void Builder::cone(const QVector3D &base, float radius, float height, const QColor &colour, int sides)
{
    const float slope = radius / height;
    auto out = [&](float step) {
        const float angle = 2.0f * static_cast<float>(M_PI) * step / static_cast<float>(sides);
        return QVector3D(std::sin(angle), 0, std::cos(angle));
    };
    const QVector3D top = base + QVector3D(0, height, 0);
    for (int step = 0; step < sides; ++step) {
        const auto at = static_cast<float>(step);
        const QVector3D outA = out(at);
        const QVector3D outB = out(at + 1.0f);
        add(base + outA * radius, (outA + QVector3D(0, slope, 0)).normalized(), colour);
        add(base + outB * radius, (outB + QVector3D(0, slope, 0)).normalized(), colour);
        add(top, (out(at + 0.5f) + QVector3D(0, slope, 0)).normalized(), colour);
        if (step > 0 && step + 1 < sides) {
            add(base + out(0.0f) * radius, {0, -1, 0}, colour);
            add(base + outB * radius, {0, -1, 0}, colour);
            add(base + outA * radius, {0, -1, 0}, colour);
        }
    }
}

void Builder::dropHidden()
{
    auto inside = [this](const QVector3D &point) {
        return std::any_of(m_balls.cbegin(), m_balls.cend(), [&point](const Ball &ball) {
            return ((point - ball.centre) / ball.radii).length() < ball.innerShare;
        });
    };
    // Several balls can hide a triangle between them: looked for at points all over it.
    auto hidden = [&inside](const QVector3D &a, const QVector3D &b, const QVector3D &c) {
        constexpr int kSteps = 6;
        for (int along = 0; along <= kSteps; ++along)
            for (int over = 0; along + over <= kSteps; ++over)
                if (!inside(a + (b - a) * (static_cast<float>(along) / kSteps) + (c - a) * (static_cast<float>(over) / kSteps)))
                    return false;
        return true;
    };
    QVector<Vertex> seen;
    seen.reserve(vertices.size());
    for (qsizetype at = 0; at + 2 < vertices.size(); at += 3) {
        auto corner = [&](qsizetype index) { return QVector3D(vertices.at(index).x, vertices.at(index).y, vertices.at(index).z); };
        const QVector3D a = corner(at), b = corner(at + 1), c = corner(at + 2);
        if (QVector3D::crossProduct(b - a, c - a).length() < 1e-9f || hidden(a, b, c))
            continue;
        seen << vertices.at(at) << vertices.at(at + 1) << vertices.at(at + 2);
    }
    vertices = seen;
}

void Builder::ball(const QVector3D &centre, const QVector3D &radii, const QColor &colour, int rings, int segments)
{
    m_balls.append({centre, radii, std::cos(static_cast<float>(M_PI) / static_cast<float>(segments))
                                       * std::cos(static_cast<float>(M_PI) / (2.0f * static_cast<float>(rings)))});
    auto unit = [&](int ring, int segment) {
        const float polar = static_cast<float>(M_PI) * static_cast<float>(ring) / static_cast<float>(rings);
        const float around = 2.0f * static_cast<float>(M_PI) * static_cast<float>(segment) / static_cast<float>(segments);
        return QVector3D(std::sin(polar) * std::cos(around), std::cos(polar), std::sin(polar) * std::sin(around));
    };
    auto corner = [&](int ring, int segment) {
        const QVector3D direction = unit(ring, segment);
        const QVector3D normal = QVector3D(direction.x() / radii.x(), direction.y() / radii.y(), direction.z() / radii.z());
        add(centre + direction * radii, normal.normalized(), colour);
    };
    for (int ring = 0; ring < rings; ++ring)
        for (int segment = 0; segment < segments; ++segment) {
            corner(ring, segment);
            corner(ring + 1, segment + 1);
            corner(ring + 1, segment);
            corner(ring, segment);
            corner(ring, segment + 1);
            corner(ring + 1, segment + 1);
        }
}

void Builder::leaf(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QVector3D &d, const QColor &colour)
{
    flatTriangle(a, b, c, colour);
    flatTriangle(a, c, d, colour);
    flatTriangle(a, c, b, colour);
    flatTriangle(a, d, c, colour);
}

void Builder::box(const QVector3D &baseCentre, const QVector3D &size, const QColor &colour, float yaw)
{
    const float cosYaw = std::cos(yaw);
    const float sinYaw = std::sin(yaw);
    auto at = [&](float x, float y, float z) {
        const float dx = x * size.x() / 2.0f;
        const float dz = z * size.z() / 2.0f;
        return baseCentre + QVector3D(dx * cosYaw - dz * sinYaw, y * size.y(), dx * sinYaw + dz * cosYaw);
    };
    const QVector3D corners[8] = {at(-1, 0, -1), at(1, 0, -1), at(1, 0, 1), at(-1, 0, 1),
                                  at(-1, 1, -1), at(1, 1, -1), at(1, 1, 1), at(-1, 1, 1)};
    // Each face counter-clockwise from outside.
    const int faces[6][4] = {{0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}, {4, 5, 6, 7}, {3, 2, 1, 0}};
    for (const auto &face : faces) {
        flatTriangle(corners[face[0]], corners[face[2]], corners[face[1]], colour);
        flatTriangle(corners[face[0]], corners[face[3]], corners[face[2]], colour);
    }
}

void Builder::pyramid(const QVector3D &baseCentre, float width, float depth, float height, const QColor &colour, float yaw)
{
    const float cosYaw = std::cos(yaw);
    const float sinYaw = std::sin(yaw);
    auto at = [&](float x, float z) {
        const float dx = x * width / 2.0f;
        const float dz = z * depth / 2.0f;
        return baseCentre + QVector3D(dx * cosYaw - dz * sinYaw, 0.0f, dx * sinYaw + dz * cosYaw);
    };
    const QVector3D apex = baseCentre + QVector3D(0, height, 0);
    const QVector3D corners[4] = {at(-1, -1), at(1, -1), at(1, 1), at(-1, 1)};
    for (int side = 0; side < 4; ++side)
        flatTriangle(corners[side], apex, corners[(side + 1) % 4], colour);
}

void Builder::quad(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QVector3D &d, const QColor &colour)
{
    flatTriangle(a, b, c, colour);
    flatTriangle(a, c, d, colour);
}

void Builder::gable(const QVector3D &baseCentre, float width, float depth, float height, const QColor &colour, float yaw)
{
    const float cosYaw = std::cos(yaw);
    const float sinYaw = std::sin(yaw);
    auto at = [&](float x, float y, float z) {
        const float dx = x * width / 2.0f;
        const float dz = z * depth / 2.0f;
        return baseCentre + QVector3D(dx * cosYaw - dz * sinYaw, y * height, dx * sinYaw + dz * cosYaw);
    };
    const QVector3D frontLeft = at(-1, 0, 1), frontRight = at(1, 0, 1), backRight = at(1, 0, -1), backLeft = at(-1, 0, -1);
    const QVector3D ridgeLeft = at(-1, 1, 0), ridgeRight = at(1, 1, 0);
    quad(frontLeft, frontRight, ridgeRight, ridgeLeft, colour);
    quad(backRight, backLeft, ridgeLeft, ridgeRight, colour);
    flatTriangle(backLeft, frontLeft, ridgeLeft, colour);
    flatTriangle(frontRight, backRight, ridgeRight, colour);
}

void Builder::dome(const QVector3D &centre, const QVector3D &radii, const QColor &colour, int rings, int segments)
{
    auto corner = [&](int ring, int segment) {
        const float polar = static_cast<float>(M_PI) / 2.0f * static_cast<float>(ring) / static_cast<float>(rings);
        const float around = 2.0f * static_cast<float>(M_PI) * static_cast<float>(segment) / static_cast<float>(segments);
        const QVector3D direction(std::sin(polar) * std::cos(around), std::cos(polar), std::sin(polar) * std::sin(around));
        const QVector3D normal(direction.x() / radii.x(), direction.y() / radii.y(), direction.z() / radii.z());
        add(centre + direction * radii, normal.normalized(), colour);
    };
    for (int ring = 0; ring < rings; ++ring)
        for (int segment = 0; segment < segments; ++segment) {
            corner(ring, segment);
            corner(ring + 1, segment + 1);
            corner(ring + 1, segment);
            corner(ring, segment);
            corner(ring, segment + 1);
            corner(ring + 1, segment + 1);
        }
}

namespace {

constexpr float kFootingM = 5.0f;   // walls run on this far below a landmark's foot

// A box from \a bottom to \a top, its walls run down to the footing when it stands on the ground.
void block(Builder &shapes, float x, float z, float width, float depth, float bottom, float top, const QColor &colour)
{
    const float from = bottom <= 0.0f ? -kFootingM : bottom;
    shapes.box({x, from, z}, {width, top - from, depth}, colour);
}

void steeple(Builder &shapes, float heightM)
{
    const QColor stone(0xd6, 0xcd, 0xba);
    const QColor slate(0x3f, 0x44, 0x4c);
    const float towerTop = heightM * 0.6f;
    block(shapes, 0, 0, 6.0f, 6.0f, 0, towerTop, stone);
    // The belfry's openings on each side.
    for (int side = 0; side < 4; ++side) {
        const float angle = static_cast<float>(side) * static_cast<float>(M_PI) / 2.0f;
        const QVector3D out(std::sin(angle), 0, std::cos(angle));
        // An arched opening with its louvres, a clock below.
        const QVector3D foot = out * 3.0f + QVector3D(0, towerTop - 4.6f, 0);
        shapes.box(foot, {1.9f, 2.4f, 0.12f}, slate, angle);
        shapes.tube(foot + QVector3D(0, 2.4f, 0) - out * 0.06f, foot + QVector3D(0, 2.4f, 0) + out * 0.06f, 0.95f, 0.95f, slate, 12);
        for (int louvre = 0; louvre < 4; ++louvre)
            shapes.box(foot + out * 0.08f + QVector3D(0, 0.3f + 0.6f * static_cast<float>(louvre), 0), {1.7f, 0.16f, 0.12f}, stone.darker(125), angle);
        const QVector3D clock = out * 3.0f + QVector3D(0, towerTop - 6.6f, 0);
        shapes.tube(clock, clock + out * 0.08f, 0.95f, 0.95f, QColor(0xf4, 0xf0, 0xe2), 16);
        shapes.box(clock + out * 0.1f, {0.12f, 0.7f, 0.06f}, slate, angle);
        shapes.box(clock + out * 0.1f + QVector3D(std::cos(angle) * 0.22f, -0.06f, -std::sin(angle) * 0.22f), {0.5f, 0.12f, 0.06f}, slate, angle);
    }
    for (const float up : {towerTop - 8.2f, towerTop - 0.35f})
        shapes.box({0, up, 0}, {6.5f, 0.35f, 6.5f}, stone.darker(110));
    shapes.pyramid({0, towerTop, 0}, 6.6f, 6.6f, heightM - towerTop - 1.6f, slate);
    const QColor iron(0x2c, 0x2c, 0x30);
    shapes.box({0, heightM - 2.0f, 0}, {0.14f, 2.0f, 0.14f}, iron);
    shapes.box({0, heightM - 0.8f, 0}, {0.9f, 0.14f, 0.14f}, iron);
}

// The Eiffel Tower on its real profile: four legs splayed over a 125 m
// square and curving in, the great arch on each face under the first floor,
// the legs still apart up to the second, then the lattice shaft braced
// crosswise on every face up to the top and its antenna. Bronze paint.
void eiffel(Builder &shapes, float heightM)
{
    const float scale = heightM / 330.0f;
    const QColor iron(0x86, 0x66, 0x4e);
    const QColor light(0xa4, 0x82, 0x66);
    const QColor shade(0x5e, 0x48, 0x3a);
    struct Level { float y, half, leg; };
    const std::array<Level, 10> kProfile{{
        {-kFootingM, 64.0f, 24.0f}, {30.0f, 50.0f, 19.0f}, {57.0f, 38.0f, 14.0f}, {86.0f, 29.0f, 11.0f}, {115.0f, 21.0f, 8.0f},
        {160.0f, 13.5f, 5.0f}, {200.0f, 9.5f, 3.6f}, {240.0f, 6.8f, 2.8f}, {262.0f, 5.6f, 2.4f}, {276.0f, 4.8f, 2.2f},
    }};
    auto at = [scale](float x, float y, float z) { return QVector3D(x, y, z) * scale; };
    const std::array<std::array<float, 2>, 4> kCorners{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
    for (std::size_t level = 0; level + 1 < kProfile.size(); ++level) {
        const Level &low = kProfile.at(level);
        const Level &high = kProfile.at(level + 1);
        for (const auto &[x, z] : kCorners) {
            const float lowIn = low.half - low.leg * 0.5f;
            const float highIn = high.half - high.leg * 0.5f;
            shapes.tube(at(x * lowIn, low.y, z * lowIn), at(x * highIn, high.y, z * highIn), low.leg * 0.5f * scale, high.leg * 0.5f * scale, iron, 4);
        }
        // Crosswise bracing on each face from the first floor up.
        if (low.y < 57.0f)
            continue;
        for (std::size_t corner = 0; corner < kCorners.size(); ++corner) {
            const auto &[ax, az] = kCorners.at(corner);
            const auto &[bx, bz] = kCorners.at((corner + 1) % kCorners.size());
            const float lowIn = low.half - low.leg * 0.5f;
            const float highIn = high.half - high.leg * 0.5f;
            const float brace = std::max(0.5f, low.leg * 0.14f) * scale;
            shapes.tube(at(ax * lowIn, low.y, az * lowIn), at(bx * highIn, high.y, bz * highIn), brace, brace, shade, 3);
            shapes.tube(at(bx * lowIn, low.y, bz * lowIn), at(ax * highIn, high.y, az * highIn), brace, brace, shade, 3);
        }
    }
    // The great arch on each face, springing from the legs under the first floor.
    constexpr int kArchPieces = 12;
    for (int face = 0; face < 4; ++face) {
        const float yaw = static_cast<float>(face) * static_cast<float>(M_PI) / 2.0f;
        const QVector3D along(std::cos(yaw), 0, std::sin(yaw));
        const QVector3D out(-std::sin(yaw), 0, std::cos(yaw));
        auto archAt = [&](int piece) {
            const float angle = static_cast<float>(M_PI) * static_cast<float>(piece) / kArchPieces;
            return (along * (36.0f * std::cos(angle)) + QVector3D(0, 14.0f + 26.0f * std::sin(angle), 0) + out * (46.0f - 5.0f * std::sin(angle))) * scale;
        };
        for (int piece = 0; piece < kArchPieces; ++piece)
            shapes.tube(archAt(piece), archAt(piece + 1), 2.6f * scale, 2.6f * scale, iron, 4);
        // The lattice band over the arch, up to the first floor.
        for (int piece = 1; piece < kArchPieces; ++piece) {
            const QVector3D under = archAt(piece);
            const QVector3D top = along * QVector3D::dotProduct(under, along) + out * (39.0f * scale) + QVector3D(0, 54.0f * scale, 0);
            shapes.tube(archAt(piece), top, 0.8f * scale, 0.8f * scale, shade, 3);
        }
    }
    // The floors: the first wide and deep with its gallery, the second, the top.
    shapes.box(at(0, 54.0f, 0), at(80.0f, 4.0f, 80.0f), iron);
    shapes.box(at(0, 58.0f, 0), at(78.0f, 3.0f, 78.0f), light);
    shapes.box(at(0, 61.0f, 0), at(76.0f, 1.0f, 76.0f), shade);
    shapes.box(at(0, 113.5f, 0), at(46.0f, 3.0f, 46.0f), iron);
    shapes.box(at(0, 116.5f, 0), at(44.0f, 1.5f, 44.0f), light);
    shapes.box(at(0, 274.0f, 0), at(12.0f, 6.0f, 12.0f), light);
    shapes.box(at(0, 280.0f, 0), at(9.0f, 7.0f, 9.0f), iron);
    shapes.pyramid(at(0, 287.0f, 0), 9.0f * scale, 9.0f * scale, 3.0f * scale, iron);
    shapes.tube(at(0, 289.0f, 0), at(0, 330.0f, 0), 1.2f * scale, 0.35f * scale, shade, 4);
}

void mast(Builder &shapes, float heightM)
{
    const float shaft = heightM * 0.62f;
    shapes.tube({0, -kFootingM, 0}, {0, shaft, 0}, 6.0f, 4.0f, QColor(0xe4, 0xe2, 0xdc), 8);
    constexpr int kBands = 6;
    const float bandM = (heightM - shaft) / kBands;
    for (int band = 0; band < kBands; ++band) {
        const float radius = 2.2f - static_cast<float>(band) * 0.25f;
        shapes.tube({0, shaft + static_cast<float>(band) * bandM, 0}, {0, shaft + static_cast<float>(band + 1) * bandM, 0},
                    radius, radius, band % 2 ? QColor(Qt::white) : QColor(0xd0, 0x2a, 0x22), 8);
    }
}

// A four-legged steel lattice from \a lowHalf at \a lowY to \a highHalf at
// \a highY, braced crosswise panel by panel, painted in seven bands that
// alternate between \a even and \a odd (pass the same twice for one colour).
void latticeSection(Builder &shapes, float lowY, float lowHalf, float highY, float highHalf, float legRadiusM, const QColor &even,
                    const QColor &odd)
{
    constexpr float kPanelM = 2.2f;
    const std::array<std::array<float, 2>, 4> corners{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
    const int panels = std::max(1, static_cast<int>(std::lround((highY - lowY) / kPanelM)));
    const float braceM = legRadiusM * 0.45f;
    for (int panel = 0; panel < panels; ++panel) {
        constexpr int kBands = 7;
        const QColor &colour = (panel * kBands / panels) % 2 ? odd : even;
        const float from = static_cast<float>(panel) / static_cast<float>(panels);
        const float to = static_cast<float>(panel + 1) / static_cast<float>(panels);
        const float y0 = lowY + (highY - lowY) * from, y1 = lowY + (highY - lowY) * to;
        const float h0 = lowHalf + (highHalf - lowHalf) * from, h1 = lowHalf + (highHalf - lowHalf) * to;
        // On a slope the ground falls away under one side: the legs run on
        // down into their footings, the braces stay clear of the ground.
        const bool onTheGround = panel == 0 && lowY <= 0.0f;
        const float legFromY = onTheGround ? -kFootingM : y0;
        const float legFromHalf = onTheGround ? h0 + (h0 - h1) * (y0 - legFromY) / (y1 - y0) : h0;
        for (std::size_t corner = 0; corner < corners.size(); ++corner) {
            const auto &[ax, az] = corners.at(corner);
            const auto &[bx, bz] = corners.at((corner + 1) % corners.size());
            shapes.tube({ax * legFromHalf, legFromY, az * legFromHalf}, {ax * h1, y1, az * h1}, legRadiusM, legRadiusM, colour, 4);
            const float braceFromY = onTheGround ? y0 + 0.3f : y0;
            shapes.tube({ax * h0, braceFromY, az * h0}, {bx * h1, y1, bz * h1}, braceM, braceM, colour, 3);
            shapes.tube({bx * h0, braceFromY, bz * h0}, {ax * h1, y1, az * h1}, braceM, braceM, colour, 3);
            shapes.tube({ax * h1, y1, az * h1}, {bx * h1, y1, bz * h1}, braceM * 1.2f, braceM * 1.2f, colour, 3);
        }
    }
}

// The cross on Mount Royal: a white steel lattice, its shaft rising from a
// four-legged base splayed over the ground, the arms a lattice too.
void cross(Builder &shapes, float heightM)
{
    const QColor steel(0xe2, 0xe4, 0xe6);
    const QColor brace(0xc6, 0xc9, 0xcc);
    constexpr float kHalf = 0.9f;
    constexpr float kBaseTop = 9.0f;
    constexpr float kBaseHalf = 3.4f;
    constexpr float kPanelM = 2.2f;
    const std::array<std::array<float, 2>, 4> kCorners{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
    latticeSection(shapes, 0, kBaseHalf, kBaseTop, kHalf, 0.12f, steel, steel);
    latticeSection(shapes, kBaseTop, kHalf, heightM, kHalf, 0.12f, steel, steel);
    // The arms, a lattice beam across the shaft.
    const float armY = heightM * 0.74f;
    const float armHalf = heightM * 0.19f;
    constexpr float kArmHalf = 1.25f;
    for (const float y : {armY - kArmHalf, armY + kArmHalf})
        for (const float z : {-kHalf, kHalf})
            shapes.tube({-armHalf, y, z}, {armHalf, y, z}, 0.12f, 0.12f, steel, 4);
    const int panels = static_cast<int>(std::lround(2.0f * armHalf / kPanelM));
    for (int panel = 0; panel <= panels; ++panel) {
        const float x = -armHalf + 2.0f * armHalf * static_cast<float>(panel) / static_cast<float>(panels);
        for (const float z : {-kHalf, kHalf})
            shapes.tube({x, armY - kArmHalf, z}, {x, armY + kArmHalf, z}, 0.06f, 0.06f, steel, 3);
        shapes.tube({x, armY + kArmHalf, -kHalf}, {x, armY + kArmHalf, kHalf}, 0.06f, 0.06f, steel, 3);
        shapes.tube({x, armY - kArmHalf, -kHalf}, {x, armY - kArmHalf, kHalf}, 0.06f, 0.06f, steel, 3);
        if (panel < panels) {
            const float next = -armHalf + 2.0f * armHalf * static_cast<float>(panel + 1) / static_cast<float>(panels);
            for (const float z : {-kHalf, kHalf})
                shapes.tube({x, armY - kArmHalf, z}, {next, armY + kArmHalf, z}, 0.05f, 0.05f, brace, 3);
        }
    }
    // The low fence round its foot.
    constexpr float kFenceHalf = 5.5f;
    for (std::size_t corner = 0; corner < kCorners.size(); ++corner) {
        const auto &[ax, az] = kCorners.at(corner);
        const auto &[bx, bz] = kCorners.at((corner + 1) % kCorners.size());
        shapes.tube({ax * kFenceHalf, 1.6f, az * kFenceHalf}, {bx * kFenceHalf, 1.6f, bz * kFenceHalf}, 0.05f, 0.05f, brace, 3);
        for (int post = 0; post < 6; ++post) {
            const float t = static_cast<float>(post) / 6.0f;
            const QVector3D at(kFenceHalf * (ax + (bx - ax) * t), 0, kFenceHalf * (az + (bz - az) * t));
            shapes.tube(at - QVector3D(0, kFootingM, 0), at + QVector3D(0, 1.6f, 0), 0.05f, 0.05f, brace, 3);
        }
    }
}

// Bethesda Fountain: the wide pool with its low stone rim, the two bronze basins the water falls from, and the Angel of the
// Waters on top, wings raised.
void fountain(Builder &shapes)
{
    const QColor stone(0xd2, 0xc6, 0xae);
    const QColor water(0x5a, 0x86, 0xa6);
    const QColor bronze(0x45, 0x5e, 0x50);
    const QColor foam(0x9c, 0xc0, 0xd8);
    // The low stone rim, and the water filling it just over its top.
    shapes.tube({0, -kFootingM, 0}, {0, 0.75f, 0}, 14.4f, 14.4f, stone, 40);
    shapes.tube({0, 0.0f, 0}, {0, 0.77f, 0}, 13.5f, 13.5f, water, 40);
    // The pedestal and its lower basin, the water spilling all round.
    shapes.tube({0, 0.77f, 0}, {0, 2.2f, 0}, 2.0f, 1.4f, stone, 12);
    shapes.tube({0, 2.2f, 0}, {0, 3.0f, 0}, 1.0f, 4.0f, bronze, 16);
    shapes.tube({0, 3.0f, 0}, {0, 3.15f, 0}, 4.0f, 4.0f, bronze.lighter(115), 16);
    shapes.tube({0, 0.77f, 0}, {0, 3.0f, 0}, 4.3f, 4.05f, foam, 16);
    // The column with its figures, the upper basin and its curtain.
    shapes.tube({0, 3.0f, 0}, {0, 5.4f, 0}, 0.7f, 0.6f, bronze, 8);
    for (int figure = 0; figure < 4; ++figure) {
        const float around = static_cast<float>(figure) * static_cast<float>(M_PI) / 2.0f + static_cast<float>(M_PI) / 4.0f;
        shapes.ball({0.9f * std::cos(around), 4.0f, 0.9f * std::sin(around)}, {0.35f, 0.6f, 0.35f}, bronze, 3, 6);
    }
    shapes.tube({0, 5.4f, 0}, {0, 6.0f, 0}, 0.6f, 2.2f, bronze, 12);
    // The angel: robes, a raised arm, a head, the wings spread up and back.
    const QVector3D feet(0, 6.0f, 0);
    shapes.tube(feet, feet + QVector3D(0, 1.7f, 0), 0.55f, 0.3f, bronze, 8);
    shapes.ball(feet + QVector3D(0, 2.0f, 0), {0.26f, 0.3f, 0.26f}, bronze, 3, 8);
    shapes.tube(feet + QVector3D(0.25f, 1.5f, 0.1f), feet + QVector3D(0.75f, 2.5f, 0.35f), 0.08f, 0.07f, bronze, 4);
    shapes.leaf(feet + QVector3D(-0.2f, 1.6f, -0.2f), feet + QVector3D(-1.9f, 3.0f, -0.6f), feet + QVector3D(-1.2f, 1.2f, -0.5f),
                feet + QVector3D(-0.6f, 2.6f, -0.4f), bronze);
    shapes.leaf(feet + QVector3D(0.2f, 1.6f, -0.2f), feet + QVector3D(1.9f, 3.0f, -0.6f), feet + QVector3D(1.2f, 1.2f, -0.5f),
                feet + QVector3D(0.6f, 2.6f, -0.4f), bronze);
}

void bowBridge(Builder &shapes)
{
    const QColor iron(0xe8, 0xe0, 0xcc);
    constexpr auto kHalfSpan = static_cast<float>(RaceScenery::Surroundings::kBowBridgeHalfSpanM);
    constexpr int kPieces = 16;
    // Shapes run x east, z south: along the span and across it.
    const float bearing = qDegreesToRadians(static_cast<float>(RaceScenery::Surroundings::kBowBridgeBearingDeg));
    const QVector3D along(std::sin(bearing), 0.0f, -std::cos(bearing));
    const QVector3D across(-along.z(), 0.0f, along.x());
    auto at = [&](float x, float y, float z) { return along * x + QVector3D(0.0f, y, 0.0f) + across * z; };
    auto deckAt = [](float x) { return 3.0f * (1.0f - (x / kHalfSpan) * (x / kHalfSpan)); };
    for (int piece = 0; piece < kPieces; ++piece) {
        const float x0 = -kHalfSpan + 2.0f * kHalfSpan * static_cast<float>(piece) / kPieces;
        const float x1 = -kHalfSpan + 2.0f * kHalfSpan * static_cast<float>(piece + 1) / kPieces;
        const float y0 = deckAt(x0), y1 = deckAt(x1);
        // The deck, its underside and its edges.
        shapes.quad(at(x0, y0, 1.6f), at(x1, y1, 1.6f), at(x1, y1, -1.6f), at(x0, y0, -1.6f), iron);
        shapes.quad(at(x0, y0 - 0.6f, -1.6f), at(x1, y1 - 0.6f, -1.6f), at(x1, y1 - 0.6f, 1.6f), at(x0, y0 - 0.6f, 1.6f), iron.darker(115));
        for (const float z : {-1.6f, 1.6f}) {
            shapes.quad(at(x0, y0 - 0.6f, z), at(x1, y1 - 0.6f, z), at(x1, y1, z), at(x0, y0, z), iron);
            shapes.tube(at(x0, y0 + 1.0f, z), at(x1, y1 + 1.0f, z), 0.07f, 0.07f, iron, 4);   // the rail
            shapes.tube(at(x0, y0, z), at(x0, y0 + 1.0f, z), 0.04f, 0.04f, iron, 3);
        }
    }
}

// The mill's four lattice sails, canvas on them, round an axle through the origin.
void millSails(Builder &shapes)
{
    const QColor wood(0x5a, 0x46, 0x36);
    const QColor canvas(0xf0, 0xe8, 0xd6);
    const QVector3D hub(0, 0, 4.6f);
    shapes.tube(hub - QVector3D(0, 0, 1.6f), hub + QVector3D(0, 0, 0.4f), 0.3f, 0.3f, wood, 6);
    constexpr float kSailM = 9.0f;
    constexpr float kFrameM = 1.7f;
    for (int sail = 0; sail < 4; ++sail) {
        const float angle = static_cast<float>(sail) * static_cast<float>(M_PI) / 2.0f;
        const QVector3D out(std::cos(angle), std::sin(angle), 0);
        const QVector3D across(-out.y(), out.x(), 0);
        shapes.tube(hub, hub + out * kSailM, 0.16f, 0.1f, wood, 4);
        const QVector3D frame0 = hub + out * 2.0f + across * kFrameM;
        const QVector3D frame1 = hub + out * kSailM + across * kFrameM;
        shapes.tube(frame0, frame1, 0.06f, 0.06f, wood, 3);
        constexpr int kBars = 9;
        for (int bar = 0; bar <= kBars; ++bar) {
            const QVector3D along = hub + out * (2.0f + (kSailM - 2.0f) * static_cast<float>(bar) / kBars);
            shapes.tube(along, along + across * kFrameM, 0.05f, 0.05f, wood, 3);
        }
        const QVector3D behind(0, 0, -0.08f);
        shapes.leaf(hub + out * 2.2f + behind, hub + out * (kSailM - 0.2f) + behind, hub + out * (kSailM - 0.2f) + across * (kFrameM - 0.1f) + behind,
                    hub + out * 2.2f + across * (kFrameM - 0.1f) + behind, canvas);
    }
}

// The Moulin de Longchamp: a pale stone tower, a little narrower at the
// top, its slate cap, four lattice sails on the front, and the tail pole
// down to the ground at the back that turned the cap into the wind.
// The sails turn, so they are a prop (kind 86).
void windmill(Builder &shapes)
{
    const QColor stone(0xe4, 0xdc, 0xc8);
    const QColor slate(0x6a, 0x6e, 0x74);
    const QColor dark(0x3e, 0x40, 0x44);
    const QColor wood(0x5a, 0x46, 0x36);
    shapes.tube({0, -kFootingM, 0}, {0, 10.0f, 0}, 4.2f, 3.7f, stone, 16);
    shapes.tube({0, 9.6f, 0}, {0, 16.6f, 0}, 4.3f, 0.0f, slate, 16);
    shapes.tube({0, 16.4f, 0}, {0, 18.0f, 0}, 0.1f, 0.1f, slate, 4);
    shapes.box({0, 0, 4.1f}, {1.2f, 2.2f, 0.2f}, QColor(0x4a, 0x42, 0x3a));
    shapes.box({0, 6.0f, 3.9f}, {0.9f, 1.2f, 0.2f}, dark);
    shapes.tube({0, 10.4f, -3.9f}, {0, 0.0f, -9.0f}, 0.18f, 0.18f, wood, 4);   // the tail pole
    for (const float side : {-1.0f, 1.0f})
        shapes.tube({side * 1.4f, 10.2f, -3.6f}, {0, 4.0f, -6.8f}, 0.08f, 0.08f, wood, 3);
    // The house a little way off: brick below, timber and plaster above, a slate roof.
    block(shapes, -17.0f, -1.0f, 12.0f, 8.0f, 0, 4.0f, QColor(0x9a, 0x5a, 0x40));
    block(shapes, -17.0f, -1.0f, 12.0f, 8.0f, 4.0f, 7.0f, QColor(0xd8, 0xc8, 0xa8));
    for (const float x : {-20.0f, -14.0f}) {
        shapes.box({x, 1.4f, 3.02f}, {1.2f, 1.6f, 0.1f}, dark);
        shapes.box({x, 4.8f, 3.02f}, {1.0f, 1.6f, 0.1f}, dark);
    }
    shapes.gable({-17.0f, 7.0f, -1.0f}, 13.6f, 9.0f, 5.0f, slate);
    block(shapes, -18.5f, -2.0f, 1.4f, 1.4f, 9.0f, 14.0f, QColor(0x8a, 0x4a, 0x34));
}

void snowChapel(Builder &shapes)
{
    const QColor slate(0x4e, 0x52, 0x58);
    const QColor white(0xf4, 0xf2, 0xee);
    const QColor grey(0xb4, 0xb2, 0xac);
    // The entrance under its wide shallow gable, doors and a band of windows.
    block(shapes, -5.25f, 0, 19.5f, 8.0f, 0, 4.2f, grey);
    shapes.box({-6.5f, 0, 4.02f}, {4.0f, 3.2f, 0.1f}, QColor(0x7a, 0x52, 0x34));
    shapes.box({0.25f, 2.6f, 4.02f}, {7.5f, 1.2f, 0.1f}, QColor(0x5a, 0x70, 0x84));
    shapes.gable({-5.5f, 4.2f, 0}, 23.0f, 9.5f, 4.8f, QColor(0x5c, 0x4e, 0x46), static_cast<float>(M_PI) / 2.0f);
    // The white round tower and its dome, the slate bell tower before it.
    shapes.tube({7.0f, -kFootingM, -2.0f}, {7.0f, 22.0f, -2.0f}, 4.0f, 4.0f, white, 16);
    shapes.dome({7.0f, 22.0f, -2.0f}, {4.0f, 2.0f, 4.0f}, white, 4, 16);
    block(shapes, 1.9f, 1.5f, 3.8f, 3.8f, 0, 24.0f, slate);
    block(shapes, 1.9f, 1.5f, 3.4f, 3.4f, 24.0f, 27.6f, QColor(0xc8, 0xd4, 0xe0));
    block(shapes, 1.9f, 1.5f, 3.8f, 3.8f, 27.6f, 29.0f, slate);
    // The nave behind, its roof sloping away.
    block(shapes, 17.0f, -3.0f, 14.0f, 10.0f, 0, 3.0f, QColor(0xb8, 0xb6, 0xb0));
    const QColor roof(0x5a, 0x5e, 0x64);
    shapes.quad({10.0f, 13.0f, 2.0f}, {24.0f, 3.0f, 2.0f}, {24.0f, 3.0f, -8.0f}, {10.0f, 13.0f, -8.0f}, roof);
    for (const float z : {2.0f, -8.0f})
        shapes.flatTriangle({10.0f, 3.0f, z}, {24.0f, 3.0f, z}, {10.0f, 13.0f, z}, roof);
}

void chalet(Builder &shapes)
{
    const QColor white(0xf2, 0xf0, 0xea);
    const QColor cream(0xe8, 0xe4, 0xdc);
    // The house behind: two floors, a balcony, a red-brown roof.
    block(shapes, -8.0f, -6.0f, 16.0f, 10.0f, 0, 8.0f, white);
    shapes.gable({-8.0f, 8.0f, -6.0f}, 18.0f, 11.0f, 1.8f, QColor(0x8a, 0x3e, 0x30));
    for (const float x : {-13.0f, -9.5f, -6.0f, -2.5f})
        shapes.box({x, 5.0f, -0.98f}, {1.6f, 2.0f, 0.1f}, QColor(0x3a, 0x40, 0x48));
    shapes.box({-8.0f, 4.4f, -0.7f}, {16.0f, 0.3f, 0.6f}, QColor(0x5a, 0x5e, 0x64));
    // The restaurant across the front: glass under a grey awning.
    block(shapes, 0, 4.0f, 44.0f, 8.0f, 0, 3.4f, cream);
    shapes.box({0, 0.4f, 8.02f}, {42.0f, 2.3f, 0.1f}, QColor(0x4a, 0x58, 0x66));
    for (int post = 0; post <= 8; ++post)
        shapes.box({-21.0f + static_cast<float>(post) * 5.25f, 0, 8.1f}, {0.4f, 2.8f, 0.2f}, cream);
    shapes.box({0, 3.3f, 8.4f}, {45.0f, 0.3f, 1.6f}, QColor(0x70, 0x74, 0x7a));
}

// Saint Joseph's Oratory as seen from below its stairs (+z): the crypt's
// long base with its rounded ends and arched windows, the basilica set back
// on its terrace with a portico of six columns, the great half-round window
// under the pediment and a tower each side with a copper spire, then the
// drum and its balustrade, the tall ribbed green dome and the lantern.
void oratory(Builder &shapes)
{
    const QColor stone(0xd6, 0xd0, 0xc2);
    const QColor shade(0xb0, 0xaa, 0x9c);
    const QColor copper(0x78, 0xab, 0x92);
    const QColor rib(0x9c, 0xc6, 0xae);
    const QColor rust(0x84, 0x48, 0x34);
    const QColor dark(0x3a, 0x34, 0x30);
    const QColor frame(0x6c, 0x3a, 0x2c);
    // The crypt: a long base, round at both ends, five arched windows and a door.
    constexpr float kCryptTop = 12.0f;
    constexpr float kCryptFront = 18.0f;
    block(shapes, 0, 4.0f, 70.0f, 28.0f, 0, kCryptTop, stone);
    for (const float x : {-35.0f, 35.0f})
        shapes.tube({x, -kFootingM, 4.0f}, {x, kCryptTop, 4.0f}, 14.0f, 14.0f, stone, 16);
    shapes.box({0, kCryptTop - 0.6f, 4.0f}, {98.0f, 0.6f, 29.0f}, shade);   // the terrace's edge
    for (int window = -2; window <= 2; ++window) {
        const float x = static_cast<float>(window) * 7.0f;
        const QVector3D at(x, 2.0f, kCryptFront + 0.05f);
        shapes.box(at, {4.0f, 5.0f, 0.2f}, frame);
        shapes.box(at + QVector3D(0, 0.4f, 0.05f), {3.2f, 4.4f, 0.2f}, window == 0 ? frame.darker(130) : dark);
        shapes.tube(at + QVector3D(0, 5.0f, 0), at + QVector3D(0, 5.0f, 0.3f), 2.0f, 2.0f, frame, 10);
    }
    // The stairs up the middle.
    for (int step = 0; step < 6; ++step)
        shapes.box({0, -kFootingM, kCryptFront + 2.0f + static_cast<float>(step) * 2.0f}, {8.0f, kFootingM + 1.6f * static_cast<float>(5 - step), 2.0f}, shade);

    // The basilica on the terrace, its lower wings either side.
    constexpr float kBodyTop = 40.0f;
    constexpr float kFacade = 8.0f;
    block(shapes, 0, -14.0f, 46.0f, 44.0f, kCryptTop, kBodyTop, stone);
    for (const float x : {-34.0f, 34.0f}) {
        block(shapes, x, -10.0f, 22.0f, 34.0f, kCryptTop, 30.0f, stone);
        shapes.box({x, 30.0f, -10.0f}, {23.0f, 1.2f, 35.0f}, QColor(0x5a, 0x5e, 0x62));
        for (const float dx : {-6.0f, 0.0f, 6.0f})
            shapes.box({x + dx, 20.0f, 7.05f}, {1.6f, 2.6f, 0.2f}, dark);
    }
    // The portico: six columns, the entablature, the wall up to the pediment.
    for (int column = 0; column < 6; ++column) {
        const float x = -9.0f + static_cast<float>(column) * 3.6f;
        shapes.tube({x, kCryptTop, kFacade + 3.0f}, {x, 28.0f, kFacade + 3.0f}, 0.75f, 0.7f, stone, 8);
    }
    shapes.box({0, 28.0f, kFacade + 1.5f}, {22.0f, 3.0f, 4.0f}, stone);
    shapes.box({0, kCryptTop, kFacade + 0.6f}, {19.0f, 15.0f, 0.2f}, dark);   // the doors in the portico's shade
    block(shapes, 0, kFacade - 2.0f, 26.0f, 5.0f, kCryptTop, 50.0f, stone);
    // The great half-round window, its tracery, the arch round it.
    const QVector3D window(0, 33.5f, kFacade + 0.55f);
    shapes.tube(window, window + QVector3D(0, 0, 0.2f), 9.0f, 9.0f, shade, 16);
    shapes.tube(window + QVector3D(0, 0, 0.1f), window + QVector3D(0, 0, 0.3f), 7.8f, 7.8f, dark, 16);
    shapes.box(window - QVector3D(0, 9.5f, -0.1f), {20.0f, 9.5f, 0.6f}, stone);   // hides the circle's lower half
    for (const float x : {-2.6f, 2.6f})
        shapes.box(window + QVector3D(x, 0, 0.35f), {0.5f, 7.6f, 0.2f}, stone);
    shapes.box(window + QVector3D(0, 3.9f, 0.35f), {15.0f, 0.5f, 0.2f}, stone);
    // The pediment over it: a cornice, the triangle and its sloping roof.
    constexpr float kFront = kFacade + 0.6f;
    constexpr float kBack = kFacade - 4.5f;
    shapes.box({0, 49.4f, kFacade - 1.9f}, {28.0f, 1.0f, 5.4f}, shade);
    const QVector3D left(-14.0f, 50.4f, kFront), right(14.0f, 50.4f, kFront), apex(0, 56.0f, kFront);
    shapes.quad(left, right, apex, apex, stone);
    shapes.quad(apex, right, right + QVector3D(0, 0, 0.3f), apex + QVector3D(0, 0, 0.3f), shade);
    shapes.quad(left, apex, apex + QVector3D(0, 0, 0.3f), left + QVector3D(0, 0, 0.3f), shade);
    const QVector3D back(0, 0, kBack - kFront);
    shapes.quad(apex, apex + back, right + back, right, shade);
    shapes.quad(left, left + back, apex + back, apex, shade);
    // A tower each side, a copper spire on each.
    for (const float x : {-17.0f, 17.0f}) {
        block(shapes, x, kFacade - 1.0f, 8.0f, 8.0f, kCryptTop, 50.0f, stone);
        for (const float y : {22.0f, 36.0f, 44.0f})
            shapes.box({x, y, kFacade + 3.05f}, {1.4f, 2.6f, 0.2f}, dark);
        shapes.box({x, 50.0f, kFacade - 1.0f}, {9.0f, 1.0f, 9.0f}, shade);
        shapes.tube({x, 51.0f, kFacade - 1.0f}, {x, 61.0f, kFacade - 1.0f}, 4.6f, 0.4f, rust, 8);
    }

    // The drum with its pilasters and balustrade, the dome and its ribs.
    const QVector3D drum(0, kBodyTop + 9.0f, -16.0f);
    shapes.tube(drum, drum + QVector3D(0, 16.0f, 0), 19.0f, 19.0f, stone, 32);
    for (int pilaster = 0; pilaster < 16; ++pilaster) {
        const float around = 2.0f * static_cast<float>(M_PI) * static_cast<float>(pilaster) / 16.0f;
        const QVector3D at = drum + QVector3D(19.3f * std::cos(around), 0, 19.3f * std::sin(around));
        shapes.tube(at, at + QVector3D(0, 14.0f, 0), 0.7f, 0.7f, shade, 4);
    }
    shapes.tube(drum + QVector3D(0, 14.0f, 0), drum + QVector3D(0, 15.0f, 0), 20.0f, 20.0f, shade, 32);
    shapes.tube(drum + QVector3D(0, 15.0f, 0), drum + QVector3D(0, 17.5f, 0), 19.6f, 19.6f, stone, 32);   // the balustrade
    const QVector3D domeFoot = drum + QVector3D(0, 17.5f, 0);
    constexpr float kDomeR = 18.5f;
    constexpr float kDomeH = 27.0f;
    shapes.dome(domeFoot, {kDomeR, kDomeH, kDomeR}, copper, 8, 32);
    constexpr int kRibs = 8;
    constexpr int kRibPieces = 8;
    for (int ribIndex = 0; ribIndex < kRibs; ++ribIndex) {
        const float around = 2.0f * static_cast<float>(M_PI) * (static_cast<float>(ribIndex) + 0.5f) / kRibs;
        auto onDome = [&](int piece) {
            const float up = static_cast<float>(M_PI) / 2.0f * static_cast<float>(piece) / kRibPieces;
            const float out = (kDomeR + 0.15f) * std::cos(up);
            return domeFoot + QVector3D(out * std::cos(around), (kDomeH + 0.15f) * std::sin(up), out * std::sin(around));
        };
        for (int piece = 0; piece < kRibPieces - 1; ++piece)
            shapes.tube(onDome(piece), onDome(piece + 1), 0.45f, 0.45f, rib, 4);
    }
    // The lantern: a green drum ringed with openings, its brown cap and the cross.
    const QVector3D lantern = domeFoot + QVector3D(0, kDomeH - 1.0f, 0);
    shapes.tube(lantern, lantern + QVector3D(0, 5.0f, 0), 3.2f, 3.2f, copper, 12);
    for (int opening = 0; opening < 6; ++opening) {
        const float around = 2.0f * static_cast<float>(M_PI) * static_cast<float>(opening) / 6.0f;
        shapes.box(lantern + QVector3D(3.2f * std::cos(around), 1.4f, 3.2f * std::sin(around)), {0.9f, 2.2f, 0.9f}, dark);
    }
    shapes.tube(lantern + QVector3D(0, 5.0f, 0), lantern + QVector3D(0, 5.6f, 0), 3.8f, 3.8f, shade, 12);
    shapes.tube(lantern + QVector3D(0, 5.6f, 0), lantern + QVector3D(0, 11.0f, 0), 3.6f, 0.3f, rust, 12);
    shapes.tube(lantern + QVector3D(0, 11.0f, 0), lantern + QVector3D(0, 16.0f, 0), 0.25f, 0.25f, dark, 4);
    shapes.box(lantern + QVector3D(0, 14.2f, 0), {2.6f, 0.4f, 0.4f}, dark);
}

void latticeTower(Builder &shapes, float heightM)
{
    const QColor red(0xc8, 0x3a, 0x2c);
    const QColor white(0xec, 0xec, 0xe8);
    const QColor grey(0x8a, 0x8e, 0x94);
    // A tapering red and white steel lattice up to the platform, then a
    // slimmer lattice mast with the aerials round its top.
    const float platformM = heightM * 0.68f;
    latticeSection(shapes, 0, 7.0f, platformM, 1.8f, 0.22f, red, white);
    shapes.box({0, platformM, 0}, {6.4f, 1.0f, 6.4f}, red);
    latticeSection(shapes, platformM + 1.0f, 1.2f, heightM * 0.96f, 0.7f, 0.12f, white, red);
    shapes.tube({0, heightM * 0.96f, 0}, {0, heightM, 0}, 0.15f, 0.08f, red, 4);
    for (int aerial = 0; aerial < 6; ++aerial) {
        const float around = static_cast<float>(aerial) * static_cast<float>(M_PI) / 3.0f;
        const float y = platformM + 3.0f + static_cast<float>(aerial % 3) * 3.5f;
        shapes.box({1.5f * std::cos(around), y, 1.5f * std::sin(around)}, {0.5f, 2.6f, 0.5f}, grey, -around);
    }
}

// The Tom Simpson memorial below the Ventoux's summit: a rounded granite
// stele on a dark plinth, up two pale steps, with the bottles and caps
// riders leave on them. Its face (+z) to the road.
void memorial(Builder &shapes)
{
    const QColor steps(0xc9, 0xc4, 0xb8);
    const QColor plinth(0x8f, 0x8c, 0x88);
    const QColor granite(0xab, 0xa9, 0xa4);
    // The lower step reaches down into the slope it is built on.
    shapes.box({0, -1.4f, 0.3f}, {3.6f, 1.68f, 2.6f}, steps);
    shapes.box({0, 0.28f, 0.1f}, {3.0f, 0.28f, 1.9f}, steps);
    shapes.box({0, 0.56f, -0.25f}, {2.0f, 0.45f, 0.62f}, plinth);
    constexpr float kSteleBaseM = 1.01f;
    constexpr float kSteleSidesM = 1.0f;
    constexpr float kRoundM = 0.75f;
    shapes.box({0, kSteleBaseM, -0.25f}, {2.0f * kRoundM, kSteleSidesM, 0.36f}, granite);
    shapes.tube({0, kSteleBaseM + kSteleSidesM, -0.43f}, {0, kSteleBaseM + kSteleSidesM, -0.07f}, kRoundM, kRoundM, granite, 16);
    // The carved panel with the words, and the bronze plaque on it.
    shapes.box({0, 1.25f, -0.07f}, {1.1f, 1.05f, 0.02f}, QColor(0x8e, 0x8c, 0x8a));
    shapes.box({0.42f, 1.55f, -0.06f}, {0.18f, 0.12f, 0.02f}, QColor(0xc8, 0xa2, 0x4a));
    // Bottles and a cap left on the steps.
    const std::array<QColor, 5> bottles{QColor(0xd8, 0x3a, 0x2c), QColor(0xf0, 0xc8, 0x30), QColor(0xf2, 0xf2, 0xee),
                                        QColor(0x3a, 0x6c, 0xc8), QColor(0xe0, 0x6a, 0x20)};
    constexpr std::array<float, 5> kBottleAt{-1.25f, -0.95f, -0.62f, 0.7f, 1.1f};
    for (std::size_t index = 0; index < bottles.size(); ++index) {
        const float z = index % 2 == 0 ? 0.25f : 0.55f;
        shapes.tube({kBottleAt.at(index), 0.56f, z}, {kBottleAt.at(index), 0.78f, z}, 0.037f, 0.034f, bottles.at(index), 8);
    }
    shapes.box({0.2f, 0.56f, 0.45f}, {0.2f, 0.07f, 0.17f}, QColor(0xf4, 0xf0, 0xe6));
    shapes.box({-0.82f, 0.56f, -0.05f}, {0.36f, 0.2f, 0.28f}, QColor(0xe2, 0xde, 0xd4), 0.4f);
    shapes.box({0.95f, 0.28f, 0.95f}, {0.24f, 0.13f, 0.2f}, QColor(0xdc, 0xd8, 0xce), -0.3f);
}

// A block whose walls lean in: \a bottomWidth x \a bottomDepth at \a bottom,
// \a topWidth x \a topDepth at \a top, centred on (x, z).
void batteredBlock(Builder &shapes, float x, float z, float bottomWidth, float bottomDepth, float topWidth, float topDepth,
                   float bottom, float top, const QColor &colour)
{
    auto at = [&](float sx, float sy, float sz) {
        const float width = sy > 0.0f ? topWidth : bottomWidth;
        const float depth = sy > 0.0f ? topDepth : bottomDepth;
        return QVector3D(x + sx * width / 2.0f, sy > 0.0f ? top : bottom, z + sz * depth / 2.0f);
    };
    const QVector3D corners[8] = {at(-1, 0, -1), at(1, 0, -1), at(1, 0, 1), at(-1, 0, 1),
                                  at(-1, 1, -1), at(1, 1, -1), at(1, 1, 1), at(-1, 1, 1)};
    const int faces[6][4] = {{0, 1, 5, 4}, {1, 2, 6, 5}, {2, 3, 7, 6}, {3, 0, 4, 7}, {4, 5, 6, 7}, {3, 2, 1, 0}};
    for (const auto &face : faces) {
        shapes.flatTriangle(corners[face[0]], corners[face[2]], corners[face[1]], colour);
        shapes.flatTriangle(corners[face[0]], corners[face[3]], corners[face[2]], colour);
    }
}

// The lighthouse on Capo dell'Arma, before Sanremo: a white round tower with
// a cornice and a railed gallery, the dark lantern with its silver cap, and
// the keeper's flat-roofed house beside it, white with a dark grey band and
// green shutters, all on a stone wall. Its face (+z) to the road.
void lighthouse(Builder &shapes, float heightM)
{
    const QColor white(0xf2, 0xf0, 0xea);
    const QColor band(0x44, 0x47, 0x4a);
    const QColor stone(0xae, 0xa0, 0x80);
    const QColor mortar(0x8c, 0x80, 0x66);
    const QColor green(0x2e, 0x7a, 0x4a);
    const QColor iron(0x26, 0x2c, 0x2a);
    const QColor glass(0x4a, 0x6a, 0x66);
    const QColor silver(0xbc, 0xc0, 0xc4);
    constexpr float kWallM = 2.4f;
    // The cape falls steeply: the wall reaches well down the slope.
    constexpr float kWallFootM = 14.0f;
    shapes.box({0, -kWallFootM, 0}, {24.0f, kWallM + kWallFootM, 18.0f}, stone);
    // Coursed stone: mortar lines down the wall, to where a slope may show it, and a coping on top.
    constexpr float kCourseM = 0.55f;
    const auto courses = static_cast<int>((kWallM + kWallFootM) / kCourseM);
    for (int course = 1; course < courses; ++course)
        shapes.box({0, kWallM - kCourseM * static_cast<float>(course), 0}, {24.06f, 0.06f, 18.06f}, mortar);
    shapes.box({0, kWallM - 0.05f, 0}, {24.3f, 0.18f, 18.3f}, QColor(0xc4, 0xb8, 0x9a));
    for (int planter = 0; planter < 9; ++planter)   // the green planters along the wall's top
        shapes.box({-10.0f + 2.5f * static_cast<float>(planter), kWallM, 8.9f}, {0.9f, 0.4f, 0.4f}, green);
    // The keeper's house, behind and left of the tower.
    const QVector3D house(-3.5f, kWallM, -2.0f);
    shapes.box(house, {13.0f, 7.4f, 11.0f}, white);
    shapes.box(house + QVector3D(0, 3.0f, 0), {13.1f, 1.9f, 11.1f}, band);
    shapes.box(house + QVector3D(0, 7.4f, 0), {13.4f, 0.3f, 11.4f}, white);
    for (const float x : {-4.6f, -1.6f, 1.4f})
        for (const float y : {1.2f, 5.3f}) {
            shapes.box(house + QVector3D(x, y, 5.52f), {0.8f, 1.3f, 0.06f}, QColor(0x3a, 0x40, 0x44));
            shapes.box(house + QVector3D(x - 0.62f, y, 5.55f), {0.42f, 1.3f, 0.05f}, green);
        }
    // The tower.
    const float shaftTop = kWallM + heightM * 0.62f;
    const QVector3D foot(3.2f, kWallM, 2.6f);
    shapes.tube(foot, foot + QVector3D(0, shaftTop - kWallM, 0), 2.35f, 2.15f, white, 20);
    const QVector3D top = foot + QVector3D(0, shaftTop - kWallM, 0);
    shapes.tube(top - QVector3D(0, 0.7f, 0), top, 2.2f, 2.95f, white, 20);   // the cornice flares out
    shapes.tube(top, top + QVector3D(0, 0.35f, 0), 2.95f, 2.95f, white, 20);
    // The white lantern base with its railing round the gallery.
    const QVector3D gallery = top + QVector3D(0, 0.35f, 0);
    shapes.tube(gallery, gallery + QVector3D(0, 2.0f, 0), 1.75f, 1.75f, white, 16);
    for (int post = 0; post < 16; ++post) {
        const float around = 2.0f * static_cast<float>(M_PI) * static_cast<float>(post) / 16.0f;
        shapes.box(gallery + QVector3D(2.75f * std::cos(around), 0, 2.75f * std::sin(around)), {0.07f, 1.0f, 0.07f}, iron);
    }
    shapes.tube(gallery + QVector3D(0, 1.0f, 0), gallery + QVector3D(0, 1.07f, 0), 2.8f, 2.8f, iron, 20);
    // The lantern: dark iron, glass all round, a second little gallery, the cap.
    const QVector3D lantern = gallery + QVector3D(0, 2.0f, 0);
    shapes.tube(lantern, lantern + QVector3D(0, 0.25f, 0), 1.95f, 1.95f, iron, 16);
    shapes.tube(lantern + QVector3D(0, 0.25f, 0), lantern + QVector3D(0, 0.55f, 0), 1.25f, 1.25f, iron, 12);
    shapes.tube(lantern + QVector3D(0, 0.55f, 0), lantern + QVector3D(0, 2.2f, 0), 1.2f, 1.2f, glass, 12);
    for (int bar = 0; bar < 6; ++bar) {
        const float around = 2.0f * static_cast<float>(M_PI) * static_cast<float>(bar) / 6.0f;
        shapes.box(lantern + QVector3D(1.22f * std::cos(around), 0.55f, 1.22f * std::sin(around)), {0.1f, 1.65f, 0.1f}, iron);
    }
    shapes.tube(lantern + QVector3D(0, 2.2f, 0), lantern + QVector3D(0, 2.45f, 0), 1.45f, 1.45f, iron, 12);
    shapes.dome(lantern + QVector3D(0, 2.45f, 0), {1.4f, 1.1f, 1.4f}, silver, 4, 14);
    shapes.ball(lantern + QVector3D(0, 3.6f, 0), {0.28f, 0.22f, 0.28f}, silver, 3, 8);
    shapes.tube(lantern + QVector3D(0, 3.6f, 0), lantern + QVector3D(0, 5.0f, 0), 0.04f, 0.03f, iron, 4);
}

// A stone balustrade from \a from to \a to: plump balusters under a rail,
// a square pier at each end.
void balustrade(Builder &shapes, const QVector3D &from, const QVector3D &to, const QColor &stone)
{
    const QVector3D along = to - from;
    const float yaw = std::atan2(-along.z(), along.x());
    const float lengthM = std::hypot(along.x(), along.z());
    const auto count = std::max(2, static_cast<int>(lengthM / 0.55f));
    for (int each = 1; each < count; ++each) {
        const QVector3D at = from + along * (static_cast<float>(each) / static_cast<float>(count));
        shapes.tube(at, at + QVector3D(0, 0.38f, 0), 0.13f, 0.07f, stone, 5);
        shapes.tube(at + QVector3D(0, 0.38f, 0), at + QVector3D(0, 0.75f, 0), 0.07f, 0.11f, stone, 5);
    }
    // The rail follows a stair up or down.
    constexpr int kPieces = 6;
    for (int piece = 0; piece < kPieces; ++piece) {
        const QVector3D middle = from + along * ((static_cast<float>(piece) + 0.5f) / kPieces);
        shapes.box(middle + QVector3D(0, 0.74f, 0), {lengthM / kPieces + 0.04f, 0.16f + std::abs(along.y()) / kPieces, 0.34f}, stone.lighter(104), yaw);
    }
    for (const QVector3D &end : {from, to}) {
        shapes.box(end, {0.46f, 1.02f, 0.46f}, stone, yaw);
        shapes.box(end + QVector3D(0, 1.02f, 0), {0.58f, 0.12f, 0.58f}, stone.lighter(106), yaw);
    }
}

// The Far de Formentor (1863), at the end of its road: a long low house of
// pale stone with green doors on a walled terrace, stairs with balustrades up
// to it either side, the white tower rising through its roof under a silver
// lantern, and a small white cistern tower at the terrace's corner.
void formentorLight(Builder &shapes, float heightM)
{
    const QColor stone(0xd2, 0xc4, 0xa4);
    const QColor courseLine(0xb2, 0xa2, 0x82);
    const QColor trim(0xe4, 0xd9, 0xbe);
    const QColor rough(0xb4, 0xa5, 0x86);
    const QColor white(0xf4, 0xf1, 0xe8);
    const QColor weathered(0xdc, 0xd2, 0xbc);
    const QColor green(0x2c, 0x64, 0x48);
    const QColor iron(0x33, 0x38, 0x38);
    const QColor glass(0x7e, 0xa0, 0xa4);
    const QColor silver(0xc4, 0xc9, 0xcc);
    constexpr float kTerraceM = 3.4f;
    constexpr float kFootM = 9.0f;
    constexpr float kFront = 9.0f;
    // The terrace, its foot well into the slope.
    shapes.box({0, -kFootM, 0}, {30.0f, kTerraceM + kFootM, 2.0f * kFront}, rough);
    for (int course = 1; course < 14; ++course)
        shapes.box({0, kTerraceM - 0.62f * static_cast<float>(course), 0}, {30.05f, 0.05f, 2.0f * kFront + 0.05f}, courseLine);
    shapes.box({0, kTerraceM - 0.02f, 0}, {30.3f, 0.16f, 2.0f * kFront + 0.3f}, trim);
    const float floor = kTerraceM + 0.14f;
    balustrade(shapes, {-14.6f, floor, kFront - 0.25f}, {-7.6f, floor, kFront - 0.25f}, trim);
    balustrade(shapes, {-3.4f, floor, kFront - 0.25f}, {3.4f, floor, kFront - 0.25f}, trim);
    balustrade(shapes, {7.6f, floor, kFront - 0.25f}, {14.6f, floor, kFront - 0.25f}, trim);
    for (const float side : {-1.0f, 1.0f})
        balustrade(shapes, {side * 14.75f, floor, -kFront + 0.3f}, {side * 14.75f, floor, kFront - 0.3f}, trim);
    // A stair each side of the middle, coming down towards it along the front wall.
    constexpr int kSteps = 12;
    for (const float side : {-1.0f, 1.0f}) {
        for (int step = 0; step < kSteps; ++step) {
            const float share = static_cast<float>(step) / kSteps;
            const float top = kTerraceM * (1.0f - share);
            shapes.box({side * (7.4f - 7.0f * share - 0.3f), -kFootM, kFront + 1.1f}, {0.6f, top + kFootM, 2.1f}, step % 2 == 0 ? rough : stone);
        }
        balustrade(shapes, {side * 7.4f, kTerraceM + 0.05f, kFront + 2.05f}, {side * 0.7f, 0.35f, kFront + 2.05f}, trim);
    }
    // The keepers' house.
    const QVector3D house(0, floor, -1.6f);
    constexpr float kWide = 21.0f;
    constexpr float kDeep = 10.5f;
    constexpr float kWallM = 5.0f;
    shapes.box(house, {kWide, kWallM, kDeep}, stone);
    for (int course = 1; course < 8; ++course)
        shapes.box(house + QVector3D(0, 0.62f * static_cast<float>(course), 0), {kWide + 0.03f, 0.035f, kDeep + 0.03f}, courseLine);
    shapes.box(house, {kWide + 0.16f, 0.55f, kDeep + 0.16f}, trim);
    shapes.box(house + QVector3D(0, kWallM, 0), {kWide + 0.7f, 0.22f, kDeep + 0.7f}, trim);
    shapes.box(house + QVector3D(0, kWallM + 0.22f, 0), {kWide + 0.2f, 0.65f, kDeep + 0.2f}, stone);
    shapes.box(house + QVector3D(0, kWallM + 0.87f, 0), {kWide + 0.4f, 0.12f, kDeep + 0.4f}, trim);
    for (int opening = -3; opening <= 3; ++opening) {
        const float x = 2.85f * static_cast<float>(opening);
        const bool door = opening == 0 || std::abs(opening) == 2;
        const float sill = door ? 0.0f : 1.25f;
        const float tall = door ? 3.0f : 1.75f;
        for (const float face : {1.0f, -1.0f}) {
            const float z = face * (kDeep / 2.0f);
            shapes.box(house + QVector3D(x, sill, z), {1.75f, tall + 0.32f, 0.12f}, trim);
            shapes.box(house + QVector3D(x, sill + 0.05f, z + face * 0.05f), {1.2f, tall - 0.05f, 0.12f}, door ? green : QColor(0x33, 0x3c, 0x40));
            if (!door)
                for (const float leaf : {-1.0f, 1.0f})
                    shapes.box(house + QVector3D(x + leaf * 0.86f, sill, z + face * 0.1f), {0.5f, tall, 0.08f}, green);
            else
                shapes.box(house + QVector3D(x, sill + 0.05f, z + face * 0.12f), {0.05f, tall - 0.1f, 0.02f}, green.darker(140));
        }
    }
    // The white cistern tower at the corner.
    const QVector3D cistern(-12.4f, floor, 5.4f);
    shapes.box(cistern, {3.0f, 5.6f, 3.0f}, white);
    shapes.box(cistern + QVector3D(0, 5.6f, 0), {3.5f, 0.3f, 3.5f}, trim);
    shapes.box(cistern + QVector3D(0, 5.9f, 0), {2.9f, 0.4f, 2.9f}, white);
    for (const float x : {-0.8f, 0.0f, 0.8f})
        shapes.box(cistern + QVector3D(x, 4.5f, 1.5f), {0.36f, 0.4f, 0.06f}, QColor(0x3a, 0x40, 0x42));
    // The tower through the roof.
    const float foot = floor + kWallM + 0.5f;
    const float shaftTop = std::max(foot + 6.0f, floor + heightM - 6.6f);
    const QVector3D at(0, 0, -1.6f);
    auto up = [&at](float y) { return at + QVector3D(0, y, 0); };
    shapes.box(up(foot), {7.0f, 0.7f, 7.0f}, stone);
    shapes.tube(up(foot + 0.6f), up(shaftTop), 2.75f, 2.2f, white, 24);
    for (const float share : {0.33f, 0.66f}) {   // courses showing through old whitewash
        const float y = foot + (shaftTop - foot) * share;
        const float radius = 2.75f - 0.55f * share;
        shapes.tube(up(y), up(y + 0.07f), radius + 0.02f, radius + 0.02f, weathered, 24);
    }
    for (const float y : {foot + 2.6f, shaftTop - 2.6f})
        shapes.box(up(y) + QVector3D(0, 0, 2.38f), {0.55f, 1.0f, 0.5f}, QColor(0x3a, 0x42, 0x46));
    shapes.tube(up(shaftTop - 0.55f), up(shaftTop), 2.2f, 2.95f, weathered, 24);
    shapes.tube(up(shaftTop), up(shaftTop + 0.28f), 3.05f, 3.05f, trim, 24);
    auto railing = [&](float y, float radius, int posts) {
        for (int post = 0; post < posts; ++post) {
            const float around = 2.0f * static_cast<float>(M_PI) * static_cast<float>(post) / static_cast<float>(posts);
            shapes.box(up(y) + QVector3D(radius * std::cos(around), 0, radius * std::sin(around)), {0.06f, 1.0f, 0.06f}, iron);
        }
        for (const float rail : {0.5f, 0.98f})
            for (int post = 0; post < posts; ++post) {
                const float from = 2.0f * static_cast<float>(M_PI) * static_cast<float>(post) / static_cast<float>(posts);
                const float to = 2.0f * static_cast<float>(M_PI) * static_cast<float>(post + 1) / static_cast<float>(posts);
                shapes.tube(up(y + rail) + QVector3D(radius * std::cos(from), 0, radius * std::sin(from)),
                            up(y + rail) + QVector3D(radius * std::cos(to), 0, radius * std::sin(to)), 0.035f, 0.035f, iron, 4);
            }
    };
    const float gallery = shaftTop + 0.28f;
    railing(gallery, 2.85f, 18);
    // The drum over the gallery, a second narrow gallery, the lantern.
    shapes.tube(up(gallery), up(gallery + 2.1f), 1.8f, 1.75f, white, 20);
    shapes.box(up(gallery) + QVector3D(0, 0, 1.72f), {0.7f, 1.6f, 0.2f}, green);
    shapes.tube(up(gallery + 2.1f), up(gallery + 2.3f), 2.1f, 2.1f, trim, 20);
    railing(gallery + 2.3f, 1.98f, 14);
    const float lamp = gallery + 2.3f;
    shapes.tube(up(lamp), up(lamp + 0.5f), 1.5f, 1.5f, weathered, 16);
    shapes.tube(up(lamp + 0.5f), up(lamp + 2.5f), 1.42f, 1.42f, glass, 16);
    // Its glazing bars cross in diamonds.
    constexpr int kBars = 8;
    for (int bar = 0; bar < kBars; ++bar)
        for (const float way : {-1.0f, 1.0f})
            for (int half = 0; half < 2; ++half) {
                auto on = [&](float turn, float y) {
                    const float around = 2.0f * static_cast<float>(M_PI) * (static_cast<float>(bar) + way * turn) / kBars;
                    return up(y) + QVector3D(1.46f * std::cos(around), 0, 1.46f * std::sin(around));
                };
                const float low = 0.5f * static_cast<float>(half);
                shapes.tube(on(low, lamp + 0.5f + 2.0f * low), on(low + 0.5f, lamp + 1.5f + 2.0f * low), 0.045f, 0.045f, iron, 4);
            }
    shapes.tube(up(lamp + 2.5f), up(lamp + 2.75f), 1.62f, 1.62f, silver.darker(125), 16);
    shapes.dome(up(lamp + 2.75f), {1.55f, 1.15f, 1.55f}, silver, 5, 16);
    shapes.ball(up(lamp + 4.0f), {0.3f, 0.3f, 0.3f}, silver, 4, 8);
    shapes.tube(up(lamp + 4.2f), up(lamp + 5.4f), 0.04f, 0.02f, iron, 4);
}

// The monument to Antonio Parietti, the engineer who built the road: a
// column of raw, weathered rock on a block of white marble with his words on it.
void roadBuilderMonument(Builder &shapes)
{
    const QColor rock(0xc9, 0xb3, 0x92);
    const QColor marble(0xe0, 0xdb, 0xcf);
    const QColor words(0x86, 0x80, 0x74);
    shapes.box({0, -1.6f, 0.1f}, {4.4f, 1.78f, 3.6f}, QColor(0xbd, 0xb0, 0x95));
    shapes.box({0, 0.18f, 0}, {3.3f, 0.2f, 2.6f}, QColor(0xcb, 0xbf, 0xa5));
    batteredBlock(shapes, 0, 0, 1.9f, 1.55f, 1.72f, 1.4f, 0.38f, 1.85f, marble);
    shapes.box({0, 0.62f, 0.74f}, {1.36f, 0.98f, 0.06f}, marble.darker(108));
    constexpr std::array<float, 6> kLineM{0.5f, 0.98f, 1.08f, 1.04f, 0.6f, 0.36f};
    for (std::size_t line = 0; line < kLineM.size(); ++line)
        shapes.box({0, 1.44f - 0.135f * static_cast<float>(line), 0.775f}, {kLineM.at(line), 0.045f, 0.012f}, words);
    // The rock: rings pushed in and out of true, leaning, a shoulder on one side.
    Dice dice(1968);
    constexpr int kSides = 9;
    struct Ring { float y, x, z, across, deep; };
    constexpr std::array<Ring, 9> kRings{{{1.8f, 0.0f, 0.0f, 1.0f, 0.78f}, {2.15f, 0.06f, -0.02f, 1.02f, 0.72f}, {2.7f, 0.0f, 0.0f, 0.84f, 0.62f},
                                          {3.25f, -0.14f, 0.02f, 0.78f, 0.56f}, {3.75f, -0.16f, 0.0f, 0.56f, 0.5f}, {4.35f, -0.12f, -0.04f, 0.5f, 0.45f},
                                          {4.95f, -0.16f, -0.02f, 0.46f, 0.42f}, {5.45f, -0.12f, 0.0f, 0.4f, 0.36f}, {5.75f, -0.08f, 0.0f, 0.16f, 0.14f}}};
    std::array<std::array<QVector3D, kSides>, kRings.size()> corner{};
    for (std::size_t ring = 0; ring < kRings.size(); ++ring)
        for (std::size_t side = 0; side < kSides; ++side) {
            const float around = 2.0f * static_cast<float>(M_PI) * (static_cast<float>(side) + 0.4f * static_cast<float>(ring % 2)) / kSides;
            const float push = dice.between(0.76f, 1.14f);
            const Ring &on = kRings.at(ring);
            corner.at(ring).at(side) = QVector3D(on.x + std::cos(around) * on.across * push, on.y + dice.between(-0.09f, 0.09f), on.z + std::sin(around) * on.deep * push);
        }
    auto facet = [&] { return rock.darker(static_cast<int>(dice.between(90.0f, 126.0f))); };
    for (std::size_t ring = 0; ring + 1 < kRings.size(); ++ring)
        for (std::size_t side = 0; side < kSides; ++side) {
            const std::size_t next = (side + 1) % kSides;
            shapes.flatTriangle(corner.at(ring).at(side), corner.at(ring + 1).at(side), corner.at(ring + 1).at(next), facet());
            shapes.flatTriangle(corner.at(ring).at(side), corner.at(ring + 1).at(next), corner.at(ring).at(next), facet());
        }
    for (std::size_t side = 0; side < kSides; ++side)
        shapes.flatTriangle(corner.back().at(side), {kRings.back().x, kRings.back().y + 0.12f, 0.0f}, corner.back().at((side + 1) % kSides), facet());
    for (const QVector3D &spot : {QVector3D(0.95f, 0.45f, 0.55f), QVector3D(-1.0f, 0.42f, 0.35f), QVector3D(0.75f, 1.9f, 0.3f), QVector3D(-1.35f, 0.4f, -0.6f)})
        shapes.ball(spot, QVector3D(0.26f, 0.17f, 0.22f), facet(), 3, 6);
}

// The Torre dell'Arma, a sixteenth-century watchtower on the point at Arma di
// Taggia: rough stone, the walls leaning in up to a string course, a taller
// block at one end, a few small windows. Its long face (+z) to the road.
void watchtower(Builder &shapes, float heightM)
{
    const QColor stone(0x9c, 0x8f, 0x78);
    const QColor weathered(0x80, 0x76, 0x64);
    const QColor slot(0x3a, 0x34, 0x2c);
    constexpr float kWidth = 18.0f;
    constexpr float kDepth = 14.0f;
    constexpr float kBatter = 1.6f;
    const float course = heightM * 0.36f;
    batteredBlock(shapes, 0, 0, kWidth, kDepth, kWidth - kBatter, kDepth - kBatter, -kFootingM, course, stone);
    shapes.box({0, course, 0}, {kWidth - kBatter + 0.5f, 0.35f, kDepth - kBatter + 0.5f}, weathered);
    const float main = heightM * 0.62f;
    shapes.box({0, course, 0}, {kWidth - kBatter, main - course, kDepth - kBatter}, stone);
    // The taller block at the west end, darker with weather.
    const float tallX = -(kWidth - kBatter) / 2.0f + 3.2f;
    shapes.box({tallX, main, 0}, {6.4f, heightM - main, kDepth - kBatter}, weathered);
    shapes.box({tallX, main, 0}, {6.45f, 0.4f, kDepth - kBatter + 0.05f}, stone);
    // Courses of rougher stone across the walls.
    for (int band = 1; band < 6; ++band)
        shapes.box({0, course + static_cast<float>(band) * (main - course) / 6.0f, 0}, {kWidth - kBatter + 0.06f, 0.18f, kDepth - kBatter + 0.06f},
                   weathered);
    // Small windows and loopholes.
    const float face = (kDepth - kBatter) / 2.0f + 0.02f;
    for (const float x : {-2.0f, 4.5f})
        shapes.box({x, main - 2.6f, face}, {0.7f, 1.1f, 0.06f}, slot);
    shapes.box({tallX, heightM - 2.0f, face}, {0.5f, 0.9f, 0.06f}, slot);
    for (const float x : {-5.5f, 0.5f, 6.0f})
        shapes.box({x, course - 1.6f, face + kBatter * 0.12f}, {0.25f, 0.8f, 0.06f}, slot);
}

// A window with shutters folded back either side: \a centre on a wall facing
// +z, \a width x \a height.
void shutteredWindow(Builder &shapes, const QVector3D &centre, float width, float height, const QColor &shutter)
{
    shapes.box(centre - QVector3D(0, height / 2.0f, 0), {width, height, 0.06f}, QColor(0x3a, 0x3e, 0x42));
    for (const float side : {-1.0f, 1.0f})
        shapes.box(centre + QVector3D(side * (width * 0.5f + 0.28f), -height / 2.0f, 0.02f), {0.5f, height, 0.06f}, shutter);
}

// The Oisans parish churches on the Alpe d'Huez road (Saint-Pierre at La
// Garde, Saint-Ferreol at Huez): a gabled nave, its front (+z) with a round
// window and a slate porch, and the stone tower at its corner with paired
// arched belfry openings under a tall stone spire ringed by four pinnacles.
// \a rendered gives the nave La Garde's white render instead of bare stone.
void mountainChurch(Builder &shapes, float heightM, bool rendered)
{
    const QColor stone(0xb6, 0x98, 0x6c);
    const QColor spireStone(0x8a, 0x7e, 0x70);
    const QColor render(0xec, 0xe8, 0xdc);
    const QColor slate(0x46, 0x4a, 0x52);
    const QColor wood(0x6a, 0x46, 0x2a);
    const QColor dark(0x2e, 0x2a, 0x26);
    const QColor nave = rendered ? render : stone;
    constexpr float kWidth = 9.0f;
    constexpr float kLength = 17.0f;
    constexpr float kWallM = 7.0f;
    block(shapes, 0, 0, kWidth, kLength, 0, kWallM, nave);
    shapes.gable({0, kWallM, 0}, kLength + 0.6f, kWidth + 0.8f, 4.2f, slate, static_cast<float>(M_PI) / 2.0f);
    // The front gable's wall, its eaves board, round window and porch.
    const float front = kLength / 2.0f;
    constexpr float kAcross = static_cast<float>(M_PI) / 2.0f;   // the ridge along the nave
    const float gableFace = front + 0.4f;
    for (const float end : {-1.0f, 1.0f})
        shapes.gable({0, kWallM, end * front}, 0.8f, kWidth, 3.9f, nave, kAcross);
    if (rendered)
        shapes.gable({0, kWallM - 0.05f, front + 0.28f}, 0.16f, kWidth + 0.8f, 4.3f, wood, kAcross);
    shapes.tube({0, kWallM + 1.3f, gableFace - 0.02f}, {0, kWallM + 1.3f, gableFace + 0.06f}, 0.75f, 0.75f, rendered ? stone : spireStone, 14);
    shapes.tube({0, kWallM + 1.3f, gableFace + 0.06f}, {0, kWallM + 1.3f, gableFace + 0.09f}, 0.5f, 0.5f, dark, 14);
    shapes.box({0, 0, front + 0.03f}, {1.8f, 2.8f, 0.06f}, wood);
    shapes.box({0, 3.3f, front + 0.9f}, {3.2f, 0.2f, 1.8f}, slate);
    shapes.gable({0, 3.5f, front + 0.9f}, 1.8f, 3.2f, 0.9f, slate, kAcross);
    for (int window = 0; window < 3; ++window)
        for (const float side : {-1.0f, 1.0f})
            shapes.box({side * (kWidth / 2.0f + 0.03f), 2.6f, -4.5f + 4.5f * static_cast<float>(window)}, {0.06f, 2.4f, 0.8f}, dark);
    shapes.tube({0, kWallM + 4.2f, front}, {0, kWallM + 5.6f, front}, 0.06f, 0.06f, QColor(0xe8, 0xe4, 0xd8), 4);
    shapes.box({0, kWallM + 5.0f, front}, {0.7f, 0.08f, 0.08f}, QColor(0xe8, 0xe4, 0xd8));
    // The tower at the front corner.
    constexpr float kTowerM = 5.2f;
    const QVector3D foot(-kWidth / 2.0f - kTowerM / 2.0f + 0.6f, 0, front - kTowerM / 2.0f - 0.4f);
    const float towerTop = heightM * 0.5f;
    shapes.box(foot - QVector3D(0, kFootingM, 0), {kTowerM, towerTop + kFootingM, kTowerM}, stone);
    shapes.box(foot + QVector3D(0, towerTop - 0.3f, 0), {kTowerM + 0.3f, 0.3f, kTowerM + 0.3f}, spireStone);
    for (int side = 0; side < 4; ++side) {
        const float angle = static_cast<float>(side) * static_cast<float>(M_PI) / 2.0f;
        const QVector3D out(std::sin(angle), 0, std::cos(angle));
        const QVector3D across(std::cos(angle), 0, -std::sin(angle));
        for (const float pair : {-0.75f, 0.75f}) {
            const QVector3D at = foot + out * (kTowerM / 2.0f + 0.02f) + across * pair + QVector3D(0, towerTop - 3.6f, 0);
            shapes.box(at, {0.95f, 2.2f, 0.1f}, dark, angle);
            shapes.tube(at + QVector3D(0, 2.2f, 0) - out * 0.05f, at + QVector3D(0, 2.2f, 0) + out * 0.05f, 0.475f, 0.475f, dark, 10);
        }
    }
    const float spireTop = heightM - 1.4f;
    shapes.pyramid(foot + QVector3D(0, towerTop, 0), kTowerM - 0.4f, kTowerM - 0.4f, spireTop - towerTop, spireStone);
    for (const float x : {-1.0f, 1.0f})
        for (const float z : {-1.0f, 1.0f})
            shapes.pyramid(foot + QVector3D(x * (kTowerM / 2.0f - 0.35f), towerTop, z * (kTowerM / 2.0f - 0.35f)), 0.7f, 0.7f, 1.8f, spireStone);
    shapes.tube(foot + QVector3D(0, spireTop - 0.2f, 0), foot + QVector3D(0, heightM, 0), 0.05f, 0.05f, dark, 4);
    shapes.box(foot + QVector3D(0, heightM - 0.5f, 0), {0.6f, 0.06f, 0.06f}, dark);
}

// A Flemish village church: red brick under dark slate, a square west tower in
// the middle of the front with stone corners, a slim eight-sided spire.
void brickChurch(Builder &shapes, float heightM)
{
    const QColor brick(0xa2, 0x5c, 0x46);
    const QColor stone(0xd8, 0xcc, 0xb4);
    const QColor slate(0x44, 0x4a, 0x55);
    const QColor dark(0x2c, 0x2a, 0x2c);
    constexpr float kWidth = 11.0f;
    constexpr float kLength = 20.0f;
    constexpr float kWallM = 6.5f;
    constexpr float kTowerM = 5.4f;
    const float front = kLength / 2.0f;
    block(shapes, 0, 0, kWidth, kLength, 0, kWallM, brick);
    shapes.box({0, kWallM - 0.25f, 0}, {kWidth + 0.3f, 0.3f, kLength + 0.3f}, stone);
    shapes.gable({0, kWallM, 0}, kLength + 0.5f, kWidth + 0.8f, 5.6f, slate, static_cast<float>(M_PI) / 2.0f);
    for (const float end : {-1.0f, 1.0f})
        shapes.gable({0, kWallM, end * (front - 0.1f)}, 0.9f, kWidth, 5.3f, brick, static_cast<float>(M_PI) / 2.0f);
    // Buttresses and tall arched windows down each side.
    for (int bay = 0; bay < 4; ++bay) {
        const float z = -front + 2.6f + 4.6f * static_cast<float>(bay);
        for (const float side : {-1.0f, 1.0f}) {
            shapes.box({side * (kWidth / 2.0f + 0.25f), -kFootingM, z - 1.9f}, {0.6f, kFootingM + 4.6f, 0.6f}, brick);
            const QVector3D window(side * (kWidth / 2.0f + 0.03f), 1.8f, z + 0.4f);
            shapes.box(window, {0.08f, 2.6f, 1.2f}, dark);
            shapes.tube(window + QVector3D(-0.04f, 2.6f, 0), window + QVector3D(0.04f, 2.6f, 0), 0.6f, 0.6f, dark, 10);
        }
    }
    // The tower, half out of the front.
    const QVector3D foot(0, 0, front + kTowerM / 2.0f - 1.6f);
    const float towerTop = heightM * 0.52f;
    shapes.box(foot - QVector3D(0, kFootingM, 0), {kTowerM, towerTop + kFootingM, kTowerM}, brick);
    for (const float x : {-1.0f, 1.0f})
        for (const float z : {-1.0f, 1.0f})
            for (int quoin = 0; quoin < static_cast<int>(std::ceil((towerTop - 1.2f) / 1.6f)); ++quoin)
                shapes.box(foot + QVector3D(x * (kTowerM / 2.0f - 0.32f), 0.4f + 1.6f * static_cast<float>(quoin), z * (kTowerM / 2.0f - 0.32f)), {0.76f, 0.7f, 0.76f}, stone);
    for (const float up : {towerTop * 0.45f, towerTop - 0.4f})
        shapes.box(foot + QVector3D(0, up, 0), {kTowerM + 0.4f, 0.4f, kTowerM + 0.4f}, stone);
    const float face = kTowerM / 2.0f;
    shapes.box(foot + QVector3D(0, 0, face), {1.9f, 2.7f, 0.12f}, QColor(0x54, 0x36, 0x24));
    shapes.tube(foot + QVector3D(0, 2.7f, face - 0.06f), foot + QVector3D(0, 2.7f, face + 0.07f), 0.95f, 0.95f, stone, 12);
    for (int side = 0; side < 4; ++side) {
        const float angle = static_cast<float>(side) * static_cast<float>(M_PI) / 2.0f;
        const QVector3D out(std::sin(angle), 0, std::cos(angle));
        const QVector3D across(std::cos(angle), 0, -std::sin(angle));
        for (const float pair : {-0.9f, 0.9f}) {
            const QVector3D at = foot + out * (face + 0.02f) + across * pair + QVector3D(0, towerTop - 4.4f, 0);
            shapes.box(at, {0.9f, 2.4f, 0.1f}, dark, angle);
            shapes.tube(at + QVector3D(0, 2.4f, 0) - out * 0.05f, at + QVector3D(0, 2.4f, 0) + out * 0.05f, 0.45f, 0.45f, dark, 10);
        }
        // The clock.
        const QVector3D clock = foot + out * (face + 0.02f) + QVector3D(0, towerTop * 0.45f + 1.8f, 0);
        shapes.tube(clock, clock + out * 0.08f, 0.85f, 0.85f, QColor(0xf2, 0xee, 0xe2), 14);
        shapes.box(clock + out * 0.1f, {0.09f, 0.62f, 0.04f}, dark, angle);
        shapes.box(clock + out * 0.1f + across * 0.2f, {0.45f, 0.08f, 0.04f}, dark, angle);
    }
    shapes.pyramid(foot + QVector3D(0, towerTop, 0), kTowerM + 0.3f, kTowerM + 0.3f, 2.4f, slate);
    shapes.tube(foot + QVector3D(0, towerTop + 0.7f, 0), foot + QVector3D(0, heightM - 1.2f, 0), 1.75f, 0.05f, slate, 8);
    shapes.tube(foot + QVector3D(0, heightM - 1.4f, 0), foot + QVector3D(0, heightM, 0), 0.06f, 0.06f, dark, 4);
    shapes.box(foot + QVector3D(0, heightM - 0.6f, 0), {0.7f, 0.08f, 0.08f}, dark);
}

// A roadside chapel, as at many a Flemish crossroads: whitewashed brick on a
// tarred foot, a steep tiled roof, an arched door with a statue lit inside.
void roadChapel(Builder &shapes)
{
    const QColor white(0xf0, 0xec, 0xe2);
    const QColor tar(0x3a, 0x38, 0x3a);
    const QColor tiles(0xa8, 0x4c, 0x36);
    const QColor wood(0x3e, 0x5a, 0x48);
    block(shapes, 0, 0, 3.0f, 3.8f, 0, 2.7f, white);
    block(shapes, 0, 0, 3.08f, 3.88f, 0, 0.45f, tar);
    constexpr float kAlongTheNave = static_cast<float>(M_PI) / 2.0f;
    shapes.gable({0, 2.7f, 0}, 3.9f, 3.5f, 2.2f, tiles, kAlongTheNave);
    // The white gable at each end, framed by the tiles' edge.
    for (const float end : {-1.0f, 1.0f})
        shapes.gable({0, 2.7f, end * 1.93f}, 0.1f, 2.9f, 1.82f, white, kAlongTheNave);
    shapes.box({0, 0.1f, 1.92f}, {1.2f, 1.9f, 0.08f}, wood);
    shapes.tube({0, 2.0f, 1.88f}, {0, 2.0f, 1.96f}, 0.6f, 0.6f, wood, 12);
    shapes.box({0, 1.2f, 1.98f}, {0.75f, 0.9f, 0.04f}, QColor(0x20, 0x20, 0x26));
    shapes.tube({0, 1.25f, 2.0f}, {0, 1.75f, 2.0f}, 0.12f, 0.05f, QColor(0x6a, 0x9c, 0xd0), 6);
    shapes.ball({0, 1.84f, 2.0f}, {0.08f, 0.09f, 0.05f}, QColor(0xf0, 0xd0, 0xb0), 3, 6);
    shapes.tube({0, 4.7f, 1.7f}, {0, 5.6f, 1.7f}, 0.04f, 0.04f, tar, 4);
    shapes.box({0, 5.2f, 1.7f}, {0.45f, 0.06f, 0.06f}, tar);
    // Pots of flowers by the door.
    for (const float side : {-1.0f, 1.0f}) {
        shapes.tube({side * 1.05f, 0.0f, 2.3f}, {side * 1.05f, 0.35f, 2.3f}, 0.18f, 0.22f, tiles, 8);
        shapes.ball({side * 1.05f, 0.5f, 2.3f}, {0.28f, 0.22f, 0.28f}, side < 0 ? QColor(0xd8, 0x3c, 0x58) : QColor(0xf0, 0xb8, 0x30), 3, 7);
    }
}

// The flag of Flanders on a pole: yellow, a black lion rampant told in a few
// blocks, blown out to the side. Seen from both faces.
void lionFlag(Builder &shapes, const QVector3D &foot, float poleM)
{
    const QColor yellow(0xfa, 0xd2, 0x1e);
    const QColor black(0x1c, 0x1a, 0x1a);
    shapes.tube(foot - QVector3D(0, 0.5f, 0), foot + QVector3D(0, poleM, 0), 0.05f, 0.035f, QColor(0xe6, 0xe6, 0xe4), 6);
    constexpr float kWide = 2.1f;
    constexpr float kTall = 1.5f;
    const float top = poleM - 0.1f;
    auto at = [&](float along, float up, float off) {   // along the cloth 0..1, up 0..1
        return foot + QVector3D(0.05f + along * kWide, top - (1.0f - up) * kTall - 0.12f * along, 0.16f * std::sin(along * 5.0f) + off);
    };
    constexpr int kFolds = 6;
    for (int fold = 0; fold < kFolds; ++fold) {
        const float from = static_cast<float>(fold) / kFolds;
        const float to = static_cast<float>(fold + 1) / kFolds;
        shapes.leaf(at(from, 0, 0), at(to, 0, 0), at(to, 1, 0), at(from, 1, 0), yellow);
    }
    // Body, head, mane, legs and tail, as (from, to) along and up the cloth.
    constexpr std::array<std::array<float, 4>, 9> kLion{{{0.42f, 0.30f, 0.60f, 0.68f}, {0.34f, 0.62f, 0.54f, 0.86f}, {0.26f, 0.68f, 0.36f, 0.78f},
                                                         {0.24f, 0.50f, 0.44f, 0.57f}, {0.26f, 0.36f, 0.44f, 0.43f}, {0.40f, 0.12f, 0.48f, 0.34f},
                                                         {0.55f, 0.12f, 0.64f, 0.36f}, {0.60f, 0.36f, 0.76f, 0.42f}, {0.70f, 0.40f, 0.76f, 0.80f}}};
    for (const auto &part : kLion)
        for (const float side : {-0.02f, 0.02f})
            shapes.leaf(at(part[0], part[1], side), at(part[2], part[1], side), at(part[2], part[3], side), at(part[0], part[3], side), black);
}

void flandersFlags(Builder &shapes)
{
    lionFlag(shapes, {-3.2f, 0, 0}, 6.4f);
    lionFlag(shapes, {0, 0, 0.3f}, 7.2f);
    lionFlag(shapes, {3.2f, 0, 0}, 6.4f);
}

// Race day on the Kwaremont: a white marquee of three peaks, tables and
// a crowd's worth of parasols out front, a flag at each end.
void raceTent(Builder &shapes)
{
    const QColor canvas(0xf6, 0xf4, 0xee);
    const QColor shaded(0xe2, 0xde, 0xd4);
    const QColor yellow(0xfa, 0xd2, 0x1e);
    const QColor wood(0x9a, 0x74, 0x4a);
    constexpr float kBayM = 7.0f;
    constexpr float kDeepM = 8.0f;
    constexpr float kEavesM = 2.8f;
    for (int bay = -1; bay <= 1; ++bay) {
        const float x = static_cast<float>(bay) * kBayM;
        shapes.box({x, kEavesM - 0.35f, 0}, {kBayM, 0.4f, kDeepM}, bay == 0 ? yellow : canvas);
        shapes.pyramid({x, kEavesM, 0}, kBayM, kDeepM, 1.3f, canvas);
        shapes.pyramid({x, kEavesM + 0.6f, 0}, kBayM * 0.45f, kDeepM * 0.45f, 2.2f, canvas);
        for (const float side : {-0.5f, 0.5f})
            for (const float z : {-0.5f, 0.5f})
                shapes.tube({x + side * (kBayM - 0.2f), -0.5f, z * (kDeepM - 0.2f)}, {x + side * (kBayM - 0.2f), kEavesM, z * (kDeepM - 0.2f)}, 0.06f, 0.06f, shaded, 5);
    }
    shapes.box({0, -0.4f, -kDeepM / 2.0f + 0.05f}, {3.0f * kBayM, kEavesM + 0.3f, 0.06f}, shaded);
    shapes.box({0, 0.0f, -1.6f}, {9.0f, 1.1f, 0.7f}, wood);   // the bar
    shapes.box({0, 1.1f, -1.6f}, {9.4f, 0.08f, 0.9f}, canvas);
    const std::array<QColor, 4> parasols{yellow, QColor(0xd8, 0x3a, 0x30), QColor(0xf6, 0xf4, 0xee), QColor(0x2c, 0x6a, 0xb0)};
    for (int table = 0; table < 4; ++table) {
        const QVector3D at(-8.4f + 5.6f * static_cast<float>(table), 0, 6.4f);
        shapes.tube(at, at + QVector3D(0, 1.05f, 0), 0.05f, 0.05f, shaded, 5);
        shapes.tube(at + QVector3D(0, 1.05f, 0), at + QVector3D(0, 1.1f, 0), 0.45f, 0.45f, wood, 10);
        shapes.tube(at + QVector3D(0, 1.1f, 0), at + QVector3D(0, 2.5f, 0), 0.03f, 0.03f, shaded, 4);
        shapes.tube(at + QVector3D(0, 2.2f, 0), at + QVector3D(0, 2.8f, 0), 1.35f, 0.02f, parasols.at(static_cast<std::size_t>(table)), 8);
    }
    lionFlag(shapes, {-11.6f, 0, 4.2f}, 7.5f);
    lionFlag(shapes, {10.6f, 0, 4.2f}, 7.5f);
}

// Villa Nobel in Sanremo, where Alfred Nobel lived: three pale yellow floors
// over an arcaded ground floor, ochre shutters, a balcony across the middle,
// a grey slate mansard with a pedimented dormer and chimneys. Its front (+z)
// to the road.
void villa(Builder &shapes, float heightM)
{
    const QColor wall(0xf0, 0xc8, 0xae);
    const QColor trim(0xf6, 0xea, 0xdc);
    const QColor plinth(0xd8, 0xb8, 0x9c);
    const QColor shutter(0xd8, 0xa8, 0x3a);
    const QColor slate(0x8c, 0x96, 0x9e);
    const QColor dark(0x3a, 0x3e, 0x42);
    constexpr float kWidth = 22.0f;
    constexpr float kDepth = 15.0f;
    const float eaves = heightM * 0.66f;
    const float floorM = eaves / 3.0f;
    block(shapes, 0, 0, kWidth, kDepth, 0, floorM, plinth);
    shapes.box({0, floorM, 0}, {kWidth, eaves - floorM, kDepth}, wall);
    const float front = kDepth / 2.0f + 0.03f;
    // The ground floor's arched windows and doors.
    const QColor glass(0x6a, 0x78, 0x82);
    for (int arch = 0; arch < 6; ++arch) {
        const float x = -kWidth / 2.0f + 2.2f + static_cast<float>(arch) * (kWidth - 4.4f) / 5.0f;
        const float spring = 0.4f + floorM * 0.55f;
        shapes.box({x, 0.3f, front}, {2.3f, floorM * 0.55f + 0.1f, 0.05f}, trim);
        shapes.tube({x, spring, front - 0.03f}, {x, spring, front + 0.02f}, 1.15f, 1.15f, trim, 12);
        shapes.box({x, 0.4f, front + 0.02f}, {2.0f, floorM * 0.55f, 0.05f}, glass);
        shapes.tube({x, spring, front - 0.01f}, {x, spring, front + 0.045f}, 1.0f, 1.0f, glass, 12);
        shapes.box({x, 0.4f, front + 0.05f}, {0.08f, floorM * 0.55f + 0.9f, 0.03f}, trim);
    }
    // Bands between the floors, the cornice under the roof.
    for (const float band : {floorM, 2.0f * floorM})
        shapes.box({0, band - 0.15f, 0}, {kWidth + 0.3f, 0.35f, kDepth + 0.3f}, trim);
    shapes.box({0, eaves - 0.2f, 0}, {kWidth + 1.2f, 0.5f, kDepth + 1.2f}, trim);
    // Tall windows with their shutters on the two floors above.
    for (int floor = 1; floor < 3; ++floor)
        for (int bay = 0; bay < 5; ++bay) {
            const float x = -kWidth / 2.0f + 2.8f + static_cast<float>(bay) * (kWidth - 5.6f) / 4.0f;
            shutteredWindow(shapes, {x, static_cast<float>(floor) * floorM + floorM * 0.8f, front}, 1.2f, floorM * 0.6f, shutter);
        }
    // The balcony across the middle of the first floor, its railing.
    shapes.box({0, floorM + 0.05f, front + 0.6f}, {11.0f, 0.25f, 1.3f}, trim);
    for (int post = 0; post <= 22; ++post)
        shapes.box({-5.4f + static_cast<float>(post) * 0.49f, floorM + 0.3f, front + 1.2f}, {0.06f, 0.9f, 0.06f}, dark);
    shapes.box({0, floorM + 1.2f, front + 1.2f}, {11.0f, 0.08f, 0.1f}, dark);
    // The slate mansard, its dormer with a pediment, two chimneys.
    batteredBlock(shapes, 0, 0, kWidth + 0.4f, kDepth + 0.4f, kWidth - 4.0f, kDepth - 4.0f, eaves + 0.3f, heightM - 1.2f, slate);
    shapes.pyramid({0, heightM - 1.2f, 0}, kWidth - 4.0f, kDepth - 4.0f, 1.2f, slate);
    const float dormerZ = kDepth / 2.0f - 1.1f;
    shapes.box({0, eaves + 0.3f, dormerZ}, {3.6f, 2.6f, 1.8f}, trim);
    shapes.gable({0, eaves + 2.9f, dormerZ}, 4.0f, 2.0f, 1.2f, trim);
    for (const float x : {-0.8f, 0.8f})
        shapes.box({x, eaves + 0.8f, dormerZ + 0.92f}, {0.9f, 1.5f, 0.05f}, dark);
    for (const float x : {-7.0f, 7.5f})
        shapes.box({x, heightM - 3.0f, -1.0f}, {0.9f, 3.6f, 0.9f}, wall);
}

// The co-cathedral of San Siro in Sanremo's old town: a Romanesque basilica
// in honey-coloured stone, its gabled front (+z) with a rose window over the
// deep arched portal, the lower aisles either side, and the bell tower with
// its white baroque top and green-tiled dome. \a heightM is the tower's.
void cathedral(Builder &shapes, float heightM)
{
    const QColor stone(0xd6, 0xbc, 0x8c);
    const QColor shade(0xc2, 0xa6, 0x76);
    const QColor roof(0x8e, 0x80, 0x6a);
    const QColor dark(0x3e, 0x34, 0x2a);
    const QColor white(0xec, 0xe6, 0xd8);
    const QColor tiles(0x3e, 0x7c, 0x5c);
    constexpr float kNaveWidth = 11.0f;
    constexpr float kAisleWidth = 6.0f;
    constexpr float kLength = 40.0f;
    constexpr float kNaveM = 18.0f;
    constexpr float kAisleM = 10.0f;
    // Nave and aisles, each under its own roof (ridges along z).
    block(shapes, 0, 0, kNaveWidth, kLength, 0, kNaveM, stone);
    shapes.gable({0, kNaveM, 0}, kLength, kNaveWidth + 0.6f, 4.5f, roof, static_cast<float>(M_PI) / 2.0f);
    for (const float side : {-1.0f, 1.0f}) {
        const float x = side * (kNaveWidth + kAisleWidth) / 2.0f;
        block(shapes, x, 0, kAisleWidth, kLength, 0, kAisleM, shade);
        shapes.gable({x, kAisleM, 0}, kLength, kAisleWidth + 0.4f, 1.6f, roof, static_cast<float>(M_PI) / 2.0f);
        for (int window = 0; window < 5; ++window)   // the clerestory's narrow round-headed windows
            shapes.box({side * (kNaveWidth / 2.0f + 0.03f), kNaveM - 5.5f, -14.0f + 7.0f * static_cast<float>(window)},
                       {0.06f, 2.6f, 0.7f}, dark);
    }
    // The front: its gable, the rose window, the portal and the aisles' doors.
    const float front = kLength / 2.0f + 0.04f;
    shapes.gable({0, kNaveM, kLength / 2.0f - 0.3f}, 0.8f, kNaveWidth + 0.6f, 4.5f, stone, static_cast<float>(M_PI) / 2.0f);
    shapes.tube({0, kNaveM - 2.5f, front - 0.05f}, {0, kNaveM - 2.5f, front + 0.08f}, 2.3f, 2.3f, shade, 20);
    shapes.tube({0, kNaveM - 2.5f, front + 0.08f}, {0, kNaveM - 2.5f, front + 0.12f}, 1.6f, 1.6f, dark, 16);
    for (int spoke = 0; spoke < 8; ++spoke) {
        const float around = static_cast<float>(M_PI) * static_cast<float>(spoke) / 8.0f;
        shapes.box({0, kNaveM - 2.5f - 1.5f * std::sin(around), front + 0.13f}, {0.18f, 3.0f * std::sin(around) + 0.01f, 0.03f}, shade,
                   around);
    }
    // The portal: a deep arch in a gabled porch.
    shapes.box({0, 0, front}, {6.4f, 9.0f, 1.6f}, shade);
    shapes.gable({0, 9.0f, front}, 1.6f, 6.8f, 2.2f, stone, static_cast<float>(M_PI) / 2.0f);
    shapes.box({0, 0, front + 0.82f}, {3.4f, 4.8f, 0.06f}, dark);
    shapes.tube({0, 4.8f, front + 0.79f}, {0, 4.8f, front + 0.85f}, 1.7f, 1.7f, dark, 14);
    for (const float side : {-1.0f, 1.0f}) {
        const float x = side * (kNaveWidth + kAisleWidth) / 2.0f;
        shapes.box({x, 0, front}, {1.6f, 3.2f, 0.06f}, dark);
        shapes.box({x + side * 0.9f, 4.5f, front}, {0.5f, 2.0f, 0.06f}, dark);
    }
    shapes.tube({0, kNaveM + 4.5f, kLength / 2.0f}, {0, kNaveM + 6.3f, kLength / 2.0f}, 0.08f, 0.08f, dark, 4);
    shapes.box({0, kNaveM + 5.6f, kLength / 2.0f}, {0.9f, 0.09f, 0.09f}, dark);
    // The bell tower at the back corner: square stone, then the white baroque
    // drum with its arched openings, corner pinnacles, the green dome.
    const QVector3D foot(kNaveWidth / 2.0f + kAisleWidth - 3.2f, 0, -kLength / 2.0f + 4.0f);
    const float stoneTop = heightM * 0.56f;
    shapes.box(foot - QVector3D(0, kFootingM, 0), {6.4f, stoneTop + kFootingM, 6.4f}, stone);
    shapes.box(foot + QVector3D(0, stoneTop, 0), {7.0f, 0.6f, 7.0f}, white);
    const float drum = stoneTop + 0.6f;
    const float drumTop = heightM * 0.78f;
    shapes.tube(foot + QVector3D(0, drum, 0), foot + QVector3D(0, drumTop, 0), 3.0f, 2.8f, white, 8);
    for (int side = 0; side < 4; ++side) {
        const float around = static_cast<float>(M_PI) / 2.0f * static_cast<float>(side);
        const QVector3D out(std::cos(around), 0, std::sin(around));
        shapes.box(foot + out * 2.85f + QVector3D(0, drum + 1.6f, 0), {0.9f, 3.0f, 0.9f}, dark, around);
        const QVector3D corner = foot + QVector3D(3.1f * (side < 2 ? 1.0f : -1.0f), drum, 3.1f * (side % 2 ? 1.0f : -1.0f));
        shapes.tube(corner, corner + QVector3D(0, 3.6f, 0), 0.35f, 0.02f, white, 4);
    }
    shapes.box(foot + QVector3D(0, drumTop, 0), {6.0f, 0.5f, 6.0f}, white, static_cast<float>(M_PI) / 8.0f);
    const float upper = drumTop + 0.5f;
    shapes.tube(foot + QVector3D(0, upper, 0), foot + QVector3D(0, upper + heightM * 0.1f, 0), 2.2f, 2.0f, white, 8);
    for (int side = 0; side < 4; ++side) {
        const float around = static_cast<float>(M_PI) / 2.0f * static_cast<float>(side) + static_cast<float>(M_PI) / 4.0f;
        shapes.box(foot + QVector3D(2.05f * std::cos(around), upper + 0.8f, 2.05f * std::sin(around)), {0.7f, 2.0f, 0.7f}, dark, around);
    }
    const float domeAt = upper + heightM * 0.1f;
    shapes.dome(foot + QVector3D(0, domeAt, 0), {2.2f, 2.6f, 2.2f}, tiles, 5, 12);
    shapes.tube(foot + QVector3D(0, domeAt + 2.5f, 0), foot + QVector3D(0, domeAt + 3.3f, 0), 0.45f, 0.4f, white, 8);
    shapes.ball(foot + QVector3D(0, domeAt + 3.5f, 0), {0.3f, 0.3f, 0.3f}, QColor(0xc8, 0xa2, 0x4a), 3, 8);
    shapes.tube(foot + QVector3D(0, domeAt + 3.7f, 0), foot + QVector3D(0, domeAt + 5.2f, 0), 0.06f, 0.06f, dark, 4);
    shapes.box(foot + QVector3D(0, domeAt + 4.6f, 0), {0.8f, 0.07f, 0.07f}, dark);
}

// Belvedere Castle on Vista Rock, as seen across Turtle Pond (south, +z):
// a slim round turret with a slate cone and the flag at the west end, the
// square tower with a wooden kiosk on its roof, a lower block, a wall along
// the rock, and the open loggia and little octagonal tower at the east end.
// Grey schist dressed with granite, all crenellated.
void castle(Builder &shapes, float heightM)
{
    const QColor schist(0x8a, 0x8d, 0x92);
    const QColor granite(0xa9, 0xab, 0xad);
    const QColor rock(0x5f, 0x5a, 0x56);
    const QColor slate(0x47, 0x4b, 0x55);
    const QColor wood(0xd9, 0xcf, 0xb4);
    const QColor trim(0x7c, 0x5c, 0x44);
    const QColor dark(0x2c, 0x2e, 0x33);
    constexpr float kRockTop = 5.0f;
    const float scale = heightM / 20.0f;
    // Vista Rock: humps of bare schist under it all, cracked into slabs
    // leaning every way, darker where they face down.
    struct Hump { float x, z, radius, top, lean; int sides; };
    const std::array<Hump, 11> kHumps{{
        {-17.0f, 1.0f, 8.0f, kRockTop + 0.4f, 0.4f, 5}, {-9.0f, 3.0f, 7.5f, kRockTop, -0.3f, 6},
        {-2.0f, 2.5f, 7.0f, kRockTop - 0.2f, 0.5f, 5},  {6.0f, 3.5f, 7.0f, kRockTop - 0.5f, -0.6f, 5},
        {13.0f, 3.0f, 6.5f, kRockTop - 0.3f, 0.3f, 6},  {20.0f, 2.0f, 7.5f, kRockTop, -0.2f, 5},
        {28.0f, 1.0f, 5.5f, kRockTop - 0.3f, 0.6f, 5},  {1.0f, 9.0f, 5.0f, kRockTop - 2.2f, 0.9f, 4},
        {11.0f, 9.5f, 5.5f, kRockTop - 2.8f, -0.8f, 4}, {20.0f, 8.5f, 4.5f, kRockTop - 2.0f, 0.4f, 5},
        {-13.0f, 8.0f, 4.0f, kRockTop - 3.2f, -0.5f, 4},
    }};
    for (const Hump &hump : kHumps) {
        const QVector3D foot(hump.x, -kFootingM, hump.z);
        const QVector3D crown(hump.x + hump.lean, hump.top, hump.z + 0.6f * hump.lean);
        shapes.tube(foot, crown, hump.radius, hump.radius * 0.55f, rock, hump.sides);
        shapes.tube(crown, crown + QVector3D(0.3f * hump.lean, 0.6f, 0), hump.radius * 0.55f, hump.radius * 0.25f, rock.lighter(108), hump.sides);
    }
    auto battlements = [&](float x, float z, float width, float depth, float top) {
        constexpr float kMerlonM = 0.9f;
        for (const float side : {-1.0f, 1.0f}) {
            const int acrossWidth = static_cast<int>((width - kMerlonM) / (2.0f * kMerlonM));
            for (int merlon = 0; merlon <= acrossWidth; ++merlon)
                shapes.box({x - width / 2.0f + kMerlonM / 2.0f + static_cast<float>(merlon) * 2.0f * kMerlonM, top, z + side * (depth / 2.0f - 0.3f)},
                           {kMerlonM, 0.9f, 0.6f}, schist);
            const int acrossDepth = static_cast<int>((depth - kMerlonM) / (2.0f * kMerlonM));
            for (int merlon = 0; merlon <= acrossDepth; ++merlon)
                shapes.box({x + side * (width / 2.0f - 0.3f), top, z - depth / 2.0f + kMerlonM / 2.0f + static_cast<float>(merlon) * 2.0f * kMerlonM},
                           {0.6f, 0.9f, kMerlonM}, schist);
        }
        shapes.box({x, top - 0.35f, z}, {width + 0.3f, 0.35f, depth + 0.3f}, granite);   // the coping
    };
    // A round-headed window on the south face (z), or the east one (x).
    auto window = [&](float x, float y, float z, bool east) {
        const QVector3D at(x, y, z);
        const QVector3D size = east ? QVector3D(0.15f, 1.5f, 0.9f) : QVector3D(0.9f, 1.5f, 0.15f);
        shapes.box(at - QVector3D(0, 0.1f, 0), size + QVector3D(east ? 0.0f : 0.35f, 0.3f, east ? 0.35f : 0.0f), granite);
        shapes.box(at, size + (east ? QVector3D(0.05f, 0, 0) : QVector3D(0, 0, 0.05f)), dark);
        const QVector3D arch = at + QVector3D(0, 1.5f, 0);
        const QVector3D out = east ? QVector3D(0.1f, 0, 0) : QVector3D(0, 0, 0.1f);
        shapes.tube(arch, arch + out, 0.45f, 0.45f, dark, 8);
    };

    // Courses of darker stone banding a wall's faces.
    auto courses = [&](float x, float z, float width, float depth, float bottom, float top) {
        const int bands = static_cast<int>((top - 0.8f - bottom - 1.1f) / 1.4f);
        for (int band = 0; band <= bands; ++band)
            shapes.box({x, bottom + 1.1f + static_cast<float>(band) * 1.4f, z}, {width + 0.06f, 0.14f, depth + 0.06f}, schist.darker(118));
    };
    // The square tower.
    const float towerTop = kRockTop + 11.5f * scale;
    block(shapes, -14.0f, 0.0f, 8.0f, 8.0f, 0, towerTop, schist);
    courses(-14.0f, 0.0f, 8.0f, 8.0f, kRockTop, towerTop);
    battlements(-14.0f, 0.0f, 8.0f, 8.0f, towerTop);
    for (const float y : {kRockTop + 2.5f, kRockTop + 7.0f})
        for (const float x : {-15.6f, -12.4f})
            window(x, y, 4.0f, false);
    window(-10.0f, kRockTop + 7.0f, 0.0f, true);
    // Its kiosk: four posts and a pointed roof, at the north-east corner.
    const QVector3D kiosk(-12.2f, towerTop, -2.0f);
    for (const float dx : {-1.3f, 1.3f})
        for (const float dz : {-1.3f, 1.3f})
            shapes.tube(kiosk + QVector3D(dx, 0, dz), kiosk + QVector3D(dx, 2.2f, dz), 0.1f, 0.1f, trim, 4);
    shapes.pyramid(kiosk + QVector3D(0, 2.2f, 0), 3.6f, 3.6f, 1.4f, slate, static_cast<float>(M_PI) / 4.0f);

    // The turret at the south-west corner: taller and slimmer, a slate cone, the flag.
    const QVector3D turret(-18.6f, 0.0f, 3.2f);
    const float turretTop = kRockTop + 16.5f * scale;
    shapes.tube(turret + QVector3D(0, -kFootingM, 0), turret + QVector3D(0, turretTop, 0), 2.2f, 2.2f, schist, 12);
    shapes.tube(turret + QVector3D(0, turretTop, 0), turret + QVector3D(0, turretTop + 0.5f, 0), 2.6f, 2.6f, granite, 12);
    shapes.tube(turret + QVector3D(0, turretTop + 0.5f, 0), turret + QVector3D(0, turretTop + 6.0f * scale, 0), 2.6f, 0.15f, slate, 12);
    for (const float y : {kRockTop + 6.0f, kRockTop + 11.0f})
        shapes.box(turret + QVector3D(0.6f, y, 2.1f), {0.5f, 1.2f, 0.2f}, dark, 0.3f);
    const QVector3D flagFoot = turret + QVector3D(0, turretTop + 5.8f * scale, 0);
    shapes.tube(flagFoot, flagFoot + QVector3D(0, 3.2f, 0), 0.05f, 0.05f, dark, 4);
    shapes.box(flagFoot + QVector3D(0.75f, 2.2f, 0), {1.5f, 0.9f, 0.05f}, QColor(0xb0, 0x34, 0x3a));
    shapes.box(flagFoot + QVector3D(0.35f, 2.65f, 0.01f), {0.7f, 0.45f, 0.05f}, QColor(0x2e, 0x3e, 0x7a));

    // The lower block east of the tower: three arched windows to the pond.
    const float blockTop = kRockTop + 7.5f * scale;
    block(shapes, -5.0f, 1.0f, 10.0f, 7.0f, 0, blockTop, schist);
    courses(-5.0f, 1.0f, 10.0f, 7.0f, kRockTop, blockTop);
    battlements(-5.0f, 1.0f, 10.0f, 7.0f, blockTop);
    for (const float x : {-8.0f, -5.0f, -2.0f})
        window(x, kRockTop + 3.5f, 4.5f, false);
    shapes.box({-5.0f, kRockTop - 0.2f, 4.6f}, {10.4f, 0.5f, 0.3f}, granite);   // a string course

    // The wall along the rock to the east, a terrace behind it.
    const float wallTop = kRockTop + 3.2f * scale;
    block(shapes, 9.0f, 2.0f, 18.0f, 6.0f, 0, wallTop, schist);
    courses(9.0f, 2.0f, 18.0f, 6.0f, kRockTop - 1.5f, wallTop);
    shapes.box({9.0f, wallTop - 0.3f, 2.0f}, {18.3f, 0.3f, 6.3f}, granite);
    for (int merlon = 0; merlon < 10; ++merlon)
        shapes.box({0.6f + static_cast<float>(merlon) * 1.8f, wallTop, 4.75f}, {0.9f, 0.7f, 0.5f}, schist);

    // The loggia: an open wooden pavilion on the terrace, a hipped slate
    // roof striped in red, and its octagonal tower beside it.
    const float floor = wallTop;
    block(shapes, 21.5f, 1.5f, 11.0f, 8.0f, 0, floor, schist);
    for (int post = 0; post < 5; ++post)
        for (const float z : {-1.8f, 4.8f})
            shapes.tube({17.0f + static_cast<float>(post) * 2.25f, floor, z}, {17.0f + static_cast<float>(post) * 2.25f, floor + 3.0f, z}, 0.13f, 0.13f, wood, 6);
    for (const float z : {-1.8f, 4.8f}) {
        shapes.box({21.5f, floor + 2.6f, z}, {9.4f, 0.4f, 0.25f}, wood);
        shapes.box({21.5f, floor + 0.9f, z}, {9.4f, 0.12f, 0.12f}, trim);   // the rail
    }
    shapes.box({21.5f, floor + 3.0f, 1.5f}, {10.4f, 0.3f, 7.6f}, trim);
    shapes.pyramid({21.5f, floor + 3.3f, 1.5f}, 10.6f, 7.8f, 1.2f, QColor(0x8c, 0x4c, 0x40));
    shapes.pyramid({21.5f, floor + 3.65f, 1.5f}, 9.6f, 6.9f, 1.95f, slate);
    const QVector3D octagon(28.6f, floor, 0.5f);
    shapes.tube(octagon + QVector3D(0, -kFootingM - floor, 0), octagon + QVector3D(0, 3.5f, 0), 2.0f, 2.0f, schist, 8);
    for (int post = 0; post < 8; ++post) {
        const float around = static_cast<float>(post) * static_cast<float>(M_PI) / 4.0f + static_cast<float>(M_PI) / 8.0f;
        const QVector3D foot = octagon + QVector3D(1.6f * std::cos(around), 3.5f, 1.6f * std::sin(around));
        shapes.tube(foot, foot + QVector3D(0, 2.6f, 0), 0.1f, 0.1f, wood, 4);
    }
    shapes.tube(octagon + QVector3D(0, 6.1f, 0), octagon + QVector3D(0, 6.5f, 0), 2.2f, 2.2f, trim, 8);
    shapes.tube(octagon + QVector3D(0, 6.5f, 0), octagon + QVector3D(0, 8.0f, 0), 2.2f, 1.1f, QColor(0x8c, 0x4c, 0x40), 8);
    shapes.tube(octagon + QVector3D(0, 8.0f, 0), octagon + QVector3D(0, 9.4f, 0), 1.1f, 1.1f, wood, 8);
    shapes.tube(octagon + QVector3D(0, 9.4f, 0), octagon + QVector3D(0, 11.4f, 0), 1.4f, 0.05f, slate, 8);
}

// A lodge in the snow: a stone ground floor, two of logs under a deep white
// roof, a great gable of glass lit from inside, a terrace and skis by the door.
// Its chimney smokes and its windows are lit: props (kinds 87 and 90).
void lodge(Builder &shapes)
{
    const QColor stone(0x8a, 0x86, 0x80), log(0x9a, 0x66, 0x3e), beam(0x6a, 0x46, 0x2c), snow(0xf4, 0xf7, 0xfc), frame(0xf0, 0xea, 0xdc);
    shapes.box({0, -kFootingM, 0}, {24.0f, kFootingM + 2.6f, 10.0f}, stone);
    constexpr int kLogs = 10;
    for (int course = 0; course < kLogs; ++course) {
        const float up = 2.75f + 0.36f * static_cast<float>(course);
        const QColor paint = course % 2 == 0 ? log : log.darker(110);
        for (const float z : {-4.9f, 4.9f})
            shapes.tube({-12.3f, up, z}, {12.3f, up, z}, 0.2f, 0.2f, paint, 7);
        for (const float x : {-11.9f, 11.9f})
            shapes.tube({x, up, -5.2f}, {x, up, 5.2f}, 0.2f, 0.2f, paint, 7);
    }
    shapes.box({0, 2.6f, 0}, {23.8f, 3.7f, 9.8f}, log.darker(125));
    // The long roof, and the glass gable standing out of its middle towards the road.
    constexpr float kEavesM = 6.2f;
    constexpr float kRidgeM = 10.6f;
    shapes.gable({0, kEavesM - 0.35f, 0}, 25.6f, 12.4f, kRidgeM - kEavesM, beam);
    shapes.gable({0, kEavesM, 0}, 26.0f, 12.8f, kRidgeM - kEavesM + 0.3f, snow);
    for (const float x : {-12.2f, 12.2f})
        shapes.box({x, kEavesM, 0}, {0.3f, 1.6f, 6.5f}, log);
    constexpr float kHalf = 4.6f;
    constexpr float kFrontZ = 7.2f;
    constexpr float kPeakM = 11.0f;
    shapes.box({0, -kFootingM, 5.6f}, {2.0f * kHalf, kFootingM + 6.4f, 2.0f * (kFrontZ - 5.6f)}, log);
    shapes.flatTriangle({-kHalf, 6.4f, kFrontZ}, {kHalf, 6.4f, kFrontZ}, {0, kPeakM - 0.3f, kFrontZ}, beam);
    for (const float side : {-1.0f, 1.0f}) {
        shapes.leaf({side * (kHalf + 1.0f), 5.5f, kFrontZ + 1.2f}, {0, kPeakM, kFrontZ + 1.2f}, {0, kPeakM, 0}, {side * (kHalf + 1.0f), 5.5f, 3.0f}, beam);
        shapes.leaf({side * (kHalf + 1.1f), 5.85f, kFrontZ + 1.4f}, {0, kPeakM + 0.45f, kFrontZ + 1.4f}, {0, kPeakM + 0.45f, 0}, {side * (kHalf + 1.1f), 5.85f, 3.0f}, snow);
        shapes.leaf({side * (kHalf + 1.1f), 5.45f, kFrontZ + 1.4f}, {0, kPeakM + 0.05f, kFrontZ + 1.4f}, {0, kPeakM + 0.45f, kFrontZ + 1.4f}, {side * (kHalf + 1.1f), 5.85f, kFrontZ + 1.4f}, snow);
        shapes.tube({side * 1.5f, 6.4f, kFrontZ + 0.05f}, {side * 1.5f, 9.1f, kFrontZ + 0.05f}, 0.1f, 0.1f, beam, 4);
        shapes.box({side * 2.6f, 3.0f, kFrontZ + 0.08f}, {0.12f, 2.8f, 0.1f}, frame);
        shapes.box({side * 2.6f, 4.35f, kFrontZ + 0.08f}, {2.6f, 0.12f, 0.1f}, frame);
    }
    shapes.box({0, 6.3f, kFrontZ + 0.05f}, {2.0f * kHalf, 0.25f, 0.2f}, beam);
    shapes.tube({0, 6.4f, kFrontZ + 0.05f}, {0, kPeakM - 0.4f, kFrontZ + 0.05f}, 0.1f, 0.1f, beam, 4);
    for (const float x : {-10.2f, -7.4f, 7.4f, 10.2f}) {
        shapes.box({x, 3.5f, 5.0f}, {1.5f, 1.7f, 0.3f}, frame);
        shapes.box({x, 3.62f, 5.1f}, {0.09f, 1.46f, 0.3f}, frame);
        shapes.box({x, 3.3f, 5.3f}, {1.7f, 0.2f, 0.4f}, snow);
    }
    shapes.box({0, 0.0f, kFrontZ + 0.03f}, {1.7f, 2.4f, 0.12f}, QColor(0x9c, 0x34, 0x2c));
    // The terrace, its rail capped with snow, and skis stuck in the drift in front.
    shapes.box({0, -kFootingM, 9.2f}, {17.0f, kFootingM + 0.25f, 4.0f}, beam);
    shapes.box({0, 0.25f, 9.2f}, {16.8f, 0.08f, 3.8f}, snow);
    for (const float side : {-1.0f, 1.0f}) {
        shapes.box({side * 5.2f, 1.15f, 11.1f}, {6.4f, 0.14f, 0.16f}, beam);
        shapes.box({side * 5.2f, 1.29f, 11.1f}, {6.4f, 0.08f, 0.2f}, snow);
        for (int post = 0; post < 5; ++post)
            shapes.tube({side * (2.1f + 1.55f * static_cast<float>(post)), 0.2f, 11.1f}, {side * (2.1f + 1.55f * static_cast<float>(post)), 1.2f, 11.1f}, 0.06f, 0.06f, beam, 5);
    }
    const std::array<QColor, 4> skis{QColor(0xe0, 0x3c, 0x34), QColor(0x2a, 0x86, 0xc4), QColor(0xf2, 0xb8, 0x34), QColor(0x3c, 0x9c, 0x64)};
    for (int pair = 0; pair < 4; ++pair)
        for (const float apart : {0.0f, 0.13f}) {
            const float x = 3.2f + 0.7f * static_cast<float>(pair) + apart;
            shapes.tube({x, -0.2f, 11.6f}, {x + 0.06f, 1.75f, 11.45f}, 0.045f, 0.035f, skis.at(static_cast<std::size_t>(pair)), 4);
        }
    // The chimney of field stone.
    shapes.box({7.0f, 6.0f, -1.6f}, {1.6f, 6.6f, 1.6f}, stone.lighter(108));
    shapes.box({7.0f, 12.6f, -1.6f}, {1.9f, 0.25f, 1.9f}, snow);
}

// A racecourse's grandstand, 5.5 times as long as it is tall: rows of
// people under a long golden roof held from behind, pennants along the top.
void grandstand(Builder &shapes, float height)
{
    const float length = 5.5f * height;
    const float half = length / 2.0f;
    const float backZ = -0.55f * height;
    const QColor concrete(0xe6, 0xe0, 0xd4);
    const QColor gold(0xd8, 0xae, 0x5c);
    const QColor glass(0x5c, 0x7c, 0x90);
    constexpr int kRows = 9;
    const float rowDeepM = 0.85f * height / kRows;
    const float rowTallM = 0.5f * height / kRows;
    Dice dice(1857);   // the year it opened
    const std::array<QColor, 7> coats{QColor(0xd8, 0x4a, 0x3c), QColor(0x3c, 0x78, 0xb4), QColor(0xf2, 0xc2, 0x3a), QColor(0xf0, 0xec, 0xe2),
                                      QColor(0x4c, 0x94, 0x5c), QColor(0xe0, 0x88, 0xa4), QColor(0x3a, 0x40, 0x52)};
    const std::array<QColor, 4> faces{QColor(0xf0, 0xc4, 0x9c), QColor(0xd8, 0xa4, 0x78), QColor(0x8c, 0x5a, 0x3c), QColor(0xf4, 0xd0, 0xb0)};
    for (int row = 0; row < kRows; ++row) {
        const float top = 1.4f + static_cast<float>(row) * rowTallM;
        const float z = 0.3f * height - (static_cast<float>(row) + 0.5f) * rowDeepM;
        shapes.box({0, -kFootingM, z}, {length, kFootingM + top, rowDeepM}, row % 2 == 0 ? concrete : concrete.darker(108));
        constexpr float kSeatM = 0.85f;
        const int seats = static_cast<int>((length - 2.0f) / kSeatM);
        for (int seat = 0; seat < seats; ++seat) {
            const float x = -half + 1.0f + static_cast<float>(seat) * kSeatM;
            // An aisle every so often, and seats still free.
            if (std::fmod(x + half, 11.0f) < 1.6f || dice.next() < 0.3f)
                continue;
            const float up = dice.between(0.7f, 0.95f);
            shapes.box({x, top, z}, {0.5f, up, 0.36f}, coats.at(static_cast<std::size_t>(dice.next() * 6.99f)));
            shapes.box({x, top + up, z}, {0.26f, 0.3f, 0.26f}, faces.at(static_cast<std::size_t>(dice.next() * 3.99f)));
        }
    }
    shapes.box({0, 1.4f, 0.3f * height + 0.05f}, {length, 1.0f, 0.08f}, QColor(0xf8, 0xf6, 0xf0));   // the front rail
    shapes.box({0, -kFootingM, backZ - 1.0f}, {length, kFootingM + 0.86f * height, 1.6f}, glass);
    for (int post = 0; post <= 8; ++post) {
        const float x = -half + length * static_cast<float>(post) / 8.0f;
        shapes.box({x, -kFootingM, backZ - 1.0f}, {0.5f, kFootingM + 0.95f * height, 2.0f}, concrete);
        shapes.tube({x, 0.9f * height, backZ}, {x, 0.98f * height, 0.35f * height}, 0.22f, 0.12f, gold.darker(120), 5);
        shapes.tube({x, 0.95f * height, backZ}, {x, 1.3f * height, backZ}, 0.07f, 0.05f, concrete, 5);
        const QColor pennant = coats.at(static_cast<std::size_t>(post % 5));
        shapes.leaf({x, 1.29f * height, backZ}, {x + 2.2f, 1.25f * height, backZ + 0.3f}, {x + 2.2f, 1.2f * height, backZ + 0.3f}, {x, 1.17f * height, backZ}, pennant);
    }
    const float eaves = 0.99f * height;
    shapes.quad({-half - 1.0f, 0.9f * height, backZ - 2.0f}, {-half - 1.0f, eaves, 0.42f * height}, {half + 1.0f, eaves, 0.42f * height}, {half + 1.0f, 0.9f * height, backZ - 2.0f}, gold);
    shapes.quad({half + 1.0f, 0.88f * height, backZ - 2.0f}, {half + 1.0f, eaves - 0.3f, 0.42f * height}, {-half - 1.0f, eaves - 0.3f, 0.42f * height}, {-half - 1.0f, 0.88f * height, backZ - 2.0f}, gold.darker(125));
    shapes.box({0, eaves - 0.45f, 0.42f * height}, {length + 2.0f, 0.5f, 0.15f}, gold.lighter(112));
}

// A tower's face of tall window bands between stone piers, on all four sides of a block standing on \a bottom.
void bandedBlock(Builder &shapes, float width, float depth, float bottom, float top, const QColor &stone, const QColor &glass, float x = 0.0f)
{
    shapes.box({x, bottom, 0}, {width, top - bottom, depth}, stone);
    constexpr float kBandM = 5.0f;
    constexpr float kProudM = 0.25f;
    const float height = (top - bottom) * 0.94f;
    auto bands = [&](float faceM, bool along) {
        const int count = std::max(1, static_cast<int>(faceM / kBandM));
        const float stepM = faceM / static_cast<float>(count);
        for (int band = 0; band < count; ++band) {
            const float at = (static_cast<float>(band) + 0.5f) * stepM - 0.5f * faceM;
            shapes.box({x + (along ? at : 0.0f), bottom + 0.02f * height, along ? 0.0f : at},
                       {along ? 0.46f * stepM : width + 2.0f * kProudM, height, along ? depth + 2.0f * kProudM : 0.46f * stepM}, glass);
        }
    };
    bands(width, true);
    bands(depth, false);
}

// The Empire State Building: its setbacks, the long shaft, the mooring mast and the aerial. \a heightM to the tip.
void empireState(Builder &shapes, float heightM)
{
    const QColor stone(0xd2, 0xc8, 0xb4), glass(0x6e, 0x7c, 0x8c), steel(0xb4, 0xba, 0xc2);
    const float s = heightM / 443.0f;
    shapes.box({0, 0, 0}, {128 * s, 26 * s, 58 * s}, stone.darker(106));
    bandedBlock(shapes, 98 * s, 52 * s, 26 * s, 84 * s, stone, glass);
    bandedBlock(shapes, 78 * s, 48 * s, 84 * s, 112 * s, stone, glass);
    bandedBlock(shapes, 58 * s, 42 * s, 112 * s, 294 * s, stone, glass);
    bandedBlock(shapes, 40 * s, 47 * s, 112 * s, 312 * s, stone.lighter(103), glass);
    shapes.box({0, 312 * s, 0}, {34 * s, 9 * s, 36 * s}, stone);
    shapes.tube({0, 321 * s, 0}, {0, 366 * s, 0}, 7.5f * s, 5.5f * s, steel, 10);
    for (const float yaw : {0.0f, 0.785f})
        shapes.box({0, 321 * s, 0}, {21 * s, 26 * s, 4 * s}, stone.lighter(105), yaw);
    shapes.cone({0, 366 * s, 0}, 5.8f * s, 15 * s, steel, 10);
    shapes.tube({0, 378 * s, 0}, {0, 443 * s, 0}, 1.9f * s, 0.5f * s, steel.darker(115), 6);
}

// The Chrysler Building: a slim pale shaft under a crown of shining arches and its needle. \a heightM to the tip.
void chrysler(Builder &shapes, float heightM)
{
    const QColor brick(0xda, 0xd6, 0xcc), glass(0x68, 0x74, 0x82), steel(0xc6, 0xd0, 0xda), lit(0x5c, 0x68, 0x78);
    const float s = heightM / 319.0f;
    bandedBlock(shapes, 60 * s, 56 * s, 0, 62 * s, brick, glass);
    bandedBlock(shapes, 44 * s, 44 * s, 62 * s, 100 * s, brick, glass);
    bandedBlock(shapes, 33 * s, 33 * s, 100 * s, 205 * s, brick, glass);
    // Seven tiers of arches, each narrower than the last, triangular windows on their faces.
    constexpr int kTiers = 6;
    float bottom = 205 * s;
    for (int tier = 0; tier < kTiers; ++tier) {
        const float share = static_cast<float>(tier) / kTiers;
        const float half = (16.0f - 13.0f * share) * s;
        const float rise = (15.0f - 3.0f * share) * s;
        shapes.dome({0, bottom, 0}, {half, rise * 1.35f, half}, tier % 2 == 0 ? steel : steel.darker(107), 5, 12);
        for (const float side : {-1.0f, 1.0f}) {
            const float out = half * 0.97f;
            for (const float at : {-0.45f, 0.0f, 0.45f}) {
                const float peak = bottom + rise * (at == 0.0f ? 0.95f : 0.72f);
                const float middle = at * half;
                const float wide = 0.17f * half;
                shapes.flatTriangle({side * (middle - wide), bottom + 0.1f * rise, side * out}, {side * (middle + wide), bottom + 0.1f * rise, side * out},
                                    {side * middle, peak, side * out * 0.92f}, lit);
                shapes.flatTriangle({side * out, bottom + 0.1f * rise, -side * (middle - wide)}, {side * out, bottom + 0.1f * rise, -side * (middle + wide)},
                                    {side * out * 0.92f, peak, -side * middle}, lit);
            }
        }
        bottom += rise * 0.78f;
    }
    shapes.cone({0, bottom, 0}, 3.4f * s, heightM - bottom, steel, 8);
}

// The San Remo, and the Eldorado: a broad block of flats by the park, two towers on it, a temple on each.
// It faces the park (+z); \a heightM to the lanterns.
void twinTowers(Builder &shapes, float heightM)
{
    const QColor stone(0xe0, 0xd2, 0xb4), glass(0x62, 0x6c, 0x7a), copper(0x7c, 0xa8, 0x94);
    const float s = heightM / 122.0f;
    bandedBlock(shapes, 60 * s, 34 * s, 0, 58 * s, stone, glass);
    shapes.box({0, 58 * s, 0}, {61.5f * s, 1.6f * s, 35.5f * s}, stone.lighter(106));
    for (const float side : {-1.0f, 1.0f}) {
        const float x = side * 19.0f * s;
        bandedBlock(shapes, 18 * s, 18 * s, 59 * s, 88 * s, stone, glass, x);
        shapes.box({x, 88 * s, 0}, {19.5f * s, 1.5f * s, 19.5f * s}, stone.lighter(106));
        bandedBlock(shapes, 13 * s, 13 * s, 89.5f * s, 97 * s, stone, glass, x);
        shapes.tube({x, 97 * s, 0}, {x, 107 * s, 0}, 3.6f * s, 3.6f * s, stone.darker(125), 10);
        for (int column = 0; column < 8; ++column) {
            const float angle = static_cast<float>(column) * static_cast<float>(M_PI) / 4.0f;
            const QVector3D foot(x + 5.0f * s * std::cos(angle), 97 * s, 5.0f * s * std::sin(angle));
            shapes.tube(foot, foot + QVector3D(0, 10 * s, 0), 0.8f * s, 0.7f * s, stone.lighter(106), 6);
        }
        shapes.tube({x, 107 * s, 0}, {x, 109 * s, 0}, 6.2f * s, 6.2f * s, stone.lighter(106), 12);
        shapes.cone({x, 109 * s, 0}, 5.4f * s, 9 * s, copper, 10);
        shapes.tube({x, 117 * s, 0}, {x, 122 * s, 0}, 0.6f * s, 0.3f * s, copper, 5);
    }
}

// The Cartier monument at the foot of Mont Royal: a granite column on broad steps, a winged figure
// on it, bronze lions and allegories about its foot. \a heightM to the raised wreath.
void cartierMonument(Builder &shapes, float heightM)
{
    const QColor granite(0xd6, 0xd0, 0xc4), bronze(0x5e, 0x8c, 0x7c), dark(0x4c, 0x6e, 0x64);
    const float s = heightM / 30.0f;
    // The lowest step reaches down into the lawn's slope.
    shapes.box({0, -2.0f, 0}, {19 * s, 2.5f, 19 * s}, granite.darker(112));
    for (int step = 0; step < 3; ++step) {
        const float side = (16.0f - 2.4f * static_cast<float>(step)) * s;
        shapes.box({0, 0.5f + 0.5f * static_cast<float>(step), 0}, {side, 0.5f, side}, granite.darker(step % 2 == 0 ? 104 : 109));
    }
    shapes.box({0, 2.0f, 0}, {7.6f * s, 3.6f * s, 7.6f * s}, granite);
    shapes.box({0, 2.0f + 3.6f * s, 0}, {8.4f * s, 0.6f * s, 8.4f * s}, granite.lighter(106));
    batteredBlock(shapes, 0, 0, 4.2f * s, 4.2f * s, 3.0f * s, 3.0f * s, 2.0f + 4.2f * s, 20.6f * s, granite);
    shapes.box({0, 20.6f * s, 0}, {4.4f * s, 0.9f * s, 4.4f * s}, granite.lighter(106));
    shapes.ball({0, 22.2f * s, 0}, {0.9f * s, 0.9f * s, 0.9f * s}, bronze, 5, 10);
    // The winged figure, a wreath held up.
    shapes.cone({0, 22.8f * s, 0}, 1.0f * s, 3.8f * s, bronze, 8);
    shapes.ball({0, 25.6f * s, 0}, {0.6f * s, 0.9f * s, 0.45f * s}, bronze, 5, 8);
    shapes.ball({0, 27.0f * s, 0}, {0.42f * s, 0.5f * s, 0.42f * s}, bronze, 5, 8);
    shapes.tube({0.4f * s, 26.1f * s, 0.1f * s}, {1.2f * s, 28.9f * s, 0.6f * s}, 0.2f * s, 0.13f * s, bronze, 6);
    shapes.ball({1.3f * s, 29.4f * s, 0.65f * s}, {0.55f * s, 0.55f * s, 0.16f * s}, bronze.lighter(120), 5, 10);
    for (const float side : {-1.0f, 1.0f})
        shapes.leaf({side * 0.3f * s, 26.4f * s, -0.4f * s}, {side * 2.3f * s, 28.6f * s, -1.0f * s}, {side * 2.6f * s, 25.4f * s, -1.1f * s},
                    {side * 0.4f * s, 24.4f * s, -0.4f * s}, bronze);
    // Cartier himself on the front, and a seated figure on each other side.
    shapes.tube({0, 2.0f + 4.2f * s, 3.0f * s}, {0, 9.0f * s, 3.0f * s}, 0.6f * s, 0.42f * s, dark, 8);
    shapes.ball({0, 9.4f * s, 3.0f * s}, {0.4f * s, 0.48f * s, 0.4f * s}, dark, 5, 8);
    shapes.tube({0.35f * s, 8.6f * s, 3.0f * s}, {1.3f * s, 8.1f * s, 3.5f * s}, 0.18f * s, 0.14f * s, dark, 6);
    const std::array<QVector3D, 3> seats{QVector3D(-1, 0, 0), QVector3D(1, 0, 0), QVector3D(0, 0, -1)};
    for (const QVector3D &out : seats) {
        const QVector3D seat = out * (4.6f * s) + QVector3D(0, 2.0f, 0);
        shapes.cone(seat, 1.1f * s, 3.0f * s, bronze, 8);
        shapes.ball(seat + QVector3D(0, 3.0f * s, 0), {0.4f * s, 0.46f * s, 0.4f * s}, bronze, 5, 8);
    }
    // A lion lying at each corner, looking out.
    for (const float x : {-1.0f, 1.0f})
        for (const float z : {-1.0f, 1.0f}) {
            const QVector3D at(x * 6.6f * s, 0.5f, z * 6.6f * s);
            const QVector3D out = QVector3D(x, 0, z).normalized();
            shapes.box(at, {2.4f * s, 0.9f * s, 2.4f * s}, granite, 0.785f);
            const QVector3D back = at + QVector3D(0, 1.5f * s, 0);
            shapes.tube(back - out * (1.1f * s), back + out * (0.5f * s), 0.55f * s, 0.65f * s, dark, 8);
            shapes.ball(back + out * (0.9f * s) + QVector3D(0, 0.6f * s, 0), {0.75f * s, 0.8f * s, 0.75f * s}, dark, 5, 8);
        }
}

// The Olympic Stadium, far across the city: its white tower leaning over the roof it holds by cables.
// The stadium lies ahead of the tower (+z); \a heightM to the tower's tip.
void olympicStadium(Builder &shapes, float heightM)
{
    const QColor concrete(0xea, 0xe8, 0xe2), glass(0x74, 0x84, 0x94), roof(0xf4, 0xf4, 0xf2);
    const float s = heightM / 165.0f;
    constexpr int kSections = 8;
    auto section = [&](int index) {   // the four corners, round from the back left
        const float up = static_cast<float>(index) / kSections;
        const float middle = (-8.0f + 118.0f * std::pow(up, 1.35f)) * s;
        const float deep = (34.0f - 20.0f * up) * s;
        const float wide = (34.0f - 17.0f * up) * s;
        const float y = 165.0f * up * s;
        return std::array<QVector3D, 4>{QVector3D(-0.45f * wide, y, middle - deep), QVector3D(0.45f * wide, y, middle - deep),
                                        QVector3D(wide, y, middle + deep), QVector3D(-wide, y, middle + deep)};
    };
    for (int index = 0; index < kSections; ++index) {
        const std::array<QVector3D, 4> low = section(index);
        const std::array<QVector3D, 4> high = section(index + 1);
        for (std::size_t side = 0; side < 4; ++side) {
            const std::size_t next = (side + 1) % 4;
            // The back's glass, where the cable car climbs.
            shapes.quad(low.at(next), low.at(side), high.at(side), high.at(next), side == 0 ? glass : concrete);
        }
    }
    const std::array<QVector3D, 4> top = section(kSections);
    shapes.quad(top.at(3), top.at(2), top.at(1), top.at(0), concrete);
    const QVector3D bowl(0, 0, 185.0f * s);
    shapes.tube(bowl, bowl + QVector3D(0, 38.0f * s, 0), 128.0f * s, 140.0f * s, concrete, 28);
    shapes.dome(bowl + QVector3D(0, 38.0f * s, 0), {140.0f * s, 16.0f * s, 140.0f * s}, roof, 4, 28);
    constexpr int kRibs = 28;
    for (int rib = 0; rib < kRibs; ++rib) {
        const float angle = 2.0f * static_cast<float>(M_PI) * static_cast<float>(rib) / kRibs;
        const QVector3D out(std::cos(angle), 0, std::sin(angle));
        shapes.tube(bowl + out * (134.0f * s), bowl + out * (143.0f * s) + QVector3D(0, 42.0f * s, 0), 3.0f * s, 4.0f * s, concrete.darker(110), 5);
    }
    const QVector3D tip = 0.5f * (top.at(2) + top.at(3));
    for (int cable = -3; cable <= 3; ++cable)
        shapes.tube(tip, bowl + QVector3D(static_cast<float>(cable) * 22.0f * s, 52.0f * s, (cable % 2 == 0 ? 25.0f : -25.0f) * s), 0.7f * s, 0.7f * s, glass, 4);
}

} // namespace

QVector<Vertex> landmark(const QString &kind, double heightM)
{
    Builder shapes;
    const auto height = static_cast<float>(heightM);
    if (kind == QLatin1String("steeple"))
        steeple(shapes, height);
    else if (kind == QLatin1String("eiffel"))
        eiffel(shapes, height);
    else if (kind == QLatin1String("mast"))
        mast(shapes, height);
    else if (kind == QLatin1String("cross"))
        cross(shapes, height);
    else if (kind == QLatin1String("fountain"))
        fountain(shapes);
    else if (kind == QLatin1String("bowbridge"))
        bowBridge(shapes);
    else if (kind == QLatin1String("empirestate"))
        empireState(shapes, height);
    else if (kind == QLatin1String("chrysler"))
        chrysler(shapes, height);
    else if (kind == QLatin1String("twintowers"))
        twinTowers(shapes, height);
    else if (kind == QLatin1String("cartier"))
        cartierMonument(shapes, height);
    else if (kind == QLatin1String("olympicstadium"))
        olympicStadium(shapes, height);
    else if (kind == QLatin1String("lodge"))
        lodge(shapes);
    else if (kind == QLatin1String("grandstand"))
        grandstand(shapes, height);
    else if (kind == QLatin1String("windmill"))
        windmill(shapes);
    else if (kind == QLatin1String("chapel"))
        snowChapel(shapes);
    else if (kind == QLatin1String("chalet"))
        chalet(shapes);
    else if (kind == QLatin1String("dome"))
        oratory(shapes);
    else if (kind == QLatin1String("lattice"))
        latticeTower(shapes, height);
    else if (kind == QLatin1String("castle"))
        castle(shapes, height);
    else if (kind == QLatin1String("memorial"))
        memorial(shapes);
    else if (kind == QLatin1String("lighthouse"))
        lighthouse(shapes, height);
    else if (kind == QLatin1String("formentorlight"))
        formentorLight(shapes, height);
    else if (kind == QLatin1String("parietti"))
        roadBuilderMonument(shapes);
    else if (kind == QLatin1String("watchtower"))
        watchtower(shapes, height);
    else if (kind == QLatin1String("mountainchurch"))
        mountainChurch(shapes, height, false);
    else if (kind == QLatin1String("whitechurch"))
        mountainChurch(shapes, height, true);
    else if (kind == QLatin1String("villa"))
        villa(shapes, height);
    else if (kind == QLatin1String("cathedral"))
        cathedral(shapes, height);
    else if (kind == QLatin1String("brickchurch"))
        brickChurch(shapes, height);
    else if (kind == QLatin1String("roadchapel"))
        roadChapel(shapes);
    else if (kind == QLatin1String("flandersflags"))
        flandersFlags(shapes);
    else if (kind == QLatin1String("racetent"))
        raceTent(shapes);
    return shapes.vertices;
}

namespace {
// A lodgepole pine: a tall bare reddish trunk, a few dead twigs, a small ragged crown at the top.
void lodgepole(Builder &shapes)
{
    Dice dice(83);
    const QColor bark(0x8a, 0x5c, 0x40);
    const QColor needles(0x3f, 0x6a, 0x36);
    shapes.tube({0, 0, 0}, {0.01f, 0.94f, 0}, 0.019f, 0.007f, bark, 5);
    for (int twig = 0; twig < 3; ++twig) {
        const float around = 2.4f * static_cast<float>(twig);
        const float up = 0.28f + 0.09f * static_cast<float>(twig);
        shapes.tube({0, up, 0}, {0.06f * std::cos(around), up - 0.01f, 0.06f * std::sin(around)}, 0.005f, 0.002f, bark.darker(125), 3);
    }
    constexpr int kClumps = 7;
    for (int clump = 0; clump < kClumps; ++clump) {
        const float share = static_cast<float>(clump) / static_cast<float>(kClumps - 1);
        const float around = 2.4f * static_cast<float>(clump);
        const float out = 0.075f * (1.0f - 0.85f * share);
        const float wide = (0.095f - 0.05f * share) * dice.between(0.9f, 1.15f);
        shapes.ball({std::cos(around) * out, 0.56f + 0.38f * share, std::sin(around) * out}, {wide, 0.062f, wide}, shade(needles, dice, 12), 3, 6);
    }
}

// A trembling aspen in winter: a pale trunk scarred with dark marks, bare boughs reaching up.
void bareAspen(Builder &shapes, bool near)
{
    Dice dice(97);
    const QColor bark(0xd8, 0xd4, 0xc0);
    const QColor mark(0x4a, 0x44, 0x3c);
    const QColor bough(0xa8, 0x9c, 0x88);
    auto trunkAt = [](float up) { return QVector3D(0.03f * up * up, up, 0.015f * std::sin(5.0f * up)); };
    constexpr int kPieces = 6;
    for (int piece = 0; piece < kPieces; ++piece) {
        const float from = 0.15f * static_cast<float>(piece);
        const float to = from + 0.15f;
        const float band = to - dice.between(0.012f, 0.022f);
        if (!near) {
            shapes.tube(trunkAt(from), trunkAt(to), 0.021f - 0.018f * from, 0.021f - 0.018f * to, bark, 5);
            continue;
        }
        shapes.tube(trunkAt(from), trunkAt(band), 0.021f - 0.018f * from, 0.021f - 0.018f * band, bark, 5);
        shapes.tube(trunkAt(band), trunkAt(to), 0.021f - 0.018f * band, 0.021f - 0.018f * to, mark, 5);
    }
    constexpr int kBoughs = 9;
    for (int each = 0; each < kBoughs; ++each) {
        const float share = static_cast<float>(each) / static_cast<float>(kBoughs - 1);
        const float around = 2.4f * static_cast<float>(each) + dice.between(-0.3f, 0.3f);
        const float up = 0.36f + 0.46f * share;
        const float reach = (0.19f - 0.11f * share) * dice.between(0.85f, 1.15f);
        const QVector3D way(std::cos(around), 0, std::sin(around));
        const QVector3D foot = trunkAt(up);
        const QVector3D elbow = foot + way * (0.6f * reach) + QVector3D(0, 0.6f * reach, 0);
        const QVector3D tip = foot + way * reach + QVector3D(0, 1.35f * reach, 0);
        shapes.tube(foot, elbow, 0.0085f, 0.0055f, bark.darker(108), 3);
        shapes.tube(elbow, tip, 0.0055f, 0.0025f, bough, 3);
        const QVector3D aside(-way.z(), 0, way.x());
        for (const float turn : {-1.0f, 1.0f})
            shapes.tube(elbow, elbow + (way * 0.25f + aside * (0.4f * turn) + QVector3D(0, 0.55f, 0)) * reach, 0.0045f, 0.002f, bough, 3);
    }
}

// A dead trunk left by an old fire: grey, its top broken off, a few stubs.
void deadTrunk(Builder &shapes)
{
    const QColor wood(0x8c, 0x84, 0x7a);
    shapes.tube({0, 0, 0}, {0.02f, 0.62f, 0.01f}, 0.03f, 0.017f, wood, 6);
    shapes.tube({0.02f, 0.62f, 0.01f}, {0.045f, 0.72f, 0.01f}, 0.017f, 0.003f, wood.darker(115), 5);
    for (int stub = 0; stub < 6; ++stub) {
        const float around = 2.4f * static_cast<float>(stub);
        const float up = 0.24f + 0.065f * static_cast<float>(stub);
        shapes.tube({0.01f, up, 0}, {0.01f + 0.09f * std::cos(around), up + 0.03f, 0.09f * std::sin(around)}, 0.008f, 0.003f, wood.darker(108), 3);
    }
}
} // namespace

QVector<Vertex> tree(int kind, bool near)
{
    Builder shapes;
    switch (kind) {
    case 0:
        broadleaf(shapes, near, QColor(0x5a, 0x45, 0x33), QColor(0x3d, 0x7a, 0x2a), 0.42f, {0, 0.64f, 0},
                  QVector3D(0.32f, 0.3f, 0.32f), 11);
        break;
    case 1:
        broadleaf(shapes, near, QColor(0x4f, 0x3d, 0x2e), QColor(0x2e, 0x6b, 0x2c), 0.4f, {0, 0.66f, 0},
                  QVector3D(0.3f, 0.32f, 0.3f), 29);
        break;
    case 2:   // a plane tree: pale bark, a lighter crown
        broadleaf(shapes, near, QColor(0xb8, 0xae, 0x8c), QColor(0x7f, 0x95, 0x3a), 0.5f, {0, 0.7f, 0},
                  QVector3D(0.34f, 0.27f, 0.34f), 47);
        break;
    case 3:
        conifer(shapes, QColor(0x2c, 0x66, 0x44), 1.0f, 5);
        break;
    case 4:
        conifer(shapes, QColor(0x33, 0x6e, 0x3e), 0.85f, 9);
        break;
    case 5:
        olive(shapes, near);
        break;
    case 6:
        stonePine(shapes, near);
        break;
    case 7:
        cypress(shapes);
        break;
    case 8:
        palm(shapes);
        break;
    case 9:
        birch(shapes, near);
        break;
    case 10:   // a larch: fresh pale needles, thin open tiers
        conifer(shapes, QColor(0x7d, 0x9c, 0x3e), 0.72f, 17);
        break;
    case 12:
        pollardWillow(shapes, near);
        break;
    case 13:
        poplar(shapes, near);
        break;
    case 14:
        lodgepole(shapes);
        break;
    case 15:
        bareAspen(shapes, near);
        break;
    case 16:   // a mountain spruce: a dark narrow spire
        conifer(shapes, QColor(0x24, 0x54, 0x4a), 0.5f, 31);
        break;
    case 17:
        deadTrunk(shapes);
        break;
    case 18:
        aleppoPine(shapes, near);
        break;
    default:   // a lime: a dark trunk, a tall dense rounded crown
        broadleaf(shapes, near, QColor(0x45, 0x3a, 0x30), QColor(0x4b, 0x7f, 0x2e), 0.36f, {0, 0.6f, 0},
                  QVector3D(0.3f, 0.36f, 0.3f), 61);
        break;
    }
    shapes.dropHidden();
    // The alpha byte says which: the shader shows the near shape close up, the far one further off.
    for (Vertex &vertex : shapes.vertices)
        vertex.rgba = (vertex.rgba & 0x00ffffffu) | (near ? 0xff000000u : 0u);
    return shapes.vertices;
}

namespace {

// \a fewest: for the horizon, a spike for a trunk.
QVector<Vertex> simpleTree(int kind, bool fewest)
{
    Builder shapes;
    auto trunk = [&](float topM, const QColor &bark) {
        shapes.tube({0, 0, 0}, {0, fewest ? topM + 0.15f : topM, 0}, 0.03f, fewest ? 0.0f : 0.022f, bark, 3);
    };
    auto roundCrown = [&](const QColor &bark, const QColor &leaves, float trunkTop, const QVector3D &centre, const QVector3D &radii) {
        trunk(trunkTop, bark);
        shapes.ball(centre, radii, leaves, 3, 5);
    };
    auto cone = [&](const QColor &needles, float slim) {
        trunk(0.2f, QColor(0x5b, 0x40, 0x2c));
        shapes.tube({0, 0.12f, 0}, {0, 0.98f, 0}, slim * 0.31f, fewest ? 0.0f : 0.004f, needles, 5);
    };
    switch (kind) {
    case 0: roundCrown(QColor(0x5a, 0x45, 0x33), QColor(0x3d, 0x7a, 0x2a), 0.42f, {0, 0.64f, 0}, {0.305f, 0.3f, 0.305f}); break;
    case 1: roundCrown(QColor(0x4f, 0x3d, 0x2e), QColor(0x2e, 0x6b, 0x2c), 0.4f, {0, 0.66f, 0}, {0.3f, 0.32f, 0.3f}); break;
    case 2: roundCrown(QColor(0xb8, 0xae, 0x8c), QColor(0x7f, 0x95, 0x3a), 0.5f, {0, 0.7f, 0}, {0.335f, 0.275f, 0.335f}); break;
    case 3: cone(QColor(0x2c, 0x66, 0x44), 1.0f); break;
    case 4: cone(QColor(0x33, 0x6e, 0x3e), 0.85f); break;
    case 5: roundCrown(QColor(0x6b, 0x5d, 0x4f), QColor(0x6f, 0x7a, 0x55), 0.4f, {0.02f, 0.64f, 0}, {0.35f, 0.24f, 0.35f}); break;
    case 6:   // a stone pine: the bare trunk, the flat umbrella
        trunk(0.84f, QColor(0x7a, 0x52, 0x36));
        shapes.ball({0, 0.9f, 0}, {0.39f, 0.115f, 0.39f}, QColor(0x2f, 0x55, 0x2a), 2, 6);
        break;
    case 7: shapes.ball({0, 0.5f, 0}, {0.1f, 0.49f, 0.1f}, QColor(0x2c, 0x5a, 0x2e), 3, 4); break;
    case 8: return {};   // palms are few: they keep their far shape
    case 9: roundCrown(QColor(0xe6, 0xe2, 0xd6), QColor(0x84, 0xa6, 0x48), 0.5f, {0, 0.68f, 0}, {0.205f, 0.3f, 0.205f}); break;
    case 10: cone(QColor(0x7d, 0x9c, 0x3e), 0.72f); break;
    case 12: roundCrown(QColor(0x6a, 0x5e, 0x4c), QColor(0x8f, 0xa8, 0x5c), 0.44f, {0, 0.71f, 0}, {0.34f, 0.31f, 0.34f}); break;
    case 13: roundCrown(QColor(0x8c, 0x86, 0x76), QColor(0x6c, 0x92, 0x42), 0.45f, {0, 0.66f, 0}, {0.128f, 0.36f, 0.128f}); break;
    case 14:
        trunk(0.62f, QColor(0x8a, 0x5c, 0x40));
        shapes.ball({0, 0.75f, 0}, {0.115f, 0.225f, 0.115f}, QColor(0x3f, 0x6a, 0x36), 3, 4);
        break;
    case 15:
        shapes.tube({0, 0, 0}, {0.02f, 0.92f, 0}, 0.021f, 0.004f, QColor(0xd8, 0xd4, 0xc0), 3);
        for (int each = 0; each < 4; ++each) {
            const float around = 2.4f * static_cast<float>(each);
            const float up = 0.38f + 0.12f * static_cast<float>(each);
            const float reach = 0.2f - 0.03f * static_cast<float>(each);
            shapes.tube({0, up, 0}, {reach * std::cos(around), up + 1.35f * reach, reach * std::sin(around)}, 0.018f, 0.0095f, QColor(0xb4, 0xa9, 0x96), 3);
        }
        break;
    case 16: cone(QColor(0x24, 0x54, 0x4a), 0.5f); break;
    case 18:
        trunk(0.5f, QColor(0x86, 0x6c, 0x58));
        shapes.ball({0.02f, 0.67f, 0}, {0.38f, 0.35f, 0.37f}, QColor(0x56, 0x70, 0x3a), 3, 5);
        break;
    case 17: shapes.tube({0, 0, 0}, {0.04f, 0.72f, 0.01f}, 0.036f, 0.016f, QColor(0x8c, 0x84, 0x7a), 3); break;
    default: roundCrown(QColor(0x45, 0x3a, 0x30), QColor(0x4b, 0x7f, 0x2e), 0.36f, {0, 0.6f, 0}, {0.28f, 0.35f, 0.28f}); break;
    }
    for (Vertex &vertex : shapes.vertices)
        vertex.rgba = (vertex.rgba & 0x00ffffffu) | (fewest ? 0x40000000u : 0x80000000u);
    return shapes.vertices;
}

} // namespace

QVector<Vertex> distantTree(int kind)
{
    return simpleTree(kind, false);
}

QVector<Vertex> horizonTree(int kind)
{
    // Without the undersides, nor the triangles with no width at a tip.
    const QVector<Vertex> shape = simpleTree(kind, true);
    QVector<Vertex> kept;
    for (qsizetype at = 0; at + 2 < shape.size(); at += 3) {
        const auto corner = [&](qsizetype index) { return QVector3D(shape.at(at + index).x, shape.at(at + index).y, shape.at(at + index).z); };
        const QVector3D across = QVector3D::crossProduct(corner(1) - corner(0), corner(2) - corner(0));
        const bool underside = shape.at(at).ny < -0.99f;
        if (across.lengthSquared() > 1e-12f && !underside)
            kept << shape.at(at) << shape.at(at + 1) << shape.at(at + 2);
    }
    return kept;
}

// A boulder: a ball of facets, each corner pushed in or out a little,
// sunk a third into the ground; flat-shaded, each facet its own shade.
void boulder(Builder &shapes, const QVector3D &centre, const QVector3D &radii, const QColor &stone, quint32 seed)
{
    Dice dice(seed);
    constexpr int kRings = 4;
    constexpr int kSegments = 7;
    std::array<std::array<QVector3D, kSegments>, kRings + 1> corner{};
    for (int ring = 0; ring <= kRings; ++ring)
        for (int segment = 0; segment < kSegments; ++segment) {
            const float up = static_cast<float>(M_PI) * (static_cast<float>(ring) / kRings - 0.5f);
            const float round = 2.0f * static_cast<float>(M_PI) * (static_cast<float>(segment) + 0.5f * static_cast<float>(ring % 2)) / kSegments;
            const float push = ring == 0 || ring == kRings ? 1.0f : dice.between(0.78f, 1.12f);
            corner.at(static_cast<std::size_t>(ring)).at(static_cast<std::size_t>(segment)) =
                centre + QVector3D(std::cos(up) * std::cos(round) * radii.x(), std::sin(up) * radii.y(), std::cos(up) * std::sin(round) * radii.z()) * push;
        }
    auto shade = [&] { return stone.darker(static_cast<int>(dice.between(92.0f, 112.0f))); };
    for (std::size_t ring = 0; ring < kRings; ++ring)
        for (std::size_t segment = 0; segment < kSegments; ++segment) {
            const std::size_t next = (segment + 1) % kSegments;
            const QVector3D &a = corner.at(ring).at(segment);
            const QVector3D &b = corner.at(ring).at(next);
            const QVector3D &c = corner.at(ring + 1).at(next);
            const QVector3D &d = corner.at(ring + 1).at(segment);
            // Outward-facing whichever way the corners were listed.
            const QVector3D outward = (a + b + c + d) / 4.0f - centre;
            if (QVector3D::dotProduct(QVector3D::crossProduct(b - a, c - a), outward) >= 0.0f) {
                shapes.flatTriangle(a, b, c, shade());
                shapes.flatTriangle(a, c, d, shade());
            } else {
                shapes.flatTriangle(a, c, b, shade());
                shapes.flatTriangle(a, d, c, shade());
            }
        }
}

namespace {

// Geraniums over a planter's rim: leaves, and blooms standing out of them.
void geraniums(Builder &shapes, const QVector3D &rim, float radius, const QColor &petals)
{
    // A mound of leaves with a ragged edge, heads of blossom of their own size and shade all over it.
    const QColor leaf(0x3e, 0x6a, 0x2c);
    shapes.ball(rim + QVector3D(0, 0.04f, 0), {radius * 0.9f, radius * 0.55f, radius * 0.9f}, leaf, 3, 8);
    Dice dice(static_cast<quint32>(petals.rgb() & 0xffffU));
    constexpr int kLeaves = 16;
    for (int at = 0; at < kLeaves; ++at) {
        const float turn = 2.4f * static_cast<float>(at);
        const QVector3D out(std::cos(turn), 0, std::sin(turn));
        const QVector3D aside(-out.z(), 0, out.x());
        const QVector3D stalk = rim + out * (radius * 0.72f) + QVector3D(0, radius * dice.between(0.0f, 0.4f), 0);
        const QVector3D tip = stalk + out * (radius * 0.42f) + QVector3D(0, radius * dice.between(-0.25f, 0.2f), 0);
        const QVector3D middle = (stalk + tip) / 2.0f + QVector3D(0, radius * 0.08f, 0);
        shapes.quad(stalk, middle + aside * (radius * 0.2f), tip, middle - aside * (radius * 0.2f), at % 2 == 0 ? leaf.lighter(122) : leaf.lighter(106));
    }
    constexpr int kBlooms = 15;
    for (int bloom = 0; bloom < kBlooms; ++bloom) {
        const float share = std::sqrt((static_cast<float>(bloom) + 0.4f) / kBlooms);
        const float turn = static_cast<float>(bloom) * 2.4f;
        const float size = radius * dice.between(0.13f, 0.21f);
        const QVector3D at(std::cos(turn) * share * radius * 0.92f, radius * (0.68f - 0.5f * share * share) + 0.05f, std::sin(turn) * share * radius * 0.92f);
        shapes.ball(rim + at, {size, size * 0.72f, size}, bloom % 3 == 0 ? petals.lighter(124) : bloom % 3 == 1 ? petals : petals.darker(112), 2, 6);
    }
}

// A bike's wheel in the x-y plane: its tyre, a flat ring.
void wheel(Builder &shapes, const QVector3D &hub, float radius)
{
    constexpr int kSides = 12;
    auto rim = [&](int at) {
        const float turn = static_cast<float>(at) * 2.0f * static_cast<float>(M_PI) / kSides;
        return hub + QVector3D(std::cos(turn) * radius, std::sin(turn) * radius, 0);
    };
    constexpr float kTyreShare = 0.88f;
    for (int at = 0; at < kSides; ++at)
        shapes.quad(rim(at), rim(at + 1), hub + (rim(at + 1) - hub) * kTyreShare, hub + (rim(at) - hub) * kTyreShare, QColor(0x24, 0x24, 0x26));
}

void parkedBike(Builder &shapes, const QVector3D &at, const QColor &frame)
{
    const QVector3D rear = at + QVector3D(-0.5f, 0.34f, 0);
    const QVector3D front = at + QVector3D(0.5f, 0.34f, 0);
    const QVector3D cranks = at + QVector3D(-0.08f, 0.28f, 0);
    const QVector3D saddle = at + QVector3D(-0.24f, 0.86f, 0);
    const QVector3D head = at + QVector3D(0.34f, 0.86f, 0);
    wheel(shapes, rear, 0.33f);
    wheel(shapes, front, 0.33f);
    for (const auto &[from, to] : {std::pair(cranks, saddle), std::pair(cranks, head), std::pair(saddle - QVector3D(0, 0.06f, 0), head),
                                   std::pair(rear, cranks), std::pair(rear, saddle), std::pair(head, front)})
        shapes.tube(from, to, 0.02f, 0.018f, frame, 3);
    shapes.box(saddle, {0.26f, 0.05f, 0.12f}, QColor(0x22, 0x22, 0x24));
    shapes.tube(head, head + QVector3D(0.04f, 0.12f, 0), 0.016f, 0.016f, QColor(0x22, 0x22, 0x24), 4);
    shapes.tube(head + QVector3D(0.04f, 0.12f, -0.21f), head + QVector3D(0.04f, 0.12f, 0.21f), 0.02f, 0.02f, QColor(0x22, 0x22, 0x24), 5);
}

// \a paint for what moves with the person dressed in \a top: its alpha tells
// prop.vert whether it is a body shifting its weight or a busy arm, and each
// person's own rhythm.
constexpr int kBody = 200;
constexpr int kArm = 130;
enum class Doing : std::uint8_t { Busy, Still, Walking, Leading };   // leading a dog: one hand holds the lead
// Out walking, a paint's alpha is 8 times the walker and what moves (prop.vert): 1 and 2 the legs, 3 and 4 the arms, 5 the rest.
constexpr int kWalkingBody = 5;
constexpr int kDogLeg = 18;        // and the next one, the other pair
constexpr int kDogTail = 20;       // to 28, by the dog's size
QColor movingWith(const QColor &top, QColor paint, int alpha = kBody)
{
    paint.setAlpha(alpha + (top.red() / 7 + top.blue() / 5) % 5 * 8);
    return paint;
}

// A person's head, facing -z before \a at turns it, its middle \a upM up.
template <typename At, typename Moving>
void personHead(Builder &shapes, const At &at, float upM, float z, const QColor &hair, const QColor &skin, bool longHair, const Moving &moving)
{
    shapes.tube(at(0, upM - 0.23f, z + 0.01f), at(0, upM - 0.1f, z), 0.075f, 0.07f, moving(skin.darker(108)), 6);
    shapes.ball(at(0, upM, z), {0.185f, 0.2f, 0.185f}, moving(skin), 6, 10);
    shapes.dome(at(0, upM + 0.03f, z + 0.02f), {0.212f, 0.2f, 0.212f}, moving(hair), 4, 10);
    shapes.ball(at(0, upM + 0.03f, z + 0.06f), {0.195f, 0.17f, 0.17f}, moving(hair), 5, 9);
    if (longHair)
        shapes.ball(at(0, upM - 0.13f, z + 0.12f), {0.14f, 0.2f, 0.085f}, moving(hair), 5, 8);
    shapes.ball(at(0, upM - 0.02f, z - 0.185f), {0.026f, 0.03f, 0.028f}, moving(skin.darker(106)), 3, 5);
    for (const float side : {-1.0f, 1.0f}) {
        shapes.ball(at(side * 0.185f, upM - 0.01f, z - 0.02f), {0.03f, 0.045f, 0.03f}, moving(skin.darker(104)), 3, 5);
        shapes.ball(at(side * 0.07f, upM + 0.012f, z - 0.15f), {0.036f, 0.046f, 0.034f}, moving(QColor(0xfa, 0xf8, 0xf2)), 3, 6);
        shapes.ball(at(side * 0.07f, upM + 0.008f, z - 0.177f), {0.019f, 0.026f, 0.012f}, moving(QColor(0x22, 0x1e, 0x1c)), 2, 5);
    }
}

// Someone at the market or out walking, facing -z, their hands busy, holding
// something still, or swinging as they go. \a who tells two walkers apart.
void marketGoer(Builder &shapes, const QVector3D &feet, float yaw, const QColor &top, const QColor &legs, const QColor &hair, const QColor &skin, Doing doing = Doing::Busy, int who = 0)
{
    auto at = [&](float x, float y, float z) {
        return feet + QVector3D(x * std::cos(yaw) + z * std::sin(yaw), y, -x * std::sin(yaw) + z * std::cos(yaw));
    };
    const bool walking = doing == Doing::Walking || doing == Doing::Leading;
    auto part = [&](const QColor &colour, int which, int standing) {
        if (!walking)
            return movingWith(top, colour, standing);
        QColor paint = colour;
        paint.setAlpha(8 * who + which);
        return paint;
    };
    auto rest = [&](const QColor &colour) { return part(colour, kWalkingBody, kBody); };
    const QColor shoes(0x3a, 0x30, 0x2a);
    for (const float side : {-1.0f, 1.0f}) {
        const int leg = side < 0.0f ? 1 : 2;
        const float x = side * 0.1f;
        shapes.body({{at(x * 0.95f, 0.08f, 0.015f), 0.056f, 0.06f}, {at(x, 0.27f, 0.02f), 0.068f, 0.078f}, {at(x, 0.42f, 0), 0.07f, 0.076f},
                     {at(x, 0.62f, 0), 0.09f, 0.1f}, {at(x * 0.95f, 0.82f, 0), 0.1f, 0.115f}}, part(legs, leg, kBody), 8, yaw);
        shapes.body({{at(x, 0, -0.045f), 0.062f, 0.13f}, {at(x, 0.05f, -0.04f), 0.064f, 0.13f}, {at(x, 0.1f, 0), 0.05f, 0.075f}}, part(shoes, leg, kBody), 8, yaw);
    }
    shapes.body({{at(0, 0.7f, 0), 0.15f, 0.11f}, {at(0, 0.78f, 0), 0.195f, 0.14f}, {at(0, 0.9f, 0), 0.185f, 0.135f}}, rest(legs), 9, yaw);
    shapes.body({{at(0, 0.8f, 0), 0.212f, 0.155f}, {at(0, 0.98f, 0), 0.188f, 0.138f}, {at(0, 1.15f, 0), 0.215f, 0.15f}, {at(0, 1.26f, 0), 0.2f, 0.13f},
                 {at(0, 1.33f, 0.01f), 0.1f, 0.085f}}, rest(top), 10, yaw);
    const QColor sleeve = top.darker(108);
    for (const float side : {-1.0f, 1.0f}) {
        const bool swinging = doing == Doing::Walking || (doing == Doing::Leading && side < 0.0f);
        const int arm = swinging ? (side < 0.0f ? 3 : 4) : kWalkingBody;
        const int standing = doing == Doing::Busy ? kArm : kBody;
        if (swinging) {
            shapes.body({{at(side * 0.262f, 0.79f, -0.01f), 0.042f, 0.045f}, {at(side * 0.262f, 0.99f, 0.005f), 0.052f, 0.056f}, {at(side * 0.235f, 1.2f, 0), 0.066f, 0.07f},
                         {at(side * 0.2f, 1.29f, 0), 0.05f, 0.055f}}, part(sleeve, arm, standing), 7, yaw);
            shapes.ball(at(side * 0.262f, 0.735f, -0.015f), {0.036f, 0.06f, 0.044f}, part(skin, arm, standing), 4, 6);
            continue;
        }
        shapes.ball(at(side * 0.205f, 1.235f, 0), {0.07f, 0.075f, 0.07f}, rest(sleeve), 4, 7);
        shapes.tube(at(side * 0.215f, 1.23f, 0), at(side * 0.255f, 1.0f, -0.05f), 0.066f, 0.054f, part(sleeve, arm, standing), 7);
        shapes.ball(at(side * 0.255f, 1.0f, -0.05f), {0.054f, 0.054f, 0.054f}, part(sleeve, arm, standing), 4, 6);
        shapes.tube(at(side * 0.255f, 1.0f, -0.05f), at(side * 0.2f, 0.95f, -0.29f), 0.053f, 0.043f, part(sleeve, arm, standing), 7);
        shapes.ball(at(side * 0.195f, 0.945f, -0.335f), {0.046f, 0.046f, 0.055f}, part(skin, arm, standing), 4, 6);
    }
    personHead(shapes, at, 1.5f, 0.0f, hair, skin, walking && who == 0, rest);
}

enum class Holding : std::uint8_t { Nothing, Sandwich, Cup };

// Someone sitting, facing -z, their seat \a seatM up: on the grass their legs lie out before them.
// With a \a who they do something (prop.vert, which knows where they sit): a paint's alpha is 8 times that and what moves.
void sitter(Builder &shapes, const QVector3D &spot, float seatM, float yaw, const QColor &top, const QColor &legs, const QColor &hair, const QColor &skin, int who = -1, Holding holding = Holding::Nothing)
{
    auto at = [&](float x, float y, float z) {
        return spot + QVector3D(x * std::cos(yaw) + z * std::sin(yaw), y, -x * std::sin(yaw) + z * std::cos(yaw));
    };
    auto part = [&](const QColor &colour, int which) {
        if (who < 0)
            return movingWith(top, colour);
        QColor paint = colour;
        paint.setAlpha(8 * who + which);
        return paint;
    };
    constexpr int kTorso = 5, kHead = 6;
    const bool onGrass = seatM < 0.2f;
    for (const float side : {-0.1f, 0.1f}) {
        const QVector3D knee = onGrass ? at(side * 1.4f, 0.3f, -0.42f) : at(side, seatM + 0.08f, -0.45f);
        const QVector3D foot = onGrass ? at(side * 1.2f, 0.05f, -0.8f) : at(side, 0.05f, -0.5f);
        shapes.tube(at(side, seatM + 0.1f, 0), knee, 0.085f, 0.075f, legs, 6);
        shapes.tube(knee, foot, 0.07f, 0.06f, legs, 6);
        shapes.ball(foot + QVector3D(0, 0.01f, 0), {0.07f, 0.055f, 0.07f}, QColor(0x3a, 0x30, 0x28), 3, 6);
    }
    shapes.body({{at(0, seatM, 0), 0.19f, 0.16f}, {at(0, seatM + 0.12f, 0.01f), 0.2f, 0.155f}, {at(0, seatM + 0.3f, 0.03f), 0.185f, 0.138f}, {at(0, seatM + 0.45f, 0.04f), 0.21f, 0.148f},
                 {at(0, seatM + 0.56f, 0.05f), 0.195f, 0.13f}, {at(0, seatM + 0.63f, 0.05f), 0.1f, 0.085f}}, part(top, kTorso), 10, yaw);
    const QColor cloth = top.darker(108);
    for (const float side : {-1.0f, 1.0f}) {
        const QVector3D shoulder = at(side * 0.205f, seatM + 0.53f, 0.05f), elbow = at(side * 0.25f, seatM + 0.3f, -0.04f), hand = at(side * 0.15f, seatM + 0.2f, -0.27f);
        const int upper = side > 0.0f ? 1 : 3;   // and the next one its forearm
        shapes.ball(shoulder, {0.07f, 0.075f, 0.07f}, part(cloth, kTorso), 4, 7);
        shapes.tube(shoulder, elbow, 0.066f, 0.054f, part(cloth, upper), 7);
        shapes.ball(elbow, {0.054f, 0.054f, 0.054f}, part(cloth, upper), 4, 6);
        shapes.tube(elbow, hand, 0.053f, 0.043f, part(cloth, upper + 1), 7);
        shapes.ball(hand, {0.05f, 0.046f, 0.055f}, part(skin, upper + 1), 4, 6);
    }
    personHead(shapes, at, seatM + 0.8f, 0.04f, hair, skin, who == 1, [&](const QColor &colour) { return part(colour, kHead); });
    if (holding == Holding::Nothing)
        return;
    // In the right hand a sandwich, or a cup.
    const QVector3D held = at(0.135f, seatM + 0.215f, -0.325f);
    if (holding == Holding::Sandwich) {
        shapes.box(held + QVector3D(0, -0.03f, 0), {0.13f, 0.03f, 0.1f}, part(QColor(0xe8, 0xc0, 0x82), 2), yaw);
        shapes.box(held, {0.135f, 0.014f, 0.105f}, part(QColor(0x6c, 0xa8, 0x3c), 2), yaw);
        shapes.box(held + QVector3D(0, 0.014f, 0), {0.13f, 0.034f, 0.1f}, part(QColor(0xdc, 0xac, 0x66), 2), yaw);
    } else {
        shapes.tube(held - QVector3D(0, 0.045f, 0), held + QVector3D(0, 0.07f, 0), 0.035f, 0.044f, part(QColor(0xf4, 0x7c, 0x4c), 2), 8);
    }
}

// Someone on a stand across the water, facing -z: the sitter in a few plain shapes.
void spectator(Builder &shapes, const QVector3D &spot, const QColor &top, const QColor &legs, const QColor &hair, const QColor &skin)
{
    shapes.box(spot + QVector3D(0, 0.45f, -0.2f), {0.34f, 0.15f, 0.5f}, legs);
    shapes.box(spot + QVector3D(0, 0.05f, -0.45f), {0.32f, 0.45f, 0.13f}, legs);
    shapes.tube(spot + QVector3D(0, 0.5f, 0.02f), spot + QVector3D(0, 1.08f, 0.05f), 0.25f, 0.2f, movingWith(top, top), 5);
    shapes.box(spot + QVector3D(0, 0.66f, -0.2f), {0.42f, 0.11f, 0.26f}, movingWith(top, top.darker(108)));
    shapes.ball(spot + QVector3D(0, 1.25f, 0.04f), {0.19f, 0.2f, 0.19f}, movingWith(top, skin), 3, 6);
    shapes.dome(spot + QVector3D(0, 1.28f, 0.07f), {0.22f, 0.2f, 0.22f}, movingWith(top, hair), 2, 6);
    for (const float side : {-0.075f, 0.075f})
        shapes.box(spot + QVector3D(side, 1.23f, -0.15f), {0.05f, 0.07f, 0.03f}, movingWith(top, QColor(0x22, 0x1e, 0x1c)));
}

// A round sunshade of \a a and \a b by turns, its top at \a top.
void sunshade(Builder &shapes, const QVector3D &top, float reach, const QColor &a, const QColor &b)
{
    constexpr int kWedges = 10;
    for (int wedge = 0; wedge < kWedges; ++wedge) {
        const float from = 2.0f * static_cast<float>(M_PI) * static_cast<float>(wedge) / kWedges;
        const float to = 2.0f * static_cast<float>(M_PI) * static_cast<float>(wedge + 1) / kWedges;
        shapes.leaf(top, top + QVector3D(std::cos(from) * reach, -0.4f, std::sin(from) * reach),
                    top + QVector3D(std::cos(to) * reach, -0.4f, std::sin(to) * reach), top, wedge % 2 == 0 ? a : b);
    }
}

// A dog standing, its nose towards -z.
void dog(Builder &shapes, const QVector3D &at, float size, const QColor &coat)
{
    auto spot = [&](float x, float y, float z) { return at + QVector3D(x, y, z) * size; };
    for (const float x : {-0.09f, 0.09f})
        for (const float z : {-0.24f, 0.24f}) {
            QColor leg = coat.darker(110);
            leg.setAlpha(x * z < 0.0f ? kDogLeg : kDogLeg + 1);
            shapes.tube(spot(x, 0, z), spot(x, 0.38f, z), 0.04f * size, 0.05f * size, leg, 5);
        }
    shapes.tube(spot(0, 0.44f, 0.3f), spot(0, 0.47f, -0.28f), 0.13f * size, 0.16f * size, coat, 8);
    shapes.ball(spot(0, 0.68f, -0.4f), QVector3D(0.12f, 0.12f, 0.13f) * size, coat.lighter(106), 4, 8);
    shapes.tube(spot(0, 0.5f, -0.28f), spot(0, 0.66f, -0.38f), 0.1f * size, 0.09f * size, coat, 6);
    shapes.ball(spot(0, 0.64f, -0.53f), QVector3D(0.06f, 0.055f, 0.09f) * size, coat.lighter(114), 3, 7);
    shapes.ball(spot(0, 0.665f, -0.62f), QVector3D(0.025f, 0.02f, 0.02f) * size, QColor(0x1c, 0x18, 0x16), 3, 5);
    for (const float x : {-0.06f, 0.06f}) {
        shapes.ball(spot(x * 1.6f, 0.7f, -0.36f), QVector3D(0.035f, 0.09f, 0.05f) * size, coat.darker(125), 3, 6);
        shapes.ball(spot(x, 0.71f, -0.51f), QVector3D(0.018f, 0.02f, 0.014f) * size, QColor(0x1c, 0x18, 0x16), 3, 5);
    }
    QColor tail = coat;
    tail.setAlpha(kDogTail + static_cast<int>(std::lround((size - 0.6f) * 20.0f)));
    shapes.tube(spot(0, 0.5f, 0.3f), spot(0, 0.74f, 0.44f), 0.035f * size, 0.02f * size, tail, 5);
}

/// A 4 m length of a vine row along x: a post, two wires, gnarled trunks with
/// their canes fanned out along the wires, leaves, and the grapes hanging
/// below. No two plants alike: 11 in full leaf, 75 with a young vine by its
/// stake in a gap, 76 heavy with grapes and turning, 77 plainer, for the rows
/// far from the road.
void vineRow(Builder &shapes, int kind)
{
    struct Plant { float x, tallM, wideM; int leaves, bunches; };
    static const QVector<Plant> kFull{{-1.32f, 1.36f, 0.68f, 20, 3}, {0.02f, 1.24f, 0.6f, 16, 2}, {1.36f, 1.44f, 0.66f, 20, 3}};
    static const QVector<Plant> kGap{{-1.38f, 1.28f, 0.56f, 16, 2}, {0.3f, 0.72f, 0.16f, 5, 0}, {1.42f, 1.18f, 0.58f, 15, 2}};
    static const QVector<Plant> kHeavy{{-1.28f, 1.46f, 0.72f, 21, 5}, {0.1f, 1.38f, 0.66f, 18, 4}, {1.38f, 1.26f, 0.6f, 16, 4}};
    static const QVector<Plant> kFar{{-1.3f, 1.34f, 0.68f, 7, 0}, {0.04f, 1.22f, 0.62f, 6, 0}, {1.36f, 1.42f, 0.66f, 7, 0}};
    const bool far = kind == 77;
    const bool heavy = kind == 76;
    const QVector<Plant> &plants = kind == 75 ? kGap : heavy ? kHeavy : far ? kFar : kFull;
    const QColor post(0x9a, 0x80, 0x60);
    const QColor wire(0x9c, 0x9c, 0x98);
    const QColor trunk(0x5a, 0x46, 0x34);
    const QColor cane(0x86, 0x5e, 0x3a);
    const QColor shade(0x3c, 0x5c, 0x26);
    const std::array<QColor, 5> leaves{QColor(0x5f, 0x8a, 0x2e), QColor(0x74, 0x9e, 0x38), QColor(0x4e, 0x78, 0x2a), QColor(0x8c, 0xac, 0x44),
                                       heavy ? QColor(0xb4, 0x9c, 0x40) : QColor(0x68, 0x94, 0x32)};
    const std::array<QColor, 2> grapes{QColor(0x4c, 0x2a, 0x62), QColor(0x64, 0x38, 0x7c)};
    Dice dice(static_cast<quint32>(kind) * 7U);
    const float leanM = kind == 75 ? 0.07f : 0.0f;
    shapes.tube({-2.0f, 0, 0}, {-2.0f + leanM, 1.72f, 0}, 0.05f, 0.045f, post, 4);
    if (!far)
        for (const float heightM : {0.72f, 1.46f})
            shapes.box({0, heightM, 0}, {4.0f, 0.02f, 0.02f}, wire);
    for (const Plant &plant : plants) {
        const bool young = plant.tallM < 0.9f;
        const float headM = young ? 0.5f : dice.between(0.62f, 0.74f);
        const float bendM = dice.between(-0.13f, 0.13f);
        const QVector3D head(plant.x, headM, 0);
        if (young || far) {
            shapes.tube({plant.x, 0, 0}, head, young ? 0.02f : 0.055f, young ? 0.015f : 0.04f, trunk, 4);
        } else {
            const QVector3D knee(plant.x + bendM, headM * 0.5f, dice.between(-0.05f, 0.05f));
            shapes.tube({plant.x - 0.5f * bendM, 0, 0}, knee, 0.07f, 0.05f, trunk, 4);
            shapes.tube(knee, head, 0.05f, 0.055f, trunk, 4);
            for (const float fan : {-0.9f, -0.3f, 0.35f, 0.85f}) {
                const QVector3D end(plant.x + fan * plant.wideM, plant.tallM + 0.14f * dice.next(), dice.between(-0.08f, 0.08f));
                const QVector3D thick(0.016f, 0, 0);
                shapes.leaf(head - thick, head + thick, end + thick * 0.6f, end - thick * 0.6f, cane);
            }
        }
        // The shadow between the leaves, narrower than they reach.
        if (!young)
            shapes.ball({plant.x, 0.45f * headM + 0.55f * plant.tallM, 0}, {0.92f * plant.wideM, 0.42f * (plant.tallM - headM), 0.1f}, shade, far ? 2 : 3, 6);
        for (int leaf = 0; leaf < plant.leaves; ++leaf) {
            const float side = leaf % 2 == 0 ? 1.0f : -1.0f;
            const bool shoot = leaf % 7 == 0;
            // Fewer and lower towards the plant's ends: a crown of leaves, not a hedge.
            const float along = -1.0f + 2.0f * (static_cast<float>(leaf) + dice.next()) / static_cast<float>(plant.leaves);
            const float topM = plant.tallM - 0.28f * along * along * (plant.tallM - headM);
            const float heightM = shoot ? topM + dice.between(0.08f, 0.22f) : dice.between(headM + 0.08f, topM);
            const QVector3D at(plant.x + along * plant.wideM, heightM, side * (shoot ? 0.03f : dice.between(0.09f, 0.24f)));
            // Hanging from its stalk, the tip out and down; on a shoot, up.
            const QVector3D points = QVector3D(dice.between(-0.6f, 0.6f), shoot ? 0.9f : dice.between(-1.0f, -0.35f), side * dice.between(0.15f, 0.6f)).normalized();
            const QVector3D aside = QVector3D::crossProduct(points, QVector3D(0, 0.35f, side)).normalized();
            const float lengthM = (far ? 1.55f : young ? 0.7f : 1.0f) * dice.between(0.27f, 0.36f);
            const QVector3D stalk = at - points * (0.3f * lengthM);
            const QVector3D tip = at + points * (0.7f * lengthM);
            const QVector3D lobe = aside * (0.46f * lengthM);
            const QColor &green = leaves.at(static_cast<std::size_t>(dice.next() * 4.99f));
            // Only a shoot shows its back: the row hides the others'.
            if (shoot)
                shapes.leaf(stalk, at + lobe, tip, at - lobe, green);
            else
                shapes.quad(stalk, at + lobe, tip, at - lobe, green);
        }
        for (int bunch = 0; bunch < plant.bunches; ++bunch) {
            const float side = bunch % 2 == 0 ? 1.0f : -1.0f;
            const float along = -0.75f + 1.5f * (static_cast<float>(bunch) + dice.next()) / static_cast<float>(plant.bunches);
            const float longM = dice.between(0.19f, heavy ? 0.32f : 0.27f);
            const QVector3D top(plant.x + along * plant.wideM, headM + dice.between(0.08f, 0.2f), side * 0.13f);
            shapes.tube(top - QVector3D(0, longM, 0), top, 0.022f, 0.08f, grapes.at(static_cast<std::size_t>(bunch % 2)), 4);
        }
    }
}

// What stands about a village. Each runs along x, its front to -z (the road).
void villageProp(Builder &shapes, int kind)
{
    const QColor wood(0x8e, 0x62, 0x3c);
    const QColor darkWood(0x62, 0x44, 0x2c);
    const QColor stone(0x9a, 0x96, 0x8c);
    switch (kind) {
    case 16:   // a bench of two planks on stone feet
        for (const float side : {-0.65f, 0.65f}) {
            shapes.box({side, 0, 0}, {0.16f, 0.42f, 0.42f}, stone);
            shapes.box({side, 0.42f, 0.2f}, {0.08f, 0.5f, 0.06f}, darkWood);
        }
        shapes.box({0, 0.42f, -0.12f}, {1.75f, 0.06f, 0.19f}, wood);
        shapes.box({0, 0.42f, 0.1f}, {1.75f, 0.06f, 0.19f}, wood);
        shapes.box({0, 0.6f, 0.17f}, {1.75f, 0.13f, 0.04f}, wood);
        shapes.box({0, 0.79f, 0.17f}, {1.75f, 0.13f, 0.04f}, wood);
        break;
    case 17:   // half a wine barrel of geraniums
        shapes.tube({0, 0, 0}, {0, 0.5f, 0}, 0.32f, 0.38f, wood, 12);
        shapes.tube({0, 0.1f, 0}, {0, 0.15f, 0}, 0.35f, 0.355f, QColor(0x3c, 0x3c, 0x3e), 12);
        shapes.tube({0, 0.36f, 0}, {0, 0.41f, 0}, 0.38f, 0.385f, QColor(0x3c, 0x3c, 0x3e), 12);
        geraniums(shapes, {0, 0.5f, 0}, 0.4f, QColor(0xdc, 0x2c, 0x38));
        break;
    case 18: {   // a spring's trough, its post and spout, geraniums on the post
        const QColor water(0x6c, 0xa6, 0xb8);
        shapes.box({0, 0, 0}, {2.0f, 0.5f, 0.75f}, stone);
        shapes.box({0, 0.5f, -0.32f}, {2.0f, 0.1f, 0.12f}, stone.lighter(108));
        shapes.box({0, 0.5f, 0.32f}, {2.0f, 0.1f, 0.12f}, stone.lighter(108));
        for (const float end : {-0.94f, 0.94f})
            shapes.box({end, 0.5f, 0}, {0.12f, 0.1f, 0.52f}, stone.lighter(108));
        shapes.box({0, 0.5f, 0}, {1.76f, 0.04f, 0.52f}, water);
        shapes.box({0, 0, 0.52f}, {0.34f, 1.35f, 0.3f}, stone.darker(108));
        shapes.pyramid({0, 1.35f, 0.52f}, 0.42f, 0.38f, 0.14f, stone);
        shapes.tube({0, 0.98f, 0.38f}, {0, 0.94f, 0.1f}, 0.03f, 0.03f, QColor(0x3c, 0x3c, 0x3e), 6);
        shapes.tube({0, 0.94f, 0.1f}, {0, 0.54f, 0.06f}, 0.022f, 0.03f, QColor(0xbc, 0xdc, 0xe6), 5);
        geraniums(shapes, {0.72f, 0.6f, 0.36f}, 0.24f, QColor(0xdc, 0x4c, 0x86));
        geraniums(shapes, {-0.72f, 0.6f, 0.36f}, 0.24f, QColor(0xdc, 0x2c, 0x38));
        break;
    }
    case 19: {   // split logs stacked under a little lean-to roof
        const std::array<QColor, 3> ends{QColor(0xcc, 0xa4, 0x70), QColor(0xb8, 0x8c, 0x5a), QColor(0xd8, 0xb6, 0x84)};
        constexpr int kAcross = 9;
        constexpr int kRows = 6;
        constexpr float kLogM = 0.2f;
        for (int row = 0; row < kRows; ++row)
            for (int log = 0; log < kAcross - row % 2; ++log) {
                const float x = (static_cast<float>(log) - (kAcross - 1 - row % 2) / 2.0f) * kLogM;
                const float y = 0.12f + static_cast<float>(row) * 0.175f;
                const QVector3D front(x, y, -0.28f + 0.02f * static_cast<float>((log * 7 + row * 3) % 4));
                // Its cut end, a hexagon; the stack behind is one dark block.
                const QColor &cut = ends.at(static_cast<std::size_t>((log * 5 + row * 7) % 3));
                const float radius = 0.066f + 0.011f * static_cast<float>((log * 5 + row * 3 + log * row) % 4);
                auto rim = [&](int at) {
                    const float turn = static_cast<float>(at) * static_cast<float>(M_PI) / 3.0f + static_cast<float>(log);
                    return front + QVector3D(std::cos(turn) * radius, std::sin(turn) * radius, 0);
                };
                shapes.quad(rim(3), rim(2), rim(1), rim(0), cut);
                shapes.quad(rim(0), rim(5), rim(4), rim(3), cut);
            }
        shapes.box({0, 0, 0.06f}, {1.92f, 1.13f, 0.5f}, QColor(0x54, 0x40, 0x2e));
        for (const float side : {-1.02f, 1.02f})
            shapes.box({side, 0, 0}, {0.08f, 1.3f, 0.6f}, darkWood);
        shapes.quad({-1.18f, 1.24f, -0.5f}, {1.18f, 1.24f, -0.5f}, {1.18f, 1.52f, 0.4f}, {-1.18f, 1.52f, 0.4f}, darkWood.lighter(120));
        shapes.box({0, 1.18f, -0.48f}, {2.36f, 0.08f, 0.05f}, darkWood);
        break;
    }
    case 20:
    case 21: {   // a market stall: a striped awning, crates of fruit or cheese and sausage
        const QColor stripe = kind == 20 ? QColor(0xc8, 0x36, 0x30) : QColor(0x34, 0x7a, 0x50);
        const QColor cream(0xf4, 0xee, 0xe0);
        for (const float x : {-1.3f, 1.3f}) {
            shapes.tube({x, 0, -0.75f}, {x, 2.15f, -0.75f}, 0.035f, 0.035f, darkWood, 6);
            shapes.tube({x, 0, 0.75f}, {x, 2.55f, 0.75f}, 0.035f, 0.035f, darkWood, 6);
        }
        constexpr int kStripes = 10;
        for (int at = 0; at < kStripes; ++at) {
            const float from = -1.5f + 0.3f * static_cast<float>(at);
            const float to = from + 0.3f;
            const QColor &cloth = at % 2 == 0 ? stripe : cream;
            shapes.quad({from, 2.12f, -1.05f}, {to, 2.12f, -1.05f}, {to, 2.6f, 0.8f}, {from, 2.6f, 0.8f}, cloth);
            shapes.quad({from, 1.9f, -1.06f}, {to, 1.9f, -1.06f}, {to, 2.12f, -1.05f}, {from, 2.12f, -1.05f}, cloth.darker(108));
        }
        shapes.box({0, 0, 0}, {2.6f, 0.78f, 0.95f}, cream.darker(112));
        shapes.box({0, 0.78f, 0}, {2.75f, 0.06f, 1.1f}, wood);
        const std::array<QColor, 4> goods = kind == 20
            ? std::array<QColor, 4>{QColor(0xd8, 0x3a, 0x2c), QColor(0xf0, 0xa0, 0x2c), QColor(0x7c, 0xa8, 0x3a), QColor(0x7a, 0x3c, 0x72)}
            : std::array<QColor, 4>{QColor(0xf0, 0xcc, 0x6c), QColor(0x9c, 0x4a, 0x38), QColor(0xe8, 0xdc, 0xb4), QColor(0xc8, 0x8c, 0x40)};
        for (std::size_t crate = 0; crate < goods.size(); ++crate) {
            const float x = -0.96f + 0.64f * static_cast<float>(crate);
            shapes.box({x, 0.84f, -0.12f}, {0.56f, 0.14f, 0.62f}, wood.lighter(116));
            for (int piece = 0; piece < 6; ++piece)
                shapes.ball({x - 0.17f + 0.17f * static_cast<float>(piece % 3), 1.0f, piece < 3 ? -0.26f : 0.01f},
                            {0.1f, 0.09f, 0.12f}, piece % 2 == 0 ? goods.at(crate) : goods.at(crate).lighter(112), 2, 5);
        }
        // Its keeper behind; the shoppers are props of their own, so no two stalls are as busy.
        const bool fruit = kind == 20;
        marketGoer(shapes, {0.2f, 0, 0.78f}, 0.0f, fruit ? QColor(0x3f, 0x74, 0x9c) : QColor(0xe8, 0xe4, 0xdc), QColor(0x3a, 0x3c, 0x44),
                   fruit ? QColor(0x5c, 0x3c, 0x26) : QColor(0xb8, 0xb4, 0xac), QColor(0xe2, 0xb0, 0x8c));
        break;
    }
    case 33: {   // two scooters parked nose to the road
        const QColor dark(0x24, 0x24, 0x26);
        const QColor chrome(0xc4, 0xc8, 0xcc);
        for (const float x : {-0.55f, 0.55f}) {
            const QColor paint = x < 0 ? QColor(0x7c, 0xc0, 0xb4) : QColor(0xc8, 0x38, 0x30);
            for (const float z : {-0.62f, 0.52f}) {   // nose to the road
                shapes.tube({x - 0.05f, 0.23f, z}, {x + 0.05f, 0.23f, z}, 0.23f, 0.23f, dark, 10);
                shapes.tube({x - 0.06f, 0.23f, z}, {x + 0.06f, 0.23f, z}, 0.12f, 0.12f, chrome, 8);
            }
            shapes.box({x, 0.24f, -0.1f}, {0.3f, 0.07f, 0.55f}, paint.darker(110));            // the footboard
            shapes.quad({x - 0.2f, 0.28f, -0.36f}, {x + 0.2f, 0.28f, -0.36f}, {x + 0.14f, 0.9f, -0.5f}, {x - 0.14f, 0.9f, -0.5f}, paint);
            shapes.quad({x + 0.2f, 0.28f, -0.34f}, {x - 0.2f, 0.28f, -0.34f}, {x - 0.14f, 0.9f, -0.48f}, {x + 0.14f, 0.9f, -0.48f}, paint.darker(115));
            shapes.ball({x, 0.42f, -0.62f}, {0.09f, 0.14f, 0.26f}, paint, 4, 8);                 // the front mudguard
            shapes.ball({x, 0.48f, 0.45f}, {0.23f, 0.24f, 0.44f}, paint, 5, 10);                // the round tail
            shapes.box({x, 0.72f, 0.3f}, {0.27f, 0.1f, 0.66f}, QColor(0x5c, 0x3a, 0x26));       // the saddle
            shapes.tube({x, 0.85f, -0.48f}, {x, 1.02f, -0.46f}, 0.04f, 0.04f, dark, 5);
            shapes.tube({x - 0.3f, 1.03f, -0.42f}, {x + 0.3f, 1.03f, -0.42f}, 0.026f, 0.026f, dark, 5);
            shapes.ball({x, 1.02f, -0.52f}, {0.085f, 0.085f, 0.07f}, QColor(0xf6, 0xf0, 0xd8), 4, 8);
        }
        break;
    }
    case 34: {   // a lemon tree in a terracotta pot
        const QColor clay(0xc0, 0x6a, 0x40);
        shapes.tube({0, 0, 0}, {0, 0.52f, 0}, 0.24f, 0.34f, clay, 10);
        shapes.tube({0, 0.5f, 0}, {0, 0.6f, 0}, 0.38f, 0.38f, clay.lighter(110), 10);
        shapes.tube({0, 0.58f, 0}, {0, 1.25f, 0}, 0.05f, 0.04f, QColor(0x6e, 0x52, 0x38), 6);
        const QColor leaf(0x3e, 0x7c, 0x34);
        shapes.ball({0, 1.62f, 0}, {0.52f, 0.5f, 0.52f}, leaf, 5, 9);
        shapes.ball({0.24f, 1.4f, -0.14f}, {0.32f, 0.28f, 0.32f}, leaf.lighter(110), 4, 8);
        for (int lemon = 0; lemon < 11; ++lemon) {
            const float turn = 2.39996f * static_cast<float>(lemon);
            const float up = -0.5f + 0.1f * static_cast<float>(lemon);
            const float round = std::sqrt(1.0f - up * up);
            shapes.ball(QVector3D(0, 1.62f, 0) + QVector3D(std::cos(turn) * round * 0.52f, up * 0.5f, std::sin(turn) * round * 0.52f),
                        {0.06f, 0.075f, 0.06f}, QColor(0xf6, 0xd4, 0x32), 3, 6);
        }
        break;
    }
    case 35: {   // an ice cream cart under its sunshade, someone deciding
        const QColor cream(0xf8, 0xf0, 0xe0);
        const QColor pink(0xec, 0x8c, 0x9c);
        const QColor mint(0x8c, 0xcc, 0xb4);
        shapes.box({0, 0.34f, 0}, {1.7f, 0.62f, 0.8f}, cream);
        shapes.box({0, 0.5f, -0.405f}, {1.7f, 0.16f, 0.02f}, pink);
        shapes.box({0, 0.96f, 0}, {1.8f, 0.05f, 0.9f}, QColor(0xc8, 0xcc, 0xd0));
        for (const float x : {-0.55f, 0.55f})
            for (const float z : {-0.43f, 0.43f})
                shapes.tube({x, 0.34f, z - 0.03f}, {x, 0.34f, z + 0.03f}, 0.34f, 0.34f, QColor(0x3a, 0x3a, 0x3c), 12);
        const std::array<QColor, 5> tubs{QColor(0xf4, 0xe0, 0xa0), pink, QColor(0x74, 0x48, 0x30), mint, QColor(0xf0, 0x9c, 0x44)};
        for (std::size_t tub = 0; tub < tubs.size(); ++tub)
            shapes.dome({-0.64f + 0.32f * static_cast<float>(tub), 1.0f, -0.08f}, {0.14f, 0.12f, 0.2f}, tubs.at(tub), 3, 8);
        shapes.tube({0, 1.0f, 0.3f}, {0, 2.5f, 0.3f}, 0.03f, 0.03f, cream.darker(125), 6);
        constexpr int kWedges = 10;
        for (int wedge = 0; wedge < kWedges; ++wedge) {
            const float a = 2.0f * static_cast<float>(M_PI) * static_cast<float>(wedge) / kWedges;
            const float b = 2.0f * static_cast<float>(M_PI) * static_cast<float>(wedge + 1) / kWedges;
            const QVector3D top(0, 2.62f, 0.1f);
            const QVector3D rimA(std::cos(a) * 1.3f, 2.2f, 0.1f + std::sin(a) * 1.3f);
            const QVector3D rimB(std::cos(b) * 1.3f, 2.2f, 0.1f + std::sin(b) * 1.3f);
            shapes.leaf(top, rimA, rimB, top, wedge % 2 == 0 ? pink : cream);
        }
        marketGoer(shapes, {0.25f, 0, 0.75f}, 0.0f, cream, QColor(0x3c, 0x46, 0x5c), QColor(0x2c, 0x22, 0x1e), QColor(0xe2, 0xb0, 0x8c));
        marketGoer(shapes, {-0.45f, 0, -0.95f}, static_cast<float>(M_PI) - 0.3f, QColor(0x3f, 0x8c, 0xa4), QColor(0xd8, 0xc8, 0xa0),
                   QColor(0x5c, 0x3c, 0x26), QColor(0xb8, 0x80, 0x58));
        break;
    }
    case 37: {   // bougainvillea on a wall behind it (+z): up between two windows, then wide over them, its sprays hanging
        const QColor bark(0x7a, 0x62, 0x4a);
        const std::array<QColor, 2> leaves{QColor(0x4a, 0x8a, 0x38), QColor(0x62, 0xa0, 0x46)};
        const std::array<QColor, 4> petals{QColor(0xe0, 0x34, 0x8c), QColor(0xf2, 0x5c, 0xa4), QColor(0xc8, 0x2a, 0x88), QColor(0xf8, 0x86, 0xb8)};
        Dice dice(37);
        // A flower: three papery petals, each leaning its own way.
        auto flower = [&](const QVector3D &at, float size) {
            const QColor petal = petals.at(static_cast<std::size_t>(dice.between(0.0f, 3.99f)));
            const float turn = dice.between(0.0f, 2.1f);
            for (int side = 0; side < 3; ++side) {
                const float angle = turn + 2.0944f * static_cast<float>(side);
                const QVector3D out(std::cos(angle), std::sin(angle), 0);
                const QVector3D aside(-out.y(), out.x(), 0);
                shapes.quad(at, at + (out * 0.55f - aside * 0.42f) * size - QVector3D(0, 0, 0.05f), at + out * size - QVector3D(0, 0, 0.02f),
                            at + (out * 0.55f + aside * 0.42f) * size - QVector3D(0, 0, 0.05f), petal.darker(100 + 6 * side));
            }
        };
        auto clump = [&](const QVector3D &at, float wide, float high, int flowers) {
            shapes.ball(at, {wide, high, 0.15f}, leaves.at(static_cast<std::size_t>(dice.between(0.0f, 1.99f))), 4, 7);
            for (int one = 0; one < flowers; ++one) {
                const float angle = 2.39996f * static_cast<float>(one) + dice.between(-0.3f, 0.3f);
                const float far = std::sqrt((static_cast<float>(one) + 0.5f) / static_cast<float>(flowers)) * 1.12f;
                const float bulge = 0.16f * std::sqrt(std::max(0.0f, 1.0f - far * far));
                flower(at + QVector3D(std::cos(angle) * far * wide, std::sin(angle) * far * high, -0.03f - bulge), dice.between(0.12f, 0.19f));
            }
        };
        shapes.tube({0.12f, 0, 0}, {-0.06f, 0.9f, 0.02f}, 0.07f, 0.05f, bark, 6);
        shapes.tube({-0.06f, 0.9f, 0.02f}, {0.08f, 1.9f, 0.02f}, 0.05f, 0.04f, bark, 6);
        shapes.tube({-0.16f, 0, 0.02f}, {0.1f, 1.1f, -0.02f}, 0.045f, 0.03f, bark.darker(115), 5);
        shapes.tube({0.1f, 1.1f, -0.02f}, {-0.1f, 2.1f, 0}, 0.03f, 0.03f, bark.darker(115), 5);
        shapes.tube({0.08f, 1.9f, 0.02f}, {-1.2f, 3.0f, 0.02f}, 0.04f, 0.02f, bark, 5);
        shapes.tube({0.0f, 2.0f, 0.02f}, {1.4f, 3.1f, 0.02f}, 0.04f, 0.02f, bark, 5);
        clump({0.05f, 0.75f, 0}, 0.3f, 0.32f, 5);
        clump({0.22f, 1.3f, 0}, 0.36f, 0.4f, 9);
        clump({-0.12f, 1.8f, 0}, 0.42f, 0.42f, 11);
        clump({0.2f, 2.35f, 0}, 0.52f, 0.42f, 14);
        clump({-0.45f, 2.75f, 0}, 0.55f, 0.42f, 15);
        clump({-1.05f, 3.1f, 0}, 0.5f, 0.32f, 13);
        clump({0.85f, 2.9f, 0}, 0.58f, 0.42f, 15);
        clump({1.5f, 3.2f, 0}, 0.5f, 0.32f, 12);
        clump({2.1f, 3.35f, 0}, 0.36f, 0.22f, 8);
        clump({0.2f, 3.2f, 0}, 0.62f, 0.4f, 15);
        clump({0.8f, 3.5f, 0}, 0.4f, 0.22f, 7);
        // The long shoots, arching out and down.
        constexpr int kSteps = 5;
        const std::array<std::array<QVector3D, 2>, 6> sprays{{{{{-1.4f, 3.15f, -0.05f}, {-0.65f, -0.75f, -0.2f}}},
                                                              {{{-0.85f, 2.7f, -0.08f}, {-0.3f, -0.8f, -0.22f}}},
                                                              {{{2.2f, 3.35f, -0.05f}, {0.45f, -0.85f, -0.2f}}},
                                                              {{{1.1f, 2.7f, -0.08f}, {0.25f, -0.65f, -0.22f}}},
                                                              {{{1.5f, 3.0f, -0.08f}, {0.3f, -0.7f, -0.22f}}},
                                                              {{{0.9f, 3.6f, -0.02f}, {0.7f, 0.12f, -0.18f}}}}};
        for (const auto &[from, reach] : sprays) {
            QVector3D before = from;
            for (int step = 1; step <= kSteps; ++step) {
                const float share = static_cast<float>(step) / kSteps;
                const QVector3D here = from + QVector3D(reach.x() * std::sqrt(share), reach.y() * share * share + 0.25f * share * (1.0f - share), reach.z() * share);
                shapes.tube(before, here, 0.014f, 0.012f, leaves.at(0), 3);
                flower(here + QVector3D(0.05f, 0.03f, -0.03f), 0.17f - 0.05f * share);
                flower(here + QVector3D(-0.06f, -0.04f, -0.03f), 0.16f - 0.05f * share);
                before = here;
            }
        }
        for (int fallen = 0; fallen < 7; ++fallen) {
            const QVector3D at(dice.between(-0.9f, 0.9f), 0.03f, dice.between(-0.7f, -0.05f));
            const float size = dice.between(0.05f, 0.08f);
            shapes.quad(at, at + QVector3D(size, 0, size), at + QVector3D(0, 0, 2.0f * size), at + QVector3D(-size, 0, size), petals.at(static_cast<std::size_t>(fallen) % petals.size()));
        }
        break;
    }
    case 41: {   // three metres of lavender in flower: a low grey-green row, flower spikes fanning out of it
        const QColor leaf(0x7f, 0x90, 0x6c);
        const std::array<QColor, 4> flowers{QColor(0x7a, 0x58, 0xb8), QColor(0x92, 0x72, 0xd0), QColor(0x6a, 0x4a, 0xa4), QColor(0xa6, 0x8a, 0xdc)};
        shapes.tube({-1.5f, -0.12f, 0}, {1.5f, -0.12f, 0}, 0.27f, 0.27f, leaf, 6);
        Dice dice(41);
        constexpr int kBushes = 5;
        constexpr int kSpikes = 12;
        for (int bush = 0; bush < kBushes; ++bush) {
            const QVector3D root(-1.2f + 0.6f * static_cast<float>(bush), 0.12f, dice.between(-0.04f, 0.04f));
            const float size = dice.between(0.88f, 1.1f);
            for (int spike = 0; spike < kSpikes; ++spike) {
                const float round = 2.0f * static_cast<float>(M_PI) * (static_cast<float>(spike) + dice.between(-0.3f, 0.3f)) / kSpikes;
                const float lean = spike % 3 == 0 ? dice.between(0.05f, 0.25f) : dice.between(0.5f, 0.95f);
                const QVector3D out(std::cos(round), 0, std::sin(round));
                const QVector3D along = (out * lean + QVector3D(0, 1, 0)).normalized();
                const QVector3D aside = QVector3D(-out.z(), 0, out.x()) * 0.05f;
                const QVector3D foot = root + out * 0.08f + along * (0.12f * size);
                const QVector3D tip = root + out * 0.08f + along * (dice.between(0.52f, 0.66f) * size);
                const QVector3D widest = foot + (tip - foot) * 0.55f;
                // Only the side facing out: the row hides the other.
                shapes.quad(foot, widest - aside, tip, widest + aside, flowers.at(static_cast<std::size_t>(bush + spike) % flowers.size()));
            }
        }
        break;
    }
    case 42:
    case 43: {   // a camper van; the blue one's awning is out towards the road over a table
        const QColor white(0xf2, 0xf0, 0xea);
        const QColor band = kind == 42 ? QColor(0x3c, 0x84, 0xa8) : QColor(0xd8, 0x7c, 0x34);
        const QColor glass(0x3c, 0x4a, 0x58);
        shapes.box({-0.4f, 0.4f, 0.4f}, {4.6f, 2.15f, 2.0f}, white);
        shapes.box({-0.4f, 1.05f, 0.4f}, {4.62f, 0.26f, 2.02f}, band);
        shapes.box({1.5f, 2.2f, 0.4f}, {1.5f, 0.62f, 1.9f}, white.darker(104));      // over the cab
        shapes.box({2.4f, 0.4f, 0.4f}, {1.2f, 0.85f, 1.9f}, white);                  // the bonnet
        shapes.box({2.4f, 1.05f, 0.4f}, {1.22f, 0.2f, 1.92f}, band);
        shapes.quad({2.95f, 1.25f, -0.45f}, {2.95f, 1.25f, 1.25f}, {1.95f, 2.2f, 1.2f}, {1.95f, 2.2f, -0.4f}, glass);
        shapes.quad({2.95f, 1.25f, 1.25f}, {2.95f, 1.25f, -0.45f}, {1.95f, 2.2f, -0.4f}, {1.95f, 2.2f, 1.2f}, glass);
        for (const float x : {-1.8f, 2.2f})
            for (const float z : {-0.5f, 1.3f})
                shapes.tube({x, 0.36f, z - 0.1f}, {x, 0.36f, z + 0.1f}, 0.37f, 0.37f, QColor(0x28, 0x28, 0x2a), 12);
        shapes.box({-2.0f, 1.5f, -0.61f}, {0.9f, 0.6f, 0.04f}, glass);
        shapes.box({1.1f, 1.5f, -0.61f}, {0.7f, 0.55f, 0.04f}, glass);
        shapes.box({-0.5f, 0.55f, -0.61f}, {0.72f, 1.75f, 0.04f}, white.darker(112));
        shapes.box({-2.71f, 1.45f, 0.4f}, {0.03f, 0.65f, 1.3f}, glass);                 // the back
        for (const float z : {-0.45f, 1.25f})
            shapes.box({-2.71f, 0.72f, z}, {0.04f, 0.3f, 0.16f}, QColor(0xc4, 0x34, 0x2c));
        shapes.box({-2.71f, 0.62f, 0.4f}, {0.04f, 0.14f, 0.5f}, QColor(0xf4, 0xe4, 0x90));
        shapes.box({-1.0f, 2.42f, -0.68f}, {3.4f, 0.12f, 0.14f}, white.darker(112));   // the awning's case
        if (kind == 43)
            break;
        constexpr int kStripes = 8;
        for (int at = 0; at < kStripes; ++at) {
            const float from = -2.6f + 0.42f * static_cast<float>(at);
            const QColor &cloth = at % 2 == 0 ? band : white;
            shapes.leaf({from, 2.45f, -0.6f}, {from + 0.42f, 2.45f, -0.6f}, {from + 0.42f, 2.05f, -2.5f}, {from, 2.05f, -2.5f}, cloth);
        }
        for (const float x : {-2.55f, 0.7f})
            shapes.tube({x, 0, -2.45f}, {x, 2.07f, -2.45f}, 0.025f, 0.025f, QColor(0xc4, 0xc8, 0xcc), 5);
        shapes.box({-1.0f, 0.66f, -1.5f}, {0.95f, 0.05f, 0.6f}, white);
        for (const float x : {-1.38f, -0.62f})
            shapes.box({x, 0, -1.5f}, {0.05f, 0.66f, 0.5f}, QColor(0x8c, 0x90, 0x94));
        for (const float x : {-1.15f, -0.8f})
            shapes.tube({x, 0.71f, -1.5f}, {x, 0.84f, -1.5f}, 0.035f, 0.045f, QColor(0xf0, 0xb8, 0x38), 6);
        break;
    }
    case 44: {   // pétanque: two players over their boules
        const QColor steel(0xa8, 0xac, 0xb2);
        shapes.tube({0, -0.1f, 0}, {0, 0.02f, 0}, 1.75f, 1.7f, QColor(0xd8, 0xc4, 0x98), 14);
        const std::array<QVector3D, 5> boules{{{0.2f, 0.07f, -0.5f}, {0.45f, 0.07f, -0.2f}, {-0.1f, 0.07f, -0.1f}, {0.6f, 0.07f, 0.35f}, {0.1f, 0.07f, 0.4f}}};
        for (const QVector3D &boule : boules)
            shapes.ball(boule, {0.065f, 0.065f, 0.065f}, steel, 4, 8);
        shapes.ball({0.28f, 0.05f, 0.08f}, {0.035f, 0.035f, 0.035f}, QColor(0xe8, 0x9c, 0x2c), 3, 6);
        marketGoer(shapes, {-1.15f, 0, 0.1f}, -static_cast<float>(M_PI) / 2.0f, QColor(0xf4, 0xf0, 0xe4), QColor(0x4c, 0x5a, 0x78), QColor(0xb8, 0xb4, 0xac),
                   QColor(0xe8, 0xb8, 0x94));
        marketGoer(shapes, {1.2f, 0, 0.3f}, static_cast<float>(M_PI) / 2.0f, QColor(0x5a, 0x8c, 0xb8), QColor(0x8a, 0x78, 0x5c), QColor(0x5c, 0x3c, 0x26),
                   QColor(0xb8, 0x80, 0x58));
        break;
    }
    case 45: {   // a cairn of pale stones
        const std::array<std::pair<QVector3D, QVector3D>, 7> stones{{{{-0.3f, 0.12f, 0.1f}, {0.42f, 0.2f, 0.36f}}, {{0.35f, 0.12f, -0.05f}, {0.4f, 0.18f, 0.36f}},
                                                                     {{0.0f, 0.36f, 0.0f}, {0.46f, 0.16f, 0.38f}}, {{0.05f, 0.58f, 0.02f}, {0.36f, 0.14f, 0.3f}},
                                                                     {{-0.03f, 0.78f, 0.0f}, {0.28f, 0.13f, 0.24f}}, {{0.03f, 0.96f, 0.01f}, {0.2f, 0.11f, 0.18f}},
                                                                     {{0.0f, 1.12f, 0.0f}, {0.12f, 0.1f, 0.11f}}}};
        quint32 seed = 451;
        for (const auto &[centre, radii] : stones)
            boulder(shapes, centre, radii, QColor(0xd4, 0xcc, 0xba), seed++);
        break;
    }
    case 46: {   // four beehives in a row
        const std::array<QColor, 4> paints{QColor(0xf0, 0xe4, 0xc4), QColor(0x8c, 0xb4, 0xc8), QColor(0xf0, 0xc8, 0x58), QColor(0xa8, 0xc4, 0x90)};
        for (std::size_t hive = 0; hive < paints.size(); ++hive) {
            const float x = -1.35f + 0.9f * static_cast<float>(hive);
            const QColor &paint = paints.at(hive);
            for (const float leg : {-0.2f, 0.2f})
                shapes.box({x + leg, -0.2f, 0}, {0.06f, 0.42f, 0.42f}, QColor(0x7a, 0x60, 0x44));
            shapes.box({x, 0.22f, 0}, {0.54f, 0.34f, 0.54f}, paint);
            shapes.box({x, 0.57f, 0}, {0.54f, 0.3f, 0.54f}, paint.lighter(106));
            shapes.box({x, 0.87f, 0}, {0.62f, 0.07f, 0.62f}, QColor(0xb8, 0xbc, 0xc0));
            shapes.box({x, 0.25f, -0.275f}, {0.3f, 0.04f, 0.02f}, QColor(0x3a, 0x2c, 0x20));
        }
        break;
    }
    case 47:   // who sits on a park bench: two, one, one reading
        sitter(shapes, {-0.35f, 0, 0}, 0.46f, 0.15f, QColor(0xd0, 0x5a, 0x48), QColor(0x3c, 0x46, 0x5c), QColor(0x6a, 0x46, 0x2c), QColor(0xec, 0xc0, 0x9c), 0);
        sitter(shapes, {0.35f, 0, 0}, 0.46f, -0.15f, QColor(0x58, 0x92, 0xb8), QColor(0x5a, 0x54, 0x4c), QColor(0x2c, 0x22, 0x1e), QColor(0x9a, 0x68, 0x48), 1, Holding::Cup);
        break;
    case 48:
        sitter(shapes, {0.3f, 0, 0}, 0.46f, 0.1f, QColor(0xe8, 0xc0, 0x48), QColor(0x44, 0x50, 0x48), QColor(0xb8, 0xb4, 0xac), QColor(0xe8, 0xb8, 0x94), 0, Holding::Cup);
        break;
    case 71: {
        const QColor cardigan(0x6c, 0x5a, 0x8c);
        sitter(shapes, {-0.4f, 0, 0}, 0.46f, -0.05f, cardigan, QColor(0x3a, 0x3c, 0x44), QColor(0x24, 0x1c, 0x18), QColor(0x7c, 0x50, 0x38), 0);
        // The book, open; the page being turned is the paint's 7.
        const QColor paper(0xf8, 0xf4, 0xe8);
        for (const float side : {-0.075f, 0.075f}) {
            shapes.box({-0.4f + side, 0.67f, -0.4f}, {0.155f, 0.22f, 0.018f}, QColor(0xb0, 0x3c, 0x34), side * 4.0f);
            shapes.box({-0.4f + side, 0.68f, -0.387f}, {0.14f, 0.2f, 0.018f}, paper, side * 4.0f);
        }
        QColor page = paper;
        page.setAlpha(7);
        shapes.leaf({-0.4f, 0.682f, -0.376f}, {-0.262f, 0.682f, -0.376f}, {-0.262f, 0.878f, -0.376f}, {-0.4f, 0.878f, -0.376f}, page);
        break;
    }
    case 70: {   // a park bench
        const QColor slat(0x5e, 0x82, 0x54);
        const QColor iron(0x34, 0x36, 0x3a);
        for (const float z : {-0.16f, 0.0f, 0.16f})
            shapes.box({0, 0.42f, z}, {1.8f, 0.05f, 0.13f}, slat);
        for (const float y : {0.6f, 0.76f})
            shapes.box({0, y, 0.27f}, {1.8f, 0.12f, 0.05f}, slat);
        for (const float x : {-0.75f, 0.75f}) {
            shapes.box({x, 0, 0.02f}, {0.07f, 0.42f, 0.4f}, iron);
            shapes.box({x, 0.42f, 0.3f}, {0.07f, 0.48f, 0.05f}, iron);
        }
        break;
    }
    case 49:
    case 50: {   // a picnic on a checked blanket
        const QColor check = kind == 49 ? QColor(0xc8, 0x3c, 0x38) : QColor(0x3c, 0x74, 0xb0);
        const QColor cream(0xf8, 0xf4, 0xea);
        for (int column = 0; column < 5; ++column)
            for (int row = 0; row < 4; ++row)
                shapes.box({-0.8f + 0.4f * static_cast<float>(column), -0.05f, -0.6f + 0.4f * static_cast<float>(row)}, {0.4f, 0.08f, 0.4f},
                           (column + row) % 2 == 0 ? check : cream);
        // The basket, its handle up and a cloth over its edge.
        const QColor wicker(0xb8, 0x88, 0x50);
        shapes.body({{QVector3D(0.05f, 0.03f, 0.25f), 0.19f, 0.13f}, {QVector3D(0.05f, 0.25f, 0.25f), 0.25f, 0.17f}}, wicker, 10);
        shapes.body({{QVector3D(0.05f, 0.23f, 0.25f), 0.265f, 0.185f}, {QVector3D(0.05f, 0.27f, 0.25f), 0.265f, 0.185f}}, wicker.darker(125), 10);
        constexpr int kHandlePieces = 6;
        auto handle = [](int piece) {
            const float turn = static_cast<float>(M_PI) * static_cast<float>(piece) / kHandlePieces;
            return QVector3D(0.05f + 0.23f * std::cos(turn), 0.26f + 0.22f * std::sin(turn), 0.25f);
        };
        for (int piece = 0; piece < kHandlePieces; ++piece)
            shapes.tube(handle(piece), handle(piece + 1), 0.018f, 0.018f, wicker.darker(125), 5);
        shapes.leaf({-0.08f, 0.285f, 0.1f}, {0.16f, 0.285f, 0.1f}, {0.13f, 0.13f, 0.035f}, {-0.04f, 0.1f, 0.03f}, check.lighter(125));
        shapes.tube({-0.05f, 0.24f, 0.28f}, {-0.14f, 0.42f, 0.29f}, 0.035f, 0.03f, QColor(0xd8, 0xa0, 0x54), 6);   // a baguette out of it
        // Lunch: a bottle, plates, a melon or a cake, fruit.
        shapes.tube({-0.36f, 0.03f, -0.36f}, {-0.36f, 0.22f, -0.36f}, 0.045f, 0.045f, QColor(0x3c, 0x6c, 0x44), 8);
        shapes.tube({-0.36f, 0.22f, -0.36f}, {-0.36f, 0.33f, -0.36f}, 0.04f, 0.016f, QColor(0x3c, 0x6c, 0x44), 8);
        for (const QVector3D &plate : {QVector3D(0.02f, 0.03f, -0.3f), QVector3D(-0.45f, 0.03f, -0.04f), QVector3D(0.46f, 0.03f, -0.2f)})
            shapes.tube(plate, plate + QVector3D(0, 0.018f, 0), 0.1f, 0.13f, QColor(0xfc, 0xfa, 0xf4), 10);
        if (kind == 49) {
            shapes.dome({0.02f, 0.05f, -0.3f}, {0.11f, 0.1f, 0.08f}, QColor(0xe4, 0x48, 0x44), 3, 8);
            shapes.tube({0.02f, 0.048f, -0.3f}, {0.02f, 0.06f, -0.3f}, 0.115f, 0.115f, QColor(0x3c, 0x8c, 0x40), 10);
        } else {
            shapes.tube({0.02f, 0.048f, -0.3f}, {0.02f, 0.13f, -0.3f}, 0.095f, 0.095f, QColor(0x8a, 0x54, 0x34), 10);
            shapes.tube({0.02f, 0.13f, -0.3f}, {0.02f, 0.15f, -0.3f}, 0.1f, 0.09f, QColor(0xf8, 0xd8, 0xdc), 10);
        }
        shapes.ball({0.42f, 0.09f, -0.2f}, {0.05f, 0.05f, 0.05f}, QColor(0xd8, 0x3c, 0x30), 4, 7);
        shapes.ball({0.51f, 0.09f, -0.22f}, {0.05f, 0.05f, 0.05f}, QColor(0xec, 0x9c, 0x30), 4, 7);
        for (int grape = 0; grape < 7; ++grape)
            shapes.ball({-0.45f + 0.035f * std::cos(2.4f * static_cast<float>(grape)) * std::sqrt(static_cast<float>(grape)) * 0.8f, 0.065f, -0.04f + 0.035f * std::sin(2.4f * static_cast<float>(grape)) * std::sqrt(static_cast<float>(grape)) * 0.8f},
                        {0.024f, 0.024f, 0.024f}, QColor(0x7a, 0x3c, 0x8c), 3, 5);
        const bool red = kind == 49;
        sitter(shapes, {-0.85f, 0, 0.3f}, 0.03f, -1.0f, red ? QColor(0x4c, 0x9c, 0x84) : QColor(0xf0, 0xc4, 0x3c), QColor(0x4c, 0x5a, 0x78),
               red ? QColor(0x8a, 0x5a, 0x30) : QColor(0x2c, 0x22, 0x1e), red ? QColor(0xec, 0xc0, 0x9c) : QColor(0x8c, 0x5c, 0x40), 0, Holding::Sandwich);
        sitter(shapes, {0.9f, 0, 0.35f}, 0.03f, 0.9f, red ? QColor(0xf0, 0xe8, 0xd8) : QColor(0xd4, 0x6c, 0x8c), QColor(0x6a, 0x54, 0x40),
               red ? QColor(0x2c, 0x22, 0x1e) : QColor(0xc8, 0x92, 0x4a), red ? QColor(0xc0, 0x88, 0x60) : QColor(0xec, 0xc0, 0x9c), 1, Holding::Cup);
        break;
    }
    case 51: {   // a dock of shared bikes, two places empty
        const QColor steel(0x9c, 0xa0, 0xa4);
        const QColor red(0xc8, 0x34, 0x30);
        shapes.box({0, 0, 0.45f}, {5.0f, 0.06f, 0.5f}, steel.darker(115));
        for (int place = 0; place < 7; ++place) {
            const float x = -2.1f + 0.62f * static_cast<float>(place);
            shapes.box({x, 0.06f, 0.4f}, {0.14f, 0.72f, 0.18f}, steel);
            if (place == 2 || place == 5)
                continue;
            for (const float z : {-0.75f, 0.2f}) {
                shapes.tube({x - 0.025f, 0.31f, z}, {x + 0.025f, 0.31f, z}, 0.31f, 0.31f, QColor(0x26, 0x26, 0x28), 12);
                shapes.tube({x - 0.03f, 0.31f, z}, {x + 0.03f, 0.31f, z}, 0.25f, 0.25f, QColor(0xc8, 0xcc, 0xd0), 12);
            }
            shapes.tube({x, 0.36f, -0.35f}, {x, 0.88f, -0.62f}, 0.035f, 0.03f, red, 5);
            shapes.tube({x, 0.36f, -0.35f}, {x, 0.8f, 0.0f}, 0.04f, 0.03f, red, 5);
            shapes.box({x, 0.5f, -0.75f}, {0.1f, 0.12f, 0.62f}, red);
            shapes.box({x, 0.82f, 0.02f}, {0.15f, 0.07f, 0.26f}, QColor(0x22, 0x22, 0x24));
            shapes.tube({x - 0.27f, 0.98f, -0.6f}, {x + 0.27f, 0.98f, -0.6f}, 0.022f, 0.022f, QColor(0x22, 0x22, 0x24), 5);
            shapes.tube({x, 0.8f, -0.6f}, {x, 0.98f, -0.6f}, 0.02f, 0.02f, steel, 5);
        }
        shapes.box({2.35f, 0, 0.4f}, {0.4f, 1.9f, 0.22f}, QColor(0x4a, 0x4e, 0x54));
        shapes.box({2.35f, 1.25f, 0.28f}, {0.28f, 0.4f, 0.03f}, QColor(0xa8, 0xd0, 0xe0));
        shapes.box({2.35f, 1.9f, 0.4f}, {0.42f, 0.26f, 0.24f}, red);
        break;
    }
    case 52: {   // the Sunday drummers, three in a ring, someone dancing
        const std::array<QVector3D, 3> places{{{-0.95f, 0, 0.2f}, {0, 0, 0.85f}, {0.95f, 0, 0.2f}}};
        const std::array<float, 3> yaws{-1.1f, 0.0f, 1.1f};
        const std::array<QColor, 3> tops{QColor(0xe0, 0x88, 0x30), QColor(0x7c, 0x58, 0xa8), QColor(0x3c, 0x90, 0x70)};
        const std::array<QColor, 3> skins{QColor(0x7c, 0x50, 0x38), QColor(0xec, 0xc0, 0x9c), QColor(0xb8, 0x80, 0x58)};
        const std::array<QColor, 3> hairs{QColor(0x24, 0x1c, 0x18), QColor(0xa8, 0x6c, 0x34), QColor(0x3a, 0x28, 0x1c)};
        for (std::size_t player = 0; player < places.size(); ++player) {
            const float yaw = yaws.at(player);
            marketGoer(shapes, places.at(player), yaw, tops.at(player), QColor(0x5a, 0x54, 0x4c), hairs.at(player), skins.at(player));
            const QVector3D drum = places.at(player) + QVector3D(-std::sin(yaw), 0, -std::cos(yaw)) * 0.42f;
            shapes.tube(drum, drum + QVector3D(0, 0.4f, 0), 0.14f, 0.1f, QColor(0x8c, 0x54, 0x30), 9);
            shapes.tube(drum + QVector3D(0, 0.4f, 0), drum + QVector3D(0, 0.8f, 0), 0.1f, 0.2f, QColor(0xa4, 0x64, 0x38), 9);
            shapes.tube(drum + QVector3D(0, 0.8f, 0), drum + QVector3D(0, 0.84f, 0), 0.21f, 0.21f, QColor(0xf0, 0xe6, 0xd0), 9);
        }
        marketGoer(shapes, {0.1f, 0, -0.9f}, 2.6f, QColor(0xe4, 0x5c, 0x7c), QColor(0x44, 0x78, 0xa8), QColor(0xc8, 0x92, 0x4a), QColor(0xe8, 0xb8, 0x94));
        break;
    }
    case 53: {   // a food truck, its hatch up, two in the queue
        const QColor body(0xf0, 0xb4, 0x34);
        const QColor white(0xf6, 0xf2, 0xe8);
        const QColor dark(0x28, 0x28, 0x2a);
        shapes.box({-0.4f, 0.4f, 0.4f}, {4.4f, 2.2f, 2.0f}, body);
        shapes.box({-0.4f, 0.4f, 0.4f}, {4.42f, 0.4f, 2.02f}, QColor(0xc0, 0x3c, 0x30));
        shapes.box({2.3f, 0.4f, 0.4f}, {1.1f, 1.25f, 1.9f}, body.lighter(106));
        shapes.quad({2.86f, 1.65f, -0.5f}, {2.86f, 1.65f, 1.3f}, {1.85f, 2.4f, 1.25f}, {1.85f, 2.4f, -0.45f}, QColor(0x3c, 0x4a, 0x58));
        shapes.quad({2.86f, 1.65f, 1.3f}, {2.86f, 1.65f, -0.5f}, {1.85f, 2.4f, -0.45f}, {1.85f, 2.4f, 1.25f}, QColor(0x3c, 0x4a, 0x58));
        for (const float x : {-1.8f, 2.1f})
            for (const float z : {-0.5f, 1.3f})
                shapes.tube({x, 0.38f, z - 0.1f}, {x, 0.38f, z + 0.1f}, 0.39f, 0.39f, dark, 12);
        shapes.box({-0.6f, 1.25f, -0.61f}, {2.3f, 0.95f, 0.04f}, QColor(0x4a, 0x3c, 0x34));      // the hatch, its cook inside
        shapes.box({-0.6f, 1.18f, -0.78f}, {2.4f, 0.06f, 0.36f}, white);
        shapes.tube({-0.9f, 1.2f, -0.64f}, {-0.9f, 1.72f, -0.64f}, 0.17f, 0.15f, white, 7);
        shapes.ball({-0.9f, 1.9f, -0.66f}, {0.15f, 0.16f, 0.13f}, QColor(0xe2, 0xb0, 0x8c), 4, 8);
        shapes.dome({-0.9f, 1.96f, -0.66f}, {0.17f, 0.2f, 0.15f}, white, 3, 8);
        for (const float side : {-0.06f, 0.06f}) {
            shapes.ball({-0.9f + side, 1.91f, -0.78f}, {0.036f, 0.044f, 0.03f}, QColor(0xfa, 0xf8, 0xf2), 3, 6);
            shapes.ball({-0.9f + side, 1.905f, -0.805f}, {0.017f, 0.022f, 0.01f}, QColor(0x22, 0x1e, 0x1c), 2, 5);
        }
        constexpr int kStripes = 7;
        for (int stripe = 0; stripe < kStripes; ++stripe) {
            const float from = -1.8f + 0.345f * static_cast<float>(stripe);
            shapes.leaf({from, 2.38f, -0.62f}, {from + 0.345f, 2.38f, -0.62f}, {from + 0.345f, 2.42f, -1.3f}, {from, 2.42f, -1.3f},
                        stripe % 2 == 0 ? QColor(0xc0, 0x3c, 0x30) : white);
        }
        for (const float x : {-0.35f, 0.0f})
            shapes.tube({x, 1.24f, -0.82f}, {x, 1.36f, -0.82f}, 0.05f, 0.08f, white, 7);
        marketGoer(shapes, {-0.7f, 0, -1.25f}, static_cast<float>(M_PI), QColor(0x4c, 0x84, 0xb4), QColor(0x3c, 0x46, 0x5c), QColor(0x5c, 0x3c, 0x26), QColor(0xec, 0xc0, 0x9c));
        marketGoer(shapes, {0.15f, 0, -1.45f}, static_cast<float>(M_PI) - 0.4f, QColor(0xd4, 0x6c, 0x8c), QColor(0x5a, 0x54, 0x4c), QColor(0x2c, 0x22, 0x1e), QColor(0xb8, 0x80, 0x58));
        break;
    }
    case 54: {   // a grey squirrel sitting up with a nut
        QColor fur(0x8a, 0x82, 0x7a);
        shapes.ball({0, 0.13f, 0}, {0.075f, 0.12f, 0.085f}, fur, 4, 8);
        shapes.ball({0, 0.11f, -0.055f}, {0.045f, 0.08f, 0.045f}, QColor(0xe8, 0xe0, 0xd4), 3, 7);
        shapes.ball({0, 0.28f, -0.045f}, {0.06f, 0.058f, 0.072f}, fur, 4, 8);
        for (const float side : {-0.035f, 0.035f}) {
            shapes.ball({side, 0.345f, -0.02f}, {0.016f, 0.03f, 0.014f}, fur.darker(115), 3, 5);
            shapes.ball({side * 1.4f, 0.295f, -0.09f}, {0.013f, 0.014f, 0.013f}, QColor(0x1c, 0x18, 0x16), 3, 5);
            shapes.ball({side * 1.7f, 0.03f, -0.04f}, {0.03f, 0.03f, 0.055f}, fur.darker(108), 3, 6);
            shapes.tube({side * 1.5f, 0.2f, -0.05f}, {side * 0.5f, 0.17f, -0.115f}, 0.018f, 0.014f, fur.darker(108), 4);
        }
        shapes.ball({0, 0.18f, -0.125f}, {0.024f, 0.028f, 0.024f}, QColor(0x8c, 0x58, 0x2c), 3, 6);
        // One bushy tail, up the back and curling over at the end.
        const std::array<QVector3D, 7> tail{{{0, 0.03f, 0.05f}, {0, 0.07f, 0.12f}, {0, 0.17f, 0.155f}, {0, 0.28f, 0.145f}, {0, 0.37f, 0.14f}, {0, 0.42f, 0.19f}, {0, 0.4f, 0.25f}}};
        constexpr std::array<float, 7> kThickM{0.025f, 0.045f, 0.06f, 0.065f, 0.06f, 0.045f, 0.012f};
        for (std::size_t part = 0; part + 1 < tail.size(); ++part)
            shapes.tube(tail.at(part), tail.at(part + 1), kThickM.at(part), kThickM.at(part + 1), fur.lighter(part % 2 == 0 ? 114 : 108), 8);
        break;
    }
    case 55:
    case 56: {   // a hot dog cart, or a crêpe stand
        const bool hotDogs = kind == 55;
        const QColor steel(0xc4, 0xc8, 0xcc);
        const QColor main = hotDogs ? QColor(0x2c, 0x64, 0xb0) : QColor(0x3a, 0x7a, 0x54);
        const QColor other = hotDogs ? QColor(0xf4, 0xcc, 0x38) : QColor(0xf6, 0xf0, 0xe2);
        shapes.box({0, 0.38f, 0}, {1.6f, 0.6f, 0.75f}, hotDogs ? steel : main);
        shapes.box({0, 0.52f, -0.385f}, {1.5f, 0.3f, 0.02f}, hotDogs ? main : other);
        shapes.box({0, 0.98f, 0}, {1.7f, 0.05f, 0.85f}, steel.lighter(108));
        for (const float x : {-0.5f, 0.5f})
            for (const float z : {-0.4f, 0.4f})
                shapes.tube({x, 0.3f, z - 0.03f}, {x, 0.3f, z + 0.03f}, 0.3f, 0.3f, QColor(0x2c, 0x2c, 0x2e), 12);
        if (hotDogs) {
            for (int at = 0; at < 4; ++at) {
                const float x = -0.5f + 0.2f * static_cast<float>(at);
                shapes.ball({x, 1.07f, -0.08f}, {0.07f, 0.045f, 0.16f}, QColor(0xe0, 0xac, 0x60), 3, 7);
                shapes.ball({x, 1.1f, -0.08f}, {0.035f, 0.035f, 0.19f}, QColor(0xa8, 0x44, 0x2c), 3, 6);
            }
            shapes.tube({0.45f, 1.03f, -0.1f}, {0.45f, 1.22f, -0.1f}, 0.04f, 0.035f, QColor(0xc8, 0x2c, 0x28), 7);
            shapes.tube({0.58f, 1.03f, -0.1f}, {0.58f, 1.22f, -0.1f}, 0.04f, 0.035f, QColor(0xf0, 0xc4, 0x2c), 7);
        } else {
            for (const float x : {-0.4f, 0.3f}) {
                shapes.tube({x, 1.03f, 0}, {x, 1.09f, 0}, 0.27f, 0.27f, QColor(0x2c, 0x2c, 0x2e), 12);
                shapes.tube({x, 1.09f, 0}, {x, 1.105f, 0}, 0.23f, 0.23f, QColor(0xe8, 0xc4, 0x80), 12);
            }
        }
        shapes.tube({0, 1.0f, 0.3f}, {0, 2.45f, 0.3f}, 0.03f, 0.03f, steel, 6);
        sunshade(shapes, {0, 2.55f, 0.15f}, 1.25f, main, other);
        marketGoer(shapes, {0.2f, 0, 0.75f}, 0.0f, QColor(0xf4, 0xf0, 0xe6), QColor(0x3c, 0x46, 0x5c), QColor(0x2c, 0x22, 0x1e), hotDogs ? QColor(0x9a, 0x68, 0x48) : QColor(0xec, 0xc0, 0x9c));
        marketGoer(shapes, {-0.35f, 0, -0.95f}, static_cast<float>(M_PI) + 0.25f, hotDogs ? QColor(0x8c, 0x4c, 0x90) : QColor(0xd4, 0x5c, 0x50), QColor(0x5a, 0x54, 0x4c),
                   QColor(0xa8, 0x6c, 0x34), QColor(0xe8, 0xb8, 0x94));
        break;
    }
    case 57: {   // a saxophone player, coins in the open case
        const QColor brass(0xe4, 0xb0, 0x3c);
        const QColor jacket(0x3c, 0x40, 0x58);
        const QColor horn = movingWith(jacket, brass);
        marketGoer(shapes, {0, 0, 0}, 0.0f, jacket, QColor(0x2e, 0x30, 0x36), QColor(0x24, 0x1c, 0x18), QColor(0x7c, 0x50, 0x38), Doing::Still);
        shapes.tube({0, 1.4f, -0.2f}, {0, 1.32f, -0.36f}, 0.018f, 0.02f, horn, 6);
        shapes.tube({0, 1.32f, -0.36f}, {0.04f, 0.78f, -0.42f}, 0.025f, 0.05f, horn, 7);
        shapes.tube({0.04f, 0.78f, -0.42f}, {0.1f, 0.74f, -0.52f}, 0.05f, 0.06f, horn, 7);
        shapes.tube({0.1f, 0.74f, -0.52f}, {0.12f, 1.02f, -0.6f}, 0.06f, 0.12f, horn, 9);
        shapes.box({-0.1f, 0, -1.1f}, {0.95f, 0.1f, 0.4f}, QColor(0x2a, 0x26, 0x24));
        shapes.box({-0.1f, 0.1f, -1.1f}, {0.86f, 0.02f, 0.32f}, QColor(0x9c, 0x30, 0x3c));
        shapes.quad({-0.57f, 0.1f, -0.9f}, {0.37f, 0.1f, -0.9f}, {0.37f, 0.45f, -0.76f}, {-0.57f, 0.45f, -0.76f}, QColor(0x9c, 0x30, 0x3c));
        shapes.quad({0.37f, 0.1f, -0.89f}, {-0.57f, 0.1f, -0.89f}, {-0.57f, 0.45f, -0.75f}, {0.37f, 0.45f, -0.75f}, QColor(0x2a, 0x26, 0x24));
        for (int coin = 0; coin < 6; ++coin)
            shapes.ball({-0.4f + 0.12f * static_cast<float>(coin), 0.13f, -1.1f + 0.07f * static_cast<float>((coin * 5) % 3 - 1)}, {0.028f, 0.012f, 0.028f}, brass, 2, 6);
        break;
    }
    case 58: {   // two at a stone chess table
        const QColor stone(0xb4, 0xb0, 0xa6);
        shapes.tube({0, 0, 0}, {0, 0.7f, 0}, 0.16f, 0.13f, stone.darker(110), 8);
        shapes.box({0, 0.7f, 0}, {0.85f, 0.07f, 0.85f}, stone);
        for (int column = 0; column < 6; ++column)
            for (int row = 0; row < 6; ++row)
                if ((column + row) % 2 == 0)
                    shapes.box({-0.25f + 0.1f * static_cast<float>(column), 0.77f, -0.25f + 0.1f * static_cast<float>(row)}, {0.1f, 0.006f, 0.1f}, QColor(0x3a, 0x36, 0x32));
        for (int piece = 0; piece < 9; ++piece) {
            const int column = piece % 2 == 0 ? piece % 3 : 5 - piece % 4 / 2;
            const float x = -0.25f + 0.1f * static_cast<float>(column);
            const float z = -0.25f + 0.06f * static_cast<float>(piece);
            shapes.tube({x, 0.775f, z}, {x, 0.87f, z}, 0.026f, 0.012f, piece % 2 == 0 ? QColor(0xf4, 0xee, 0xe0) : QColor(0x2a, 0x24, 0x20), 6);
        }
        for (const float x : {-0.85f, 0.85f})
            shapes.tube({x, 0, 0}, {x, 0.44f, 0}, 0.18f, 0.2f, stone.darker(105), 8);
        sitter(shapes, {-0.85f, 0, 0}, 0.44f, -static_cast<float>(M_PI) / 2.0f, QColor(0x7a, 0x5c, 0x44), QColor(0x4c, 0x50, 0x58), QColor(0xd0, 0xcc, 0xc4), QColor(0x8c, 0x5c, 0x40), 0);
        sitter(shapes, {0.85f, 0, 0}, 0.44f, static_cast<float>(M_PI) / 2.0f, QColor(0xe0, 0x88, 0x30), QColor(0x3c, 0x46, 0x5c), QColor(0x5c, 0x3c, 0x26), QColor(0xec, 0xc0, 0x9c), 1);
        // The piece each of them moves: the paint's 7.
        for (const int who : {0, 1}) {
            const float x = who == 0 ? -0.15f : 0.15f;
            const float z = who == 0 ? 0.05f : -0.05f;
            QColor wood = who == 0 ? QColor(0xf4, 0xee, 0xe0) : QColor(0x2a, 0x24, 0x20);
            wood.setAlpha(8 * who + 7);
            shapes.tube({x, 0.775f, z}, {x, 0.89f, z}, 0.028f, 0.014f, wood, 7);
            shapes.ball({x, 0.9f, z}, {0.02f, 0.02f, 0.02f}, wood, 4, 6);
        }
        break;
    }
    case 59:
    case 72:
    case 73:
    case 74: {   // out walking (prop.vert takes them to and fro): with three dogs, two together, with a dog, with two dogs
        const QColor pale(0xec, 0xc0, 0x9c);
        const QColor brown(0x8c, 0x5c, 0x40);
        const QColor coat = kind == 59 ? QColor(0x4c, 0x9c, 0x84) : kind == 72 ? QColor(0xd8, 0x74, 0x50) : kind == 73 ? QColor(0xd8, 0xb0, 0x48) : QColor(0x8c, 0x4c, 0x70);
        const QColor hair = kind == 59 ? QColor(0xc8, 0x92, 0x4a) : kind == 73 ? QColor(0xb8, 0xb4, 0xac) : QColor(0x2c, 0x22, 0x1e);
        marketGoer(shapes, {kind == 72 ? -0.35f : 0.0f, 0, 0.5f}, 0.0f, coat, QColor(0x3a, 0x3c, 0x44), hair, kind == 74 ? brown : pale, kind == 72 ? Doing::Walking : Doing::Leading);
        if (kind == 72) {
            marketGoer(shapes, {0.35f, 0, 0.42f}, 0.0f, QColor(0x50, 0x88, 0xb0), QColor(0x5a, 0x54, 0x4c), QColor(0x8a, 0x5a, 0x30), brown, Doing::Walking, 1);
            break;
        }
        struct Led {
            QVector3D at;
            float size;
            QColor fur;
        };
        const QColor sandy(0xd8, 0xa8, 0x5c);
        const QColor white(0xf0, 0xea, 0xe0);
        const QColor dark(0x5a, 0x40, 0x30);
        const std::vector<Led> dogs = kind == 73 ? std::vector<Led>{{{0.4f, 0, -0.6f}, 0.95f, dark}}
            : kind == 74                         ? std::vector<Led>{{{-0.45f, 0, -0.65f}, 0.6f, white}, {{0.4f, 0, -0.55f}, 0.68f, sandy}}
                                                 : std::vector<Led>{{{-0.7f, 0, -0.6f}, 1.0f, sandy}, {{0.05f, 0, -0.85f}, 0.62f, white}, {{0.65f, 0, -0.5f}, 0.85f, dark}};
        for (const Led &led : dogs) {
            dog(shapes, led.at, led.size, led.fur);
            QColor lead(0xb8, 0x30, 0x34);
            lead.setAlpha(kWalkingBody);
            shapes.tube({0.195f, 0.94f, 0.16f}, led.at + QVector3D(0, 0.55f, -0.3f) * led.size, 0.01f, 0.01f, lead, 3);
        }
        break;
    }
    case 60: {   // a painter at an easel
        const QColor wood(0xa8, 0x7c, 0x4c);
        for (const float x : {-0.35f, 0.35f})
            shapes.tube({x, 0, -0.75f}, {x * 0.2f, 1.75f, -0.6f}, 0.025f, 0.02f, wood, 5);
        shapes.tube({0, 0, -0.2f}, {0, 1.6f, -0.6f}, 0.025f, 0.02f, wood, 5);
        shapes.box({0, 0.85f, -0.62f}, {0.95f, 0.68f, 0.04f}, QColor(0xf8, 0xf4, 0xe8));
        for (const float z : {-0.645f, -0.597f}) {   // the lawn, the trees and the sky so far
            shapes.box({0, 0.89f, z}, {0.87f, 0.2f, 0.006f}, QColor(0x8c, 0xb4, 0x50));
            shapes.box({0, 1.09f, z}, {0.87f, 0.38f, 0.006f}, QColor(0x8c, 0xc0, 0xe4));
            shapes.ball({-0.22f, 1.14f, z}, {0.12f, 0.12f, 0.008f}, QColor(0x3e, 0x80, 0x3a), 4, 8);
            shapes.ball({0.2f, 1.11f, z}, {0.09f, 0.09f, 0.008f}, QColor(0x5c, 0x98, 0x44), 4, 8);
        }
        const QColor smock(0x5c, 0x7c, 0xa8);
        marketGoer(shapes, {0.12f, 0, 0.1f}, 0.0f, smock, QColor(0x6a, 0x54, 0x40), QColor(0x3a, 0x34, 0x34), QColor(0xec, 0xc0, 0x9c));
        shapes.ball({0.14f, 1.72f, 0.1f}, {0.25f, 0.06f, 0.25f}, movingWith(smock, QColor(0x9c, 0x30, 0x3c)), 3, 9);   // the beret
        break;
    }
    case 61: {   // a Morris column with its bills
        const QColor green(0x2c, 0x54, 0x40);
        shapes.tube({0, 0, 0}, {0, 0.35f, 0}, 0.72f, 0.68f, green, 14);
        shapes.tube({0, 0.35f, 0}, {0, 2.7f, 0}, 0.62f, 0.62f, QColor(0xe8, 0xe0, 0xcc), 14);
        shapes.tube({0, 2.7f, 0}, {0, 2.95f, 0}, 0.78f, 0.78f, green, 14);
        shapes.dome({0, 2.95f, 0}, {0.72f, 0.55f, 0.72f}, green.lighter(112), 5, 14);
        shapes.cone({0, 3.45f, 0}, 0.1f, 0.4f, green, 7);
        const std::array<QColor, 5> bills{QColor(0xd0, 0x40, 0x34), QColor(0xf0, 0xb8, 0x34), QColor(0x34, 0x74, 0xa8), QColor(0xe0, 0x78, 0x9c), QColor(0x3c, 0x90, 0x78)};
        for (std::size_t bill = 0; bill < bills.size(); ++bill) {
            const float turn = 2.0f * static_cast<float>(M_PI) * static_cast<float>(bill) / 5.0f;
            const QVector3D out(-std::sin(turn), 0, -std::cos(turn));
            shapes.box(out * 0.6f + QVector3D(0, 0.75f, 0), {0.6f, 1.5f, 0.08f}, bills.at(bill), -turn);
            shapes.box(out * 0.63f + QVector3D(0, 1.55f, 0), {0.42f, 0.42f, 0.06f}, QColor(0xf8, 0xf2, 0xe4), -turn);
            shapes.box(out * 0.63f + QVector3D(0, 1.0f, 0), {0.44f, 0.1f, 0.06f}, QColor(0x2a, 0x26, 0x24), -turn);
        }
        break;
    }
    case 62: {   // a green drinking fountain, four figures under its dome
        const QColor green(0x2e, 0x64, 0x4c);
        shapes.tube({0, 0, 0}, {0, 0.2f, 0}, 0.6f, 0.56f, green.darker(115), 8);
        shapes.tube({0, 0.2f, 0}, {0, 0.95f, 0}, 0.36f, 0.32f, green, 8);
        shapes.tube({0, 0.95f, 0}, {0, 1.1f, 0}, 0.42f, 0.46f, green.lighter(110), 8);
        shapes.tube({0, 1.1f, 0}, {0, 1.12f, 0}, 0.36f, 0.36f, QColor(0x74, 0xb8, 0xd4), 8);
        for (int figure = 0; figure < 4; ++figure) {
            const float turn = static_cast<float>(M_PI) * (0.25f + 0.5f * static_cast<float>(figure));
            const QVector3D at(std::cos(turn) * 0.34f, 1.1f, std::sin(turn) * 0.34f);
            shapes.tube(at, at + QVector3D(0, 0.62f, 0), 0.1f, 0.07f, green.lighter(106), 6);
            shapes.ball(at + QVector3D(0, 0.72f, 0), {0.075f, 0.09f, 0.075f}, green.lighter(112), 4, 7);
            shapes.tube(at + QVector3D(0, 0.55f, 0), at * QVector3D(0.8f, 1, 0.8f) + QVector3D(0, 0.88f, 0), 0.03f, 0.03f, green, 5);
        }
        shapes.tube({0, 1.1f, 0}, {0, 1.95f, 0}, 0.015f, 0.015f, QColor(0xa8, 0xd8, 0xec), 4);
        shapes.tube({0, 1.95f, 0}, {0, 2.05f, 0}, 0.5f, 0.52f, green, 8);
        shapes.dome({0, 2.05f, 0}, {0.48f, 0.42f, 0.48f}, green.lighter(108), 4, 10);
        shapes.cone({0, 2.42f, 0}, 0.07f, 0.32f, green, 6);
        break;
    }
    case 63: {   // a rack of racing shells
        const QColor steel(0x8c, 0x90, 0x94);
        const std::array<QColor, 4> hulls{QColor(0xf4, 0xf2, 0xec), QColor(0xd8, 0x44, 0x38), QColor(0x34, 0x78, 0xb4), QColor(0xf0, 0xc4, 0x3c)};
        for (const float x : {-2.0f, 2.0f}) {
            for (const float z : {-0.5f, 0.5f})
                shapes.box({x, 0, z}, {0.08f, 1.9f, 0.08f}, steel);
            for (const float y : {0.5f, 1.05f, 1.6f})
                shapes.box({x, y, 0}, {0.07f, 0.06f, 1.5f}, steel);
        }
        for (int hull = 0; hull < 6; ++hull) {
            const int shelf = hull / 2;
            const float y = 0.72f + 0.55f * static_cast<float>(shelf);
            const float z = hull % 2 == 0 ? -0.35f : 0.35f;
            const QColor &paint = hulls.at(static_cast<std::size_t>(hull * 3) % hulls.size());
            shapes.tube({-0.05f, y, z}, {4.0f, y, z}, 0.16f, 0.03f, paint, 7);
            shapes.tube({0.05f, y, z}, {-4.0f, y, z}, 0.16f, 0.03f, paint, 7);
        }
        break;
    }
    case 64:
    case 68:
    case 69: {   // a small stand by the finish: half full, nearly full, a few people
        const QColor steel(0xa4, 0xa8, 0xac);
        const std::array<QColor, 6> tops{QColor(0xd6, 0x3a, 0x2f), QColor(0xf2, 0xc1, 0x2e), QColor(0x4a, 0x86, 0xe0), QColor(0xf4, 0xf0, 0xe4), QColor(0x3e, 0x9a, 0x5c), QColor(0xe9, 0x6f, 0x9b)};
        const std::array<QColor, 4> skins{QColor(0xec, 0xc0, 0x9c), QColor(0x8c, 0x5c, 0x40), QColor(0xe8, 0xb8, 0x94), QColor(0xb8, 0x80, 0x58)};
        const std::array<QColor, 4> hairs{QColor(0x5c, 0x3c, 0x26), QColor(0x24, 0x1c, 0x18), QColor(0xc8, 0x92, 0x4a), QColor(0xb8, 0xb4, 0xac)};
        constexpr int kSteps = 4;
        const int crowd = kind == 64 ? 0 : kind - 67;
        const std::array<int, 3> seatsTakenOf11{6, 9, 3};
        for (int step = 0; step < kSteps; ++step) {
            const float y = 0.45f + 0.42f * static_cast<float>(step);
            const float z = -1.2f + 0.8f * static_cast<float>(step);
            shapes.box({0, -0.35f, z}, {6.4f, y + 0.29f, 0.78f}, steel.darker(118));
            shapes.box({0, y - 0.06f, z}, {6.4f, 0.06f, 0.5f}, QColor(0x34, 0x74, 0xa8));
            for (int seat = 0; seat < 7; ++seat) {
                const int who = (step * (5 + crowd) + seat * (crowd == 2 ? 4 : 3 + 4 * crowd) + 2 * crowd) % 11;
                if (who >= seatsTakenOf11.at(static_cast<std::size_t>(crowd)))
                    continue;
                spectator(shapes, {-2.7f + 0.9f * static_cast<float>(seat), y - 0.45f, z - 0.05f}, tops.at(static_cast<std::size_t>(who + step + crowd) % tops.size()),
                       QColor(0x4c, 0x50, 0x5c), hairs.at(static_cast<std::size_t>(who) % hairs.size()), skins.at(static_cast<std::size_t>(who + step) % skins.size()));
            }
        }
        break;
    }
    case 66: {   // a coach's launch, two aboard
        const QColor hull(0xf4, 0xf2, 0xec);
        const QColor band(0xd8, 0x44, 0x38);
        for (const float z : {-0.75f, 0.75f}) {   // two floats and a deck between
            shapes.tube({-2.2f, 0.12f, z}, {1.6f, 0.12f, z}, 0.3f, 0.3f, hull, 9);
            shapes.tube({1.6f, 0.12f, z}, {2.6f, 0.34f, z * 0.75f}, 0.3f, 0.06f, hull, 9);
            shapes.box({-0.3f, 0.36f, z}, {3.7f, 0.08f, 0.24f}, band);
        }
        shapes.box({-0.3f, 0.26f, 0}, {3.6f, 0.1f, 1.3f}, QColor(0xb8, 0xbc, 0xc0));
        shapes.box({0.7f, 0.36f, 0}, {0.4f, 0.75f, 0.7f}, hull.darker(108));
        shapes.quad({0.92f, 1.1f, -0.36f}, {0.92f, 1.1f, 0.36f}, {0.7f, 1.45f, 0.36f}, {0.7f, 1.45f, -0.36f}, QColor(0x74, 0x9c, 0xb0));
        shapes.quad({0.92f, 1.1f, 0.36f}, {0.92f, 1.1f, -0.36f}, {0.7f, 1.45f, -0.36f}, {0.7f, 1.45f, 0.36f}, QColor(0x74, 0x9c, 0xb0));
        shapes.box({-2.35f, 0.1f, 0}, {0.4f, 0.75f, 0.36f}, QColor(0x2c, 0x2e, 0x32));
        const float forward = -static_cast<float>(M_PI) / 2.0f;
        sitter(shapes, {0.0f, 0.36f, 0}, 0.4f, forward, QColor(0xf0, 0xc4, 0x3c), QColor(0x3a, 0x3c, 0x44), QColor(0x5c, 0x3c, 0x26), QColor(0xec, 0xc0, 0x9c));
        shapes.box({0.0f, 0.36f, 0}, {0.45f, 0.4f, 0.6f}, QColor(0x5a, 0x5e, 0x64));
        const QColor jacket(0xe0, 0x54, 0x34);   // calling across to the lanes, on its right
        marketGoer(shapes, {-1.1f, 0.36f, 0.2f}, static_cast<float>(M_PI), jacket, QColor(0x3a, 0x3c, 0x44), QColor(0xb8, 0xb4, 0xac), QColor(0x9a, 0x68, 0x48), Doing::Still);
        shapes.tube({-1.1f, 1.76f, 0.4f}, {-1.1f, 1.78f, 0.78f}, 0.04f, 0.15f, movingWith(jacket, QColor(0xf4, 0xf0, 0xe6)), 9);
        break;
    }
    case 67: {   // four Canada geese afloat
        const std::array<QVector3D, 4> places{{{-0.9f, 0, 0.3f}, {0, 0, -0.4f}, {0.95f, 0, 0.1f}, {0.2f, 0, 0.9f}}};
        for (std::size_t goose = 0; goose < places.size(); ++goose) {
            const float size = 1.25f - 0.09f * static_cast<float>(goose);
            auto at = [&](float x, float y, float z) { return places.at(goose) + QVector3D(x, y, z) * size; };
            const QColor back(0x7c, 0x68, 0x54);
            const QColor black(0x1e, 0x1c, 0x1c);
            const QColor white(0xf4, 0xf0, 0xe8);
            shapes.ball(at(0, 0.09f, 0), QVector3D(0.38f, 0.17f, 0.2f) * size, back, 5, 10);
            shapes.ball(at(0.2f, 0.08f, 0), QVector3D(0.2f, 0.15f, 0.17f) * size, QColor(0xd4, 0xc4, 0xac), 4, 8);
            shapes.ball(at(-0.36f, 0.14f, 0), QVector3D(0.13f, 0.06f, 0.09f) * size, white, 3, 7);
            shapes.ball(at(-0.42f, 0.18f, 0), QVector3D(0.1f, 0.04f, 0.07f) * size, black, 3, 6);
            shapes.tube(at(0.3f, 0.15f, 0), at(0.38f, 0.52f, 0), 0.07f * size, 0.05f * size, black, 7);
            shapes.ball(at(0.41f, 0.56f, 0), QVector3D(0.1f, 0.07f, 0.065f) * size, black, 4, 8);
            shapes.ball(at(0.375f, 0.535f, 0), QVector3D(0.05f, 0.06f, 0.07f) * size, white, 3, 7);
            shapes.tube(at(0.48f, 0.55f, 0), at(0.6f, 0.53f, 0), 0.032f * size, 0.012f * size, black.lighter(150), 5);
        }
        break;
    }
    case 65: {   // a coach beside a bike, calling through a megaphone
        parkedBike(shapes, {0.2f, 0, 0.45f}, QColor(0x2f, 0x6c, 0xb0));
        const QColor jacket(0xe0, 0x54, 0x34);
        marketGoer(shapes, {-0.1f, 0, 0}, 0.0f, jacket, QColor(0x3a, 0x3c, 0x44), QColor(0xb8, 0xb4, 0xac), QColor(0xe8, 0xb8, 0x94), Doing::Still);
        shapes.tube({-0.1f, 1.4f, -0.2f}, {-0.1f, 1.42f, -0.58f}, 0.04f, 0.15f, movingWith(jacket, QColor(0xf4, 0xf0, 0xe6)), 9);
        break;
    }
    case 39:
    case 40: {   // an oleander in flower, pink or white
        const QColor leaf(0x4c, 0x7a, 0x44);
        const QColor petal = kind == 39 ? QColor(0xec, 0x74, 0x9c) : QColor(0xfa, 0xf4, 0xee);
        const std::array<std::pair<QVector3D, float>, 4> clumps{{{{0, 0.75f, 0}, 0.85f}, {{-0.65f, 0.6f, 0.15f}, 0.62f}, {{0.6f, 0.65f, -0.1f}, 0.66f}, {{0.1f, 1.35f, 0.05f}, 0.6f}}};
        for (const auto &[centre, radius] : clumps) {
            shapes.ball(centre, {radius, radius * 0.95f, radius * 0.9f}, leaf, 5, 9);
            // Heads of small flowers, five to a head.
            for (int head = 0; head < 11; ++head) {
                const float turn = 2.39996f * static_cast<float>(head) + radius * 9.0f;
                const float up = -0.2f + 0.105f * static_cast<float>(head);
                const float round = std::sqrt(1.0f - up * up);
                const QVector3D out(std::cos(turn) * round, up, std::sin(turn) * round);
                const QVector3D middle = centre + out * radius * 0.94f;
                const QVector3D aside = QVector3D::crossProduct(out, QVector3D(0.1f, 1.0f, 0.2f)).normalized();
                const QVector3D over = QVector3D::crossProduct(aside, out);
                for (int flower = 0; flower < 5; ++flower) {
                    const float round5 = 1.2566f * static_cast<float>(flower) + turn;
                    shapes.ball(middle + (aside * std::cos(round5) + over * std::sin(round5)) * 0.085f, {0.062f, 0.055f, 0.062f},
                                flower % 3 == 0 ? petal.darker(110) : flower % 3 == 1 ? petal : petal.lighter(106), 2, 5);
                }
            }
        }
        shapes.dropHidden();
        break;
    }
    case 36: {   // an agave: a rosette of thick blue-green blades
        const QColor blade(0x74, 0x9c, 0x8c);
        for (int ring = 0; ring < 3; ++ring)
            for (int leaf = 0; leaf < 8; ++leaf) {
                const float turn = static_cast<float>(leaf) * static_cast<float>(M_PI) / 4.0f + 0.4f * static_cast<float>(ring);
                const QVector3D out(std::cos(turn), 0, std::sin(turn));
                const QVector3D side(-out.z(), 0, out.x());
                const float reach = 0.95f - 0.28f * static_cast<float>(ring);
                const float tall = 0.4f + 0.36f * static_cast<float>(ring);
                const QVector3D foot = out * 0.06f;
                const QVector3D middle = out * (reach * 0.55f) + QVector3D(0, tall * 0.72f, 0);
                const QVector3D tip = out * reach + QVector3D(0, tall, 0);
                const QColor tone = leaf % 2 == 0 ? blade : blade.darker(110);
                shapes.leaf(foot - side * 0.07f, foot + side * 0.07f, middle + side * 0.12f, middle - side * 0.12f, tone);
                shapes.leaf(middle - side * 0.12f, middle + side * 0.12f, tip, tip, tone.lighter(108));
            }
        break;
    }
    case 38: {   // a glasshouse on its stone terrace
        const QColor frame(0xe8, 0xec, 0xea);
        const QColor glass(0xa8, 0xc8, 0xcc);
        shapes.box({0, -2.6f, 0}, {12.6f, 2.8f, 7.0f}, QColor(0xb4, 0xa4, 0x88));
        constexpr float kHalfLong = 6.0f;
        constexpr float kHalfDeep = 3.0f;
        constexpr float kEaves = 2.1f;
        constexpr float kRidge = 3.5f;
        constexpr int kPanes = 8;
        for (int pane = 0; pane < kPanes; ++pane) {
            const float from = -kHalfLong + 2.0f * kHalfLong * static_cast<float>(pane) / kPanes + 0.05f;
            const float to = from + 2.0f * kHalfLong / kPanes - 0.1f;
            const QColor &tone = pane % 3 == 1 ? glass.lighter(108) : glass;
            shapes.quad({to, 0.6f, -kHalfDeep}, {from, 0.6f, -kHalfDeep}, {from, kEaves, -kHalfDeep}, {to, kEaves, -kHalfDeep}, tone.darker(108));
            shapes.quad({from, 0.6f, kHalfDeep}, {to, 0.6f, kHalfDeep}, {to, kEaves, kHalfDeep}, {from, kEaves, kHalfDeep}, tone.darker(108));
            shapes.quad({to, kEaves, -kHalfDeep}, {from, kEaves, -kHalfDeep}, {from, kRidge, 0}, {to, kRidge, 0}, tone);
            shapes.quad({from, kEaves, kHalfDeep}, {to, kEaves, kHalfDeep}, {to, kRidge, 0}, {from, kRidge, 0}, tone);
        }
        for (int bar = 0; bar <= kPanes; ++bar) {
            const float x = -kHalfLong + 2.0f * kHalfLong * static_cast<float>(bar) / kPanes;
            for (const float z : {-kHalfDeep, kHalfDeep}) {
                shapes.box({x, 0.2f, z}, {0.1f, kEaves - 0.2f, 0.1f}, frame);
                shapes.tube({x, kEaves, z}, {x, kRidge, 0}, 0.05f, 0.05f, frame, 4);
            }
        }
        for (const float z : {-kHalfDeep, kHalfDeep}) {
            shapes.box({0, 0.2f, z}, {2.0f * kHalfLong, 0.4f, 0.12f}, QColor(0xd8, 0xd0, 0xbc));
            shapes.box({0, kEaves, z}, {2.0f * kHalfLong, 0.1f, 0.12f}, frame);
        }
        shapes.box({0, kRidge, 0}, {2.0f * kHalfLong, 0.1f, 0.12f}, frame);
        for (const float x : {-kHalfLong, kHalfLong}) {
            shapes.box({x, 0.2f, 0}, {0.06f, kEaves - 0.2f, 2.0f * kHalfDeep}, glass.darker(112));
            shapes.flatTriangle({x, kEaves, -kHalfDeep}, {x, kRidge, 0}, {x, kEaves, kHalfDeep}, glass.darker(112));
            shapes.flatTriangle({x, kEaves, kHalfDeep}, {x, kRidge, 0}, {x, kEaves, -kHalfDeep}, glass.darker(112));
        }
        // A bed of cut flowers along its foot.
        for (int flower = 0; flower < 22; ++flower)
            shapes.ball({-5.8f + 0.55f * static_cast<float>(flower), 0.28f, -kHalfDeep - 0.3f}, {0.24f, 0.2f, 0.18f},
                        flower % 3 == 0 ? QColor(0xe8, 0x5c, 0x74) : flower % 3 == 1 ? QColor(0xf4, 0xc8, 0x48) : QColor(0x5c, 0x90, 0x40), 3, 6);
        break;
    }
    case 30:
        marketGoer(shapes, {0, 0, 0}, 0.0f, QColor(0xd8, 0x8a, 0x3a), QColor(0x4c, 0x5a, 0x78), QColor(0x2c, 0x22, 0x1e), QColor(0x9a, 0x68, 0x48));
        break;
    case 31:
        marketGoer(shapes, {0, 0, 0}, 0.0f, QColor(0x7c, 0x4c, 0x82), QColor(0x4c, 0x5a, 0x78), QColor(0xc8, 0x92, 0x4a), QColor(0xec, 0xc0, 0x9c));
        break;
    case 32:
        marketGoer(shapes, {0, 0, 0}, 0.0f, QColor(0x3e, 0x86, 0x6a), QColor(0x6a, 0x54, 0x40), QColor(0xb4, 0xb0, 0xa8), QColor(0xe8, 0xb8, 0x94));
        break;
    case 22: {   // a rack with three road bikes
        const QColor steel(0x8c, 0x90, 0x94);
        const std::array<QColor, 3> frames{QColor(0xd0, 0x34, 0x30), QColor(0x2f, 0x6c, 0xb0), QColor(0xec, 0xec, 0xe8)};
        shapes.tube({-1.05f, 0, 0.2f}, {-1.05f, 0.75f, 0.2f}, 0.03f, 0.03f, steel, 6);
        shapes.tube({1.05f, 0, 0.2f}, {1.05f, 0.75f, 0.2f}, 0.03f, 0.03f, steel, 6);
        shapes.tube({-1.05f, 0.75f, 0.2f}, {1.05f, 0.75f, 0.2f}, 0.03f, 0.03f, steel, 6);
        for (int bike = 0; bike < 3; ++bike)
            parkedBike(shapes, {-0.35f + 0.35f * static_cast<float>(bike), 0, 0.02f - 0.26f * static_cast<float>(bike)},
                       frames.at(static_cast<std::size_t>(bike)));
        break;
    }
    case 24: {   // a 3 m length of clipped hedge, sunk a little, its shoulders rounded
        const QColor leaf(0x44, 0x78, 0x30);
        constexpr float kHalfM = 1.5f;
        shapes.box({0, -0.25f, 0}, {2.0f * kHalfM, 1.1f, 0.66f}, leaf.darker(122));
        for (const float side : {-1.0f, 1.0f}) {
            const QVector3D low(0, 0.85f, side * 0.33f);
            const QVector3D high(0, 1.05f, side * 0.18f);
            const QVector3D along(kHalfM * side, 0, 0);
            shapes.quad(low + along, low - along, high - along, high + along, leaf.lighter(108));
        }
        shapes.quad({-kHalfM, 1.05f, 0.18f}, {kHalfM, 1.05f, 0.18f}, {kHalfM, 1.05f, -0.18f}, {-kHalfM, 1.05f, -0.18f}, leaf.lighter(116));
        // Sprigs all over it and over the top, so it is leaves and not a wall.
        Dice dice(24);
        constexpr int kSprigs = 84;
        for (int sprig = 0; sprig < kSprigs; ++sprig) {
            const float side = sprig % 2 == 0 ? -1.0f : 1.0f;
            const bool top = sprig % 7 < 2;
            const float x = -kHalfM + 2.0f * kHalfM * (static_cast<float>(sprig) + dice.next()) / kSprigs;
            const QVector3D foot(x, top ? 0.98f : dice.between(0.02f, 0.86f), side * (top ? dice.between(0.0f, 0.18f) : 0.32f));
            const QVector3D points = QVector3D(dice.between(-0.7f, 0.7f), top ? 1.0f : dice.between(0.2f, 1.0f), side * dice.between(0.12f, 0.45f)).normalized();
            const QVector3D aside = QVector3D::crossProduct(points, QVector3D(0, 0.2f, side)).normalized() * dice.between(0.06f, 0.1f);
            const QVector3D tip = foot + points * dice.between(0.2f, 0.32f);
            const QVector3D middle = (foot + tip) / 2.0f;
            shapes.quad(foot, middle + aside, tip, middle - aside, sprig % 3 == 0 ? leaf.lighter(126) : sprig % 3 == 1 ? leaf.lighter(110) : leaf);
        }
        break;
    }
    case 25: {   // a chip stand: a hut on wheels, its flap up; who waits at it are props of their own
        const QColor cream(0xf6, 0xee, 0xd8);
        const QColor red(0xc4, 0x30, 0x2c);
        const QColor yellow(0xf4, 0xc4, 0x34);
        shapes.box({0, 0.35f, 0.3f}, {3.6f, 0.95f, 1.8f}, red);
        shapes.box({0, 1.3f, 0.3f}, {3.6f, 0.08f, 1.84f}, QColor(0xd8, 0xd8, 0xd4));
        shapes.box({0, 1.38f, 1.12f}, {3.6f, 1.05f, 0.16f}, cream);
        for (const float side : {-1.6f, 1.6f})
            shapes.box({side, 1.38f, 0.3f}, {0.4f, 1.05f, 1.8f}, cream);
        shapes.box({0, 2.43f, 0.3f}, {3.8f, 0.14f, 2.0f}, red);
        for (const float side : {-1.1f, 1.1f})
            shapes.tube({side, 0.3f, -0.62f}, {side, 0.3f, 1.2f}, 0.3f, 0.3f, QColor(0x26, 0x26, 0x28), 10);
        constexpr int kStripes = 8;
        for (int at = 0; at < kStripes; ++at) {
            const float from = -1.8f + 0.45f * static_cast<float>(at);
            shapes.quad({from, 2.3f, -1.5f}, {from + 0.45f, 2.3f, -1.5f}, {from + 0.45f, 2.5f, -0.6f}, {from, 2.5f, -0.6f}, at % 2 == 0 ? yellow : cream);
            shapes.quad({from, 2.12f, -1.51f}, {from + 0.45f, 2.12f, -1.51f}, {from + 0.45f, 2.3f, -1.5f}, {from, 2.3f, -1.5f},
                        (at % 2 == 0 ? yellow : cream).darker(108));
        }
        // On the roof its sign: a paper cone of chips.
        shapes.tube({0, 2.57f, 0.1f}, {0, 3.35f, 0.1f}, 0.06f, 0.34f, cream, 8);
        for (int chip = 0; chip < 9; ++chip) {
            const float turn = static_cast<float>(chip) * 2.4f;
            const float out = chip == 0 ? 0.0f : 0.2f;
            const QVector3D foot(std::cos(turn) * out, 3.2f, 0.1f + std::sin(turn) * out);
            shapes.tube(foot, foot + QVector3D(std::cos(turn) * 0.1f, 0.42f + 0.05f * static_cast<float>(chip % 3), std::sin(turn) * 0.1f), 0.055f, 0.05f, yellow, 4);
        }
        marketGoer(shapes, {0.4f, 0.45f, 0.35f}, 0.0f, QColor(0xf0, 0xf0, 0xec), QColor(0x3a, 0x3c, 0x44), QColor(0x6a, 0x44, 0x28), QColor(0xe8, 0xb8, 0x94));
        break;
    }
    case 26:
    case 29: {   // two stand over their beers at a barrel
        const QColor beer(0xe8, 0xa8, 0x30);
        shapes.tube({0, 0, 0}, {0, 0.5f, 0}, 0.27f, 0.34f, wood, 12);
        shapes.tube({0, 0.5f, 0}, {0, 1.0f, 0}, 0.34f, 0.27f, wood, 12);
        for (const float hoop : {0.14f, 0.82f})
            shapes.tube({0, hoop, 0}, {0, hoop + 0.06f, 0}, 0.31f, 0.315f, QColor(0x3c, 0x3c, 0x3e), 12);
        shapes.tube({0, 1.0f, 0}, {0, 1.05f, 0}, 0.42f, 0.42f, darkWood, 12);
        for (const float side : {-0.2f, 0.0f, 0.2f}) {
            const QVector3D glass(side, 1.05f, side == 0.0f ? 0.18f : -0.08f);
            shapes.tube(glass, glass + QVector3D(0, 0.16f, 0), 0.045f, 0.055f, beer, 6);
            shapes.tube(glass + QVector3D(0, 0.16f, 0), glass + QVector3D(0, 0.2f, 0), 0.056f, 0.05f, QColor(0xfa, 0xf6, 0xea), 6);
        }
        const bool first = kind == 26;
        marketGoer(shapes, {-0.72f, 0, 0.1f}, -static_cast<float>(M_PI) / 2.0f, first ? QColor(0xf0, 0xc8, 0x30) : QColor(0x9c, 0x3c, 0x44),
                   first ? QColor(0x3c, 0x46, 0x5c) : QColor(0x50, 0x5a, 0x4c), first ? QColor(0x3a, 0x28, 0x1c) : QColor(0xb8, 0xb4, 0xac),
                   first ? QColor(0xe8, 0xb8, 0x94) : QColor(0xec, 0xc0, 0x9c));
        marketGoer(shapes, {0.72f, 0, 0.05f}, static_cast<float>(M_PI) / 2.0f, first ? QColor(0x2f, 0x6e, 0x5c) : QColor(0x4a, 0x6c, 0xa8),
                   first ? QColor(0x54, 0x50, 0x4c) : QColor(0x3a, 0x3c, 0x44), first ? QColor(0xcc, 0xa4, 0x60) : QColor(0x2c, 0x22, 0x1e),
                   first ? QColor(0xec, 0xc0, 0x9c) : QColor(0x8c, 0x5c, 0x40));
        break;
    }
    case 27: {   // a window box of geraniums along x, spilling over its front (+z); prop.vert gives the blooms their colour
        const QColor wood(0x6a, 0x48, 0x30), leaf(0x42, 0x72, 0x30);
        constexpr float kHalfM = 0.6f;
        shapes.box({0, 0, 0}, {2.0f * kHalfM, 0.19f, 0.24f}, wood);
        shapes.box({0, 0.16f, 0}, {2.0f * kHalfM + 0.05f, 0.05f, 0.28f}, wood.lighter(118));
        Dice dice(27U);
        for (int clump = 0; clump < 6; ++clump) {
            const float x = -0.5f + 0.2f * static_cast<float>(clump);
            shapes.ball({x, 0.27f + 0.03f * static_cast<float>(clump % 2), 0.02f}, {0.15f, 0.13f, 0.15f}, clump % 2 == 0 ? leaf : leaf.lighter(116), 2, 6);
            // Leaves hanging over the edge.
            const QVector3D stem(x + 0.05f, 0.23f, 0.12f), tip(x + dice.between(-0.05f, 0.12f), dice.between(0.0f, 0.1f), 0.19f);
            shapes.leaf(stem, (stem + tip) / 2.0f + QVector3D(0.045f, 0.01f, 0.02f), tip, (stem + tip) / 2.0f + QVector3D(-0.045f, 0.01f, 0.02f), leaf.lighter(108));
        }
        constexpr int kBlooms = 20;
        constexpr int kPetals = 10;   // the paint's alpha
        for (int bloom = 0; bloom < kBlooms; ++bloom) {
            const float x = -0.58f + 1.16f * (static_cast<float>(bloom) + dice.between(0.2f, 0.8f)) / kBlooms;
            const int row = bloom % 3;
            const float size = dice.between(0.045f, 0.068f);
            QColor paint = QColor::fromHsl(0, 0, static_cast<int>(dice.between(205.0f, 255.0f)));
            paint.setAlpha(kPetals);
            shapes.ball({x, (row == 0 ? 0.43f : row == 1 ? 0.36f : 0.27f) + dice.between(-0.02f, 0.03f), row == 0 ? -0.01f : row == 1 ? 0.11f : 0.165f},
                        {size, size * 0.85f, size}, paint, 2, 5);
        }
        break;
    }
    case 28: {   // a red post box on its foot
        const QColor red(0xc8, 0x28, 0x2c);
        shapes.box({0, 0, 0}, {0.12f, 0.75f, 0.12f}, QColor(0x50, 0x52, 0x56));
        shapes.box({0, 0.75f, 0}, {0.5f, 0.62f, 0.38f}, red);
        shapes.dome({0, 1.37f, 0}, {0.25f, 0.1f, 0.19f}, red.lighter(112), 2, 8);
        shapes.box({0, 1.2f, -0.195f}, {0.34f, 0.05f, 0.02f}, QColor(0x2a, 0x1c, 0x1c));
        shapes.box({0, 0.88f, -0.195f}, {0.26f, 0.2f, 0.02f}, QColor(0xf2, 0xee, 0xe6));
        break;
    }
    default: {   // a 3 m length of dry stone wall, sunk a little
        const std::array<QColor, 4> tones{QColor(0x9c, 0x98, 0x8e), QColor(0x8a, 0x87, 0x7e), QColor(0xaa, 0xa5, 0x98), QColor(0x7e, 0x7c, 0x74)};
        constexpr int kCourses = 4;
        constexpr float kCourseM = 0.21f;
        for (int course = 0; course < kCourses; ++course) {
            float x = -1.5f;
            int block = 0;
            while (x < 1.49f) {
                const float wide = std::min(1.5f - x, 0.24f + 0.13f * static_cast<float>((course * 5 + block * 3 + block * course) % 5));
                const float deep = 0.5f - 0.05f * static_cast<float>(course) + 0.03f * static_cast<float>((block + course) % 3);
                shapes.box({x + wide / 2.0f, static_cast<float>(course) * kCourseM - 0.12f, 0}, {wide - 0.02f, kCourseM - 0.015f + (course == kCourses - 1 ? 0.05f * static_cast<float>((block * 7) % 4) : 0.0f), deep},
                           tones.at(static_cast<std::size_t>((course * 3 + block * 5) % 4)));
                x += wide;
                ++block;
            }
        }
        shapes.box({0, 0.0f, 0}, {3.0f, 0.68f, 0.3f}, QColor(0x56, 0x54, 0x4e));   // the dark between the stones
        break;
    }
    }
}

} // namespace

namespace {

// Eight racehorses at the gallop, their jockeys up, each running along +x: a
// paint's alpha is 8 times the horse and what moves (0 its body, 1 to 4 its
// legs), and prop.vert runs them round the track.
void raceHorses(Builder &shapes)
{
    struct Runner {
        QColor coat, mane, silks, sleeves, cap;
        float x, z;   // prop.vert knows them too
    };
    const std::array<Runner, 8> runners{{{QColor(0x6e, 0x40, 0x26), QColor(0x22, 0x1a, 0x18), QColor(0xd8, 0x2c, 0x34), QColor(0xf6, 0xf2, 0xe8), QColor(0xd8, 0x2c, 0x34), 6.0f, -3.4f},
                                         {QColor(0x9c, 0x56, 0x2c), QColor(0x8a, 0x48, 0x24), QColor(0x2a, 0x62, 0xb0), QColor(0xf4, 0xc8, 0x2c), QColor(0xf4, 0xc8, 0x2c), 4.6f, -0.6f},
                                         {QColor(0xc4, 0xc0, 0xba), QColor(0x8c, 0x88, 0x84), QColor(0x2c, 0x8a, 0x50), QColor(0x2c, 0x8a, 0x50), QColor(0xf6, 0xf2, 0xe8), 1.8f, -2.6f},
                                         {QColor(0x3a, 0x28, 0x20), QColor(0x18, 0x14, 0x14), QColor(0xf2, 0x86, 0xb0), QColor(0x34, 0x30, 0x40), QColor(0xf2, 0x86, 0xb0), 0.4f, 0.6f},
                                         {QColor(0x82, 0x4c, 0x2c), QColor(0x24, 0x1c, 0x1a), QColor(0xf4, 0xc8, 0x2c), QColor(0xf4, 0xc8, 0x2c), QColor(0x3c, 0x3a, 0x44), -3.4f, -1.6f},
                                         {QColor(0x5c, 0x34, 0x20), QColor(0x1e, 0x18, 0x16), QColor(0xf6, 0xf2, 0xe8), QColor(0xd8, 0x2c, 0x34), QColor(0x2a, 0x62, 0xb0), -4.8f, 1.4f},
                                         {QColor(0xa8, 0x62, 0x34), QColor(0xd8, 0xc0, 0x94), QColor(0x7a, 0x3c, 0x9c), QColor(0xf6, 0xf2, 0xe8), QColor(0x7a, 0x3c, 0x9c), -6.6f, -3.0f},
                                         {QColor(0x4a, 0x30, 0x24), QColor(0x1a, 0x16, 0x16), QColor(0xf0, 0x7c, 0x28), QColor(0x20, 0x20, 0x28), QColor(0xf0, 0x7c, 0x28), -9.6f, -0.4f}}};
    const QColor breeches(0xf8, 0xf6, 0xf0), skin(0xe8, 0xb8, 0x94), boots(0x20, 0x1c, 0x1c), dark(0x1c, 0x18, 0x18);
    for (std::size_t horse = 0; horse < runners.size(); ++horse) {
        const Runner &runner = runners.at(horse);
        auto paint = [&](QColor colour, int part = 0) {
            colour.setAlpha(8 * static_cast<int>(horse) + part);
            return colour;
        };
        auto at = [&](float x, float y, float z) { return QVector3D(runner.x + x, y, runner.z + z); };
        const QColor coat = paint(runner.coat);
        const QColor mane = paint(runner.mane);
        // Quarters, barrel and chest, the belly tucked up.
        shapes.ball(at(-0.62f, 1.3f, 0), {0.42f, 0.35f, 0.29f}, coat, 7, 10);
        shapes.tube(at(-0.6f, 1.28f, 0), at(0.42f, 1.24f, 0), 0.29f, 0.31f, coat, 10);
        shapes.ball(at(0.46f, 1.26f, 0), {0.36f, 0.36f, 0.27f}, coat, 7, 10);
        // Neck stretched forward, the head in line.
        shapes.tube(at(0.56f, 1.36f, 0), at(1.22f, 1.74f, 0), 0.24f, 0.12f, coat, 8);
        shapes.ball(at(1.26f, 1.76f, 0), {0.16f, 0.14f, 0.1f}, coat, 5, 8);
        shapes.tube(at(1.28f, 1.75f, 0), at(1.68f, 1.52f, 0), 0.115f, 0.065f, coat, 7);
        shapes.ball(at(1.69f, 1.51f, 0), {0.075f, 0.07f, 0.065f}, paint(runner.coat.darker(150)), 4, 7);
        for (const float side : {-1.0f, 1.0f}) {
            shapes.cone(at(1.18f, 1.85f, side * 0.06f), 0.04f, 0.14f, coat, 4);
            shapes.ball(at(1.4f, 1.72f, side * 0.085f), {0.03f, 0.03f, 0.02f}, paint(dark), 3, 5);
        }
        shapes.leaf(at(0.5f, 1.6f, 0), at(1.16f, 1.86f, 0), at(1.02f, 1.98f, 0), at(0.4f, 1.76f, 0), mane);
        shapes.tube(at(-0.98f, 1.42f, 0), at(-1.36f, 1.4f, 0), 0.06f, 0.09f, mane, 6);
        shapes.tube(at(-1.36f, 1.4f, 0), at(-1.78f, 1.16f, 0), 0.09f, 0.015f, mane, 6);
        // Legs: two in front, two behind.
        for (int leg = 0; leg < 4; ++leg) {
            const bool hind = leg > 1;
            const float x = hind ? -0.72f : 0.52f;
            const float z = leg % 2 == 0 ? -0.14f : 0.14f;
            shapes.tube(at(x, 1.2f, z), at(x + (hind ? -0.1f : 0.03f), 0.62f, z), hind ? 0.16f : 0.12f, 0.06f, paint(runner.coat, 1 + leg), 6);
            shapes.tube(at(x + (hind ? -0.1f : 0.03f), 0.62f, z), at(x, 0.1f, z), 0.055f, 0.04f, paint(horse % 2 == 0 ? runner.mane : runner.coat, 1 + leg), 5);
            shapes.tube(at(x, 0.0f, z), at(x, 0.12f, z), 0.07f, 0.05f, paint(dark, 1 + leg), 6);
        }
        // The jockey, crouched over the withers, up out of the saddle.
        shapes.box(at(-0.02f, 1.55f, 0), {0.5f, 0.07f, 0.5f}, paint(runner.cap.lighter(110)));
        for (const float side : {-1.0f, 1.0f}) {
            shapes.tube(at(-0.16f, 1.92f, side * 0.1f), at(0.2f, 1.66f, side * 0.27f), 0.1f, 0.075f, paint(breeches), 6);
            shapes.tube(at(0.2f, 1.66f, side * 0.27f), at(-0.08f, 1.38f, side * 0.31f), 0.065f, 0.05f, paint(boots), 6);
            shapes.tube(at(0.36f, 2.05f, side * 0.18f), at(0.66f, 1.78f, side * 0.13f), 0.065f, 0.05f, paint(runner.sleeves), 5);
            shapes.ball(at(0.7f, 1.76f, side * 0.11f), {0.055f, 0.05f, 0.05f}, paint(skin), 3, 6);
        }
        shapes.tube(at(-0.18f, 1.98f, 0), at(0.4f, 2.1f, 0), 0.19f, 0.2f, paint(runner.silks), 8);
        shapes.ball(at(0.58f, 2.24f, 0), {0.16f, 0.17f, 0.15f}, paint(skin), 5, 8);
        shapes.dome(at(0.57f, 2.27f, 0), {0.19f, 0.18f, 0.18f}, paint(runner.cap), 4, 8);
        shapes.box(at(0.76f, 2.28f, 0), {0.16f, 0.03f, 0.2f}, paint(runner.cap.darker(112)));
    }
}

// Six metres of a racecourse's running rail along x: white, on posts leaning in under it.
void runningRail(Builder &shapes)
{
    const QColor white(0xfa, 0xfa, 0xf6);
    shapes.tube({-3.05f, 1.15f, 0}, {3.05f, 1.15f, 0}, 0.085f, 0.085f, white, 6);
    for (const float x : {-1.5f, 1.5f})
        shapes.tube({x, -0.2f, 0.45f}, {x, 1.12f, 0}, 0.05f, 0.05f, white, 5);
}

// Three cross-country skiers in file, each gliding along +x: a paint's alpha
// is 8 times the skier and what moves (0 the body, 1 and 2 the legs and skis,
// 3 and 4 the arms and poles), as raceHorses.
void skiers(Builder &shapes)
{
    struct Skier {
        QColor jacket, tights, hat, skin;
        float x;   // prop.vert knows it too
    };
    const std::array<Skier, 3> party{{{QColor(0xe0, 0x3c, 0x34), QColor(0x2a, 0x2e, 0x3e), QColor(0xf4, 0xf0, 0xe6), QColor(0xec, 0xc0, 0x9c), 5.0f},
                                      {QColor(0x2a, 0x86, 0xc4), QColor(0x34, 0x3c, 0x52), QColor(0xf2, 0xb8, 0x34), QColor(0x8c, 0x5a, 0x3c), 0.6f},
                                      {QColor(0xf0, 0xa0, 0x2c), QColor(0x3c, 0x30, 0x4c), QColor(0xc8, 0x3c, 0x64), QColor(0xe2, 0xb0, 0x8c), -4.4f}}};
    const QColor boot(0x24, 0x24, 0x2a), pole(0x44, 0x48, 0x54), ski(0xe8, 0x54, 0x3c);
    for (std::size_t which = 0; which < party.size(); ++which) {
        const Skier &skier = party.at(which);
        auto paint = [&](QColor colour, int part = 0) {
            colour.setAlpha(8 * static_cast<int>(which) + part);
            return colour;
        };
        auto at = [&](float x, float y, float z) { return QVector3D(skier.x + x, y, z); };
        for (const int side : {0, 1}) {
            const float z = side == 0 ? -0.13f : 0.13f;
            shapes.tube(at(-0.02f, 0.84f, z * 0.85f), at(0.1f, 0.46f, z), 0.095f, 0.07f, paint(skier.tights, 1 + side), 7);
            shapes.tube(at(0.1f, 0.46f, z), at(0.0f, 0.12f, z), 0.07f, 0.055f, paint(skier.tights, 1 + side), 7);
            shapes.box(at(0.05f, 0.04f, z), {0.3f, 0.12f, 0.1f}, paint(boot, 1 + side));
            shapes.box(at(0.08f, 0.0f, z), {1.85f, 0.035f, 0.07f}, paint(ski, 1 + side));
            shapes.tube(at(1.0f, 0.02f, z), at(1.16f, 0.13f, z), 0.035f, 0.02f, paint(ski, 1 + side), 5);
            const float out = side == 0 ? -1.0f : 1.0f;
            shapes.tube(at(0.24f, 1.3f, out * 0.2f), at(0.42f, 1.02f, out * 0.26f), 0.065f, 0.055f, paint(skier.jacket.darker(108), 3 + side), 6);
            shapes.tube(at(0.42f, 1.02f, out * 0.26f), at(0.62f, 1.08f, out * 0.26f), 0.055f, 0.05f, paint(skier.jacket.darker(108), 3 + side), 6);
            shapes.ball(at(0.65f, 1.09f, out * 0.26f), {0.06f, 0.06f, 0.06f}, paint(boot, 3 + side), 4, 6);
            shapes.tube(at(0.66f, 1.16f, out * 0.26f), at(0.16f, 0.02f, out * 0.32f), 0.014f, 0.012f, paint(pole, 3 + side), 4);
        }
        // Leaning into it.
        shapes.tube(at(-0.05f, 0.8f, 0), at(0.24f, 1.36f, 0), 0.19f, 0.18f, paint(skier.jacket), 9);
        shapes.ball(at(-0.05f, 0.82f, 0), {0.18f, 0.16f, 0.18f}, paint(skier.tights), 5, 8);
        shapes.ball(at(0.34f, 1.57f, 0), {0.17f, 0.18f, 0.16f}, paint(skier.skin), 6, 9);
        shapes.dome(at(0.32f, 1.6f, 0), {0.19f, 0.2f, 0.185f}, paint(skier.hat), 4, 9);
        shapes.ball(at(0.3f, 1.81f, 0), {0.06f, 0.06f, 0.06f}, paint(skier.hat.darker(115)), 4, 6);
        shapes.tube(at(0.25f, 1.36f, 0), at(0.29f, 1.45f, 0), 0.15f, 0.13f, paint(skier.hat), 7);
    }
}

// The snowplough waiting in a lay-by, facing +x, its blade up front, its beacon lit (prop.vert).
void snowplough(Builder &shapes)
{
    const QColor orange(0xee, 0x7c, 0x1e), dark(0x2a, 0x2c, 0x32), steel(0x9c, 0xa2, 0xaa), glass(0x3c, 0x54, 0x66), blade(0xf2, 0xc2, 0x2e);
    for (const float x : {-2.5f, -1.2f, 2.1f})
        for (const float z : {-0.98f, 0.98f}) {
            shapes.tube({x, 0.52f, z - 0.17f}, {x, 0.52f, z + 0.17f}, 0.52f, 0.52f, dark, 12);
            shapes.tube({x, 0.52f, z - 0.19f}, {x, 0.52f, z + 0.19f}, 0.24f, 0.24f, steel, 8);
        }
    shapes.box({-0.3f, 0.62f, 0}, {6.4f, 0.3f, 1.1f}, dark);
    // The cab, and the hopper of grit behind it.
    shapes.box({2.05f, 0.85f, 0}, {1.9f, 1.15f, 2.3f}, orange);
    shapes.box({1.95f, 2.0f, 0}, {1.6f, 0.85f, 2.2f}, orange);
    shapes.box({2.77f, 2.05f, 0}, {0.06f, 0.7f, 1.95f}, glass);
    for (const float side : {-1.0f, 1.0f}) {
        shapes.box({2.1f, 2.08f, side * 1.11f}, {1.0f, 0.62f, 0.05f}, glass);
        shapes.box({3.02f, 1.2f, side * 0.85f}, {0.08f, 0.22f, 0.3f}, QColor(0xfb, 0xf4, 0xd8));
        shapes.box({2.98f, 2.1f, side * 1.35f}, {0.08f, 0.45f, 0.22f}, dark);
        shapes.quad({0.95f, 2.55f, side * 1.2f}, {-3.3f, 2.55f, side * 1.2f}, {-2.9f, 1.0f, side * 0.6f}, {0.6f, 1.0f, side * 0.6f}, orange.darker(108));
        shapes.quad({-2.9f, 1.0f, side * 0.6f}, {-3.3f, 2.55f, side * 1.2f}, {0.95f, 2.55f, side * 1.2f}, {0.6f, 1.0f, side * 0.6f}, orange.darker(108));
    }
    shapes.leaf({0.95f, 2.55f, -1.2f}, {0.95f, 2.55f, 1.2f}, {0.6f, 1.0f, 0.6f}, {0.6f, 1.0f, -0.6f}, orange.darker(115));
    shapes.leaf({-3.3f, 2.55f, -1.2f}, {-3.3f, 2.55f, 1.2f}, {-2.9f, 1.0f, 0.6f}, {-2.9f, 1.0f, -0.6f}, orange.darker(115));
    shapes.box({-1.15f, 2.3f, 0}, {4.1f, 0.2f, 2.2f}, QColor(0xa8, 0x90, 0x70));
    shapes.box({-3.35f, 0.9f, 0}, {0.08f, 0.9f, 1.6f}, QColor(0xd8, 0x34, 0x2c));
    // The blade, set aslant, throwing to the right; the snow it has pushed there.
    constexpr int kPanels = 5;
    for (int panel = 0; panel < kPanels; ++panel) {
        const float z = -1.6f + 0.8f * static_cast<float>(panel);
        shapes.box({4.05f - 0.16f * z, 0.08f, z}, {0.12f, 1.05f, 0.84f}, panel % 2 == 0 ? blade : dark);
        shapes.box({4.2f - 0.16f * z, 0.02f, z}, {0.22f, 0.22f, 0.84f}, steel);
    }
    shapes.box({3.45f, 0.5f, 0}, {1.1f, 0.18f, 0.7f}, dark);
    const QColor snow(0xf4, 0xf7, 0xfc);
    shapes.ball({4.75f, 0.1f, 0.9f}, {0.7f, 0.55f, 1.2f}, snow, 5, 9);
    shapes.ball({4.6f, 0.0f, 1.9f}, {0.9f, 0.75f, 0.9f}, snow, 5, 9);
    // Told from the rest by its colour: the beacon.
    shapes.tube({1.95f, 2.85f, 0}, {1.95f, 3.1f, 0}, 0.16f, 0.14f, QColor(0xff, 0x9a, 0x10), 8);
}

// The lodge's windows, lit from inside, just proud of its walls (GpuShapes' lodge()).
void lodgeWindows(Builder &shapes)
{
    const QColor lit(0xff, 0xc8, 0x5c);
    constexpr float kFrontZ = 7.25f;
    shapes.flatTriangle({-4.2f, 6.55f, kFrontZ}, {4.2f, 6.55f, kFrontZ}, {0, 10.5f, kFrontZ}, lit);
    for (const float side : {-1.0f, 1.0f})
        shapes.box({side * 2.6f, 3.0f, kFrontZ - 0.02f}, {2.6f, 2.8f, 0.08f}, lit);
    for (const float x : {-10.2f, -7.4f, 7.4f, 10.2f}) {
        shapes.box({x, 3.62f, 5.07f}, {1.26f, 1.46f, 0.3f}, lit);
        shapes.box({x, 0.8f, 4.97f}, {1.3f, 1.2f, 0.2f}, lit);
    }
}

// Smoke from a chimney: the fire's puffs (prop.vert), which rise from the prop's own height above the ground.
void chimneySmoke(Builder &shapes)
{
    for (int puff = 0; puff < 9; ++puff)
        shapes.ball({0, 10.0f + static_cast<float>(puff), 0}, {0.3f, 0.3f, 0.3f}, QColor(0xc4, 0xc8, 0xd0), 4, 7);
}

// A horse and carriage at the trot, facing +x: the coachman in a top hat, two under the hood. What moves is told
// by its paint's alpha (prop.vert): 1 to 4 the legs, 5 the horse, 6 its head, 7 its tail, 8 and 9 the wheels.
void horseCarriage(Builder &shapes)
{
    const QColor coat(0xf0, 0xea, 0xe0), mane(0xd8, 0xce, 0xc0), harness(0x2a, 0x22, 0x20), paintwork(0x9c, 0x1e, 0x2c), trim(0xe8, 0xbc, 0x4c),
        hood(0x2a, 0x26, 0x2e), cushion(0x5c, 0x18, 0x24);
    constexpr float kHorseX = 2.2f;   // prop.vert knows it too
    enum Part : std::uint8_t { FrontLeft = 1, FrontRight, HindLeft, HindRight, Horse, Head, Tail, FrontWheel, RearWheel };
    auto at = [&](float x, float y, float z) { return QVector3D(kHorseX + x, y, z); };
    auto paint = [](QColor colour, int part) {
        colour.setAlpha(part);
        return colour;
    };
    // Quarters, barrel, chest and shoulder.
    shapes.ball(at(-0.6f, 1.33f, 0), {0.44f, 0.37f, 0.32f}, paint(coat, Horse), 8, 12);
    shapes.tube(at(-0.6f, 1.29f, 0), at(-0.05f, 1.25f, 0), 0.325f, 0.35f, paint(coat, Horse), 12);
    shapes.tube(at(-0.05f, 1.25f, 0), at(0.42f, 1.27f, 0), 0.35f, 0.325f, paint(coat, Horse), 12);
    shapes.ball(at(0.44f, 1.3f, 0), {0.36f, 0.39f, 0.3f}, paint(coat, Horse), 8, 12);
    // The neck arched, carried high.
    shapes.tube(at(0.5f, 1.42f, 0), at(0.84f, 1.86f, 0), 0.26f, 0.175f, paint(coat, Head), 10);
    shapes.tube(at(0.84f, 1.86f, 0), at(1.02f, 2.14f, 0), 0.175f, 0.13f, paint(coat, Head), 10);
    shapes.ball(at(0.84f, 1.86f, 0), {0.175f, 0.175f, 0.17f}, paint(coat, Head), 5, 9);
    for (int lock = 0; lock < 6; ++lock) {
        const float share = static_cast<float>(lock) / 5.0f;
        shapes.ball(at(0.4f + 0.5f * share, 1.7f + 0.53f * share, 0.015f), {0.12f, 0.15f, 0.06f}, paint(mane, Head), 4, 7);
    }
    shapes.ball(at(1.06f, 2.15f, 0), {0.17f, 0.15f, 0.125f}, paint(coat, Head), 6, 9);
    shapes.tube(at(1.1f, 2.14f, 0), at(1.4f, 1.83f, 0), 0.135f, 0.085f, paint(coat, Head), 9);
    shapes.ball(at(1.41f, 1.81f, 0), {0.095f, 0.09f, 0.085f}, paint(QColor(0xb4, 0xa2, 0x9c), Head), 5, 8);
    shapes.ball(at(1.05f, 2.29f, 0), {0.11f, 0.06f, 0.05f}, paint(mane, Head), 4, 6);   // its forelock
    for (const float side : {-1.0f, 1.0f}) {
        shapes.cone(at(0.99f, 2.24f, side * 0.075f), 0.045f, 0.17f, paint(coat, Head), 5);
        shapes.ball(at(1.17f, 2.12f, side * 0.11f), {0.032f, 0.036f, 0.022f}, paint(harness, Head), 4, 6);
        shapes.box(at(1.11f, 2.06f, side * 0.135f), {0.12f, 0.13f, 0.02f}, paint(harness, Head));   // a blinker
        shapes.tube(at(1.04f, 2.26f, side * 0.1f), at(1.32f, 1.86f, side * 0.105f), 0.014f, 0.014f, paint(harness, Head), 4);
    }
    shapes.tube(at(1.27f, 1.92f, 0), at(1.3f, 1.965f, 0), 0.118f, 0.112f, paint(harness, Head), 9);   // the noseband
    shapes.tube(at(1.02f, 2.29f, 0), at(1.02f, 2.36f, 0), 0.02f, 0.02f, paint(trim, Head), 5);
    shapes.ball(at(1.0f, 2.48f, 0), {0.07f, 0.15f, 0.07f}, paint(QColor(0xe0, 0x2c, 0x38), Head), 6, 8);   // a red plume
    // The tail, held out and falling.
    shapes.tube(at(-0.98f, 1.5f, 0), at(-1.18f, 1.36f, 0), 0.075f, 0.1f, paint(mane, Tail), 7);
    shapes.tube(at(-1.18f, 1.36f, 0), at(-1.26f, 0.72f, 0), 0.1f, 0.03f, paint(mane, Tail), 7);
    for (int leg = 0; leg < 4; ++leg) {
        const bool hind = leg > 1;
        const float x = hind ? -0.66f : 0.5f;
        const float z = leg % 2 == 0 ? -0.17f : 0.17f;
        const float hock = hind ? -0.1f : 0.0f;
        const int part = 1 + leg;
        shapes.body({{at(x + hock * 0.5f, 0.12f, z), 0.05f, 0.05f}, {at(x + hock * 0.8f, 0.34f, z), 0.045f, 0.045f}, {at(x + hock, 0.58f, z), 0.07f, 0.06f},
                     {at(x + hock * 0.5f, 0.76f, z), 0.085f, 0.07f}, {at(x, 1.0f, z), hind ? 0.18f : 0.13f, 0.105f}, {at(x, 1.24f, z), hind ? 0.2f : 0.15f, 0.12f}},
                    paint(coat, part), 8);
        shapes.tube(at(x + hock * 0.5f, 0.13f, z), at(x + hock * 0.5f, 0.24f, z), 0.058f, 0.05f, paint(QColor(0xf6, 0xf2, 0xea), part), 7);
        shapes.tube(at(x + hock * 0.3f, 0.0f, z), at(x + hock * 0.5f, 0.13f, z), 0.085f, 0.058f, paint(harness, part), 8);
    }
    // Collar, saddle and girth, traces, shafts and reins.
    shapes.tube(at(0.48f, 1.32f, 0), at(0.545f, 1.41f, 0), 0.385f, 0.355f, paint(harness, Horse), 12);
    shapes.tube(at(0.503f, 1.352f, 0), at(0.522f, 1.378f, 0), 0.386f, 0.378f, paint(trim, Horse), 12);
    shapes.tube(at(-0.02f, 1.255f, 0), at(0.1f, 1.258f, 0), 0.362f, 0.362f, paint(harness, Horse), 12);
    shapes.ball(at(0.04f, 1.63f, 0), {0.08f, 0.05f, 0.09f}, paint(trim, Horse), 4, 7);
    for (const float side : {-1.0f, 1.0f}) {
        shapes.tube(at(0.62f, 1.14f, side * 0.44f), at(-0.8f, 1.02f, side * 0.45f), 0.03f, 0.035f, paint(paintwork, Horse), 6);
        shapes.tube(at(-0.8f, 1.02f, side * 0.45f), {0.0f, 0.72f, side * 0.4f}, 0.035f, 0.035f, paintwork, 6);
        shapes.tube(at(1.28f, 1.9f, side * 0.11f), at(0.04f, 1.68f, side * 0.1f), 0.01f, 0.01f, paint(harness, Horse), 3);
        shapes.tube(at(0.04f, 1.68f, side * 0.1f), {-0.16f, 1.56f, side * 0.15f}, 0.01f, 0.01f, harness, 3);
    }
    // Spoked wheels, small in front, a fender over each.
    auto spoked = [&](float x, float radius, float z, int part) {
        constexpr int kSpokes = 12;
        const QVector3D hub(x, radius, z);
        auto rim = [&](int number, float reach) {
            const float turn = static_cast<float>(number) * 2.0f * static_cast<float>(M_PI) / kSpokes;
            return hub + QVector3D(std::cos(turn) * reach, std::sin(turn) * reach, 0);
        };
        for (int spoke = 0; spoke < kSpokes; ++spoke) {
            shapes.tube(rim(spoke, radius - 0.025f), rim(spoke + 1, radius - 0.025f), 0.034f, 0.034f, paint(harness, part), 5);
            shapes.tube(hub, rim(spoke, radius - 0.03f), 0.024f, 0.017f, paint(trim, part), 4);
        }
        shapes.tube(hub - QVector3D(0, 0, 0.08f), hub + QVector3D(0, 0, 0.08f), 0.075f, 0.075f, paint(paintwork, part), 8);
        constexpr int kFenderPieces = 5;
        auto fender = [&](int number, float across) {
            const float turn = static_cast<float>(M_PI) * (0.14f + 0.72f * static_cast<float>(number) / kFenderPieces);
            return hub + QVector3D(std::cos(turn) * (radius + 0.08f), std::sin(turn) * (radius + 0.08f), across);
        };
        for (int piece = 0; piece < kFenderPieces; ++piece)
            shapes.leaf(fender(piece, -0.1f), fender(piece, 0.1f), fender(piece + 1, 0.1f), fender(piece + 1, -0.1f), harness);
    };
    for (const float z : {-0.74f, 0.74f}) {
        spoked(-0.35f, 0.42f, z, FrontWheel);
        spoked(-2.15f, 0.56f, z, RearWheel);
        shapes.tube({-2.6f, 0.62f, z * 0.72f}, {-1.75f, 0.62f, z * 0.72f}, 0.03f, 0.03f, harness, 5);   // the springs
    }
    shapes.tube({-0.35f, 0.42f, -0.74f}, {-0.35f, 0.42f, 0.74f}, 0.035f, 0.035f, harness, 6);
    shapes.tube({-2.15f, 0.56f, -0.74f}, {-2.15f, 0.56f, 0.74f}, 0.035f, 0.035f, harness, 6);
    shapes.box({-1.2f, 0.56f, 0}, {2.3f, 0.09f, 0.5f}, harness);
    // The tub, curved like a boat, gold along its edge, a door in its side.
    shapes.body({{QVector3D(-1.72f, 0.6f, 0), 0.52f, 0.36f}, {QVector3D(-1.72f, 0.7f, 0), 0.76f, 0.52f}, {QVector3D(-1.74f, 0.92f, 0), 0.9f, 0.6f}, {QVector3D(-1.76f, 1.18f, 0), 0.97f, 0.63f}}, paintwork, 18);
    shapes.body({{QVector3D(-1.76f, 1.16f, 0), 0.995f, 0.655f}, {QVector3D(-1.76f, 1.21f, 0), 0.995f, 0.655f}}, trim, 18);
    shapes.body({{QVector3D(-1.76f, 1.17f, 0), 0.92f, 0.58f}, {QVector3D(-1.76f, 1.235f, 0), 0.92f, 0.58f}}, cushion, 18);
    for (const float side : {-1.0f, 1.0f}) {
        for (const float x : {-1.93f, -1.5f})
            shapes.tube({x, 0.78f, side * 0.585f}, {x, 1.16f, side * 0.645f}, 0.012f, 0.012f, trim, 4);
        shapes.box({-1.6f, 0.4f, side * 0.62f}, {0.3f, 0.03f, 0.2f}, harness);   // its step
        // Lamps by the coachman.
        shapes.box({-0.62f, 1.2f, side * 0.56f}, {0.13f, 0.2f, 0.13f}, QColor(0xfc, 0xec, 0xb0));
        shapes.pyramid({-0.62f, 1.4f, side * 0.56f}, 0.17f, 0.17f, 0.1f, trim);
        shapes.tube({-0.62f, 1.0f, side * 0.52f}, {-0.62f, 1.2f, side * 0.56f}, 0.02f, 0.025f, trim, 5);
    }
    // The coachman's box and footboard.
    shapes.box({-0.5f, 0.66f, 0}, {0.52f, 0.66f, 0.9f}, paintwork);
    shapes.box({-0.5f, 1.32f, 0}, {0.56f, 0.07f, 0.94f}, cushion);
    shapes.leaf({-0.24f, 0.78f, -0.42f}, {-0.24f, 0.78f, 0.42f}, {0.12f, 1.06f, 0.42f}, {0.12f, 1.06f, -0.42f}, paintwork.darker(118));
    // The hood: the hoops of a fan, open to the front.
    constexpr int kFolds = 5;
    for (int fold = 0; fold < kFolds; ++fold) {
        auto edge = [&](int number, float z) {
            const float turn = 1.4f + 0.3f * static_cast<float>(number);
            return QVector3D(-2.2f + 1.16f * std::cos(turn), 1.24f + 1.16f * std::sin(turn), z);
        };
        const QColor cloth = fold % 2 == 0 ? hood : hood.lighter(128);
        shapes.leaf(edge(fold, -0.6f), edge(fold, 0.6f), edge(fold + 1, 0.6f), edge(fold + 1, -0.6f), cloth);
        for (const float z : {-0.6f, 0.6f})
            shapes.leaf(edge(fold, z), edge(fold + 1, z), {-2.2f, 1.2f, z}, {-2.2f, 1.2f, z}, cloth);
        shapes.tube(edge(fold, -0.61f), edge(fold, 0.61f), 0.018f, 0.018f, hood.darker(130), 4);
    }
    constexpr float kAhead = -0.5f * static_cast<float>(M_PI);   // a sitter faces -z
    sitter(shapes, {-2.05f, 0.95f, -0.27f}, 0.25f, kAhead + 0.25f, QColor(0x3c, 0x8c, 0xc4), QColor(0x34, 0x3c, 0x52), QColor(0x3a, 0x2a, 0x20), QColor(0xec, 0xc0, 0x9c));
    sitter(shapes, {-2.05f, 0.95f, 0.27f}, 0.25f, kAhead - 0.25f, QColor(0xf0, 0xd0, 0x5c), QColor(0x7c, 0x3c, 0x5c), QColor(0xb8, 0x6a, 0x34), QColor(0xe2, 0xb0, 0x8c));
    const QColor livery(0x26, 0x34, 0x54);
    sitter(shapes, {-0.48f, 1.03f, 0.0f}, 0.36f, kAhead, livery, QColor(0x3a, 0x3a, 0x44), harness, QColor(0xc8, 0x90, 0x6c));
    auto hat = [&](const QColor &colour) { return movingWith(livery, colour); };
    shapes.tube({-0.53f, 2.33f, 0}, {-0.53f, 2.365f, 0}, 0.28f, 0.28f, hat(harness), 12);
    shapes.tube({-0.53f, 2.36f, 0}, {-0.53f, 2.64f, 0}, 0.175f, 0.195f, hat(harness), 12);
    shapes.tube({-0.53f, 2.37f, 0}, {-0.53f, 2.43f, 0}, 0.185f, 0.187f, hat(QColor(0xe0, 0x2c, 0x38)), 12);
    shapes.tube({-0.2f, 1.6f, 0.17f}, {0.28f, 2.5f, 0.3f}, 0.013f, 0.007f, harness, 4);   // his whip
}

// Traffic on the avenue beside a park, along +x: a paint's alpha is 8 times the car, and prop.vert drives them.
void avenueTraffic(Builder &shapes)
{
    struct Car {
        QColor paint;
        float x, z;   // prop.vert knows them too
        bool taxi;
    };
    const QColor yellow(0xf6, 0xb8, 0x1a);
    const std::array<Car, 6> cars{{{yellow, -78.0f, -1.7f, true}, {QColor(0x2e, 0x3a, 0x4c), -52.0f, 1.7f, false}, {yellow, -30.0f, 1.7f, true},
                                   {yellow, 6.0f, -1.7f, true}, {QColor(0xe8, 0xe8, 0xe6), 34.0f, 1.7f, false}, {yellow, 58.0f, 1.7f, true}}};
    const QColor glass(0x34, 0x46, 0x56), tyre(0x20, 0x20, 0x22), hub(0xa8, 0xac, 0xb2);
    // The avenue itself, its dashes, and the park's low stone wall along its right.
    constexpr float kHalfM = 90.0f;
    shapes.box({0, -0.8f, 0}, {2.0f * kHalfM, 0.86f, 8.4f}, QColor(0x4e, 0x50, 0x56));
    for (int dash = 0; dash < 15; ++dash)
        shapes.box({-84.0f + 12.0f * static_cast<float>(dash), 0.0f, 0}, {3.6f, 0.08f, 0.16f}, QColor(0xf0, 0xee, 0xe6));
    shapes.box({0, -0.8f, 6.3f}, {2.0f * kHalfM, 1.6f, 0.5f}, QColor(0x9a, 0x94, 0x8a));
    shapes.box({0, 0.8f, 6.3f}, {2.0f * kHalfM, 0.14f, 0.7f}, QColor(0xb4, 0xae, 0xa2));
    for (std::size_t which = 0; which < cars.size(); ++which) {
        const Car &car = cars.at(which);
        auto paint = [&](QColor colour) {
            colour.setAlpha(8 * static_cast<int>(which));
            return colour;
        };
        auto at = [&](float x, float y, float z) { return QVector3D(car.x + x, y, car.z + z); };
        for (const float x : {-1.4f, 1.4f})
            for (const float side : {-1.0f, 1.0f}) {
                shapes.tube(at(x, 0.34f, side * 0.68f), at(x, 0.34f, side * 0.9f), 0.34f, 0.34f, paint(tyre), 10);
                shapes.tube(at(x, 0.34f, side * 0.9f), at(x, 0.34f, side * 0.92f), 0.18f, 0.18f, paint(hub), 8);
            }
        shapes.box(at(0, 0.3f, 0), {4.6f, 0.55f, 1.8f}, paint(car.paint));
        // The cabin, narrower at the top.
        const float low = 0.85f;
        const float high = 1.48f;
        for (const float side : {-1.0f, 1.0f}) {
            const QVector3D a = at(-1.75f, low, side * 0.84f), b = at(1.05f, low, side * 0.84f), c = at(0.45f, high, side * 0.68f), d = at(-1.35f, high, side * 0.68f);
            shapes.leaf(a, b, c, d, paint(glass));
        }
        shapes.leaf(at(1.05f, low, -0.84f), at(1.05f, low, 0.84f), at(0.45f, high, 0.68f), at(0.45f, high, -0.68f), paint(glass.lighter(120)));
        shapes.leaf(at(-1.75f, low, -0.84f), at(-1.75f, low, 0.84f), at(-1.35f, high, 0.68f), at(-1.35f, high, -0.68f), paint(glass));
        shapes.box(at(-0.45f, high - 0.01f, 0), {1.84f, 0.06f, 1.4f}, paint(car.paint));
        for (const float side : {-1.0f, 1.0f}) {
            shapes.box(at(-0.4f, low, side * 0.8f), {0.12f, 0.62f, 0.12f}, paint(car.paint));
            shapes.box(at(2.3f, 0.55f, side * 0.65f), {0.05f, 0.16f, 0.3f}, paint(QColor(0xfb, 0xf4, 0xd8)));
            shapes.box(at(-2.3f, 0.55f, side * 0.65f), {0.05f, 0.16f, 0.3f}, paint(QColor(0xd0, 0x28, 0x24)));
            if (car.taxi)
                for (int square = 0; square < 6; ++square)
                    shapes.box(at(-1.0f + 0.36f * static_cast<float>(square), square % 2 == 0 ? 0.62f : 0.5f, side * 0.905f), {0.18f, 0.12f, 0.02f}, paint(tyre));
        }
        if (car.taxi)
            shapes.box(at(-0.45f, high + 0.05f, 0), {0.3f, 0.2f, 0.75f}, paint(QColor(0xfc, 0xf4, 0xd4)));
    }
}

// A length of the barriers in front of the crowd, along x: steel bars, or dressed in a race's cloth.
void crowdBarrier(Builder &shapes, bool dressed)
{
    const QColor steel(0xb8, 0xbe, 0xc6);
    constexpr float kHalfM = 1.16f;
    constexpr float kTopM = 1.05f;
    for (const float x : {-kHalfM, kHalfM}) {
        shapes.box({x, 0.0f, 0}, {0.05f, kTopM, 0.05f}, steel);
        shapes.box({0.82f * x, -0.03f, 0}, {0.06f, 0.06f, 0.62f}, steel.darker(115));
    }
    for (const float y : {0.16f, kTopM - 0.05f})
        shapes.box({0, y, 0}, {2.0f * kHalfM, 0.05f, 0.05f}, steel);
    if (dressed) {
        const QColor cloth(0xe8, 0x7a, 0x1e);
        shapes.box({0, 0.2f, 0}, {2.0f * kHalfM - 0.06f, 0.78f, 0.03f}, cloth);
        shapes.box({0, 0.5f, 0}, {2.0f * kHalfM - 0.06f, 0.16f, 0.036f}, QColor(0xfa, 0xf6, 0xec));
        return;
    }
    constexpr int kBars = 9;
    for (int bar = 1; bar <= kBars; ++bar)
        shapes.box({-kHalfM + 2.0f * kHalfM * static_cast<float>(bar) / (kBars + 1), 0.2f, 0}, {0.025f, kTopM - 0.25f, 0.025f}, steel);
}

// A hot-air balloon, its basket's floor at 0: gores of colour by turns, a band round its middle.
void hotAirBalloon(Builder &shapes, bool blue)
{
    const std::array<QColor, 3> gores = blue ? std::array<QColor, 3>{QColor(0x2c, 0x6c, 0xc0), QColor(0xf8, 0xf4, 0xea), QColor(0x3c, 0xa8, 0xc8)}
                                             : std::array<QColor, 3>{QColor(0xe0, 0x3c, 0x34), QColor(0xf6, 0xc0, 0x34), QColor(0xf0, 0x7c, 0x28)};
    const QColor band = blue ? QColor(0xf2, 0xb8, 0x34) : QColor(0xfa, 0xf6, 0xec);
    // Its outline from the mouth up: height and radius.
    constexpr std::array<std::array<float, 2>, 10> kOutline{{{5.0f, 1.5f}, {7.5f, 3.4f}, {10.5f, 5.7f}, {13.5f, 7.5f}, {16.5f, 8.6f},
                                                             {19.0f, 8.8f}, {21.5f, 8.1f}, {23.5f, 6.4f}, {25.0f, 3.8f}, {25.8f, 0.05f}}};
    constexpr int kGores = 18;
    constexpr int kBandAt = 4;
    for (int gore = 0; gore < kGores; ++gore) {
        const float from = 2.0f * static_cast<float>(M_PI) * static_cast<float>(gore) / kGores;
        const float to = 2.0f * static_cast<float>(M_PI) * static_cast<float>(gore + 1) / kGores;
        for (std::size_t ring = 0; ring + 1 < kOutline.size(); ++ring) {
            auto at = [&](std::size_t which, float turn) {
                const auto &[height, radius] = kOutline.at(which);
                return QVector3D(radius * std::cos(turn), height, radius * std::sin(turn));
            };
            shapes.quad(at(ring, to), at(ring, from), at(ring + 1, from), at(ring + 1, to),
                        ring == kBandAt ? band : gores.at(static_cast<std::size_t>(gore) % gores.size()));
        }
    }
    const QColor wicker(0x9a, 0x6c, 0x3c), rope(0x4a, 0x42, 0x3a);
    shapes.box({0, 0, 0}, {1.7f, 1.2f, 1.7f}, wicker);
    shapes.box({0, 1.2f, 0}, {1.9f, 0.14f, 1.9f}, wicker.darker(130));
    for (const float x : {-0.8f, 0.8f})
        for (const float z : {-0.8f, 0.8f})
            shapes.tube({x, 1.2f, z}, {x * 1.35f, 5.1f, z * 1.35f}, 0.06f, 0.05f, rope, 4);
    shapes.box({-0.35f, 1.2f, 0.1f}, {0.42f, 0.75f, 0.35f}, QColor(0xd8, 0x4c, 0x3c));
    shapes.box({0.4f, 1.2f, -0.15f}, {0.42f, 0.7f, 0.35f}, QColor(0x3c, 0x6c, 0x9c));
}

// Two paragliders in the lift off a mountainside, flying along +x: a paint's alpha is 8 times the pilot (prop.vert circles them).
void paragliders(Builder &shapes)
{
    const std::array<std::array<QColor, 2>, 2> wings{{{QColor(0xe8, 0x3c, 0x5c), QColor(0xfa, 0xf4, 0xe6)}, {QColor(0x34, 0xa8, 0xd8), QColor(0xf4, 0xc0, 0x34)}}};
    for (std::size_t which = 0; which < wings.size(); ++which) {
        auto paint = [&](QColor colour) {
            colour.setAlpha(8 * static_cast<int>(which));
            return colour;
        };
        constexpr int kCells = 10;
        constexpr float kSpanAngle = 1.05f;
        constexpr float kLinesM = 7.0f;
        auto edge = [&](int cell, float x) {
            const float angle = kSpanAngle * (2.0f * static_cast<float>(cell) / kCells - 1.0f);
            const float taper = 1.0f - 0.45f * std::abs(angle) / kSpanAngle;
            return QVector3D(x * taper, 1.0f + kLinesM * std::cos(angle), kLinesM * std::sin(angle));
        };
        for (int cell = 0; cell < kCells; ++cell) {
            const QColor colour = paint(cell == 0 || cell == kCells - 1 || cell == 4 || cell == 5 ? wings.at(which)[1] : wings.at(which)[0]);
            shapes.leaf(edge(cell, -1.5f), edge(cell + 1, -1.5f), edge(cell + 1, 1.3f), edge(cell, 1.3f), colour);
            shapes.leaf(edge(cell, 1.3f), edge(cell + 1, 1.3f), edge(cell + 1, 1.0f) - QVector3D(0, 0.35f, 0), edge(cell, 1.0f) - QVector3D(0, 0.35f, 0), colour);
        }
        for (const int cell : {1, 3, 7, 9})
            shapes.tube(edge(cell, 0.4f), {0.0f, 1.2f, cell < 5 ? -0.2f : 0.2f}, 0.02f, 0.02f, paint(QColor(0x50, 0x54, 0x5c)), 3);
        shapes.tube({-0.3f, 0.5f, 0}, {0.05f, 1.1f, 0}, 0.3f, 0.24f, paint(QColor(0x38, 0x3c, 0x48)), 7);
        shapes.tube({-0.1f, 0.5f, 0}, {0.8f, 0.45f, 0}, 0.2f, 0.14f, paint(QColor(0x38, 0x3c, 0x48)), 6);
        shapes.ball({0.08f, 1.35f, 0}, {0.2f, 0.21f, 0.19f}, paint(wings.at(which)[0]), 5, 8);
    }
}

// Two out on the lake in a hired boat, heading for +x; the one rowing faces back.
void rowingBoat(Builder &shapes)
{
    const QColor hull(0x2f, 0x6b, 0x4c);
    const QColor inside(0xc0, 0x8c, 0x54);
    struct Rib {
        float x, wide, keel;
    };
    const std::array<Rib, 6> ribs{{{-1.9f, 0.42f, 0.02f}, {-1.2f, 0.62f, -0.08f}, {0.0f, 0.7f, -0.1f}, {1.0f, 0.56f, -0.08f}, {1.7f, 0.28f, 0.02f}, {2.1f, 0.03f, 0.2f}}};
    constexpr float kGunwaleM = 0.42f;
    for (std::size_t rib = 0; rib + 1 < ribs.size(); ++rib) {
        const Rib &from = ribs.at(rib);
        const Rib &to = ribs.at(rib + 1);
        for (const float side : {-1.0f, 1.0f}) {
            shapes.leaf({from.x, kGunwaleM, side * from.wide}, {to.x, kGunwaleM, side * to.wide}, {to.x, to.keel, side * to.wide * 0.6f}, {from.x, from.keel, side * from.wide * 0.6f}, hull);
            shapes.tube({from.x, kGunwaleM, side * from.wide}, {to.x, kGunwaleM, side * to.wide}, 0.035f, 0.035f, inside, 4);
        }
        shapes.leaf({from.x, 0.12f, -from.wide * 0.75f}, {to.x, 0.12f, -to.wide * 0.75f}, {to.x, 0.12f, to.wide * 0.75f}, {from.x, 0.12f, from.wide * 0.75f}, inside.darker(120));
    }
    shapes.leaf({-1.9f, kGunwaleM, -0.42f}, {-1.9f, kGunwaleM, 0.42f}, {-1.9f, 0.02f, 0.25f}, {-1.9f, 0.02f, -0.25f}, hull);
    for (const float x : {-1.35f, 0.2f})
        shapes.box({x, 0.32f, 0}, {0.3f, 0.05f, 1.2f}, inside);
    constexpr float kQuarter = static_cast<float>(M_PI) / 2.0f;
    sitter(shapes, {0.2f, 0, 0}, 0.36f, kQuarter, QColor(0xf4, 0xf0, 0xe6), QColor(0x3c, 0x4c, 0x6c), QColor(0x4a, 0x32, 0x22), QColor(0xe4, 0xb0, 0x8c));
    sitter(shapes, {-1.3f, 0, 0}, 0.36f, -kQuarter, QColor(0xe8, 0x6c, 0x5c), QColor(0xe8, 0xdc, 0xc4), QColor(0xc8, 0x92, 0x4a), QColor(0xf0, 0xc4, 0xa0));
    for (const float side : {-1.0f, 1.0f}) {
        shapes.tube({-0.1f, 0.62f, side * 0.25f}, {-0.35f, 0.02f, side * 2.0f}, 0.025f, 0.025f, inside, 4);
        shapes.box({-0.36f, -0.06f, side * 2.15f}, {0.18f, 0.05f, 0.55f}, inside.lighter(112));
    }
}

// A pair of swans with three grey cygnets behind them, swimming along +x.
void swans(Builder &shapes)
{
    const QColor white(0xfb, 0xfa, 0xf5);
    const QColor bill(0xf0, 0x86, 0x2c);
    const QColor black(0x20, 0x1e, 0x1e);
    auto swan = [&](const QVector3D &at, float size, const QColor &down, bool grown) {
        auto spot = [&](float x, float y, float z) { return at + QVector3D(x, y, z) * size; };
        shapes.ball(spot(0, 0.16f, 0), QVector3D(0.55f, 0.24f, 0.3f) * size, down, 6, 9);
        for (const float side : {-1.0f, 1.0f})
            shapes.ball(spot(-0.16f, 0.3f, side * 0.15f), QVector3D(0.44f, 0.17f, 0.15f) * size, down.darker(104), 5, 8);
        shapes.cone(spot(-0.5f, 0.24f, 0), 0.13f * size, 0.24f * size, down, 5);
        const std::array<QVector3D, 5> neck{{spot(0.4f, 0.26f, 0), spot(0.6f, 0.5f, 0), spot(0.52f, 0.78f, 0), spot(0.56f, 0.98f, 0), spot(0.7f, 1.0f, 0)}};
        for (std::size_t part = 0; part + 1 < neck.size(); ++part) {
            const float thick = (0.11f - 0.012f * static_cast<float>(part)) * size;
            shapes.tube(neck.at(part), neck.at(part + 1), thick, thick - 0.012f * size, down, 7);
            shapes.ball(neck.at(part + 1), QVector3D(1, 1, 1) * (thick - 0.008f * size), down, 4, 6);
        }
        shapes.tube(spot(0.74f, 0.99f, 0), spot(0.94f, 0.92f, 0), 0.055f * size, 0.025f * size, grown ? bill : black, 5);
        if (grown)
            shapes.ball(spot(0.77f, 1.01f, 0), QVector3D(0.05f, 0.05f, 0.05f) * size, black, 3, 5);
    };
    swan({0.9f, 0, -0.5f}, 1.15f, white, true);
    swan({-0.2f, 0, 0.6f}, 1.05f, white, true);
    for (int young = 0; young < 3; ++young)
        swan({-1.5f - 0.6f * static_cast<float>(young), -0.02f, 0.1f + (young % 2 == 0 ? 0.25f : -0.2f)}, 0.45f, QColor(0xb8, 0xb0, 0xa6), false);
}

// Round a frozen lake: 78 three warming up at a fire, 79 skaters going round
// (prop.vert turns them about the middle), 80 a log cabin, 81 someone fishing
// through the ice by their hut. Hats and scarves on everyone.
void frozenLake(Builder &shapes, int kind)
{
    const QColor bark(0x6e, 0x4c, 0x32);
    const QColor log(0x9a, 0x6c, 0x44);
    const QColor snow(0xf2, 0xf5, 0xfc);
    const QColor trousers(0x34, 0x3c, 0x52);
    const std::array<QColor, 4> skins{QColor(0xec, 0xc0, 0x9c), QColor(0x9a, 0x68, 0x48), QColor(0xe2, 0xb0, 0x8c), QColor(0x6a, 0x46, 0x30)};
    auto dressedWarm = [&](const QVector3D &feet, float yaw, const QColor &coat, const QColor &hat, const QColor &skin, Doing doing) {
        marketGoer(shapes, feet, yaw, coat, trousers, hat, skin, doing);
        shapes.ball(feet + QVector3D(0, 1.76f, 0), {0.07f, 0.07f, 0.07f}, movingWith(coat, hat.lighter(135)), 3, 6);   // the hat's bobble
        shapes.tube(feet + QVector3D(0, 1.27f, 0), feet + QVector3D(0, 1.36f, 0), 0.17f, 0.15f, movingWith(coat, hat), 8);   // a scarf
    };
    if (kind == 78) {
        for (int piece = 0; piece < 7; ++piece) {
            const float around = 0.9f * static_cast<float>(piece);
            shapes.tube({0.6f * std::cos(around), 0.06f, 0.6f * std::sin(around)}, {0.06f * std::cos(around), 0.66f, 0.06f * std::sin(around)}, 0.085f, 0.06f, bark, 6);
        }
        // Its smoke, drawn up here and carried down over the fire, one puff after another (prop.vert).
        for (int puff = 0; puff < 9; ++puff)
            shapes.ball({0, 10.0f + static_cast<float>(puff), 0}, {0.3f, 0.3f, 0.3f}, QColor(0xc4, 0xc8, 0xd0), 4, 7);
        for (int flame = 0; flame < 5; ++flame) {
            const float around = 1.257f * static_cast<float>(flame);
            const float out = flame == 0 ? 0.0f : 0.22f;
            shapes.tube({out * std::cos(around), 0.12f, out * std::sin(around)}, {0.5f * out * std::cos(around), flame == 0 ? 1.75f : 1.0f + 0.1f * static_cast<float>(flame), 0.5f * out * std::sin(around)},
                        flame == 0 ? 0.28f : 0.21f, 0.01f, flame % 2 == 0 ? QColor(0xff, 0xb0, 0x28) : QColor(0xff, 0x6a, 0x1c), 6);
        }
        shapes.tube({-1.9f, 0.2f, 0.5f}, {-1.3f, 0.2f, 1.6f}, 0.2f, 0.18f, log, 8);
        dressedWarm({1.5f, 0, 0.35f}, 1.3f, QColor(0xc8, 0x3c, 0x34), QColor(0xf0, 0xe8, 0xd8), skins.at(0), Doing::Busy);
        dressedWarm({0.35f, 0, 1.55f}, 0.1f, QColor(0x2f, 0x74, 0x9c), QColor(0xe0, 0x9a, 0x2c), skins.at(1), Doing::Busy);
        dressedWarm({-1.1f, 0, 0.95f}, -0.9f, QColor(0x5c, 0x8a, 0x44), QColor(0xb8, 0x38, 0x4c), skins.at(2), Doing::Still);
    } else if (kind == 79) {
        struct Skater { float reach, around; QColor coat, hat; int skin; };
        const std::array<Skater, 4> skaters{{{7.0f, 0.0f, QColor(0xd0, 0x40, 0x38), QColor(0xf2, 0xec, 0xe0), 0}, {6.1f, 0.35f, QColor(0x3a, 0x7c, 0xb8), QColor(0xd8, 0x48, 0x60), 1},
                                             {5.2f, 2.6f, QColor(0xe2, 0xa8, 0x30), QColor(0x3c, 0x5c, 0x8c), 2}, {7.3f, 4.2f, QColor(0x7a, 0x4c, 0x90), QColor(0xec, 0xc0, 0x48), 3}}};
        for (const Skater &skater : skaters) {
            // Facing the way prop.vert turns them.
            const QVector3D feet(skater.reach * std::cos(skater.around), 0.06f, skater.reach * std::sin(skater.around));
            const float yaw = static_cast<float>(M_PI) - skater.around;
            dressedWarm(feet, yaw, skater.coat, skater.hat, skins.at(static_cast<std::size_t>(skater.skin)), Doing::Still);
        }
    } else if (kind == 80) {
        constexpr float kLogM = 0.13f;
        for (int course = 0; course < 10; ++course) {
            const float up = kLogM + 0.24f * static_cast<float>(course);
            const QColor shade = course % 2 == 0 ? log : log.darker(110);
            for (const float z : {-1.9f, 1.9f})
                shapes.tube({-2.9f, up, z}, {2.9f, up, z}, kLogM, kLogM, shade, 8);
            for (const float x : {-2.6f, 2.6f})
                shapes.tube({x, up, -2.2f}, {x, up, 2.2f}, kLogM, kLogM, shade, 8);
        }
        shapes.box({0, 0, 0}, {5.1f, 2.4f, 3.7f}, log.darker(125));
        for (const float x : {-2.6f, 2.6f})   // the gables
            for (int step = 0; step < 6; ++step)
                shapes.box({x, 2.4f + 0.25f * static_cast<float>(step), 0}, {0.2f, 0.25f, 3.9f - 0.62f * static_cast<float>(step)}, log.darker(104));
        // The roof, deep in snow.
        for (const float side : {-1.0f, 1.0f}) {
            shapes.quad({-3.2f, 2.3f, side * 2.6f}, {3.2f, 2.3f, side * 2.6f}, {3.2f, 4.05f, 0}, {-3.2f, 4.05f, 0}, bark);
            shapes.quad({-3.3f, 2.62f, side * 2.7f}, {3.3f, 2.62f, side * 2.7f}, {3.3f, 4.4f, 0}, {-3.3f, 4.4f, 0}, snow);
            shapes.quad({-3.3f, 2.3f, side * 2.7f}, {3.3f, 2.3f, side * 2.7f}, {3.3f, 2.62f, side * 2.7f}, {-3.3f, 2.62f, side * 2.7f}, snow);
            for (const float x : {-3.3f, 3.3f})
                shapes.quad({x, 2.3f, side * 2.7f}, {x, 2.62f, side * 2.7f}, {x, 4.4f, 0}, {x, 4.05f, 0}, snow);
        }
        shapes.box({1.7f, 3.0f, 0.7f}, {0.6f, 1.9f, 0.6f}, QColor(0x84, 0x80, 0x7a));
        shapes.box({1.7f, 4.9f, 0.7f}, {0.72f, 0.14f, 0.72f}, snow);
        shapes.box({-0.9f, 0, -2.02f}, {0.95f, 1.95f, 0.16f}, QColor(0x8c, 0x34, 0x2c));
        for (const float x : {0.8f, 2.0f}) {
            shapes.box({x, 0.95f, -2.02f}, {0.86f, 0.86f, 0.12f}, QColor(0xf0, 0xea, 0xdc));
            shapes.box({x, 1.02f, -2.06f}, {0.7f, 0.72f, 0.12f}, QColor(0xff, 0xc8, 0x5c));
            shapes.box({x, 1.02f, -2.1f}, {0.06f, 0.72f, 0.1f}, QColor(0xf0, 0xea, 0xdc));
        }
        for (int row = 0; row < 3; ++row)   // firewood
            for (int piece = 0; piece < 5 - row; ++piece)
                shapes.tube({-2.5f + 0.13f * static_cast<float>(row) + 0.26f * static_cast<float>(piece), 0.13f + 0.23f * static_cast<float>(row), -2.75f},
                            {-2.5f + 0.13f * static_cast<float>(row) + 0.26f * static_cast<float>(piece), 0.13f + 0.23f * static_cast<float>(row), -2.2f}, 0.125f, 0.125f, bark.lighter(118), 7);
    } else {
        const QColor paint(0xb8, 0x3a, 0x30);
        shapes.box({0.9f, 0.12f, 0.9f}, {1.7f, 1.85f, 1.7f}, paint);
        shapes.box({0.9f, 0, 0.9f}, {1.9f, 0.12f, 2.1f}, bark);
        shapes.box({0.9f, 1.97f, 0.9f}, {2.0f, 0.2f, 2.0f}, snow);
        shapes.box({0.9f, 0.14f, 0.03f}, {0.75f, 1.6f, 0.06f}, QColor(0xf0, 0xea, 0xdc));
        shapes.box({0.9f, 0.2f, 0.0f}, {0.62f, 1.48f, 0.06f}, paint.darker(118));
        shapes.tube({1.4f, 2.1f, 1.4f}, {1.4f, 2.75f, 1.4f}, 0.07f, 0.07f, QColor(0x44, 0x46, 0x4a), 7);
        // The hole, a bucket, and who waits by it on a box, a line in the water.
        shapes.tube({-1.5f, 0.005f, -0.9f}, {-1.5f, 0.02f, -0.9f}, 0.3f, 0.3f, QColor(0x1e, 0x4a, 0x66), 12);
        shapes.box({-1.5f, 0, 0.2f}, {0.5f, 0.4f, 0.4f}, log);
        sitter(shapes, {-1.5f, 0, 0.2f}, 0.4f, 0.0f, QColor(0xe0, 0x8a, 0x2c), trousers, QColor(0x3c, 0x6c, 0x9c), skins.at(0));
        shapes.tube({-1.35f, 0.62f, -0.15f}, {-1.48f, 0.95f, -0.85f}, 0.014f, 0.008f, bark, 4);
        shapes.tube({-1.48f, 0.95f, -0.85f}, {-1.5f, 0.02f, -0.9f}, 0.005f, 0.005f, QColor(0xe8, 0xe8, 0xe8), 3);
        shapes.tube({-2.2f, 0, -0.1f}, {-2.2f, 0.36f, -0.1f}, 0.15f, 0.19f, QColor(0x4c, 0x7c, 0x9c), 9);
    }
}

} // namespace

namespace {

// Càrritx, the tussock grass of the Tramuntana: a fountain of arching blades,
// green at the heart and straw at the tips, tall plumes standing out of it.
void tussock(Builder &shapes)
{
    Dice dice(41);
    const QColor heart(0x7c, 0x86, 0x44);
    const QColor straw(0xc2, 0xb0, 0x7c);
    constexpr int kBlades = 46;
    constexpr int kJoints = 4;   // enough that a blade bends rather than breaks
    for (int blade = 0; blade < kBlades; ++blade) {
        const float around = 2.399f * static_cast<float>(blade) + dice.between(-0.15f, 0.15f);
        const float share = static_cast<float>(blade) / kBlades;   // the outer blades last, lowest
        const float reach = 0.16f + 0.74f * share + dice.between(-0.08f, 0.08f);
        const float tall = 1.02f - 0.34f * share + dice.between(-0.1f, 0.1f);
        const float droop = 0.25f + 1.05f * share;
        const QVector3D way(std::cos(around), 0, std::sin(around));
        const QVector3D side = QVector3D(-way.z(), 0, way.x()) * dice.between(0.034f, 0.05f);
        const QColor green = heart.darker(static_cast<int>(dice.between(90.0f, 118.0f)));
        const bool dry = blade % 4 == 0;
        auto joint = [&](int at) {
            const float t = static_cast<float>(at) / kJoints;
            return way * (0.07f + reach * std::pow(t, 1.35f)) + QVector3D(0, tall * (1.0f + droop) * t - tall * droop * t * t * 1.12f, 0);
        };
        auto widthAt = [](int at) { return at == kJoints ? 0.1f : 1.0f - 0.16f * static_cast<float>(at); };
        for (int at = 0; at < kJoints; ++at) {
            const QVector3D low = side * widthAt(at), high = side * widthAt(at + 1);
            const QColor colour = at == 0 ? green.darker(118) : at == kJoints - 1 || (dry && at > 1) ? straw.darker(dry ? 100 : 114) : green.lighter(100 + 9 * at);
            shapes.leaf(joint(at) - low, joint(at) + low, joint(at + 1) + high, joint(at + 1) - high, colour);
        }
    }
    for (int plume = 0; plume < 6; ++plume) {
        const float around = 1.05f * static_cast<float>(plume) + 0.3f;
        const QVector3D way(std::cos(around), 0, std::sin(around));
        const float tall = dice.between(1.0f, 1.3f);
        const QVector3D foot = way * 0.06f + QVector3D(0, 0.3f, 0), neck = way * 0.2f + QVector3D(0, tall, 0);
        const QVector3D side = QVector3D(-way.z(), 0, way.x());
        shapes.leaf(foot - side * 0.012f, foot + side * 0.012f, neck + side * 0.01f, neck - side * 0.01f, straw.darker(112));
        const QVector3D head = way * 0.34f + QVector3D(0, tall + 0.24f, 0);
        // A feathery head: slim at both ends, bent a little by its weight.
        const QVector3D belly = neck * 0.55f + head * 0.45f + QVector3D(0, 0.05f, 0);
        shapes.leaf(neck - side * 0.012f, neck + side * 0.012f, belly + side * 0.03f, belly - side * 0.03f, straw);
        shapes.leaf(belly - side * 0.03f, belly + side * 0.03f, head + side * 0.008f, head - side * 0.008f, straw.lighter(112));
    }
}

// A mastic bush: low, dense and dark, wind-shaped, new growth showing lighter.
void mastic(Builder &shapes)
{
    Dice dice(67);
    const QColor leaves(0x3f, 0x52, 0x2c);
    shapes.ball({0, 0.2f, 0}, {0.88f, 0.4f, 0.74f}, leaves.darker(135), 4, 8);
    for (int each = 0; each < 15; ++each) {
        // Low ones round the skirt, darker; the crown's catch the light.
        const float share = static_cast<float>(each) / 14.0f;
        const float around = 2.399f * static_cast<float>(each) + dice.between(-0.2f, 0.2f);
        const float out = 0.88f * std::sqrt(1.0f - 0.92f * share);
        const float size = dice.between(0.2f, 0.33f);
        shapes.ball({std::cos(around) * out, 0.14f + 0.52f * share + dice.between(-0.04f, 0.06f), std::sin(around) * out * 0.84f}, QVector3D(size, size * 0.78f, size),
                    shade(leaves, dice, 8).lighter(static_cast<int>(88.0f + 40.0f * share)), 3, 6);
    }
}

// Five metres of a road cut into the mountain: broken limestone in tilted
// beds, each standing back on a ledge from the one below, cracks between the
// blocks, bushes out of the ledges and fallen stones along its foot. Its face
// is towards -z, the hill behind it. The last of the four is a cliff, for round a tunnel's mouth; it runs a little past both ends into its neighbours.
void rockCutting(Builder &shapes, int variant, bool brown)
{
    Dice dice(211 + 37 * static_cast<quint32>(variant));
    // Pale limestone by the sea; the brown gneiss of the Oisans at Alpe d'Huez.
    const QColor limestone = brown ? QColor(0x94, 0x84, 0x78) : QColor(0xb2, 0xac, 0xa0);
    const QColor stained = brown ? QColor(0xa0, 0x78, 0x5c) : QColor(0xb4, 0xa0, 0x80);
    constexpr int kColumns = 7;
    constexpr int kBeds = 6;
    constexpr float kHalfM = 2.9f;
    constexpr float kBackM = 4.6f;
    const float footM = variant == 3 ? -5.0f : -0.8f;
    const float tallM = variant == 3 ? 9.0f : variant == 2 ? 2.0f : variant == 1 ? 3.5f : 2.9f;
    const float tilt = variant == 2 ? 0.0f : 0.14f;
    auto paint = [&](float light) {
        const QColor base = dice.between(0.0f, 1.0f) < 0.14f ? stained : limestone;
        return base.darker(static_cast<int>(dice.between(95.0f, 118.0f) / light));
    };
    auto quad = [&](const QVector3D &a, const QVector3D &b, const QVector3D &c, const QVector3D &d, float light) {
        // One block, one stone: its two halves differ only as the light does.
        const QColor stone = paint(light);
        shapes.flatTriangle(a, b, c, stone);
        shapes.flatTriangle(a, c, d, stone.darker(105));
    };
    std::array<float, kColumns + 1> columnAt{};
    for (int column = 0; column <= kColumns; ++column)
        columnAt.at(static_cast<std::size_t>(column)) = -kHalfM + 2.0f * kHalfM * static_cast<float>(column) / kColumns
            + (column == 0 || column == kColumns ? 0.0f : dice.between(-0.22f, 0.22f));
    auto columnX = [&](int column) { return columnAt.at(static_cast<std::size_t>(column)); };
    // The last piece of a cutting comes down to the ground at both ends.
    auto highAt = [&](float x) { return variant == 2 ? tallM * (1.0f - 0.85f * (x / kHalfM) * (x / kHalfM)) : tallM; };
    std::array<float, kBeds + 1> bedShare{};
    for (int bed = 0; bed <= kBeds; ++bed)
        bedShare.at(static_cast<std::size_t>(bed)) = (static_cast<float>(bed) + (bed == 0 || bed == kBeds ? 0.0f : dice.between(-0.3f, 0.3f))) / kBeds;
    // The top of each bed over each column's edge, and how far back its face stands.
    std::array<std::array<float, kColumns + 1>, kBeds + 1> top{};
    std::array<std::array<float, kColumns + 1>, kBeds + 1> back{};
    for (int bed = 0; bed <= kBeds; ++bed)
        for (int column = 0; column <= kColumns; ++column) {
            const auto b = static_cast<std::size_t>(bed), c = static_cast<std::size_t>(column);
            const float share = bedShare.at(b);
            const float x = columnX(column);
            top.at(b).at(c) = bed == 0 ? footM : highAt(x) * share + tilt * x * share + dice.between(-0.16f, 0.16f) * (0.4f + share);
            back.at(b).at(c) = 0.1f + 1.15f * share * share + dice.between(-0.16f, 0.3f);
        }
    for (std::size_t bed = 0; bed < kBeds; ++bed)
        for (int column = 0; column < kColumns; ++column) {
            const auto c = static_cast<std::size_t>(column);
            const float x0 = columnX(column), x1 = columnX(column + 1);
            // Every block a little in or out of its neighbours.
            const float jut = dice.between(-0.16f, 0.16f);
            const QVector3D low0(x0, top.at(bed).at(c), back.at(bed).at(c) + jut), low1(x1, top.at(bed).at(c + 1), back.at(bed).at(c + 1) + jut);
            const QVector3D high0(x0, top.at(bed + 1).at(c), back.at(bed).at(c) + jut + 0.07f), high1(x1, top.at(bed + 1).at(c + 1), back.at(bed).at(c + 1) + jut + 0.07f);
            quad(low1, low0, high0, high1, bed == 0 ? 0.86f : 1.0f);
            // The ledge back to the next bed, and the block's cracked sides.
            const QVector3D ledge0(x0, high0.y() + 0.02f, high0.z() + 0.75f), ledge1(x1, high1.y() + 0.02f, high1.z() + 0.75f);
            quad(high1, high0, ledge0, ledge1, 1.1f);
            const QVector3D deep0(x0, low0.y(), low0.z() + 0.5f), deep1(x1, low1.y(), low1.z() + 0.5f);
            quad(low0, deep0, ledge0, high0, 0.8f);
            quad(deep1, low1, high1, ledge1, 0.8f);
        }
    // Its crest, broken, running back into the slope.
    constexpr float kShelfM = 7.5f;
    std::array<float, kColumns + 1> shelfM{};
    for (float &each : shelfM)
        each = dice.between(-0.9f, -0.2f);
    for (std::size_t c = 0; c < kColumns; ++c) {
        const float x0 = columnX(static_cast<int>(c)), x1 = columnX(static_cast<int>(c) + 1);
        const QVector3D a(x0, top.back().at(c), back.at(kBeds - 1).at(c) + 0.1f), b(x1, top.back().at(c + 1), back.at(kBeds - 1).at(c + 1) + 0.1f);
        const QVector3D d(x0, top.back().at(c) + dice.between(-0.15f, 0.4f), 2.6f), e(x1, top.back().at(c + 1) + dice.between(-0.15f, 0.4f), 2.6f);
        quad(b, a, d, e, 1.08f);
        if (variant >= 2) {
            quad(e, d, {x0, footM, kBackM}, {x1, footM, kBackM}, 0.95f);
            continue;
        }
        // A shelf of rock the hill comes down onto (Surroundings::raiseHillsOverCuttings()).
        const QVector3D f(x0, d.y() + shelfM.at(c), kShelfM), g(x1, e.y() + shelfM.at(c + 1), kShelfM);
        quad(e, d, f, g, 1.0f);
        quad(g, f, {x0, footM, kShelfM + 1.0f}, {x1, footM, kShelfM + 1.0f}, 0.95f);
    }
    // Its ends, for where the cutting starts and stops.
    for (const float end : {-1.0f, 1.0f}) {
        const std::size_t c = end < 0.0f ? 0 : kColumns;
        const QVector3D foot(end * kHalfM, footM, back.front().at(c)), crest(end * kHalfM, top.back().at(c), 1.6f), rear(end * kHalfM, footM, kBackM);
        if (end < 0.0f)
            shapes.flatTriangle(foot, rear, crest, limestone.darker(112));
        else
            shapes.flatTriangle(foot, crest, rear, limestone.darker(112));
    }
    // Slabs standing proud of the face.
    for (int slab = 0; slab < 4; ++slab) {
        const float up = dice.between(0.3f, 0.8f) * tallM;
        const float wide = variant == 2 ? 1.0f : 2.3f;
        boulder(shapes, {dice.between(-wide, wide), up, 0.35f + 0.9f * (up / tallM) * (up / tallM)}, {dice.between(0.45f, 0.8f), dice.between(0.22f, 0.4f), dice.between(0.3f, 0.45f)},
                limestone.darker(static_cast<int>(dice.between(98.0f, 116.0f))), 300 + static_cast<quint32>(slab + 7 * variant));
    }
    // What has come down.
    for (int stone = 0; stone < (variant == 3 ? 0 : 8); ++stone) {
        const float size = dice.between(0.07f, 0.24f);
        boulder(shapes, {dice.between(-2.7f, 2.7f), 0.3f * size, dice.between(-0.6f, 0.0f)}, {size * 1.3f, size, size},
                limestone.darker(static_cast<int>(dice.between(96.0f, 118.0f))), 400 + static_cast<quint32>(stone + 11 * variant));
    }
    // Bushes and dry grass rooted in the ledges.
    const QColor leaves(0x46, 0x5a, 0x30);
    const QColor straw = brown ? QColor(0x78, 0x92, 0x44) : QColor(0xb4, 0xa4, 0x68);
    for (int bush = 0; bush < 4; ++bush) {
        const float up = bush == 0 ? tallM * 1.02f : dice.between(0.45f, 0.95f) * tallM;
        const float wide = variant == 2 ? 0.7f : 2.4f;
        const QVector3D root(dice.between(-wide, wide), up, 0.4f + 1.05f * (up / tallM) * (up / tallM));
        for (int part = 0; part < 4; ++part) {
            const float size = dice.between(0.16f, 0.32f);
            shapes.ball(root + QVector3D(dice.between(-0.32f, 0.32f), dice.between(-0.05f, 0.24f), dice.between(-0.12f, 0.16f)), {size, size * 0.75f, size}, shade(leaves, dice, 14), 3, 6);
        }
    }
    for (int tuft = 0; tuft < 5; ++tuft) {
        const float up = dice.between(0.3f, 1.0f) * tallM;
        const float wide = variant == 2 ? 0.7f : 2.6f;
        const QVector3D root(dice.between(-wide, wide), up, 0.15f + 1.05f * (up / tallM) * (up / tallM));
        for (int blade = 0; blade < 6; ++blade) {
            const float lean = dice.between(-0.32f, 0.32f);
            shapes.leaf(root + QVector3D(-0.025f, 0, 0), root + QVector3D(0.025f, 0, 0), root + QVector3D(lean + 0.01f, dice.between(0.25f, 0.5f), dice.between(-0.3f, 0.05f)),
                        root + QVector3D(lean - 0.01f, 0.3f, -0.1f), shade(straw, dice, 12));
        }
    }
}

// A llaüt, Mallorca's own fishing boat, at its mooring: a white hull pointed
// at both ends, its rail and rubbing strake of red-brown wood, a short raked
// mast with the lateen yard laid along it, a low cabin under a blue awning.
void llaut(Builder &shapes)
{
    const QColor white(0xf6, 0xf3, 0xe8);
    const QColor wood(0x9a, 0x4a, 0x2a);
    const QColor deck(0xe2, 0xd2, 0xac);
    const QColor canvas(0x2f, 0x64, 0x94);
    const QColor varnish(0xb8, 0x7a, 0x42);
    constexpr int kStations = 12;
    constexpr float kHalfM = 3.7f;
    constexpr float kBeamM = 1.25f;
    struct Station { float x, half, rail; };
    std::array<Station, kStations + 1> station{};
    for (int each = 0; each <= kStations; ++each) {
        const float along = 2.0f * static_cast<float>(each) / kStations - 1.0f;
        const float fat = std::pow(std::max(0.0f, 1.0f - std::pow(std::abs(along), 2.6f)), 0.8f);
        station.at(static_cast<std::size_t>(each)) = {along * kHalfM, kBeamM * fat + 0.03f, 0.72f + 0.42f * along * along + 0.08f * along};
    }
    for (std::size_t each = 0; each < kStations; ++each) {
        const Station &a = station.at(each), &b = station.at(each + 1);
        for (const float side : {-1.0f, 1.0f}) {
            auto strip = [&](float lowShare, float lowY, float highShare, float highY, float outM, const QColor &colour) {
                auto point = [&](const Station &on, float share, float y) { return QVector3D(on.x, y * on.rail, side * (on.half * share + outM)); };
                const QVector3D p = point(a, lowShare, lowY), q = point(b, lowShare, lowY), r = point(b, highShare, highY), s = point(a, highShare, highY);
                if (side > 0.0f)
                    shapes.quad(p, q, r, s, colour);
                else
                    shapes.quad(q, p, s, r, colour);
            };
            strip(0.45f, -0.55f, 0.86f, 0.1f, 0.0f, white.darker(106));
            strip(0.86f, 0.1f, 1.0f, 0.62f, 0.0f, white);
            strip(1.0f, 0.62f, 1.03f, 0.74f, 0.035f, wood);
            strip(1.0f, 0.74f, 1.0f, 0.94f, 0.0f, white);
            // The rail, inboard and out.
            const QVector3D railA(a.x, a.rail, side * a.half), railB(b.x, b.rail, side * b.half);
            shapes.tube(railA, railB, 0.065f, 0.065f, wood, 5);
        }
        shapes.quad({a.x, a.rail * 0.84f, a.half}, {b.x, b.rail * 0.84f, b.half}, {b.x, b.rail * 0.84f, -b.half}, {a.x, a.rail * 0.84f, -a.half}, deck);
    }
    for (const float end : {-1.0f, 1.0f})   // stem and stern posts standing above the rail
        shapes.tube({end * (kHalfM - 0.02f), -0.3f, 0}, {end * (kHalfM + 0.08f), end > 0.0f ? 1.72f : 1.4f, 0}, 0.09f, 0.075f, wood, 6);
    shapes.box({-0.5f, 0.66f, 0}, {1.9f, 0.62f, 1.35f}, white);
    shapes.box({-0.5f, 1.28f, 0}, {2.05f, 0.07f, 1.5f}, varnish);
    for (const float side : {-1.0f, 1.0f})
        for (const float x : {-1.0f, -0.05f})
            shapes.box({x, 0.92f, side * 0.68f}, {0.5f, 0.24f, 0.04f}, QColor(0x3c, 0x4c, 0x54));
    for (const float x : {-3.0f, -1.6f})
        for (const float side : {-1.0f, 1.0f})
            shapes.tube({x, 0.7f, side * 0.62f}, {x, 1.92f, side * 0.62f}, 0.03f, 0.03f, varnish, 4);
    shapes.box({-2.3f, 1.9f, 0}, {1.75f, 0.06f, 1.55f}, canvas);
    shapes.tube({1.15f, 0.6f, 0}, {1.42f, 4.3f, 0}, 0.075f, 0.05f, wood, 6);
    shapes.tube({2.9f, 1.85f, 0.12f}, {-2.6f, 3.3f, 0.12f}, 0.05f, 0.035f, varnish, 5);
    shapes.tube({2.3f, 2.05f, 0.12f}, {-1.9f, 3.15f, 0.12f}, 0.12f, 0.1f, white.darker(108), 6);   // the furled sail
    shapes.tube({1.42f, 4.3f, 0}, {3.6f, 1.3f, 0}, 0.012f, 0.012f, QColor(0x5a, 0x50, 0x44), 3);
    for (const float side : {-1.0f, 1.0f})   // fenders
        for (const float x : {-1.2f, 1.2f})
            shapes.tube({x, 0.25f, side * 1.36f}, {x, 0.72f, side * 1.34f}, 0.11f, 0.11f, QColor(0xe8, 0xe4, 0xd8), 6);
}

} // namespace

QVector<Vertex> prop(int kind)
{
    Builder shapes;
    if (kind > 100 && kind < 104) {
        return {};   // lights: only their glow is drawn (glow.vert)
    } else if (kind >= 104 && kind <= 110) {
        rockCutting(shapes, kind > 107 ? kind - 108 : kind - 104, kind > 107);
    } else if (kind == 98) {
        tussock(shapes);
    } else if (kind == 99) {
        mastic(shapes);
    } else if (kind == 100) {
        llaut(shapes);
    } else if (kind >= 78 && kind <= 81) {
        frozenLake(shapes, kind);
    } else if (kind == 82) {
        raceHorses(shapes);
    } else if (kind == 83) {
        runningRail(shapes);
    } else if (kind == 84) {
        rowingBoat(shapes);
    } else if (kind == 85) {
        swans(shapes);
    } else if (kind == 86) {
        millSails(shapes);
    } else if (kind == 87) {
        chimneySmoke(shapes);
    } else if (kind == 88) {
        skiers(shapes);
    } else if (kind == 89) {
        snowplough(shapes);
    } else if (kind == 90) {
        lodgeWindows(shapes);
    } else if (kind == 91) {
        horseCarriage(shapes);
    } else if (kind == 92) {
        avenueTraffic(shapes);
    } else if (kind == 93 || kind == 94) {
        crowdBarrier(shapes, kind == 94);
    } else if (kind == 95 || kind == 96) {
        hotAirBalloon(shapes, kind == 96);
    } else if (kind == 97) {
        paragliders(shapes);
    } else if (kind == 0) {
        shapes.box({0, 0, 0}, {0.1f, 0.8f, 0.1f}, Qt::white);
        shapes.box({0, 0.8f, 0}, {0.1f, 0.2f, 0.1f}, QColor(0xef, 0x4b, 0x3f));
    } else if (kind == 15) {
        // A snow pole, 4 m: yellow banded black, to find the road under the snow.
        constexpr int kBands = 10;
        constexpr float kBandM = 0.4f;
        for (int band = 0; band < kBands; ++band)
            shapes.box({0, static_cast<float>(band) * kBandM, 0}, {0.09f, kBandM, 0.09f},
                       band % 2 == 0 ? QColor(0xf2, 0xc2, 0x2e) : QColor(0x22, 0x21, 0x1f));
    } else if (kind == 1) {
        const QColor iron(0x2e, 0x31, 0x36);
        shapes.tube({0, 0, 0}, {0, 4.25f, 0}, 0.09f, 0.06f, iron, 8);
        shapes.box({0, 4.2f, 0}, {0.44f, 0.12f, 0.44f}, iron);
        shapes.box({0, 4.32f, 0}, {0.3f, 0.45f, 0.3f}, QColor(0xf4, 0xe6, 0xb8));
        shapes.pyramid({0, 4.77f, 0}, 0.46f, 0.46f, 0.16f, iron);
    } else if (kind == 2) {
        // A 3 m length of pasture fence along x: one post, two rails.
        const QColor wood(0x8a, 0x6a, 0x48);
        const QColor weathered(0x9c, 0x83, 0x62);
        shapes.box({-1.5f, 0, 0}, {0.13f, 1.15f, 0.13f}, wood);
        shapes.box({0, 0.42f, 0.07f}, {3.0f, 0.11f, 0.05f}, weathered);
        shapes.box({0, 0.88f, 0.07f}, {3.0f, 0.11f, 0.05f}, weathered);
    } else if (kind == 3) {
        // A round bale of hay on its side, its rolled ends darker.
        const QColor straw(0xd8, 0xb6, 0x58);
        const QColor end(0xb9, 0x91, 0x40);
        shapes.tube({-0.6f, 0.68f, 0}, {0.6f, 0.68f, 0}, 0.68f, 0.68f, straw, 12);
        shapes.tube({0.6f, 0.68f, 0}, {0.63f, 0.68f, 0}, 0.6f, 0.6f, end, 12);
        shapes.tube({-0.6f, 0.68f, 0}, {-0.63f, 0.68f, 0}, 0.6f, 0.6f, end, 12);
    } else if (kind == 11 || (kind >= 75 && kind <= 77)) {
        vineRow(shapes, kind);
    } else if (kind == 12 || kind == 13) {
        // A few stones in the grass, half sunk: grey (12) or pale limestone (13).
        const QColor stone = kind == 13 ? QColor(0xae, 0xa7, 0x96) : QColor(0x86, 0x83, 0x7c);
        boulder(shapes, {0, 0.04f, 0}, {0.42f, 0.24f, 0.34f}, stone, 23);
        boulder(shapes, {0.6f, 0.0f, 0.28f}, {0.22f, 0.14f, 0.19f}, stone.darker(108), 29);
        boulder(shapes, {-0.45f, 0.0f, -0.4f}, {0.17f, 0.11f, 0.15f}, stone.lighter(104), 31);
    } else if (kind == 14) {
        // A fallen trunk on the forest floor, moss along its top, and the
        // stump it broke from.
        const QColor bark(0x5e, 0x4a, 0x37);
        const QColor wood(0xb8, 0x9a, 0x6e);
        const QColor moss(0x5f, 0x7a, 0x34);
        shapes.tube({-1.6f, 0.2f, 0}, {1.5f, 0.16f, 0.1f}, 0.2f, 0.16f, bark, 8);
        shapes.tube({1.5f, 0.16f, 0.1f}, {1.53f, 0.16f, 0.1f}, 0.15f, 0.15f, wood, 8);
        shapes.box({-0.4f, 0.36f, 0.02f}, {1.4f, 0.05f, 0.16f}, moss);
        shapes.tube({-2.1f, 0.0f, -0.35f}, {-2.1f, 0.38f, -0.35f}, 0.26f, 0.22f, bark, 8);
        shapes.tube({-2.1f, 0.38f, -0.35f}, {-2.1f, 0.4f, -0.35f}, 0.21f, 0.21f, wood, 8);
    } else if (kind == 7 || kind == 8) {
        // A boulder fallen from the slope above with a couple of smaller
        // stones by it: white limestone (7, the Ventoux) or grey rock (8, the Alps).
        const QColor stone = kind == 7 ? QColor(0xbd, 0xb7, 0xa9) : QColor(0x86, 0x83, 0x7d);   // weathered, darker than the scree round them
        boulder(shapes, {0, 0.28f, 0}, {0.85f, 0.62f, 0.7f}, stone, 3);
        boulder(shapes, {1.15f, 0.1f, 0.45f}, {0.38f, 0.26f, 0.32f}, stone, 7);
        boulder(shapes, {-0.7f, 0.06f, -0.85f}, {0.26f, 0.18f, 0.24f}, stone, 11);
    } else if (kind == 9 || kind == 10) {
        // An outcrop: a slab of bedrock breaking through the scree, a smaller
        // one against it, sunk deep so it holds to a slope.
        const QColor stone = kind == 9 ? QColor(0xc6, 0xc0, 0xb2) : QColor(0x7e, 0x7b, 0x76);
        boulder(shapes, {0, 0.3f, 0}, {3.4f, 1.9f, 2.3f}, stone, 13);
        boulder(shapes, {2.9f, 0.1f, 1.3f}, {1.7f, 1.2f, 1.4f}, stone, 17);
        boulder(shapes, {-2.6f, -0.1f, -1.1f}, {1.1f, 0.8f, 1.0f}, stone.darker(108), 19);
    } else if (kind == 6) {
        // A small sailing boat at its mooring, its hull half in the water.
        const QColor hull(0xf2, 0xf0, 0xea);
        const QColor stripe(0x2f, 0x5d, 0x8c);
        constexpr float s = 1.5f;   // a 7 m yacht
        shapes.tube({-2.2f * s, 0.25f * s, 0}, {1.4f * s, 0.3f * s, 0}, 0.85f * s, 0.75f * s, hull, 10);
        shapes.tube({1.4f * s, 0.3f * s, 0}, {2.6f * s, 0.45f * s, 0}, 0.75f * s, 0.06f * s, hull, 10);
        shapes.tube({-2.25f * s, 0.62f * s, 0}, {1.5f * s, 0.66f * s, 0}, 0.62f * s, 0.55f * s, stripe, 10);
        shapes.box({-0.6f * s, 0.95f * s, 0}, {1.6f * s, 0.45f * s, 0.9f * s}, QColor(0xe4, 0xdf, 0xd2));
        shapes.tube({0.3f * s, 0.95f * s, 0}, {0.3f * s, 7.5f * s, 0}, 0.05f * s, 0.035f * s, QColor(0xc8, 0xcc, 0xd0), 5);
        shapes.tube({0.3f * s, 1.6f * s, 0}, {-2.0f * s, 1.6f * s, 0}, 0.06f * s, 0.06f * s, stripe, 5);
    } else if (kind >= 16) {
        villageProp(shapes, kind);
    } else {
        // A café table under its parasol, a chair either side.
        const bool red = kind == 4;
        const QColor canopy = red ? QColor(0xc8, 0x3a, 0x32) : QColor(0xee, 0xe4, 0xc8);
        const QColor chair = red ? QColor(0x3a, 0x34, 0x30) : QColor(0x3f, 0x6b, 0x4a);
        const QColor metal(0x4a, 0x4d, 0x52);
        shapes.tube({0, 0, 0}, {0, 0.72f, 0}, 0.035f, 0.035f, metal, 6);
        shapes.tube({0, 0.71f, 0}, {0, 0.75f, 0}, 0.4f, 0.4f, QColor(0xf2, 0xf0, 0xea), 12);
        for (const float side : {-1.0f, 1.0f}) {
            shapes.box({side * 0.68f, 0, 0}, {0.42f, 0.45f, 0.42f}, chair);
            shapes.box({side * 0.88f, 0.45f, 0}, {0.05f, 0.45f, 0.42f}, chair);
        }
        shapes.tube({0, 0.75f, 0}, {0, 2.35f, 0}, 0.025f, 0.025f, metal, 6);
        shapes.pyramid({0, 1.95f, 0}, 2.2f, 2.2f, 0.45f, canopy);
    }
    return shapes.vertices;
}

void appendIndexed(const QVector<Vertex> &shape, QVector<Vertex> &corners, QVector<quint32> &indices)
{
    static_assert(sizeof(Vertex) == 6 * sizeof(float) + sizeof(quint32), "no padding: compared as bytes");
    QHash<QByteArrayView, quint32> known;
    for (const Vertex &vertex : shape) {
        const QByteArrayView bytes(reinterpret_cast<const char *>(&vertex), sizeof(Vertex));
        const auto next = static_cast<quint32>(corners.size());
        const auto found = known.constFind(bytes);
        if (found != known.cend()) {
            indices.append(*found);
            continue;
        }
        known.insert(bytes, next);
        corners.append(vertex);
        indices.append(next);
    }
}

} // namespace GpuShapes
