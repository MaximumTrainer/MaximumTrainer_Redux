#include "climbsplits.h"

#include <algorithm>
#include <cmath>

#include "courserecords.h"
#include "racesimulation.h"

namespace {
constexpr double kSplitM = 1000.0;
constexpr double kShortestLastM = 300.0;
} // namespace

QVector<double> ClimbSplits::boundaries(double lengthM)
{
    const int whole = std::max(0, static_cast<int>(std::floor((lengthM - kShortestLastM) / kSplitM)));
    QVector<double> at{0.0};
    for (int kilometre = 1; kilometre <= whole; ++kilometre)
        at.append(kilometre * kSplitM);
    at.append(lengthM);
    return at;
}

std::optional<double> ClimbSplits::secondsAt(const QVector<float> &track, double totalSeconds, double lengthM, double atM)
{
    if (atM <= 0.0)
        return 0.0;
    if (atM >= lengthM)
        return totalSeconds;
    const auto passed = std::lower_bound(track.cbegin(), track.cend(), static_cast<float>(atM));
    if (passed == track.cbegin())
        return std::nullopt;
    const auto second = static_cast<double>(passed - track.cbegin());
    const double before = static_cast<double>(*(passed - 1));
    // After the last whole second the track ends at the top.
    const double after = passed == track.cend() ? lengthM : static_cast<double>(*passed);
    const double lastsSec = passed == track.cend() ? std::max(0.0, totalSeconds - (second - 1.0)) : 1.0;
    return second - 1.0 + (after > before ? (atM - before) / (after - before) : 1.0) * lastsSec;
}

void ClimbSplits::begin(const RaceSimulation &race, const CourseRecords *records, int climb)
{
    clear();
    m_climb = climb;
    const RaceCourse::NamedClimb &named = race.course().climbs().at(climb);
    if (named.lengthM < kShortestClimbM)
        return;
    const auto best = records ? records->climbOn(named.key, named.lengthM) : std::nullopt;
    const QVector<double> at = boundaries(named.lengthM);
    for (qsizetype index = 0; index + 1 < at.size(); ++index) {
        Split split;
        split.fromM = at.at(index);
        split.toM = at.at(index + 1);
        split.grade = (race.course().elevationAt(named.startM + split.toM) - race.course().elevationAt(named.startM + split.fromM))
            / (split.toM - split.fromM);
        if (best) {
            const auto from = secondsAt(best->track, best->seconds, named.lengthM, split.fromM);
            const auto to = secondsAt(best->track, best->seconds, named.lengthM, split.toM);
            if (from && to && *to > *from)
                split.bestSeconds = *to - *from;
        }
        m_splits.append(split);
    }
    m_current = 0;
}

void ClimbSplits::ride(double toM, double toSec, double watts, int heartRateBpm)
{
    while (m_current >= 0) {
        Split &split = m_splits[m_current];
        const bool passes = toM >= split.toM;
        const double share = passes && toM > m_atM ? std::clamp((split.toM - m_atM) / (toM - m_atM), 0.0, 1.0) : 1.0;
        const double untilSec = m_atSec + (toSec - m_atSec) * share;
        const double lastedSec = std::max(0.0, untilSec - m_atSec);
        split.seconds += lastedSec;
        split.wattSeconds += watts * lastedSec;
        split.timedSec += lastedSec;
        if (heartRateBpm > 0) {
            split.beatSeconds += heartRateBpm * lastedSec;
            split.beatSec += lastedSec;
        }
        m_atSec = untilSec;
        m_atM = passes ? split.toM : toM;
        if (!passes)
            return;
        split.done = true;
        m_current = m_current + 1 < m_splits.size() ? m_current + 1 : -1;
    }
}

void ClimbSplits::step(const RaceSimulation &race, const CourseRecords *records, int heartRateBpm)
{
    const std::optional<RaceSimulation::OnClimb> on = race.onClimb();
    if (on && on->climb != m_climb) {
        begin(race, records, on->climb);
        m_startedAtSec = on->startedAtSec;
    }
    if (m_current < 0 || m_climb < 0)
        return;
    const double footM = race.course().climbs().at(m_climb).startM;
    const double atM = std::max(m_atM, race.you().distanceM - footM);
    const double atSec = std::max(m_atSec, race.elapsedSec() - m_startedAtSec);
    ride(atM, atSec, race.you().powerW, heartRateBpm);
}
