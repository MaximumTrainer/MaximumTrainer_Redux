#ifndef PERIODGOALS_H
#define PERIODGOALS_H

#include <QDate>
#include <QList>

struct WorkoutHistorySummary;

/// Three goals that start again every week (Monday) and every month, the same
/// for every rider: a number of rides, a distance, and one long ride.
namespace PeriodGoals {

enum class Period { Week, Month };
enum class Goal { Rides, Distance, LongRide };
inline constexpr Goal kGoals[] = {Goal::Rides, Goal::Distance, Goal::LongRide};

/// A kilometre on the rower counts as this many on the bike.
inline constexpr double kBikeKmPerRowedKm = 5.0;

struct Progress {
    int    rides          = 0;
    double km             = 0.0;   ///< on the bike, rowed ones converted
    int    longestMinutes = 0;
};

QDate firstDay(Period period, const QDate &day);
/// Days left in the period, \a day included.
int daysLeft(Period period, const QDate &day);

double target(Period period, Goal goal);
double value(const Progress &progress, Goal goal);
bool reached(Period period, Goal goal, const Progress &progress);
bool allReached(Period period, const Progress &progress);

/// The week or month \a day is in.
Progress progressOf(const QList<WorkoutHistorySummary> &history, Period period, const QDate &day);
/// How many weeks or months had all three goals reached.
int fullPeriods(const QList<WorkoutHistorySummary> &history, Period period);

} // namespace PeriodGoals

#endif // PERIODGOALS_H
