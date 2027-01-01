#include <QtTest>
#include <QSet>
#include <QStandardPaths>
#include <QTimeZone>

#include "achievement.h"
#include "achievementcatalog.h"
#include "achievementlivetracker.h"
#include "achievementstore.h"
#include "periodgoals.h"
#include "workouthistorysummary.h"

using namespace AchievementCatalog;

namespace {
WorkoutHistorySummary ride(const QDateTime &start, int minutes, double tss = 0, double km = 0, int kcal = 0)
{
    WorkoutHistorySummary summary;
    summary.startTime       = start;
    summary.durationSec     = minutes * 60;
    summary.tss             = tss;
    summary.totalDistanceKm = km;
    summary.calories        = kcal;
    summary.valid           = true;
    return summary;
}
QDateTime at(int day, int hour, int minute = 0)
{
    return QDateTime(QDate(2026, 3, day), QTime(hour, minute), QTimeZone::LocalTime);
}
} // namespace

class TstAchievements : public QObject
{
    Q_OBJECT

private slots:
    void rideSummary_listsOnlyTheLatestValueOfEachRecord()
    {
        const auto best = [](const QString &name, const QString &key) {
            Achievement achievement(0, name, QString(), QString());
            achievement.setRecordKey(key);
            return achievement;
        };
        QList<Achievement> earned;
        addOrReplaceRecord(earned, best(QStringLiteral("5 s 431 W"), QStringLiteral("power_best_5")));
        addOrReplaceRecord(earned, Achievement(0, QStringLiteral("Sprint 600"), QString(), QString()));
        addOrReplaceRecord(earned, best(QStringLiteral("5 s 816 W"), QStringLiteral("power_best_5")));
        addOrReplaceRecord(earned, best(QStringLiteral("1 min 276 W"), QStringLiteral("power_best_60")));
        addOrReplaceRecord(earned, Achievement(0, QStringLiteral("Sprint 800"), QString(), QString()));
        addOrReplaceRecord(earned, best(QStringLiteral("5 s 831 W"), QStringLiteral("power_best_5")));

        QStringList names;
        for (const Achievement &achievement : std::as_const(earned))
            names << achievement.getName();
        QCOMPARE(names, (QStringList{QStringLiteral("Sprint 600"), QStringLiteral("1 min 276 W"),
                                     QStringLiteral("Sprint 800"), QStringLiteral("5 s 831 W")}));
    }

    void goalStreak_consecutiveCalendarWeeks()
    {
        // Mondays: 2, 9, 16, 23 and 30 March 2026.
        const QList<WorkoutHistorySummary> history{
            ride(at(2, 7), 120), ride(at(8, 9), 60),     // 3:00
            ride(at(10, 7), 179),                         // 2:59, within the minute of slack
            ride(at(17, 7), 60),                          // 1:00
            ride(at(24, 7), 200),
            ride(at(31, 7), 180),
        };
        QCOMPARE(goalStreakWeeks(history, 0.0), 0);
        QCOMPARE(goalStreakWeeks(history, 3.0), 2);
        QCOMPARE(goalStreakWeeks(history, 1.0), 5);
        QCOMPARE(goalStreakWeeks({ride(at(2, 7), 200), ride(at(23, 7), 200)}, 3.0), 1);  // a gap breaks the run

        HistoryStats stats;
        stats.bestGoalWeeks = 4;
        QVERIFY(reached(*find(QStringLiteral("goal_weeks_4")), stats));
        QVERIFY(!reached(*find(QStringLiteral("goal_weeks_12")), stats));
    }

    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("MaximumTrainerTest"));
        QCoreApplication::setApplicationName(QStringLiteral("AchievementsTest"));
        QSettings().clear();
    }

    void catalog_hasUniqueKeysInEveryCategory()
    {
        QVERIFY(all().size() >= 40);
        QSet<QString> keys;
        QSet<int> categories;
        for (const Definition &definition : all()) {
            QVERIFY2(!keys.contains(definition.key), qPrintable(definition.key));
            keys.insert(definition.key);
            categories.insert(static_cast<int>(definition.category));
            QVERIFY(!definition.name.isEmpty());
            QVERIFY(!definition.description.isEmpty());
            QCOMPARE(find(definition.key), &definition);
        }
        QCOMPARE(categories.size(), 7);
        QVERIFY(find(Events::FtpRaised));
        QVERIFY(!find(QStringLiteral("nope")));
    }

    void stats_totalsAndBestRide()
    {
        const HistoryStats stats = statsFrom({ride(at(1, 10), 90, 80, 40, 900),
                                              ride(at(5, 10), 30, 25, 12, 300)});
        QCOMPARE(stats.rides, 2);
        QCOMPARE(stats.hours, 2.0);
        QCOMPARE(stats.km, 52.0);
        QCOMPARE(stats.longestMinutes, 90);
        QCOMPARE(stats.maxRideTss, 80.0);
        QCOMPARE(stats.maxRideKcal, 900);
    }

    void stats_streakAndSevenDayWindows()
    {
        // Days 1, 2, 3 (streak of 3), then 6 and 7; days 1..7 hold 5 rides.
        const HistoryStats stats = statsFrom({ride(at(1, 18), 60, 100), ride(at(2, 18), 60, 100),
                                              ride(at(3, 18), 60, 100), ride(at(6, 18), 60, 100),
                                              ride(at(7, 18), 60, 100), ride(at(9, 18), 60, 100)});
        QCOMPARE(stats.bestStreakDays, 3);
        QCOMPARE(stats.bestWeekRides, 5);
        QCOMPARE(stats.bestWeekTss, 500.0);
    }

    void stats_timeOfDay()
    {
        QVERIFY(statsFrom({ride(at(1, 6, 45), 30)}).earlyBird);
        QVERIFY(!statsFrom({ride(at(1, 7, 0), 30)}).earlyBird);
        QVERIFY(statsFrom({ride(at(1, 21, 0), 30)}).nightOwl);
        QVERIFY(!statsFrom({ride(at(1, 20, 59), 30)}).nightOwl);
    }

    void stats_newerRules()
    {
        // 2026-03-07 is a Saturday.
        QVERIFY(statsFrom({ride(at(7, 9), 60), ride(at(8, 9), 60)}).weekendDouble);
        QVERIFY(!statsFrom({ride(at(8, 9), 60), ride(at(9, 9), 60)}).weekendDouble);   // Sun + Mon

        QList<WorkoutHistorySummary> month;
        for (int day = 1; day <= 20; ++day)
            month.append(ride(at(day, 18), 45));
        const HistoryStats stats = statsFrom(month);
        QCOMPARE(stats.bestMonthRides, 20);
        QCOMPARE(stats.bestWeekHours, 7 * 0.75);
        QCOMPARE(stats.bestStreakDays, 20);

        HistoryStats profile;
        profile.ftpWattsPerKg = 3.2;
        QVERIFY(reached(*find(QStringLiteral("wkg_3")), profile));
        QVERIFY(!reached(*find(QStringLiteral("wkg_4")), profile));
        QVERIFY(isYesNo(*find(QStringLiteral("weekend_double"))));
        QVERIFY(!isYesNo(*find(QStringLiteral("wkg_3"))));
    }

    void climbing_inTotalAndInOneRide()
    {
        QList<WorkoutHistorySummary> history{ride(at(1, 9), 60), ride(at(2, 9), 90), ride(at(3, 9), 45)};
        history[0].climbM = 1070;
        history[1].climbM = 430.5;   // the third one has no road
        const HistoryStats stats = statsFrom(history);
        QCOMPARE(stats.climbM, 1500.5);
        QCOMPARE(stats.maxRideClimbM, 1070.0);
        QVERIFY(reached(*find(QStringLiteral("climb_1000")), stats));
        QVERIFY(reached(*find(QStringLiteral("ride_climb_1000")), stats));
        QVERIFY(!reached(*find(QStringLiteral("climb_8849")), stats));
        QCOMPARE(progress(*find(QStringLiteral("climb_8849")), stats), 1500.5);
    }

    void goals_startAgainEveryWeekAndMonth()
    {
        using namespace PeriodGoals;
        // 2026-03-02 is a Monday; Saturday 28 February to Sunday 1 March is the week before.
        QList<WorkoutHistorySummary> history{ride(QDateTime(QDate(2026, 2, 28), QTime(9, 0), QTimeZone::LocalTime), 120, 0, 50),
                                             ride(at(1, 9), 30, 0, 15), ride(at(2, 0, 5), 60, 0, 25), ride(at(4, 9), 45, 0, 20)};
        Progress week = progressOf(history, Period::Week, QDate(2026, 3, 5));
        QCOMPARE(week.rides, 2);
        QCOMPARE(week.km, 45.0);
        QCOMPARE(week.longestMinutes, 60);
        QVERIFY(PeriodGoals::reached(Period::Week, Goal::LongRide, week));
        QVERIFY(!allReached(Period::Week, week));
        const Progress month = progressOf(history, Period::Month, QDate(2026, 3, 31));
        QCOMPARE(month.rides, 3);
        QCOMPARE(month.longestMinutes, 60);
        QCOMPARE(progressOf(history, Period::Week, QDate(2026, 3, 9)).rides, 0);
        QCOMPARE(progressOf(history, Period::Month, QDate(2026, 4, 1)).rides, 0);
        QCOMPARE(fullPeriods(history, Period::Week), 0);

        history.append(ride(at(8, 23, 50), 30, 0, 15));   // late on Sunday
        QVERIFY(allReached(Period::Week, progressOf(history, Period::Week, QDate(2026, 3, 8))));
        QCOMPARE(fullPeriods(history, Period::Week), 1);
        QCOMPARE(statsFrom(history).fullWeeks, 1);
        QCOMPARE(statsFrom(history).fullMonths, 0);
        QVERIFY(AchievementCatalog::reached(*find(QStringLiteral("full_weeks_1")), statsFrom(history)));
    }

    void goals_fullMonthsNeedNotFollowEachOther()
    {
        using namespace PeriodGoals;
        QList<WorkoutHistorySummary> history;
        for (int month : {1, 2, 5})
            for (int day = 1; day <= 10; ++day)
                history.append(ride(QDateTime(QDate(2026, month, day), QTime(18, 0), QTimeZone::LocalTime),
                                    day == 1 ? 90 : 45, 0, month == 2 ? 24.9 : 25));
        QCOMPARE(fullPeriods(history, Period::Month), 2);   // February: 249 km
    }

    void goals_daysLeftAndRowing()
    {
        using namespace PeriodGoals;
        QCOMPARE(daysLeft(Period::Week, QDate(2026, 3, 2)), 7);
        QCOMPARE(daysLeft(Period::Week, QDate(2026, 3, 8)), 1);
        QCOMPARE(daysLeft(Period::Month, QDate(2028, 2, 1)), 29);
        QCOMPARE(daysLeft(Period::Month, QDate(2026, 12, 31)), 1);
        QCOMPARE(firstDay(Period::Week, QDate(2027, 1, 1)), QDate(2026, 12, 28));

        WorkoutHistorySummary rowed = ride(at(4, 9), 60, 0, 12);
        rowed.rowing = true;
        QVERIFY(PeriodGoals::reached(Period::Week, Goal::Distance, progressOf({rowed}, Period::Week, QDate(2026, 3, 4))));
    }

    void reached_followsTargets()
    {
        HistoryStats stats;
        stats.rides = 10;
        QVERIFY(reached(*find(QStringLiteral("rides_10")), stats));
        QVERIFY(!reached(*find(QStringLiteral("rides_50")), stats));
        QCOMPARE(progress(*find(QStringLiteral("rides_50")), stats), 10.0);
        // Event achievements are never reached from history.
        QVERIFY(!reached(*find(Events::FirstTest), stats));
    }

    void rideKm_fromHistoryAndNotLive()
    {
        const HistoryStats stats = statsFrom({ride(at(2, 8), 70, 0, 31.5), ride(at(3, 8), 40, 0, 12.0)});
        QCOMPARE(stats.maxRideKm, 31.5);
        QVERIFY(reached(*find(QStringLiteral("ride_km_30")), stats));
        QVERIFY(!reached(*find(QStringLiteral("ride_km_50")), stats));
        QVERIFY(!isLive(*find(QStringLiteral("ride_km_30"))));
    }

    void live_peaksAreNeverReachedFromHistory()
    {
        HistoryStats stats;
        stats.rides = 500;
        stats.maxRideKm = 500;
        for (const Definition &definition : all()) {
            if (!isLive(definition))
                continue;
            QVERIFY2(definition.seconds > 0, qPrintable(definition.key));
            QVERIFY(isYesNo(definition));
            QVERIFY2(!reached(definition, stats), qPrintable(definition.key));
        }
        QVERIFY(isLive(*find(QStringLiteral("sprint_600"))));
    }

    void tracker_sprintFiresOnTheFifthSecondOnce()
    {
        AchievementLiveTracker tracker;
        for (int second = 0; second < 4; ++second)
            QVERIFY(!tracker.addSecond(650, 95, 250).contains(QStringLiteral("sprint_600")));
        QCOMPARE(tracker.addSecond(650, 95, 250), QStringList{QStringLiteral("sprint_600")});
        for (int second = 0; second < 10; ++second)
            QVERIFY(!tracker.addSecond(650, 95, 250).contains(QStringLiteral("sprint_600")));
        tracker.reset();
        for (int second = 0; second < 4; ++second)
            tracker.addSecond(650, 95, 250);
        QVERIFY(tracker.addSecond(650, 95, 250).contains(QStringLiteral("sprint_600")));
    }

    void tracker_usesTheRollingAverage()
    {
        AchievementLiveTracker tracker;
        QStringList fired;
        for (double watts : {700.0, 700.0, 700.0, 700.0, 200.0})
            fired += tracker.addSecond(watts, 90, 250);
        QVERIFY(fired.contains(QStringLiteral("sprint_600")));   // (4 x 700 + 200) / 5 = 600

        AchievementLiveTracker shortEffort;
        fired.clear();
        for (double watts : {0.0, 900.0, 900.0, 900.0, -1.0, 0.0})
            fired += shortEffort.addSecond(watts, 90, 250);
        QVERIFY(!fired.contains(QStringLiteral("sprint_600")));  // best 5 s window: 2,700 / 5 = 540 W
    }

    void tracker_ftpRelativeNeedsAnFtp()
    {
        AchievementLiveTracker noFtp;
        QStringList fired;
        for (int second = 0; second < 120; ++second)
            fired += noFtp.addSecond(400, 90, 0);
        QVERIFY(!fired.contains(QStringLiteral("ftp150_1min")));

        AchievementLiveTracker tracker;
        for (int second = 0; second < 59; ++second)
            QVERIFY(!tracker.addSecond(300, 90, 200).contains(QStringLiteral("ftp150_1min")));
        QVERIFY(tracker.addSecond(300, 90, 200).contains(QStringLiteral("ftp150_1min")));
    }

    void tracker_cadenceIgnoresPowerAndMissingData()
    {
        AchievementLiveTracker tracker;
        QStringList fired;
        for (int second = 0; second < 9; ++second)
            fired += tracker.addSecond(100, 145, 250);
        fired += tracker.addSecond(100, -1, 250);   // dropout counts as 0 rpm
        QVERIFY(!fired.contains(QStringLiteral("cadence_140")));
        for (int second = 0; second < 10; ++second)
            fired += tracker.addSecond(100, 145, 250);
        QVERIFY(fired.contains(QStringLiteral("cadence_140")));
        QVERIFY(!fired.contains(QStringLiteral("sprint_600")));
    }

    void store_unlocksOnceWithItsDate()
    {
        const QDateTime when(QDate(2026, 3, 4), QTime(8, 0), QTimeZone::LocalTime);
        QVERIFY(!AchievementStore::isUnlocked(QStringLiteral("rides_10")));
        QVERIFY(AchievementStore::unlock(QStringLiteral("rides_10"), when));
        QVERIFY(!AchievementStore::unlock(QStringLiteral("rides_10")));
        QVERIFY(AchievementStore::isUnlocked(QStringLiteral("rides_10")));
        QCOMPARE(AchievementStore::unlocked().value(QStringLiteral("rides_10")), when);
    }
};

QTEST_GUILESS_MAIN(TstAchievements)
#include "tst_achievements.moc"
