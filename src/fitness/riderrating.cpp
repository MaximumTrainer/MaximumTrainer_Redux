#include "riderrating.h"

#include <algorithm>
#include <cmath>

#include "ftpestimator.h"
#include "mmpcalculator.h"
#include "racephysics.h"

namespace RiderRating {
namespace {

constexpr double kBikeKg = 8.0;
constexpr double kReferenceCda = 0.30;   // as in the courses' races
constexpr double kClimbGrade = 0.07;
constexpr double kPunchGrade = 0.05;

// Best power over a duration as a share of FTP, for an all-round rider: they
// bring every ability onto one scale. The lower ones are what an FTP alone is
// trusted for, below what most riders do, so a real effort counts for more.
constexpr double kPunchShare = 1.18;
constexpr double kPunchShareFromFtp = 1.08;
constexpr double kSprintShare = 3.0;
constexpr double kSprintShareFromFtp = 1.9;

constexpr double kBackedUpShare = 0.9;
constexpr double kUnprovenFtpShare = 0.9;

constexpr double kFlatWeight = 0.35;
constexpr double kClimbWeight = 0.35;
constexpr double kPunchWeight = 0.20;
constexpr double kSprintWeight = 0.10;

double cdaOf(double riderKg)
{
    return RacePhysics::cdaForWeight(kReferenceCda, riderKg);
}

double steadySpeed(double watts, double riderKg, double grade)
{
    double low = 0.0;
    double high = 40.0;
    for (int step = 0; step < 50; ++step) {
        const double middle = (low + high) / 2.0;
        (RacePhysics::steadyPower(middle, riderKg + kBikeKg, cdaOf(riderKg), grade, 0.0) < watts ? low : high) = middle;
    }
    return (low + high) / 2.0;
}

struct Best {
    double watts = 0.0;
    QDate date;
};

Best bestOver(const QList<PowerBests::Ride> &rides, int seconds, const QDate &day)
{
    const qsizetype index = MMP_DURATIONS.indexOf(seconds);
    Best best;
    for (const PowerBests::Ride &ride : rides) {
        const QDate date = ride.summary.startTime.date();
        if (ride.summary.rowing || !date.isValid() || date > day || index < 0 || index >= ride.bests.size())
            continue;
        const double watts = ride.bests.at(index) * freshness(date.daysTo(day));
        if (watts > best.watts)
            best = {watts, date};
    }
    return best;
}

/// \a best, or what FTP alone promises when that is more; as a power held for an hour (\a share of FTP).
Ability abilityOf(const Best &best, double fromFtp, double share, double riderKg, double grade)
{
    const bool measured = best.watts >= fromFtp;
    Ability ability;
    ability.watts = measured ? best.watts : fromFtp;
    ability.date = measured ? best.date : QDate();
    ability.points = static_cast<int>(std::lround(kPointsPerWattKg * equivalentWattsPerKg(ability.watts / share, riderKg, grade)));
    return ability;
}

} // namespace

double freshness(qint64 days)
{
    constexpr double kLeftWhenOld = 0.90;
    constexpr double kLeftAtTheEnd = 0.70;   // where FTP takes over, so nothing drops overnight
    if (days < 0 || days > kForgottenDays)
        return 0.0;
    if (days <= kFreshDays)
        return 1.0;
    if (days <= kOldDays)
        return 1.0 - (1.0 - kLeftWhenOld) * static_cast<double>(days - kFreshDays) / (kOldDays - kFreshDays);
    return kLeftWhenOld - (kLeftWhenOld - kLeftAtTheEnd) * static_cast<double>(days - kOldDays) / (kForgottenDays - kOldDays);
}

double ftpFreshness(qint64 days)
{
    constexpr double kLostPerWeek = 0.01;
    constexpr double kMostLost = 0.20;
    return 1.0 - std::clamp(kLostPerWeek * static_cast<double>(days - kFreshDays) / 7.0, 0.0, kMostLost);
}

double equivalentWattsPerKg(double watts, double riderKg, double grade)
{
    constexpr double kReferenceKg = RacePhysics::kReferenceRiderKg;
    if (watts <= 0.0 || riderKg <= 0.0)
        return 0.0;
    const double speed = steadySpeed(watts, riderKg, grade);
    return RacePhysics::steadyPower(speed, kReferenceKg + kBikeKg, cdaOf(kReferenceKg), grade, 0.0) / kReferenceKg;
}

Rating rate(const QList<PowerBests::Ride> &rides, double ftpWatts, double riderKg, const QDate &day)
{
    Rating rating;
    if (riderKg <= 0.0)
        return rating;

    QDate lastRide;
    for (const PowerBests::Ride &ride : rides) {
        const QDate date = ride.summary.startTime.date();
        const bool hasPower = std::any_of(ride.bests.cbegin(), ride.bests.cend(), [](double watts) { return watts > 0.0; });
        if (!ride.summary.rowing && hasPower && date.isValid() && date <= day && (!lastRide.isValid() || date > lastRide))
            lastRide = date;
    }
    // Never ridden here: a new rider's FTP has nothing to fade from.
    const double typedFtp = std::max(0.0, ftpWatts) * ftpFreshness(lastRide.isValid() ? lastRide.daysTo(day) : 0);

    constexpr double kFtpShareOf20Min = 0.95;
    const Best twentyMinutes = bestOver(rides, FtpEstimator::kEffortSeconds, day);
    // A number anyone can type: in full only when a ride comes close to it.
    const double riddenFtp = twentyMinutes.watts * kFtpShareOf20Min;
    const double ftp = std::clamp(riddenFtp / kBackedUpShare, kUnprovenFtpShare * typedFtp, typedFtp);
    const double steadyFromFtp = ftp / kFtpShareOf20Min;
    rating.flat = abilityOf(twentyMinutes, steadyFromFtp, 1.0 / kFtpShareOf20Min, riderKg, 0.0);
    rating.climb = abilityOf(twentyMinutes, steadyFromFtp, 1.0 / kFtpShareOf20Min, riderKg, kClimbGrade);

    // Someone's steady power counts here too, whichever way it is known.
    const double steady = rating.flat.watts * kFtpShareOf20Min;
    rating.punch = abilityOf(bestOver(rides, 300, day), steady * kPunchShareFromFtp, kPunchShare, riderKg, kPunchGrade);
    rating.sprint = abilityOf(bestOver(rides, 20, day), steady * kSprintShareFromFtp, kSprintShare, riderKg, 0.0);

    rating.points = static_cast<int>(std::lround(kFlatWeight * rating.flat.points + kClimbWeight * rating.climb.points
                                                 + kPunchWeight * rating.punch.points + kSprintWeight * rating.sprint.points));
    rating.confirmed = rating.points > 0 && twentyMinutes.date.isValid() && twentyMinutes.date.daysTo(day) <= kOldDays
        && riddenFtp >= kBackedUpShare * typedFtp;
    return rating;
}

} // namespace RiderRating
