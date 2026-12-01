#include "raceview.h"

#include "racesimulation.h"

#include <QDateTime>
#include <QLinearGradient>
#include <QMatrix4x4>
#include <QPainter>
#include <QPolygonF>
#include <QVector3D>
#include <QVector4D>

#include <algorithm>
#include <cmath>
#include <optional>

namespace {

const QColor kYou(0xf0, 0x8a, 0x44);
const QColor kRider(0x7f, 0x9f, 0xd6);
const QColor kDraft(0x4c, 0xc0, 0x8f);
const QColor kSprint(0xef, 0x4b, 0x3f);
const QColor kRoad(0x5b, 0x62, 0x6c);
const QColor kSkyTop(0x4a, 0x7f, 0xbf);
const QColor kSkyHorizon(0xb8, 0xd4, 0xec);
const QColor kGrassNear(0x4f, 0x8a, 0x3c);
const QColor kGrassFar(0x86, 0xb0, 0x6a);

constexpr double kRoadHalfWidthM = 3.2;
constexpr double kLaneSpacingM = 1.2;
constexpr int kLanes = 4;
constexpr double kCameraBackM = 10.0;
constexpr double kCameraUpM = 4.2;
constexpr double kLookAheadM = 18.0;
constexpr double kViewDistanceM = 400.0;
constexpr double kNearM = 0.3;
constexpr double kFovDeg = 60.0;
constexpr double kRiderRadiusM = 0.32;
constexpr double kDotHeightM = 0.55;
constexpr double kNameRangeM = 30.0;
constexpr double kMinRiderGapM = 2.6;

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

} // namespace

void RaceView::setCamera(Camera camera)
{
    if (camera == m_camera)
        return;
    m_camera = camera;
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

    // The camera rides the road behind you; at the start it waits on the line.
    QVector3D eye = world(yourDistance - kCameraBackM, 0.0, kCameraUpM);
    if (yourDistance < kCameraBackM) {
        const QPointF along = heading(0.0);
        eye = world(0.0, 0.0, kCameraUpM)
            - QVector3D(static_cast<float>(along.x()), 0.0f, static_cast<float>(-along.y()))
                  * static_cast<float>(kCameraBackM - yourDistance);
    }
    const Lens lens(eye, world(yourDistance + kLookAheadM, 0.0, 0.4), area);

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
    for (double distance = std::max(0.0, yourDistance - kCameraBackM - 2.0); distance <= roadEnd + 0.01;) {
        slices.append({distance, world(distance, -kRoadHalfWidthM), world(distance, kRoadHalfWidthM),
                       world(distance, -0.08, 0.01), world(distance, 0.08, 0.01), course.gradeAt(distance)});
        distance += 2.0 + (distance - yourDistance) / 25.0 * (distance > yourDistance ? 1.0 : 0.0);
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
        painter.setBrush(fade(kRoad, kGrassFar.lighter(115), haze * 0.6));
        painter.drawPolygon(QPolygonF({a->first, b->first, c->first, d->first}));
        // Edges in the gradient's colour, so a climb shows coming up.
        const double edge = std::max(1.0, lens.pixels(0.25, a->second));
        painter.setBrush(fade(gradeTint(near.grade), kGrassFar, haze * 0.6));
        const QPointF inwardNear = (b->first - a->first) / std::max(1.0, std::hypot(b->first.x() - a->first.x(), b->first.y() - a->first.y())) * edge;
        const QPointF inwardFar = (c->first - d->first) / std::max(1.0, std::hypot(c->first.x() - d->first.x(), c->first.y() - d->first.y())) * std::max(1.0, lens.pixels(0.25, d->second));
        painter.drawPolygon(QPolygonF({a->first, a->first + inwardNear, d->first + inwardFar, d->first}));
        painter.drawPolygon(QPolygonF({b->first, b->first - inwardNear, c->first - inwardFar, c->first}));
        if (static_cast<int>(near.distance / 6.0) % 2 == 0) {
            const auto e = lens.project(near.centreLeft);
            const auto f = lens.project(near.centreRight);
            const auto g = lens.project(far.centreRight);
            const auto h = lens.project(far.centreLeft);
            if (e && f && g && h) {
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

    // Lanes in metres: each rider keeps a lane until a rider just ahead takes
    // it, then glides over. You take the lane of the wheel you follow.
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
        if (index == 0 && wheel >= 0) {
            lane = m_lanes.at(wheel);
        } else if (!clearOf(lane)) {
            for (const int option : {lane - 1, lane + 1})
                if (option >= 0 && option < kLanes && clearOf(option)) {
                    lane = option;
                    break;
                }
        }
        m_lanes[index] = lane;
        m_laneOffsets[index] += (lane - m_laneOffsets.at(index)) * 0.12;
        placed.append(QPointF(distance, lateralOf(lane)));
    }

    QVector<int> positionOf(riderCount);
    for (int place = 0; place < m_displayOrder.size(); ++place)
        positionOf[m_displayOrder.at(place)] = place + 1;

    struct Dot {
        int index;
        QPointF centre;
        double radius;
        double depth;
    };
    QVector<Dot> dots;
    for (int index = 0; index < riderCount; ++index) {
        const RaceSimulation::Rider &rider = riders.at(index);
        if (std::abs(rider.distanceM - yourDistance) > kViewDistanceM)
            continue;
        const double lateral = lateralOf(m_laneOffsets.at(index));
        const auto centre = lens.project(world(rider.distanceM, lateral, kDotHeightM));
        if (!centre)
            continue;
        const double scale = index == 0 ? 1.1 : 1.0;
        dots.append({index, centre->first, lens.pixels(kRiderRadiusM * scale, centre->second), centre->second});
        if (const auto shadow = lens.project(world(rider.distanceM, lateral, 0.02))) {
            const double width = lens.pixels(kRiderRadiusM * 1.3, shadow->second);
            painter.setBrush(QColor(0, 0, 0, 70));
            painter.drawEllipse(shadow->first, width, width * 0.3);
        }
    }
    std::sort(dots.begin(), dots.end(), [](const Dot &a, const Dot &b) { return a.depth > b.depth; });

    QFont dotFont = font();
    dotFont.setBold(true);
    const bool flashOn = (QDateTime::currentMSecsSinceEpoch() / 250) % 2 == 0;
    QVector<QRectF> tags;
    for (const Dot &dot : std::as_const(dots)) {
        const RaceSimulation::Rider &rider = riders.at(dot.index);
        const double outline = std::clamp(dot.radius * 0.12, 1.0, 4.0);
        // Riders behind you are see-through, so they never hide you.
        painter.setOpacity(!rider.isYou && gapM(dot.index) < 0.0 ? 0.4 : 1.0);
        painter.setPen(sprinting(dot.index) && flashOn ? QPen(kSprint, outline * 1.8) : QPen(QColor(255, 255, 255, 200), outline));
        painter.setBrush(rider.isYou ? kYou : kRider);
        painter.drawEllipse(dot.centre, dot.radius, dot.radius);
        if (rider.isYou && draftState() == DraftState::Drafting) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(kDraft, outline * 1.5));
            painter.drawEllipse(dot.centre, dot.radius * 1.3, dot.radius * 1.3);
        }
        if (dot.radius >= 7.0) {
            dotFont.setPixelSize(static_cast<int>(std::clamp(dot.radius * 0.9, 8.0, 40.0)));
            painter.setFont(dotFont);
            painter.setPen(Qt::white);
            painter.drawText(QRectF(dot.centre.x() - dot.radius, dot.centre.y() - dot.radius, 2 * dot.radius, 2 * dot.radius),
                             Qt::AlignCenter, QString::number(positionOf.at(dot.index)));
        }
        painter.setOpacity(1.0);
        // Name tags over the riders near you, where one fits.
        if (rider.isYou || std::abs(gapM(dot.index)) > kNameRangeM || dot.radius < 5.0)
            continue;
        QFont tagFont = font();
        tagFont.setBold(true);
        painter.setFont(tagFont);
        const double width = QFontMetricsF(tagFont).horizontalAdvance(rider.name) + 12;
        const QRectF tag(dot.centre.x() - width / 2, dot.centre.y() - dot.radius - 24, width, 18);
        if (std::any_of(tags.cbegin(), tags.cend(), [&](const QRectF &other) { return other.intersects(tag); }))
            continue;
        tags.append(tag);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 140));
        painter.drawRoundedRect(tag, 4, 4);
        painter.setPen(Qt::white);
        painter.drawText(tag, Qt::AlignCenter, rider.name);
    }

    // How far back you are and the power you save, under your dot while drafting.
    if (draftState() == DraftState::Drafting) {
        m_shownSaving = m_shownSaving <= 0.0 ? you.powerSaving : m_shownSaving + (you.powerSaving - m_shownSaving) * 0.1;
        const auto yours = std::find_if(dots.cbegin(), dots.cend(), [](const Dot &dot) { return dot.index == 0; });
        if (yours != dots.cend()) {
            QFont tagFont = font();
            tagFont.setBold(true);
            painter.setFont(tagFont);
            const QString label = tr("%1 m · -%2 %").arg(std::max(0.0, gapM(wheel)), 0, 'f', 1).arg(qRound(m_shownSaving * 100));
            const double width = QFontMetricsF(tagFont).horizontalAdvance(label) + 14;
            const QRectF tag(yours->centre.x() - width / 2, yours->centre.y() + yours->radius * 1.3 + 6, width, 20);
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
