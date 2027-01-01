#ifndef RACEBOT_H
#define RACEBOT_H

#include <QRandomGenerator>
#include <QString>
#include <QVector>

#include "ridershape.h"

/// A computer rider. It holds a W/kg target and rides a little like a person:
/// its power wanders by about +/-5 % over tens of seconds and it soft-pedals
/// downhill. It does not push harder on climbs, so a 3.0 W/kg bot is one you
/// can follow at 3.0 W/kg all the way up.
class RaceBot
{
public:
    RaceBot(QString name, double wattsPerKg, double massKg, quint32 seed);

    QString name() const { return m_name; }
    double wattsPerKg() const { return m_wattsPerKg; }
    /// The body it is drawn with, from its name: the bots all weigh about what you do.
    bool isWoman() const;
    RiderShape shape() const;
    double massKg() const { return m_massKg; }   // rider only; the race adds the bike

    /// Power for the next \a dtSec on a road of \a grade, \a metresToFinish
    /// from the line (the bot sprints over the last 200-300 m). Call once per step.
    double nextPower(double grade, double dtSec, double metresToFinish = 1e9);
    static constexpr double kMaxSprintWattsPerKg = 15.0;

    /// Your rival: your FTP and your weight, riding to stay with you.
    bool isRival() const { return m_rival; }
    /// The rival's power for the next \a dtSec: what you push (\a yourWatts,
    /// smoothed), more to close a gap (\a gapM, + when you are ahead), less
    /// to let you come back. Above its FTP it spends a reserve of about
    /// 250 J/kg that riding below refills; with that gone, FTP is all it has.
    /// Sprints for the line as the other bots do. Call once per step.
    double rivalPower(double yourWatts, double gapM, double dtSec, double metresToFinish);
    static constexpr double kRivalReserveJPerKg = 250.0;

    /// The pace rider: holds its watts on any road, flat, up or down, and never sprints (RaceSimulation rides it).
    bool isPaceRider() const { return m_paceRider; }

    struct FieldSettings {
        int count = 20;
        double minWattsPerKg = 1.0;
        double maxWattsPerKg = 3.0;
        /// In a workout on a course: each bot rides the workout's targets as
        /// a share of its own W/kg, as if it were doing the session too.
        bool followWorkout = false;
        /// What the group you can follow rides at (held inside the range): your FTP's W/kg.
        double paceWattsPerKg = kPaceWattsPerKg;
        /// Add your rival (isRival()), on top of \a count.
        bool rival = false;
        /// Add the pace rider (isPaceRider()) at these watts, on top of \a count; 0: none.
        int paceRiderWatts = 0;
        /// Nobody else on the road, against your best time trial of the course.
        bool timeTrial = false;
    };
    static constexpr int kMinPaceWatts = 50, kMaxPaceWatts = 600;
    static constexpr double kPaceWattsPerKg = 3.0;
    static constexpr int kMaxBots = 50;

    /// A field of bots with real first names: about 30 % ride together at
    /// the pace W/kg (held inside the range) for you to follow, the rest are
    /// spread evenly from the minimum to the maximum W/kg; then your rival.
    /// Bots weigh about what you do (\a riderKg): at equal W/kg a heavier rider
    /// is faster on the flat, so a "3.0 W/kg" bot would not be one you can follow.
    static QVector<RaceBot> field(const FieldSettings &settings, quint32 seed, double riderKg = 72.0);
    /// The bots for field \a kind (level, stronger, easier or custom) round
    /// \a yourWattsPerKg (your FTP over your weight; 0: not known, 3.0 is
    /// taken), custom from \a customMin to \a customMax W/kg.
    static FieldSettings fieldFor(const QString &kind, double yourWattsPerKg, double customMin, double customMax);
    /// The standard field: 20 bots, 1.0 to 3.0 W/kg, six of them at 3.0.
    static QVector<RaceBot> defaultField(quint32 seed) { return field(FieldSettings(), seed); }

private:
    QString m_name;
    double m_wattsPerKg;
    double m_massKg;
    double m_wander = 0.0;
    double m_sprintFromM = 250.0;
    double m_sprintFactor = 2.3;   // slow random offset, as a fraction of target power
    QRandomGenerator m_random;
    bool m_rival = false;
    bool m_paceRider = false;
    double m_reserveJ = 0.0;   // the rival's, above its FTP
};

#endif // RACEBOT_H
