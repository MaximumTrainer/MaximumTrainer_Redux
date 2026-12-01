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

    // Legs round the cranks, half a turn apart; the far leg first.
    constexpr double kCrankM = 0.17;
    const auto rightHip = lens.project(point(0, 0.2, 0.6, up));
    const auto leftHip = lens.project(point(0, -0.2, 0.6, up));
    const bool rightIsFar = rightHip && leftHip && rightHip->second > leftHip->second;
    for (const int side : {rightIsFar ? 1 : -1, rightIsFar ? -1 : 1}) {
        const double angle = look.pedalPhase + (side > 0 ? M_PI : 0.0);
        const double footAlong = -0.05 + kCrankM * std::cos(angle);
        const double footUp = 0.3 + kCrankM * std::sin(angle);
        const double kneeAlong = (-0.2 + footAlong) / 2.0 + 0.2;
        const double kneeUp = (0.88 + footUp) / 2.0 + 0.1;
        stroke(kShorts, 0.12, {at(-0.2, side * 0.1, 0.88), at(kneeAlong, side * 0.12, kneeUp)});
        stroke(kShorts.lighter(130), 0.09, {at(kneeAlong, side * 0.12, kneeUp), at(footAlong, side * 0.12, footUp)});
        stroke(Qt::white, 0.08, {at(footAlong - 0.04, side * 0.12, footUp), at(footAlong + 0.06, side * 0.12, footUp)});
    }

    // Back, arms to the bars, helmet.
    if (look.sprintFlash)
        stroke(kSprint, 0.44, {at(-0.18, 0, 0.92), at(0.2, 0, 1.18)});
    stroke(look.jersey, 0.36, {at(-0.18, 0, 0.92), at(0.2, 0, 1.18)});
    for (const int side : {-1, 1})
        stroke(look.jersey.darker(115), 0.08, {at(0.2, side * 0.17, 1.17), at(0.44, side * 0.2, 0.95)});
    const auto head = lens.project(point(0.34, 0, 1.34, up));
    if (!head)
        return std::nullopt;
    const double headR = lens.pixels(0.12, head->second);
    painter.setPen(Qt::NoPen);
    painter.setBrush(look.jersey.darker(140));
    painter.drawEllipse(head->first, headR, headR);

    // The race number on the back, while you see the rider's back.
    const double fromBehind = QVector3D::dotProduct(forward, cameraForward);
    const auto bibCentre = at(-0.02, 0, 1.04);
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
    // Riders follow the road's line averaged over 16 m: the course is straight
    // pieces every ~20 m, and a sharper sample would swing them at each joint.
    auto smoothHeading = [&](double distance) {
        const QPointF direction = project(std::min(distance + 8.0, lastDistance)) - project(std::max(0.0, distance - 8.0));
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : heading(distance);
    };
    for (int index = 0; index < riderCount; ++index) {
        const RaceSimulation::Rider &rider = riders.at(index);
        if (std::abs(rider.distanceM - yourDistance) > kViewDistanceM)
            continue;
        const double distance = std::clamp(rider.distanceM, 0.0, lastDistance);
        const QPointF along = smoothHeading(distance);
        const QPointF ground2d = project(distance) + QPointF(along.y(), -along.x()) * lateralOf(m_laneOffsets.at(index));
        const QVector3D ground(static_cast<float>(ground2d.x() - origin.x()),
                               static_cast<float>(course.elevationAt(distance) - originElevation),
                               static_cast<float>(-(ground2d.y() - origin.y())));
        const auto groundOnScreen = lens.project(ground);
        if (!groundOnScreen)
            continue;
        const double slope = (course.elevationAt(std::min(distance + 3.0, lastDistance))
                              - course.elevationAt(std::max(0.0, distance - 3.0))) / 6.0;
        const QVector3D forward = QVector3D(static_cast<float>(along.x()), static_cast<float>(slope),
                                            static_cast<float>(-along.y())).normalized();
        const QVector3D right(static_cast<float>(along.y()), 0.0f, static_cast<float>(along.x()));
        // Lean into the bend as a real rider does: tan(lean) = v^2 / (g r).
        const QPointF before = smoothHeading(std::max(0.0, distance - 6.0));
        const QPointF after = smoothHeading(std::min(distance + 6.0, lastDistance));
        const double turnLeft = std::atan2(before.x() * after.y() - before.y() * after.x(),
                                           before.x() * after.x() + before.y() * after.y());
        const double curvature = turnLeft / 12.0;   // 1/m, positive turning left
        const double leanRight = -std::clamp(std::atan(rider.speedMps * rider.speedMps * curvature / 9.81), -0.6, 0.6);
        const QVector3D up = (QVector3D(0, 1, 0) * static_cast<float>(std::cos(leanRight))
                              + right * static_cast<float>(std::sin(leanRight))).normalized();
        const double pxPerM = lens.pixels(1.0, groundOnScreen->second);
        if (index == 0) {
            yourFeet = groundOnScreen->first;
            yourPxPerM = pxPerM;
        }
        RiderLook look;
        look.jersey = rider.isYou ? kYou : kRider;
        look.number = positionOf.at(index);
        // A crank turn every 2.7 m: about 90 rpm at 40 km/h, slower when slower.
        look.pedalPhase = -rider.distanceM / 2.7 * 2.0 * M_PI;
        look.sprintFlash = sprinting(index) && flashOn;
        look.drafting = rider.isYou && drafting;
        // Riders behind you are see-through, so they never hide you.
        const double opacity = !rider.isYou && gapM(index) < 0.0 ? 0.45 : 1.0;
        const bool tagged = !rider.isYou && std::abs(gapM(index)) <= kNameRangeM;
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
