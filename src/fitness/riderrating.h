#ifndef RIDERRATING_H
#define RIDERRATING_H

#include <QDate>
#include <QList>

#include "powerbests.h"

/// How fast a rider is on the road, as one number from their recent rides,
/// their FTP and their weight.
///
/// Each ability is the speed their best recent power gives on a test road,
/// turned into the W/kg a 75 kg rider needs for that same speed, 200 points
/// for each. So a heavy and a light rider with the same number ride that road
/// equally fast, which W/kg alone does not say.
///
/// A rating fades when it is not backed up: a best counts in full for four
/// weeks, 90 % at 90 days, and no more after 180. FTP carries it from there, at
/// 90 % until a ride backs it up. FTP itself never fades: the rider may be
/// training in another app.
namespace RiderRating {

constexpr double kPointsPerWattKg = 200.0;
/// How much each ability counts.
constexpr double kFlatWeight = 0.35;
constexpr double kClimbWeight = 0.35;
constexpr double kPunchWeight = 0.20;
constexpr double kSprintWeight = 0.10;

constexpr int kFreshDays = 28;
constexpr int kOldDays = 90;
constexpr int kForgottenDays = 180;

struct Ability {
    int points = 0;
    double watts = 0.0;      ///< the power behind it, faded
    double riddenWatts = 0.0; ///< as ridden on that date; 0: from FTP
    QDate date;              ///< of the ride it came from; none: from FTP
};

struct Rating {
    int points = 0;          ///< 0: weight or power not known
    Ability flat;            ///< 20 min power on a flat road
    Ability climb;           ///< the same on a 7 % climb
    Ability punch;           ///< 5 min power on a 5 % hill
    Ability sprint;          ///< 20 s power on a flat road
    /// A ride of the last 90 days backs up the FTP: 20 min within 10 % of what it promises.
    bool confirmed = false;
};

/// The share of a best effort that still counts \a days later; 0 once it is too old.
double freshness(qint64 days);

/// The W/kg a 75 kg rider needs to go as fast as \a riderKg does at \a watts on \a grade.
double equivalentWattsPerKg(double watts, double riderKg, double grade);

/// The rating on \a day from the rides up to then. Rowing and simulated sensors do not count.
Rating rate(const QList<PowerBests::Ride> &rides, double ftpWatts, double riderKg, const QDate &day);

} // namespace RiderRating

#endif // RIDERRATING_H
