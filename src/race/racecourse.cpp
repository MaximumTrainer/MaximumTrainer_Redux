#include "racecourse.h"

#include <QtMath>
#include <cmath>

#include "racescenery.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRectF>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace {
constexpr double kGradeHalfWindowM = 20.0;
constexpr double kClimbScanStepM = 20.0;
}

std::optional<RaceCourse> RaceCourse::fromJson(const QByteArray &json)
{
    const QJsonObject object = QJsonDocument::fromJson(json).object();
    const QJsonArray rawPoints = object.value(QStringLiteral("points")).toArray();
    if (rawPoints.size() < 2)
        return std::nullopt;

    RaceCourse course;
    course.m_id = object.value(QStringLiteral("id")).toString();
    course.m_name = object.value(QStringLiteral("name")).toString();
    course.m_place = object.value(QStringLiteral("place")).toString();
    if (object.value(QStringLiteral("sport")).toString() == QLatin1String("rowing"))
        course.m_sport = Sport::Rowing;
    course.m_attribution = object.value(QStringLiteral("attribution")).toString();
    course.m_laps = std::max(1, object.value(QStringLiteral("laps")).toInt(1));
    course.m_loop = object.value(QStringLiteral("loop")).toBool(false);
    course.m_points.reserve(rawPoints.size());
    for (const auto &value : rawPoints) {
        const QJsonArray row = value.toArray();
        if (row.size() < 4)
            return std::nullopt;
        course.m_points.append({row.at(0).toDouble(), row.at(1).toDouble(),
                                row.at(2).toDouble(), row.at(3).toDouble()});
    }
    for (qsizetype index = 1; index < course.m_points.size(); ++index)
        if (course.m_points.at(index).distanceM <= course.m_points.at(index - 1).distanceM)
            return std::nullopt;
    course.m_lapDistanceM = course.m_points.constLast().distanceM;
    if (!course.m_loop)
        course.m_laps = 1;
    course.levelWhereRouteMeets();
    std::optional<RaceScenery::Surroundings> surroundings = RaceScenery::Surroundings::fromJson(object.value(QStringLiteral("scenery")).toObject());
    {
        QVector<QPointF> walls;
        if (surroundings)
            for (const auto &building : surroundings->buildings())
                for (qsizetype corner = 0; corner < building.footprint.size(); ++corner)
                    walls << building.footprint.at(corner) << building.footprint.at((corner + 1) % building.footprint.size());
        course.roundSharpCorners(walls);
        course.chooseTurn(walls);
    }
    if (surroundings) {
        // The road on the scenery's map (metres east and north of the first point).
        constexpr double kMetresPerDegreeLat = 110540.0;
        constexpr double kMetresPerDegreeLonAtEquator = 111320.0;
        constexpr double kRoadSampleM = 2.0;
        const Point &origin = course.m_points.constFirst();
        const double lonScale = kMetresPerDegreeLonAtEquator * std::cos(qDegreesToRadians(origin.latitude));
        QVector<QPointF> road;
        QVector<double> roadHeights;
        // The road behind the start line (RaceView::project()), so the
        // ground there is settled under it too.
        if (!course.m_loop) {
            const Point ahead = course.pointAt(30.0);
            const QPointF direction((ahead.longitude - origin.longitude) * lonScale,
                                    (ahead.latitude - origin.latitude) * kMetresPerDegreeLat);
            const double length = std::hypot(direction.x(), direction.y());
            if (length > 0.01)
                for (int sample = static_cast<int>(kRoadBehindStartM / kRoadSampleM); sample > 0; --sample) {
                    road.append(direction * (-sample * kRoadSampleM / length));
                    roadHeights.append(origin.elevationM);
                }
        }
        const int samples = static_cast<int>(course.m_lapDistanceM / kRoadSampleM);
        for (int sample = 0; sample <= samples; ++sample) {
            const Point point = course.pointAt(sample * kRoadSampleM);
            road.append(QPointF((point.longitude - origin.longitude) * lonScale,
                                (point.latitude - origin.latitude) * kMetresPerDegreeLat));
            roadHeights.append(point.elevationM);
        }
        // The turning loop past the end, ridden on after the finish.
        for (const QPointF &onMap : course.turnOnMap()) {
            road.append(onMap);
            roadHeights.append(course.m_points.constLast().elevationM);
        }
        // Its edges too, at the road's height: on a hillside the ground at
        // the uphill edge rose over the asphalt.
        constexpr double kEdgeM = 4.0;
        QVector<QPointF> roadAndEdges = road;
        QVector<double> roadAndEdgeHeights = roadHeights;
        const qsizetype centreCount = road.size();
        for (qsizetype index = 0; index < centreCount; ++index) {
            const QPointF along = road.at(std::min(index + 1, centreCount - 1)) - road.at(std::max<qsizetype>(index - 1, 0));
            const double length = std::hypot(along.x(), along.y());
            if (length < 0.01)
                continue;
            const QPointF across(along.y() / length * kEdgeM, -along.x() / length * kEdgeM);
            for (const QPointF &edge : {road.at(index) + across, road.at(index) - across}) {
                roadAndEdges.append(edge);
                roadAndEdgeHeights.append(roadHeights.at(index));
            }
        }
        surroundings->shapeChurches(road);
        surroundings->hideSharedWalls();
        if (course.onWater()) {
            // The boats sit on the water as the scenery has it: the course
            // takes its level, rather than the land being shaped to a road.
            std::vector<double> levels;
            for (qsizetype index = 0; index < road.size(); index += 25)
                levels.push_back(surroundings->heightAt(road.at(index)));
            const auto middle = levels.begin() + static_cast<std::ptrdiff_t>(levels.size() / 2);
            std::nth_element(levels.begin(), middle, levels.end());
            surroundings->stillWater(road, *middle);
            for (Point &point : course.m_points)
                point.elevationM = *middle;
        } else {
            surroundings->placeShopfronts(road);
            surroundings->keepRoadDry(road);
            surroundings->fitToRoad(roadAndEdges, roadAndEdgeHeights);
            surroundings->benchRoad(road, roadHeights);
        }
        course.m_surroundings = std::make_shared<const RaceScenery::Surroundings>(*surroundings);
    }
    QVector<ClimbName> names;
    for (const auto &value : object.value(QStringLiteral("climbs")).toArray()) {
        const QJsonObject climb = value.toObject();
        names.append({climb.value(QStringLiteral("name")).toString(), climb.value(QStringLiteral("atM")).toDouble(),
                      climb.value(QStringLiteral("fromM")).toDouble(), climb.value(QStringLiteral("toM")).toDouble()});
    }
    course.findClimbs(names);
    return course;
}

void RaceCourse::levelWhereRouteMeets()
{
    // The profile is smoothed along the route, so two passes through the same
    // spot came out metres apart (Mont-Royal 0.5 / 11.1 km: 2.6 m, 6 m
    // apart) and one road was drawn floating over the other.
    constexpr double kMeetM = 10.0;
    constexpr double kEaseM = 200.0;
    constexpr int kRounds = 4;
    const qsizetype count = m_points.size();
    if (count < 3)
        return;
    const Point &origin = m_points.constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    QVector<QPointF> map(count);
    for (qsizetype index = 0; index < count; ++index)
        map[index] = QPointF((m_points.at(index).longitude - origin.longitude) * lonScale,
                             (m_points.at(index).latitude - origin.latitude) * 110540.0);
    auto alongM = [&](qsizetype a, qsizetype b) {
        const double apart = std::abs(m_points.at(a).distanceM - m_points.at(b).distanceM);
        return m_loop ? std::min(apart, m_lapDistanceM - apart) : apart;
    };
    auto apartM = [&](qsizetype a, qsizetype b) {
        const QPointF gap = map.at(a) - map.at(b);
        return std::hypot(gap.x(), gap.y());
    };
    // Each point's nearest point on another pass: one further along the
    // road than the straight line between them plus a bend allows.
    QVector<qsizetype> partner(count, -1);
    for (qsizetype a = 0; a < count; ++a) {
        double best = kMeetM;
        for (qsizetype b = 0; b < count; ++b) {
            const double apart = apartM(a, b);
            if (apart < best && alongM(a, b) > 3.0 * apart + 60.0) {
                best = apart;
                partner[a] = b;
            }
        }
    }
    if (std::all_of(partner.cbegin(), partner.cend(), [](qsizetype b) { return b < 0; }))
        return;
    for (int round = 0; round < kRounds; ++round) {
        QVector<double> shift(count, 0.0);
        QVector<double> weight(count, 0.0);
        for (qsizetype a = 0; a < count; ++a) {
            if (partner.at(a) < 0)
                continue;
            const double halfGap = 0.5 * (m_points.at(partner.at(a)).elevationM - m_points.at(a).elevationM);
            for (qsizetype c = 0; c < count; ++c) {
                const double along = alongM(a, c);
                if (along >= kEaseM)
                    continue;
                const double share = 0.5 + 0.5 * std::cos(M_PI * along / kEaseM);
                shift[c] += halfGap * share;
                weight[c] += share;
            }
        }
        for (qsizetype c = 0; c < count; ++c)
            if (weight.at(c) > 0.0)
                m_points[c].elevationM += shift.at(c) / std::max(1.0, weight.at(c));
    }
    if (m_loop)
        m_points.last().elevationM = m_points.constFirst().elevationM;
}

std::optional<RaceCourse> RaceCourse::fromFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    return fromJson(file.readAll());
}

namespace {
// A teardrop past the end of the road: out along a tangent to a circle
// \a aheadM on, round it, and back in along the other tangent. Metres, x to
// the right of the way up, y on along it, from the road's end; turning left,
// or mirrored to turn right, and swung \a swingDeg to the left (where there
// is room off to one side).
QVector<QPointF> teardrop(double radiusM, double aheadM, bool turnLeft, double swingDeg)
{
    constexpr double kStepM = 2.0;
    const double tangent = std::acos(radiusM / aheadM);   // at the centre, between the end and a tangent point
    const QPointF centre(0.0, aheadM);
    auto onCircle = [&](double angle) { return centre + QPointF(std::cos(angle), std::sin(angle)) * radiusM; };
    QVector<QPointF> points;
    auto lineTo = [&](QPointF from, QPointF to) {   // by value: from may be points.last(), which appending moves
        const double lengthM = std::hypot(to.x() - from.x(), to.y() - from.y());
        const int steps = std::max(1, static_cast<int>(std::ceil(lengthM / kStepM)));
        for (int step = 1; step <= steps; ++step)
            points.append(from + (to - from) * (static_cast<double>(step) / steps));
    };
    const double enter = -M_PI / 2.0 + tangent;
    const double leave = 3.0 * M_PI / 2.0 - tangent;
    lineTo(QPointF(), onCircle(enter));
    const int arcSteps = static_cast<int>(std::ceil((leave - enter) * radiusM / kStepM));
    for (int step = 1; step <= arcSteps; ++step)
        points.append(onCircle(enter + (leave - enter) * step / arcSteps));
    lineTo(points.constLast(), QPointF());
    const double swing = qDegreesToRadians(swingDeg);
    for (QPointF &point : points) {
        if (!turnLeft)
            point.setX(-point.x());
        point = QPointF(point.x() * std::cos(swing) - point.y() * std::sin(swing),
                        point.x() * std::sin(swing) + point.y() * std::cos(swing));
    }
    return points;
}

double segmentDistance(const QPointF &point, const QPointF &from, const QPointF &to)
{
    const QPointF along = to - from;
    const double lengthSquared = along.x() * along.x() + along.y() * along.y();
    const double t = lengthSquared > 0.0
        ? std::clamp(((point.x() - from.x()) * along.x() + (point.y() - from.y()) * along.y()) / lengthSquared, 0.0, 1.0)
        : 0.0;
    const QPointF nearest = from + along * t;
    return std::hypot(point.x() - nearest.x(), point.y() - nearest.y());
}
} // namespace

void RaceCourse::chooseTurn(const QVector<QPointF> &walls)
{
    m_turnShape.clear();
    m_turnLengthM = 0.0;
    if (m_loop || m_points.size() < 2)
        return;
    constexpr double kClearOfWallsM = 5.6;   // as the mapped road keeps clear of houses
    struct Size {
        double radiusM, aheadM;
    };
    // A wide sweep where there is room, tighter in a town square; straight
    // on first, then swung off to one side; a left turn first, as across a
    // road ridden on the right.
    constexpr std::array<Size, 3> kSizes{{{6.0, 18.0}, {4.5, 11.0}, {3.0, 7.0}}};
    constexpr std::array<double, 7> kSwingsDeg{{0.0, 30.0, -30.0, 60.0, -60.0, 90.0, -90.0}};
    struct Way {
        bool left;
        double swingDeg;
    };
    QVector<Way> ways;
    for (const double swingDeg : kSwingsDeg)
        for (const bool left : {true, false})
            ways.append({left, swingDeg});
    // Only the walls the largest loop could come near.
    m_turnShape = {QPointF()};
    const QPointF end = turnOnMap().constFirst();
    const double reachM = kSizes.front().radiusM + kSizes.front().aheadM + kClearOfWallsM;
    QVector<QPointF> nearWalls;
    for (qsizetype wall = 0; wall + 1 < walls.size(); wall += 2)
        if (segmentDistance(end, walls.at(wall), walls.at(wall + 1)) < reachM)
            nearWalls << walls.at(wall) << walls.at(wall + 1);
    double mostClearM = -1.0;
    QVector<QPointF> roomiest;
    for (const Size &size : kSizes) {
        for (const Way &way : std::as_const(ways)) {
            m_turnShape = teardrop(size.radiusM, size.aheadM, way.left, way.swingDeg);
            double clearM = std::numeric_limits<double>::max();
            for (const QPointF &point : turnOnMap())
                for (qsizetype wall = 0; wall + 1 < nearWalls.size(); wall += 2)
                    clearM = std::min(clearM, segmentDistance(point, nearWalls.at(wall), nearWalls.at(wall + 1)));
            if (clearM > mostClearM) {
                mostClearM = clearM;
                roomiest = m_turnShape;
            }
            if (clearM >= kClearOfWallsM)
                break;
        }
        if (mostClearM >= kClearOfWallsM)
            break;
    }
    m_turnShape = roomiest;
    QPointF previous;
    for (const QPointF &point : std::as_const(m_turnShape)) {
        m_turnLengthM += std::hypot(point.x() - previous.x(), point.y() - previous.y());
        previous = point;
    }
}

QVector<QPointF> RaceCourse::turnOnMap() const
{
    QVector<QPointF> onMap;
    if (m_loop || m_turnShape.isEmpty() || m_points.size() < 2)
        return onMap;
    const Point &origin = m_points.constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    constexpr double kLatScale = 110540.0;
    auto mapOf = [&](const Point &point) {
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * kLatScale);
    };
    const QPointF end = mapOf(m_points.constLast());
    QPointF up = end - mapOf(m_points.at(m_points.size() - 2));
    const double upLength = std::hypot(up.x(), up.y());
    up = upLength > 0.01 ? up / upLength : QPointF(0.0, 1.0);
    const QPointF right(up.y(), -up.x());
    onMap.reserve(m_turnShape.size());
    for (const QPointF &local : m_turnShape)
        onMap.append(end + right * local.x() + up * local.y());
    return onMap;
}

RaceCourse::RoadPlace RaceCourse::placeOnRoad(double raceDistanceM) const
{
    if (m_loop && !m_upAndBack)
        return {lapPosition(raceDistanceM), false, false};
    const double turnM = m_turnLengthM;
    const double outM = m_upAndBack ? (m_lapDistanceM - turnM) / 2.0 : m_lapDistanceM;
    const double lapM = 2.0 * outM + turnM;
    if (raceDistanceM <= outM)
        return {raceDistanceM, false, false};
    const double intoLapM = std::fmod(raceDistanceM, lapM);
    if (intoLapM <= outM)
        return {intoLapM, false, false};
    if (intoLapM < outM + turnM)
        return {outM, false, true};
    return {lapM - intoLapM, true, false};
}

RaceCourse RaceCourse::endless(double minDistanceM) const
{
    RaceCourse course = *this;
    if (!m_loop) {
        const double out = m_lapDistanceM;
        // Round a turning loop past the line, then back down the same road.
        const Point &end = m_points.constLast();
        const Point &origin = m_points.constFirst();
        const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
        constexpr double kLatScale = 110540.0;
        const QPointF endOnMap((end.longitude - origin.longitude) * lonScale, (end.latitude - origin.latitude) * kLatScale);
        double distanceM = out;
        QPointF previous = endOnMap;
        for (const QPointF &onMap : turnOnMap()) {
            distanceM += std::hypot(onMap.x() - previous.x(), onMap.y() - previous.y());
            previous = onMap;
            course.m_points.append({distanceM, origin.latitude + onMap.y() / kLatScale,
                                    origin.longitude + onMap.x() / lonScale, end.elevationM});
        }
        const double turnM = distanceM - out;
        for (qsizetype index = m_points.size() - 2; index >= 0; --index) {
            Point back = m_points.at(index);
            back.distanceM = 2.0 * out + turnM - back.distanceM;
            course.m_points.append(back);
        }
        course.m_loop = true;
        course.m_upAndBack = true;
        course.m_lapDistanceM = course.m_points.constLast().distanceM;
    }
    course.m_laps = std::max(1, static_cast<int>(std::ceil(minDistanceM / course.m_lapDistanceM)));
    course.findClimbs(m_climbNames);
    return course;
}

RaceCourse RaceCourse::withLaps(int laps) const
{
    if (!m_loop || laps == m_laps)
        return *this;
    RaceCourse course = *this;
    course.m_laps = std::max(1, laps);
    course.findClimbs(m_climbNames);
    return course;
}

void RaceCourse::findClimbs(const QVector<ClimbName> &names)
{
    m_climbNames = names;
    // Over 5 % for 300 m. A hairpin's flatter turn splits a climb; under
    // 500 m of easier road between two steep stretches is still the same climb.
    constexpr double kMinGrade = 0.05;
    constexpr double kMinLengthM = 300.0;
    constexpr double kSameClimbGapM = 500.0;
    QVector<NamedClimb> found;
    for (double from = 0.0; from < m_lapDistanceM;) {
        const auto climb = nextClimb(from, kMinGrade, kMinLengthM, m_lapDistanceM);
        if (!climb || from + climb->startsInM >= m_lapDistanceM)
            break;
        const double start = from + climb->startsInM;
        const double length = std::min(climb->lengthM, m_lapDistanceM - start);
        if (!found.isEmpty() && start - found.constLast().endM() < kSameClimbGapM)
            found.last().lengthM = start + length - found.constLast().startM;
        else
            found.append({QString(), QString(), start, length, 0.0, 1});
        from = start + length + 1.0;
    }
    for (const ClimbName &name : names) {
        if (name.toM <= name.fromM || name.toM > m_lapDistanceM)
            continue;
        found.erase(std::remove_if(found.begin(), found.end(), [&](const NamedClimb &climb) {
                        return climb.startM < name.toM && climb.endM() > name.fromM;
                    }),
                    found.end());
        found.append({QString(), QString(), name.fromM, name.toM - name.fromM, 0.0, 1});
    }
    std::sort(found.begin(), found.end(), [](const NamedClimb &a, const NamedClimb &b) { return a.startM < b.startM; });
    for (NamedClimb &climb : found) {
        climb.grade = (elevationAt(climb.endM()) - elevationAt(climb.startM)) / climb.lengthM;
        const auto named = std::find_if(names.cbegin(), names.cend(), [&](const ClimbName &name) {
            return name.atM >= climb.startM && name.atM <= climb.endM();
        });
        if (named != names.cend()) {
            climb.name = named->name;
            // Its foot and top too: a best only counts on the same stretch
            // of road, so moving either starts the climb's records afresh.
            climb.key = QStringLiteral("%1@%2-%3").arg(named->name).arg(qRound(climb.startM)).arg(qRound(climb.endM()));
        } else {
            climb.name = QCoreApplication::translate("RaceCourse", "Climb at %1 km").arg(climb.startM / 1000.0, 0, 'f', 1);
            climb.key = QStringLiteral("at-%1").arg(qRound(climb.startM / 100.0) * 100);
        }
    }
    m_climbs.clear();
    for (int lap = 1; lap <= m_laps; ++lap) {
        for (NamedClimb climb : std::as_const(found)) {
            climb.startM += (lap - 1) * m_lapDistanceM;
            climb.lap = lap;
            m_climbs.append(climb);
        }
    }
}

double RaceCourse::lapPosition(double raceDistanceM) const
{
    // Before the start of an up-and-back road is still the foot, not the end
    // of the way down (the same road the other way).
    if (raceDistanceM <= 0.0)
        return m_loop && !m_upAndBack
                   ? std::fmod(std::fmod(raceDistanceM, m_lapDistanceM) + m_lapDistanceM, m_lapDistanceM)
                   : 0.0;
    // On a loop the road goes on round past the finish (the line itself
    // still the lap's end).
    if (m_loop) {
        if (std::abs(raceDistanceM - totalDistanceM()) < 1e-6)
            return m_lapDistanceM;
        return std::fmod(raceDistanceM, m_lapDistanceM);
    }
    return std::min(raceDistanceM, m_lapDistanceM);
}

void RaceCourse::roundSharpCorners(const QVector<QPointF> &walls)
{
    // A hairpin: corners turning one way this much in all, close together.
    constexpr double kHairpinTurnDeg = 110.0;
    constexpr double kHairpinSpanM = 60.0;
    constexpr double kBendDeg = 4.0;      // a corner turning less is a straight
    constexpr double kMostShiftM = 6.0;   // the drawn road never further from the mapped line
    constexpr double kClearOfWallsM = 5.6;   // as the mapped road keeps clear of houses
    constexpr double kLongestLeadM = 30.0;
    constexpr int kSamples = 40;
    const qsizetype count = m_points.size();
    if (count < 4)
        return;
    const Point &origin = m_points.constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    constexpr double kLatScale = 110540.0;
    auto mapOf = [&](const Point &point) {
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * kLatScale);
    };
    auto length = [](const QPointF &vector) { return std::hypot(vector.x(), vector.y()); };
    auto cross = [](const QPointF &a, const QPointF &b) { return a.x() * b.y() - a.y() * b.x(); };
    QVector<QPointF> map(count);
    for (qsizetype index = 0; index < count; ++index)
        map[index] = mapOf(m_points.at(index));
    QVector<double> turns(count, 0.0);   // left positive
    for (qsizetype index = 1; index + 1 < count; ++index) {
        const QPointF before = map.at(index) - map.at(index - 1);
        const QPointF after = map.at(index + 1) - map.at(index);
        turns[index] = std::atan2(cross(before, after), QPointF::dotProduct(before, after));
    }
    auto awayFrom = [&](const QPointF &at, const QVector<QPointF> &line) {
        double nearestM = std::numeric_limits<double>::infinity();
        for (qsizetype corner = 0; corner + 1 < line.size(); ++corner) {
            const QPointF segment = line.at(corner + 1) - line.at(corner);
            const double share = std::clamp(QPointF::dotProduct(at - line.at(corner), segment) / std::max(1e-9, QPointF::dotProduct(segment, segment)), 0.0, 1.0);
            nearestM = std::min(nearestM, length(at - (line.at(corner) + segment * share)));
        }
        return nearestM;
    };
    auto tightestM = [&](const std::array<QPointF, kSamples + 1> &curve) {
        double tightest = std::numeric_limits<double>::infinity();
        for (std::size_t at = 1; at + 1 < curve.size(); ++at) {
            const QPointF &a = curve.at(at - 1);
            const QPointF &b = curve.at(at);
            const QPointF &c = curve.at(at + 1);
            const double twiceArea = std::abs(cross(b - a, c - a));
            if (twiceArea > 1e-9)
                tightest = std::min(tightest, length(b - c) * length(a - c) * length(a - b) / (2.0 * twiceArea));
        }
        return tightest;
    };
    QVector<Point> rounded;
    rounded.reserve(count * 2);
    rounded.append(m_points.constFirst());
    qsizetype index = 1;
    while (index + 1 < count) {
        qsizetype last = index;
        double total = turns.at(index);
        if (std::abs(total) >= qDegreesToRadians(kBendDeg))
            while (last + 2 < count && turns.at(last + 1) * total > 0.0 && std::abs(turns.at(last + 1)) >= qDegreesToRadians(kBendDeg)
                   && m_points.at(last + 1).distanceM - m_points.at(index).distanceM <= kHairpinSpanM) {
                ++last;
                total += turns.at(last);
            }
        const Point from = rounded.constLast();   // where the line has got to
        const QPointF fromMap = mapOf(from);
        const double inM = length(map.at(index) - fromMap);
        const double outM = length(map.at(last + 1) - map.at(last));
        if (std::abs(total) < qDegreesToRadians(kHairpinTurnDeg) || inM < 2.0 || outM < 2.0) {
            if (m_points.at(index).distanceM > from.distanceM)
                rounded.append(m_points.at(index));
            ++index;
            continue;
        }
        // A curve leaving the straight in and joining the one out on their
        // headings (a cubic Bezier): of where it may leave and join and how
        // far its handles reach, the widest bend that stays near the map.
        const QPointF inWay = (map.at(index) - fromMap) / inM;
        const QPointF outWay = (map.at(last + 1) - map.at(last)) / outM;
        QVector<QPointF> mapped{fromMap};
        for (qsizetype corner = index; corner <= last + 1; ++corner)
            mapped.append(map.at(corner));
        // The walls near it, which it keeps clear of.
        QRectF around(fromMap, QSizeF(0.0, 0.0));
        for (const QPointF &corner : std::as_const(mapped))
            around = around.united(QRectF(corner, QSizeF(1e-6, 1e-6)));
        around.adjust(-kMostShiftM - kClearOfWallsM, -kMostShiftM - kClearOfWallsM, kMostShiftM + kClearOfWallsM, kMostShiftM + kClearOfWallsM);
        QVector<QPointF> nearWalls;
        for (qsizetype wall = 0; wall + 1 < walls.size(); wall += 2)
            if (around.contains(walls.at(wall)) || around.contains(walls.at(wall + 1)))
                nearWalls << walls.at(wall) << walls.at(wall + 1);
        auto clearOfWalls = [&](const QPointF &at) {
            for (qsizetype wall = 0; wall + 1 < nearWalls.size(); wall += 2) {
                const QPointF segment = nearWalls.at(wall + 1) - nearWalls.at(wall);
                const double share = std::clamp(QPointF::dotProduct(at - nearWalls.at(wall), segment) / std::max(1e-9, QPointF::dotProduct(segment, segment)), 0.0, 1.0);
                if (length(at - (nearWalls.at(wall) + segment * share)) < kClearOfWallsM)
                    return false;
            }
            return true;
        };
        // Nor nearer the route's other legs (the switchbacks above and below)
        // than the mapped line comes: the bank between them is no steeper.
        QVector<QPointF> otherLegs;
        for (qsizetype other = 0; other + 1 < count; ++other) {
            if (m_points.at(other + 1).distanceM > from.distanceM - kHairpinSpanM
                && m_points.at(other).distanceM < m_points.at(last + 1).distanceM + kHairpinSpanM)
                continue;
            if (around.contains(map.at(other)) || around.contains(map.at(other + 1)))
                otherLegs << map.at(other) << map.at(other + 1);
        }
        auto toOtherLegsM = [&](const QPointF &at) {
            double nearestM = std::numeric_limits<double>::infinity();
            for (qsizetype leg = 0; leg + 1 < otherLegs.size(); leg += 2) {
                const QPointF segment = otherLegs.at(leg + 1) - otherLegs.at(leg);
                const double share = std::clamp(QPointF::dotProduct(at - otherLegs.at(leg), segment) / std::max(1e-9, QPointF::dotProduct(segment, segment)), 0.0, 1.0);
                nearestM = std::min(nearestM, length(at - (otherLegs.at(leg) + segment * share)));
            }
            return nearestM;
        };
        double mappedApartM = std::numeric_limits<double>::infinity();
        for (qsizetype corner = 0; corner + 1 < mapped.size(); ++corner)
            for (int step = 0; step <= 10; ++step)
                mappedApartM = std::min(mappedApartM, toOtherLegsM(mapped.at(corner) + (mapped.at(corner + 1) - mapped.at(corner)) * (step / 10.0)));
        double widestM = 0.0;
        std::array<QPointF, kSamples + 1> best{};
        double bestLeaveM = 0.0;
        double bestJoinM = 0.0;
        std::array<QPointF, kSamples + 1> curve{};
        const int mostLeave = static_cast<int>(std::min(inM, kLongestLeadM));
        const int mostJoin = static_cast<int>(std::min(outM, kLongestLeadM));
        auto tryBend = [&](int leave, int join) {
            const auto leaveM = static_cast<double>(leave);
            const auto joinM = static_cast<double>(join);
            const QPointF start = map.at(index) - inWay * leaveM;
            const QPointF end = map.at(last) + outWay * joinM;
            const double chordM = length(end - start);
            for (const double reach : {0.3, 0.45, 0.6, 0.75, 0.9, 1.1, 1.3}) {
                const QPointF startHandle = start + inWay * (reach * std::max(chordM, leaveM));
                const QPointF endHandle = end - outWay * (reach * std::max(chordM, joinM));
                bool near = true;
                for (int sample = 0; sample <= kSamples && near; ++sample) {
                    const double t = static_cast<double>(sample) / kSamples;
                    const double u = 1.0 - t;
                    const QPointF at = start * (u * u * u) + startHandle * (3.0 * u * u * t) + endHandle * (3.0 * u * t * t) + end * (t * t * t);
                    curve.at(static_cast<std::size_t>(sample)) = at;
                    near = awayFrom(at, mapped) <= kMostShiftM && clearOfWalls(at) && toOtherLegsM(at) >= mappedApartM - 0.25;
                }
                if (!near)
                    continue;
                const double radiusM = tightestM(curve);
                if (radiusM > widestM) {
                    widestM = radiusM;
                    best = curve;
                    bestLeaveM = leaveM;
                    bestJoinM = joinM;
                }
            }
        };
        // Every third metre, then each metre round the widest found.
        constexpr int kCoarseM = 3;
        for (int leave = 1; leave <= mostLeave; leave += kCoarseM)
            for (int join = 1; join <= mostJoin; join += kCoarseM)
                tryBend(leave, join);
        if (widestM > 0.0) {
            const int coarseLeave = static_cast<int>(bestLeaveM);
            const int coarseJoin = static_cast<int>(bestJoinM);
            for (int leave = std::max(1, coarseLeave - kCoarseM + 1); leave <= std::min(mostLeave, coarseLeave + kCoarseM - 1); ++leave)
                for (int join = std::max(1, coarseJoin - kCoarseM + 1); join <= std::min(mostJoin, coarseJoin + kCoarseM - 1); ++join)
                    if (leave != coarseLeave || join != coarseJoin)
                        tryBend(leave, join);
        }
        if (widestM <= 0.0) {
            if (m_points.at(index).distanceM > from.distanceM)
                rounded.append(m_points.at(index));
            ++index;
            continue;
        }
        // Along the route as it was, spread by the curve's length.
        const double fromM = m_points.at(index).distanceM - bestLeaveM / inM * (m_points.at(index).distanceM - from.distanceM);
        const double toM = m_points.at(last).distanceM + bestJoinM / outM * (m_points.at(last + 1).distanceM - m_points.at(last).distanceM);
        std::array<double, kSamples + 1> lengths{};
        for (std::size_t at = 1; at < best.size(); ++at)
            lengths.at(at) = lengths.at(at - 1) + length(best.at(at) - best.at(at - 1));
        for (std::size_t at = 0; at < best.size(); ++at) {
            Point point = pointAt(fromM + (toM - fromM) * lengths.at(at) / std::max(1e-9, lengths.back()));
            point.latitude = origin.latitude + best.at(at).y() / kLatScale;
            point.longitude = origin.longitude + best.at(at).x() / lonScale;
            if (point.distanceM > rounded.constLast().distanceM)
                rounded.append(point);
        }
        index = last + 1;
    }
    if (m_points.constLast().distanceM > rounded.constLast().distanceM)
        rounded.append(m_points.constLast());
    m_points = rounded;
}

RaceCourse::Point RaceCourse::pointAt(double raceDistanceM) const
{
    const double position = lapPosition(raceDistanceM);
    const auto after = std::lower_bound(m_points.cbegin(), m_points.cend(), position,
                                        [](const Point &point, double distance) { return point.distanceM < distance; });
    if (after == m_points.cbegin())
        return m_points.constFirst();
    if (after == m_points.cend())
        return m_points.constLast();
    const Point &next = *after;
    const Point &previous = *(after - 1);
    const double t = (position - previous.distanceM) / (next.distanceM - previous.distanceM);
    return {position,
            previous.latitude + t * (next.latitude - previous.latitude),
            previous.longitude + t * (next.longitude - previous.longitude),
            previous.elevationM + t * (next.elevationM - previous.elevationM)};
}

double RaceCourse::gradeAt(double raceDistanceM) const
{
    double from = raceDistanceM - kGradeHalfWindowM;
    double to = raceDistanceM + kGradeHalfWindowM;
    if (!m_loop) {
        from = std::max(0.0, from);
        to = std::min(m_lapDistanceM, to);
    }
    if (to - from < 1.0)
        return 0.0;
    // On a loop, sample across the lap seam with unwrapped distances so the
    // grade just before the line looks at the start of the next lap.
    const double rise = pointAt(to).elevationM - pointAt(from).elevationM;
    return rise / (to - from);
}

std::optional<RaceCourse::Climb> RaceCourse::nextClimb(double raceDistanceM, double minGrade,
                                                       double minLengthM, double lookAheadM) const
{
    const double end = std::min(totalDistanceM(), raceDistanceM + lookAheadM + 5000.0);
    double climbStart = -1.0;
    const int steps = static_cast<int>((end - raceDistanceM) / kClimbScanStepM);
    for (int step = 0; step <= steps; ++step) {
        const double distance = raceDistanceM + step * kClimbScanStepM;
        const bool steep = gradeAt(distance) >= minGrade;
        if (steep && climbStart < 0.0) {
            if (distance - raceDistanceM > lookAheadM)
                return std::nullopt;
            climbStart = distance;
        }
        if (!steep && climbStart >= 0.0) {
            const double length = distance - climbStart;
            if (length >= minLengthM) {
                const double rise = elevationAt(distance) - elevationAt(climbStart);
                return Climb{climbStart - raceDistanceM, length, rise / length};
            }
            climbStart = -1.0;
        }
    }
    if (climbStart >= 0.0 && end - climbStart >= minLengthM) {
        const double rise = elevationAt(end) - elevationAt(climbStart);
        return Climb{climbStart - raceDistanceM, end - climbStart, rise / (end - climbStart)};
    }
    return std::nullopt;
}
