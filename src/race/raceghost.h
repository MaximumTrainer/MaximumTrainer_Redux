#ifndef RACEGHOST_H
#define RACEGHOST_H

#include <QVector>

#include <optional>

/// A ride replayed: where a rider was at each second of a race, to race
/// against (your best ride on a course comes back as a ghost).
class RaceGhost
{
public:
    /// \a distanceAtSecond[i] is the race distance at second i; the ride
    /// crossed the line at \a finishSec, at \a finishDistanceM.
    RaceGhost(QVector<float> distanceAtSecond, double finishSec, double finishDistanceM);

    double finishSec() const { return m_finishSec; }
    const QVector<float> &track() const { return m_track; }
    bool isValid() const { return m_track.size() >= 2 && m_finishSec > 0.0; }

    /// Where the ghost is \a raceSec into the race (at the line once finished).
    double distanceAt(double raceSec) const;
    /// When the ghost was at \a distanceM; nothing before its start.
    std::optional<double> timeAt(double distanceM) const;

private:
    QVector<float> m_track;
    double m_finishSec = 0.0;
    double m_finishDistanceM = 0.0;
};

#endif // RACEGHOST_H
