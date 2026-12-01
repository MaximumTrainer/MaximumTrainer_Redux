#include "raceview.h"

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

const QColor kYou(0xf0, 0x8a, 0x44);
const QColor kRider(0x5f, 0x86, 0xcc);
const QColor kDraft(0x4c, 0xc0, 0x8f);
const QColor kSprint(0xef, 0x4b, 0x3f);
const QColor kRoad(0x5b, 0x62, 0x6c);
const QColor kSkyTop(0x4a, 0x7f, 0xbf);
const QColor kSkyHorizon(0xb8, 0xd4, 0xec);
const QColor kGrassNear(0x4f, 0x8a, 0x3c);
const QColor kGrassFar(0x86, 0xb0, 0x6a);
const QColor kHaze(0x9c, 0xbf, 0x8a);
const QColor kShorts(0x2b, 0x2d, 0x33);
const QColor kTyre(0x1c, 0x1d, 0x20);
const QColor kTrunk(0x6b, 0x4a, 0x2f);

constexpr double kRoadHalfWidthM = 3.2;
constexpr double kLaneSpacingM = 1.2;
constexpr int kLanes = 4;
constexpr double kCameraBackM = 8.0;
constexpr double kCameraUpM = 3.4;
constexpr double kLookAheadM = 18.0;
constexpr double kTurnChordM = 22.0;     // the camera faces where the road is 22 m on
constexpr double kCameraTurnSec = 0.6;   // how quickly the camera follows a bend
constexpr double kPitchShare = 0.6;      // tilts with 60 % of the slope, so climbs look like ramps
constexpr double kViewDistanceM = 400.0;
constexpr double kSceneryRangeM = 260.0;
constexpr double kNearM = 0.3;
constexpr double kFovDeg = 60.0;
constexpr double kNameRangeM = 30.0;
constexpr double kMinRiderGapM = 2.6;
constexpr double kPostSpacingM = 10.0;
constexpr double kTreeSlotM = 13.0;

QColor gradeTint(double grade)
{
    if (grade < 0.03)
        return {0x7c, 0xc4, 0x7f};
    if (grade < 0.06)
        return {0xe0, 0xc3, 0x41};
    if (grade < 0.09)
        return {0xe8, 0xa2, 0x3a};
    return {0xd6, 0x55, 0x3d};
}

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
    bool drafting = false;
};

// A rider seen from behind, standing on \a ground at \a pxPerM pixels per
// metre. Returns the y of the top of the helmet, for the name tag.
double drawRider(QPainter &painter, const QPointF &ground, double pxPerM, const RiderLook &look)
{
    auto at = [&](double x, double y) { return QPointF(ground.x() + x * pxPerM, ground.y() - y * pxPerM); };
    auto box = [&](double left, double bottom, double right, double top) { return QRectF(at(left, top), at(right, bottom)); };

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 70));
    painter.drawEllipse(ground, 0.45 * pxPerM, 0.12 * pxPerM);
    if (look.drafting) {
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(kDraft, std::max(1.5, 0.06 * pxPerM)));
        painter.drawEllipse(ground, 0.6 * pxPerM, 0.2 * pxPerM);
        painter.setPen(Qt::NoPen);
    }
    if (pxPerM * 1.5 < 7.0) {   // far away: a speck in the jersey colour
        painter.setBrush(look.jersey);
        const double radius = std::max(1.5, 0.35 * pxPerM);
        painter.drawEllipse(at(0, 0.7), radius, radius * 1.5);
        return at(0, 1.5).y();
    }

    // Rear wheel, edge on.
    painter.setBrush(kTyre);
    painter.drawRoundedRect(box(-0.035, 0.0, 0.035, 0.68), 0.03 * pxPerM, 0.03 * pxPerM);
    // Legs, pedalling: each foot goes round the crank, half a turn apart.
    constexpr double kCrankM = 0.17;
    for (const int side : {-1, 1}) {
        const double angle = look.pedalPhase + (side > 0 ? M_PI : 0.0);
        const double footY = 0.33 + kCrankM * std::sin(angle);
        const double footX = side * 0.08;
        painter.setPen(QPen(kShorts, 0.1 * pxPerM, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(at(side * 0.1, 0.86), at(footX, footY + 0.06));
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(box(footX - 0.05, footY, footX + 0.05, footY + 0.07), 0.02 * pxPerM, 0.02 * pxPerM);
    }
    // Arms reaching forward to the bars, then the back and the helmet.
    painter.setPen(QPen(look.jersey.darker(115), 0.08 * pxPerM, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(at(-0.19, 1.16), at(-0.23, 0.98));
    painter.drawLine(at(0.19, 1.16), at(0.23, 0.98));
    painter.setPen(look.sprintFlash ? QPen(kSprint, std::max(2.0, 0.05 * pxPerM)) : QPen(Qt::NoPen));
    painter.setBrush(look.jersey);
    painter.drawRoundedRect(box(-0.2, 0.8, 0.2, 1.22), 0.09 * pxPerM, 0.09 * pxPerM);
    painter.setPen(Qt::NoPen);
    painter.setBrush(look.jersey.darker(140));
    painter.drawEllipse(at(0, 1.34), 0.12 * pxPerM, 0.11 * pxPerM);

    // The race number on the back, once it is big enough to read.
    const QRectF bib = box(-0.11, 0.9, 0.11, 1.08);
    if (bib.height() >= 9.0) {
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(bib, 0.02 * pxPerM, 0.02 * pxPerM);
        QFont bibFont = painter.font();
        bibFont.setBold(true);
        bibFont.setPixelSize(static_cast<int>(std::clamp(bib.height() * 0.8, 7.0, 40.0)));
        painter.setFont(bibFont);
        painter.setPen(Qt::black);
        painter.drawText(bib, Qt::AlignCenter, QString::number(look.number));
    }
    return at(0, 1.46).y();
}

} // namespace

void RaceView::setCamera(Camera camera)
{
    if (camera == m_camera)
        return;
    m_camera = camera;
    m_cameraRaceSec = -1.0;
    update();
}

QRectF RaceView::cameraButtonRect(const QRectF &mapArea) const
{
    return {mapArea.left() + 12, mapArea.bottom() - 40, 92, 28};
}

void RaceView::paintCameraButton(QPainter &painter, const QRectF &mapArea) const
{
    m_cameraButtonRect = cameraButtonRect(mapArea);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 150));
    painter.drawRoundedRect(m_cameraButtonRect, 6, 6);
    painter.setPen(Qt::white);
    painter.setFont(font());
    painter.drawText(m_cameraButtonRect, Qt::AlignCenter, m_camera == Camera::Top ? tr("3D view") : tr("Top view"));
}

void RaceView::paintChase(QPainter &painter, const QRectF &area) const
{
    const RaceCourse &course = m_race->course();
    const QVector<RaceSimulation::Rider> &riders = m_race->riders();
    const RaceSimulation::Rider &you = riders.constFirst();
    const double yourDistance = std::max(0.0, you.distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();

    // World: x east, y up, z south, in metres from you (floats stay precise).
    const QPointF origin = project(yourDistance);
    const double originElevation = course.elevationAt(yourDistance);
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(0.0, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    // lateralM > 0 is right of the direction of travel.
    auto world = [&](double distance, double lateralM, double upM = 0.0) {
        const double clamped = std::clamp(distance, 0.0, lastDistance);
        const QPointF along = heading(clamped);
        const QPointF ground = project(clamped) + QPointF(along.y(), -along.x()) * lateralM;
        return QVector3D(static_cast<float>(ground.x() - origin.x()),
                         static_cast<float>(course.elevationAt(clamped) - originElevation + upM),
                         static_cast<float>(-(ground.y() - origin.y())));
    };

    // The camera faces where the road will be a little further on and turns
    // towards it smoothly, so it swings round a hairpin instead of snapping.
    const QPointF chord = project(std::min(yourDistance + kTurnChordM, lastDistance)) - origin;
    const QPointF here = heading(yourDistance);
    const double wantedYaw = std::hypot(chord.x(), chord.y()) > 1.0 ? std::atan2(chord.y(), chord.x())
                                                                    : std::atan2(here.y(), here.x());
    const double rise = course.elevationAt(std::min(yourDistance + kLookAheadM, lastDistance)) - originElevation;
    const double wantedPitch = kPitchShare * std::atan2(rise, kLookAheadM);
    const double raceSec = m_race->elapsedSec();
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
    const double behindElevation = course.elevationAt(std::max(0.0, yourDistance - kCameraBackM)) - originElevation;
    const QVector3D eye = -facing * static_cast<float>(kCameraBackM)
        + QVector3D(0.0f, static_cast<float>(std::max(0.0, behindElevation) + kCameraUpM), 0.0f);
    const QVector3D target = facing * static_cast<float>(kLookAheadM)
        + QVector3D(0.0f, static_cast<float>(0.4 + std::tan(m_cameraPitch) * kLookAheadM), 0.0f);
    const Lens lens(eye, target, area);

    painter.save();
    painter.setClipRect(area);

    const double horizon = std::clamp(lens.horizonY(), area.top(), area.bottom());
    QLinearGradient sky(0, area.top(), 0, horizon);
    sky.setColorAt(0, kSkyTop);
    sky.setColorAt(1, kSkyHorizon);
    painter.fillRect(QRectF(area.left(), area.top(), area.width(), horizon - area.top()), sky);
    QLinearGradient grass(0, horizon, 0, area.bottom());
    grass.setColorAt(0, kGrassFar);
    grass.setColorAt(1, kGrassNear);
    painter.fillRect(QRectF(area.left(), horizon, area.width(), area.bottom() - horizon), grass);

    // Road from the horizon in, so nearer slices cover farther ones.
    struct Slice {
        double distance;
        QVector3D left, right, centreLeft, centreRight;
        double grade;
    };
    QVector<Slice> slices;
    const double roadEnd = std::min(yourDistance + kViewDistanceM, lastDistance);
    for (double distance = std::max(0.0, yourDistance - kCameraBackM - 4.0); distance <= roadEnd + 0.01;) {
        slices.append({distance, world(distance, -kRoadHalfWidthM), world(distance, kRoadHalfWidthM),
                       world(distance, -0.08, 0.01), world(distance, 0.08, 0.01), course.gradeAt(distance)});
        distance += 2.0 + std::max(0.0, distance - yourDistance) / 25.0;
    }
    painter.setPen(Qt::NoPen);
    for (qsizetype index = slices.size() - 1; index >= 1; --index) {
        const Slice &far = slices.at(index);
        const Slice &near = slices.at(index - 1);
        const auto a = lens.project(near.left);
        const auto b = lens.project(near.right);
        const auto c = lens.project(far.right);
        const auto d = lens.project(far.left);
        if (!a || !b || !c || !d)
            continue;
        const double haze = (far.distance - yourDistance) / kViewDistanceM;
        // Outlined in their own colour: anti-aliased slices side by side
        // otherwise leave a hairline of grass between them.
        const QColor surface = fade(kRoad, kHaze, haze * 0.6);
        painter.setPen(QPen(surface, 1.0));
        painter.setBrush(surface);
        painter.drawPolygon(QPolygonF({a->first, b->first, c->first, d->first}));
        // Edges in the gradient's colour, so a climb shows coming up.
        const QColor verge = fade(gradeTint(near.grade), kHaze, haze * 0.6);
        painter.setPen(QPen(verge, 1.0));
        painter.setBrush(verge);
        auto inward = [&](const QPointF &from, const QPointF &to, double depth) {
            const QPointF across = to - from;
            return across / std::max(1.0, std::hypot(across.x(), across.y())) * std::max(1.0, lens.pixels(0.25, depth));
        };
        const QPointF inNear = inward(a->first, b->first, a->second);
        const QPointF inFar = inward(d->first, c->first, d->second);
        painter.drawPolygon(QPolygonF({a->first, a->first + inNear, d->first + inFar, d->first}));
        painter.drawPolygon(QPolygonF({b->first, b->first - inNear, c->first - inFar, c->first}));
        if (static_cast<int>(near.distance / 6.0) % 2 == 0) {
            const auto e = lens.project(near.centreLeft);
            const auto f = lens.project(near.centreRight);
            const auto g = lens.project(far.centreRight);
            const auto h = lens.project(far.centreLeft);
            if (e && f && g && h) {
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(255, 255, 255, static_cast<int>(200 * (1.0 - haze))));
                painter.drawPolygon(QPolygonF({e->first, f->first, g->first, h->first}));
            }
        }
    }

    // The finish: a chequered band across the road.
    if (!course.isLoop() && course.totalDistanceM() - yourDistance < kViewDistanceM) {
        constexpr int kSquares = 8;
        const double finish = course.totalDistanceM();
        for (int row = 0; row < 2; ++row)
            for (int square = 0; square < kSquares; ++square) {
                const double left = -kRoadHalfWidthM + 2 * kRoadHalfWidthM * square / kSquares;
                const double right = left + 2 * kRoadHalfWidthM / kSquares;
                const double from = finish - 1.0 + row * 0.5;
                const auto p = lens.project(world(from, left, 0.02));
                const auto q = lens.project(world(from, right, 0.02));
                const auto r = lens.project(world(from + 0.5, right, 0.02));
                const auto s = lens.project(world(from + 0.5, left, 0.02));
                if (!p || !q || !r || !s)
                    continue;
                painter.setBrush((row + square) % 2 ? Qt::black : Qt::white);
                painter.drawPolygon(QPolygonF({p->first, q->first, r->first, s->first}));
            }
    }

    // Everything standing up (riders, posts, trees) is drawn far to near.
    struct Sprite {
        double depth;
        std::function<void()> draw;
    };
    QVector<Sprite> sprites;

    // Marker posts every 10 m on both verges: the nearest ones rush past and
    // give the speed away.
    const double sceneryEnd = std::min(yourDistance + kSceneryRangeM, lastDistance);
    const double firstPost = std::ceil(std::max(0.0, yourDistance - kCameraBackM) / kPostSpacingM) * kPostSpacingM;
    for (double distance = firstPost; distance <= sceneryEnd; distance += kPostSpacingM)
        for (const int side : {-1, 1}) {
            const auto foot = lens.project(world(distance, side * (kRoadHalfWidthM + 0.6)));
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

    // Trees off the verges, scattered the same way every lap.
    const double lapLength = course.isLoop() ? course.lapDistanceM() : 1e12;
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

    // Riders. Each keeps a lane until a rider just ahead takes it, then drifts
    // over; you drift in behind the wheel you follow.
    const int riderCount = static_cast<int>(riders.size());
    if (m_lanes.size() != riderCount) {
        m_lanes.resize(riderCount);
        m_laneOffsets.resize(riderCount);
        for (int index = 0; index < riderCount; ++index) {
            m_lanes[index] = (index + 1) % kLanes;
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
            for (const int option : {lane - 1, lane + 1})
                if (option >= 0 && option < kLanes && clearOf(option)) {
                    lane = option;
                    break;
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

    const bool flashOn = (QDateTime::currentMSecsSinceEpoch() / 250) % 2 == 0;
    const bool drafting = draftState() == DraftState::Drafting;
    QVector<QRectF> tags;
    std::optional<QPointF> yourFeet;
    double yourPxPerM = 0.0;
    for (int index = 0; index < riderCount; ++index) {
        const RaceSimulation::Rider &rider = riders.at(index);
        if (std::abs(rider.distanceM - yourDistance) > kViewDistanceM)
            continue;
        const auto foot = lens.project(world(rider.distanceM, lateralOf(m_laneOffsets.at(index))));
        if (!foot)
            continue;
        const double pxPerM = lens.pixels(1.0, foot->second);
        if (index == 0) {
            yourFeet = foot->first;
            yourPxPerM = pxPerM;
        }
        RiderLook look;
        look.jersey = rider.isYou ? kYou : kRider;
        look.number = positionOf.at(index);
        // A crank turn every 2.7 m: about 90 rpm at 40 km/h, slower when slower.
        look.pedalPhase = rider.distanceM / 2.7 * 2.0 * M_PI;
        look.sprintFlash = sprinting(index) && flashOn;
        look.drafting = rider.isYou && drafting;
        // Riders behind you are see-through, so they never hide you.
        const double opacity = !rider.isYou && gapM(index) < 0.0 ? 0.45 : 1.0;
        const bool tagged = !rider.isYou && std::abs(gapM(index)) <= kNameRangeM;
        const QString name = rider.name;
        const QPointF base = foot->first;
        sprites.append({foot->second, [this, &painter, &tags, base, pxPerM, look, opacity, tagged, name]() {
            painter.setOpacity(opacity);
            const double top = drawRider(painter, base, pxPerM, look);
            painter.setOpacity(1.0);
            if (!tagged || pxPerM < 6.0)
                return;
            QFont tagFont = font();
            tagFont.setBold(true);
            painter.setFont(tagFont);
            const double width = QFontMetricsF(tagFont).horizontalAdvance(name) + 12;
            const QRectF tag(base.x() - width / 2, top - 22, width, 18);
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
