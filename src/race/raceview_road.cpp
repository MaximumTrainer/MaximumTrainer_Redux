#include "raceview.h"
#include "gpushapes.h"

#include "racecolours.h"
#include "racepose.h"
#include "racescenery.h"
#include "racesimulation.h"

#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QScopeGuard>
#include <QLinearGradient>
#include <QMatrix4x4>
#include <QPainter>
#include <QSemaphore>
#include <QThread>
#include <QThreadPool>
#include <QPainterPath>
#include <QRegion>
#include <QRadialGradient>
#include <QTime>
#include <QPolygonF>
#include <QVector3D>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <optional>

namespace {

using RaceColours::kDraft;
using RaceColours::kRoad;
using RaceColours::kSprint;
using RaceColours::kYou;
const QColor kJersey(0x5f, 0x86, 0xcc);   // darker than the top view's dots, to read on the road
const QColor kSkyTop(0x4a, 0x7f, 0xbf);
const QColor kSkyHorizon(0xb8, 0xd4, 0xec);
const QColor kGrassNear(0x4f, 0x8a, 0x3c);
const QColor kGrassFar(0x86, 0xb0, 0x6a);
const QColor kHaze(0x9c, 0xbf, 0x8a);
const QColor kShorts(0x2b, 0x2d, 0x33);
const QColor kTyre(0x1c, 0x1d, 0x20);
const QColor kTrunk(0x6b, 0x4a, 0x2f);
const QColor kFarRidge(0x8f, 0xa9, 0xc4);
const QColor kNearRidge(0x7d, 0x9e, 0x86);

constexpr double kRoadHalfWidthM = 3.6;
constexpr double kLaneSpacingM = 1.0;
constexpr int kLanes = 6;
constexpr double kVergeWidthM = 30.0;     // grass either side, at the road's height
constexpr double kElevationScale = 1.5;   // climbs drawn steeper than they are, so they read as climbs
constexpr double kCameraBackM = 8.0;
constexpr double kCameraUpM = 3.4;
constexpr double kLookAheadM = 18.0;
constexpr double kTurnChordM = 22.0;      // the camera faces where the road is 22 m on
constexpr double kCameraTurnSec = 0.6;    // how quickly the camera follows a bend
constexpr double kPitchShare = 0.6;       // tilts with 60 % of the slope, so climbs look like ramps
constexpr double kViewDistanceM = 400.0;
constexpr double kSceneryRangeM = 260.0;
constexpr double kNearM = 0.3;
constexpr double kFovDeg = 60.0;
constexpr double kNameRangeM = 30.0;
constexpr double kPostSpacingM = 10.0;
constexpr double kTreeSlotM = 13.0;
constexpr double kTreeClearanceM = kRoadHalfWidthM + 2.5;
constexpr double kPostClearanceM = kRoadHalfWidthM + 0.3;
constexpr double kRealVergeWidthM = 14.0;   // with real ground around the road, less made-up grass
constexpr int kTerrainPixel = 3;            // the ground is drawn at a third of the size, then scaled up
constexpr double kTerrainFarM = 32000.0;
constexpr double kTerrainNearM = 6.0;
constexpr double kHazeM = 11000.0;          // a third of the way into the haze at 4.5 km
constexpr double kEarthRadiusM = 6371000.0;
constexpr double kBuildingRangeM = 9000.0;
constexpr double kHairpinSignRangeM = 350.0;
constexpr double kBarrierRangeM = 220.0;
constexpr double kLeadInM = 80.0;     // road drawn behind the start grid
constexpr double kStartGridM = 40.0;  // the furthest back a rider lines up
constexpr double kLampRangeM = 260.0;
const QColor kGroundHaze(0xa9, 0xc2, 0xd6);

QColor fade(const QColor &near, const QColor &far, double share)
{
    const double t = std::clamp(share, 0.0, 1.0);
    return QColor::fromRgbF(static_cast<float>(near.redF() + (far.redF() - near.redF()) * t),
                            static_cast<float>(near.greenF() + (far.greenF() - near.greenF()) * t),
                            static_cast<float>(near.blueF() + (far.blueF() - near.blueF()) * t));
}

// 0..1, the same for the same slot every lap.
double scatter(qint64 slot, int salt)
{
    quint64 x = static_cast<quint64>(slot) * 0x9E3779B97F4A7C15ULL + static_cast<quint64>(salt) * 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 31;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 29;
    return static_cast<double>(x % 10000) / 10000.0;
}

double wrapAngle(double radians)
{
    return std::remainder(radians, 2.0 * M_PI);
}

// Projects points seen by a camera onto the map area.
class Lens
{
public:
    Lens(const QVector3D &eye, const QVector3D &target, const QRectF &area) : m_area(area)
    {
        m_view.lookAt(eye, target, QVector3D(0, 1, 0));
        m_focalPx = area.height() / 2.0 / std::tan(qDegreesToRadians(kFovDeg) / 2.0);
    }

    /// Screen point and depth (m in front of the camera); empty behind it.
    std::optional<std::pair<QPointF, double>> project(const QVector3D &world) const
    {
        const QVector3D seen = m_view.map(world);
        const double depth = -seen.z();
        if (depth < kNearM)
            return std::nullopt;
        return std::make_pair(QPointF(m_area.center().x() + seen.x() * m_focalPx / depth,
                                      m_area.center().y() - seen.y() * m_focalPx / depth),
                              depth);
    }
    /// Metres in front of the camera, negative behind it.
    double depthOf(const QVector3D &world) const { return -m_view.map(world).z(); }
    double pixels(double metres, double depth) const { return metres * m_focalPx / depth; }
    double focalPx() const { return m_focalPx; }
    const QMatrix4x4 &view() const { return m_view; }
    /// Where the level horizon straight ahead sits on screen.
    double horizonY() const
    {
        const QVector3D forward = m_view.inverted().mapVector(QVector3D(0, 0, -1));
        const double level = std::hypot(forward.x(), forward.z());
        const double pitch = std::atan2(forward.y(), level);
        return m_area.center().y() + std::tan(pitch) * m_focalPx;
    }

private:
    QMatrix4x4 m_view;
    QRectF m_area;
    double m_focalPx = 1.0;
};

enum class Pose {
    Seated,
    Climbing,    // out of the saddle at a low cadence, the bike swaying gently
    Sprinting,   // out of the saddle, low over the bars, throwing the bike side to side
};

struct RiderLook {
    QColor jersey;
    int number = 0;
    double pedalPhase = 0.0;   // radians
    bool sprintFlash = false;
    Pose pose = Pose::Seated;
    bool drafting = false;
    bool ghost = false;   // no shadow, no bib: it is drawn again as a glow
};

// A rider on a bike, built in 3D around \a ground so it turns, climbs and
// leans with the road: \a forward along the bike, \a right across it, \a up
// through the frame (tilted when leaning). Out of the saddle the bike rocks
// from side to side with each stroke while the rider stays over it. Returns
// the screen y of the top of the helmet (for the name tag), or nothing when
// off screen. Without \a bodyToo only the race number is painted: the
// graphics card draws the rest (buildRider).
std::optional<double> drawRider(QPainter &painter, const Lens &lens, const QVector3D &ground, const QVector3D &forward,
                                const QVector3D &right, const QVector3D &up, const QVector3D &cameraForward,
                                const RiderLook &look, bool bodyToo = true)
{
    const auto groundOnScreen = lens.project(ground);
    if (!groundOnScreen)
        return std::nullopt;
    const double pxPerM = lens.pixels(1.0, groundOnScreen->second);
    // The bike swings towards the pedal going down; the body leans a little the other way.
    const double rockAmplitude = look.pose == Pose::Sprinting ? 0.3 : look.pose == Pose::Climbing ? 0.13 : 0.0;
    const bool sprint = look.pose == Pose::Sprinting;
    // > 0 while the right leg drives down (and the right arm pulls), < 0 for the left.
    const double drive = -std::cos(look.pedalPhase);
    // A sprinter throws the bike away from the leg that drives down, furthest mid stroke.
    const double rock = sprint ? -rockAmplitude * drive : rockAmplitude * std::sin(look.pedalPhase);
    auto tilted = [&](double angle) {
        return (up * static_cast<float>(std::cos(angle)) + right * static_cast<float>(std::sin(angle))).normalized();
    };
    const QVector3D bikeUp = tilted(rock);
    const QVector3D bodyUp = tilted((sprint ? -0.15 : -0.25) * rock);
    auto point = [&](double alongM, double acrossM, double upM, const QVector3D &upAxis) {
        const QVector3D acrossAxis = QVector3D::crossProduct(forward, upAxis).normalized();
        return ground + forward * static_cast<float>(alongM) + acrossAxis * static_cast<float>(acrossM)
            + upAxis * static_cast<float>(upM);
    };
    const QVector3D level(0, 1, 0);
    auto projectOn = [&](const QVector3D &axis, double alongM, double acrossM, double upM) -> std::optional<QPointF> {
        const auto projected = lens.project(point(alongM, acrossM, upM, axis));
        return projected ? std::optional<QPointF>(projected->first) : std::nullopt;
    };
    auto at = [&](double alongM, double acrossM, double upM) { return projectOn(bikeUp, alongM, acrossM, upM); };
    auto body = [&](double alongM, double acrossM, double upM) { return projectOn(bodyUp, alongM, acrossM, upM); };
    auto ring = [&](double alongR, double acrossR) {
        QPolygonF outline;
        for (int step = 0; step < 16; ++step) {
            const double angle = step * M_PI / 8.0;
            if (const auto projected = lens.project(point(alongR * std::cos(angle), acrossR * std::sin(angle), 0.01, level)))
                outline.append(projected->first);
        }
        return outline;
    };
    auto stroke = [&](const QColor &colour, double widthM, std::initializer_list<std::optional<QPointF>> points) {
        if (!bodyToo)
            return;
        QPolygonF line;
        for (const auto &projected : points) {
            if (!projected)
                return;
            line.append(*projected);
        }
        painter.setPen(QPen(colour, std::max(1.0, widthM * pxPerM), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolyline(line);
    };

    painter.setPen(Qt::NoPen);
    if (!look.ghost && bodyToo) {
        painter.setBrush(QColor(0, 0, 0, 70));
        painter.drawPolygon(ring(0.75, 0.3));
    }
    if (look.drafting && bodyToo) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(kDraft, std::max(1.5, 0.06 * pxPerM)));
        painter.drawPolygon(ring(0.95, 0.5));
    }
    if (pxPerM * 1.5 < 7.0) {   // far away: a speck in the jersey colour
        const auto body = at(0.0, 0.0, 0.8);
        if (!body)
            return std::nullopt;
        const double radius = std::max(1.5, 0.35 * pxPerM);
        if (bodyToo) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(look.jersey);
            painter.drawEllipse(*body, radius, radius * 1.5);
        }
        return body->y() - radius * 1.5;
    }

    // Wheels and frame: edge on from behind, round from the side.
    constexpr double kWheelR = 0.34;
    constexpr double kHubM = 0.5;
    for (const double hub : {-kHubM, kHubM}) {
        if (!bodyToo)
            break;
        QPolygonF wheel;
        for (int step = 0; step <= 16; ++step) {
            const double angle = step * M_PI / 8.0;
            if (const auto projected = at(hub + kWheelR * std::cos(angle), 0.0, kWheelR + kWheelR * std::sin(angle)))
                wheel.append(*projected);
        }
        painter.setPen(QPen(kTyre, std::max(1.5, 0.045 * pxPerM)));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolyline(wheel);
    }
    const QColor frame(0x3a, 0x3d, 0x44);
    stroke(frame, 0.035, {at(-kHubM, 0, kWheelR), at(-0.05, 0, 0.3), at(-0.2, 0, 0.85), at(0.42, 0, 0.92), at(kHubM, 0, kWheelR)});
    stroke(frame, 0.035, {at(-0.05, 0, 0.3), at(0.42, 0, 0.92)});
    // A drop bar: stem, the bar across, hoods forward, drops curling down and back.
    const QColor tape(0x22, 0x23, 0x27);
    stroke(frame, 0.03, {at(0.42, 0, 0.92), at(0.48, 0, 0.95)});
    stroke(tape, 0.028, {at(0.48, -0.2, 0.95), at(0.48, 0.2, 0.95)});
    for (const int side : {-1, 1})
        stroke(tape, 0.028, {at(0.48, side * 0.2, 0.95), at(0.54, side * 0.2, 0.97), at(0.57, side * 0.2, 0.9),
                             at(0.54, side * 0.2, 0.83), at(0.47, side * 0.2, 0.84)});

    // Seated; climbing out of the saddle, standing on the pedals with the
    // hips well above the saddle, so the head rises over the seated riders;
    // sprinting, hips up and forward, shoulders lower over the bars.
    struct Stance {
        double hipAlong, hipUp, shoulderAlong, shoulderUp, headAlong, headUp;
    };
    const Stance stance = look.pose == Pose::Sprinting ? Stance{0.12, 1.1, 0.46, 1.28, 0.16, 0.13}
        : look.pose == Pose::Climbing                  ? Stance{0.04, 1.12, 0.3, 1.42, 0.13, 0.16}
                                                       : Stance{-0.2, 0.88, 0.2, 1.18, 0.14, 0.16};
    // In a sprint the body drops onto each stroke, twice a turn, and the
    // shoulders roll: the pulling side dips and comes forward.
    const double bob = sprint ? 0.035 * std::cos(2.0 * look.pedalPhase) : 0.0;
    const double roll = sprint ? drive : 0.0;
    const double hipAlong = stance.hipAlong;
    const double hipUp = stance.hipUp - bob;
    const double shoulderAlong = stance.shoulderAlong;
    const double shoulderUp = stance.shoulderUp - bob * 0.8;

    // Legs round the cranks, half a turn apart; the far leg first. The feet
    // ride the bike's pedals, the hips and knees go with the body.
    constexpr double kCrankM = 0.17;
    const auto rightHip = lens.project(point(0, 0.2, 0.6, up));
    const auto leftHip = lens.project(point(0, -0.2, 0.6, up));
    const bool rightIsFar = rightHip && leftHip && rightHip->second > leftHip->second;
    for (const int side : {rightIsFar ? 1 : -1, rightIsFar ? -1 : 1}) {
        const double angle = look.pedalPhase + (side > 0 ? M_PI : 0.0);
        const double footAlong = -0.05 + kCrankM * std::cos(angle);
        const double footUp = 0.3 + kCrankM * std::sin(angle);
        const double kneeAlong = (hipAlong + footAlong) / 2.0 + (look.pose == Pose::Seated ? 0.2 : 0.14);
        const double kneeUp = (hipUp + footUp) / 2.0 + 0.1;
        stroke(kShorts, 0.12, {body(hipAlong, side * 0.1, hipUp), body(kneeAlong, side * 0.12, kneeUp)});
        stroke(kShorts.lighter(130), 0.09, {body(kneeAlong, side * 0.12, kneeUp), at(footAlong, side * 0.12, footUp)});
        stroke(Qt::white, 0.08, {at(footAlong - 0.04, side * 0.12, footUp), at(footAlong + 0.06, side * 0.12, footUp)});
    }

    // Back, arms to the bars (bent low in a sprint), helmet.
    if (look.sprintFlash)
        stroke(kSprint, 0.44, {body(hipAlong + 0.02, 0, hipUp + 0.04), body(shoulderAlong, 0, shoulderUp)});
    stroke(look.jersey, 0.36, {body(hipAlong + 0.02, 0, hipUp + 0.04), body(shoulderAlong, 0, shoulderUp)});
    auto shoulderOn = [&](int side) {
        const double pull = side * roll;   // > 0 on the side pulling on the bar
        return body(shoulderAlong + 0.05 * pull, side * 0.17, shoulderUp - 0.01 - 0.06 * pull);
    };
    if (sprint)
        stroke(look.jersey, 0.16, {shoulderOn(-1), shoulderOn(1)});
    for (const int side : {-1, 1}) {
        const auto shoulder = shoulderOn(side);
        // On the hoods; in the drops for a sprint.
        const auto hand = sprint ? at(0.53, side * 0.2, 0.86) : at(0.52, side * 0.2, 0.97);
        if (sprint) {
            const double pull = side * roll;
            stroke(look.jersey.darker(115), 0.08,
                   {shoulder, body(0.38 - 0.04 * pull, side * (0.3 + 0.07 * pull), 0.98 - 0.05 * pull), hand});
        } else {
            stroke(look.jersey.darker(115), 0.08, {shoulder, hand});
        }
    }
    // The head stays low and steady between the rolling shoulders.
    const auto head = lens.project(point(shoulderAlong + stance.headAlong, sprint ? 0.02 * roll : 0.0,
                                         shoulderUp + stance.headUp + bob * 0.5, bodyUp));
    if (!head)
        return std::nullopt;
    const double headR = lens.pixels(0.12, head->second);
    painter.setPen(Qt::NoPen);
    if (bodyToo) {
        painter.setBrush(look.jersey.darker(140));
        painter.drawEllipse(head->first, headR, headR);
    }

    // The race number on the back, while you see the rider's back.
    const double fromBehind = QVector3D::dotProduct(forward, cameraForward);
    const auto bibCentre = body((hipAlong + shoulderAlong) / 2.0, 0, (hipUp + shoulderUp) / 2.0 + 0.02);
    const double bibHeight = 0.16 * pxPerM;
    if (!look.ghost && fromBehind > 0.5 && bibCentre && bibHeight >= 9.0) {
        const QRectF bib(bibCentre->x() - bibHeight * 0.7, bibCentre->y() - bibHeight / 2, bibHeight * 1.4, bibHeight);
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(bib, 0.02 * pxPerM, 0.02 * pxPerM);
        QFont bibFont = painter.font();
        bibFont.setBold(true);
        bibFont.setPixelSize(static_cast<int>(std::clamp(bibHeight * 0.8, 7.0, 40.0)));
        painter.setFont(bibFont);
        painter.setPen(Qt::black);
        painter.drawText(bib, Qt::AlignCenter, QString::number(look.number));
    }
    return head->first.y() - headR;
}

// Your best ride on the course, as a rider of light: the same rider drawn
// off screen, turned into a pale silhouette with a soft halo, fading out
// towards the wheels so it floats over the road, and shimmering a little.
// Returns the screen y of the top of its head, as drawRider does.
std::optional<double> drawGhost(QPainter &painter, const Lens &lens, const QVector3D &ground, const QVector3D &forward,
                                const QVector3D &right, const QVector3D &up, const QVector3D &cameraForward,
                                RiderLook look, const QPointF &base, double pxPerM, double shimmer)
{
    constexpr int kMaxLayerPx = 1400;
    const QRectF box(base.x() - 1.7 * pxPerM, base.y() - 2.5 * pxPerM, 3.4 * pxPerM, 3.1 * pxPerM);
    const QRect pixels = box.toAlignedRect().intersected(painter.window());
    if (pixels.isEmpty() || pixels.width() > kMaxLayerPx || pixels.height() > kMaxLayerPx)
        return std::nullopt;
    const double ratio = painter.device()->devicePixelRatioF();
    QImage rider((pixels.size() * ratio), QImage::Format_ARGB32_Premultiplied);
    rider.setDevicePixelRatio(ratio);
    rider.fill(Qt::transparent);
    look.ghost = true;
    look.jersey = QColor(0xe8, 0xf6, 0xff);
    std::optional<double> top;
    {
        QPainter layer(&rider);
        layer.setRenderHint(QPainter::Antialiasing);
        layer.setFont(painter.font());
        layer.translate(-pixels.topLeft());
        top = drawRider(layer, lens, ground, forward, right, up, cameraForward, look);
    }
    if (!top)
        return std::nullopt;

    QImage light = rider;
    {
        QPainter tint(&light);
        tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
        QLinearGradient glow(0, 0, 0, pixels.height());
        glow.setColorAt(0.0, QColor(0xf4, 0xfb, 0xff));
        glow.setColorAt(1.0, RaceColours::kGhost);
        tint.fillRect(QRectF(QPointF(0, 0), QSizeF(pixels.size())), glow);
    }
    const QSize blurred = (light.size() / 6).expandedTo(QSize(1, 1));
    const QImage halo = light.scaled(blurred, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                            .scaled(light.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    QImage ghost(rider.size(), QImage::Format_ARGB32_Premultiplied);
    ghost.setDevicePixelRatio(ratio);
    ghost.fill(Qt::transparent);
    {
        QPainter compose(&ghost);
        const QRectF all(QPointF(0, 0), QSizeF(pixels.size()));
        compose.setOpacity(0.75);
        compose.drawImage(all, halo);
        compose.setOpacity(0.5);
        compose.drawImage(all, light);
        compose.setOpacity(0.32);
        compose.drawImage(all, rider);
        compose.setOpacity(1.0);
        compose.setCompositionMode(QPainter::CompositionMode_DestinationIn);
        const double feet = base.y() - pixels.top();
        QLinearGradient floating(0, feet - 1.1 * pxPerM, 0, feet + 0.2 * pxPerM);
        floating.setColorAt(0.0, QColor(0, 0, 0, 255));
        floating.setColorAt(1.0, QColor(0, 0, 0, 25));
        compose.fillRect(all, floating);
    }
    painter.save();
    painter.setOpacity(painter.opacity() * shimmer);
    painter.drawImage(pixels.topLeft(), ghost);
    painter.restore();
    return top;
}

// Hills or mountains on the horizon, fixed to the compass so they swing past
// as the road turns. \a heightDeg is how high the tallest peaks rise.
void paintRidge(QPainter &painter, const QRectF &area, double horizonY, double focalPx, double cameraYaw,
                double heightDeg, double seed, const QColor &colour)
{
    QPolygonF ridge;
    ridge.append(QPointF(area.left(), horizonY + 2));
    const int columns = static_cast<int>(area.width() / 8.0) + 2;
    for (int column = 0; column < columns; ++column) {
        const double x = area.left() + column * 8.0;
        const double azimuth = cameraYaw - std::atan((x - area.center().x()) / focalPx);
        const double shape = 0.55 + 0.25 * std::sin(3 * azimuth + seed) + 0.15 * std::sin(7 * azimuth + 2 * seed)
            + 0.05 * std::sin(17 * azimuth + seed);
        ridge.append(QPointF(x, horizonY - std::tan(qDegreesToRadians(heightDeg * shape)) * focalPx));
    }
    ridge.append(QPointF(area.right() + 8, horizonY + 2));
    painter.setPen(Qt::NoPen);
    painter.setBrush(colour);
    painter.drawPolygon(ridge);
}


using RaceScenery::Cover;

QColor coverColour(Cover cover)
{
    return QColor::fromRgb(RaceScenery::Surroundings::coverRgb(cover));
}

// Smooth noise, 0..1, varying over about \a cellM.
double smoothNoise(double x, double y, double cellM, int salt)
{
    const double fx = x / cellM;
    const double fy = y / cellM;
    const auto cx = static_cast<qint64>(std::floor(fx));
    const auto cy = static_cast<qint64>(std::floor(fy));
    const double tx = (fx - cx) * (fx - cx) * (3.0 - 2.0 * (fx - cx));
    const double ty = (fy - cy) * (fy - cy) * (3.0 - 2.0 * (fy - cy));
    auto at = [&](qint64 ix, qint64 iy) { return scatter(ix * 92821 + iy, salt); };
    const double south = at(cx, cy) + (at(cx + 1, cy) - at(cx, cy)) * tx;
    const double north = at(cx, cy + 1) + (at(cx + 1, cy + 1) - at(cx, cy + 1)) * tx;
    return south + (north - south) * ty;
}

// How far into the haze something \a distanceM away is, 0..1.
double hazeShare(double distanceM)
{
    return 1.0 - std::exp(-distanceM / kHazeM);
}

// How high on screen the ground reaches, per column of the ground image, by
// how far out it was walked: whatever stands further off and lower down is
// behind a hill.
class Skyline
{
public:
    /// The distances the ground is walked out to, the same for every column.
    static const QVector<double> &distances()
    {
        static const QVector<double> steps = [] {
            QVector<double> result;
            double distance = kTerrainNearM;
            while (distance < kTerrainFarM) {
                result.append(distance);
                distance += std::max(2.5, distance * 0.025);
            }
            return result;
        }();
        return steps;
    }

    void reset(const QRectF &area, int columns, int rows)
    {
        m_area = area;
        m_columns = columns;
        m_rows.fill(static_cast<qint16>(rows), static_cast<qsizetype>(columns) * distances().size());
    }
    bool isEmpty() const { return m_columns == 0; }
    /// The top of the ground drawn in \a column once it was walked out to
    /// step \a step, and (with \a onwards) every step after it.
    void reach(int column, qsizetype step, int row, bool onwards = false)
    {
        const qsizetype steps = distances().size();
        if (step >= steps)
            return;
        auto first = m_rows.begin() + column * steps + step;
        if (onwards)
            std::fill(first, m_rows.begin() + (column + 1) * steps, static_cast<qint16>(row));
        else
            *first = static_cast<qint16>(row);
    }

    /// Whether a point on screen, \a distanceM away, is behind nearer ground.
    /// Road and riders stand on that ground, so it only counts from a little nearer.
    bool hides(const QPointF &screen, double distanceM, double marginRows = 1.5) const
    {
        const qsizetype step = stepBefore(distanceM);
        if (step < 0)
            return false;
        const int column = static_cast<int>((screen.x() - m_area.left()) / kTerrainPixel);
        if (column < 0 || column >= m_columns)
            return false;
        const double row = (screen.y() - m_area.top()) / kTerrainPixel;
        return row > m_rows.at(column * distances().size() + step) + marginRows;
    }

    /// The part of the screen where something \a distanceM away can be seen.
    QPainterPath openAt(double distanceM) const
    {
        QPainterPath open;
        const qsizetype step = stepBefore(distanceM);
        if (step < 0) {
            open.addRect(m_area);
            return open;
        }
        QPolygonF outline;
        outline.append(m_area.topLeft());
        for (int column = 0; column < m_columns; ++column) {
            const double y = m_area.top() + (m_rows.at(column * distances().size() + step) + 1.0) * kTerrainPixel;
            outline.append(QPointF(m_area.left() + column * kTerrainPixel, y));
            outline.append(QPointF(m_area.left() + (column + 1) * kTerrainPixel, y));
        }
        outline.append(m_area.topRight());
        open.addPolygon(outline);
        open.closeSubpath();
        return open;
    }

    /// Where nearer ground covers part of \a box (on screen), something
    /// whose nearest point is \a distanceM away: nothing when it is all in
    /// the open, an empty region when it is all hidden, else the open part.
    /// Whole terrain pixels, so a region: much cheaper to clip to than a path.
    std::optional<QRegion> coverOver(const QRectF &box, double distanceM) const
    {
        // The street in front of a building is about its own height: the
        // coarse ground there only nibbled at its foot, frame by frame.
        constexpr double kOwnStreetM = 15.0;
        const qsizetype step = stepAt(distanceM - kOwnStreetM);
        if (step < 0)
            return std::nullopt;
        const qsizetype steps = distances().size();
        const int first = std::max(0, static_cast<int>((box.left() - m_area.left()) / kTerrainPixel));
        const int last = std::min(m_columns - 1, static_cast<int>((box.right() - m_area.left()) / kTerrainPixel));
        if (first > last)
            return std::nullopt;
        const double boxTop = (box.top() - m_area.top()) / kTerrainPixel;
        const double boxBottom = (box.bottom() - m_area.top()) / kTerrainPixel;
        bool covered = false;
        bool open = false;
        for (int column = first; column <= last; ++column) {
            const int row = m_rows.at(column * steps + step);
            covered = covered || row + 1 < boxBottom;
            open = open || row + 1 > boxTop;
        }
        if (!covered)
            return std::nullopt;
        QRegion region;
        if (!open)
            return region;
        // Open all the way up: a pitched roof rises above the walls' box.
        const int left = qRound(m_area.left());
        const int top = qRound(m_area.top());
        int runStart = first;
        for (int column = first; column <= last; ++column) {
            const int row = m_rows.at(column * steps + step);
            if (column < last && m_rows.at((column + 1) * steps + step) == row)
                continue;
            const int bottom = top + (row + 1) * kTerrainPixel;
            if (bottom > top)
                region += QRect(QPoint(left + runStart * kTerrainPixel, top),
                                QPoint(left + (column + 1) * kTerrainPixel - 1, bottom - 1));
            runStart = column + 1;
        }
        return region;
    }

private:
    qsizetype stepAt(double distanceM) const
    {
        if (m_columns == 0)
            return -1;
        const QVector<double> &steps = distances();
        const auto after = std::upper_bound(steps.cbegin(), steps.cend(), distanceM);
        return (after - steps.cbegin()) - 1;
    }
    qsizetype stepBefore(double distanceM) const
    {
        if (m_columns == 0)
            return -1;
        const double nearer = distanceM * 0.9 - 30.0;
        const QVector<double> &steps = distances();
        const auto after = std::upper_bound(steps.cbegin(), steps.cend(), nearer);
        return (after - steps.cbegin()) - 1;
    }

    QRectF m_area;
    int m_columns = 0;
    QVector<qint16> m_rows;
};

// The real ground out to the horizon, in the old "voxel space" manner: for
// each column of pixels, walk out along the ground and draw each piece that
// rises above all that is nearer. Cheap enough to redo every frame.
void paintTerrain(QPainter &painter, QImage &buffer, Skyline &skyline, const QRectF &area, const Lens &lens,
                  const QVector3D &eye, const RaceScenery::Surroundings &land, const QPointF &origin,
                  double originElevation, bool skylineOnly = false)
{
    const int width = static_cast<int>(std::ceil(area.width() / kTerrainPixel));
    const int height = static_cast<int>(std::ceil(area.height() / kTerrainPixel));
    if (width <= 0 || height <= 0)
        return;
    if (buffer.size() != QSize(width, height))
        buffer = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    buffer.fill(Qt::transparent);
    auto *pixels = reinterpret_cast<QRgb *>(buffer.bits());
    const qsizetype stride = buffer.bytesPerLine() / static_cast<qsizetype>(sizeof(QRgb));

    const QMatrix4x4 &view = lens.view();
    const QMatrix4x4 inverse = view.inverted();
    const double focal = lens.focalPx();
    const QPointF centre = area.center();
    const QVector3D up = view.mapVector(QVector3D(0, 1, 0));
    const QVector3D level = view.map(QVector3D(eye.x(), 0.0f, eye.z()));
    const int horizonRow = std::clamp(static_cast<int>(std::ceil((lens.horizonY() - area.top()) / kTerrainPixel)), 0, height);
    const QRgb farHaze = kGroundHaze.rgb();
    skyline.reset(area, width, height);
    const QVector<double> &steps = Skyline::distances();

    // Each column is its own: split them across the cores.
    auto drawColumn = [&](int column) {
        const double screenX = area.left() + (column + 0.5) * kTerrainPixel;
        QVector3D ray = inverse.mapVector(QVector3D(static_cast<float>((screenX - centre.x()) / focal), 0.0f, -1.0f));
        ray.setY(0.0f);
        if (ray.lengthSquared() < 1e-6f)
            return;
        ray.normalize();
        const QVector3D along = view.mapVector(ray);
        int limit = height;   // rows from here down are drawn
        QRgb previous = 0;    // the last piece drawn, blended into down the column
        const double rowPerUnit = focal / kTerrainPixel;
        const double centreRow = (centre.y() - area.top()) / kTerrainPixel;
        qsizetype step = 0;
        for (; step < steps.size() && limit > 0; ++step) {
            skyline.reach(column, step, limit);
            const double distance = steps.at(step);
            const QPointF map(origin.x() + eye.x() + ray.x() * distance, origin.y() - eye.z() - ray.z() * distance);
            if (!land.contains(map))
                break;
            const double sink = (originElevation * kElevationScale) + distance * distance / (2.0 * kEarthRadiusM);
            const QVector3D flat = level + along * static_cast<float>(distance);
            // Nothing further on can show once even the highest ground there
            // would be hidden: a summit rises on screen less the further off it is.
            const double highest = land.highestM() * kElevationScale - sink;
            const QVector3D peak = flat + up * static_cast<float>(highest);
            if (-peak.z() > kNearM && highest > eye.y() && centreRow - peak.y() * rowPerUnit / -peak.z() >= limit)
                break;
            const double rise = land.heightAt(map) * kElevationScale - sink;
            const QVector3D seen = flat + up * static_cast<float>(rise);
            const double depth = -seen.z();
            if (depth < kNearM)
                continue;
            const double topExact = centreRow - seen.y() * rowPerUnit / depth;
            const int top = std::max(0, static_cast<int>(std::ceil(topExact)));
            if (top >= limit)
                continue;
            if (skylineOnly) {
                limit = top;
                skyline.reach(column, step, limit);
                continue;
            }
            const quint32 rgb = distance < 1500.0 ? land.smoothColourAt(map) : land.colourAt(map);
            double light = 1.0;
            if (distance < 3000.0) {
                // Texture: clumps of tree crowns in a forest, patches elsewhere.
                const Cover cover = land.coverAt(map);
                const bool trees = cover == Cover::Forest || cover == Cover::Conifer || cover == Cover::Park;
                const double noise = smoothNoise(map.x(), map.y(), trees ? 7.0 : 18.0, 7);
                light += (noise - 0.5) * (trees ? 0.45 : 0.2) * (1.0 - distance / 3000.0);
            }
            const double haze = hazeShare(distance);
            auto channel = [&](int shift, int hazeValue) {
                return static_cast<int>(std::clamp(((rgb >> shift) & 0xff) * light * (1.0 - haze) + hazeValue * haze, 0.0, 255.0));
            };
            const QRgb colour = qRgb(channel(16, kGroundHaze.red()), channel(8, kGroundHaze.green()),
                                     channel(0, kGroundHaze.blue()));
            const int span = limit - top;
            if (previous == 0 || span < 3) {
                for (int row = top; row < limit; ++row)
                    pixels[row * stride + column] = colour;
            } else {
                for (int row = top; row < limit; ++row) {
                    const int t = (row - top) * 256 / span;
                    pixels[row * stride + column] = qRgb((qRed(colour) * (256 - t) + qRed(previous) * t) >> 8,
                                                         (qGreen(colour) * (256 - t) + qGreen(previous) * t) >> 8,
                                                         (qBlue(colour) * (256 - t) + qBlue(previous) * t) >> 8);
                }
            }
            // The row above, covered in part: a ridge against the sky gets a
            // soft edge instead of steps. Anything rising behind paints over it.
            if (top > 0) {
                const int cover = static_cast<int>(std::clamp(top - topExact, 0.0, 1.0) * 255.0);
                pixels[(top - 1) * stride + column] = qPremultiply(qRgba(qRed(colour), qGreen(colour), qBlue(colour), cover));
            }
            previous = colour;
            limit = top;
            skyline.reach(column, step, limit);
        }
        skyline.reach(column, step, limit, true);
        if (skylineOnly)
            return;
        // Past the end of the map, level haze down to the horizon.
        for (int row = horizonRow; row < limit; ++row)
            pixels[row * stride + column] = farHaze;
    };
    auto drawColumns = [&](int from, int to) {
        for (int column = from; column < to; ++column)
            drawColumn(column);
    };
#if QT_CONFIG(thread)
    const int chunks = std::clamp(QThread::idealThreadCount(), 1, 8);
    if (chunks > 1) {
        QSemaphore done;
        for (int chunk = 1; chunk < chunks; ++chunk) {
            QThreadPool::globalInstance()->start([&, chunk]() {
                drawColumns(width * chunk / chunks, width * (chunk + 1) / chunks);
                done.release();
            });
        }
        drawColumns(0, width / chunks);
        done.acquire(chunks - 1);
    } else {
        drawColumns(0, width);
    }
#else
    drawColumns(0, width);
#endif
    if (skylineOnly)
        return;
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(QRectF(area.left(), area.top(), width * kTerrainPixel, height * kTerrainPixel), buffer);
    painter.restore();
}

/// Which part of a building to draw: near buildings are painted wall piece
/// by wall piece, each sorted by its own depth, so a long block and the
/// houses around it overlap the right way.
struct BuildingPart {
    int wall = -1;          // the wall (footprint edge) to draw; -1 for all of them
    double fromU = 0.0;     // the stretch of that wall, 0..1 along it
    double toU = 1.0;
    bool walls = true;
    bool roof = true;
};

// What the local houses add to their walls: shutters on the Riviera and in
// Provence, iron balconies in Paris, wooden ones in the Alps, a cornice in
// New York, stacked balconies on Montreal's plexes.
enum class HouseStyle { Plain, Riviera, Provence, Alpine, Paris, NewYork, Montreal };

HouseStyle houseStyleNamed(const QString &name)
{
    if (name == QLatin1String("riviera"))
        return HouseStyle::Riviera;
    if (name == QLatin1String("provence"))
        return HouseStyle::Provence;
    if (name == QLatin1String("alpine"))
        return HouseStyle::Alpine;
    if (name == QLatin1String("paris"))
        return HouseStyle::Paris;
    if (name == QLatin1String("newyork"))
        return HouseStyle::NewYork;
    if (name == QLatin1String("montreal"))
        return HouseStyle::Montreal;
    return HouseStyle::Plain;
}

struct BuildingLook {
    QColor wall;
    QColor roof;
    double heightM = 0.0;
    double haze = 0.0;
    std::optional<QVector3D> apex;   // the top of a pitched roof
    QVector<bool> hiddenWalls;       // walls against a neighbour, left out
    QVector<RaceScenery::Surroundings::Building::Shopfront> shopfronts;
    HouseStyle style = HouseStyle::Plain;
};

// A shop on the ground floor of a wall: its window, an awning over it and,
// close enough, a small sign with what it is. No names: they go out of date,
// and words everywhere would crowd the street. \a at gives a point on the
// wall: along it (0..1), metres above the street, metres out from it.
void drawShopfront(QPainter &painter, const RaceScenery::Surroundings::Building::Shopfront &shop, double wallM,
                   double haze, const std::function<std::optional<QPointF>(double, double, double)> &at)
{
    const double half = shop.widthM / 2.0 / wallM;
    // Sized by its height: a wall along the street is seen nearly edge on,
    // and going by its width the shop only appeared close by.
    const auto foot = at(shop.alongU, 0.0, 0.0);
    const auto top = at(shop.alongU, 2.75, 0.0);
    if (!foot || !top)
        return;
    const double pxPerM = QLineF(*foot, *top).length() / 2.75;
    if (pxPerM * 2.75 < 5.0)
        return;
    auto quad = [&](std::initializer_list<std::optional<QPointF>> corners, const QColor &colour) {
        QPolygonF shape;
        for (const auto &corner : corners) {
            if (!corner)
                return;
            shape.append(*corner);
        }
        painter.setBrush(fade(colour, kGroundHaze, haze));
        painter.drawPolygon(shape);
    };
    static const QColor kAny[] = {QColor(0x2f, 0x6f, 0x8f), QColor(0x8a, 0x3b, 0x3b), QColor(0x3e, 0x6b, 0x3a),
                                  QColor(0x6b, 0x4a, 0x8a)};
    const QColor awning = shop.kind == 1 ? QColor(0xb0, 0x30, 0x30)
        : shop.kind == 2                 ? QColor(0x2e, 0x6b, 0x3f)
        : shop.kind == 3                 ? QColor(0x2e, 0x8b, 0x57)
        : shop.kind == 4                 ? QColor(0x23, 0x39, 0x5b)
        : shop.kind == 5                 ? QColor(0xc0, 0x7a, 0x2c)
        : shop.kind == 6                 ? QColor(0x2c, 0x5f, 0xa8)
                                         : kAny[static_cast<int>(shop.alongU * 1000) % 4];
    const bool striped = shop.kind == 1 || shop.kind == 5;
    painter.setPen(Qt::NoPen);
    // A window and a door, down to the pavement (the wall goes on below it).
    const double glassFrom = shop.alongU - half * 0.85;
    const double doorFrom = shop.alongU + half * 0.3;
    const double doorTo = shop.alongU + half * 0.85;
    const double windowTo = doorFrom - 0.25 / wallM;
    quad({at(glassFrom, -1.0, 0.0), at(windowTo, -1.0, 0.0), at(windowTo, 2.2, 0.0), at(glassFrom, 2.2, 0.0)},
         QColor(0x45, 0x55, 0x63));
    quad({at(doorFrom, -1.0, 0.0), at(doorTo, -1.0, 0.0), at(doorTo, 2.1, 0.0), at(doorFrom, 2.1, 0.0)},
         QColor(0x2c, 0x34, 0x3d));
    // The awning sloping out over the pavement, in stripes for a cafe or a bakery.
    constexpr int kStripes = 6;
    for (int stripe = 0; stripe < kStripes; ++stripe) {
        const double from = shop.alongU - half + 2.0 * half * stripe / kStripes;
        const double to = shop.alongU - half + 2.0 * half * (stripe + 1) / kStripes;
        const QColor colour = striped && stripe % 2 ? QColor(0xf2, 0xee, 0xe6) : awning;
        quad({at(from, 2.75, 0.0), at(to, 2.75, 0.0), at(to, 2.35, 0.9), at(from, 2.35, 0.9)}, colour);
        quad({at(from, 2.35, 0.9), at(to, 2.35, 0.9), at(to, 2.15, 0.9), at(from, 2.15, 0.9)}, colour.darker(125));
    }
    // The sign above, once it is big enough to read.
    const auto sign = at(shop.alongU, 3.25, 0.05);
    const double radius = pxPerM * 0.36;
    if (shop.kind == 0 || !sign || radius < 5.0)
        return;
    const QPointF centre = *sign;
    painter.setBrush(fade(QColor(0xfa, 0xf8, 0xf2), kGroundHaze, haze));
    painter.drawEllipse(centre, radius, radius);
    const QColor ink = fade(shop.kind == 3 ? QColor(0x1f, 0x9d, 0x55) : QColor(0x33, 0x33, 0x38), kGroundHaze, haze);
    const double r = radius;
    painter.setBrush(ink);
    QPen line(ink, std::max(1.0, r * 0.14), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    switch (shop.kind) {
    case 1:   // a cup
        painter.drawRoundedRect(QRectF(centre.x() - r * 0.42, centre.y() - r * 0.3, r * 0.62, r * 0.62), r * 0.12, r * 0.12);
        painter.setPen(line);
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(centre.x() + r * 0.26, centre.y() - r * 0.02), r * 0.16, r * 0.16);
        break;
    case 2:   // a fork and a knife
        painter.setPen(line);
        painter.drawLine(QPointF(centre.x() - r * 0.25, centre.y() - r * 0.5), QPointF(centre.x() - r * 0.25, centre.y() + r * 0.55));
        painter.drawLine(QPointF(centre.x() - r * 0.42, centre.y() - r * 0.5), QPointF(centre.x() - r * 0.42, centre.y() - r * 0.1));
        painter.drawLine(QPointF(centre.x() - r * 0.08, centre.y() - r * 0.5), QPointF(centre.x() - r * 0.08, centre.y() - r * 0.1));
        painter.drawLine(QPointF(centre.x() + r * 0.3, centre.y() - r * 0.5), QPointF(centre.x() + r * 0.3, centre.y() + r * 0.55));
        break;
    case 3:   // a green cross
        painter.drawRect(QRectF(centre.x() - r * 0.18, centre.y() - r * 0.55, r * 0.36, r * 1.1));
        painter.drawRect(QRectF(centre.x() - r * 0.55, centre.y() - r * 0.18, r * 1.1, r * 0.36));
        break;
    case 4:   // H
        painter.setPen(line);
        painter.drawLine(QPointF(centre.x() - r * 0.3, centre.y() - r * 0.45), QPointF(centre.x() - r * 0.3, centre.y() + r * 0.45));
        painter.drawLine(QPointF(centre.x() + r * 0.3, centre.y() - r * 0.45), QPointF(centre.x() + r * 0.3, centre.y() + r * 0.45));
        painter.drawLine(QPointF(centre.x() - r * 0.3, centre.y()), QPointF(centre.x() + r * 0.3, centre.y()));
        break;
    case 5:   // a loaf
        painter.setBrush(fade(QColor(0xb8, 0x7a, 0x3c), kGroundHaze, haze));
        painter.drawEllipse(centre, r * 0.55, r * 0.32);
        painter.setPen(QPen(fade(QColor(0xf2, 0xe0, 0xc0), kGroundHaze, haze), std::max(1.0, r * 0.08)));
        for (const double x : {-0.25, 0.0, 0.25})
            painter.drawLine(QPointF(centre.x() + r * (x - 0.08), centre.y() + r * 0.15),
                             QPointF(centre.x() + r * (x + 0.08), centre.y() - r * 0.15));
        break;
    case 6:   // a bike
        painter.setPen(QPen(ink, std::max(1.0, r * 0.1)));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(QPointF(centre.x() - r * 0.33, centre.y() + r * 0.15), r * 0.24, r * 0.24);
        painter.drawEllipse(QPointF(centre.x() + r * 0.33, centre.y() + r * 0.15), r * 0.24, r * 0.24);
        painter.drawPolyline(QPolygonF({QPointF(centre.x() - r * 0.33, centre.y() + r * 0.15), QPointF(centre.x() - r * 0.05, centre.y() - r * 0.25),
                                        QPointF(centre.x() + r * 0.33, centre.y() + r * 0.15)}));
        break;
    default:
        break;
    }
    painter.setPen(Qt::NoPen);
}

// A building's walls facing you and its roof: a flat one from above, the
// slopes of a pitched one that face you.
void drawBuilding(QPainter &painter, const Lens &lens, const QVector<QVector3D> &bottom, const QVector<QVector3D> &top,
                  const QVector<QPointF> &footprint, const QPointF &eyeMap, const QVector3D &eye, const BuildingLook &look,
                  const BuildingPart &part = {})
{
    const QColor &wall = look.wall;
    const double heightM = look.heightM;
    const double haze = look.haze;
    const qsizetype count = footprint.size();
    // Flat-shaded blocks: anti-aliasing costs a lot here and shows little.
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    const auto restore = qScopeGuard([&painter]() { painter.restore(); });
    painter.setPen(Qt::NoPen);
    for (qsizetype index = 0; index < count; ++index) {
        if (!part.walls || (part.wall >= 0 && index != part.wall) || look.hiddenWalls.value(index, false))
            continue;
        const qsizetype next = (index + 1) % count;
        const QPointF edge = footprint.at(next) - footprint.at(index);
        const QPointF outward(edge.y(), -edge.x());   // anticlockwise outline
        const QPointF middle = (footprint.at(index) + footprint.at(next)) / 2.0;
        if (QPointF::dotProduct(outward, eyeMap - middle) <= 0.0)
            continue;
        const double length = std::hypot(outward.x(), outward.y());
        if (length < 0.01)
            continue;
        const double sun = (outward.x() * -0.6 + outward.y() * 0.8) / length;
        // The wall in 3D, cut where it passes behind the camera; windows are
        // placed on it in 3D too, so they stay upright and evenly spaced
        // however close and steeply seen.
        const QVector3D origin = bottom.at(index);
        const QVector3D along = bottom.at(next) - origin;
        const QVector3D rise = top.at(index) - origin;
        const double depthOrigin = lens.depthOf(origin);
        const double depthAlong = lens.depthOf(origin + along) - depthOrigin;
        const double depthRise = lens.depthOf(origin + rise) - depthOrigin;
        constexpr double kClearM = kNearM + 0.05;
        double fromU = 0.0;
        double toU = 1.0;
        for (const double atRise : {0.0, depthRise}) {
            // depthOrigin + atRise + u * depthAlong >= kClearM
            const double start = depthOrigin + atRise;
            if (std::abs(depthAlong) < 1e-9) {
                if (start < kClearM)
                    toU = -1.0;
            } else if (depthAlong > 0.0) {
                fromU = std::max(fromU, (kClearM - start) / depthAlong);
            } else {
                toU = std::min(toU, (kClearM - start) / depthAlong);
            }
        }
        const double seenFromU = fromU;
        const double seenToU = toU;
        fromU = std::max(fromU, part.fromU);
        toU = std::min(toU, part.toU);
        if (fromU >= toU)
            continue;
        auto onWall = [&](double u, double v) { return lens.project(origin + along * static_cast<float>(u) + rise * static_cast<float>(v)); };
        const auto a = onWall(fromU, 0.0);
        const auto b = onWall(toU, 0.0);
        const auto c = onWall(toU, 1.0);
        const auto d = onWall(fromU, 1.0);
        if (!a || !b || !c || !d)
            continue;
        const QColor shaded = wall.lighter(static_cast<int>(100 + 22 * sun));
        painter.setBrush(fade(shaded, kGroundHaze, haze));
        painter.drawPolygon(QPolygonF({a->first, b->first, c->first, d->first}));
        const double totalHeightM = heightM + 1.0;   // the wall starts a metre below its base
        const QVector3D outward3d = QVector3D(static_cast<float>(outward.x() / length), 0.0f,
                                              static_cast<float>(-outward.y() / length));
        bool shopHere = false;
        for (const auto &shop : look.shopfronts)
            shopHere = shopHere || shop.wall == index;
        // Last on the wall, whichever way this wall ends: the awnings stand
        // out in front of the windows beside them.
        const auto shopfronts = qScopeGuard([&]() {
            for (const auto &shop : look.shopfronts) {
                if (shop.wall != index || shop.alongU < part.fromU || shop.alongU >= part.toU || shop.alongU < seenFromU
                    || shop.alongU > seenToU)
                    continue;
                drawShopfront(painter, shop, length, haze, [&](double u, double upM, double outM) -> std::optional<QPointF> {
                    const auto projected = lens.project(origin + along * static_cast<float>(u)
                                                        + rise * static_cast<float>((upM + 1.0) / totalHeightM)
                                                        + outward3d * static_cast<float>(outM));
                    return projected ? std::optional<QPointF>(projected->first) : std::nullopt;
                });
            }
        });
        auto behindAwning = [&](double u) {
            return std::any_of(look.shopfronts.cbegin(), look.shopfronts.cend(), [&](const auto &shop) {
                return shop.wall == index && std::abs(u - shop.alongU) * length < shop.widthM / 2.0 + 0.4;
            });
        };
        constexpr double kFloorM = 3.4;
        const int floors = std::min(120, static_cast<int>((heightM - 0.8) / kFloorM));
        const double wallPx = std::max(QLineF(a->first, d->first).length(), QLineF(b->first, c->first).length());
        if (floors < 1)
            continue;
        // Towers get a band of glass along each floor; houses separate windows.
        // Ligurian and Provencal town houses keep their shuttered windows up
        // to six floors.
        const bool shuttered = look.style == HouseStyle::Riviera || look.style == HouseStyle::Provence;
        const double kHouseBelowM = shuttered ? 22.0 : 13.0;
        const double wallM = length;
        const double totalM = heightM + 1.0;   // the wall starts a metre below its base
        const int windows = heightM < kHouseBelowM ? static_cast<int>(wallM / 3.2) : 0;
        if (heightM < kHouseBelowM && windows < 1)
            continue;
        // Windows grow out of the wall colour as they come closer (smaller
        // than a few pixels, or seen nearly edge on, they would only make
        // thin bars) rather than all appearing at once.
        const double acrossPx = std::max(QLineF(a->first, b->first).length(), QLineF(d->first, c->first).length())
            / std::max(0.05, toU - fromU);
        const double floorPx = wallPx / floors;
        // Small details only once they are big enough to see: drawn far off
        // they cost as much and show nothing.
        const double metrePx = floorPx / kFloorM;
        const double tall = windows > 0 ? std::clamp((floorPx - 4.0) / 6.0, 0.0, 1.0) : std::clamp((floorPx - 3.0) / 4.0, 0.0, 1.0);
        const double wide = windows > 0 ? std::clamp((acrossPx / windows - 4.0) / 8.0, 0.0, 1.0) : 1.0;
        const double shown = std::min(tall, wide);
        if (shown <= 0.0)
            continue;
        const QColor glass = QColor(0x4f, 0x5d, 0x6b).lighter(static_cast<int>(100 + 18 * sun));
        painter.setBrush(fade(fade(shaded, glass, shown), kGroundHaze, haze));
        // A window too narrow on screen (far along a wall seen edge on) is left out.
        auto pane = [&](double u0, double u1, double v0, double v1, double minWidthPx) {
            const auto p0 = onWall(u0, v0);
            const auto p1 = onWall(u1, v0);
            const auto p2 = onWall(u1, v1);
            const auto p3 = onWall(u0, v1);
            if (p0 && p1 && p2 && p3 && QLineF(p0->first, p1->first).length() >= minWidthPx)
                painter.drawPolygon(QPolygonF({p0->first, p1->first, p2->first, p3->first}));
        };
        const QBrush glassBrush = painter.brush();
        auto detail = [&](const QColor &colour, double u0, double u1, double v0, double v1) {
            painter.setBrush(fade(fade(shaded, colour.lighter(static_cast<int>(100 + 15 * sun)), shown), kGroundHaze, haze));
            pane(std::max(u0, fromU), std::min(u1, toU), v0, v1, 1.0);
            painter.setBrush(glassBrush);
        };
        const int pick = static_cast<int>((look.wall.rgb() >> 3) % 3);
        const QColor shutter = look.style == HouseStyle::Riviera
            ? QColor(0x3e, 0x6a, 0x44)
            : std::array<QColor, 3>{QColor(0x6e, 0x8e, 0x9c), QColor(0x86, 0x96, 0x68), QColor(0xb4, 0xa4, 0x86)}.at(pick);
        const bool rowHouse = (look.style == HouseStyle::NewYork || look.style == HouseStyle::Montreal) && heightM < 30.0;
        for (int floor = 0; floor < floors; ++floor) {
            const double low = (floor * kFloorM + 2.0) / totalM;
            const double high = (floor * kFloorM + 3.4) / totalM;
            const double metre = 1.0 / totalM;
            // Iron balconies along the second and the top floor of a Paris block.
            if (look.style == HouseStyle::Paris && floors >= 4 && (floor == 1 || floor == floors - 1))
                detail(QColor(0x30, 0x33, 0x37), fromU, toU, low - 0.5 * metre, low + 0.35 * metre);
            if (windows == 0) {
                if (floor > 0 || !shopHere)
                    pane(fromU, toU, low, high, 0.0);
                continue;
            }
            for (int window = 0; window < windows; ++window) {
                const double middle = (window + 0.5) / windows;
                const double from = middle - 0.6 / wallM;
                const double to = middle + 0.6 / wallM;
                if (!(middle >= part.fromU && middle < part.toU && from >= seenFromU && to <= seenToU
                      && !(floor == 0 && behindAwning(middle))))
                    continue;
                pane(from, to, low, high, 1.5);
                if (shuttered && metrePx >= 1.5) {
                    const double leaf = 0.55 / wallM;
                    detail(shutter, from - leaf, from - 0.05 / wallM, low - 0.1 * metre, high + 0.1 * metre);
                    detail(shutter, to + 0.05 / wallM, to + leaf, low - 0.1 * metre, high + 0.1 * metre);
                    if (look.style == HouseStyle::Riviera && floor > 0 && (floor * 7 + window * 3) % 4 == 0)
                        detail(QColor(0xb0, 0x4a, 0x3c), from - 0.1 / wallM, to + 0.1 / wallM, low - 0.35 * metre, low);
                }
            }
        }
        // Balconies standing out from the wall: wooden ones on an Alpine
        // house, stacked iron ones on a Montreal plex, with its staircase
        // running up the front from the pavement to the first of them.
        const bool alpine = look.style == HouseStyle::Alpine;
        const bool plex = look.style == HouseStyle::Montreal && heightM < kHouseBelowM;
        constexpr double kBalconyPx = 2.5;   // a metre on screen before balconies stand out
        if ((alpine || plex) && floors >= 2 && metrePx < kBalconyPx) {
            // Further off, a flat band where each balcony is.
            const QColor band = alpine ? QColor(0x6a, 0x48, 0x2e) : QColor(0x3a, 0x3a, 0x3e);
            for (int floor = 1; floor < floors && (alpine || floor <= 2); ++floor)
                detail(band, fromU + 0.5 / wallM, toU - 0.5 / wallM, (floor * kFloorM + 1.4) / totalM, (floor * kFloorM + 2.6) / totalM);
        } else if ((alpine || plex) && floors >= 2) {
            auto out = [&](double u, double upM, double outM) {
                return lens.project(origin + along * static_cast<float>(u) + rise * static_cast<float>((upM + 1.0) / totalM)
                                    + outward3d * static_cast<float>(outM));
            };
            auto face = [&](const QColor &colour, std::initializer_list<std::tuple<double, double, double>> corners) {
                QPolygonF polygon;
                for (const auto &[u, upM, outM] : corners) {
                    const auto projected = out(u, upM, outM);
                    if (!projected)
                        return;
                    polygon.append(projected->first);
                }
                painter.setBrush(fade(fade(shaded, colour, shown), kGroundHaze, haze));
                painter.drawPolygon(polygon);
            };
            const QColor frame = alpine ? QColor(0x6a, 0x48, 0x2e) : QColor(0x34, 0x36, 0x3a);
            const QColor railing = alpine ? QColor(0x7a, 0x56, 0x38) : QColor(0x54, 0x56, 0x5a);
            const double depthM = alpine ? 1.2 : 1.4;
            const double fromBalconyU = std::max(fromU, seenFromU) + 0.5 / wallM;
            const double toBalconyU = std::min(toU, seenToU) - 0.5 / wallM;
            if (toBalconyU > fromBalconyU) {
                for (int floor = 1; floor < floors && (alpine || floor <= 2); ++floor) {
                    const double floorM = floor * kFloorM + 0.6;
                    // The floor slab, its edge, then the railing along the front and at the ends.
                    face(frame, {{fromBalconyU, floorM, 0.0}, {toBalconyU, floorM, 0.0}, {toBalconyU, floorM, depthM},
                                 {fromBalconyU, floorM, depthM}});
                    face(frame, {{fromBalconyU, floorM - 0.2, depthM}, {toBalconyU, floorM - 0.2, depthM},
                                 {toBalconyU, floorM, depthM}, {fromBalconyU, floorM, depthM}});
                    if (alpine) {
                        face(railing, {{fromBalconyU, floorM, depthM}, {toBalconyU, floorM, depthM},
                                       {toBalconyU, floorM + 1.0, depthM}, {fromBalconyU, floorM + 1.0, depthM}});
                    } else if (metrePx < 7.0) {
                        // Bars too close together to tell apart: the railing as one.
                        face(railing, {{fromBalconyU, floorM, depthM}, {toBalconyU, floorM, depthM},
                                       {toBalconyU, floorM + 1.0, depthM}, {fromBalconyU, floorM + 1.0, depthM}});
                    } else {
                        const int bars = std::max(1, static_cast<int>((toBalconyU - fromBalconyU) * wallM / 0.6));
                        for (int bar = 0; bar <= bars; ++bar) {
                            const double u = fromBalconyU + (toBalconyU - fromBalconyU) * bar / bars;
                            face(railing, {{u - 0.03 / wallM, floorM, depthM}, {u + 0.03 / wallM, floorM, depthM},
                                           {u + 0.03 / wallM, floorM + 1.0, depthM}, {u - 0.03 / wallM, floorM + 1.0, depthM}});
                        }
                        face(frame, {{fromBalconyU, floorM + 0.92, depthM}, {toBalconyU, floorM + 0.92, depthM},
                                     {toBalconyU, floorM + 1.0, depthM}, {fromBalconyU, floorM + 1.0, depthM}});
                    }
                    for (const double endU : {fromBalconyU, toBalconyU})
                        face(railing, {{endU, floorM + 0.92, 0.0}, {endU, floorM + 0.92, depthM},
                                       {endU, floorM + 1.0, depthM}, {endU, floorM + 1.0, 0.0}});
                }
                // One staircase, at the end of the wall (a near wall is drawn in pieces).
                constexpr double kRunM = 3.6;
                const double stairFromU = toBalconyU - kRunM / wallM;
                if (plex && wallM > 7.0 && stairFromU > fromBalconyU && part.toU >= 1.0 && seenToU >= 1.0) {
                    // A metre wide, out in front of the balcony over the
                    // pavement, rising to a landing at its end.
                    const double landingM = kFloorM + 0.6;
                    const double innerM = depthM;
                    const double outerM = depthM + 1.0;
                    const double topU = toBalconyU - 1.0 / wallM;
                    face(frame, {{topU, landingM, innerM}, {toBalconyU, landingM, innerM}, {toBalconyU, landingM, outerM},
                                 {topU, landingM, outerM}});
                    face(railing, {{stairFromU, 0.0, innerM}, {topU, landingM, innerM}, {topU, landingM, outerM},
                                   {stairFromU, 0.0, outerM}});
                    constexpr int kSteps = 14;
                    for (int step = 1; step < kSteps && metrePx >= 7.0; ++step) {
                        const double share = static_cast<double>(step) / kSteps;
                        const double u = stairFromU + (topU - stairFromU) * share;
                        const double upM = landingM * share;
                        face(frame, {{u, upM, innerM}, {u + 0.06 / wallM, upM, innerM}, {u + 0.06 / wallM, upM, outerM},
                                     {u, upM, outerM}});
                    }
                    for (const double sideM : {innerM, outerM}) {
                        face(frame, {{stairFromU, -0.25, sideM}, {topU, landingM - 0.25, sideM}, {topU, landingM, sideM},
                                     {stairFromU, 0.0, sideM}});
                        face(frame, {{stairFromU, 0.9, sideM}, {topU, landingM + 0.9, sideM}, {topU, landingM + 0.98, sideM},
                                     {stairFromU, 0.98, sideM}});
                    }
                    face(frame, {{toBalconyU, landingM + 0.9, outerM}, {topU, landingM + 0.9, outerM},
                                 {topU, landingM + 0.98, outerM}, {toBalconyU, landingM + 0.98, outerM}});
                }
            }
            painter.setBrush(glassBrush);
        }
        // A brownstone's or a plex's cornice along the top.
        if (rowHouse)
            detail(look.wall.darker(170), fromU, toU, (totalM - 0.7) / totalM, 1.0);
    }
    if (!part.roof)
        return;
    if (look.apex) {
        const QVector3D &apex = *look.apex;
        const QVector3D sunDirection = QVector3D(-0.45f, 0.77f, -0.45f).normalized();
        const auto apexOnScreen = lens.project(apex);
        if (!apexOnScreen)
            return;
        for (qsizetype index = 0; index < count; ++index) {
            const QVector3D &a = top.at(index);
            const QVector3D &b = top.at((index + 1) % count);
            QVector3D normal = QVector3D::crossProduct(b - a, apex - a);
            const QVector3D middle = (a + b) / 2.0f;
            const QVector3D outward(middle.x() - apex.x(), 0.0f, middle.z() - apex.z());
            if (QVector3D::dotProduct(normal, outward) < 0.0f)
                normal = -normal;
            if (QVector3D::dotProduct(normal, eye - a) <= 0.0f)
                continue;
            const auto pa = lens.project(a);
            const auto pb = lens.project(b);
            if (!pa || !pb)
                continue;
            const double sun = QVector3D::dotProduct(normal.normalized(), sunDirection);
            painter.setBrush(fade(look.roof.lighter(static_cast<int>(85 + 35 * sun)), kGroundHaze, haze));
            painter.drawPolygon(QPolygonF({pa->first, pb->first, apexOnScreen->first}));
        }
        return;
    }
    if (eye.y() <= top.constFirst().y())
        return;
    QPolygonF roof;
    for (const QVector3D &corner : top) {
        const auto projected = lens.project(corner);
        if (!projected)
            return;
        roof.append(projected->first);
    }
    painter.setBrush(fade(look.roof, kGroundHaze, haze));
    painter.drawPolygon(roof);
}

// The Eiffel Tower, seen from far off: drawn flat, facing you.
void drawEiffel(QPainter &painter, const QPointF &foot, double pxPerM, double heightM, double haze)
{
    const double scale = heightM / 330.0 * pxPerM;
    // Half its width at each height, from the feet to the top of the mast.
    const QVector<QPointF> profile = {{0, 62}, {57, 41}, {60, 43}, {62, 36}, {115, 20}, {118, 22}, {121, 15},
                                      {200, 7}, {276, 4}, {280, 5}, {286, 2.2}, {330, 0.7}};
    QPainterPath shape;
    shape.moveTo(foot.x() - profile.constFirst().y() * scale, foot.y());
    for (const QPointF &step : profile)
        shape.lineTo(foot.x() - step.y() * scale, foot.y() - step.x() * scale);
    for (auto step = profile.crbegin(); step != profile.crend(); ++step)
        shape.lineTo(foot.x() + step->y() * scale, foot.y() - step->x() * scale);
    shape.closeSubpath();
    // The great arch between the legs.
    QPainterPath arch;
    arch.moveTo(foot.x() - 38 * scale, foot.y());
    arch.cubicTo(foot.x() - 36 * scale, foot.y() - 40 * scale, foot.x() + 36 * scale, foot.y() - 40 * scale,
                 foot.x() + 38 * scale, foot.y());
    arch.closeSubpath();
    painter.setPen(Qt::NoPen);
    painter.setBrush(fade(QColor(0x5e, 0x50, 0x44), kGroundHaze, haze));
    painter.drawPath(shape.subtracted(arch));
}

// A tall radio mast, red and white near the top.
void drawMast(QPainter &painter, const QPointF &foot, double pxPerM, double heightM, double haze)
{
    const double shaft = heightM * 0.62;
    painter.setPen(Qt::NoPen);
    painter.setBrush(fade(QColor(0xe4, 0xe2, 0xdc), kGroundHaze, haze));
    painter.drawPolygon(QPolygonF({QPointF(foot.x() - 6.0 * pxPerM, foot.y()), QPointF(foot.x() + 6.0 * pxPerM, foot.y()),
                                   QPointF(foot.x() + 4.0 * pxPerM, foot.y() - shaft * pxPerM),
                                   QPointF(foot.x() - 4.0 * pxPerM, foot.y() - shaft * pxPerM)}));
    const int bands = 6;
    const double bandM = (heightM - shaft) / bands;
    for (int band = 0; band < bands; ++band) {
        const double halfWidth = (2.2 - band * 0.25) * pxPerM;
        painter.setBrush(fade(band % 2 ? QColor(Qt::white) : QColor(0xd0, 0x2a, 0x22), kGroundHaze, haze));
        painter.drawRect(QRectF(foot.x() - halfWidth, foot.y() - (shaft + (band + 1) * bandM) * pxPerM, 2 * halfWidth,
                                bandM * pxPerM + 0.5));
    }
}

// The steel lattice cross on Mount Royal: a shaft and one crossbar, braced.
void drawCross(QPainter &painter, const QPointF &foot, double pxPerM, double heightM, double haze)
{
    const QColor steel = fade(QColor(0x8c, 0x90, 0x94), kGroundHaze, haze);
    const double shaftHalfM = 1.1;
    const double armHalfM = heightM * 0.17;
    const double armThickM = 1.8;
    const double armTopM = heightM * 0.78;
    const QRectF shaft(foot.x() - shaftHalfM * pxPerM, foot.y() - heightM * pxPerM, 2 * shaftHalfM * pxPerM,
                       heightM * pxPerM);
    const QRectF arm(foot.x() - armHalfM * pxPerM, foot.y() - armTopM * pxPerM, 2 * armHalfM * pxPerM,
                     armThickM * pxPerM);
    if (shaft.width() < 4.0) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(steel);
        painter.drawRect(shaft);
        painter.drawRect(arm);
        return;
    }
    // Close enough to see through: draw the lattice as an outline with zig-zag bracing.
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(steel, std::max(1.0, 0.18 * pxPerM)));
    painter.drawRect(shaft);
    painter.drawRect(arm);
    QPolygonF bracing;
    const double stepM = 2.0 * shaftHalfM;
    const int shaftSteps = static_cast<int>(heightM / stepM);
    for (int step = 0; step <= shaftSteps; ++step)
        bracing << QPointF(step % 2 ? shaft.right() : shaft.left(), foot.y() - step * stepM * pxPerM);
    painter.drawPolyline(bracing);
    bracing.clear();
    const int armSteps = static_cast<int>(2.0 * armHalfM / armThickM);
    for (int step = 0; step <= armSteps; ++step)
        bracing << QPointF(foot.x() + (step * armThickM - armHalfM) * pxPerM, step % 2 ? arm.bottom() : arm.top());
    painter.drawPolyline(bracing);
}

// Words laid out once as an outline and scaled to fit \a box: whole-pixel
// font sizes made sign text pop in late and grow in steps.
void drawFittedText(QPainter &painter, const QRectF &box, const QString &text, const QFont &baseFont, bool bold,
                    const QColor &colour)
{
    if (box.height() < 2.0 || text.isEmpty())
        return;
    static QHash<QString, QPainterPath> outlines;
    const QString key = (bold ? QStringLiteral("b|") : QStringLiteral("r|")) + text;
    auto outline = outlines.constFind(key);
    if (outline == outlines.cend()) {
        QFont font = baseFont;
        font.setBold(bold);
        font.setPixelSize(100);
        QPainterPath path;
        path.addText(0.0, 0.0, font, text);
        outline = outlines.insert(key, path);
    }
    const QRectF words = outline->boundingRect();
    if (words.isEmpty())
        return;
    const double scale = std::min(box.height() / words.height(), box.width() / words.width());
    QTransform fit;
    fit.translate(box.center().x(), box.center().y());
    fit.scale(scale, scale);
    fit.translate(-words.center().x(), -words.center().y());
    painter.setPen(Qt::NoPen);
    painter.setBrush(colour);
    painter.drawPath(fit.map(*outline));
}

// The numbered sign on each of the Alpe's hairpins.
void drawHairpinSign(QPainter &painter, const QPointF &foot, double pxPerM, int number, int elevationM,
                     const QFont &baseFont)
{
    const double width = 1.7 * pxPerM;
    const double height = 1.25 * pxPerM;
    const double postTop = 1.4 * pxPerM;
    painter.setPen(QPen(QColor(0x9a, 0x9a, 0x9a), std::max(1.0, 0.08 * pxPerM)));
    painter.drawLine(QPointF(foot.x(), foot.y()), QPointF(foot.x(), foot.y() - postTop));
    const QRectF panel(foot.x() - width / 2, foot.y() - postTop - height, width, height);
    painter.setPen(QPen(QColor(0x1f, 0x4e, 0x9c), std::max(1.0, 0.07 * pxPerM)));
    painter.setBrush(Qt::white);
    painter.drawRoundedRect(panel, 0.08 * pxPerM, 0.08 * pxPerM);
    if (height < 4.0)
        return;
    const QColor blue(0x1f, 0x4e, 0x9c);
    const double inset = width * 0.1;
    drawFittedText(painter, QRectF(panel.left() + inset, panel.top() + height * 0.08, width - 2 * inset, height * 0.13),
                   QStringLiteral("VIRAGE"), baseFont, true, blue);
    drawFittedText(painter, QRectF(panel.left() + inset, panel.top() + height * 0.29, width - 2 * inset, height * 0.38),
                   QString::number(number), baseFont, true, blue);
    drawFittedText(painter, QRectF(panel.left() + inset, panel.top() + height * 0.77, width - 2 * inset, height * 0.12),
                   QStringLiteral("%1 m").arg(elevationM), baseFont, false, blue);
}


// A village's name where the road comes into it, French style: white with a red border.
void drawPlaceSign(QPainter &painter, const QPointF &foot, double pxPerM, const QString &name, const QFont &baseFont)
{
    QFont font = baseFont;
    font.setBold(true);
    font.setPixelSize(100);
    const double height = 0.75 * pxPerM;
    const QString upper = name.toUpper();
    const double textHeight = height * 0.45;
    const QRectF ink = QFontMetricsF(font).tightBoundingRect(upper);
    const double textWidth = ink.height() > 0 ? ink.width() * textHeight / ink.height() : 0.0;
    const double width = std::max(1.6 * pxPerM, textWidth + height * 0.8);
    const double postTop = 1.3 * pxPerM;
    painter.setPen(QPen(QColor(0x8a, 0x8a, 0x8a), std::max(1.0, 0.07 * pxPerM)));
    for (const double side : {-0.35, 0.35})
        painter.drawLine(QPointF(foot.x() + side * width, foot.y()), QPointF(foot.x() + side * width, foot.y() - postTop));
    const QRectF panel(foot.x() - width / 2, foot.y() - postTop - height, width, height);
    painter.setPen(QPen(QColor(0xc8, 0x1e, 0x1e), std::max(1.0, 0.07 * pxPerM)));
    painter.setBrush(Qt::white);
    painter.drawRoundedRect(panel, 0.06 * pxPerM, 0.06 * pxPerM);
    drawFittedText(painter, QRectF(panel.center().x() - textWidth / 2, panel.center().y() - textHeight / 2, textWidth, textHeight),
                   upper, baseFont, true, Qt::black);
}

// A church tower and its spire.
void drawSteeple(QPainter &painter, const QPointF &foot, double pxPerM, double heightM, double haze)
{
    const double towerHalf = 3.0 * pxPerM;
    const double towerTop = foot.y() - heightM * 0.6 * pxPerM;
    painter.setPen(Qt::NoPen);
    painter.setBrush(fade(QColor(0xd6, 0xcd, 0xba), kGroundHaze, haze));
    painter.drawRect(QRectF(foot.x() - towerHalf, towerTop, 2 * towerHalf, foot.y() - towerTop));
    painter.setBrush(fade(QColor(0x3f, 0x44, 0x4c), kGroundHaze, haze));
    painter.drawRect(QRectF(foot.x() - towerHalf * 0.35, towerTop + 2.0 * pxPerM, towerHalf * 0.7, 3.0 * pxPerM));
    painter.drawPolygon(QPolygonF({QPointF(foot.x() - towerHalf * 1.1, towerTop), QPointF(foot.x() + towerHalf * 1.1, towerTop),
                                   QPointF(foot.x(), foot.y() - heightM * pxPerM)}));
}

// Bethesda Fountain: a wide basin, the tiers and the angel on top.
void drawFountain(QPainter &painter, const QPointF &foot, double pxPerM, double haze)
{
    const QColor stone = fade(QColor(0xc9, 0xbf, 0xa8), kGroundHaze, haze);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fade(QColor(0x5e, 0x8f, 0xb4), kGroundHaze, haze));
    painter.drawEllipse(QPointF(foot.x(), foot.y() - 0.4 * pxPerM), 14.0 * pxPerM, 1.6 * pxPerM);
    painter.setBrush(stone);
    painter.drawRect(QRectF(foot.x() - 14.0 * pxPerM, foot.y() - 0.9 * pxPerM, 28.0 * pxPerM, 0.9 * pxPerM));
    painter.drawRect(QRectF(foot.x() - 0.8 * pxPerM, foot.y() - 6.0 * pxPerM, 1.6 * pxPerM, 5.2 * pxPerM));
    painter.drawEllipse(QPointF(foot.x(), foot.y() - 3.2 * pxPerM), 3.2 * pxPerM, 0.5 * pxPerM);
    painter.setBrush(fade(QColor(0x4f, 0x6e, 0x5c), kGroundHaze, haze));   // the bronze angel
    painter.drawEllipse(QPointF(foot.x(), foot.y() - 7.0 * pxPerM), 0.6 * pxPerM, 1.2 * pxPerM);
    painter.drawPolygon(QPolygonF({QPointF(foot.x() - 1.8 * pxPerM, foot.y() - 7.8 * pxPerM),
                                   QPointF(foot.x(), foot.y() - 7.0 * pxPerM),
                                   QPointF(foot.x() + 1.8 * pxPerM, foot.y() - 7.8 * pxPerM)}));
    painter.setBrush(fade(QColor(255, 255, 255, 150), kGroundHaze, haze));   // the water falling
    painter.drawEllipse(QPointF(foot.x(), foot.y() - 2.4 * pxPerM), 3.0 * pxPerM, 0.9 * pxPerM);
}

// Bow Bridge: a low cast-iron arch over the lake, painted cream.
void drawBowBridge(QPainter &painter, const QPointF &foot, double pxPerM, double haze)
{
    const double span = 27.0 * pxPerM;
    const QColor iron = fade(QColor(0xe8, 0xe0, 0xcc), kGroundHaze, haze);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fade(QColor(0x5e, 0x8f, 0xb4), kGroundHaze, haze));
    painter.drawEllipse(QPointF(foot.x(), foot.y()), span * 0.75, 2.0 * pxPerM);
    QPainterPath deck;
    deck.moveTo(foot.x() - span / 2, foot.y());
    deck.quadTo(foot.x(), foot.y() - 5.0 * pxPerM, foot.x() + span / 2, foot.y());
    deck.lineTo(foot.x() + span / 2, foot.y() - 0.6 * pxPerM);
    deck.quadTo(foot.x(), foot.y() - 5.6 * pxPerM, foot.x() - span / 2, foot.y() - 0.6 * pxPerM);
    deck.closeSubpath();
    painter.setBrush(iron);
    painter.drawPath(deck);
    painter.setPen(QPen(iron, std::max(1.0, 0.12 * pxPerM)));
    painter.setBrush(Qt::NoBrush);
    QPainterPath rail;
    rail.moveTo(foot.x() - span / 2, foot.y() - 1.6 * pxPerM);
    rail.quadTo(foot.x(), foot.y() - 6.6 * pxPerM, foot.x() + span / 2, foot.y() - 1.6 * pxPerM);
    painter.drawPath(rail);
}

// A landmark stands on the highest ground across its width; its walls run on
// this far below its foot, so on a slope it meets the ground rather than float.
constexpr double kLandmarkFootingM = 5.0;

// The Moulin de Longchamp: a squat round tower of stone under a slate cone,
// its tail beam slanting down one side (the sails are long gone), and the
// brick and timber house beside it under steep slate roofs.
void drawWindmill(QPainter &painter, const QPointF &foot, double pxPerM, double haze)
{
    auto at = [&](double x, double y) { return QPointF(foot.x() + x * pxPerM, foot.y() - y * pxPerM); };
    auto colour = [&](int r, int g, int b) { return fade(QColor(r, g, b), kGroundHaze, haze); };
    const QColor slate = colour(0x6a, 0x6e, 0x74);
    painter.setPen(Qt::NoPen);
    // The house, to the left: brick below, timber and plaster above.
    painter.setBrush(colour(0x9a, 0x5a, 0x40));
    painter.drawRect(QRectF(at(-17.0, 4.0), at(-5.0, -kLandmarkFootingM)));
    painter.setBrush(colour(0xd8, 0xc8, 0xa8));
    painter.drawRect(QRectF(at(-17.0, 7.0), at(-5.0, 4.0)));
    painter.setPen(QPen(colour(0x5a, 0x3e, 0x2c), std::max(1.0, 0.25 * pxPerM)));
    for (const double x : {-15.5, -12.5, -9.5, -6.5})
        painter.drawLine(at(x, 4.0), at(x + 1.0, 7.0));
    painter.drawLine(at(-17.0, 5.5), at(-5.0, 5.5));
    painter.setPen(Qt::NoPen);
    painter.setBrush(colour(0x3e, 0x40, 0x44));
    for (const double x : {-14.0, -8.0}) {
        painter.drawRect(QRectF(at(x - 0.6, 3.0), at(x + 0.6, 1.4)));
        painter.drawRect(QRectF(at(x - 0.5, 6.4), at(x + 0.5, 4.8)));
    }
    painter.setBrush(slate);
    painter.drawPolygon(QPolygonF({at(-18.0, 6.8), at(-4.2, 6.8), at(-8.0, 12.0), at(-14.5, 12.0)}));
    painter.drawPolygon(QPolygonF({at(-13.6, 5.0), at(-9.4, 5.0), at(-11.5, 9.0)}));   // the gable over the door
    painter.setBrush(colour(0x8a, 0x4a, 0x34));
    painter.drawRect(QRectF(at(-13.2, 14.0), at(-11.8, 10.0)));   // the chimney
    // The tail beam, slanting from the cap down to the ground.
    painter.setPen(QPen(colour(0x4a, 0x3c, 0x30), std::max(1.0, 0.35 * pxPerM)));
    painter.drawLine(at(3.8, 10.4), at(8.5, 0.0));
    painter.setPen(Qt::NoPen);
    // The tower and its cone.
    painter.setBrush(colour(0xc6, 0xbe, 0xa8));
    painter.drawRect(QRectF(at(-4.0, 10.0), at(4.0, -kLandmarkFootingM)));
    painter.setBrush(colour(0xa8, 0xa0, 0x8c));   // the round tower's shaded side
    painter.drawRect(QRectF(at(1.8, 10.0), at(4.0, -kLandmarkFootingM)));
    painter.setBrush(slate);
    painter.drawPolygon(QPolygonF({at(-4.7, 9.6), at(4.7, 9.6), at(0.0, 16.8)}));
    painter.drawRect(QRectF(at(-0.12, 18.4), at(0.12, 16.6)));   // the finial
    painter.setBrush(colour(0x4a, 0x42, 0x3a));
    painter.drawRect(QRectF(at(-0.5, 7.4), at(0.5, 6.0)));
}

// Notre-Dame des Neiges at Alpe d'Huez: a low entrance under a wide dark
// gable, a white round tower with a domed top, a slender slate bell tower in
// front of it, and the dark sweep of the nave's roof behind.
void drawSnowChapel(QPainter &painter, const QPointF &foot, double pxPerM, double haze)
{
    auto at = [&](double x, double y) { return QPointF(foot.x() + x * pxPerM, foot.y() - y * pxPerM); };
    auto box = [&](double left, double bottom, double right, double top, const QColor &colour) {
        painter.setBrush(fade(colour, kGroundHaze, haze));
        painter.drawRect(QRectF(at(left, top), at(right, bottom > 0.0 ? bottom : -kLandmarkFootingM)));
    };
    const QColor slate(0x4e, 0x52, 0x58);
    painter.setPen(Qt::NoPen);
    // The nave's roof, sloping away to the right.
    painter.setBrush(fade(QColor(0x5a, 0x5e, 0x64), kGroundHaze, haze));
    painter.drawPolygon(QPolygonF({at(4.0, 3.0), at(4.0, 15.0), at(9.0, 15.5), at(24.0, 3.5), at(24.0, 2.0)}));
    box(10.0, 0.0, 24.0, 3.0, QColor(0xb8, 0xb6, 0xb0));
    // The white round tower, shaded on its right.
    box(3.0, 0.0, 11.0, 22.0, QColor(0xf4, 0xf2, 0xee));
    box(8.5, 0.0, 11.0, 22.0, QColor(0xd8, 0xd8, 0xd6));
    painter.setBrush(fade(QColor(0xf4, 0xf2, 0xee), kGroundHaze, haze));
    painter.drawChord(QRectF(at(3.0, 23.8), at(11.0, 20.2)), 0, 180 * 16);
    // The slate bell tower in front of it, open at the top for the bells.
    box(0.0, 0.0, 3.8, 29.0, slate);
    box(0.9, 24.0, 2.9, 27.6, QColor(0xc8, 0xd4, 0xe0));
    box(1.4, 24.6, 2.4, 25.8, QColor(0x8a, 0x7a, 0x5a));
    // The entrance: grey walls, wooden doors and a band of windows under a
    // wide, shallow gable.
    box(-15.0, 0.0, 4.5, 4.2, QColor(0xb4, 0xb2, 0xac));
    box(-8.5, 0.0, -4.5, 3.2, QColor(0x7a, 0x52, 0x34));
    box(-3.5, 2.6, 4.0, 3.8, QColor(0x5a, 0x70, 0x84));
    painter.setBrush(fade(QColor(0x9a, 0x7a, 0x58), kGroundHaze, haze));   // the timbered gable end
    painter.drawPolygon(QPolygonF({at(-15.0, 4.2), at(-15.0, 4.8), at(-7.0, 8.6), at(4.5, 4.6), at(4.5, 4.2)}));   // up under the roof
    painter.setBrush(fade(QColor(0x5c, 0x4e, 0x46), kGroundHaze, haze));
    painter.drawPolygon(QPolygonF({at(-17.0, 3.6), at(-7.0, 8.2), at(6.0, 3.6), at(6.0, 4.4), at(-7.0, 9.0), at(-17.0, 4.4)}));
    box(-15.0, 3.8, 4.5, 4.4, QColor(0x8a, 0x6a, 0x4c));   // the wooden eaves
}

// Chalet Reynard on Mont Ventoux, where the forest gives way to the white
// stones: the long low restaurant across the front, glass under a grey
// awning, and the white house rising behind it under a red-brown roof.
void drawChalet(QPainter &painter, const QPointF &foot, double pxPerM, double haze)
{
    auto at = [&](double x, double y) { return QPointF(foot.x() + x * pxPerM, foot.y() - y * pxPerM); };
    auto box = [&](double left, double bottom, double right, double top, const QColor &colour) {
        painter.setBrush(fade(colour, kGroundHaze, haze));
        painter.drawRect(QRectF(at(left, top), at(right, bottom > 0.0 ? bottom : -kLandmarkFootingM)));
    };
    painter.setPen(Qt::NoPen);
    // The house behind, to the left: two floors and a balcony.
    box(-16.0, 0.0, 0.0, 8.0, QColor(0xf2, 0xf0, 0xea));
    painter.setBrush(fade(QColor(0x8a, 0x3e, 0x30), kGroundHaze, haze));
    painter.drawPolygon(QPolygonF({at(-17.0, 7.8), at(1.0, 7.8), at(-1.0, 9.6), at(-15.0, 9.6)}));
    for (const double x : {-13.0, -9.5, -6.0, -2.5})
        box(x - 0.8, 5.0, x + 0.8, 7.0, QColor(0x3a, 0x40, 0x48));
    box(-16.0, 4.4, 0.0, 4.7, QColor(0x5a, 0x5e, 0x64));   // the balcony rail
    // The restaurant across the front, the length of the terrace.
    box(-22.0, 0.0, 22.0, 3.4, QColor(0xe8, 0xe4, 0xdc));
    box(-21.0, 0.4, 21.0, 2.7, QColor(0x4a, 0x58, 0x66));
    for (int post = 0; post <= 8; ++post)
        box(-21.0 + post * 5.25 - 0.2, 0.0, -21.0 + post * 5.25 + 0.2, 2.8, QColor(0xe8, 0xe4, 0xdc));
    box(-22.5, 2.9, 22.5, 3.8, QColor(0x70, 0x74, 0x7a));   // the awning
}

// Saint Joseph's Oratory on the slope of Mount Royal: a columned front under
// one of the world's great domes, copper gone green.
void drawOratory(QPainter &painter, const QPointF &foot, double pxPerM, double haze)
{
    auto at = [&](double x, double y) { return QPointF(foot.x() + x * pxPerM, foot.y() - y * pxPerM); };
    auto box = [&](double left, double bottom, double right, double top, const QColor &colour) {
        painter.setBrush(colour);
        painter.drawRect(QRectF(at(left, top), at(right, bottom > 0.0 ? bottom : -kLandmarkFootingM)));
    };
    const QColor stone = fade(QColor(0xc8, 0xc4, 0xb8), kGroundHaze, haze);
    const QColor shade = fade(QColor(0xa8, 0xa4, 0x98), kGroundHaze, haze);
    const QColor copper = fade(QColor(0x6f, 0xa8, 0x8e), kGroundHaze, haze);
    painter.setPen(Qt::NoPen);
    // The drum and the dome.
    box(-20.0, 30.0, 20.0, 52.0, stone);
    for (int column = 0; column < 9; ++column)
        box(-18.0 + column * 4.5 - 0.6, 33.0, -18.0 + column * 4.5 + 0.6, 50.0, shade);
    painter.setBrush(copper);
    QPainterPath dome;
    dome.moveTo(at(-21.0, 52.0));
    dome.cubicTo(at(-21.0, 72.0), at(-9.0, 82.0), at(0.0, 82.0));
    dome.cubicTo(at(9.0, 82.0), at(21.0, 72.0), at(21.0, 52.0));
    dome.closeSubpath();
    painter.drawPath(dome);
    box(-2.5, 81.0, 2.5, 89.0, copper);
    painter.drawEllipse(at(0.0, 90.0), 2.8 * pxPerM, 1.6 * pxPerM);
    box(-0.3, 90.0, 0.3, 97.0, copper);
    box(-1.8, 94.2, 1.8, 94.8, copper);
    // The two small turrets beside the dome, capped in green.
    for (const double x : {-25.0, 25.0}) {
        box(x - 2.2, 32.0, x + 2.2, 42.0, stone);
        painter.setBrush(copper);
        painter.drawChord(QRectF(at(x - 2.4, 44.6), at(x + 2.4, 39.4)), 0, 180 * 16);
        box(x - 0.15, 44.4, x + 0.15, 46.0, copper);
    }
    // The long low base the church stands on, arched windows along it.
    box(-48.0, 0.0, 48.0, 12.0, stone);
    box(-48.0, 11.2, 48.0, 12.0, shade);
    for (int arch = 0; arch < 16; ++arch) {
        const double x = -45.0 + arch * 6.0;
        if (std::abs(x) < 16.0)
            continue;
        box(x - 1.2, 3.0, x + 1.2, 8.0, shade);
        painter.setBrush(shade);
        painter.drawChord(QRectF(at(x - 1.2, 9.2), at(x + 1.2, 6.8)), 0, 180 * 16);
    }
    // The body and the front: columns under a pediment.
    box(-32.0, 0.0, 32.0, 32.0, stone);
    box(-16.0, 0.0, 16.0, 30.0, shade);
    for (int column = 0; column < 8; ++column) {
        const double x = -14.0 + column * 4.0;
        box(x - 0.8, 0.0, x + 0.8, 26.0, stone);
    }
    box(-17.0, 26.0, 17.0, 30.0, stone);
    painter.setBrush(stone);
    painter.drawPolygon(QPolygonF({at(-17.5, 30.0), at(17.5, 30.0), at(0.0, 38.0)}));
}

// The transmitter on top of Mount Royal: a slim lattice painted red and
// white, a platform near the top, and above it a candelabra of thin masts
// carrying the aerials.
void drawLatticeTower(QPainter &painter, const QPointF &foot, double pxPerM, double heightM, double haze)
{
    auto at = [&](double x, double y) { return QPointF(foot.x() + x * pxPerM, foot.y() - y * pxPerM); };
    const QColor red = fade(QColor(0xc8, 0x3a, 0x2c), kGroundHaze, haze);
    const QColor white = fade(QColor(0xec, 0xec, 0xe8), kGroundHaze, haze);
    const double platformM = heightM * 0.68;
    constexpr int kBands = 7;
    painter.setPen(Qt::NoPen);
    for (int band = 0; band < kBands; ++band) {
        const double low = platformM * band / kBands;
        const double high = platformM * (band + 1) / kBands;
        painter.setBrush(band % 2 ? white : red);
        painter.drawRect(QRectF(at(-1.6, high), at(1.6, low)));
    }
    if (pxPerM * heightM > 80.0) {   // the bracing, once it can be seen
        constexpr int kBays = 14;
        painter.setPen(QPen(fade(QColor(0x6a, 0x6e, 0x74), kGroundHaze, haze), std::max(1.0, 0.12 * pxPerM)));
        for (int bay = 0; bay < kBays; ++bay) {
            const double low = platformM * bay / kBays;
            const double high = platformM * (bay + 1) / kBays;
            painter.drawLine(at(-1.6, low), at(1.6, high));
            painter.drawLine(at(1.6, low), at(-1.6, high));
        }
        painter.setPen(Qt::NoPen);
    }
    painter.setBrush(red);
    painter.drawRect(QRectF(at(-3.4, platformM + 1.4), at(3.4, platformM)));   // the platform
    struct Arm {
        double x;
        double topShare;
    };
    static const Arm kArms[] = {{-3.0, 0.86}, {-1.6, 0.94}, {0.0, 1.0}, {1.6, 0.9}, {3.0, 0.83}};
    for (const Arm &arm : kArms) {
        const double fromM = platformM + 1.4;
        const double span = heightM * arm.topShare - fromM;
        for (int band = 0; band < 4; ++band) {
            painter.setBrush(band % 2 ? white : red);
            painter.drawRect(QRectF(at(arm.x - 0.25, fromM + span * (band + 1) / 4.0), at(arm.x + 0.25, fromM + span * band / 4.0)));
        }
        painter.setBrush(fade(QColor(0x8a, 0x8e, 0x94), kGroundHaze, haze));   // the aerial panels
        painter.drawRect(QRectF(at(arm.x - 0.6, fromM + span * 0.7), at(arm.x + 0.6, fromM + span * 0.5)));
    }
}

// Belvedere Castle: a stone tower with battlements and a flag.
void drawCastle(QPainter &painter, const QPointF &foot, double pxPerM, double heightM, double haze)
{
    const QColor stone = fade(QColor(0x9a, 0x92, 0x84), kGroundHaze, haze);
    painter.setPen(Qt::NoPen);
    painter.setBrush(stone);
    painter.drawRect(QRectF(foot.x() - 12.0 * pxPerM, foot.y() - 7.0 * pxPerM, 18.0 * pxPerM, 7.0 * pxPerM));
    const double half = 3.5 * pxPerM;
    const double top = foot.y() - heightM * pxPerM;
    painter.drawRect(QRectF(foot.x() - half, top, 2 * half, foot.y() - top));
    for (int merlon = 0; merlon < 4; ++merlon)
        painter.drawRect(QRectF(foot.x() - half + merlon * half * 0.6, top - 1.0 * pxPerM, half * 0.35, 1.0 * pxPerM));
    painter.setPen(QPen(fade(QColor(0x40, 0x40, 0x40), kGroundHaze, haze), std::max(1.0, 0.15 * pxPerM)));
    painter.drawLine(QPointF(foot.x(), top - 1.0 * pxPerM), QPointF(foot.x(), top - 6.0 * pxPerM));
    painter.setPen(Qt::NoPen);
    painter.setBrush(fade(QColor(0x3a, 0x5a, 0x9c), kGroundHaze, haze));
    painter.drawRect(QRectF(foot.x(), top - 6.0 * pxPerM, 2.4 * pxPerM, 1.4 * pxPerM));
}

// The sky and the light at an hour of the day.
struct DayLight {
    QColor skyTop;
    QColor skyHorizon;
    QColor tint;               // the whole scene is multiplied by it: warm at dawn and dusk, blue at night
    double sunAzimuthDeg;      // from north, clockwise
    double sunElevationDeg;
};

DayLight dayLightAt(double hour)
{
    struct Key {
        double hour;
        QColor top;
        QColor horizon;
        QColor tint;
    };
    const QColor night(0x9a, 0xa2, 0xcc);
    static const Key keys[] = {
        {0.0, {0x18, 0x22, 0x44}, {0x34, 0x44, 0x6c}, night},
        {5.0, {0x18, 0x22, 0x44}, {0x34, 0x44, 0x6c}, night},
        {6.2, {0x4a, 0x68, 0xa6}, {0xf2, 0xb2, 0x8a}, {0xf6, 0xdc, 0xc8}},
        {7.6, kSkyTop, {0xd8, 0xd8, 0xe0}, {0xff, 0xf6, 0xee}},
        {9.5, kSkyTop, kSkyHorizon, Qt::white},
        {16.5, kSkyTop, kSkyHorizon, Qt::white},
        {18.5, {0x46, 0x72, 0xb0}, {0xf2, 0xc8, 0x96}, {0xff, 0xf0, 0xe0}},
        {19.8, {0x3a, 0x52, 0x8c}, {0xf0, 0x96, 0x6e}, {0xf8, 0xd6, 0xc0}},
        {21.0, {0x22, 0x2e, 0x58}, {0x5a, 0x4e, 0x78}, {0xb0, 0xae, 0xd0}},
        {22.0, {0x18, 0x22, 0x44}, {0x34, 0x44, 0x6c}, night},
        {24.0, {0x18, 0x22, 0x44}, {0x34, 0x44, 0x6c}, night},
    };
    hour = std::clamp(hour, 0.0, 24.0);
    const Key *after = std::find_if(std::begin(keys), std::end(keys), [hour](const Key &key) { return key.hour >= hour; });
    const Key *before = after == std::begin(keys) ? after : after - 1;
    const double share = after->hour > before->hour ? (hour - before->hour) / (after->hour - before->hour) : 0.0;
    return {fade(before->top, after->top, share), fade(before->horizon, after->horizon, share),
            fade(before->tint, after->tint, share), 180.0 + (hour - 12.0) * 15.0,
            55.0 * std::sin(M_PI * (hour - 6.0) / 12.0)};
}

// The hour now, or MT_RACE_HOUR (0-24) to see another time of day.
double hourOfDay()
{
    bool given = false;
    const double forced = qEnvironmentVariable("MT_RACE_HOUR").toDouble(&given);
    if (given)
        return forced;
    const QTime now = QTime::currentTime();
    return now.hour() + now.minute() / 60.0;
}

QVector3D skyDirection(double azimuthDeg, double elevationDeg)
{
    const double azimuth = qDegreesToRadians(azimuthDeg);
    const double elevation = qDegreesToRadians(elevationDeg);
    return {static_cast<float>(std::sin(azimuth) * std::cos(elevation)), static_cast<float>(std::sin(elevation)),
            static_cast<float>(-std::cos(azimuth) * std::cos(elevation))};
}

void paintSun(QPainter &painter, const Lens &lens, const QVector3D &eye, const DayLight &light)
{
    if (light.sunElevationDeg < -3.0)
        return;
    const auto sun = lens.project(eye + skyDirection(light.sunAzimuthDeg, light.sunElevationDeg) * 20000.0f);
    if (!sun)
        return;
    const double radius = lens.focalPx() * qDegreesToRadians(1.4);
    const double low = std::clamp(1.0 - light.sunElevationDeg / 20.0, 0.0, 1.0);   // redder near the horizon
    const QColor disc = fade(QColor(0xff, 0xfb, 0xe8), QColor(0xff, 0xb0, 0x60), low);
    QRadialGradient glow(sun->first, radius * 7.0);
    glow.setColorAt(0.0, QColor(disc.red(), disc.green(), disc.blue(), 150));
    glow.setColorAt(1.0, QColor(disc.red(), disc.green(), disc.blue(), 0));
    painter.setPen(Qt::NoPen);
    painter.setBrush(glow);
    painter.drawEllipse(sun->first, radius * 7.0, radius * 7.0);
    painter.setBrush(disc);
    painter.drawEllipse(sun->first, radius, radius);
}

// Fair-weather clouds round the sky, drifting slowly with the race clock.
void paintClouds(QPainter &painter, const Lens &lens, const QVector3D &eye, const DayLight &light, double raceSec)
{
    constexpr int kClouds = 18;
    const QColor top = fade(Qt::white, light.skyHorizon, 0.25);
    const QColor under = fade(QColor(0xd4, 0xda, 0xe2), light.skyTop, 0.35);
    painter.setPen(Qt::NoPen);
    for (int cloud = 0; cloud < kClouds; ++cloud) {
        const double azimuth = scatter(cloud, 31) * 360.0 + raceSec * 0.02;
        const double elevation = 2.0 + scatter(cloud, 32) * 12.0;
        const auto centre = lens.project(eye + skyDirection(azimuth, elevation) * 20000.0f);
        if (!centre)
            continue;
        const double width = lens.focalPx() * qDegreesToRadians(5.0 + scatter(cloud, 33) * 11.0) * (1.0 - elevation / 40.0);
        const double height = width * 0.22;
        QColor shade = under;
        shade.setAlpha(205);
        painter.setBrush(shade);
        painter.drawEllipse(QPointF(centre->first.x(), centre->first.y() + height * 0.25), width * 0.5, height * 0.45);
        QColor puff = top;
        puff.setAlpha(225);
        painter.setBrush(puff);
        for (int part = 0; part < 5; ++part) {
            const double along = (scatter(cloud * 7 + part, 34) - 0.5) * width * 0.7;
            const double size = (0.18 + scatter(cloud * 7 + part, 35) * 0.16) * width;
            painter.drawEllipse(QPointF(centre->first.x() + along, centre->first.y() - size * 0.25), size, size * 0.62);
        }
    }
}

// Trees as painted pictures (tools/courses/make_tree_sprites.py); MT_TREES=shapes
// draws the older plain shapes.
bool treePictures()
{
    static const bool pictures = qEnvironmentVariable("MT_TREES") != QLatin1String("shapes");
    return pictures;
}

enum class TreePicture { BroadleafA, BroadleafB, Plane, ConiferA, ConiferB, Olive, StonePine, Cypress, Palm };
// In TreePicture's order.
constexpr std::array<const char *, 9> kTreePicturePaths = {
    ":/trees/broadleaf-a.png", ":/trees/broadleaf-b.png", ":/trees/plane.png", ":/trees/conifer-a.png",
    ":/trees/conifer-b.png", ":/trees/olive.png", ":/trees/stone-pine.png", ":/trees/cypress.png", ":/trees/palm.png"};

// The trees of the region, from two rolls of the dice: olives, umbrella pines
// and cypresses low on the Riviera and in Provence (palms in the Riviera's
// towns), plane trees along the streets of Paris and New York.
TreePicture localTree(HouseStyle style, bool conifer, bool town, double elevationM, double roll, double second)
{
    const bool mediterranean = (style == HouseStyle::Riviera || style == HouseStyle::Provence) && elevationM < 600.0;
    if (conifer) {
        if (mediterranean)
            return roll < 0.7 ? TreePicture::StonePine : TreePicture::Cypress;
        return second > 0.5 ? TreePicture::ConiferA : TreePicture::ConiferB;
    }
    const TreePicture broadleaf = second > 0.5 ? TreePicture::BroadleafA : TreePicture::BroadleafB;
    if (mediterranean && style == HouseStyle::Riviera) {
        if (town)
            return roll < 0.4 ? TreePicture::Palm : roll < 0.55 ? TreePicture::StonePine : roll < 0.65 ? TreePicture::Cypress
                : roll < 0.75 ? TreePicture::Olive : broadleaf;
        return roll < 0.35 ? TreePicture::Olive : roll < 0.55 ? TreePicture::StonePine : roll < 0.68 ? TreePicture::Cypress : broadleaf;
    }
    if (mediterranean)
        return roll < 0.15 ? TreePicture::Olive : roll < 0.27 ? TreePicture::Cypress : roll < 0.35 ? TreePicture::StonePine : broadleaf;
    if ((style == HouseStyle::Paris && roll < 0.45) || (style == HouseStyle::NewYork && roll < 0.35))
        return TreePicture::Plane;
    return broadleaf;
}

// How many trees the ground grows beside the road, how far out and how tall.
struct TreeKind {
    int copies = 1;           // tries per slot and side
    double chance = 0.55;
    double reachM = 14.0;     // how far from the verge they stand
    double minHeightM = 5.0;
    double extraHeightM = 5.0;
    double coniferShare = 0.0;
};
TreeKind treesFor(Cover cover, double elevationM)
{
    const double mountain = std::clamp((elevationM - 700.0) / 600.0, 0.0, 1.0);
    switch (cover) {
    case Cover::Forest: return TreeKind{3, 0.8, 36.0, 7.0, 7.0, 0.5 * mountain};
    case Cover::Conifer: return TreeKind{3, 0.85, 36.0, 8.0, 9.0, 1.0};
    case Cover::Park: return TreeKind{2, 0.45, 30.0, 6.0, 8.0, 0.0};
    case Cover::Scrub: return TreeKind{2, 0.5, 30.0, 1.2, 2.0, 0.3};
    case Cover::Meadow: return TreeKind{1, 0.12, 30.0, 5.0, 6.0, mountain};
    case Cover::Farmland:
    case Cover::Vineyard: return TreeKind{1, 0.06, 30.0, 5.0, 5.0, 0.0};
    case Cover::Town: return TreeKind{1, 0.2, 6.0, 6.0, 4.0, 0.0};
    case Cover::Rock:
    case Cover::Limestone:
    case Cover::Snow:
    case Cover::Water: return TreeKind{0, 0.0, 0.0, 0.0, 0.0, 0.0};
    case Cover::Unknown: break;
    }
    return TreeKind{};
}

// How tall a kind of tree stands next to the scatter's height for its ground.
double treeHeightShare(TreePicture picture)
{
    switch (picture) {
    case TreePicture::Olive: return 0.6;
    case TreePicture::Cypress: return 1.25;
    case TreePicture::StonePine: return 1.15;
    default: return 1.0;
    }
}

// A tree picture \a heightPx tall standing on \a foot, hazed with distance.
// Pictures are prescaled to a few halving sizes (never above the source, so a
// tree brushing the camera cannot allocate a screen-sized image) and drawn at
// the exact size, so trees grow smoothly. Haze is the tree's silhouette in the
// haze colour laid over it at the haze opacity, so it fades without steps.
void drawTreePicture(QPainter &painter, const QPointF &foot, double heightPx, TreePicture picture, double haze,
                     const QColor &hazeColour)
{
    struct Level {
        QPixmap tree;
        QHash<QRgb, QPixmap> silhouettes;
    };
    constexpr int kPictures = 9;
    constexpr int kLevels = 5;
    static Level levels[kPictures][kLevels];
    static bool loaded = false;
    if (!loaded) {
        for (int pictureIndex = 0; pictureIndex < kPictures; ++pictureIndex) {
            const QImage source = QImage(QString::fromLatin1(kTreePicturePaths.at(pictureIndex)))
                                      .convertToFormat(QImage::Format_ARGB32_Premultiplied);
            for (int level = 0; level < kLevels; ++level) {
                const int levelHeight = std::max(1, source.height() >> level);
                levels[pictureIndex][level].tree = QPixmap::fromImage(
                    level == 0 ? source : source.scaledToHeight(levelHeight, Qt::SmoothTransformation));
            }
        }
        loaded = true;
    }
    if (heightPx < 3.0 || heightPx > 20000.0)
        return;
    Level *chosen = &levels[static_cast<int>(picture)][0];
    for (int level = kLevels - 1; level >= 0; --level) {
        chosen = &levels[static_cast<int>(picture)][level];
        if (chosen->tree.height() >= heightPx)
            break;
    }
    if (chosen->tree.isNull())
        return;
    const double widthPx = heightPx * chosen->tree.width() / chosen->tree.height();
    const QRectF target(foot.x() - widthPx / 2.0, foot.y() - heightPx, widthPx, heightPx);
    const bool wasSmooth = painter.testRenderHint(QPainter::SmoothPixmapTransform);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto restoreHint = qScopeGuard([&painter, wasSmooth] {
        painter.setRenderHint(QPainter::SmoothPixmapTransform, wasSmooth);
    });
    painter.drawPixmap(target, chosen->tree, chosen->tree.rect());
    const double veilAlpha = std::min(0.9, std::clamp(haze, 0.0, 1.0) * 0.85);
    if (veilAlpha <= 0.01)
        return;
    auto silhouette = chosen->silhouettes.constFind(hazeColour.rgb());
    if (silhouette == chosen->silhouettes.cend()) {
        QImage image = chosen->tree.toImage().convertToFormat(QImage::Format_ARGB32_Premultiplied);
        QPainter tint(&image);
        tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
        tint.fillRect(image.rect(), QColor(hazeColour.rgb()));
        tint.end();
        silhouette = chosen->silhouettes.insert(hazeColour.rgb(), QPixmap::fromImage(std::move(image)));
    }
    const double previousOpacity = painter.opacity();
    painter.setOpacity(previousOpacity * veilAlpha);
    painter.drawPixmap(target, *silhouette, silhouette->rect());
    painter.setOpacity(previousOpacity);
}

// A street lamp: a dark pole and its lantern.
void drawLamp(QPainter &painter, const QPointF &foot, double pxPerM, double haze)
{
    const QColor iron = fade(QColor(0x2e, 0x31, 0x36), kGroundHaze, haze);
    painter.setPen(QPen(iron, std::max(1.0, 0.14 * pxPerM)));
    painter.drawLine(foot, QPointF(foot.x(), foot.y() - 4.2 * pxPerM));
    painter.setPen(Qt::NoPen);
    painter.setBrush(iron);
    painter.drawRect(QRectF(foot.x() - 0.22 * pxPerM, foot.y() - 4.9 * pxPerM, 0.44 * pxPerM, 0.7 * pxPerM));
    painter.setBrush(fade(QColor(0xf4, 0xe6, 0xb8), kGroundHaze, haze));
    painter.drawRect(QRectF(foot.x() - 0.15 * pxPerM, foot.y() - 4.8 * pxPerM, 0.3 * pxPerM, 0.45 * pxPerM));
}

} // namespace

RaceView::CameraPose RaceView::moveCamera() const
{
    const RaceCourse &course = m_race->course();
    const double yourDistance = std::max(-kStartGridM, m_race->riders().constFirst().distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const double raceSec = m_race->elapsedSec();
    const QPointF origin = project(yourDistance);
    const double originElevation = course.elevationAt(yourDistance);
    auto height = [&](double distance) {
        return (course.elevationAt(std::clamp(distance, firstDistance, lastDistance)) - originElevation) * kElevationScale;
    };
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(firstDistance, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    // The camera faces where the road will be a little further on and turns
    // towards it smoothly, so it swings round a hairpin instead of snapping.
    const QPointF chord = project(std::min(yourDistance + kTurnChordM, lastDistance)) - origin;
    const QPointF here = heading(yourDistance);
    const double wantedYaw = std::hypot(chord.x(), chord.y()) > 1.0 ? std::atan2(chord.y(), chord.x())
                                                                    : std::atan2(here.y(), here.x());
    const double wantedPitch = kPitchShare * std::atan2(height(yourDistance + kLookAheadM), kLookAheadM);
    const double cameraStepSec = raceSec - m_cameraRaceSec;
    if (m_cameraRaceSec < 0.0 || cameraStepSec < 0.0 || cameraStepSec > 3.0) {
        m_cameraYaw = wantedYaw;
        m_cameraPitch = wantedPitch;
    } else {
        const double share = 1.0 - std::exp(-cameraStepSec / kCameraTurnSec);
        m_cameraYaw = wrapAngle(m_cameraYaw + wrapAngle(wantedYaw - m_cameraYaw) * share);
        m_cameraPitch += (wantedPitch - m_cameraPitch) * share;
    }
    m_cameraRaceSec = raceSec;
    const QVector3D facing(static_cast<float>(std::cos(m_cameraYaw)), 0.0f, static_cast<float>(-std::sin(m_cameraYaw)));
    const QVector3D eye = -facing * static_cast<float>(kCameraBackM)
        + QVector3D(0.0f, static_cast<float>(std::max(0.0, height(yourDistance - kCameraBackM)) + kCameraUpM), 0.0f);
    const QVector3D target = facing * static_cast<float>(kLookAheadM)
        + QVector3D(0.0f, static_cast<float>(0.4 + std::tan(m_cameraPitch) * kLookAheadM), 0.0f);
    return {origin, originElevation, eye, target};
}

namespace {
quint32 packColour(const QColor &colour)
{
    return static_cast<quint32>(colour.red()) | (static_cast<quint32>(colour.green()) << 8)
        | (static_cast<quint32>(colour.blue()) << 16) | (static_cast<quint32>(colour.alpha()) << 24);
}

// Triangles for the graphics card, each face lit by the sun.
class RiderMesh
{
public:
    /// A \a glow mesh is light added onto what is behind it, in one colour.
    RiderMesh(QVector<RaceView::GpuVertex> &out, double opacity, std::optional<QColor> glow = std::nullopt)
        : m_out(out), m_opacity(opacity), m_glow(glow)
    {
    }
    /// Every lit face also casts its shadow along \a toSun onto the road's
    /// plane through \a ground, into \a shadows.
    void castShadows(QVector<RaceView::GpuVertex> *shadows, const QVector3D &toSun, const QVector3D &ground,
                     const QVector3D &roadUp, const QColor &shade)
    {
        m_shadows = shadows;
        m_toSun = toSun;
        m_shadowGround = ground;
        m_roadUp = roadUp;
        m_shadowRgba = packColour(shade);
    }

    /// A face of a shape around \a inside, lit on its outer side.
    void triangle(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QVector3D &inside,
                  const QColor &colour)
    {
        QVector3D normal = QVector3D::crossProduct(b - a, c - a);
        if (normal.lengthSquared() < 1e-12f)
            return;
        normal.normalize();
        if (QVector3D::dotProduct(normal, (a + b + c) / 3.0f - inside) < 0.0f)
            normal = -normal;
        if (m_shadows) {
            const float towardsUp = QVector3D::dotProduct(m_toSun, m_roadUp);
            for (const QVector3D *corner : {&a, &b, &c}) {
                const float over = QVector3D::dotProduct(*corner - m_shadowGround, m_roadUp);
                const QVector3D cast = *corner - m_toSun * (over / towardsUp);
                m_shadows->append({cast.x(), cast.y(), cast.z(), m_shadowRgba});
            }
        }
        const double sun = std::max(0.0f, QVector3D::dotProduct(normal, kSun));
        const double sky = 0.5 + 0.5 * normal.y();
        add(a, b, c, colour, 0.42 + 0.18 * sky + 0.5 * sun);
    }
    /// A flat shape on the ground, unlit.
    void flat(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QColor &colour) { add(a, b, c, colour, 1.0); }
    /// A tube from \a from to \a to, \a sides round, \a radius at each end.
    void tube(const QVector3D &from, const QVector3D &to, double fromRadius, double toRadius, const QColor &colour, int sides = 6)
    {
        const QVector3D axis = to - from;
        if (axis.lengthSquared() < 1e-8f)
            return;
        const QVector3D along = axis.normalized();
        const QVector3D helper = std::abs(along.y()) < 0.9f ? QVector3D(0, 1, 0) : QVector3D(1, 0, 0);
        const QVector3D first = QVector3D::crossProduct(along, helper).normalized();
        const QVector3D second = QVector3D::crossProduct(along, first);
        auto rim = [&](const QVector3D &centre, double radius, int step) {
            const double angle = 2.0 * M_PI * step / sides;
            return centre + (first * static_cast<float>(std::cos(angle)) + second * static_cast<float>(std::sin(angle)))
                * static_cast<float>(radius);
        };
        const QVector3D middle = (from + to) / 2.0f;
        for (int step = 0; step < sides; ++step) {
            const QVector3D a = rim(from, fromRadius, step), b = rim(from, fromRadius, step + 1);
            const QVector3D c = rim(to, toRadius, step + 1), d = rim(to, toRadius, step);
            triangle(a, b, c, middle, colour);
            triangle(a, c, d, middle, colour);
            triangle(from, b, a, middle, colour);
            triangle(to, d, c, middle, colour);
        }
    }
    /// A ball, a little squashed along \a up by \a squash.
    void ball(const QVector3D &centre, double radius, const QColor &colour, const QVector3D &up = {0, 1, 0}, double squash = 1.0)
    {
        constexpr int kRings = 5;
        constexpr int kSegments = 8;
        const QVector3D helper = std::abs(up.y()) < 0.9f ? QVector3D(0, 1, 0) : QVector3D(1, 0, 0);
        const QVector3D first = QVector3D::crossProduct(up, helper).normalized();
        const QVector3D second = QVector3D::crossProduct(up, first);
        auto at = [&](int ring, int segment) {
            const double polar = M_PI * ring / kRings;
            const double around = 2.0 * M_PI * segment / kSegments;
            return centre + (up * static_cast<float>(std::cos(polar) * squash)
                             + (first * static_cast<float>(std::cos(around)) + second * static_cast<float>(std::sin(around)))
                                 * static_cast<float>(std::sin(polar)))
                * static_cast<float>(radius);
        };
        for (int ring = 0; ring < kRings; ++ring)
            for (int segment = 0; segment < kSegments; ++segment) {
                triangle(at(ring, segment), at(ring + 1, segment), at(ring + 1, segment + 1), centre, colour);
                triangle(at(ring, segment), at(ring + 1, segment + 1), at(ring, segment + 1), centre, colour);
            }
    }

private:
    static inline const QVector3D kSun = QVector3D(-0.45f, 0.77f, -0.45f).normalized();
    void add(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QColor &colour, double light)
    {
        const QColor &shade = m_glow ? *m_glow : colour;
        const double alpha = shade.alphaF() * m_opacity;
        // Premultiplied, as the pipeline blends; a glow covers little and adds its light.
        auto channel = [&](int value) { return std::clamp(static_cast<int>(std::lround(value * light * alpha)), 0, 255); };
        const double cover = m_glow ? 0.3 * alpha : alpha;
        const QColor lit(channel(shade.red()), channel(shade.green()), channel(shade.blue()),
                         std::clamp(static_cast<int>(std::lround(255.0 * cover)), 0, 255));
        const quint32 rgba = packColour(lit);
        for (const QVector3D *corner : {&a, &b, &c})
            m_out.append({corner->x(), corner->y(), corner->z(), rgba});
    }
    QVector<RaceView::GpuVertex> &m_out;
    double m_opacity;
    std::optional<QColor> m_glow;
    QVector<RaceView::GpuVertex> *m_shadows = nullptr;
    QVector3D m_toSun, m_shadowGround, m_roadUp;
    quint32 m_shadowRgba = 0;
};

// Where a solid rider's race number and name tag go.
struct RiderMarks {
    QVector3D backCentre;   // on the jersey, between the hips and the shoulders
    QVector3D backOut;      // out of the back
    QVector3D backUp;       // along the back, to the shoulders
    QVector3D across;       // to the rider's right
    QVector3D headTop;
};

// The rider drawRider paints, as solid shapes for the graphics card: the same
// skeleton, poses and pedalling, seen from any side and lit by the sun. A
// ghost is a glow of light in its colour.
RiderMarks buildRider(QVector<RaceView::GpuVertex> &out, const QVector3D &groundUnderRoad, const QVector3D &forward,
                      const QVector3D &right, const QVector3D &up, const RiderLook &look, double opacity, bool near,
                      QVector<RaceView::GpuVertex> *shadows = nullptr, const QVector3D &toSun = {})
{
    // The tyres roll on the road's surface, which lies a few centimetres over the ground.
    constexpr float kRoadSurfaceM = 0.05f;
    const QVector3D ground = groundUnderRoad + QVector3D(0, kRoadSurfaceM, 0);
    RiderMesh mesh(out, opacity, look.ghost ? std::optional<QColor>(look.jersey) : std::nullopt);
    const double rockAmplitude = look.pose == Pose::Sprinting ? 0.3 : look.pose == Pose::Climbing ? 0.13 : 0.0;
    const bool sprint = look.pose == Pose::Sprinting;
    const double drive = -std::cos(look.pedalPhase);
    const double rock = sprint ? -rockAmplitude * drive : rockAmplitude * std::sin(look.pedalPhase);
    auto tilted = [&](double angle) {
        return (up * static_cast<float>(std::cos(angle)) + right * static_cast<float>(std::sin(angle))).normalized();
    };
    const QVector3D bikeUp = tilted(rock);
    const QVector3D bodyUp = tilted((sprint ? -0.15 : -0.25) * rock);
    auto point = [&](double alongM, double acrossM, double upM, const QVector3D &upAxis) {
        const QVector3D acrossAxis = QVector3D::crossProduct(forward, upAxis).normalized();
        return ground + forward * static_cast<float>(alongM) + acrossAxis * static_cast<float>(acrossM)
            + upAxis * static_cast<float>(upM);
    };
    const QVector3D level(0, 1, 0);
    auto at = [&](double alongM, double acrossM, double upM) { return point(alongM, acrossM, upM, bikeUp); };
    auto body = [&](double alongM, double acrossM, double upM) { return point(alongM, acrossM, upM, bodyUp); };
    const int sides = near ? 6 : 4;

    // The shadow and, under you while drafting, the draft ring: flat on the road.
    auto ring = [&](double alongR, double acrossR, double lift, int step) {
        const double angle = step * M_PI / 12.0;
        return point(alongR * std::cos(angle), acrossR * std::sin(angle), lift, level);
    };
    constexpr double kOverRoadM = 0.03;   // over the road's paint
    // A pool of shade under the bike and, in the sun, the rider's own shape
    // cast on the road: drawn as shadows, which darken the road only once
    // where they overlap.
    constexpr int kShadowAlpha = 100;
    if (!look.ghost) {
        QVector<RaceView::GpuVertex> &shade = shadows ? *shadows : out;
        RiderMesh pool(shade, opacity);
        for (int step = 0; step < 24; ++step)
            pool.flat(ring(0, 0, kOverRoadM, 0), ring(0.75, 0.3, kOverRoadM, step), ring(0.75, 0.3, kOverRoadM, step + 1),
                      QColor(0, 0, 0, kShadowAlpha));
        if (shadows && !toSun.isNull()) {
            const QVector3D roadUp = QVector3D::crossProduct(right, forward).normalized();
            mesh.castShadows(shadows, toSun, ground + roadUp * static_cast<float>(kOverRoadM), roadUp,
                             QColor(0, 0, 0, static_cast<int>(std::lround(kShadowAlpha * opacity))));
        }
    }
    if (look.drafting)
        for (int step = 0; step < 24; ++step) {
            const double lift = kOverRoadM + 0.005;
            const QVector3D a = ring(0.9, 0.46, lift, step), b = ring(0.9, 0.46, lift, step + 1);
            const QVector3D c = ring(1.0, 0.54, lift, step + 1), d = ring(1.0, 0.54, lift, step);
            mesh.flat(a, b, c, kDraft);
            mesh.flat(a, c, d, kDraft);
        }

    // Wheels: a tyre round each hub, a lighter rim inside it, the hub.
    constexpr double kWheelR = 0.34;
    constexpr double kHubM = 0.5;
    const int wheelSteps = near ? 16 : 10;
    const QColor rim(0x6a, 0x6e, 0x76);
    for (const double hub : {-kHubM, kHubM}) {
        auto onWheel = [&](double radius, int step) {
            const double angle = 2.0 * M_PI * step / wheelSteps;
            return at(hub + radius * std::cos(angle), 0.0, kWheelR + radius * std::sin(angle));
        };
        for (int step = 0; step < wheelSteps; ++step) {
            mesh.tube(onWheel(kWheelR - 0.012, step), onWheel(kWheelR - 0.012, step + 1), 0.016, 0.016, kTyre, 4);
            if (near)
                mesh.tube(onWheel(kWheelR - 0.05, step), onWheel(kWheelR - 0.05, step + 1), 0.012, 0.012, rim, 4);
        }
        if (near)
            for (int spoke = 0; spoke < 4; ++spoke)
                mesh.tube(at(hub, 0, kWheelR), onWheel(kWheelR - 0.05, spoke * wheelSteps / 4), 0.004, 0.004, rim, 3);
        mesh.tube(at(hub, -0.05, kWheelR), at(hub, 0.05, kWheelR), 0.02, 0.02, kTyre, 4);
    }
    // Frame, fork, seat post and saddle, bars.
    const QColor frame(0x3a, 0x3d, 0x44);
    const QColor tape(0x22, 0x23, 0x27);
    const QVector3D bottomBracket = at(-0.05, 0, 0.3);
    const QVector3D seatTop = at(-0.2, 0, 0.85);
    const QVector3D headTop = at(0.42, 0, 0.92);
    for (const auto &[from, to] : std::initializer_list<std::pair<QVector3D, QVector3D>>{
             {at(-kHubM, 0, kWheelR), bottomBracket}, {bottomBracket, seatTop}, {seatTop, headTop},
             {bottomBracket, headTop}, {headTop, at(kHubM, 0, kWheelR)}, {at(-kHubM, 0, kWheelR), seatTop},
             {headTop, at(0.48, 0, 0.95)}})
        mesh.tube(from, to, 0.02, 0.02, frame, sides);
    mesh.tube(at(-0.32, 0, 0.88), at(-0.1, 0, 0.88), 0.035, 0.025, tape, 4);   // the saddle
    mesh.tube(at(0.48, -0.2, 0.95), at(0.48, 0.2, 0.95), 0.016, 0.016, tape, sides);
    for (const int side : {-1, 1}) {
        const QVector3D drop[] = {at(0.48, side * 0.2, 0.95), at(0.54, side * 0.2, 0.97), at(0.57, side * 0.2, 0.9),
                                  at(0.54, side * 0.2, 0.83), at(0.47, side * 0.2, 0.84)};
        for (int piece = 0; piece + 1 < 5; ++piece)
            mesh.tube(drop[piece], drop[piece + 1], 0.016, 0.016, tape, 4);
    }

    struct Stance {
        double hipAlong, hipUp, shoulderAlong, shoulderUp, headAlong, headUp;
    };
    const Stance stance = look.pose == Pose::Sprinting ? Stance{0.12, 1.1, 0.46, 1.28, 0.16, 0.13}
        : look.pose == Pose::Climbing                  ? Stance{0.04, 1.12, 0.3, 1.42, 0.13, 0.16}
                                                       : Stance{-0.2, 0.88, 0.2, 1.18, 0.14, 0.16};
    const double bob = sprint ? 0.035 * std::cos(2.0 * look.pedalPhase) : 0.0;
    const double roll = sprint ? drive : 0.0;
    const double hipAlong = stance.hipAlong;
    const double hipUp = stance.hipUp - bob;
    const double shoulderAlong = stance.shoulderAlong;
    const double shoulderUp = stance.shoulderUp - bob * 0.8;

    // Legs round the cranks, half a turn apart: thigh, calf, shoe, crank.
    constexpr double kCrankM = 0.17;
    const QColor skin(0xd9, 0xa8, 0x82);
    for (const int side : {-1, 1}) {
        const double angle = look.pedalPhase + (side > 0 ? M_PI : 0.0);
        const double footAlong = -0.05 + kCrankM * std::cos(angle);
        const double footUp = 0.3 + kCrankM * std::sin(angle);
        const double kneeAlong = (hipAlong + footAlong) / 2.0 + (look.pose == Pose::Seated ? 0.2 : 0.14);
        const double kneeUp = (hipUp + footUp) / 2.0 + 0.1;
        const QVector3D hip = body(hipAlong, side * 0.1, hipUp);
        const QVector3D knee = body(kneeAlong, side * 0.12, kneeUp);
        const QVector3D foot = at(footAlong, side * 0.12, footUp);
        mesh.tube(hip, knee, 0.08, 0.055, kShorts, sides);
        mesh.tube(knee, foot, 0.05, 0.035, near ? skin : kShorts.lighter(130), sides);
        mesh.tube(at(footAlong - 0.05, side * 0.12, footUp), at(footAlong + 0.08, side * 0.12, footUp), 0.035, 0.03,
                  Qt::white, 4);
        mesh.tube(at(-0.05, side * 0.08, 0.3), at(footAlong, side * 0.1, footUp), 0.012, 0.012, frame, 4);
    }

    // The back, shoulders, arms to the bars (in the drops for a sprint), the helmet.
    const QColor jersey = look.sprintFlash ? kSprint : look.jersey;
    const QVector3D hipCentre = body(hipAlong + 0.02, 0, hipUp + 0.04);
    const QVector3D shoulderCentre = body(shoulderAlong, 0, shoulderUp);
    mesh.tube(hipCentre, shoulderCentre, 0.15, 0.17, jersey, near ? 8 : 5);
    auto shoulderOn = [&](int side) {
        const double pull = side * roll;
        return body(shoulderAlong + 0.05 * pull, side * 0.17, shoulderUp - 0.01 - 0.06 * pull);
    };
    mesh.tube(shoulderOn(-1), shoulderOn(1), 0.08, 0.08, jersey, sides);
    for (const int side : {-1, 1}) {
        const QVector3D shoulder = shoulderOn(side);
        const QVector3D hand = sprint ? at(0.53, side * 0.2, 0.86) : at(0.52, side * 0.2, 0.97);
        const QColor sleeve = jersey.darker(115);
        if (sprint) {
            const double pull = side * roll;
            const QVector3D elbow = body(0.38 - 0.04 * pull, side * (0.3 + 0.07 * pull), 0.98 - 0.05 * pull);
            mesh.tube(shoulder, elbow, 0.05, 0.04, sleeve, sides);
            mesh.tube(elbow, hand, 0.035, 0.03, near ? skin : sleeve, sides);
        } else {
            const QVector3D elbow = (shoulder + hand) / 2.0f - bodyUp * 0.04f;
            mesh.tube(shoulder, elbow, 0.05, 0.04, sleeve, sides);
            mesh.tube(elbow, hand, 0.035, 0.03, near ? skin : sleeve, sides);
        }
    }
    const QVector3D head = point(shoulderAlong + stance.headAlong, sprint ? 0.02 * roll : 0.0,
                                 shoulderUp + stance.headUp + bob * 0.5, bodyUp);
    mesh.tube(shoulderCentre, head, 0.05, 0.05, skin, 4);   // the neck
    mesh.ball(head, 0.11, skin, bodyUp);
    // The helmet: a shell over the top of the head, stretched back.
    mesh.ball(head + bodyUp * 0.03f - forward * 0.02f, 0.135, look.jersey.darker(140), bodyUp, 0.8);

    RiderMarks marks;
    const QVector3D backAlong = (shoulderCentre - hipCentre).normalized();
    marks.across = QVector3D::crossProduct(forward, bodyUp).normalized();
    QVector3D backOut = QVector3D::crossProduct(marks.across, backAlong).normalized();
    if (QVector3D::dotProduct(backOut, bodyUp) < 0.0f)
        backOut = -backOut;
    marks.backOut = backOut;
    marks.backUp = backAlong;
    marks.backCentre = (hipCentre + shoulderCentre) / 2.0f + backOut * 0.17f;
    marks.headTop = head + bodyUp * 0.17f;
    return marks;
}
} // namespace

QStringList RaceView::gpuTreePictures()
{
    QStringList paths;
    for (const char *path : kTreePicturePaths)
        paths.append(QString::fromLatin1(path));
    return paths;
}

const QVector<RaceView::GpuShapeVertex> &RaceView::gpuLandmarks() const
{
    if (m_gpuLandmarksBuilt)
        return m_gpuLandmarks;
    m_gpuLandmarksBuilt = true;
    const RaceScenery::Surroundings *land = m_race->course().surroundings();
    if (!land)
        return m_gpuLandmarks;
    // The road sampled every 10 m, to find where it passes nearest each landmark.
    const RaceCourse &course = m_race->course();
    const double roadM = course.isLoop() ? course.lapDistanceM() : course.totalDistanceM();
    QVector<QPointF> road;
    const auto samples = static_cast<qsizetype>(roadM / 10.0);
    for (qsizetype sample = 0; sample <= samples; ++sample)
        road.append(project(10.0 * static_cast<double>(sample)));
    m_landmarkRoadAhead.clear();
    m_landmarkRoadAt.clear();
    for (const RaceScenery::Surroundings::Landmark &mark : land->landmarks()) {
        qsizetype nearest = 0;
        double nearestM = std::numeric_limits<double>::max();
        for (qsizetype index = 0; index < road.size(); ++index) {
            const QPointF offset = road.at(index) - mark.position;
            const double squared = QPointF::dotProduct(offset, offset);
            if (squared < nearestM) {
                nearestM = squared;
                nearest = index;
            }
        }
        const QPointF ahead = road.size() > 1 ? road.at(std::min(nearest + 1, road.size() - 1)) - road.at(std::max<qsizetype>(nearest - 1, 0))
                                              : QPointF(0, 1);
        const double length = std::hypot(ahead.x(), ahead.y());
        m_landmarkRoadAhead.append(length > 0.0 ? ahead / length : QPointF(0, 1));
        m_landmarkRoadAt.append(10.0 * static_cast<double>(nearest));
        const QVector<GpuShapes::Vertex> shape = GpuShapes::landmark(mark.kind, mark.heightM);
        if (shape.isEmpty())
            continue;
        // Its front (+z) turned to the road; across it, the right of someone facing it.
        QPointF front = road.isEmpty() ? QPointF(0, -1) : road.at(nearest) - mark.position;
        const double frontLength = std::hypot(front.x(), front.y());
        front = frontLength > 0.5 ? front / frontLength : QPointF(0, -1);
        const QPointF side(-front.y(), front.x());
        for (const GpuShapes::Vertex &vertex : shape) {
            const QPointF at = mark.position + side * vertex.x + front * vertex.z;
            const QPointF normal = side * vertex.nx + front * vertex.nz;
            m_gpuLandmarks.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(mark.baseM),
                                   vertex.y, static_cast<float>(normal.x()), vertex.ny, static_cast<float>(-normal.y()),
                                   vertex.rgba});
        }
    }
    return m_gpuLandmarks;
}

const QVector<RaceView::GpuBuildingVertex> &RaceView::gpuBuildings() const
{
    if (m_gpuBuildingsBuilt)
        return m_gpuBuildings;
    m_gpuBuildingsBuilt = true;
    const RaceScenery::Surroundings *land = m_race->course().surroundings();
    if (!land)
        return m_gpuBuildings;
    const HouseStyle style = houseStyleNamed(land->houseStyle());
    const bool shuttered = style == HouseStyle::Riviera || style == HouseStyle::Provence;
    const double houseBelowM = shuttered ? 22.0 : 13.0;
    constexpr double kFloorM = 3.4;
    const QVector3D sunDirection = QVector3D(-0.45f, 0.77f, -0.45f).normalized();
    // A landmark is a model of its own: the map's building parts that make
    // it up (the Eiffel Tower is two dozen 330 m blocks) are left out.
    auto partOfALandmark = [&](const RaceScenery::Surroundings::Building &building) {
        QPointF middle;
        for (const QPointF &corner : building.footprint)
            middle += corner;
        middle /= static_cast<double>(building.footprint.size());
        return std::any_of(land->landmarks().cbegin(), land->landmarks().cend(), [&](const auto &mark) {
            if (mark.kind == QLatin1String("hairpin") || mark.kind == QLatin1String("placesign"))
                return false;
            const double reachM = std::max(15.0, 0.5 * mark.heightM);
            return building.heightM > 0.5 * mark.heightM && QLineF(middle, mark.position).length() < reachM;
        });
    };
    for (const RaceScenery::Surroundings::Building &building : land->buildings()) {
        const QVector<QPointF> &footprint = building.footprint;
        const qsizetype count = footprint.size();
        if (count < 3 || partOfALandmark(building))
            continue;
        const double heightM = building.heightM;
        const double wallHeightM = heightM + 1.0;
        const QColor wall = QColor::fromRgb(building.wallRgb);
        const QColor roof = QColor::fromRgb(building.roofRgb);
        const int floors = std::min(120, static_cast<int>((heightM - 0.8) / kFloorM));
        const bool rowHouse = (style == HouseStyle::NewYork || style == HouseStyle::Montreal) && heightM < 30.0;
        const int pick = static_cast<int>((wall.rgb() >> 3) % 3);
        const QColor shutter = style == HouseStyle::Riviera
            ? QColor(0x3e, 0x6a, 0x44)
            : std::array<QColor, 3>{QColor(0x6e, 0x8e, 0x9c), QColor(0x86, 0x96, 0x68), QColor(0xb4, 0xa4, 0x86)}.at(pick);
        const quint32 shutterRgba = shuttered ? packColour(shutter) : 0u;
        auto corner = [&](const QPointF &at, quint32 rgba, double alongM, double upM, double wallM, double windows,
                          int wallFloors, double sun) {
            m_gpuBuildings.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(building.baseM),
                                   rgba, static_cast<float>(alongM), static_cast<float>(upM), static_cast<float>(wallM),
                                   static_cast<float>(windows), static_cast<float>(wallFloors), static_cast<float>(sun),
                                   rowHouse ? 1.0f : 0.0f, static_cast<float>(wallHeightM), shutterRgba});
        };
        for (qsizetype index = 0; index < count; ++index) {
            if (building.hiddenWalls.value(index, false))
                continue;
            const QPointF &from = footprint.at(index);
            const QPointF &to = footprint.at((index + 1) % count);
            const QPointF edge = to - from;
            const double wallM = std::hypot(edge.x(), edge.y());
            if (wallM < 0.01)
                continue;
            const double sun = (edge.y() * -0.6 + -edge.x() * 0.8) / wallM;
            const quint32 rgba = packColour(wall.lighter(static_cast<int>(100 + 22 * sun)));
            // Towers get a band of glass along each floor; houses separate windows.
            const int across = heightM < houseBelowM ? static_cast<int>(wallM / 3.2) : 0;
            const int wallFloors = heightM < houseBelowM && across < 1 ? 0 : floors;
            const double windows = across;
            corner(from, rgba, 0.0, 0.0, wallM, windows, wallFloors, sun);
            corner(to, rgba, wallM, 0.0, wallM, windows, wallFloors, sun);
            corner(to, rgba, wallM, wallHeightM, wallM, windows, wallFloors, sun);
            corner(from, rgba, 0.0, 0.0, wallM, windows, wallFloors, sun);
            corner(to, rgba, wallM, wallHeightM, wallM, windows, wallFloors, sun);
            corner(from, rgba, 0.0, wallHeightM, wallM, windows, wallFloors, sun);

            // What stands out from the wall: plain coloured faces, given by
            // (share along the wall, metres above the base, metres out).
            const QPointF outward(edge.y() / wallM, -edge.x() / wallM);
            using Spot = std::tuple<double, double, double>;
            // A railing face (railTopM > 0) is cut into bars by the shader close up.
            auto face = [&](const QColor &colour, std::initializer_list<Spot> corners, double railTopM = 0.0) {
                const quint32 faceRgba = packColour(colour);
                const std::vector<Spot> spots(corners);
                for (const std::size_t at : {std::size_t(0), std::size_t(1), std::size_t(2), std::size_t(0), std::size_t(2),
                                             std::size_t(3)}) {
                    const auto &[u, upM, outM] = spots.at(at);
                    corner(from + edge * u + outward * outM, faceRgba, u * wallM, upM + 1.0, railTopM + 1.0,
                           railTopM > 0.0 ? -2.0 : -1.0, 0, 0.0);
                }
            };
            for (const auto &shop : building.shopfronts) {
                if (shop.wall != index)
                    continue;
                const double half = shop.widthM / 2.0 / wallM;
                static const std::array<QColor, 4> kAny = {QColor(0x2f, 0x6f, 0x8f), QColor(0x8a, 0x3b, 0x3b),
                                                           QColor(0x3e, 0x6b, 0x3a), QColor(0x6b, 0x4a, 0x8a)};
                const QColor awning = shop.kind == 1 ? QColor(0xb0, 0x30, 0x30)
                    : shop.kind == 2                 ? QColor(0x2e, 0x6b, 0x3f)
                    : shop.kind == 3                 ? QColor(0x2e, 0x8b, 0x57)
                    : shop.kind == 4                 ? QColor(0x23, 0x39, 0x5b)
                    : shop.kind == 5                 ? QColor(0xc0, 0x7a, 0x2c)
                    : shop.kind == 6                 ? QColor(0x2c, 0x5f, 0xa8)
                                                     : kAny.at(static_cast<std::size_t>(shop.alongU * 1000) % 4);
                const bool striped = shop.kind == 1 || shop.kind == 5;
                const double glassFrom = shop.alongU - half * 0.85;
                const double doorFrom = shop.alongU + half * 0.3;
                const double doorTo = shop.alongU + half * 0.85;
                const double windowTo = doorFrom - 0.25 / wallM;
                constexpr double kProudM = 0.03;   // just in front of the wall, so the two never fight
                face(QColor(0x45, 0x55, 0x63), {{glassFrom, -1.0, kProudM}, {windowTo, -1.0, kProudM}, {windowTo, 2.2, kProudM},
                                                {glassFrom, 2.2, kProudM}});
                face(QColor(0x2c, 0x34, 0x3d), {{doorFrom, -1.0, kProudM}, {doorTo, -1.0, kProudM}, {doorTo, 2.1, kProudM},
                                                {doorFrom, 2.1, kProudM}});
                constexpr int kStripes = 6;
                for (int stripe = 0; stripe < kStripes; ++stripe) {
                    const double stripeFrom = shop.alongU - half + 2.0 * half * stripe / kStripes;
                    const double stripeTo = shop.alongU - half + 2.0 * half * (stripe + 1) / kStripes;
                    const QColor colour = striped && stripe % 2 ? QColor(0xf2, 0xee, 0xe6) : awning;
                    face(colour, {{stripeFrom, 2.75, 0.0}, {stripeTo, 2.75, 0.0}, {stripeTo, 2.35, 0.9}, {stripeFrom, 2.35, 0.9}});
                    face(colour.darker(125),
                         {{stripeFrom, 2.35, 0.9}, {stripeTo, 2.35, 0.9}, {stripeTo, 2.15, 0.9}, {stripeFrom, 2.15, 0.9}});
                }
            }
            // Balconies: wooden ones on an Alpine house, stacked iron ones on
            // a Montreal plex, with its staircase up from the pavement.
            const bool alpine = style == HouseStyle::Alpine;
            const bool plex = style == HouseStyle::Montreal && heightM < houseBelowM;
            const double fromBalconyU = 0.5 / wallM;
            const double toBalconyU = 1.0 - 0.5 / wallM;
            if ((alpine || plex) && floors >= 2 && toBalconyU > fromBalconyU) {
                const QColor frame = alpine ? QColor(0x6a, 0x48, 0x2e) : QColor(0x34, 0x36, 0x3a);
                const QColor railing = alpine ? QColor(0x7a, 0x56, 0x38) : QColor(0x54, 0x56, 0x5a);
                const double depthM = alpine ? 1.2 : 1.4;
                for (int floor = 1; floor < floors && (alpine || floor <= 2); ++floor) {
                    const double floorM = floor * kFloorM + 0.6;
                    face(frame, {{fromBalconyU, floorM, 0.0}, {toBalconyU, floorM, 0.0}, {toBalconyU, floorM, depthM},
                                 {fromBalconyU, floorM, depthM}});
                    face(frame, {{fromBalconyU, floorM - 0.2, depthM}, {toBalconyU, floorM - 0.2, depthM},
                                 {toBalconyU, floorM, depthM}, {fromBalconyU, floorM, depthM}});
                    face(railing, {{fromBalconyU, floorM, depthM}, {toBalconyU, floorM, depthM},
                                   {toBalconyU, floorM + 1.0, depthM}, {fromBalconyU, floorM + 1.0, depthM}},
                         alpine ? 0.0 : floorM + 1.0);
                    for (const double endU : {fromBalconyU, toBalconyU})
                        face(railing, {{endU, floorM, 0.0}, {endU, floorM, depthM}, {endU, floorM + 1.0, depthM},
                                       {endU, floorM + 1.0, 0.0}});
                }
                constexpr double kRunM = 3.6;
                const double stairFromU = toBalconyU - kRunM / wallM;
                if (plex && wallM > 7.0 && stairFromU > fromBalconyU) {
                    const double landingM = kFloorM + 0.6;
                    const double innerM = depthM;
                    const double outerM = depthM + 1.0;
                    const double topU = toBalconyU - 1.0 / wallM;
                    face(frame, {{topU, landingM, innerM}, {toBalconyU, landingM, innerM}, {toBalconyU, landingM, outerM},
                                 {topU, landingM, outerM}});
                    face(railing, {{stairFromU, 0.0, innerM}, {topU, landingM, innerM}, {topU, landingM, outerM},
                                   {stairFromU, 0.0, outerM}});
                    constexpr int kSteps = 14;
                    for (int step = 1; step < kSteps; ++step) {
                        const double share = static_cast<double>(step) / kSteps;
                        const double u = stairFromU + (topU - stairFromU) * share;
                        const double upM = landingM * share + 0.02;
                        face(frame, {{u, upM, innerM}, {u + 0.06 / wallM, upM, innerM}, {u + 0.06 / wallM, upM, outerM},
                                     {u, upM, outerM}});
                    }
                    for (const double sideM : {innerM, outerM}) {
                        face(frame, {{stairFromU, -0.25, sideM}, {topU, landingM - 0.25, sideM}, {topU, landingM, sideM},
                                     {stairFromU, 0.0, sideM}});
                        face(frame, {{stairFromU, 0.9, sideM}, {topU, landingM + 0.9, sideM}, {topU, landingM + 0.98, sideM},
                                     {stairFromU, 0.98, sideM}});
                    }
                    face(frame, {{toBalconyU, landingM + 0.9, outerM}, {topU, landingM + 0.9, outerM},
                                 {topU, landingM + 0.98, outerM}, {toBalconyU, landingM + 0.98, outerM}});
                }
            }
        }
        if (building.pitched) {
            // A roof about a third as high as the building is wide.
            double area = 0.0;
            for (qsizetype index = 0; index < count; ++index) {
                const QPointF &p = footprint.at(index);
                const QPointF &q = footprint.at((index + 1) % count);
                area += p.x() * q.y() - q.x() * p.y();
            }
            const double roofM = std::clamp(0.3 * std::sqrt(std::abs(area) / 2.0), 1.5, 7.0);
            const QVector3D apex(static_cast<float>(building.centre.x()), static_cast<float>(wallHeightM + roofM),
                                 static_cast<float>(-building.centre.y()));
            for (qsizetype index = 0; index < count; ++index) {
                const QPointF &from = footprint.at(index);
                const QPointF &to = footprint.at((index + 1) % count);
                const QVector3D a(static_cast<float>(from.x()), static_cast<float>(wallHeightM), static_cast<float>(-from.y()));
                const QVector3D b(static_cast<float>(to.x()), static_cast<float>(wallHeightM), static_cast<float>(-to.y()));
                QVector3D normal = QVector3D::crossProduct(b - a, apex - a);
                const QVector3D middle = (a + b) / 2.0f;
                if (QVector3D::dotProduct(normal, QVector3D(middle.x() - apex.x(), 0.0f, middle.z() - apex.z())) < 0.0f)
                    normal = -normal;
                const double sun = QVector3D::dotProduct(normal.normalized(), sunDirection);
                const quint32 rgba = packColour(roof.lighter(static_cast<int>(85 + 35 * sun)));
                corner(from, rgba, 0.0, wallHeightM, 0.0, -1.0, 0, 0.0);
                corner(to, rgba, 0.0, wallHeightM, 0.0, -1.0, 0, 0.0);
                corner(building.centre, rgba, 0.0, wallHeightM + roofM, 0.0, -1.0, 0, 0.0);
            }
        } else {
            const quint32 rgba = packColour(roof);
            for (qsizetype index = 1; index + 1 < count; ++index)
                for (const qsizetype at : {qsizetype(0), index, index + 1})
                    corner(footprint.at(at), rgba, 0.0, wallHeightM, 0.0, -1.0, 0, 0.0);
        }
    }
    return m_gpuBuildings;
}

const QVector<RaceView::GpuTree> &RaceView::gpuTrees() const
{
    if (m_gpuTreesBuilt)
        return m_gpuTrees;
    m_gpuTreesBuilt = true;
    const RaceCourse &course = m_race->course();
    const RaceScenery::Surroundings *land = course.surroundings();
    if (!land)
        return m_gpuTrees;
    const HouseStyle houseStyle = houseStyleNamed(land->houseStyle());
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const double lapLength = course.lapDistanceM();
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(firstDistance, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    auto mapPoint = [&](double distance, double lateralM) {
        const double clamped = std::clamp(distance, firstDistance, lastDistance);
        const QPointF along = heading(clamped);
        return project(clamped) + QPointF(along.y(), -along.x()) * lateralM;
    };
    auto onFirstLap = [&](double distance, const QPointF &mapMetres) {
        return mapMetres - project(distance) + project(std::fmod(distance, lapLength));
    };
    // The lap's road by 25 m cells, so "is this clear of every road" looks at
    // the few pieces nearby rather than the whole course.
    constexpr double kCellM = 25.0;
    QHash<qint64, QVector<int>> cells;
    auto cellKey = [](qint64 x, qint64 y) { return (x << 32) ^ (y & 0xffffffff); };
    for (qsizetype index = 1; index < m_projected.size(); ++index) {
        const QPointF a = m_projected.at(index - 1);
        const QPointF b = m_projected.at(index);
        const auto x0 = static_cast<qint64>(std::floor(std::min(a.x(), b.x()) / kCellM));
        const auto x1 = static_cast<qint64>(std::floor(std::max(a.x(), b.x()) / kCellM));
        const auto y0 = static_cast<qint64>(std::floor(std::min(a.y(), b.y()) / kCellM));
        const auto y1 = static_cast<qint64>(std::floor(std::max(a.y(), b.y()) / kCellM));
        for (qint64 x = x0; x <= x1; ++x)
            for (qint64 y = y0; y <= y1; ++y)
                cells[cellKey(x, y)].append(static_cast<int>(index));
    }
    auto clearOfRoad = [&](const QPointF &point, double clearanceM) {
        const auto x0 = static_cast<qint64>(std::floor((point.x() - clearanceM) / kCellM));
        const auto x1 = static_cast<qint64>(std::floor((point.x() + clearanceM) / kCellM));
        const auto y0 = static_cast<qint64>(std::floor((point.y() - clearanceM) / kCellM));
        const auto y1 = static_cast<qint64>(std::floor((point.y() + clearanceM) / kCellM));
        for (qint64 x = x0; x <= x1; ++x)
            for (qint64 y = y0; y <= y1; ++y) {
                const auto found = cells.constFind(cellKey(x, y));
                if (found == cells.cend())
                    continue;
                for (const int index : *found) {
                    const QPointF a = m_projected.at(index - 1);
                    const QPointF ab = m_projected.at(index) - a;
                    const double lengthSq = ab.x() * ab.x() + ab.y() * ab.y();
                    const double t = lengthSq > 0.0
                        ? std::clamp(((point.x() - a.x()) * ab.x() + (point.y() - a.y()) * ab.y()) / lengthSq, 0.0, 1.0)
                        : 0.0;
                    const QPointF nearest = a + ab * t;
                    if (std::hypot(point.x() - nearest.x(), point.y() - nearest.y()) < clearanceM)
                        return false;
                }
            }
        return true;
    };

    const QVector<RaceScenery::Surroundings::MappedTree> &mapped = land->mappedTrees();
    for (qsizetype index = 0; index < mapped.size(); ++index) {
        const RaceScenery::Surroundings::MappedTree &tree = mapped.at(index);
        if (land->nearBuilding(tree.position, 1.5))
            continue;
        const TreePicture picture = tree.plane
            ? TreePicture::Plane
            : localTree(houseStyle, tree.conifer, true, tree.baseM, scatter(index, 24), scatter(index, 23));
        const double heightM = tree.heightM > 0.0 ? tree.heightM : (9.0 + scatter(index, 21) * 8.0) * treeHeightShare(picture);
        m_gpuTrees.append({static_cast<float>(tree.position.x()), static_cast<float>(tree.position.y()),
                           static_cast<float>(tree.baseM), static_cast<float>(heightM), static_cast<float>(picture)});
    }
    const double fromDistance = course.isLoop() ? 0.0 : firstDistance;
    const double toDistance = course.isLoop() ? lapLength : lastDistance;
    const auto firstSlot = static_cast<qint64>(std::floor(fromDistance / kTreeSlotM));
    const auto lastSlot = static_cast<qint64>(toDistance / kTreeSlotM);
    for (qint64 slot = firstSlot; slot <= lastSlot; ++slot)
        for (const int side : {-1, 1}) {
            const double slotDistance = static_cast<double>(slot) * kTreeSlotM;
            const double lapSlot = slotDistance < 0.0 && !course.isLoop()
                ? 1.0e7 - slotDistance
                : std::fmod(std::fmod(slotDistance, lapLength) + lapLength, lapLength);
            const qint64 slotKey = static_cast<qint64>(lapSlot / kTreeSlotM) * 2 + (side > 0 ? 1 : 0);
            const QPointF beside = mapPoint(slotDistance, side * (kRoadHalfWidthM + 10.0));
            const TreeKind kind = treesFor(land->coverAt(beside), land->heightAt(beside));
            for (int copy = 0; copy < kind.copies; ++copy) {
                const qint64 key = slotKey * 4 + copy;
                if (scatter(key, 1) > kind.chance)
                    continue;
                const double distance = slotDistance + scatter(key, 2) * kTreeSlotM;
                const double lateral = side * (kRoadHalfWidthM + 3.0 + scatter(key, 3) * kind.reachM);
                const QPointF treeMap = mapPoint(distance, lateral);
                if (!clearOfRoad(onFirstLap(distance, treeMap), kTreeClearanceM))
                    continue;
                if (std::abs(lateral) > kRealVergeWidthM && treesFor(land->coverAt(treeMap), 0.0).copies == 0)
                    continue;
                constexpr double kCrownClearM = 3.5;
                if (land->nearBuilding(treeMap, kCrownClearM))
                    continue;
                constexpr double kMappedTreeReachM = 25.0;
                if (land->nearMappedTree(treeMap, kMappedTreeReachM))
                    continue;
                const bool conifer = scatter(key, 6) < kind.coniferShare;
                const TreePicture picture = localTree(houseStyle, conifer, land->coverAt(treeMap) == Cover::Town,
                                                      land->heightAt(treeMap), scatter(key, 7), scatter(key, 5));
                const double heightM = (kind.minHeightM + scatter(key, 4) * kind.extraHeightM) * treeHeightShare(picture);
                // On the verge the tree stands at the road's height, beyond it on the real ground.
                const double elevationM = std::abs(lateral) > kRealVergeWidthM
                    ? land->heightAt(treeMap)
                    : course.elevationAt(std::clamp(distance, firstDistance, lastDistance));
                m_gpuTrees.append({static_cast<float>(treeMap.x()), static_cast<float>(treeMap.y()),
                                   static_cast<float>(elevationM), static_cast<float>(heightM),
                                   static_cast<float>(picture)});
            }
        }
    // Marker posts every 10 m on both verges, and the mapped street lamps.
    const auto firstPost = static_cast<qint64>(std::ceil(fromDistance / kPostSpacingM));
    const auto lastPost = static_cast<qint64>(toDistance / kPostSpacingM);
    for (qint64 post = firstPost; post <= lastPost; ++post)
        for (const int side : {-1, 1}) {
            const double distance = static_cast<double>(post) * kPostSpacingM;
            const QPointF postMap = mapPoint(distance, side * (kRoadHalfWidthM + 0.6));
            if (!clearOfRoad(onFirstLap(distance, postMap), kPostClearanceM))
                continue;
            m_gpuProps.append({static_cast<float>(postMap.x()), static_cast<float>(postMap.y()),
                               static_cast<float>(course.elevationAt(std::clamp(distance, firstDistance, lastDistance))),
                               0.0f});
        }
    for (const RaceScenery::Surroundings::Lamp &lamp : land->lamps())
        m_gpuProps.append({static_cast<float>(lamp.position.x()), static_cast<float>(lamp.position.y()),
                           static_cast<float>(lamp.baseM), 1.0f});
    return m_gpuTrees;
}

const QVector<RaceView::GpuProp> &RaceView::gpuProps() const
{
    gpuTrees();
    return m_gpuProps;
}

double RaceView::gpuTreeRangeM()
{
    return kSceneryRangeM;
}

double RaceView::gpuPropRangeM()
{
    return kLampRangeM;
}

void RaceView::paintGpuSprites(QPainter &atlas, const QSizeF &atlasSize, const QSizeF &areaPx,
                               QVector<GpuSprite> &sprites) const
{
    m_gpuSpriteSink = &sprites;
    m_gpuAtlas = GpuAtlasShelves{atlasSize};
    m_gpuRiders.clear();
    m_gpuRidersSeeThrough.clear();
    m_gpuShadows.clear();
    m_gpuPanels.clear();
    QPainter &layer = atlas;
    const auto done = qScopeGuard([this]() { m_gpuSpriteSink = nullptr; });
    paintRoad(layer, QRectF(QPointF(0, 0), areaPx));
}

RaceView::GpuFrame RaceView::gpuFrame(const QSizeF &areaPx) const
{
    const RaceCourse &course = m_race->course();
    const double yourDistance = std::max(-kStartGridM, m_race->riders().constFirst().distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const CameraPose pose = moveCamera();
    const Lens lens(pose.eye, pose.target, QRectF(QPointF(0, 0), areaPx));
    const DayLight daylight = dayLightAt(hourOfDay());

    GpuFrame frame;
    frame.view = lens.view();
    frame.originMap = pose.origin;
    frame.eyeMap = pose.origin + QPointF(pose.eye.x(), -pose.eye.z());
    frame.originElevationM = pose.originElevation;
    frame.horizonShare = areaPx.height() > 0.0 ? std::clamp(lens.horizonY() / areaPx.height(), 0.0, 1.0) : 0.5;
    frame.skyTop = daylight.skyTop;
    frame.skyHorizon = daylight.skyHorizon;
    frame.tint = daylight.tint;
    frame.sunUp = daylight.sunElevationDeg >= -3.0;
    frame.toSun = skyDirection(daylight.sunAzimuthDeg, daylight.sunElevationDeg);
    const double low = std::clamp(1.0 - daylight.sunElevationDeg / 20.0, 0.0, 1.0);   // redder near the horizon
    frame.sunColour = fade(QColor(0xff, 0xfb, 0xe8), QColor(0xff, 0xb0, 0x60), low);
    // The clouds paintClouds draws, drifting with the race clock.
    frame.cloudTop = fade(Qt::white, daylight.skyHorizon, 0.25);
    frame.cloudUnder = fade(QColor(0xd4, 0xda, 0xe2), daylight.skyTop, 0.35);
    const double raceSec = m_race->elapsedSec();
    for (std::size_t cloud = 0; cloud < GpuFrame::kClouds; ++cloud) {
        const int seed = static_cast<int>(cloud);
        const double azimuth = std::fmod(scatter(seed, 31) * 360.0 + raceSec * 0.02, 360.0);
        const double elevation = 2.0 + scatter(seed, 32) * 12.0;
        const double width = (5.0 + scatter(seed, 33) * 11.0) * (1.0 - elevation / 40.0);
        const double height = width * 0.22;
        auto box = [](double x, double y, double rx, double ry) {
            return QVector4D(static_cast<float>(x), static_cast<float>(y), static_cast<float>(rx), static_cast<float>(ry));
        };
        frame.clouds.at(cloud) = box(azimuth, elevation, width * 0.9, width * 0.6);
        frame.puffs.at(cloud * 6) = box(0.0, -height * 0.25, width * 0.5, height * 0.45);
        for (int part = 0; part < 5; ++part) {
            const double along = (scatter(seed * 7 + part, 34) - 0.5) * width * 0.7;
            const double size = (0.18 + scatter(seed * 7 + part, 35) * 0.16) * width;
            frame.puffs.at(cloud * 6 + 1 + static_cast<std::size_t>(part)) = box(along, size * 0.25, size, size * 0.62);
        }
    }

    const RaceScenery::Surroundings *land = course.surroundings();
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(firstDistance, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    struct Station {
        double distance;
        QPointF ground;
        QPointF right;
        double height;
    };
    QVector<Station> stations;
    const double roadEnd = std::min(yourDistance + kViewDistanceM, lastDistance);
    double station = std::max(firstDistance, yourDistance - kCameraBackM - 4.0);
    while (station <= roadEnd + 0.01) {
        const double clamped = std::clamp(station, firstDistance, lastDistance);
        const QPointF along = heading(clamped);
        stations.append({station, project(clamped), QPointF(along.y(), -along.x()),
                         (course.elevationAt(clamped) - pose.originElevation) * kElevationScale});
        station += 2.0 + std::max(0.0, station - yourDistance) / 25.0;
    }
    auto toWorld = [&](const Station &station, double lateralM, double upM) {
        const QPointF ground = station.ground + station.right * lateralM;
        return QVector3D(static_cast<float>(ground.x() - pose.origin.x()), static_cast<float>(station.height + upM),
                         static_cast<float>(-(ground.y() - pose.origin.y())));
    };
    auto quad = [&](const Station &near, const Station &far, double fromLateralM, double toLateralM, double upM,
                    const QColor &colour) {
        const quint32 rgba = packColour(colour);
        const QVector3D corners[4] = {toWorld(near, fromLateralM, upM), toWorld(near, toLateralM, upM),
                                      toWorld(far, toLateralM, upM), toWorld(far, fromLateralM, upM)};
        for (const int corner : {0, 1, 2, 0, 2, 3})
            frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
    };
    for (qsizetype index = 1; index < stations.size(); ++index) {
        const Station &near = stations.at(index - 1);
        const Station &far = stations.at(index);
        const double haze = (far.distance - yourDistance) / kViewDistanceM;
        for (const int side : {-1, 1}) {
            QColor verge = kGrassNear;
            if (land) {
                const QPointF beside = near.ground + near.right * (side * (kRoadHalfWidthM + 6.0));
                const Cover cover = land->coverAt(beside);
                verge = cover == Cover::Town ? QColor(0x9d, 0x99, 0x90)
                    : cover == Cover::Water ? kGrassNear
                    : cover == Cover::Forest || cover == Cover::Conifer ? QColor(0x4b, 0x6d, 0x37)
                    : coverColour(cover);
                verge = verge.darker(static_cast<int>(100 + 30 * (0.77 - land->lightAt(beside))));
            }
            quad(near, far, side * kRoadHalfWidthM, side * kRealVergeWidthM, 0.02, verge);
            quad(near, far, side * kRoadHalfWidthM, side * (kRoadHalfWidthM - 0.3), 0.05,
                 fade(RaceColours::grade(course.gradeAt(near.distance)), kHaze, haze * 0.6));
        }
        quad(near, far, -kRoadHalfWidthM, kRoadHalfWidthM, 0.04, fade(kRoad, kHaze, haze * 0.6));
        // Centre dashes, 6 m on, 6 m off, cut where they start and end so
        // they slide past smoothly rather than a slice at a time.
        constexpr double kDashM = 6.0;
        const double sliceM = far.distance - near.distance;
        if (sliceM <= 0.0)
            continue;
        auto between = [&](double distance) {
            const double share = std::clamp((distance - near.distance) / sliceM, 0.0, 1.0);
            return Station{distance, near.ground + (far.ground - near.ground) * share,
                           near.right + (far.right - near.right) * share, near.height + (far.height - near.height) * share};
        };
        const QColor dashColour = fade(QColor(235, 235, 235), kRoad, haze);
        const auto firstDash = static_cast<qint64>(std::floor(near.distance / (2 * kDashM)));
        const auto lastDash = static_cast<qint64>(std::floor(far.distance / (2 * kDashM)));
        for (qint64 dashIndex = firstDash; dashIndex <= lastDash; ++dashIndex) {
            const double dashStart = static_cast<double>(dashIndex) * 2 * kDashM;
            const double from = std::max(near.distance, dashStart);
            const double to = std::min(far.distance, dashStart + kDashM);
            if (to > from && from >= 0.0)
                quad(between(from), between(to), -0.08, 0.08, 0.06, dashColour);
        }
    }
    return frame;
}

void RaceView::paintRoad(QPainter &painter, const QRectF &area) const
{
    const RaceCourse &course = m_race->course();
    const QVector<RaceSimulation::Rider> &riders = m_race->riders();
    const RaceSimulation::Rider &you = riders.constFirst();
    const double yourDistance = std::max(-kStartGridM, you.distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const double raceSec = m_race->elapsedSec();

    if (m_reliefM < 0.0) {
        double lowest = 1e9;
        double highest = -1e9;
        for (const RaceCourse::Point &point : course.points()) {
            lowest = std::min(lowest, point.elevationM);
            highest = std::max(highest, point.elevationM);
        }
        m_reliefM = highest - lowest;
    }

    // World: x east, y up, z south, in metres from you (floats stay precise).
    const QPointF origin = project(yourDistance);
    const double originElevation = course.elevationAt(yourDistance);
    auto height = [&](double distance) {
        return (course.elevationAt(std::clamp(distance, firstDistance, lastDistance)) - originElevation) * kElevationScale;
    };
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(firstDistance, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    auto toWorld = [&](const QPointF &ground, double elevation) {
        return QVector3D(static_cast<float>(ground.x() - origin.x()), static_cast<float>(elevation),
                         static_cast<float>(-(ground.y() - origin.y())));
    };
    // lateralM > 0 is right of the direction of travel.
    auto mapPoint = [&](double distance, double lateralM) {
        const double clamped = std::clamp(distance, firstDistance, lastDistance);
        const QPointF along = heading(clamped);
        return project(clamped) + QPointF(along.y(), -along.x()) * lateralM;
    };
    auto world = [&](double distance, double lateralM, double upM = 0.0) {
        return toWorld(mapPoint(distance, lateralM), height(distance) + upM);
    };
    // Clear of every stretch of road (m_projected is one lap, in the same map
    // metres); each slot is the same every lap, so it is checked once.
    auto offRoad = [&](qint64 slotKey, const QPointF &mapMetres, double clearanceM) {
        const auto known = m_sceneryClear.constFind(slotKey);
        if (known != m_sceneryClear.cend())
            return *known;
        const bool clear = RaceScenery::distanceToRoute(m_projected, mapMetres) >= clearanceM;
        m_sceneryClear.insert(slotKey, clear);
        return clear;
    };

    const CameraPose pose = moveCamera();
    const QVector3D facing(static_cast<float>(std::cos(m_cameraYaw)), 0.0f, static_cast<float>(-std::sin(m_cameraYaw)));
    const QVector3D eye = pose.eye;
    const Lens lens(eye, pose.target, area);

    painter.save();
    painter.setClipRect(area);

    // Sky, the hills or mountains on the horizon, then the plain below it.
    const double horizon = std::clamp(lens.horizonY(), area.top(), area.bottom());
    const DayLight daylight = dayLightAt(hourOfDay());
    // On the GPU path the sky, the ground and the road are drawn underneath;
    // only what stands up is painted here, hidden behind hills as before.
    const bool groundOnGpu = m_gpuView != nullptr;
    if (!groundOnGpu) {
        QLinearGradient sky(0, area.top(), 0, horizon);
        sky.setColorAt(0, daylight.skyTop);
        sky.setColorAt(1, daylight.skyHorizon);
        painter.fillRect(QRectF(area.left(), area.top(), area.width(), horizon - area.top()), sky);
    }
    painter.setRenderHint(QPainter::Antialiasing);
    if (!groundOnGpu) {
        paintSun(painter, lens, eye, daylight);
        paintClouds(painter, lens, eye, daylight, raceSec);
    }
    const RaceScenery::Surroundings *land = course.surroundings();
    const HouseStyle houseStyle = land ? houseStyleNamed(land->houseStyle()) : HouseStyle::Plain;
    Skyline skyline;
    const QPointF eyeMap = origin + QPointF(eye.x(), -eye.z());
    if (land) {
        if (!groundOnGpu)
            painter.fillRect(QRectF(area.left(), horizon, area.width(), area.bottom() - horizon), kGroundHaze);
        paintTerrain(painter, m_terrainImage, skyline, area, lens, eye, *land, origin, originElevation, groundOnGpu);
    } else {
        const bool mountains = m_reliefM > 300.0;
        paintRidge(painter, area, horizon, lens.focalPx(), m_cameraYaw, mountains ? 9.0 : 2.5, 1.3, kFarRidge);
        paintRidge(painter, area, horizon, lens.focalPx(), m_cameraYaw, mountains ? 5.0 : 1.4, 4.1, kNearRidge);
        QLinearGradient grass(0, horizon, 0, area.bottom());
        grass.setColorAt(0, kGrassFar);
        grass.setColorAt(1, kGrassNear);
        painter.fillRect(QRectF(area.left(), horizon, area.width(), area.bottom() - horizon), grass);
    }
    const double vergeWidth = land ? kRealVergeWidthM : kVergeWidthM;
    // The ground's height, as drawn, at a map point (curving away with the Earth).
    auto groundRise = [&](const QPointF &mapMetres, double elevationM) {
        const QPointF offset = mapMetres - eyeMap;
        return (elevationM - originElevation) * kElevationScale
            - QPointF::dotProduct(offset, offset) / (2.0 * kEarthRadiusM);
    };

    // The road and the grass beside it, at the road's own height, in slices
    // drawn far to near by depth so a hairpin's other leg sits right.
    struct Quad {
        double depth;
        int layer;   // within a slice: grass, road, verge, centre line, finish band
        QPolygonF shape;
        QColor colour;
    };
    QVector<Quad> quads;
    auto addQuad = [&](double depth, int layer, std::initializer_list<QVector3D> corners, const QColor &colour) {
        QPolygonF shape;
        for (const QVector3D &corner : corners) {
            const auto projected = lens.project(corner);
            if (!projected)
                return;
            shape.append(projected->first);
        }
        quads.append({depth, layer, shape, colour});
    };
    const double roadEnd = std::min(yourDistance + kViewDistanceM, lastDistance);
    // Every 2 m close by, further apart into the distance.
    QVector<double> stations;
    double station = std::max(firstDistance, yourDistance - kCameraBackM - 4.0);
    while (station <= roadEnd + 0.01) {
        stations.append(station);
        station += 2.0 + std::max(0.0, station - yourDistance) / 25.0;
    }
    // Each station's place, direction and height, worked out once.
    struct Station {
        QPointF ground;
        QPointF right;
        double height;
        QColor verge[2];   // left, right
        // How far out to each side the ground can be drawn: on the inside
        // of a tight turn, past the turn's centre it would fold back over itself.
        double reach[2] = {std::numeric_limits<double>::max(), std::numeric_limits<double>::max()};
    };
    QVector<Station> stationGeometry;
    stationGeometry.reserve(stations.size());
    for (const double distance : std::as_const(stations)) {
        const double clamped = std::clamp(distance, firstDistance, lastDistance);
        const QPointF along = heading(clamped);
        Station station{project(clamped), QPointF(along.y(), -along.x()), height(clamped), {kGrassNear, kGrassNear}};
        if (land)
            for (const int side : {0, 1}) {
                const QPointF beside = station.ground + station.right * ((side ? 1.0 : -1.0) * (kRoadHalfWidthM + 6.0));
                const Cover cover = land->coverAt(beside);
                QColor verge = cover == Cover::Town ? QColor(0x9d, 0x99, 0x90)
                    : cover == Cover::Water ? kGrassNear
                    : cover == Cover::Forest || cover == Cover::Conifer ? QColor(0x4b, 0x6d, 0x37)
                    : coverColour(cover);
                station.verge[side] = verge.darker(static_cast<int>(100 + 30 * (0.77 - land->lightAt(beside))));
            }
        stationGeometry.append(station);
    }
    // Where the ground changes (woods to lawn), the verge fades over about
    // 30 m rather than changing colour at a line across it.
    if (land) {
        constexpr double kVergeBlendM = 15.0;
        QVector<std::array<QColor, 2>> blended(stationGeometry.size());
        for (qsizetype index = 0; index < stationGeometry.size(); ++index)
            for (const int side : {0, 1}) {
                double red = 0.0;
                double green = 0.0;
                double blue = 0.0;
                double total = 0.0;
                for (qsizetype other = index; other >= 0 && stations.at(index) - stations.at(other) <= kVergeBlendM; --other) {
                    const double weight = 1.0 - (stations.at(index) - stations.at(other)) / (kVergeBlendM + 1.0);
                    const QColor &colour = stationGeometry.at(other).verge[side];
                    red += colour.redF() * weight;
                    green += colour.greenF() * weight;
                    blue += colour.blueF() * weight;
                    total += weight;
                }
                for (qsizetype other = index + 1;
                     other < stationGeometry.size() && stations.at(other) - stations.at(index) <= kVergeBlendM; ++other) {
                    const double weight = 1.0 - (stations.at(other) - stations.at(index)) / (kVergeBlendM + 1.0);
                    const QColor &colour = stationGeometry.at(other).verge[side];
                    red += colour.redF() * weight;
                    green += colour.greenF() * weight;
                    blue += colour.blueF() * weight;
                    total += weight;
                }
                blended[index][side] = QColor::fromRgbF(static_cast<float>(red / total), static_cast<float>(green / total),
                                                        static_cast<float>(blue / total));
            }
        for (qsizetype index = 0; index < stationGeometry.size(); ++index)
            for (const int side : {0, 1})
                stationGeometry[index].verge[side] = blended.at(index).at(side);
    }
    for (qsizetype index = 1; index + 1 < stationGeometry.size(); ++index) {
        auto alongOf = [](const Station &station) { return QPointF(-station.right.y(), station.right.x()); };
        const QPointF before = alongOf(stationGeometry.at(index - 1));
        const QPointF after = alongOf(stationGeometry.at(index + 1));
        const double turnLeft = std::atan2(before.x() * after.y() - before.y() * after.x(),
                                           QPointF::dotProduct(before, after));
        const double span = stations.at(index + 1) - stations.at(index - 1);
        if (std::abs(turnLeft) < 1e-6 || span <= 0.0)
            continue;
        constexpr double kShortOfCentre = 0.9;
        stationGeometry[index].reach[turnLeft > 0.0 ? 0 : 1] = kShortOfCentre * span / std::abs(turnLeft);
    }
    for (qsizetype index = 1; index < stations.size(); ++index) {
        const double near = stations.at(index - 1);
        const double far = stations.at(index);
        const Station &nearStation = stationGeometry.at(index - 1);
        const Station &farStation = stationGeometry.at(index);
        // Shadows world() for the slice's corners, from the stations above.
        auto world = [&](double distance, double lateralM, double upM = 0.0) {
            const Station &station = distance == near ? nearStation : farStation;
            const double reach = station.reach[lateralM < 0.0 ? 0 : 1];
            return toWorld(station.ground + station.right * std::clamp(lateralM, -reach, reach), station.height + upM);
        };
        const auto middle = lens.project(toWorld((nearStation.ground + farStation.ground) / 2.0,
                                                 (nearStation.height + farStation.height) / 2.0));
        if (!middle)
            continue;
        const double depth = middle->second;
        if (skyline.hides(middle->first, depth))
            continue;
        const double haze = (far - yourDistance) / kViewDistanceM;
        for (const int side : {-1, 1}) {
            const QColor grassColour = land ? fade(nearStation.verge[side > 0 ? 1 : 0], kGroundHaze, hazeShare(depth))
                                            : fade(kGrassNear, kGrassFar, depth / kViewDistanceM);
            addQuad(depth, 0, {world(near, side * kRoadHalfWidthM), world(near, side * vergeWidth),
                               world(far, side * vergeWidth), world(far, side * kRoadHalfWidthM)}, grassColour);
            addQuad(depth, 2, {world(near, side * kRoadHalfWidthM, 0.01), world(near, side * (kRoadHalfWidthM - 0.3), 0.01),
                               world(far, side * (kRoadHalfWidthM - 0.3), 0.01), world(far, side * kRoadHalfWidthM, 0.01)},
                    fade(RaceColours::grade(course.gradeAt(near)), kHaze, haze * 0.6));
        }
        addQuad(depth, 1, {world(near, -kRoadHalfWidthM, 0.005), world(near, kRoadHalfWidthM, 0.005),
                           world(far, kRoadHalfWidthM, 0.005), world(far, -kRoadHalfWidthM, 0.005)},
                fade(kRoad, kHaze, haze * 0.6));
        // Marks painted at fixed places on the road, cut to this slice: the
        // slices follow you, and marks drawn on their own were covered by a
        // slice now and then, or crawled along with you in the distance.
        auto alongSlice = [&](double distance, double lateralM) {
            const double t = (distance - near) / (far - near);
            const QPointF ground = nearStation.ground + (farStation.ground - nearStation.ground) * t;
            const QPointF right = nearStation.right + (farStation.right - nearStation.right) * t;
            return toWorld(ground + right * lateralM, nearStation.height + (farStation.height - nearStation.height) * t + 0.015);
        };
        auto paintMark = [&](double from, double to, double left, double right, const QColor &colour) {
            from = std::max(near, from);
            to = std::min(far, to);
            if (to > from)
                addQuad(depth, 4, {alongSlice(from, left), alongSlice(from, right), alongSlice(to, right), alongSlice(to, left)},
                        colour);
        };
        // The start: a white line across the road, under the START banner.
        paintMark(-0.25, 0.25, -kRoadHalfWidthM, kRoadHalfWidthM, QColor(0xf2, 0xf2, 0xf2));
        // The finish: a chequered band across the road.
        if (!course.isLoop()) {
            constexpr int kSquares = 8;
            const double finish = course.totalDistanceM();
            for (int row = 0; row < 2; ++row)
                for (int square = 0; square < kSquares; ++square) {
                    const double left = -kRoadHalfWidthM + 2 * kRoadHalfWidthM * square / kSquares;
                    const double from = finish - 1.0 + row * 0.5;
                    paintMark(from, from + 0.5, left, left + 2 * kRoadHalfWidthM / kSquares,
                              (row + square) % 2 ? Qt::black : Qt::white);
                }
        }
        // Centre dashes, 6 m on, 6 m off.
        {
            constexpr double kDashM = 6.0;
            const auto firstDash = static_cast<qint64>(std::floor(near / (2 * kDashM)));
            const auto lastDash = static_cast<qint64>(std::floor(far / (2 * kDashM)));
            for (qint64 index = firstDash; index <= lastDash; ++index) {
                const double dash = static_cast<double>(index) * 2 * kDashM;
                const double from = std::max(near, dash);
                const double to = std::min(far, dash + kDashM);
                if (to <= from)
                    continue;
                addQuad(depth, 3, {alongSlice(from, -0.08), alongSlice(from, 0.08), alongSlice(to, 0.08), alongSlice(to, -0.08)},
                        fade(QColor(235, 235, 235), kRoad, haze));
            }
        }
        // Guard rails, stone walls and fences along the edge, where the real road has them.
        if (land && far - yourDistance < kBarrierRangeM) {
            const double lapPosition = course.isLoop() ? std::fmod(near, course.lapDistanceM()) : near;
            for (const int side : {-1, 1}) {
                const auto barrier = land->barrierAt(lapPosition, side > 0);
                if (barrier == RaceScenery::Surroundings::Barrier::None)
                    continue;
                using Barrier = RaceScenery::Surroundings::Barrier;
                const double heightM = barrier == Barrier::GuardRail ? 0.75 : barrier == Barrier::StoneWall ? 0.9 : 1.1;
                const double lowM = barrier == Barrier::GuardRail ? 0.35 : 0.0;
                const QColor colour = barrier == Barrier::GuardRail ? QColor(0xb8, 0xbd, 0xc2)
                    : barrier == Barrier::StoneWall ? QColor(0x9a, 0x90, 0x80)
                                                    : QColor(0x7a, 0x66, 0x50);
                const double lateral = side * (kRoadHalfWidthM + 0.7);
                addQuad(depth, 5, {world(near, lateral, lowM), world(far, lateral, lowM), world(far, lateral, heightM),
                                   world(near, lateral, heightM)},
                        fade(colour, kGroundHaze, hazeShare(depth)));
            }
        }
    }
    std::sort(quads.begin(), quads.end(), [](const Quad &a, const Quad &b) {
        return a.depth != b.depth ? a.depth > b.depth : a.layer < b.layer;
    });

    // Everything standing up (riders, posts, trees, banners, buildings) is
    // drawn far to near; what is beyond the road's end goes before the road.
    struct Sprite {
        double depth;
        std::function<void()> draw;
        std::optional<QPointF> anchor = std::nullopt;   // where it stands, to hide it behind a hill
        std::optional<QPointF> top = std::nullopt;      // its highest point: a tree sinks behind a hill
        // The same drawing onto any painter, and where on screen it lands:
        // far buildings are painted a few at a time on other cores.
        std::function<void(QPainter &)> drawOn = {};
        QRectF bounds = {};
        // On the graphics card it is laid in at one depth: a rider's wheel
        // reaches ahead of where it stands, a landmark's body goes back.
        double gpuForwardM = 2.0;
    };
    QVector<Sprite> sprites;
    // A tree only partly behind a hill is cut off at the hill's line rather
    // than hidden or shown whole: its foot sits right on that line on gentle
    // ground, and a yes or no there made trees blink.
    auto drawSprite = [&](const Sprite &sprite) {
        if (!sprite.anchor || !skyline.hides(*sprite.anchor, sprite.depth)) {
            sprite.draw();
            return;
        }
        // Skipped only once its top is well under the line; until then the
        // clip does the hiding, so nothing switches off from one frame to the next.
        constexpr double kSunkRows = 6.0;
        if (!sprite.top || skyline.hides(*sprite.top, sprite.depth, kSunkRows))
            return;
        painter.save();
        painter.setClipPath(skyline.openAt(sprite.depth), Qt::IntersectClip);
        sprite.draw();
        painter.restore();
    };
    // Where a rider (and its name tag) can land on screen.
    auto riderBounds = [](const QPointF &base, double pxPerM) {
        const double half = std::max(1.8 * pxPerM, 70.0);
        return QRectF(base.x() - half, base.y() - 2.4 * pxPerM - 30.0, 2.0 * half, 3.0 * pxPerM + 30.0);
    };
    // Where a solid rider's race number and name tag can land.
    auto tagBounds = [](const QPointF &base, double pxPerM) {
        const double half = std::max(0.6 * pxPerM, 70.0);
        return QRectF(base.x() - half, base.y() - 2.4 * pxPerM - 30.0, 2.0 * half, 2.0 * pxPerM + 30.0);
    };
    // The sprite pass for the graphics card: painted onto its layer, plainly
    // (the card's depth test does what the skyline clip does), and noted
    // with where it lands and how deep.
    auto gpuSprite = [&](const Sprite &sprite) {
        QRectF bounds = sprite.bounds;
        if (bounds.isEmpty() && sprite.anchor)
            bounds = QRectF(*sprite.anchor - QPointF(150.0, 300.0), QSizeF(300.0, 330.0));
        bounds = bounds.intersected(area).toAlignedRect();
        if (bounds.isEmpty())
            return;
        // Its own place on the atlas: where sprites overlap on screen, each
        // is laid in with only its own pixels, at its own depth.
        const std::optional<QPointF> at = m_gpuAtlas.place(bounds.size());
        if (!at) {
            m_gpuAtlas.full = true;
            return;
        }
        painter.save();
        painter.translate(*at - bounds.topLeft());
        painter.setClipRect(bounds);
        if (sprite.drawOn)
            sprite.drawOn(painter);
        else
            sprite.draw();
        painter.restore();
        m_gpuSpriteSink->append({bounds, sprite.depth - sprite.gpuForwardM, *at});
    };
    constexpr qsizetype kFarSliceMinimum = 48;
    auto paintFarSlices = [](QPainter &screen, auto from, auto to) {
#if QT_CONFIG(thread)
        const int slices = static_cast<int>(std::clamp<qsizetype>(QThread::idealThreadCount(), 1, 6));
#else
        const int slices = 1;
#endif
        if (slices < 2) {
            for (auto sprite = from; sprite != to; ++sprite)
                sprite->drawOn(screen);
            return;
        }
        const double ratio = screen.device()->devicePixelRatioF();
        struct Slice {
            QRectF area;
            QImage image;
        };
        std::vector<Slice> layers(static_cast<std::size_t>(slices));
        // Cut where each slice has about the same work: a building costs a
        // little whatever its size, and more the more screen it covers.
        std::vector<decltype(from)> cuts(static_cast<std::size_t>(slices) + 1, to);
        {
            auto cost = [](const auto &sprite) { return 1.0 + sprite.bounds.width() * sprite.bounds.height() / 1500.0; };
            double total = 0.0;
            for (auto sprite = from; sprite != to; ++sprite)
                total += cost(*sprite);
            double sofar = 0.0;
            int slice = 1;
            cuts.front() = from;
            for (auto sprite = from; sprite != to && slice < slices; ++sprite) {
                sofar += cost(*sprite);
                while (slice < slices && sofar >= total * slice / slices)
                    cuts[static_cast<std::size_t>(slice++)] = sprite + 1;
            }
        }
        auto first = [&](int slice) { return cuts[static_cast<std::size_t>(slice)]; };
        for (int slice = 1; slice < slices; ++slice) {
            QRectF bounds;
            for (auto sprite = first(slice); sprite != first(slice + 1); ++sprite)
                bounds = bounds.united(sprite->bounds);
            // Whole device pixels, so the image lands without resampling.
            const QRect pixels = QRectF(bounds.topLeft() * ratio, bounds.size() * ratio).adjusted(-2, -2, 2, 2).toAlignedRect();
            layers[static_cast<std::size_t>(slice)].area = QRectF(QPointF(pixels.topLeft()) / ratio, QSizeF(pixels.size()) / ratio);
        }
#if QT_CONFIG(thread)
        QSemaphore done;
        for (int slice = 1; slice < slices; ++slice) {
            QThreadPool::globalInstance()->start([&, slice]() {
                Slice &layer = layers[static_cast<std::size_t>(slice)];
                const QSize size = (layer.area.size() * ratio).toSize();
                if (!size.isEmpty() && size.width() < 16384 && size.height() < 16384) {
                    layer.image = QImage(size, QImage::Format_ARGB32_Premultiplied);
                    layer.image.setDevicePixelRatio(ratio);
                    layer.image.fill(Qt::transparent);
                    QPainter painter(&layer.image);
                    painter.setRenderHint(QPainter::Antialiasing);
                    painter.translate(-layer.area.topLeft());
                    for (auto sprite = first(slice); sprite != first(slice + 1); ++sprite)
                        sprite->drawOn(painter);
                }
                done.release();
            });
        }
        for (auto sprite = first(0); sprite != first(1); ++sprite)
            sprite->drawOn(screen);
        done.acquire(slices - 1);
#endif
        for (int slice = 1; slice < slices; ++slice) {
            const Slice &layer = layers[static_cast<std::size_t>(slice)];
            if (!layer.image.isNull())
                screen.drawImage(layer.area.topLeft(), layer.image);
            else
                for (auto sprite = first(slice); sprite != first(slice + 1); ++sprite)
                    sprite->drawOn(screen);
        }
    };
    const QPointF mapFacing(std::cos(m_cameraYaw), std::sin(m_cameraYaw));
    auto inView = [&](const QPointF &mapMetres, double sizeM) {
        const QPointF offset = mapMetres - eyeMap;
        const double ahead = QPointF::dotProduct(offset, mapFacing);
        const double across = std::abs(offset.x() * mapFacing.y() - offset.y() * mapFacing.x());
        return ahead > -sizeM && across < ahead * 1.45 + sizeM;
    };
    if (land) {
        const QVector<RaceScenery::Surroundings::Building> &buildings = land->buildings();
        for (const RaceScenery::Surroundings::Building &building : buildings) {
            if (groundOnGpu)
                break;
            const QPointF offset = building.centre - eyeMap;
            const double distance = std::hypot(offset.x(), offset.y());
            if (distance > kBuildingRangeM)
                continue;
            // A long block stays in view while its far end is already behind you.
            double reachM = 0.0;
            for (const QPointF &corner : building.footprint)
                reachM = std::max(reachM, std::hypot(corner.x() - building.centre.x(), corner.y() - building.centre.y()));
            if (!inView(building.centre, std::max(80.0, reachM + 20.0)))
                continue;
            const double baseRise = groundRise(building.centre, building.baseM);
            QVector<QVector3D> bottom;
            QVector<QVector3D> top;
            for (const QPointF &corner : building.footprint) {
                bottom.append(toWorld(corner, baseRise - 1.0));
                top.append(toWorld(corner, baseRise + building.heightM));
            }
            // Its middle can already be behind you while its front is still beside you.
            const auto centre = lens.project(toWorld(building.centre, baseRise));
            BuildingLook look;
            look.wall = QColor::fromRgb(building.wallRgb);
            look.roof = QColor::fromRgb(building.roofRgb);
            look.heightM = building.heightM;
            look.haze = hazeShare(distance);
            look.hiddenWalls = building.hiddenWalls;
            look.shopfronts = building.shopfronts;
            look.style = houseStyle;
            if (building.pitched) {
                // A roof about a third as high as the building is wide.
                double area = 0.0;
                for (qsizetype index = 0; index < building.footprint.size(); ++index) {
                    const QPointF &p = building.footprint.at(index);
                    const QPointF &q = building.footprint.at((index + 1) % building.footprint.size());
                    area += p.x() * q.y() - q.x() * p.y();
                }
                const double roofM = std::clamp(0.3 * std::sqrt(std::abs(area) / 2.0), 1.5, 7.0);
                look.apex = toWorld(building.centre, baseRise + building.heightM + roofM);
            }
            const QVector<QPointF> &footprint = building.footprint;
            // The ground in front can hide the lower floors (a street dipping
            // ahead, a crest): clip to what can be seen past it.
            QRectF box;
            double nearestM = distance;
            bool everyCornerSeen = true;
            for (qsizetype index = 0; index < footprint.size(); ++index) {
                const QPointF cornerOffset = footprint.at(index) - eyeMap;
                nearestM = std::min(nearestM, std::hypot(cornerOffset.x(), cornerOffset.y()));
                for (const QVector3D &corner : {bottom.at(index), top.at(index)}) {
                    const auto onScreen = lens.project(corner);
                    everyCornerSeen = everyCornerSeen && onScreen.has_value();
                    if (onScreen)
                        box = box.isNull() ? QRectF(onScreen->first, QSizeF(0.01, 0.01))
                                           : box.united(QRectF(onScreen->first, QSizeF(0.01, 0.01)));
                }
            }
            std::optional<QRegion> openPart;
            if (everyCornerSeen) {
                openPart = skyline.coverOver(box, nearestM);
                if (openPart && openPart->isEmpty())
                    continue;
            }
            auto paintOn = [&lens, bottom, top, &footprint, eyeMap, eye, look, openPart](QPainter &target, const BuildingPart &part) {
                if (openPart) {
                    target.save();
                    target.setClipRegion(*openPart, Qt::IntersectClip);
                }
                drawBuilding(target, lens, bottom, top, footprint, eyeMap, eye, look, part);
                if (openPart)
                    target.restore();
            };
            auto paint = [&painter, paintOn](const BuildingPart &part) { paintOn(painter, part); };
            constexpr double kPieceByPieceM = 350.0;
            if (nearestM > kPieceByPieceM) {
                if (!centre)
                    continue;
                Sprite whole{centre->second, [paint]() { paint({}); }};
                // Its bounds take in the peak of a pitched roof, above the walls.
                const auto apex = look.apex ? lens.project(*look.apex) : std::nullopt;
                if (everyCornerSeen && (!look.apex || apex)) {
                    whole.drawOn = [paintOn](QPainter &target) { paintOn(target, {}); };
                    whole.bounds = apex ? box.united(QRectF(apex->first, QSizeF(0.01, 0.01))) : box;
                }
                sprites.append(whole);
                continue;
            }
            // Near: each facing wall in stretches of about 10 m, sorted by
            // their own middles. The roof sits above the walls on screen, so
            // it goes by the middle of the building, after its walls behind that.
            constexpr double kStretchM = 10.0;
            double nearestPiece = std::numeric_limits<double>::max();
            for (qsizetype index = 0; index < footprint.size(); ++index) {
                const qsizetype next = (index + 1) % footprint.size();
                const QPointF edge = footprint.at(next) - footprint.at(index);
                const QPointF middle = (footprint.at(index) + footprint.at(next)) / 2.0;
                if (QPointF::dotProduct(QPointF(edge.y(), -edge.x()), eyeMap - middle) <= 0.0
                    || building.hiddenWalls.value(index, false))
                    continue;
                const int stretches = std::max(1, static_cast<int>(std::ceil(std::hypot(edge.x(), edge.y()) / kStretchM)));
                for (int stretch = 0; stretch < stretches; ++stretch) {
                    BuildingPart piece;
                    piece.wall = static_cast<int>(index);
                    piece.fromU = static_cast<double>(stretch) / stretches;
                    piece.toU = static_cast<double>(stretch + 1) / stretches;
                    piece.roof = false;
                    const QPointF at = footprint.at(index) + edge * ((stretch + 0.5) / stretches);
                    const double depth = std::max(kNearM, lens.depthOf(toWorld(at, baseRise + building.heightM / 2.0)));
                    nearestPiece = std::min(nearestPiece, depth);
                    sprites.append({depth, [paint, piece]() { paint(piece); }});
                }
            }
            BuildingPart roof;
            roof.walls = false;
            const double roofDepth = centre ? std::max(centre->second, nearestPiece) : nearestPiece;
            if (roofDepth < std::numeric_limits<double>::max())
                sprites.append({roofDepth - 0.01, [paint, roof]() { paint(roof); }});
        }
        const QVector<RaceScenery::Surroundings::Landmark> &landmarks = land->landmarks();
        if (m_gpuSpriteSink)
            gpuLandmarks();   // also where each sign's road runs
        for (qsizetype markIndex = 0; markIndex < landmarks.size(); ++markIndex) {
            const RaceScenery::Surroundings::Landmark &landmark = landmarks.at(markIndex);
            const QPointF offset = landmark.position - eyeMap;
            const double distance = std::hypot(offset.x(), offset.y());
            const bool sign = landmark.kind == QLatin1String("hairpin") || landmark.kind == QLatin1String("placesign");
            if ((sign && distance > kHairpinSignRangeM) || !inView(landmark.position, 200.0))
                continue;
            if (groundOnGpu) {
                // The graphics card has the landmarks as solid shapes; a sign
                // is posts and a panel facing the riders coming up the road.
                if (!sign || !m_gpuSpriteSink || markIndex >= m_landmarkRoadAhead.size())
                    continue;
                const QPointF ahead = m_landmarkRoadAhead.at(markIndex);
                // On the road's edge, on its side, at the road's height: where
                // it is mapped can be metres off, up a slope.
                const double roadAt = m_landmarkRoadAt.at(markIndex);
                const QPointF roadPoint = project(roadAt);
                const QPointF roadRight(ahead.y(), -ahead.x());
                const double side = QPointF::dotProduct(landmark.position - roadPoint, roadRight) < 0.0 ? -1.0 : 1.0;
                const QPointF roadside = roadPoint + roadRight * (side * (kRoadHalfWidthM + 1.0));
                const QPointF offsetFromEye = roadside - eyeMap;
                const double roadsideRise = (course.elevationAt(roadAt) - originElevation) * kElevationScale
                    - QPointF::dotProduct(offsetFromEye, offsetFromEye) / (2.0 * kEarthRadiusM);
                const QVector3D foot = toWorld(roadside, roadsideRise);
                const QVector3D across(static_cast<float>(ahead.y()), 0.0f, static_cast<float>(ahead.x()));
                const QVector3D upward(0, 1, 0);
                const bool hairpin = landmark.kind == QLatin1String("hairpin");
                double widthM = 1.7;
                double heightM = 1.25;
                double postTopM = 1.4;
                QString key;
                std::function<void(QPainter &, const QRectF &)> face;
                if (hairpin) {
                    key = QStringLiteral("hairpin|%1|%2").arg(landmark.number).arg(landmark.elevationM);
                    face = [number = landmark.number, elevation = landmark.elevationM, signFont = font()](QPainter &face, const QRectF &box) {
                        const QColor blue(0x1f, 0x4e, 0x9c);
                        const double border = box.height() * 0.056;
                        face.setPen(QPen(blue, border));
                        face.setBrush(Qt::white);
                        face.drawRoundedRect(box.adjusted(border / 2, border / 2, -border / 2, -border / 2), box.height() * 0.064,
                                             box.height() * 0.064);
                        const double inset = box.width() * 0.1;
                        const double width = box.width() - 2 * inset;
                        drawFittedText(face, QRectF(box.left() + inset, box.top() + box.height() * 0.08, width, box.height() * 0.13),
                                       QStringLiteral("VIRAGE"), signFont, true, blue);
                        drawFittedText(face, QRectF(box.left() + inset, box.top() + box.height() * 0.29, width, box.height() * 0.38),
                                       QString::number(number), signFont, true, blue);
                        drawFittedText(face, QRectF(box.left() + inset, box.top() + box.height() * 0.77, width, box.height() * 0.12),
                                       QStringLiteral("%1 m").arg(elevation), signFont, false, blue);
                    };
                } else {
                    QFont nameFont = font();
                    nameFont.setBold(true);
                    nameFont.setPixelSize(100);
                    const QString upper = landmark.text.toUpper();
                    const QRectF ink = QFontMetricsF(nameFont).tightBoundingRect(upper);
                    heightM = 0.75;
                    postTopM = 1.3;
                    const double textM = ink.height() > 0 ? ink.width() / ink.height() * heightM * 0.45 : 0.0;
                    widthM = std::max(1.6, textM + heightM * 0.8);
                    key = QStringLiteral("place|") + upper;
                    face = [upper, textShare = textM / widthM, signFont = font()](QPainter &face, const QRectF &box) {
                        const double border = box.height() * 0.093;
                        face.setPen(QPen(QColor(0xc8, 0x1e, 0x1e), border));
                        face.setBrush(Qt::white);
                        face.drawRoundedRect(box.adjusted(border / 2, border / 2, -border / 2, -border / 2), box.height() * 0.08,
                                             box.height() * 0.08);
                        const QSizeF words(box.width() * textShare, box.height() * 0.45);
                        drawFittedText(face, QRectF(box.center() - QPointF(words.width() / 2, words.height() / 2), words), upper,
                                       signFont, true, Qt::black);
                    };
                }
                RiderMesh posts(m_gpuRiders, 1.0);
                const QColor steel(0x9a, 0x9a, 0x9a);
                const std::array<double, 2> postsAt = hairpin ? std::array<double, 2>{0.0, 0.0} : std::array<double, 2>{-0.35, 0.35};
                for (qsizetype postIndex = 0; postIndex < (hairpin ? 1 : 2); ++postIndex) {
                    const QVector3D post = foot + across * static_cast<float>(postsAt.at(static_cast<std::size_t>(postIndex)) * widthM);
                    posts.tube(post, post + upward * static_cast<float>(postTopM + heightM * 0.5), 0.04, 0.04, steel, 6);
                }
                const QVector3D halfAcross = across * static_cast<float>(widthM / 2.0);
                const QVector3D low = foot + upward * static_cast<float>(postTopM);
                const QVector3D high = low + upward * static_cast<float>(heightM);
                // In front of the posts, by a few centimetres.
                const QVector3D proud = QVector3D(static_cast<float>(-ahead.x()), 0.0f, static_cast<float>(ahead.y())) * 0.06f;
                m_gpuPanels.append({{low - halfAcross + proud, low + halfAcross + proud, high + halfAcross + proud,
                                     high - halfAcross + proud},
                                    key, QSizeF(widthM, heightM), face});
                continue;
            }
            const auto foot = lens.project(toWorld(landmark.position, groundRise(landmark.position, landmark.baseM)));
            if (!foot)
                continue;
            const double pxPerM = lens.pixels(1.0, foot->second);
            if (pxPerM * std::max(landmark.heightM, 10.0) < 2.0)
                continue;
            const double haze = hazeShare(distance);
            const QPointF base = foot->first;
            const RaceScenery::Surroundings::Landmark &mark = landmark;
            // Tall things far off are cut by the hills in front of them.
            const QPainterPath open = sign ? QPainterPath() : skyline.openAt(distance);
            auto drawMark = [base, pxPerM, haze, &mark, open, sign, signFont = font()](QPainter &painter) {
                painter.save();
                if (!sign && !open.isEmpty())
                    painter.setClipPath(open, Qt::IntersectClip);
                if (mark.kind == QLatin1String("hairpin"))
                    drawHairpinSign(painter, base, pxPerM, mark.number, mark.elevationM, signFont);
                else if (mark.kind == QLatin1String("placesign"))
                    drawPlaceSign(painter, base, pxPerM, mark.text, signFont);
                else if (mark.kind == QLatin1String("eiffel"))
                    drawEiffel(painter, base, pxPerM, mark.heightM, haze);
                else if (mark.kind == QLatin1String("mast"))
                    drawMast(painter, base, pxPerM, mark.heightM, haze);
                else if (mark.kind == QLatin1String("steeple"))
                    drawSteeple(painter, base, pxPerM, mark.heightM, haze);
                else if (mark.kind == QLatin1String("fountain"))
                    drawFountain(painter, base, pxPerM, haze);
                else if (mark.kind == QLatin1String("bowbridge"))
                    drawBowBridge(painter, base, pxPerM, haze);
                else if (mark.kind == QLatin1String("castle"))
                    drawCastle(painter, base, pxPerM, mark.heightM, haze);
                else if (mark.kind == QLatin1String("cross"))
                    drawCross(painter, base, pxPerM, mark.heightM, haze);
                else if (mark.kind == QLatin1String("windmill"))
                    drawWindmill(painter, base, pxPerM, haze);
                else if (mark.kind == QLatin1String("lattice"))
                    drawLatticeTower(painter, base, pxPerM, mark.heightM, haze);
                else if (mark.kind == QLatin1String("chapel"))
                    drawSnowChapel(painter, base, pxPerM, haze);
                else if (mark.kind == QLatin1String("chalet"))
                    drawChalet(painter, base, pxPerM, haze);
                else if (mark.kind == QLatin1String("dome"))
                    drawOratory(painter, base, pxPerM, haze);
                painter.restore();
            };
            Sprite sprite{foot->second, [&painter, drawMark]() { drawMark(painter); }, sign ? std::optional<QPointF>(base) : std::nullopt};
            if (!sign) {
                // Generous bounds: the widest landmark (the Oratory) is about its own height across.
                const double halfM = std::max(50.0, 0.6 * landmark.heightM);
                const double tallM = 1.15 * std::max(landmark.heightM, 20.0);
                sprite.drawOn = drawMark;
                sprite.gpuForwardM = -std::clamp(0.25 * landmark.heightM, 4.0, 20.0);
                sprite.bounds = QRectF(QPointF(base.x() - halfM * pxPerM, base.y() - tallM * pxPerM),
                                       QPointF(base.x() + halfM * pxPerM, base.y() + (kLandmarkFootingM + 1.0) * pxPerM));
            } else {
                sprite.bounds = QRectF(base.x() - 3.5 * pxPerM, base.y() - 5.0 * pxPerM, 7.0 * pxPerM, 5.5 * pxPerM);
            }
            sprites.append(sprite);
        }
        for (const RaceScenery::Surroundings::Lamp &lamp : land->lamps()) {
            if (groundOnGpu)
                break;
            const QPointF offset = lamp.position - eyeMap;
            const double distance = std::hypot(offset.x(), offset.y());
            if (distance > kLampRangeM || !inView(lamp.position, 10.0))
                continue;
            const auto foot = lens.project(toWorld(lamp.position, groundRise(lamp.position, lamp.baseM)));
            if (!foot)
                continue;
            const double pxPerM = lens.pixels(1.0, foot->second);
            const double haze = hazeShare(distance);
            const QPointF base = foot->first;
            sprites.append({foot->second, [&painter, base, pxPerM, haze]() { drawLamp(painter, base, pxPerM, haze); }, base});
        }
        std::sort(sprites.begin(), sprites.end(), [](const Sprite &a, const Sprite &b) { return a.depth > b.depth; });
        const auto firstNear = std::find_if(sprites.cbegin(), sprites.cend(),
                                            [](const Sprite &sprite) { return sprite.depth <= kViewDistanceM; });
        painter.setRenderHint(QPainter::Antialiasing);
        // Nearest first: each has its own place on the atlas, and if it runs
        // out, what is left out is the farthest.
        for (auto sprite = std::make_reverse_iterator(firstNear); sprite != sprites.crend() && groundOnGpu; ++sprite)
            if (m_gpuSpriteSink)
                gpuSprite(*sprite);
        for (auto sprite = sprites.cbegin(); sprite != firstNear && !groundOnGpu;) {
            // A long run of far buildings is cut into slices, far to near:
            // the first is painted here while the others are painted on
            // other cores into small images of their own, laid down after
            // it in order, so what covers what is the same.
            auto runEnd = sprite;
            while (runEnd != firstNear && runEnd->drawOn)
                ++runEnd;
            if (runEnd - sprite < kFarSliceMinimum || !painter.worldTransform().isIdentity()) {
                drawSprite(*sprite);
                ++sprite;
                continue;
            }
            paintFarSlices(painter, sprite, runEnd);
            sprite = runEnd;
        }
        sprites.erase(sprites.cbegin(), firstNear);
    }
    for (const Quad &quad : std::as_const(quads)) {
        if (groundOnGpu)
            break;
        // Grass lies on grass and is drawn plain, which is much cheaper. The
        // rest is outlined in its own colour: anti-aliased pieces side by side
        // otherwise leave a hairline between them.
        const bool grassStrip = quad.layer == 0;
        painter.setRenderHint(QPainter::Antialiasing, !grassStrip);
        painter.setPen(grassStrip ? QPen(Qt::NoPen) : QPen(quad.colour, 1.0));
        painter.setBrush(quad.colour);
        painter.drawPolygon(quad.shape);
    }
    painter.setRenderHint(QPainter::Antialiasing);

    const double sceneryEnd = std::min(yourDistance + kSceneryRangeM, lastDistance);
    const double lapLength = course.lapDistanceM();
    // A race distance's map point, moved back onto the first lap for the road check.
    auto onFirstLap = [&](double distance, const QPointF &mapMetres) {
        return mapMetres - project(distance) + project(std::fmod(distance, lapLength));
    };

    // Marker posts every 10 m on both verges: the nearest ones rush past and
    // give the speed away.
    const auto firstPost = static_cast<qint64>(std::ceil((yourDistance - kCameraBackM) / kPostSpacingM));
    const auto lastPost = static_cast<qint64>(sceneryEnd / kPostSpacingM);
    for (qint64 post = firstPost; post <= lastPost && !groundOnGpu; ++post)
        for (const int side : {-1, 1}) {
            const double distance = static_cast<double>(post) * kPostSpacingM;
            const double lateral = side * (kRoadHalfWidthM + 0.6);
            const auto postSlot = static_cast<qint64>(std::lround(std::fmod(distance, lapLength) / kPostSpacingM));
            if (!offRoad(-(postSlot * 2 + (side > 0 ? 1 : 0)) - 1, onFirstLap(distance, mapPoint(distance, lateral)),
                         kPostClearanceM))
                continue;
            const auto foot = lens.project(world(distance, lateral));
            if (!foot)
                continue;
            const double pxPerM = lens.pixels(1.0, foot->second);
            const double haze = (distance - yourDistance) / kSceneryRangeM;
            const QPointF base = foot->first;
            sprites.append({foot->second, [&painter, base, pxPerM, haze]() {
                const double width = std::max(1.0, 0.1 * pxPerM);
                const QRectF post(base.x() - width / 2, base.y() - pxPerM, width, pxPerM);
                painter.setPen(Qt::NoPen);
                painter.setBrush(fade(Qt::white, kHaze, haze));
                painter.drawRect(post);
                painter.setBrush(fade(kSprint, kHaze, haze));
                painter.drawRect(QRectF(post.left(), post.top(), post.width(), post.height() * 0.2));
            }, base});
        }

    // Trees off the verges, scattered the same way every lap and never on any
    // stretch of road: as many as the real ground there has (a forest is
    // thick with them, bare rock has none), else a few everywhere.
    if (treePictures() && land && !groundOnGpu) {
        const QVector<RaceScenery::Surroundings::MappedTree> &mapped = land->mappedTrees();
        for (qsizetype index = 0; index < mapped.size(); ++index) {
            const RaceScenery::Surroundings::MappedTree &tree = mapped.at(index);
            const QPointF offset = tree.position - eyeMap;
            if (std::hypot(offset.x(), offset.y()) > kSceneryRangeM || !inView(tree.position, 20.0))
                continue;
            if (land->nearBuilding(tree.position, 1.5))
                continue;
            const auto foot = lens.project(toWorld(tree.position, groundRise(tree.position, tree.baseM)));
            if (!foot)
                continue;
            const TreePicture picture = tree.plane
                ? TreePicture::Plane
                : localTree(houseStyle, tree.conifer, true, tree.baseM, scatter(index, 24), scatter(index, 23));
            const double heightM = tree.heightM > 0.0 ? tree.heightM : (9.0 + scatter(index, 21) * 8.0) * treeHeightShare(picture);
            const QPointF base = foot->first;
            const double pxPerM = lens.pixels(1.0, foot->second);
            const double haze = hazeShare(std::hypot(offset.x(), offset.y()));
            sprites.append({foot->second, [&painter, base, pxPerM, heightM, picture, haze]() {
                drawTreePicture(painter, base, heightM * pxPerM, picture, haze, kGroundHaze);
            }, base, base - QPointF(0.0, heightM * pxPerM)});
        }
    }
    const auto firstSlot = static_cast<qint64>(std::floor((yourDistance - kCameraBackM - 20.0) / kTreeSlotM));
    const auto lastSlot = static_cast<qint64>(sceneryEnd / kTreeSlotM);
    for (qint64 slot = firstSlot; slot <= lastSlot && !groundOnGpu; ++slot)
        for (const int side : {-1, 1}) {
            const double slotDistance = static_cast<double>(slot) * kTreeSlotM;
            // Before the start of a course that is not a loop, slots get their own keys.
            const double lapSlot = slotDistance < 0.0 && !course.isLoop()
                ? 1.0e7 - slotDistance
                : std::fmod(std::fmod(slotDistance, lapLength) + lapLength, lapLength);
            const qint64 slotKey = static_cast<qint64>(lapSlot / kTreeSlotM) * 2 + (side > 0 ? 1 : 0);
            TreeKind kind;
            if (land) {
                const QPointF beside = mapPoint(slotDistance, side * (kRoadHalfWidthM + 10.0));
                kind = treesFor(land->coverAt(beside), land->heightAt(beside));
            }
            for (int copy = 0; copy < kind.copies; ++copy) {
                const qint64 key = slotKey * 4 + copy;
                if (scatter(key, 1) > kind.chance)
                    continue;
                const double distance = slotDistance + scatter(key, 2) * kTreeSlotM;
                const double lateral = side * (kRoadHalfWidthM + 3.0 + scatter(key, 3) * kind.reachM);
                const QPointF treeMap = mapPoint(distance, lateral);
                if (!offRoad(key, onFirstLap(distance, treeMap), kTreeClearanceM))
                    continue;
                if (land && std::abs(lateral) > kRealVergeWidthM && treesFor(land->coverAt(treeMap), 0.0).copies == 0)
                    continue;
                constexpr double kCrownClearM = 3.5;
                if (land && land->nearBuilding(treeMap, kCrownClearM))
                    continue;
                // Where the city has mapped its trees, the real ones stand there instead.
                constexpr double kMappedTreeReachM = 25.0;
                if (treePictures() && land && land->nearMappedTree(treeMap, kMappedTreeReachM))
                    continue;
                const bool conifer = scatter(key, 6) < kind.coniferShare;
                const TreePicture picture = localTree(houseStyle, conifer, land && land->coverAt(treeMap) == Cover::Town,
                                                      land ? land->heightAt(treeMap) : 0.0, scatter(key, 7), scatter(key, 5));
                const double heightM = (kind.minHeightM + scatter(key, 4) * kind.extraHeightM) * treeHeightShare(picture);
                // On the verge the tree stands at the road's height, beyond it on the real ground.
                const QVector3D footWorld = land && std::abs(lateral) > kRealVergeWidthM
                    ? toWorld(treeMap, groundRise(treeMap, land->heightAt(treeMap)))
                    : world(distance, lateral);
                const auto foot = lens.project(footWorld);
                if (!foot || foot->second > kSceneryRangeM)
                    continue;
                const double pxPerM = lens.pixels(1.0, foot->second);
                const double haze = land ? hazeShare(std::max(0.0, distance - yourDistance))
                                         : std::max(0.0, distance - yourDistance) / kSceneryRangeM;
                const QColor hazeColour = land ? kGroundHaze : kHaze;
                const QColor leaves = conifer ? (scatter(key, 5) > 0.5 ? QColor(0x23, 0x4f, 0x2e) : QColor(0x2d, 0x5c, 0x35))
                                              : (scatter(key, 5) > 0.5 ? QColor(0x2f, 0x6b, 0x34) : QColor(0x3d, 0x7d, 0x2e));
                const QPointF base = foot->first;
                if (treePictures()) {
                        sprites.append({foot->second, [&painter, base, pxPerM, haze, heightM, picture, hazeColour]() {
                            drawTreePicture(painter, base, heightM * pxPerM, picture, haze, hazeColour);
                        }, base, base - QPointF(0.0, heightM * pxPerM)});
                        continue;
                    }
                sprites.append({foot->second, [&painter, base, pxPerM, haze, heightM, leaves, conifer, hazeColour]() {
                    const double trunkWidth = std::max(1.0, (conifer ? 0.25 : 0.35) * pxPerM);
                    const double trunkHeight = (conifer ? 0.15 : 0.4) * heightM * pxPerM;
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(fade(kTrunk, hazeColour, haze));
                    painter.drawRect(QRectF(base.x() - trunkWidth / 2, base.y() - trunkHeight, trunkWidth, trunkHeight));
                    painter.setBrush(fade(leaves, hazeColour, haze * 0.8));
                    if (conifer) {
                        // Three tiers, narrowing to the tip.
                        const double width = 0.2 * heightM * pxPerM;
                        for (int tier = 0; tier < 3; ++tier) {
                            const double low = base.y() - (0.12 + tier * 0.27) * heightM * pxPerM;
                            const double high = low - 0.48 * heightM * pxPerM;
                            const double half = width * (1.0 - tier * 0.25);
                            painter.drawPolygon(QPolygonF({QPointF(base.x() - half, low), QPointF(base.x() + half, low),
                                                           QPointF(base.x(), high)}));
                        }
                    } else {
                        painter.drawEllipse(QPointF(base.x(), base.y() - 0.66 * heightM * pxPerM),
                                            0.32 * heightM * pxPerM, 0.42 * heightM * pxPerM);
                    }
                }, base, base - QPointF(0.0, heightM * pxPerM)});
            }
        }

    // Banners over the road: start, laps and finish, the last kilometre, and
    // the foot and top of each climb.
    struct Banner {
        double distance;
        QString text;
        QColor colour;
    };
    QVector<Banner> banners;
    const double finishLine = course.totalDistanceM();
    const QColor kCountdown(0x2f, 0x6f, 0xd6);
    banners.append({0.0, tr("START"), QColor(0x2e, 0x7d, 0x4f)});
    for (int lap = 1; course.isLoop() && lap < course.laps(); ++lap)
        banners.append({lap * lapLength, tr("LAP %1/%2").arg(lap + 1).arg(course.laps()), QColor(0x33, 0x36, 0x3d)});
    banners.append({finishLine, tr("FINISH"), QColor(0x22, 0x22, 0x22)});
    banners.append({finishLine - 1000.0, tr("1 KM"), kCountdown});
    banners.append({finishLine - 500.0, tr("500 M"), kCountdown});
    banners.append({finishLine - 200.0, tr("200 M"), kCountdown});
    for (const RaceCourse::NamedClimb &climb : course.climbs()) {
        const bool named = !climb.key.startsWith(QLatin1String("at-"));
        const QString what = named ? climb.name.toUpper() : tr("CLIMB");
        banners.append({climb.startM, tr("%1 %2 km · %3 %").arg(what).arg(climb.lengthM / 1000.0, 0, 'f', 1)
                                          .arg(climb.grade * 100.0, 0, 'f', 1), kSprint});
        banners.append({climb.endM(), tr("TOP"), kSprint});
    }
    for (const Banner &banner : std::as_const(banners)) {
        if (banner.distance < yourDistance - kCameraBackM || banner.distance > yourDistance + kViewDistanceM
            || banner.distance > finishLine)
            continue;
        const double postLateral = kRoadHalfWidthM + 0.4;
        if (groundOnGpu) {
            // Posts and a cloth across the road, on the graphics card.
            if (!m_gpuSpriteSink)
                continue;
            RiderMesh posts(m_gpuRiders, 1.0);
            for (const double side : {-1.0, 1.0})
                posts.tube(world(banner.distance, side * postLateral), world(banner.distance, side * postLateral, 5.3), 0.09,
                           0.09, QColor(0xdd, 0xdd, 0xdd), 8);
            const QString key = QStringLiteral("banner|%1|%2").arg(banner.text, banner.colour.name());
            m_gpuPanels.append({{world(banner.distance, -postLateral, 4.0), world(banner.distance, postLateral, 4.0),
                                 world(banner.distance, postLateral, 5.2), world(banner.distance, -postLateral, 5.2)},
                                key, QSizeF(2.0 * postLateral, 1.2),
                                [banner, bannerFont = font()](QPainter &face, const QRectF &box) {
                                    face.fillRect(box, banner.colour);
                                    const QSizeF words(box.width() * 0.92, box.height() * 0.62);
                                    drawFittedText(face, QRectF(box.center() - QPointF(words.width() / 2, words.height() / 2), words),
                                                   banner.text, bannerFont, true, Qt::white);
                                }});
            continue;
        }
        const auto leftFoot = lens.project(world(banner.distance, -postLateral));
        const auto rightFoot = lens.project(world(banner.distance, postLateral));
        const auto leftTop = lens.project(world(banner.distance, -postLateral, 5.2));
        const auto rightTop = lens.project(world(banner.distance, postLateral, 5.2));
        const auto leftLow = lens.project(world(banner.distance, -postLateral, 4.0));
        const auto rightLow = lens.project(world(banner.distance, postLateral, 4.0));
        if (!leftFoot || !rightFoot || !leftTop || !rightTop || !leftLow || !rightLow)
            continue;
        const double depth = (leftFoot->second + rightFoot->second) / 2.0;
        const double pxPerM = lens.pixels(1.0, depth);
        const double haze = std::max(0.0, banner.distance - yourDistance) / kViewDistanceM;
        const QPolygonF cloth({leftLow->first, rightLow->first, rightTop->first, leftTop->first});
        const QLineF leftPost(leftFoot->first, leftTop->first);
        const QLineF rightPost(rightFoot->first, rightTop->first);
        sprites.append({depth, [this, &painter, cloth, leftPost, rightPost, pxPerM, haze, banner]() {
            painter.setPen(QPen(fade(QColor(0xdd, 0xdd, 0xdd), kHaze, haze), std::max(1.5, 0.15 * pxPerM)));
            painter.drawLine(leftPost);
            painter.drawLine(rightPost);
            painter.setPen(Qt::NoPen);
            painter.setBrush(fade(banner.colour, kHaze, haze * 0.7));
            painter.drawPolygon(cloth);
            const QRectF box = cloth.boundingRect();
            const QSizeF words(box.width() * 0.92, box.height() * 0.62);
            drawFittedText(painter, QRectF(box.center() - QPointF(words.width() / 2, words.height() / 2), words),
                           banner.text, font(), true, fade(Qt::white, kHaze, haze));
        }, (leftFoot->first + rightFoot->first) / 2.0, std::nullopt, {},
                        cloth.boundingRect().united(QRectF(leftPost.p1(), leftPost.p2()).normalized())
                            .united(QRectF(rightPost.p1(), rightPost.p2()).normalized()).adjusted(-4, -4, 4, 4)});
    }

    // Riders where the race puts them across the road (it keeps them from riding
    // through each other); lanes are only for the climb ghost.
    const int riderCount = static_cast<int>(riders.size());
    auto lateralOf = [](double lane) { return (lane - (kLanes - 1) / 2.0) * kLaneSpacingM; };
    const double laneStep = laneStepSec();
    const int wheel = you.draftingBehind;

    QVector<int> positionOf(riderCount);
    for (int place = 0; place < m_displayOrder.size(); ++place)
        positionOf[m_displayOrder.at(place)] = place + 1;

    // Your legs turn at your real cadence (and stop when you do); without a
    // cadence sensor (and for the bots) the cranks turn with the distance ridden.
    const double pedalStepSec = m_pedalRaceSec < 0.0 ? 0.0 : std::clamp(raceSec - m_pedalRaceSec, 0.0, 1.0);
    m_pedalRaceSec = raceSec;
    if (m_cadenceRpm > 0)
        m_yourPedalPhase = std::fmod(m_yourPedalPhase - m_cadenceRpm / 60.0 * 2.0 * M_PI * pedalStepSec, 2.0 * M_PI);
    if (m_pedalPhases.size() != riders.size())
        m_pedalPhases = QVector<double>(riders.size(), 0.0);
    if (m_shownLateralM.size() != riders.size()) {
        m_shownLateralM.resize(riders.size());
        for (qsizetype index = 0; index < riders.size(); ++index)
            m_shownLateralM[index] = riders.at(index).lateralM;
    }
    constexpr double kLateralEaseSec = 0.25;
    const double lateralShare = 1.0 - std::exp(-pedalStepSec / kLateralEaseSec);
    for (qsizetype index = 0; index < riders.size(); ++index)
        m_shownLateralM[index] += (riders.at(index).lateralM - m_shownLateralM.at(index)) * lateralShare;

    // Riders follow the road's line averaged over 16 m: the course is straight
    // pieces every ~20 m, and a sharper sample would swing them at each joint.
    auto smoothHeading = [&](double distance) {
        const QPointF direction = project(std::min(distance + 8.0, lastDistance)) - project(std::max(firstDistance, distance - 8.0));
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : heading(distance);
    };
    const bool flashOn = (QDateTime::currentMSecsSinceEpoch() / 250) % 2 == 0;
    // You stand up to climb below 65 rpm (and sit again above 70); bots stand
    // now and then on the steep bits, a few seconds at a time.
    const double cadenceAgeSec = m_cadenceReadMs > 0 ? (QDateTime::currentMSecsSinceEpoch() - m_cadenceReadMs) / 1000.0
                                                     : 0.0;
    m_youStanding = RacePose::youStanding(m_youStanding, m_cadenceRpm, cadenceAgeSec, you.powerW > 0.0,
                                          you.finishTimeSec.has_value());
    auto climbingOutOfTheSaddle = [&](int index) {
        if (riders.at(index).isYou)
            return m_youStanding;
        if (riders.at(index).finishTimeSec)
            return false;
        const double grade = course.gradeAt(riders.at(index).distanceM);
        if (grade < 0.07)
            return false;
        const auto spell = static_cast<qint64>(std::floor(raceSec / 8.0));
        return scatter(static_cast<qint64>(index) * 7919 + spell, 41) < (grade >= 0.1 ? 0.45 : 0.25);
    };
    const bool drafting = draftState() == DraftState::Drafting;
    QVector<QRectF> tags;
    // A name tag over a solid rider, facing the camera, as many pixels tall
    // as the painted ones: \a over is the top of the helmet.
    const QVector3D cameraRight = QVector3D::crossProduct(facing, QVector3D(0, 1, 0)).normalized();
    // Shadows follow the sun, no longer than a low morning sun casts them; none after sunset.
    constexpr double kLowestShadowSunDeg = 20.0;
    const QVector3D toSun = daylight.sunElevationDeg > 2.0
        ? skyDirection(daylight.sunAzimuthDeg, std::max(daylight.sunElevationDeg, kLowestShadowSunDeg))
        : QVector3D();
    auto tagPanel = [&](const QVector3D &over, double pxPerM, const QString &label, bool ghostTag) {
        QFont tagFont = font();
        tagFont.setBold(true);
        const double heightPx = ghostTag ? 19.0 : 18.0;
        const double widthPx = QFontMetricsF(tagFont).horizontalAdvance(label) + (ghostTag ? 14.0 : 12.0);
        const auto overOnScreen = lens.project(over);
        if (!overOnScreen)
            return;
        const QRectF onScreen(overOnScreen->first.x() - widthPx / 2, overOnScreen->first.y() - 4.0 - heightPx, widthPx, heightPx);
        if (std::any_of(tags.cbegin(), tags.cend(), [&](const QRectF &other) { return other.intersects(onScreen); }))
            return;
        tags.append(onScreen);
        const auto halfWidth = static_cast<float>(widthPx / 2.0 / pxPerM);
        const auto bottom = static_cast<float>(4.0 / pxPerM);
        const auto top = static_cast<float>((4.0 + heightPx) / pxPerM);
        const QVector3D upward(0, 1, 0);
        GpuPanel panel;
        panel.corners = {over - cameraRight * halfWidth + upward * bottom, over + cameraRight * halfWidth + upward * bottom,
                         over + cameraRight * halfWidth + upward * top, over - cameraRight * halfWidth + upward * top};
        panel.key = (ghostTag ? QStringLiteral("ghost|") : QStringLiteral("tag|")) + label;
        // Painted at twice its size on screen, so it stays sharp.
        panel.sizeM = QSizeF(2.0 * widthPx / 160.0, 2.0 * heightPx / 160.0);
        panel.paintFace = [label, ghostTag, tagFont](QPainter &face, const QRectF &place) {
            QFont faceFont = tagFont;
            faceFont.setPixelSize(std::max(6, static_cast<int>(place.height() * (ghostTag ? 0.6 : 0.62))));
            face.setFont(faceFont);
            const double radius = place.height() * (ghostTag ? 0.47 : 0.22);
            if (ghostTag) {
                face.setPen(QPen(RaceColours::kGhost, place.height() / 10.0));
                face.setBrush(QColor(10, 30, 45));
                face.drawRoundedRect(place.adjusted(1, 1, -1, -1), radius, radius);
                face.setPen(RaceColours::kGhost.lighter(115));
            } else {
                face.setPen(Qt::NoPen);
                face.setBrush(QColor(38, 38, 38));
                face.drawRoundedRect(place, radius, radius);
                face.setPen(Qt::white);
            }
            face.drawText(place, Qt::AlignCenter, label);
        };
        m_gpuPanels.append(panel);
    };
    std::optional<QPointF> yourFeet;
    double yourPxPerM = 0.0;
    for (int index = 0; index < riderCount; ++index) {
        const RaceSimulation::Rider &rider = riders.at(index);
        if (std::abs(rider.distanceM - yourDistance) > kViewDistanceM)
            continue;
        const double distance = std::clamp(rider.distanceM, firstDistance, lastDistance);
        const QPointF along = smoothHeading(distance);
        const QPointF ground2d = project(distance) + QPointF(along.y(), -along.x()) * m_shownLateralM.at(index);
        const QVector3D ground = toWorld(ground2d, height(distance));
        const auto groundOnScreen = lens.project(ground);
        if (!groundOnScreen)
            continue;
        const double slope = (height(distance + 3.0) - height(distance - 3.0)) / 6.0;
        const QVector3D forward = QVector3D(static_cast<float>(along.x()), static_cast<float>(slope),
                                            static_cast<float>(-along.y())).normalized();
        const QVector3D right(static_cast<float>(along.y()), 0.0f, static_cast<float>(along.x()));
        RiderLook look;
        look.jersey = rider.isYou ? kYou : kJersey;
        look.number = positionOf.at(index);
        look.pose = sprinting(index) ? Pose::Sprinting : climbingOutOfTheSaddle(index) ? Pose::Climbing : Pose::Seated;
        if (rider.isYou && (m_cadenceRpm > 0 || m_cadenceReadMs > 0)) {
            look.pedalPhase = m_yourPedalPhase;   // still at 0 rpm: coasting
        } else {
            const RacePose::Effort effort = look.pose == Pose::Sprinting ? RacePose::Effort::Sprinting
                : look.pose == Pose::Climbing                          ? RacePose::Effort::Climbing
                                                                       : RacePose::Effort::Seated;
            const int rpm = RacePose::botCadenceRpm(index, rider.powerW > 0.0 && !rider.finishTimeSec, effort);
            double &phase = m_pedalPhases[index];
            phase = std::fmod(phase - rpm / 60.0 * 2.0 * M_PI * pedalStepSec, 2.0 * M_PI);
            look.pedalPhase = phase + index * 1.7;
        }
        look.sprintFlash = look.pose == Pose::Sprinting && flashOn;
        look.drafting = rider.isYou && drafting;
        // Lean into the bend as a real rider does (tan lean = v^2 / g r); a
        // sprinter also rocks the bike from side to side with each stroke.
        const QPointF before = smoothHeading(std::max(firstDistance, distance - 6.0));
        const QPointF after = smoothHeading(std::min(distance + 6.0, lastDistance));
        const double turnLeft = std::atan2(before.x() * after.y() - before.y() * after.x(),
                                           before.x() * after.x() + before.y() * after.y());
        const double curvature = turnLeft / 12.0;   // 1/m, positive turning left
        double leanRight = -std::clamp(std::atan(rider.speedMps * rider.speedMps * curvature / 9.81), -0.6, 0.6);
        const QVector3D up = (QVector3D(0, 1, 0) * static_cast<float>(std::cos(leanRight))
                              + right * static_cast<float>(std::sin(leanRight))).normalized();
        const double pxPerM = lens.pixels(1.0, groundOnScreen->second);
        if (index == 0) {
            yourFeet = groundOnScreen->first;
            yourPxPerM = pxPerM;
        }
        // Riders behind you are see-through, so they never hide you, and fade
        // out as they pass right by the camera.
        const double nearCamera = std::clamp((groundOnScreen->second - 3.0) / 3.0, 0.0, 1.0);
        if (!rider.isYou && nearCamera <= 0.0)
            continue;
        const double opacity = rider.isYou ? 1.0 : (gapM(index) < 0.0 ? 0.35 : 1.0) * nearCamera;
        const bool tagged = !rider.isYou && gapM(index) > 0.0 && gapM(index) <= kNameRangeM;
        const QString name = rider.name;
        const QPointF base = groundOnScreen->first;
        // On the graphics card the rider is solid, its race number and name panels.
        if (m_gpuSpriteSink) {
            const RiderMarks marks = buildRider(opacity < 1.0 ? m_gpuRidersSeeThrough : m_gpuRiders, ground, forward,
                                                right, up, look, opacity, pxPerM > 25.0, &m_gpuShadows, toSun);
            if (opacity >= 1.0 && 0.16 * pxPerM >= 9.0) {
                constexpr float kHalfWidthM = 0.112f;
                constexpr float kHalfHeightM = 0.08f;
                const QVector3D centre = marks.backCentre + marks.backOut * 0.02f;
                const QVector3D across = marks.across * kHalfWidthM;
                const QVector3D along = marks.backUp * kHalfHeightM;
                GpuPanel bib;
                bib.corners = {centre - across - along, centre + across - along, centre + across + along, centre - across + along};
                const int number = look.number;
                bib.key = QStringLiteral("bib|%1").arg(number);
                bib.sizeM = QSizeF(0.7, 0.5);
                bib.paintFace = [number](QPainter &face, const QRectF &place) {
                    face.setPen(Qt::NoPen);
                    face.setBrush(Qt::white);
                    face.drawRoundedRect(place, place.height() * 0.12, place.height() * 0.12);
                    QFont bibFont;
                    bibFont.setBold(true);
                    bibFont.setPixelSize(std::max(6, static_cast<int>(place.height() * 0.8)));
                    face.setFont(bibFont);
                    face.setPen(Qt::black);
                    face.drawText(place, Qt::AlignCenter, QString::number(number));
                };
                m_gpuPanels.append(bib);
            }
            if (tagged && pxPerM >= 6.0)
                tagPanel(marks.headTop, pxPerM, name, false);
            continue;
        }
        const bool solid = false;
        sprites.append({groundOnScreen->second, [this, &painter, &tags, &lens, ground, forward, right, up, facing, base,
                                                 pxPerM, look, opacity, tagged, name, solid]() {
            painter.setOpacity(opacity);
            const std::optional<double> top = drawRider(painter, lens, ground, forward, right, up, facing, look, !solid);
            painter.setOpacity(1.0);
            if (!top || !tagged || pxPerM < 6.0)
                return;
            QFont tagFont = font();
            tagFont.setBold(true);
            painter.setFont(tagFont);
            const double width = QFontMetricsF(tagFont).horizontalAdvance(name) + 12;
            const QRectF tag(base.x() - width / 2, *top - 22, width, 18);
            if (std::any_of(tags.cbegin(), tags.cend(), [&](const QRectF &other) { return other.intersects(tag); }))
                return;
            tags.append(tag);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 140));
            painter.drawRoundedRect(tag, 4, 4);
            painter.setPen(Qt::white);
            painter.drawText(tag, Qt::AlignCenter, name);
        }, rider.isYou ? std::nullopt : std::optional<QPointF>(base), std::nullopt, {},
                        solid ? tagBounds(base, pxPerM) : riderBounds(base, pxPerM)});
        if (solid)   // the number on its back, just in front of the solid rider
            sprites.last().gpuForwardM = 0.4;
    }

    // Your best ride up this climb, one lane over from you so the two of you never merge.
    if (const std::optional<double> ghostAt = m_race->ghostDistanceM();
        ghostAt && std::abs(*ghostAt - yourDistance) <= kViewDistanceM) {
        const double yourLane = you.lateralM / kLaneSpacingM + (kLanes - 1) / 2.0;
        const double target = yourLane < (kLanes - 1) / 2.0 ? yourLane + 1.5 : yourLane - 1.5;
        m_ghostLane = m_ghostLane < 0.0 ? target : glideLane(m_ghostLane, target, laneStep);
        const double distance = std::clamp(*ghostAt, firstDistance, lastDistance);
        const QPointF along = smoothHeading(distance);
        const QPointF ground2d = project(distance) + QPointF(along.y(), -along.x()) * lateralOf(m_ghostLane);
        const QVector3D ground = toWorld(ground2d, height(distance));
        const auto groundOnScreen = lens.project(ground);
        const double nearCamera = groundOnScreen ? std::clamp((groundOnScreen->second - 3.0) / 3.0, 0.0, 1.0) : 0.0;
        if (groundOnScreen && nearCamera > 0.0) {
            const double slope = (height(distance + 3.0) - height(distance - 3.0)) / 6.0;
            const QVector3D forward = QVector3D(static_cast<float>(along.x()), static_cast<float>(slope),
                                                static_cast<float>(-along.y())).normalized();
            const QVector3D right(static_cast<float>(along.y()), 0.0f, static_cast<float>(along.x()));
            RiderLook look;
            const double ghostSpeed = std::max(0.0, m_race->ghostDistanceM(1.0).value_or(*ghostAt) - *ghostAt);
            m_ghostPedalPhase = std::fmod(m_ghostPedalPhase - 88.0 / 60.0 * 2.0 * M_PI * pedalStepSec, 2.0 * M_PI);
            look.pedalPhase = ghostSpeed > 0.5 ? m_ghostPedalPhase : 0.0;
            look.pose = course.gradeAt(distance) >= 0.08 ? Pose::Climbing : Pose::Seated;
            const double pxPerM = lens.pixels(1.0, groundOnScreen->second);
            const QPointF base = groundOnScreen->first;
            const double shimmer = (0.82 + 0.12 * std::sin(QDateTime::currentMSecsSinceEpoch() / 260.0)) * nearCamera;
            // Tagged only once clear ahead of you, so the tag never sits on you.
            constexpr double kTagAheadM = 3.0;
            const bool tagged = *ghostAt - yourDistance > kTagAheadM;
            if (m_gpuSpriteSink) {
                look.ghost = true;
                look.jersey = RaceColours::kGhost;
                const RiderMarks marks = buildRider(m_gpuRidersSeeThrough, ground, forward, right, QVector3D(0, 1, 0), look,
                                                    shimmer, pxPerM > 25.0);
                if (tagged && pxPerM >= 6.0)
                    tagPanel(marks.headTop, pxPerM, tr("Your best"), true);
            } else {
            sprites.append({groundOnScreen->second, [this, &painter, &tags, &lens, ground, forward, right, facing, base,
                                                     pxPerM, look, shimmer, tagged]() {
                const std::optional<double> top = drawGhost(painter, lens, ground, forward, right,
                                                            QVector3D(0, 1, 0), facing, look, base, pxPerM, shimmer);
                if (!top || !tagged || pxPerM < 6.0)
                    return;
                QFont tagFont = font();
                tagFont.setBold(true);
                painter.setFont(tagFont);
                const QString label = tr("Your best");
                const double width = QFontMetricsF(tagFont).horizontalAdvance(label) + 14;
                const QRectF tag(base.x() - width / 2, *top - 24, width, 19);
                if (std::any_of(tags.cbegin(), tags.cend(), [&](const QRectF &other) { return other.intersects(tag); }))
                    return;
                tags.append(tag);
                painter.setPen(QPen(RaceColours::kGhost, 1.2));
                painter.setBrush(QColor(10, 30, 45, 150));
                painter.drawRoundedRect(tag, 9, 9);
                painter.setPen(RaceColours::kGhost.lighter(115));
                painter.drawText(tag, Qt::AlignCenter, label);
            }, base, std::nullopt, {}, riderBounds(base, pxPerM)});
            }
        }
    }

    std::sort(sprites.begin(), sprites.end(), [](const Sprite &a, const Sprite &b) { return a.depth > b.depth; });
    if (groundOnGpu) {
        // The graphics card draws them at their depths, so what stands in
        // front hides them: painted only in its sprite pass, never on top.
        if (m_gpuSpriteSink) {
            for (auto sprite = sprites.crbegin(); sprite != sprites.crend(); ++sprite)
                gpuSprite(*sprite);
            painter.restore();
            return;
        }
        sprites.clear();
    }
    for (const Sprite &sprite : std::as_const(sprites))
        drawSprite(sprite);
    if (daylight.tint != QColor(Qt::white) && !groundOnGpu) {
        painter.setCompositionMode(QPainter::CompositionMode_Multiply);
        painter.fillRect(area, daylight.tint);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    }

    // How far back you are and the power you save, under your wheel while drafting.
    if (drafting) {
        m_shownSaving = m_shownSaving <= 0.0 ? you.powerSaving : m_shownSaving + (you.powerSaving - m_shownSaving) * 0.1;
        if (yourFeet) {
            QFont tagFont = font();
            tagFont.setBold(true);
            painter.setFont(tagFont);
            const QString label = tr("%1 m · -%2 %").arg(std::max(0.0, gapM(wheel)), 0, 'f', 1).arg(qRound(m_shownSaving * 100));
            const double width = QFontMetricsF(tagFont).horizontalAdvance(label) + 14;
            const QRectF tag(yourFeet->x() - width / 2, yourFeet->y() + 0.25 * yourPxPerM + 6, width, 20);
            painter.setPen(Qt::NoPen);
            painter.setBrush(kDraft);
            painter.drawRoundedRect(tag, 4, 4);
            painter.setPen(Qt::black);
            painter.drawText(tag, Qt::AlignCenter, label);
        }
    } else {
        m_shownSaving = 0.0;
    }
    painter.restore();
    paintOverview(painter, area);
}
