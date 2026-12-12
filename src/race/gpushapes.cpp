#include "gpushapes.h"

#include "racescenery.h"

#include <array>

#include <QtMath>

#include <algorithm>
#include <cmath>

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
void crown(Builder &shapes, Dice &dice, const QVector3D &centre, const QVector3D &radii, const QColor &leaves, int balls,
           bool near)
{
    const int rings = near ? 4 : 3;
    const int segments = near ? 7 : 5;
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
    crown(shapes, dice, crownCentre, crownRadii, leaves, near ? 9 : 3, near);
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
    const int pieces = near ? 9 : 3;
    for (int piece = 0; piece < pieces; ++piece) {
        const float from = kTop * static_cast<float>(piece) / static_cast<float>(pieces);
        const float to = kTop * static_cast<float>(piece + 1) / static_cast<float>(pieces);
        const float fromRadius = 0.021f - 0.011f * from;
        const float toRadius = 0.021f - 0.011f * to;
        if (!near) {
            shapes.tube(trunkAt(from), trunkAt(to), fromRadius, toRadius, bark, 4);
            continue;
        }
        // Each piece white, with a short dark band at its top.
        const float band = to - (to - from) * dice.between(0.1f, 0.22f);
        shapes.tube(trunkAt(from), trunkAt(band), fromRadius, toRadius, bark, 6);
        shapes.tube(trunkAt(band), trunkAt(to), toRadius * 1.02f, toRadius, mark, 6);
    }
    const int clumps = near ? 7 : 4;
    for (int clump = 0; clump < clumps; ++clump) {
        const float share = static_cast<float>(clump) / static_cast<float>(clumps - 1);
        const float up = 0.46f + 0.46f * share;
        const float around = 2.4f * static_cast<float>(clump) + dice.between(-0.4f, 0.4f);
        const float out = (0.13f - 0.08f * share) * dice.between(0.8f, 1.15f);
        const QVector3D at = trunkAt(std::min(up, kTop)) + QVector3D(std::cos(around) * out, up > kTop ? up - kTop : 0.0f, std::sin(around) * out);
        if (near)   // a twig out to it
            shapes.tube(trunkAt(std::min(up - 0.05f, kTop)), at, 0.006f, 0.003f, bark.darker(115), 3);
        const float size = (0.12f - 0.04f * share) * dice.between(0.9f, 1.1f);
        shapes.ball(at, QVector3D(size, size * 0.85f, size), shade(leaves, dice, 14), near ? 4 : 3, near ? 7 : 5);
    }
}

void conifer(Builder &shapes, bool near, const QColor &needles, float slim, quint32 seed)
{
    Dice dice(seed);
    shapes.tube({0, 0, 0}, {0, 0.2f, 0}, 0.028f, 0.024f, QColor(0x5b, 0x40, 0x2c), 4);
    const int tiers = near ? 5 : 3;
    const int sides = near ? 9 : 6;
    for (int tier = 0; tier < tiers; ++tier) {
        const float share = static_cast<float>(tier) / static_cast<float>(tiers);
        const float base = 0.12f + share * 0.7f;
        const float radius = slim * (0.34f - share * 0.27f);
        const float height = 0.34f - share * 0.08f;
        shapes.tube({0, base, 0}, {0, base + height, 0}, radius, 0.004f, shade(needles, dice, 10), sides);
    }
}

void palm(Builder &shapes, bool near)
{
    const QColor bark(0x8a, 0x6a, 0x48);
    const QColor fronds(0x4f, 0x7a, 0x32);
    constexpr float kTop = 0.84f;
    const int rings = near ? 7 : 1;
    for (int ring = 0; ring < rings; ++ring) {
        const float from = kTop * static_cast<float>(ring) / static_cast<float>(rings);
        const float to = kTop * static_cast<float>(ring + 1) / static_cast<float>(rings);
        const float lean = 0.04f;   // a palm's trunk curves a little
        shapes.tube({lean * from * from, from, 0}, {lean * to * to, to, 0}, 0.042f - 0.012f * from, 0.04f - 0.012f * to,
                    ring % 2 == 0 ? bark : bark.darker(115), near ? 6 : 4);
    }
    const QVector3D top(0.04f * kTop * kTop, kTop, 0);
    shapes.ball(top, QVector3D(0.05f, 0.05f, 0.05f), fronds.darker(130), 3, 5);
    const int count = near ? 11 : 6;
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
    if (near)
        for (const QVector3D &end : {QVector3D(0.22f, 0.86f, 0.05f), QVector3D(-0.2f, 0.85f, -0.06f), QVector3D(0.0f, 0.86f, 0.2f)})
            shapes.tube({0.02f, 0.66f, 0}, end, 0.016f, 0.01f, bark, 4);
    // A flat umbrella of needles.
    const int balls = near ? 9 : 4;
    shapes.ball({0, 0.9f, 0}, QVector3D(0.24f, 0.07f, 0.24f), needles, near ? 4 : 3, near ? 8 : 6);
    for (int ball = 1; ball < balls; ++ball) {
        const float around = dice.between(0.0f, 2.0f * static_cast<float>(M_PI));
        const float out = dice.between(0.12f, 0.28f);
        shapes.ball({std::cos(around) * out, 0.88f + dice.between(-0.02f, 0.04f), std::sin(around) * out},
                    QVector3D(0.14f, 0.06f, 0.14f), shade(needles, dice, 14), near ? 4 : 3, near ? 7 : 5);
    }
}

void olive(Builder &shapes, bool near)
{
    Dice dice(23);
    const QColor bark(0x6b, 0x5d, 0x4f);
    shapes.tube({0, 0, 0}, {0.04f, 0.4f, 0}, 0.075f, 0.05f, bark, near ? 7 : 4);
    if (near) {
        shapes.tube({0.03f, 0.3f, 0}, {0.16f, 0.52f, 0.04f}, 0.035f, 0.02f, bark, 5);
        shapes.tube({0.03f, 0.3f, 0}, {-0.12f, 0.5f, -0.05f}, 0.035f, 0.02f, bark, 5);
    }
    crown(shapes, dice, {0.02f, 0.64f, 0}, QVector3D(0.34f, 0.24f, 0.34f), QColor(0x6f, 0x7a, 0x55), near ? 10 : 3, near);
}

void cypress(Builder &shapes, bool near)
{
    Dice dice(77);
    const QColor green(0x2c, 0x5a, 0x2e);
    shapes.tube({0, 0, 0}, {0, 0.08f, 0}, 0.018f, 0.016f, QColor(0x5b, 0x40, 0x2c), 4);
    shapes.ball({0, 0.5f, 0}, QVector3D(0.08f, 0.47f, 0.08f), green, near ? 7 : 5, near ? 8 : 5);
    if (near)
        for (int ball = 0; ball < 4; ++ball)
            shapes.ball({dice.between(-0.025f, 0.025f), 0.3f + 0.12f * static_cast<float>(ball), dice.between(-0.025f, 0.025f)},
                        QVector3D(0.065f, 0.2f, 0.065f) * (1.0f - 0.15f * static_cast<float>(ball)), shade(green, dice, 12), 4, 6);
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

void Builder::ball(const QVector3D &centre, const QVector3D &radii, const QColor &colour, int rings, int segments)
{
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
        shapes.box(out * 3.0f + QVector3D(0, towerTop - 5.0f, 0), {2.1f, 3.0f, 0.12f}, slate, angle);
    }
    shapes.pyramid({0, towerTop, 0}, 6.6f, 6.6f, heightM - towerTop, slate);
}

void eiffel(Builder &shapes, float heightM)
{
    const float scale = heightM / 330.0f;
    const QColor iron(0x5e, 0x50, 0x44);
    // Four legs leaning in to the first floor, the great arches between them.
    for (const float x : {-1.0f, 1.0f})
        for (const float z : {-1.0f, 1.0f})
            shapes.tube(QVector3D(x * 50, -kFootingM, z * 50) * QVector3D(scale, 1, scale),
                        QVector3D(x * 33, 57, z * 33) * scale, 8.0f * scale, 6.0f * scale, iron, 4);
    shapes.box(QVector3D(0, 55, 0) * scale, QVector3D(86, 5, 86) * scale, iron);
    struct Section {
        float from, to, fromHalf, toHalf;
    };
    for (const Section &section : {Section{60, 115, 38, 20}, Section{115, 120, 22, 22}, Section{120, 200, 15, 7},
                                   Section{200, 278, 7, 4}, Section{278, 286, 5, 5}, Section{286, 330, 2.2f, 0.5f}})
        shapes.tube(QVector3D(0, section.from, 0) * scale, QVector3D(0, section.to, 0) * scale,
                    section.fromHalf * 1.41f * scale, section.toHalf * 1.41f * scale, iron, 4);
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

void cross(Builder &shapes, float heightM)
{
    const QColor steel(0x8c, 0x90, 0x94);
    block(shapes, 0, 0, 2.2f, 2.2f, 0, heightM, steel);
    shapes.box({0, heightM * 0.78f - 1.8f, 0}, {heightM * 0.34f, 1.8f, 2.2f}, steel);
}

void fountain(Builder &shapes)
{
    const QColor stone(0xc9, 0xbf, 0xa8);
    const QColor water(0x5e, 0x8f, 0xb4);
    const QColor bronze(0x4f, 0x6e, 0x5c);
    shapes.tube({0, -1.0f, 0}, {0, 0.9f, 0}, 14.0f, 14.0f, stone, 24);
    shapes.tube({0, -1.0f, 0}, {0, 0.95f, 0}, 13.3f, 13.3f, water, 24);
    shapes.box({0, 0.9f, 0}, {1.6f, 5.2f, 1.6f}, stone);
    shapes.tube({0, 3.0f, 0}, {0, 3.4f, 0}, 3.2f, 3.2f, stone, 14);
    shapes.ball({0, 2.4f, 0}, {3.0f, 0.9f, 3.0f}, QColor(0xe4, 0xee, 0xf4), 4, 12);   // the water falling
    shapes.ball({0, 7.0f, 0}, {0.6f, 1.2f, 0.6f}, bronze, 4, 8);   // the angel
    shapes.leaf({-1.8f, 7.8f, 0}, {0, 7.0f, 0}, {0, 7.6f, -0.3f}, {-1.4f, 8.4f, -0.2f}, bronze);
    shapes.leaf({1.8f, 7.8f, 0}, {0, 7.0f, 0}, {0, 7.6f, -0.3f}, {1.4f, 8.4f, -0.2f}, bronze);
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

void windmill(Builder &shapes)
{
    const QColor stone(0xc6, 0xbe, 0xa8);
    const QColor slate(0x6a, 0x6e, 0x74);
    const QColor dark(0x3e, 0x40, 0x44);
    shapes.tube({0, -kFootingM, 0}, {0, 10.0f, 0}, 4.0f, 4.0f, stone, 14);
    shapes.tube({0, 9.6f, 0}, {0, 16.8f, 0}, 4.7f, 0.0f, slate, 14);
    shapes.tube({0, 16.6f, 0}, {0, 18.4f, 0}, 0.12f, 0.12f, slate, 4);
    shapes.box({0, 6.0f, 3.95f}, {1.0f, 1.4f, 0.2f}, QColor(0x4a, 0x42, 0x3a));
    shapes.tube({3.8f, 10.4f, 0}, {8.5f, 0.0f, 0}, 0.18f, 0.18f, QColor(0x4a, 0x3c, 0x30), 4);   // the tail beam
    // The house beside it: brick below, timber and plaster above, a slate roof.
    block(shapes, -11.0f, -1.0f, 12.0f, 8.0f, 0, 4.0f, QColor(0x9a, 0x5a, 0x40));
    block(shapes, -11.0f, -1.0f, 12.0f, 8.0f, 4.0f, 7.0f, QColor(0xd8, 0xc8, 0xa8));
    for (const float x : {-14.0f, -8.0f}) {
        shapes.box({x, 1.4f, 3.02f}, {1.2f, 1.6f, 0.1f}, dark);
        shapes.box({x, 4.8f, 3.02f}, {1.0f, 1.6f, 0.1f}, dark);
    }
    shapes.gable({-11.0f, 7.0f, -1.0f}, 13.6f, 9.0f, 5.0f, slate);
    block(shapes, -12.5f, -2.0f, 1.4f, 1.4f, 9.0f, 14.0f, QColor(0x8a, 0x4a, 0x34));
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

void oratory(Builder &shapes)
{
    const QColor stone(0xc8, 0xc4, 0xb8);
    const QColor shade(0xa8, 0xa4, 0x98);
    const QColor copper(0x6f, 0xa8, 0x8e);
    block(shapes, 0, 0, 96.0f, 30.0f, 0, 12.0f, stone);   // the long base, arched windows along it
    for (int arch = 0; arch < 16; ++arch) {
        const float x = -45.0f + static_cast<float>(arch) * 6.0f;
        if (std::abs(x) >= 16.0f)
            shapes.box({x, 3.0f, 15.02f}, {2.4f, 5.6f, 0.1f}, shade);
    }
    block(shapes, 0, -8.0f, 64.0f, 40.0f, 12.0f, 32.0f, stone);   // the body
    for (int column = 0; column < 8; ++column)
        shapes.tube({-14.0f + static_cast<float>(column) * 4.0f, 12.0f, 13.5f},
                    {-14.0f + static_cast<float>(column) * 4.0f, 38.0f, 13.5f}, 0.8f, 0.8f, stone, 8);
    shapes.box({0, 38.0f, 12.5f}, {34.0f, 4.0f, 4.0f}, stone);
    shapes.gable({0, 42.0f, 12.5f}, 4.0f, 35.0f, 8.0f, stone, static_cast<float>(M_PI) / 2.0f);   // the pediment
    // The drum ringed with columns, the green dome and its lantern.
    shapes.tube({0, 32.0f, -8.0f}, {0, 54.0f, -8.0f}, 20.0f, 20.0f, stone, 24);
    for (int column = 0; column < 20; ++column) {
        const float around = 2.0f * static_cast<float>(M_PI) * static_cast<float>(column) / 20.0f;
        const QVector3D at(20.4f * std::cos(around), 0, -8.0f + 20.4f * std::sin(around));
        shapes.tube(at + QVector3D(0, 35.0f, 0), at + QVector3D(0, 52.0f, 0), 0.6f, 0.6f, shade, 4);
    }
    shapes.dome({0, 54.0f, -8.0f}, {21.0f, 30.0f, 21.0f}, copper, 7, 24);
    shapes.tube({0, 82.0f, -8.0f}, {0, 89.0f, -8.0f}, 2.5f, 2.5f, copper, 10);
    shapes.ball({0, 90.0f, -8.0f}, {2.8f, 1.6f, 2.8f}, copper, 4, 10);
    shapes.tube({0, 90.0f, -8.0f}, {0, 97.0f, -8.0f}, 0.3f, 0.3f, copper, 4);
    shapes.box({0, 94.2f, -8.0f}, {3.6f, 0.6f, 0.6f}, copper);
    for (const float x : {-25.0f, 25.0f}) {   // the two turrets
        shapes.box({x, 32.0f, 5.0f}, {4.4f, 10.0f, 4.4f}, stone);
        shapes.dome({x, 42.0f, 5.0f}, {2.4f, 2.6f, 2.4f}, copper, 3, 10);
    }
}

void latticeTower(Builder &shapes, float heightM)
{
    const QColor red(0xc8, 0x3a, 0x2c);
    const QColor white(0xec, 0xec, 0xe8);
    const float platformM = heightM * 0.68f;
    constexpr int kBands = 7;
    for (int band = 0; band < kBands; ++band)
        block(shapes, 0, 0, 3.2f, 3.2f, platformM * static_cast<float>(band) / kBands,
              platformM * static_cast<float>(band + 1) / kBands, band % 2 ? white : red);
    shapes.box({0, platformM, 0}, {6.8f, 1.4f, 6.8f}, red);
    struct Arm {
        float x, z, topShare;
    };
    for (const Arm &arm : {Arm{-2.6f, 0, 0.86f}, Arm{-0.9f, -2.2f, 0.94f}, Arm{0, 0, 1.0f}, Arm{1.6f, 1.8f, 0.9f}, Arm{2.6f, -0.6f, 0.83f}}) {
        const float from = platformM + 1.4f;
        const float span = heightM * arm.topShare - from;
        for (int band = 0; band < 4; ++band)
            shapes.box({arm.x, from + span * static_cast<float>(band) / 4.0f, arm.z}, {0.5f, span / 4.0f, 0.5f},
                       band % 2 ? white : red);
        shapes.box({arm.x, from + span * 0.5f, arm.z}, {1.2f, span * 0.2f, 1.2f}, QColor(0x8a, 0x8e, 0x94));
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

// The Torre dell'Arma, a sixteenth-century watchtower on the point at Arma di
// Taggia: rough stone, the walls leaning in up to a string course, a taller
// block at one end, a few small windows. Its long face (+z) to the road.
void watchtower(Builder &shapes, float heightM)
{
    const QColor stone(0xa6, 0x9b, 0x85);
    const QColor weathered(0x8f, 0x86, 0x72);
    const QColor slot(0x3a, 0x34, 0x2c);
    constexpr float kWidth = 18.0f;
    constexpr float kDepth = 14.0f;
    constexpr float kBatter = 1.6f;
    const float course = heightM * 0.36f;
    batteredBlock(shapes, 0, 0, kWidth, kDepth, kWidth - kBatter, kDepth - kBatter, -kFootingM, course, stone);
    shapes.box({0, course, 0}, {kWidth - kBatter + 0.5f, 0.35f, kDepth - kBatter + 0.5f}, weathered);
    const float main = heightM * 0.78f;
    shapes.box({0, course, 0}, {kWidth - kBatter, main - course, kDepth - kBatter}, stone);
    // The taller block at the west end, darker with weather.
    const float tallX = -(kWidth - kBatter) / 2.0f + 3.2f;
    shapes.box({tallX, main, 0}, {6.4f, heightM - main, kDepth - kBatter}, weathered);
    shapes.box({tallX, main, 0}, {6.45f, 0.4f, kDepth - kBatter + 0.05f}, stone);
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
    shapes.gable({0, kWallM, front - 0.4f}, kWidth, 0.8f, 4.0f, nave);
    if (rendered)
        shapes.gable({0, kWallM - 0.05f, front + 0.28f}, kWidth + 0.8f, 0.12f, 4.3f, wood);
    shapes.tube({0, kWallM + 1.3f, front - 0.02f}, {0, kWallM + 1.3f, front + 0.06f}, 0.75f, 0.75f, rendered ? stone : spireStone, 14);
    shapes.tube({0, kWallM + 1.3f, front + 0.06f}, {0, kWallM + 1.3f, front + 0.09f}, 0.5f, 0.5f, dark, 14);
    shapes.box({0, 0, front + 0.03f}, {1.8f, 2.8f, 0.06f}, wood);
    shapes.box({0, 3.3f, front + 0.9f}, {3.2f, 0.2f, 1.8f}, slate);
    shapes.gable({0, 3.5f, front + 0.9f}, 3.2f, 1.8f, 0.9f, slate);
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

// Villa Nobel in Sanremo, where Alfred Nobel lived: three pale yellow floors
// over an arcaded ground floor, ochre shutters, a balcony across the middle,
// a grey slate mansard with a pedimented dormer and chimneys. Its front (+z)
// to the road.
void villa(Builder &shapes, float heightM)
{
    const QColor wall(0xf1, 0xda, 0xa8);
    const QColor trim(0xf6, 0xec, 0xd8);
    const QColor plinth(0xd9, 0xc3, 0x9c);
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
    shapes.gable({0, kNaveM, kLength / 2.0f - 0.3f}, kNaveWidth + 0.6f, 0.8f, 4.5f, stone);
    shapes.tube({0, kNaveM - 2.5f, front - 0.05f}, {0, kNaveM - 2.5f, front + 0.08f}, 2.3f, 2.3f, shade, 20);
    shapes.tube({0, kNaveM - 2.5f, front + 0.08f}, {0, kNaveM - 2.5f, front + 0.12f}, 1.6f, 1.6f, dark, 16);
    for (int spoke = 0; spoke < 8; ++spoke) {
        const float around = static_cast<float>(M_PI) * static_cast<float>(spoke) / 8.0f;
        shapes.box({0, kNaveM - 2.5f - 1.5f * std::sin(around), front + 0.13f}, {0.18f, 3.0f * std::sin(around) + 0.01f, 0.03f}, shade,
                   around);
    }
    // The portal: a deep arch in a gabled porch.
    shapes.box({0, 0, front}, {6.4f, 9.0f, 1.6f}, shade);
    shapes.gable({0, 9.0f, front}, 6.8f, 1.6f, 2.2f, stone);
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

void castle(Builder &shapes, float heightM)
{
    const QColor stone(0x9a, 0x92, 0x84);
    block(shapes, -3.0f, -2.0f, 18.0f, 10.0f, 0, 7.0f, stone);
    block(shapes, 0, 0, 7.0f, 7.0f, 0, heightM, stone);
    // Battlements round the top of the tower.
    for (int side = 0; side < 4; ++side) {
        const float angle = static_cast<float>(side) * static_cast<float>(M_PI) / 2.0f;
        for (int merlon = 0; merlon < 3; ++merlon) {
            const float along = -2.6f + static_cast<float>(merlon) * 2.6f;
            const QVector3D at(along * std::cos(angle) + 3.0f * std::sin(angle), heightM,
                               -along * std::sin(angle) + 3.0f * std::cos(angle));
            shapes.box(at, {1.2f, 1.0f, 1.2f}, stone, angle);
        }
    }
    shapes.tube({0, heightM, 0}, {0, heightM + 6.0f, 0}, 0.1f, 0.1f, QColor(0x40, 0x40, 0x40), 4);
    shapes.box({1.25f, heightM + 4.6f, 0}, {2.4f, 1.4f, 0.08f}, QColor(0x3a, 0x5a, 0x9c));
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
    return shapes.vertices;
}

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
        conifer(shapes, near, QColor(0x2c, 0x66, 0x44), 1.0f, 5);
        break;
    case 4:
        conifer(shapes, near, QColor(0x33, 0x6e, 0x3e), 0.85f, 9);
        break;
    case 5:
        olive(shapes, near);
        break;
    case 6:
        stonePine(shapes, near);
        break;
    case 7:
        cypress(shapes, near);
        break;
    case 8:
        palm(shapes, near);
        break;
    case 9:
        birch(shapes, near);
        break;
    case 10:   // a larch: fresh pale needles, thin open tiers
        conifer(shapes, near, QColor(0x7d, 0x9c, 0x3e), 0.72f, 17);
        break;
    default:   // a lime: a dark trunk, a tall dense rounded crown
        broadleaf(shapes, near, QColor(0x45, 0x3a, 0x30), QColor(0x4b, 0x7f, 0x2e), 0.36f, {0, 0.6f, 0},
                  QVector3D(0.3f, 0.36f, 0.3f), 61);
        break;
    }
    // The alpha byte says which: the shader shows the near shape close up, the other far away.
    for (Vertex &vertex : shapes.vertices)
        vertex.rgba = (vertex.rgba & 0x00ffffffu) | (near ? 0xff000000u : 0u);
    return shapes.vertices;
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

QVector<Vertex> prop(int kind)
{
    Builder shapes;
    if (kind == 0) {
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
    } else if (kind == 11) {
        // A 4 m length of a vine row along x: a stake at one end, the wire,
        // the trained vines a leafy hedge on short trunks, a rounder top.
        const QColor stake(0x7a, 0x62, 0x46);
        const QColor leaves(0x5c, 0x7d, 0x2e);
        const QColor sunlit(0x74, 0x95, 0x38);
        const QColor trunk(0x5a, 0x48, 0x34);
        shapes.box({-2.0f, 0, 0}, {0.07f, 1.45f, 0.07f}, stake);
        shapes.box({0, 1.05f, 0}, {4.0f, 0.02f, 0.02f}, QColor(0x8c, 0x8c, 0x88));
        // Three plants, each its own clump on a gnarled trunk, light showing between.
        constexpr std::array<float, 3> kAt{-1.3f, 0.05f, 1.35f};
        constexpr std::array<float, 3> kTall{0.62f, 0.7f, 0.58f};
        for (std::size_t plant = 0; plant < kAt.size(); ++plant) {
            shapes.box({kAt.at(plant), 0, 0}, {0.1f, 0.5f, 0.1f}, trunk);
            shapes.box({kAt.at(plant), 0.48f, 0}, {1.15f, kTall.at(plant), 0.55f}, leaves);
            shapes.box({kAt.at(plant), 0.48f + kTall.at(plant), 0}, {0.95f, 0.16f, 0.38f}, sunlit);
        }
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

} // namespace GpuShapes
