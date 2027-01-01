#ifndef COURSERECORDS_H
#define COURSERECORDS_H

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

/// Your bests on one course, kept between rides: the fastest finish for
/// each number of laps (and the fastest time trial, ridden alone with no draft), and
/// the fastest time up each climb with the whole climb, to come back as a ghost.
class CourseRecords
{
public:
    struct Ride {
        double seconds = 0.0;
        QDateTime date;
        double lapDistanceM = 0.0;   // to spot a ride on an older version of the road
        QVector<float> track;        // race distance at each second
        int laps = 0;                // of a loop; 0: from the track (an older record)
    };
    struct Climb {
        double seconds = 0.0;
        QDateTime date;
        double lengthM = 0.0;     // to spot a time on an older version of the road
        QVector<float> track;     // metres from the foot at each second
    };

    /// Your records on \a courseId; empty when you have none yet.
    static CourseRecords load(const QString &courseId);
    bool save() const;

    QString courseId() const { return m_courseId; }
    bool hasRides() const { return !m_bests.isEmpty(); }
    /// The best ride of \a laps laps, if it was ridden on this version of the road.
    std::optional<Ride> bestOn(double lapDistanceM, int laps = 1) const;
    std::optional<Ride> bestTimeTrialOn(double lapDistanceM, int laps = 1) const;
    std::optional<Climb> climb(const QString &key) const;
    /// The best up \a key, if ridden on a climb of this length (the same road).
    std::optional<Climb> climbOn(const QString &key, double lengthM) const;

    /// Keeps \a ride if it is faster than the best (or the first). Returns
    /// whether it became the best.
    bool offerRide(const Ride &ride);
    bool offerTimeTrial(const Ride &ride);
    /// Same for a time up the climb \a key.
    bool offerClimb(const QString &key, const Climb &climb);

    /// A time that came from another computer: kept if it is better than ours.
    bool mergeRide(const Ride &ride);
    bool mergeTimeTrial(const Ride &ride);
    bool mergeClimb(const QString &key, const Climb &climb);
    const QHash<int, Ride> &rides() const { return m_bests; }   // by laps
    const QHash<int, Ride> &timeTrials() const { return m_timeTrials; }
    const QHash<QString, Climb> &climbs() const { return m_climbs; }

    /// Is \a a the one to keep: faster, or later on a road that changed. The same rule as workers/rider-data.
    static bool isBetter(const Ride &a, const Ride &b);
    static bool isBetter(const Climb &a, const Climb &b);

    /// The courses you have records on.
    static QStringList courses();
    static QString directory();
    static void setDirectoryForTesting(const QString &directory);

private:
    QString m_courseId;
    QHash<int, Ride> m_bests;        // by laps
    QHash<int, Ride> m_timeTrials;   // by laps
    QHash<QString, Climb> m_climbs;
};

#endif // COURSERECORDS_H
