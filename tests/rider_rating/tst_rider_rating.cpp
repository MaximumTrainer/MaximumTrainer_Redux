#include <QLabel>
#include <QtTest>

#include "mmpcalculator.h"
#include "racephysics.h"
#include "riderrating.h"
#include "riderratingcard.h"

namespace {

const QDate kToday(2026, 6, 1);

PowerBests::Ride rideOf(int daysAgo, double twentySec, double fiveMin, double twentyMin)
{
    PowerBests::Ride ride;
    ride.summary.startTime = kToday.addDays(-daysAgo).startOfDay();
    ride.bests = QVector<double>(MMP_DURATIONS.size(), 0.0);
    ride.bests[MMP_DURATIONS.indexOf(20)] = twentySec;
    ride.bests[MMP_DURATIONS.indexOf(300)] = fiveMin;
    ride.bests[MMP_DURATIONS.indexOf(1200)] = twentyMin;
    return ride;
}

} // namespace

class TstRiderRating : public QObject
{
    Q_OBJECT
private slots:
    void referenceRider_scoresTheirWattsPerKg()
    {
        // 75 kg, FTP 300 W (4 W/kg), an all-round rider's best efforts.
        const auto rating = RiderRating::rate({rideOf(3, 900.0, 354.0, 300.0 / 0.95)}, 300.0, 75.0, kToday);
        QVERIFY(std::abs(rating.points - 800) <= 1);
        QVERIFY(std::abs(rating.flat.points - 800) <= 1);
        QVERIFY(std::abs(rating.climb.points - 800) <= 1);
        QVERIFY(std::abs(rating.punch.points - 800) <= 1);
        QVERIFY(std::abs(rating.sprint.points - 800) <= 1);
        QVERIFY(rating.confirmed);
    }

    void sameWattsPerKg_heavyWinsOnTheFlatMoreThanUphill()
    {
        const auto light = RiderRating::rate({}, 4.0 * 58.0, 58.0, kToday);
        const auto heavy = RiderRating::rate({}, 4.0 * 90.0, 90.0, kToday);
        QVERIFY(heavy.flat.points > light.flat.points);
        QVERIFY(heavy.flat.points - light.flat.points > 3 * (heavy.climb.points - light.climb.points));
    }

    void sameWatts_lightWinsUphill()
    {
        const auto light = RiderRating::rate({}, 260.0, 60.0, kToday);
        const auto heavy = RiderRating::rate({}, 260.0, 85.0, kToday);
        QVERIFY(light.climb.points > heavy.climb.points);
    }

    void ftpAlone_isLessThanRealEfforts()
    {
        const auto typed = RiderRating::rate({}, 300.0, 75.0, kToday);
        const auto ridden = RiderRating::rate({rideOf(3, 900.0, 354.0, 300.0 / 0.95)}, 300.0, 75.0, kToday);
        QVERIFY(typed.points > 0);
        QVERIFY(typed.points < ridden.points);
        QVERIFY(!typed.confirmed);
        QVERIFY(!typed.sprint.date.isValid());
        QCOMPARE(ridden.sprint.date, kToday.addDays(-3));
    }

    void typedFtp_countsInFullOnlyWhenARideBacksItUp()
    {
        const QList<PowerBests::Ride> rides{rideOf(3, 592.0, 326.0, 289.0)};
        const auto honest = RiderRating::rate(rides, 285.0, 73.0, kToday);
        const auto boastful = RiderRating::rate(rides, 340.0, 73.0, kToday);
        QVERIFY(honest.confirmed);
        QVERIFY(!boastful.confirmed);
        QVERIFY(boastful.points < 1.1 * honest.points);
        QCOMPARE(honest.sprint.watts, 592.0);   // the real one, not what FTP promises
        // No step as a ride comes close to it.
        int before = 0;
        for (int watts = 220; watts <= 330; ++watts) {
            const int now = RiderRating::rate({rideOf(3, 0.0, 0.0, static_cast<double>(watts))}, 300.0, 75.0, kToday).points;
            QVERIFY(now >= before);
            QVERIFY(before == 0 || now - before <= 5);
            before = now;
        }
    }

    void fadesWithoutRides_downToWhatFtpAloneGives()
    {
        const QList<PowerBests::Ride> rides{rideOf(0, 900.0, 354.0, 300.0 / 0.95)};
        int before = RiderRating::rate(rides, 300.0, 75.0, kToday).points;
        QCOMPARE(RiderRating::rate(rides, 300.0, 75.0, kToday.addDays(RiderRating::kFreshDays)).points, before);
        const int fresh = before;
        for (int days = RiderRating::kFreshDays; days <= 400; ++days) {
            const int now = RiderRating::rate(rides, 300.0, 75.0, kToday.addDays(days)).points;
            QVERIFY(now <= before);
            QVERIFY2(before - now <= 60, qPrintable(QStringLiteral("%1 points lost on day %2").arg(before - now).arg(days)));
            before = now;
        }
        QVERIFY(before < 0.9 * fresh);
        QCOMPARE(before, RiderRating::rate({}, 300.0, 75.0, kToday).points);
    }

    void easyRide_neverLowersIt()
    {
        const auto best = rideOf(10, 900.0, 354.0, 316.0);
        const int before = RiderRating::rate({best}, 300.0, 75.0, kToday).points;
        QVERIFY(RiderRating::rate({best, rideOf(1, 200.0, 150.0, 140.0)}, 300.0, 75.0, kToday).points >= before);
    }

    void leavesOutSimulatedRides()
    {
        auto simulated = rideOf(2, 1200.0, 500.0, 450.0);
        simulated.summary.simulated = true;
        const auto rating = RiderRating::rate({simulated}, 250.0, 75.0, kToday);
        QCOMPARE(rating.points, RiderRating::rate({}, 250.0, 75.0, kToday).points);
        QVERIFY(!rating.confirmed);
    }

    void card_showsTheRatingAndWhatItIsMadeOf()
    {
        const auto rating = RiderRating::rate({rideOf(60, 592.0, 0.0, 289.0)}, 285.0, 73.0, kToday);
        const RiderRatingCard card(rating);
        const auto points = [&card](const char *part) {
            return card.findChild<QWidget *>(QLatin1String(part))->findChild<QLabel *>(QStringLiteral("points"))->text().toInt();
        };
        const auto tip = [&card](const char *part) { return card.findChild<QWidget *>(QLatin1String(part))->toolTip(); };
        QCOMPARE(points("total"), rating.points);
        QCOMPARE(points("flat"), rating.flat.points);
        QCOMPARE(points("climb"), rating.climb.points);
        QCOMPARE(points("punch"), rating.punch.points);
        QCOMPARE(points("sprint"), rating.sprint.points);
        QVERIFY(tip("sprint").contains(QStringLiteral("592 W on")));   // as ridden, though it has faded
        QVERIFY(tip("sprint").contains(QStringLiteral("now counts as %1 W").arg(qRound(rating.sprint.watts))));
        QVERIFY(tip("sprint").contains(QStringLiteral("10% of your rating")));
        QVERIFY(tip("punch").contains(QStringLiteral("from your FTP")));
    }

    void leavesOutRowingAndLaterRides()
    {
        auto rowed = rideOf(2, 1200.0, 500.0, 450.0);
        rowed.summary.rowing = true;
        const int alone = RiderRating::rate({}, 250.0, 75.0, kToday).points;
        QCOMPARE(RiderRating::rate({rowed, rideOf(-5, 1200.0, 500.0, 450.0)}, 250.0, 75.0, kToday).points, alone);
    }

    void unknownRider_hasNone()
    {
        QCOMPARE(RiderRating::rate({}, 250.0, 0.0, kToday).points, 0);
        QCOMPARE(RiderRating::rate({}, 0.0, 75.0, kToday).points, 0);
        QVERIFY(!RiderRating::rate({}, 0.0, 75.0, kToday).confirmed);
    }
};

QTEST_MAIN(TstRiderRating)
#include "tst_rider_rating.moc"
