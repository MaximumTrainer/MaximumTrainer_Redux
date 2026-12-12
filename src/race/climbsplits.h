#ifndef CLIMBSPLITS_H
#define CLIMBSPLITS_H

#include <QVector>

#include <optional>

class CourseRecords;
class RaceSimulation;

/// A long climb kilometre by kilometre: how steep each is, and once ridden
/// its time, average power and heart rate, next to your best ride's time
/// over the same kilometre. Follows the climb you are on.
class ClimbSplits
{
public:
    struct Split {
        double fromM = 0.0;   // from the foot
        double toM = 0.0;
        double grade = 0.0;   // 0.08 = 8 %
        double seconds = 0.0;   // so far, on the one you are riding
        bool done = false;
        std::optional<double> bestSeconds;
        int averageWatts() const { return timedSec > 0.0 ? qRound(wattSeconds / timedSec) : 0; }
        int averageBpm() const { return beatSec > 0.0 ? qRound(beatSeconds / beatSec) : 0; }   // 0 without a sensor

        double wattSeconds = 0.0;
        double timedSec = 0.0;
        double beatSeconds = 0.0;
        double beatSec = 0.0;
    };

    /// A climb shorter than this is one effort: no splits.
    static constexpr double kShortestClimbM = 2000.0;

    /// Your progress, each frame: takes up the climb you are on, splits it,
    /// and closes the last kilometre at the top.
    void step(const RaceSimulation &race, const CourseRecords *records, int heartRateBpm);
    void clear() { *this = ClimbSplits(); }

    /// Empty off the climbs and on a short one; after the top, until the next
    /// climb, as you rode it.
    const QVector<Split> &splits() const { return m_splits; }
    /// The split you are riding, -1 before and after the climb.
    int current() const { return m_current; }

    /// Where a climb of \a lengthM is split: each kilometre, the last one
    /// taking what is left when that is too short to time.
    static QVector<double> boundaries(double lengthM);
    /// When \a track (metres at each second) passed \a atM, nothing if it never did.
    static std::optional<double> secondsAt(const QVector<float> &track, double totalSeconds, double lengthM, double atM);

private:
    void begin(const RaceSimulation &race, const CourseRecords *records, int climb);
    void ride(double toM, double toSec, double watts, int heartRateBpm);

    QVector<Split> m_splits;
    int m_climb = -1;
    int m_current = -1;
    double m_startedAtSec = 0.0;
    double m_atM = 0.0;      // from the foot, as of the last step
    double m_atSec = 0.0;    // since the foot
};

#endif // CLIMBSPLITS_H
