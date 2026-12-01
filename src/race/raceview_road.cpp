#include "raceview.h"

#include "racecolours.h"
#include "racescenery.h"
#include "racesimulation.h"

#include <QDateTime>
#include <QLinearGradient>
#include <QMatrix4x4>
#include <QPainter>
#include <QPolygonF>
#include <QVector3D>

#include <algorithm>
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
constexpr double kMinRiderGapM = 2.4;
constexpr double kPostSpacingM = 10.0;
constexpr double kTreeSlotM = 13.0;
constexpr double kTreeClearanceM = kRoadHalfWidthM + 2.5;
constexpr double kPostClearanceM = kRoadHalfWidthM + 0.3;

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
    double pixels(double metres, double depth) const { return metres * m_focalPx / depth; }
    double focalPx() const { return m_focalPx; }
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

struct RiderLook {
    QColor jersey;
    int number = 0;
    double pedalPhase = 0.0;   // radians
    bool sprintFlash = false;
    bool standing = false;     // out of the saddle, sprinting
    bool drafting = false;
};

// A rider on a bike, built in 3D around \a ground so it turns, climbs and
// leans with the road: \a forward along the bike, \a right across it, \a up
// through the frame (tilted when leaning). Returns the screen y of the top of
// the helmet (for the name tag), or nothing when off screen.
std::optional<double> drawRider(QPainter &painter, const Lens &lens, const QVector3D &ground, const QVector3D &forward,
                                const QVector3D &right, const QVector3D &up, const QVector3D &cameraForward,
                                const RiderLook &look)
{
    const auto groundOnScreen = lens.project(ground);
    if (!groundOnScreen)
        return std::nullopt;
    const double pxPerM = lens.pixels(1.0, groundOnScreen->second);
    auto point = [&](double alongM, double acrossM, double upM, const QVector3D &upAxis) {
        return ground + forward * static_cast<float>(alongM) + right * static_cast<float>(acrossM)
            + upAxis * static_cast<float>(upM);
    };
    const QVector3D level(0, 1, 0);
    auto at = [&](double alongM, double acrossM, double upM) -> std::optional<QPointF> {
        const auto projected = lens.project(point(alongM, acrossM, upM, up));
        return projected ? std::optional<QPointF>(projected->first) : std::nullopt;
    };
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
    painter.setBrush(QColor(0, 0, 0, 70));
    painter.drawPolygon(ring(0.75, 0.3));
    if (look.drafting) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(kDraft, std::max(1.5, 0.06 * pxPerM)));
        painter.drawPolygon(ring(0.95, 0.5));
    }
    if (pxPerM * 1.5 < 7.0) {   // far away: a speck in the jersey colour
        const auto body = at(0.0, 0.0, 0.8);
        if (!body)
            return std::nullopt;
        painter.setPen(Qt::NoPen);
        painter.setBrush(look.jersey);
        const double radius = std::max(1.5, 0.35 * pxPerM);
        painter.drawEllipse(*body, radius, radius * 1.5);
        return body->y() - radius * 1.5;
    }

    // Wheels and frame: edge on from behind, round from the side.
    constexpr double kWheelR = 0.34;
    constexpr double kHubM = 0.5;
    for (const double hub : {-kHubM, kHubM}) {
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

    // Seated, or out of the saddle with the hips over the pedals.
    const double hipAlong = look.standing ? 0.02 : -0.2;
    const double hipUp = look.standing ? 1.0 : 0.88;
    const double shoulderAlong = look.standing ? 0.38 : 0.2;
    const double shoulderUp = look.standing ? 1.24 : 1.18;

    // Legs round the cranks, half a turn apart; the far leg first.
    constexpr double kCrankM = 0.17;
    const auto rightHip = lens.project(point(0, 0.2, 0.6, up));
    const auto leftHip = lens.project(point(0, -0.2, 0.6, up));
    const bool rightIsFar = rightHip && leftHip && rightHip->second > leftHip->second;
    for (const int side : {rightIsFar ? 1 : -1, rightIsFar ? -1 : 1}) {
        const double angle = look.pedalPhase + (side > 0 ? M_PI : 0.0);
        const double footAlong = -0.05 + kCrankM * std::cos(angle);
        const double footUp = 0.3 + kCrankM * std::sin(angle);
        const double kneeAlong = (hipAlong + footAlong) / 2.0 + 0.2;
        const double kneeUp = (hipUp + footUp) / 2.0 + 0.1;
        stroke(kShorts, 0.12, {at(hipAlong, side * 0.1, hipUp), at(kneeAlong, side * 0.12, kneeUp)});
        stroke(kShorts.lighter(130), 0.09, {at(kneeAlong, side * 0.12, kneeUp), at(footAlong, side * 0.12, footUp)});
        stroke(Qt::white, 0.08, {at(footAlong - 0.04, side * 0.12, footUp), at(footAlong + 0.06, side * 0.12, footUp)});
    }

    // Back, arms to the bars, helmet.
    if (look.sprintFlash)
        stroke(kSprint, 0.44, {at(hipAlong + 0.02, 0, hipUp + 0.04), at(shoulderAlong, 0, shoulderUp)});
    stroke(look.jersey, 0.36, {at(hipAlong + 0.02, 0, hipUp + 0.04), at(shoulderAlong, 0, shoulderUp)});
    for (const int side : {-1, 1})
        stroke(look.jersey.darker(115), 0.08, {at(shoulderAlong, side * 0.17, shoulderUp - 0.01), at(0.44, side * 0.2, 0.95)});
    const auto head = lens.project(point(shoulderAlong + 0.14, 0, shoulderUp + 0.16, up));
    if (!head)
        return std::nullopt;
    const double headR = lens.pixels(0.12, head->second);
    painter.setPen(Qt::NoPen);
    painter.setBrush(look.jersey.darker(140));
    painter.drawEllipse(head->first, headR, headR);

    // The race number on the back, while you see the rider's back.
    const double fromBehind = QVector3D::dotProduct(forward, cameraForward);
    const auto bibCentre = at((hipAlong + shoulderAlong) / 2.0, 0, (hipUp + shoulderUp) / 2.0 + 0.02);
    const double bibHeight = 0.16 * pxPerM;
    if (fromBehind > 0.5 && bibCentre && bibHeight >= 9.0) {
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

} // namespace

void RaceView::paintRoad(QPainter &painter, const QRectF &area) const
{
    const RaceCourse &course = m_race->course();
    const QVector<RaceSimulation::Rider> &riders = m_race->riders();
    const RaceSimulation::Rider &you = riders.constFirst();
    const double yourDistance = std::max(0.0, you.distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double raceSec = m_race->elapsedSec();

    if (!m_climbs) {
        QVector<Climb> climbs;
        for (double from = 0.0; from < course.totalDistanceM();) {
            const auto climb = course.nextClimb(from, 0.05, 300.0, course.totalDistanceM());
            if (!climb)
                break;
            const double start = from + climb->startsInM;
            // A hairpin's flatter turn splits a climb; under 500 m of easier
            // road between two steep stretches is still the same climb.
            constexpr double kSameClimbGapM = 500.0;
            if (!climbs.isEmpty() && start - (climbs.last().startM + climbs.last().lengthM) < kSameClimbGapM)
                climbs.last().lengthM = start + climb->lengthM - climbs.last().startM;
            else
                climbs.append({start, climb->lengthM, 0.0});
            from = start + climb->lengthM + 1.0;
        }
        for (Climb &climb : climbs)
            climb.grade = (course.elevationAt(climb.startM + climb.lengthM) - course.elevationAt(climb.startM)) / climb.lengthM;
        m_climbs = climbs;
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
        return (course.elevationAt(std::clamp(distance, 0.0, lastDistance)) - originElevation) * kElevationScale;
    };
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(0.0, std::min(distance, lastDistance) - 3.0));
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
        const double clamped = std::clamp(distance, 0.0, lastDistance);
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
    const Lens lens(eye, target, area);

    painter.save();
    painter.setClipRect(area);

    // Sky, the hills or mountains on the horizon, then the plain below it.
    const double horizon = std::clamp(lens.horizonY(), area.top(), area.bottom());
    QLinearGradient sky(0, area.top(), 0, horizon);
    sky.setColorAt(0, kSkyTop);
    sky.setColorAt(1, kSkyHorizon);
    painter.fillRect(QRectF(area.left(), area.top(), area.width(), horizon - area.top()), sky);
    const bool mountains = m_reliefM > 300.0;
    paintRidge(painter, area, horizon, lens.focalPx(), m_cameraYaw, mountains ? 9.0 : 2.5, 1.3, kFarRidge);
    paintRidge(painter, area, horizon, lens.focalPx(), m_cameraYaw, mountains ? 5.0 : 1.4, 4.1, kNearRidge);
    QLinearGradient grass(0, horizon, 0, area.bottom());
    grass.setColorAt(0, kGrassFar);
    grass.setColorAt(1, kGrassNear);
    painter.fillRect(QRectF(area.left(), horizon, area.width(), area.bottom() - horizon), grass);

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
    double station = std::max(0.0, yourDistance - kCameraBackM - 4.0);
    while (station <= roadEnd + 0.01) {
        stations.append(station);
        station += 2.0 + std::max(0.0, station - yourDistance) / 25.0;
    }
    // Each station's place, direction and height, worked out once.
    struct Station {
        QPointF ground;
        QPointF right;
        double height;
    };
    QVector<Station> stationGeometry;
    stationGeometry.reserve(stations.size());
    for (const double distance : std::as_const(stations)) {
        const double clamped = std::clamp(distance, 0.0, lastDistance);
        const QPointF along = heading(clamped);
        stationGeometry.append({project(clamped), QPointF(along.y(), -along.x()), height(clamped)});
    }
    for (qsizetype index = 1; index < stations.size(); ++index) {
        const double near = stations.at(index - 1);
        const double far = stations.at(index);
        const Station &nearStation = stationGeometry.at(index - 1);
        const Station &farStation = stationGeometry.at(index);
        // Shadows world() for the slice's corners, from the stations above.
        auto world = [&](double distance, double lateralM, double upM = 0.0) {
            const Station &station = distance == near ? nearStation : farStation;
            return toWorld(station.ground + station.right * lateralM, station.height + upM);
        };
        const auto middle = lens.project(toWorld((nearStation.ground + farStation.ground) / 2.0,
                                                 (nearStation.height + farStation.height) / 2.0));
        if (!middle)
            continue;
        const double depth = middle->second;
        const double haze = (far - yourDistance) / kViewDistanceM;
        const QColor grassColour = fade(kGrassNear, kGrassFar, depth / kViewDistanceM);
        for (const int side : {-1, 1}) {
            addQuad(depth, 0, {world(near, side * kRoadHalfWidthM), world(near, side * kVergeWidthM),
                               world(far, side * kVergeWidthM), world(far, side * kRoadHalfWidthM)}, grassColour);
            addQuad(depth, 2, {world(near, side * kRoadHalfWidthM, 0.01), world(near, side * (kRoadHalfWidthM - 0.3), 0.01),
                               world(far, side * (kRoadHalfWidthM - 0.3), 0.01), world(far, side * kRoadHalfWidthM, 0.01)},
                    fade(RaceColours::grade(course.gradeAt(near)), kHaze, haze * 0.6));
        }
        addQuad(depth, 1, {world(near, -kRoadHalfWidthM, 0.005), world(near, kRoadHalfWidthM, 0.005),
                           world(far, kRoadHalfWidthM, 0.005), world(far, -kRoadHalfWidthM, 0.005)},
                fade(kRoad, kHaze, haze * 0.6));
        if (static_cast<int>(near / 6.0) % 2 == 0)
            addQuad(depth, 3, {world(near, -0.08, 0.015), world(near, 0.08, 0.015), world(far, 0.08, 0.015),
                               world(far, -0.08, 0.015)},
                    fade(QColor(235, 235, 235), kRoad, haze));
    }
    // The finish: a chequered band across the road.
    if (!course.isLoop() && course.totalDistanceM() - yourDistance < kViewDistanceM) {
        constexpr int kSquares = 8;
        const double finish = course.totalDistanceM();
        if (const auto line = lens.project(world(finish, 0.0)))
            for (int row = 0; row < 2; ++row)
                for (int square = 0; square < kSquares; ++square) {
                    const double left = -kRoadHalfWidthM + 2 * kRoadHalfWidthM * square / kSquares;
                    const double right = left + 2 * kRoadHalfWidthM / kSquares;
                    const double from = finish - 1.0 + row * 0.5;
                    addQuad(line->second, 4, {world(from, left, 0.02), world(from, right, 0.02),
                                              world(from + 0.5, right, 0.02), world(from + 0.5, left, 0.02)},
                            (row + square) % 2 ? Qt::black : Qt::white);
                }
    }
    std::sort(quads.begin(), quads.end(), [](const Quad &a, const Quad &b) {
        return a.depth != b.depth ? a.depth > b.depth : a.layer < b.layer;
    });
    for (const Quad &quad : std::as_const(quads)) {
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

    // Everything standing up (riders, posts, trees, banners) is drawn far to near.
    struct Sprite {
        double depth;
        std::function<void()> draw;
    };
    QVector<Sprite> sprites;
    const double sceneryEnd = std::min(yourDistance + kSceneryRangeM, lastDistance);
    const double lapLength = course.lapDistanceM();
    // A race distance's map point, moved back onto the first lap for the road check.
    auto onFirstLap = [&](double distance, const QPointF &mapMetres) {
        return mapMetres - project(distance) + project(std::fmod(distance, lapLength));
    };

    // Marker posts every 10 m on both verges: the nearest ones rush past and
    // give the speed away.
    const auto firstPost = static_cast<qint64>(std::ceil(std::max(0.0, yourDistance - kCameraBackM) / kPostSpacingM));
    const auto lastPost = static_cast<qint64>(sceneryEnd / kPostSpacingM);
    for (qint64 post = firstPost; post <= lastPost; ++post)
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
            }});
        }

    // Trees off the verges, scattered the same way every lap and never on any
    // stretch of road.
    const auto firstSlot = static_cast<qint64>(std::floor(std::max(0.0, yourDistance - kCameraBackM - 20.0) / kTreeSlotM));
    const auto lastSlot = static_cast<qint64>(sceneryEnd / kTreeSlotM);
    for (qint64 slot = firstSlot; slot <= lastSlot; ++slot)
        for (const int side : {-1, 1}) {
            const double slotDistance = static_cast<double>(slot) * kTreeSlotM;
            const qint64 key = static_cast<qint64>(std::fmod(slotDistance, lapLength) / kTreeSlotM) * 2 + (side > 0 ? 1 : 0);
            if (scatter(key, 1) > 0.55)
                continue;
            const double distance = slotDistance + scatter(key, 2) * kTreeSlotM;
            const double lateral = side * (kRoadHalfWidthM + 3.0 + scatter(key, 3) * 14.0);
            if (!offRoad(key, onFirstLap(distance, mapPoint(distance, lateral)), kTreeClearanceM))
                continue;
            const double heightM = 5.0 + scatter(key, 4) * 5.0;
            const auto foot = lens.project(world(distance, lateral));
            if (!foot || foot->second > kSceneryRangeM)
                continue;
            const double pxPerM = lens.pixels(1.0, foot->second);
            const double haze = std::max(0.0, distance - yourDistance) / kSceneryRangeM;
            const QColor leaves = scatter(key, 5) > 0.5 ? QColor(0x2f, 0x6b, 0x34) : QColor(0x3d, 0x7d, 0x2e);
            const QPointF base = foot->first;
            sprites.append({foot->second, [&painter, base, pxPerM, haze, heightM, leaves]() {
                const double trunkWidth = std::max(1.0, 0.35 * pxPerM);
                const double trunkHeight = 0.4 * heightM * pxPerM;
                painter.setPen(Qt::NoPen);
                painter.setBrush(fade(kTrunk, kHaze, haze));
                painter.drawRect(QRectF(base.x() - trunkWidth / 2, base.y() - trunkHeight, trunkWidth, trunkHeight));
                painter.setBrush(fade(leaves, kHaze, haze * 0.8));
                painter.drawEllipse(QPointF(base.x(), base.y() - 0.66 * heightM * pxPerM),
                                    0.32 * heightM * pxPerM, 0.42 * heightM * pxPerM);
            }});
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
    for (const Climb &climb : std::as_const(*m_climbs)) {
        banners.append({climb.startM, tr("CLIMB %1 km · %2 %").arg(climb.lengthM / 1000.0, 0, 'f', 1)
                                          .arg(climb.grade * 100.0, 0, 'f', 1), kSprint});
        banners.append({climb.startM + climb.lengthM, tr("TOP"), kSprint});
    }
    for (const Banner &banner : std::as_const(banners)) {
        if (banner.distance < std::max(0.0, yourDistance - kCameraBackM) || banner.distance > yourDistance + kViewDistanceM
            || banner.distance > finishLine)
            continue;
        const double postLateral = kRoadHalfWidthM + 0.4;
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
            const int pixelSize = static_cast<int>(box.height() * 0.62);
            if (pixelSize < 7)
                return;
            QFont bannerFont = font();
            bannerFont.setBold(true);
            bannerFont.setPixelSize(std::min(pixelSize, 64));
            painter.setFont(bannerFont);
            painter.setPen(fade(Qt::white, kHaze, haze));
            painter.drawText(box, Qt::AlignCenter, banner.text);
        }});
    }

    // Riders across six lanes: each keeps a lane until a rider just ahead takes
    // it, then drifts to the nearest free one; you drift in behind the wheel you follow.
    const int riderCount = static_cast<int>(riders.size());
    if (m_lanes.size() != riderCount) {
        m_lanes.resize(riderCount);
        m_laneOffsets.resize(riderCount);
        for (int index = 0; index < riderCount; ++index) {
            m_lanes[index] = (index * 2 + 1) % kLanes;
            m_laneOffsets[index] = m_lanes.at(index);
        }
    }
    auto lateralOf = [](double lane) { return (lane - (kLanes - 1) / 2.0) * kLaneSpacingM; };
    const int wheel = you.draftingBehind;
    const double laneStep = laneStepSec();
    QVector<QPointF> placed;   // (distance, lateral) of the riders laid out so far
    for (const int index : m_displayOrder) {
        const double distance = riders.at(index).distanceM;
        auto clearOf = [&](int lane) {
            return std::none_of(placed.cbegin(), placed.cend(), [&](const QPointF &other) {
                return std::abs(other.x() - distance) < kMinRiderGapM
                    && std::abs(other.y() - lateralOf(lane)) < kLaneSpacingM * 0.8;
            });
        };
        int lane = m_lanes.at(index);
        double target = lane;
        if (index == 0 && wheel >= 0) {
            target = m_laneOffsets.at(wheel);
            lane = static_cast<int>(std::lround(target));
        } else if (!clearOf(lane)) {
            for (int step = 1; step < kLanes; ++step) {
                if (lane - step >= 0 && clearOf(lane - step)) {
                    lane -= step;
                    break;
                }
                if (lane + step < kLanes && clearOf(lane + step)) {
                    lane += step;
                    break;
                }
            }
            target = lane;
        }
        m_lanes[index] = lane;
        m_laneOffsets[index] = glideLane(m_laneOffsets.at(index), target, laneStep);
        placed.append(QPointF(distance, lateralOf(lane)));
    }

    QVector<int> positionOf(riderCount);
    for (int place = 0; place < m_displayOrder.size(); ++place)
        positionOf[m_displayOrder.at(place)] = place + 1;

    // Your legs turn at your real cadence; without a cadence sensor (and for
    // the bots) the cranks turn with the distance ridden.
    const double pedalStepSec = m_pedalRaceSec < 0.0 ? 0.0 : std::clamp(raceSec - m_pedalRaceSec, 0.0, 1.0);
    m_pedalRaceSec = raceSec;
    if (m_cadenceRpm > 0)
        m_yourPedalPhase = std::fmod(m_yourPedalPhase - m_cadenceRpm / 60.0 * 2.0 * M_PI * pedalStepSec, 2.0 * M_PI);
    auto distancePedalPhase = [](double distanceM) { return -distanceM / 2.7 * 2.0 * M_PI; };

    // Riders follow the road's line averaged over 16 m: the course is straight
    // pieces every ~20 m, and a sharper sample would swing them at each joint.
    auto smoothHeading = [&](double distance) {
        const QPointF direction = project(std::min(distance + 8.0, lastDistance)) - project(std::max(0.0, distance - 8.0));
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : heading(distance);
    };
    const bool flashOn = (QDateTime::currentMSecsSinceEpoch() / 250) % 2 == 0;
    const bool drafting = draftState() == DraftState::Drafting;
    QVector<QRectF> tags;
    std::optional<QPointF> yourFeet;
    double yourPxPerM = 0.0;
    for (int index = 0; index < riderCount; ++index) {
        const RaceSimulation::Rider &rider = riders.at(index);
        if (std::abs(rider.distanceM - yourDistance) > kViewDistanceM)
            continue;
        const double distance = std::clamp(rider.distanceM, 0.0, lastDistance);
        const QPointF along = smoothHeading(distance);
        const QPointF ground2d = project(distance) + QPointF(along.y(), -along.x()) * lateralOf(m_laneOffsets.at(index));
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
        look.pedalPhase = rider.isYou && m_cadenceRpm > 0 ? m_yourPedalPhase : distancePedalPhase(rider.distanceM);
        look.standing = sprinting(index);
        look.sprintFlash = look.standing && flashOn;
        look.drafting = rider.isYou && drafting;
        // Lean into the bend as a real rider does (tan lean = v^2 / g r); a
        // sprinter also rocks the bike from side to side with each stroke.
        const QPointF before = smoothHeading(std::max(0.0, distance - 6.0));
        const QPointF after = smoothHeading(std::min(distance + 6.0, lastDistance));
        const double turnLeft = std::atan2(before.x() * after.y() - before.y() * after.x(),
                                           before.x() * after.x() + before.y() * after.y());
        const double curvature = turnLeft / 12.0;   // 1/m, positive turning left
        double leanRight = -std::clamp(std::atan(rider.speedMps * rider.speedMps * curvature / 9.81), -0.6, 0.6);
        if (look.standing)
            leanRight += 0.16 * std::sin(look.pedalPhase);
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
        sprites.append({groundOnScreen->second, [this, &painter, &tags, &lens, ground, forward, right, up, facing, base,
                                                 pxPerM, look, opacity, tagged, name]() {
            painter.setOpacity(opacity);
            const std::optional<double> top = drawRider(painter, lens, ground, forward, right, up, facing, look);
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
        }});
    }

    std::sort(sprites.begin(), sprites.end(), [](const Sprite &a, const Sprite &b) { return a.depth > b.depth; });
    for (const Sprite &sprite : std::as_const(sprites))
        sprite.draw();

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
