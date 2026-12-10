#include "racecourse.h"

#include <QtMath>
#include <cmath>

#include "racescenery.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cmath>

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
    if (auto surroundings = RaceScenery::Surroundings::fromJson(object.value(QStringLiteral("scenery")).toObject())) {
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
        surroundings->placeShopfronts(road);
        surroundings->keepRoadDry(road);
        surroundings->fitToRoad(roadAndEdges, roadAndEdgeHeights);
        surroundings->benchRoad(road, roadHeights);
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

RaceCourse RaceCourse::endless(double minDistanceM) const
{
    RaceCourse course = *this;
    if (!m_loop) {
        const double out = m_lapDistanceM;
        for (qsizetype index = m_points.size() - 2; index >= 0; --index) {
            Point back = m_points.at(index);
            back.distanceM = 2.0 * out - back.distanceM;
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
