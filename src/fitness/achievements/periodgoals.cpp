#include "periodgoals.h"

#include <QMap>

#include <algorithm>

#include "workouthistorysummary.h"

namespace PeriodGoals {

namespace {
QMap<QDate, Progress> byPeriod(const QList<WorkoutHistorySummary> &history, Period period)
{
    QMap<QDate, Progress> periods;
    for (const WorkoutHistorySummary &ride : history) {
        if (!ride.startTime.isValid())
            continue;
        Progress &progress = periods[firstDay(period, ride.startTime.toLocalTime().date())];
        ++progress.rides;
        progress.km += ride.totalDistanceKm * (ride.rowing ? kBikeKmPerRowedKm : 1.0);
        progress.longestMinutes = std::max(progress.longestMinutes, ride.durationSec / 60);
    }
    return periods;
}
} // namespace

QDate firstDay(Period period, const QDate &day)
{
    return period == Period::Week ? day.addDays(1 - day.dayOfWeek()) : QDate(day.year(), day.month(), 1);
}

int daysLeft(Period period, const QDate &day)
{
    return period == Period::Week ? 8 - day.dayOfWeek() : day.daysInMonth() - day.day() + 1;
}

double target(Period period, Goal goal)
{
    const bool week = period == Period::Week;
    switch (goal) {
    case Goal::Rides:    return week ? 3 : 10;
    case Goal::Distance: return week ? 60 : 250;
    case Goal::LongRide: return week ? 60 : 90;
    }
    return 0;
}

double value(const Progress &progress, Goal goal)
{
    switch (goal) {
    case Goal::Rides:    return progress.rides;
    case Goal::Distance: return progress.km;
    case Goal::LongRide: return progress.longestMinutes;
    }
    return 0;
}

bool reached(Period period, Goal goal, const Progress &progress)
{
    return value(progress, goal) >= target(period, goal);
}

bool allReached(Period period, const Progress &progress)
{
    return std::all_of(std::begin(kGoals), std::end(kGoals),
                       [&](Goal goal) { return reached(period, goal, progress); });
}

Progress progressOf(const QList<WorkoutHistorySummary> &history, Period period, const QDate &day)
{
    return byPeriod(history, period).value(firstDay(period, day));
}

int fullPeriods(const QList<WorkoutHistorySummary> &history, Period period)
{
    const QMap<QDate, Progress> periods = byPeriod(history, period);
    return static_cast<int>(std::count_if(periods.cbegin(), periods.cend(),
                                          [period](const Progress &progress) { return allReached(period, progress); }));
}

} // namespace PeriodGoals
