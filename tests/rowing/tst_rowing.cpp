// Rowing (Beta): the rower's own distance and stroke count become the
// workout's, and the FIT file carries them.
#include <QtTest>
#include <QFile>

#include <fstream>
#include <optional>

#include "device_counter.h"
#include "simulator_hub.h"
#include "fitactivitycreator.h"
#include "fitactivityreader.h"
#include "fit_decode.hpp"
#include "fit_mesg_broadcaster.hpp"

class TstRowing : public QObject
{
    Q_OBJECT

private slots:
    void deviceCounter_monitorAlreadyCounted_workoutStartsAtZero();
    void deviceCounter_pausedMetersDoNotCount();
    void deviceCounter_monitorReset_keepsWorkoutTotal();
    void fit_rowingWithDeviceDistance_carriesMetersAndStrokes();
    void fit_simulatedSensors_areMarked();
    void simulatorHub_rowing_reportsDistanceAndStrokes();
    void simulatorHub_cycling_reportsNoRowerTotals();
};

void TstRowing::simulatorHub_rowing_reportsDistanceAndStrokes()
{
    SimulatorHub hub;
    hub.setRowingMode(true);
    hub.setTimeScale(100.0);
    QSignalSpy distance(&hub, &SimulatorHub::signal_rowerDistance);
    QSignalSpy strokes(&hub, &SimulatorHub::signal_rowerStrokeCount);
    hub.start();
    QTRY_VERIFY_WITH_TIMEOUT(distance.size() >= 30, 5000);
    hub.stop();

    // One tick is one second at 12-17 km/h and 22-34 spm. QTRY polls slower
    // than the scaled ticks, so count the ticks that actually ran.
    const int seconds = static_cast<int>(distance.size());
    const int meters = distance.last().at(1).toInt();
    QVERIFY2(meters >= seconds * 3 && meters <= seconds * 5,
             qPrintable(QStringLiteral("%1 m in %2 s").arg(meters).arg(seconds)));
    QVERIFY(distance.last().at(1).toInt() >= distance.first().at(1).toInt());
    const int strokeCount = strokes.last().at(1).toInt();
    QVERIFY2(strokeCount >= seconds * 22 / 60 - 1 && strokeCount <= seconds * 34 / 60 + 1,
             qPrintable(QStringLiteral("%1 strokes in %2 s").arg(strokeCount).arg(seconds)));
}

void TstRowing::simulatorHub_cycling_reportsNoRowerTotals()
{
    SimulatorHub hub;
    hub.setTimeScale(100.0);
    QSignalSpy distance(&hub, &SimulatorHub::signal_rowerDistance);
    QSignalSpy power(&hub, &SimulatorHub::signal_power);
    hub.start();
    QTRY_VERIFY_WITH_TIMEOUT(power.size() >= 5, 5000);
    hub.stop();
    QCOMPARE(distance.size(), 0);
}

void TstRowing::deviceCounter_monitorAlreadyCounted_workoutStartsAtZero()
{
    DeviceCounter distance;
    distance.update(5000, false);       // the monitor shows 5,000 m before the start
    QVERIFY(!distance.active());
    distance.update(5000, true);
    QVERIFY(distance.active());
    QCOMPARE(distance.total(), 0);
    distance.update(5012, true);
    distance.update(5030, true);
    QCOMPARE(distance.total(), 30);
}

void TstRowing::deviceCounter_pausedMetersDoNotCount()
{
    DeviceCounter distance;
    distance.update(100, true);
    distance.update(150, true);
    distance.update(180, false);        // paused
    distance.update(200, false);
    distance.update(210, true);         // resumed
    QCOMPARE(distance.total(), 60);
}

void TstRowing::deviceCounter_monitorReset_keepsWorkoutTotal()
{
    DeviceCounter strokes;
    strokes.update(400, true);
    strokes.update(450, true);
    strokes.update(0, true);            // monitor reset mid-workout
    strokes.update(20, true);
    QCOMPARE(strokes.total(), 70);
}

void TstRowing::fit_simulatedSensors_areMarked()
{
    for (const bool simulated : {true, false}) {
        FitActivityCreator fit;
        fit.setSimulated(simulated);
        fit.initialize_FIT_File(QStringLiteral("test"), QStringLiteral("simulated-fit"), QDateTime::currentDateTimeUtc());
        for (int second = 1; second <= 30; ++second)
            fit.writeRecord(second, 140, 90, 30.0, 200, -1, -1, -1);
        const QString snapshot = fit.getFilename() + QStringLiteral(".snapshot");
        QVERIFY(fit.writeSnapshot(snapshot, 30, 30.0, 90, 200, 140, 30.0, 95, 220, 150, 20, 200, 0.8, 5, 1));
        fit.writeEndFile(30, 30.0, 90, 200, 140, 30.0, 95, 220, 150, 20, 200, 0.8, 5, 1);
        fit.close_FIT_File();
        for (const QString &path : {fit.getFilename(), snapshot}) {
            const WorkoutHistorySummary summary = FitActivityReader::readFile(path);
            QFile::remove(path);
            QVERIFY(summary.valid);
            QCOMPARE(summary.avgPowerW, 200);
            QCOMPARE(summary.simulated, simulated);
        }
    }
}

void TstRowing::fit_rowingWithDeviceDistance_carriesMetersAndStrokes()
{
    constexpr int kSeconds = 120;
    FitActivityCreator fit;
    fit.initialize_FIT_File(QStringLiteral("test"), QStringLiteral("rowing-fit"),
                            QDateTime::currentDateTimeUtc(), /*rowing=*/true);
    // Speed says 10 km/h, the rower says ~4.2 m/s: its meters must win.
    for (int second = 1; second <= kSeconds; ++second) {
        fit.setDeviceDistance(second * 4.2);
        fit.setTotalStrokes(second / 2);
        fit.writeRecord(second, 140, 28, 10.0, 200, -1, -1, -1);
        if (second == 60)
            fit.writeLapMesg(0, 60, 0, 10.0, 28, 200, 140, 10.0, 30, 220, 150, 10);
    }
    fit.writeLapMesg(60, kSeconds, 0, 10.0, 28, 200, 140, 10.0, 30, 220, 150, 10);
    fit.writeEndFile(kSeconds, 10.0, 28, 200, 140, 10.0, 30, 220, 150, 20, 200, 0.8, 5, 2);
    fit.close_FIT_File();
    const QString path = fit.getFilename();
    QVERIFY(QFile::exists(path));

    struct Reader : fit::RecordMesgListener, fit::SessionMesgListener, fit::LapMesgListener {
        QVector<fit::RecordMesg> records;
        QVector<fit::LapMesg> laps;
        std::optional<fit::SessionMesg> session;
        void OnMesg(fit::RecordMesg &mesg) override { records.append(mesg); }
        void OnMesg(fit::LapMesg &mesg) override { laps.append(mesg); }
        void OnMesg(fit::SessionMesg &mesg) override { session = mesg; }
    } reader;
    fit::Decode decoder;
    fit::MesgBroadcaster broadcaster;
    broadcaster.AddListener(static_cast<fit::RecordMesgListener &>(reader));
    broadcaster.AddListener(static_cast<fit::LapMesgListener &>(reader));
    broadcaster.AddListener(static_cast<fit::SessionMesgListener &>(reader));
    std::fstream file(path.toStdString(), std::ios::in | std::ios::binary);
    QVERIFY(file.is_open());
    QVERIFY(decoder.Read(file, broadcaster));
    file.close();
    QFile::remove(path);

    QCOMPARE(reader.records.size(), kSeconds);
    QCOMPARE(reader.records.last().GetDistance(), FIT_FLOAT32(kSeconds * 4.2));
    QVERIFY(reader.session.has_value());
    fit::SessionMesg session = reader.session.value_or(fit::SessionMesg());
    QCOMPARE(session.GetSport(), FIT_SPORT_ROWING);
    QVERIFY(qAbs(session.GetTotalDistance() - kSeconds * 4.2) < 0.01);
    QCOMPARE(session.GetTotalStrokes(), FIT_UINT32(kSeconds / 2));
    QCOMPARE(session.GetTotalCycles(), FIT_UINT32(kSeconds / 2));
    QCOMPARE(reader.laps.size(), 2);
    QVERIFY(qAbs(reader.laps.at(0).GetTotalDistance() - 60 * 4.2) < 0.01);
    QVERIFY(qAbs(reader.laps.at(1).GetTotalDistance() - 60 * 4.2) < 0.01);
    QCOMPARE(reader.laps.at(0).GetTotalStrokes(), FIT_UINT32(30));
    QCOMPARE(reader.laps.at(1).GetTotalStrokes(), FIT_UINT32(30));
}

QTEST_GUILESS_MAIN(TstRowing)
#include "tst_rowing.moc"
