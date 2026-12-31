#include "racecourse.h"

#include <QtMath>
#include <cmath>

#include "racephysics.h"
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
    for (const auto &value : object.value(QStringLiteral("surfaces")).toArray()) {
        const QJsonObject stretch = value.toObject();
        if (stretch.value(QStringLiteral("type")).toString() == QLatin1String("cobbles"))
            course.m_surfaces.append({Surface::Cobbles, stretch.value(QStringLiteral("fromM")).toDouble(),
                                      stretch.value(QStringLiteral("toM")).toDouble()});
    }
    for (const auto &value : object.value(QStringLiteral("tunnels")).toArray())
        course.m_tunnels.append({value.toObject().value(QStringLiteral("fromM")).toDouble(), value.toObject().value(QStringLiteral("toM")).toDouble()});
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
    }
    if (!course.m_loop) {
        const Point &end = course.m_points.constLast();
        for (const auto &value : object.value(QStringLiteral("onward")).toArray()) {
            const QJsonArray row = value.toArray();
            const double pastEndM = row.at(0).toDouble();
            if (row.size() < 4 || pastEndM <= course.onwardM())
                continue;
            if (course.m_onward.isEmpty())
                course.m_onward.append({0.0, end.latitude, end.longitude, end.elevationM});
            course.m_onward.append({pastEndM, row.at(1).toDouble(), row.at(2).toDouble(), row.at(3).toDouble()});
        }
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
        // Its edges too, at the road's height: on a hillside the ground at
        // the uphill edge rose over the asphalt.
        constexpr double kEdgeM = 4.0;
        const int onwardSamples = static_cast<int>(course.onwardM() / kRoadSampleM);
        for (int sample = 1; sample <= onwardSamples; ++sample) {
            const Point point = course.onwardAt(sample * kRoadSampleM);
            road.append(QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * kMetresPerDegreeLat));
            roadHeights.append(point.elevationM);
        }
        QVector<RaceScenery::Surroundings::Tunnel> tunnels;
        const qsizetype behindStart = road.size() - (samples + 1) - onwardSamples;
        auto covered = [&](qsizetype index) {
            return std::any_of(course.m_tunnels.cbegin(), course.m_tunnels.cend(), [&](const TunnelStretch &tunnel) {
                const double alongM = static_cast<double>(index - behindStart) * kRoadSampleM;
                return alongM >= tunnel.fromM && alongM <= tunnel.toM;
            });
        };
        const qsizetype centreCount = road.size();
        QVector<QPointF> roadAndEdges;
        QVector<double> roadAndEdgeHeights;
        for (qsizetype index = 0; index < centreCount; ++index) {
            if (!covered(index)) {
                roadAndEdges.append(road.at(index));
                roadAndEdgeHeights.append(roadHeights.at(index));
                continue;
            }
            if (index == 0 || !covered(index - 1))
                tunnels.append(RaceScenery::Surroundings::Tunnel{{}, {}, static_cast<double>(index - behindStart) * kRoadSampleM});
            tunnels.last().line.append(road.at(index));
            tunnels.last().levelM.append(roadHeights.at(index));
        }
        surroundings->setTunnels(tunnels);
        for (qsizetype index = 0; index < centreCount; ++index) {
            const QPointF along = road.at(std::min(index + 1, centreCount - 1)) - road.at(std::max<qsizetype>(index - 1, 0));
            const double length = std::hypot(along.x(), along.y());
            if (length < 0.01 || covered(index))
                continue;
            const QPointF across(along.y() / length * kEdgeM, -along.x() / length * kEdgeM);
            for (const QPointF &edge : {road.at(index) + across, road.at(index) - across}) {
                roadAndEdges.append(edge);
                roadAndEdgeHeights.append(roadHeights.at(index));
            }
        }
        surroundings->shapeChurches(road);
        if (course.onWater()) {
            // The boats sit on the water as the scenery has it: the course
            // takes its level, rather than the land being shaped to a road.
            std::vector<double> levels;
            for (qsizetype index = 0; index < road.size(); index += 25)
                levels.push_back(surroundings->heightAt(road.at(index)));
            const auto middle = levels.begin() + static_cast<std::ptrdiff_t>(levels.size() / 2);
            std::nth_element(levels.begin(), middle, levels.end());
            surroundings->stillWater(road, *middle);
            surroundings->hideSharedWalls();
            for (Point &point : course.m_points)
                point.elevationM = *middle;
        } else {
            surroundings->keepRoadDry(road);
            surroundings->fitToRoad(roadAndEdges, roadAndEdgeHeights);
            surroundings->raiseHillsOverCuttings(road, roadHeights, behindStart, kRoadSampleM);
            surroundings->benchRoad(road, roadHeights);
            // Once each house stands on its ground: a neighbour down the slope hides less.
            surroundings->hideSharedWalls();
            surroundings->placeShopfronts(road);
        }
        course.m_surroundings = std::make_shared<const RaceScenery::Surroundings>(*surroundings);
    }
    QVector<ClimbName> names;
    for (const auto &value : object.value(QStringLiteral("climbs")).toArray()) {
        const QJsonObject climb = value.toObject();
        names.append({climb.value(QStringLiteral("name")).toString(), climb.value(QStringLiteral("atM")).toDouble(),
                      climb.value(QStringLiteral("fromM")).toDouble(), climb.value(QStringLiteral("toM")).toDouble(), climb.value(QStringLiteral("party")).toBool()});
    }
    course.findClimbs(names);
    course.layRoadSections();
    return course;
}

QVector<qsizetype> RaceCourse::otherPasses(double meetM) const
{
    const qsizetype count = m_points.size();
    const Point &origin = m_points.constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    QVector<QPointF> map(count);
    for (qsizetype index = 0; index < count; ++index)
        map[index] = QPointF((m_points.at(index).longitude - origin.longitude) * lonScale,
                             (m_points.at(index).latitude - origin.latitude) * 110540.0);
    // Another pass: further along the road than the straight line between
    // them plus a bend allows.
    QVector<qsizetype> partner(count, -1);
    for (qsizetype a = 0; a < count; ++a) {
        double best = meetM;
        for (qsizetype b = 0; b < count; ++b) {
            const QPointF gap = map.at(a) - map.at(b);
            const double apart = std::hypot(gap.x(), gap.y());
            if (apart < best && alongBetween(a, b) > 3.0 * apart + 60.0) {
                best = apart;
                partner[a] = b;
            }
        }
    }
    return partner;
}

double RaceCourse::alongBetween(qsizetype a, qsizetype b) const
{
    const double apart = std::abs(m_points.at(a).distanceM - m_points.at(b).distanceM);
    return m_loop ? std::min(apart, m_lapDistanceM - apart) : apart;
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
    const QVector<qsizetype> partner = otherPasses(kMeetM);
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
                const double along = alongBetween(a, c);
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

void RaceCourse::layRoadSections()
{
    // The same on every computer: each roll from the course's name and what it is for.
    auto roll = [this](quint32 index, quint32 salt) {
        quint32 seed = 2166136261U;
        for (const QChar letter : m_id)
            seed = (seed ^ letter.unicode()) * 16777619U;
        for (const quint32 part : {index, salt}) {
            seed = (seed ^ part) * 16777619U;
            seed ^= seed >> 15U;
            seed *= 2246822519U;
            seed ^= seed >> 13U;
        }
        return static_cast<double>(seed % 10000U) / 10000.0;
    };
    constexpr double kShortestM = 150.0;
    constexpr double kLongestM = 1000.0;
    constexpr double kLongestOldM = 700.0;
    // Dealt four at a time in a shuffled order, so a short lap gets its share of each.
    std::array<Wear, 4> hand{};
    double from = 0.0;
    for (quint32 index = 0; from < m_lapDistanceM; ++index) {
        const quint32 card = index % 4;
        if (card == 0) {
            hand = {Wear::New, Wear::Good, Wear::Good, Wear::Old};
            for (quint32 left = 3; left > 0; --left)
                std::swap(hand.at(left), hand.at(static_cast<std::size_t>(roll(index + left, 1) * (left + 1))));
        }
        const Wear wear = hand.at(card);
        double to = from + kShortestM + ((wear == Wear::Old ? kLongestOldM : kLongestM) - kShortestM) * std::pow(roll(index, 2), 1.7);
        if (m_lapDistanceM - to < kShortestM)
            to = m_lapDistanceM;
        const double lightest = wear == Wear::New ? 0.72 : wear == Wear::Good ? 0.95 : 1.12;
        m_roadSections.append({from, to, wear, lightest + 0.1 * roll(index, 3)});
        from = to;
    }
    // One change of road at a time: a joint close to cobbles goes under them.
    constexpr double kNearCobblesM = 140.0;   // under kShortestM, so no section turns inside out
    constexpr double kUnderM = 10.0;
    for (const SurfaceStretch &stretch : std::as_const(m_surfaces))
        for (qsizetype index = 1; index < m_roadSections.size(); ++index) {
            double &jointM = m_roadSections[index].fromM;
            if (jointM > stretch.fromM - kNearCobblesM && jointM < stretch.fromM + kUnderM)
                jointM = stretch.fromM + kUnderM;
            else if (jointM > stretch.toM - kUnderM && jointM < stretch.toM + kNearCobblesM)
                jointM = stretch.toM - kUnderM;
            m_roadSections[index - 1].toM = jointM;
        }
    // Where the route crosses itself or takes a street twice both passes are
    // drawn over each other: the same plain road there.
    constexpr double kMeetM = 16.0;
    const QVector<qsizetype> partner = otherPasses(kMeetM);
    const RoadSection plain;
    auto section = m_roadSections.begin();
    for (qsizetype index = 0; index < m_points.size(); ++index) {
        while (section + 1 != m_roadSections.end() && m_points.at(index).distanceM >= section->toM)
            ++section;
        if (partner.at(index) >= 0) {
            section->wear = plain.wear;
            section->shade = plain.shade;
        }
    }
    // No joint at the start line: the lap ends on the section it starts on.
    if (m_loop) {
        RoadSection &last = m_roadSections.last();
        last.wear = m_roadSections.constFirst().wear;
        last.shade = m_roadSections.constFirst().shade;
    }

    quint32 repair = 0;
    for (const RoadSection &laid : std::as_const(m_roadSections)) {
        if (laid.wear == Wear::New || laid.sameAs(plain))
            continue;
        const double everyM = laid.wear == Wear::Old ? 45.0 : 260.0;
        double at = laid.fromM + everyM * roll(repair, 4);
        while (at < laid.toM) {
            ++repair;
            const double kind = roll(repair, 5);
            RoadRepair cut;
            cut.fromM = at;
            if (kind < 0.2) {   // a trench along the road, for a pipe
                cut.toM = at + 12.0 + 25.0 * roll(repair, 6);
                cut.leftM = 0.9 + 1.4 * roll(repair, 7);
                cut.rightM = cut.leftM + 0.6;
            } else if (kind < 0.35) {   // one across half of it
                cut.toM = at + 0.7;
                cut.leftM = 0.12;
                cut.rightM = 3.25;
            } else {
                cut.toM = at + 1.0 + 2.6 * roll(repair, 6);
                cut.leftM = 0.2 + 1.8 * roll(repair, 7);
                cut.rightM = cut.leftM + 0.7 + 0.6 * roll(repair, 8);
            }
            if (roll(repair, 9) < 0.5)
                cut = {cut.fromM, cut.toM, -cut.rightM, -cut.leftM};
            const bool onCobbles = std::any_of(m_surfaces.cbegin(), m_surfaces.cend(), [&](const SurfaceStretch &stretch) {
                return cut.fromM < stretch.toM && cut.toM > stretch.fromM;
            });
            if (cut.toM < laid.toM && !onCobbles)
                m_roadRepairs.append(cut);
            at = cut.toM + everyM * (0.3 + 1.4 * roll(repair, 10));
        }
    }
}

const RaceCourse::RoadSection &RaceCourse::roadSectionAt(double raceDistanceM) const
{
    const double position = lapPosition(raceDistanceM);
    const auto after = std::upper_bound(m_roadSections.cbegin() + 1, m_roadSections.cend(), position,
                                        [](double atM, const RoadSection &section) { return atM < section.fromM; });
    return *(after - 1);
}

std::optional<RaceCourse> RaceCourse::fromFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    return fromJson(file.readAll());
}

RaceCourse::RoadPlace RaceCourse::placeOnRoad(double raceDistanceM) const
{
    if (m_loop && !m_upAndBack)
        return {lapPosition(raceDistanceM), false};
    const double outM = m_upAndBack ? m_lapDistanceM / 2.0 : m_lapDistanceM;
    if (raceDistanceM <= outM)
        return {raceDistanceM, false};
    const double intoLapM = std::fmod(raceDistanceM, 2.0 * outM);
    return intoLapM <= outM ? RoadPlace{intoLapM, false} : RoadPlace{2.0 * outM - intoLapM, true};
}

RaceCourse::Point RaceCourse::onwardAt(double pastEndM) const
{
    if (m_onward.isEmpty())
        return pointAt(m_upAndBack ? m_lapDistanceM / 2.0 : m_lapDistanceM);
    const double atM = std::clamp(pastEndM, 0.0, onwardM());
    const auto after = std::lower_bound(m_onward.cbegin() + 1, m_onward.cend() - 1, atM,
                                        [](const Point &point, double distance) { return point.distanceM < distance; });
    const Point &next = *after;
    const Point &previous = *(after - 1);
    const double t = (atM - previous.distanceM) / (next.distanceM - previous.distanceM);
    return {atM, previous.latitude + t * (next.latitude - previous.latitude), previous.longitude + t * (next.longitude - previous.longitude),
            previous.elevationM + t * (next.elevationM - previous.elevationM)};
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
        for (qsizetype index = m_surfaces.size() - 1; index >= 0; --index) {
            const SurfaceStretch &stretch = m_surfaces.at(index);
            course.m_surfaces.append({stretch.surface, 2.0 * out - stretch.toM, 2.0 * out - stretch.fromM});
        }
        for (const TunnelStretch &tunnel : m_tunnels)
            course.m_tunnels.append({2.0 * out - tunnel.toM, 2.0 * out - tunnel.fromM});
        for (auto section = m_roadSections.crbegin(); section != m_roadSections.crend(); ++section)
            course.m_roadSections.append({2.0 * out - section->toM, 2.0 * out - section->fromM, section->wear, section->shade});
        for (auto repair = m_roadRepairs.crbegin(); repair != m_roadRepairs.crend(); ++repair)
            course.m_roadRepairs.append({2.0 * out - repair->toM, 2.0 * out - repair->fromM, -repair->rightM, -repair->leftM});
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
            climb.party = named->party;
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
    findClimbParties();
}

void RaceCourse::findClimbParties()
{
    // Two up a mountain; else one, on the last real climb, and one where the course asks for it. Only the first lap's.
    constexpr double kMountainM = 300.0;
    constexpr double kRealClimbM = 100.0;
    constexpr double kLongM = 100.0;
    constexpr double kStepM = 20.0;
    // Clear of the barriers at the start and up to the finish.
    constexpr double kAfterStartM = 60.0;
    constexpr double kBeforeLineM = 160.0;
    m_climbParties.clear();
    auto gainM = [](const NamedClimb &climb) { return climb.lengthM * climb.grade; };
    const NamedClimb *chosen = nullptr;
    for (const NamedClimb &climb : std::as_const(m_climbs))
        if (climb.lap == 1 && gainM(climb) >= kRealClimbM && (!chosen || gainM(climb) >= kMountainM || gainM(*chosen) < kMountainM))
            chosen = &climb;
    auto addTo = [&](const NamedClimb &climb, int count) {
        const double shareM = climb.lengthM / count;
        for (int part = 0; part < count; ++part) {
            const double from = std::max(climb.startM + (part + 0.2) * shareM, kAfterStartM);   // well apart
            const double to = std::min(climb.startM + (part + 0.95) * shareM, (m_loop ? m_lapDistanceM : totalDistanceM()) - kBeforeLineM) - kLongM;
            double steepest = 0.0;
            double best = from;
            for (int step = 0; from + step * kStepM <= to; ++step) {
                const double at = from + step * kStepM;
                const double grade = (elevationAt(at + kLongM) - elevationAt(at)) / kLongM;
                if (grade > steepest) {
                    steepest = grade;
                    best = at;
                }
            }
            if (steepest > 0.0)
                m_climbParties.append({best, best + kLongM});
        }
    };
    if (chosen)
        addTo(*chosen, gainM(*chosen) >= kMountainM ? 2 : 1);
    for (const NamedClimb &climb : std::as_const(m_climbs))
        if (climb.party && climb.lap == 1 && &climb != chosen)
            addTo(climb, 1);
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
    // A corner sharp enough for the drawn road to fold over itself; a hairpin turns this much in all, its corners close together.
    constexpr double kCornerTurnDeg = 60.0;
    constexpr double kHairpinTurnDeg = 110.0;
    constexpr double kHairpinSpanM = 60.0;
    constexpr double kBendDeg = 4.0;      // a corner turning less is a straight
    constexpr double kMostShiftM = 6.0;   // the drawn road never further from the mapped line
    constexpr double kMostCornerShiftM = 2.5;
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
        double sharpest = std::abs(total);
        if (std::abs(total) >= qDegreesToRadians(kBendDeg))
            while (last + 2 < count && turns.at(last + 1) * total > 0.0 && std::abs(turns.at(last + 1)) >= qDegreesToRadians(kBendDeg)
                   && m_points.at(last + 1).distanceM - m_points.at(index).distanceM <= kHairpinSpanM) {
                ++last;
                total += turns.at(last);
                sharpest = std::max(sharpest, std::abs(turns.at(last)));
            }
        const Point from = rounded.constLast();   // where the line has got to
        const QPointF fromMap = mapOf(from);
        const double inM = length(map.at(index) - fromMap);
        // The straight out: past a point or two set close after the corner, or the curve had no room to open out in.
        constexpr double kShortM = 12.0;
        constexpr double kNearlyStraightDeg = 20.0;
        qsizetype beyond = last + 1;
        while (beyond + 1 < count && length(map.at(beyond) - map.at(last)) < kShortM && std::abs(turns.at(beyond)) < qDegreesToRadians(kNearlyStraightDeg))
            ++beyond;
        const double outM = length(map.at(beyond) - map.at(last));
        const bool hairpin = std::abs(total) >= qDegreesToRadians(kHairpinTurnDeg);
        if ((!hairpin && sharpest < qDegreesToRadians(kCornerTurnDeg)) || inM < 2.0 || outM < 2.0) {
            if (m_points.at(index).distanceM > from.distanceM)
                rounded.append(m_points.at(index));
            ++index;
            continue;
        }
        // A curve leaving the straight in and joining the one out on their
        // headings (a cubic Bezier): of where it may leave and join and how
        // far its handles reach, the widest bend that stays near the map.
        const double mostShiftM = hairpin ? kMostShiftM : kMostCornerShiftM;
        const QPointF inWay = (map.at(index) - fromMap) / inM;
        const QPointF outWay = (map.at(beyond) - map.at(last)) / outM;
        QVector<QPointF> mapped{fromMap};
        for (qsizetype corner = index; corner <= beyond; ++corner)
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
        auto toWallsM = [&](const QPointF &at) {
            double nearestM = std::numeric_limits<double>::infinity();
            for (qsizetype wall = 0; wall + 1 < nearWalls.size(); wall += 2) {
                const QPointF segment = nearWalls.at(wall + 1) - nearWalls.at(wall);
                const double share = std::clamp(QPointF::dotProduct(at - nearWalls.at(wall), segment) / std::max(1e-9, QPointF::dotProduct(segment, segment)), 0.0, 1.0);
                nearestM = std::min(nearestM, length(at - (nearWalls.at(wall) + segment * share)));
            }
            return nearestM;
        };
        // Nor nearer the route's other legs (the switchbacks above and below)
        // than the mapped line comes: the bank between them is no steeper.
        QVector<QPointF> otherLegs;
        for (qsizetype other = 0; other + 1 < count; ++other) {
            if (m_points.at(other + 1).distanceM > from.distanceM - kHairpinSpanM
                && m_points.at(other).distanceM < m_points.at(beyond).distanceM + kHairpinSpanM)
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
        double wallsApartM = kClearOfWallsM;   // or as near as the mapped line passes them
        for (qsizetype corner = 0; corner + 1 < mapped.size(); ++corner)
            for (int step = 0; step <= 10; ++step) {
                const QPointF at = mapped.at(corner) + (mapped.at(corner + 1) - mapped.at(corner)) * (step / 10.0);
                mappedApartM = std::min(mappedApartM, toOtherLegsM(at));
                wallsApartM = std::min(wallsApartM, toWallsM(at));
            }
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
                    near = awayFrom(at, mapped) <= mostShiftM && toWallsM(at) >= wallsApartM && toOtherLegsM(at) >= mappedApartM - 0.25;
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
        const double toM = m_points.at(last).distanceM + bestJoinM / outM * (m_points.at(beyond).distanceM - m_points.at(last).distanceM);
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
        index = beyond;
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

double RaceCourse::crowdAt(double raceDistanceM) const
{
    auto ramp = [](double value, double from, double to) { return std::clamp((value - from) / (to - from), 0.0, 1.0); };
    const double finishLine = totalDistanceM();
    double density = 0.0;
    if (m_loop && raceDistanceM > 0.0) {
        const double intoLap = std::fmod(raceDistanceM, m_lapDistanceM);
        if (intoLap > m_lapDistanceM - 60.0 || intoLap < 20.0)
            density = 0.45;
        if (m_climbs.isEmpty() && !onWater()) {
            constexpr std::array<double, 2> kParkGroupShares{0.32, 0.68};
            constexpr double kParkGroupHalfM = 12.0;
            for (const double share : kParkGroupShares)
                if (std::abs(intoLap - share * m_lapDistanceM) < kParkGroupHalfM)
                    density = std::max(density, 0.4);
        }
    }
    if (raceDistanceM > finishLine - 400.0 && raceDistanceM < finishLine + 30.0)
        density = std::max(density, 0.35 + 0.6 * ramp(raceDistanceM, finishLine - 400.0, finishLine - 50.0));
    if (raceDistanceM > -20.0 && raceDistanceM < 40.0)
        density = std::max(density, 0.5);
    for (const NamedClimb &climb : m_climbs) {
        const double top = climb.endM();
        if (raceDistanceM > top - 500.0 && raceDistanceM < top + 30.0)
            density = std::max(density, 0.15 + 0.65 * ramp(raceDistanceM, top - 500.0, top - 40.0));
        if (std::abs(raceDistanceM - climb.startM) < 30.0)
            density = std::max(density, 0.35);
        if (raceDistanceM > climb.startM && raceDistanceM < top && gradeAt(raceDistanceM) >= 0.07)
            density = std::max(density, 0.08);
    }
    constexpr double kClearOfTunnelM = 40.0;
    if (inTunnel(raceDistanceM, kClearOfTunnelM))
        return 0.0;
    for (const ClimbParty &party : m_climbParties)
        if (raceDistanceM > party.fromM && raceDistanceM < party.toM)
            density = std::max(density, 0.7);
    return density;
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

RaceCourse::Surface RaceCourse::surfaceAt(double raceDistanceM) const
{
    if (m_surfaces.isEmpty())
        return Surface::Asphalt;
    const double position = lapPosition(raceDistanceM);
    for (const SurfaceStretch &stretch : m_surfaces)
        if (position >= stretch.fromM && position < stretch.toM)
            return stretch.surface;
    return Surface::Asphalt;
}

bool RaceCourse::inTunnel(double raceDistanceM, double marginM) const
{
    const double position = m_tunnels.isEmpty() ? 0.0 : lapPosition(raceDistanceM);
    return std::any_of(m_tunnels.cbegin(), m_tunnels.cend(), [&](const TunnelStretch &tunnel) {
        return position >= tunnel.fromM - marginM && position <= tunnel.toM + marginM;
    });
}

double RaceCourse::rollingResistanceAt(double raceDistanceM) const
{
    return surfaceAt(raceDistanceM) == Surface::Cobbles ? RacePhysics::kCobblesCrr : CyclingPhysics::kCrr;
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
