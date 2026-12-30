/*
 * tst_btle_hub.cpp
 *
 * Qt Test suite for BtleHub – the Bluetooth Low Energy sensor hub.
 *
 * All tests run without real hardware by injecting raw BLE characteristic
 * notification bytes via BtleHub::simulateNotification().  QSignalSpy
 * captures the signals emitted so we can assert on parsed values.
 *
 * Test groups
 * ──────────────────────────────────────────────────────────────────
 * HR parsing     – 8-bit, 16-bit, with RR-interval field
 * CSC parsing    – crank-only, wheel-only, combined, uint16 rollover,
 *                  first-measurement is discarded (delta-only protocol)
 * Power parsing  – basic watts value, negative power (track-stand)
 * FTMS parsing   – speed only, cadence only, power only, all three,
 *                  zero values
 * Trainer sims   – Elite (FTMS), Wahoo KICKR (power+CSC), Garmin Tacx (FTMS+CSC)
 * FTMS control   – ERG target delivery: control handshake, one op in flight,
 *                  control lost/refused/reset recovery, re-send at ride start
 */

#include "crank_stall.h"
#include <QtTest/QtTest>
#include <QSignalSpy>

#include "../../src/btle/btle_hub.h"
#include "../../src/btle/btle_sensor_config.h"
#include "../../src/btle/ftms_control.h"
#include "../../src/btle/simulator_hub.h"
#include "../../src/btle/sensor_connector.h"
#include "../../src/btle/zwift/zwift_click_hub.h"
#include "../../src/btle/zwift/zwift_click_manager.h"
#include "../../src/btle/zwift/zwift_click_protocol.h"
#include "../../src/model/intervalsummaryutil.h"
#include "btle_device_simulator.h"
#include "pm5_data.h"
#include "../../src/btle/btle_sensor_store.h"

// ─────────────────────────────────────────────────────────────────────────────
// Tolerance for floating-point comparisons (km/h or RPM)
// ─────────────────────────────────────────────────────────────────────────────
static constexpr double SPEED_TOLERANCE   = 0.1;  // km/h
static constexpr double CADENCE_TOLERANCE = 1.0;  // RPM

class TstBtleHub : public QObject
{
    Q_OBJECT

private slots:
    void sensorConnector_slotsSkipUnusableSensorsAndFollowMode()
    {
        auto saved = [](BtleSensorRole role, const QString &name, bool enabled = true) {
            BtleSavedSensor sensor;
            sensor.role = role;
            sensor.name = name;
            sensor.address = QStringLiteral("AA:BB:CC:00:00:0%1").arg(int(role));
            sensor.enabled = enabled;
            return sensor;
        };
        QMap<BtleSensorRole, BtleSavedSensor> sensors;
        sensors.insert(BtleSensorRole::Trainer, saved(BtleSensorRole::Trainer, QStringLiteral("KICKR")));
        sensors.insert(BtleSensorRole::Rower, saved(BtleSensorRole::Rower, QStringLiteral("PM5")));
        sensors.insert(BtleSensorRole::HeartRate, saved(BtleSensorRole::HeartRate, QStringLiteral("HRM")));
        sensors.insert(BtleSensorRole::Power, saved(BtleSensorRole::Power, QStringLiteral("Pedals"), false));
        BtleSavedSensor nameless = saved(BtleSensorRole::Oxygen, QString());
        sensors.insert(BtleSensorRole::Oxygen, nameless);

        auto roles = [](const QVector<SensorConnector::Slot> &slotList) {
            QList<BtleSensorRole> result;
            for (const SensorConnector::Slot &slot : slotList) result.append(slot.role);
            return result;
        };
        QCOMPARE(roles(SensorConnector::slotsFor(sensors, false)),
                 (QList<BtleSensorRole>{BtleSensorRole::Trainer, BtleSensorRole::HeartRate}));
        QCOMPARE(roles(SensorConnector::slotsFor(sensors, true)),
                 (QList<BtleSensorRole>{BtleSensorRole::Rower, BtleSensorRole::HeartRate}));

        SensorConnector connector(sensors, false);
        QCOMPARE(connector.sensorSlots().size(), 2);
        QVERIFY(!connector.anyConnected());
        QVERIFY(connector.connectedHubs().isEmpty());
        for (const SensorConnector::Slot &slot : connector.sensorSlots())
            QCOMPARE(slot.status, SensorConnector::Status::Searching);
    }

    // ── Test initialisation ──────────────────────────────────────────────────
    void init();
    void cleanup();

    // ── Heart Rate parsing ───────────────────────────────────────────────────
    void testHr_uint8();
    void testHr_uint16();
    void testHr_uint8WithRR();
    void testHr_zero();
    void testHr_maxBpm();

    // ── CSC (Speed & Cadence) parsing ────────────────────────────────────────
    void testCsc_wheelOnlyFirstPacketGivesNoCadenceSpike();
    void testCsc_implausibleCadenceIsDropped();
    void testCsc_firstMeasurementDiscarded();
    void testCsc_crankOnly();
    void testCsc_wheelOnly();
    void testCsc_combined();
    void testCsc_uint16Rollover();
    void testCsc_standstill();

    // ── Cycling Power parsing ────────────────────────────────────────────────
    void testPower_positive();
    void testPower_zero();
    void testPower_negative();
    void testPower_tooShort_ignored();
    void testPowerBalance_referenceLeft();
    void testPowerBalance_referenceUnknownTreatedAsLeft();
    void testPowerBalance_flagClear_noBalance();
    void testPowerBalance_truncated_powerOnly();
    void testPowerBalance_outOfRange_ignored();
    void testCrankStall_stopsAfterNoRevolutions();
    void testCscCrankCount_stopsTrainerPower();
    void testCscWheelOnlyAfterCrank_zeroesCadence();
    void testPowerWithCrankData_powerStillRead();

    // ── FTMS Indoor Bike Data parsing ────────────────────────────────────────
    void testFtms_speedOnly();
    void testFtms_cadenceOnly();
    void testFtms_powerOnly();
    void testFtmsRower_allFields();
    void testFtmsRower_invalidPace();
    void testFtmsRower_strokeOnly();
    void testFtmsRower_distanceOnly();
    void testFtmsRower_strokeCountAndDistance();
    void testFtmsRower_everyField();
    void testFtmsRower_distanceU24Max();
    void testFtmsRower_truncatedPacket();
    void testPm5_decodeGeneralStatus();
    void testPm5_decodeAdditionalStatus1();
    void testPm5_decodeAdditionalStatus2();
    void testPm5_decodeStrokeAndSplit();
    void testPm5_shortPacketsDecodeNothing();
    void testPm5_hubEmitsRowingMetrics();
    void testPm5_sourceSelection_ftmsIgnoredOncePm5Sends();
    void testPm5_noHeartRateWhenNoStrap();
    void testPm5_deviceInfo();
    void testPm5_uuidAndName();
    void testFtms_allThree();
    void testFtms_zeroValues();
    void testFtms_tooShort_ignored();
    void testFtmsFeature_resistanceSupported();
    void testFtmsFeature_resistanceNotSupported();
    void testDetailsDiscoverySkipsValueReads();

    // ── Brand-specific trainer simulations ───────────────────────────────────
    void testEliteTrainer_singlePacket();
    void testEliteTrainer_sequence();
    void testWahooKickr_powerAndCsc();
    void testWahooKickr_cscRollover();
    void testGarminTacx_ftmsPlusCsc();

    // ── SimulatorHub verification ────────────────────────────────────────────────
    void testSimulator_emitsHr();
    void testSimulator_emitsCadence();
    void testSimulator_emitsSpeed();
    void testSimulator_emitsPower();
    void testSimulator_valuesInRange();
    void testSimulator_stopStopsSignals();

    // ── Short-packet rejection (no crash on truncated data) ──────────────────
    void testHr_tooShort_ignored();
    void testCsc_tooShort_ignored();

    // ── FTMS multi-field layout (field skipping) ─────────────────────────────
    void testFtms_allOptionalFieldsBeforePowerSkipped();
    void testFtms_negativeInstantPower();
    void testFtms_kickrCoreFlags_cadenceAndPowerPresent();
    void testFtms_kickrCoreCapturedPacket();
    void testFtms_truncatedPacket_noPhantomZeros();
    void testFtms_partialPacket_emitsOnlyCompleteFields();
    void testKickrCore_cpsAndFtms_singlePowerStream();
    void testFtmsPlusCsc_cscOwnsCadence();
    void testTrainerSuppliesCadence_data();
    void testTrainerSuppliesCadence();
    void testHrService_firesTrainerProvidesHr();

    // ── SimulatorHub no-op slot verification ─────────────────────────────────
    void testSimulator_noOpSetLoad();
    void testSimulator_noOpSetSlope();

    // ── Battery Level parsing ─────────────────────────────────────────────────
    void testBattery_aboveThreshold_emits();
    void testBattery_atThreshold_emits();
    void testBattery_belowThreshold_emits();
    void testBattery_tooShort_ignored();
    void testBattery_clamped();

    // ── Interval summary power-adherence classification ───────────────────────
    void testIntervalSummary_met_exactTarget();
    void testIntervalSummary_met_upperBoundary();
    void testIntervalSummary_met_lowerBoundary();
    void testIntervalSummary_nearMiss_upperBoundary();
    void testIntervalSummary_nearMiss_lowerBoundary();
    void testIntervalSummary_missed_above();
    void testIntervalSummary_missed_below();
    void testIntervalSummary_zeroTarget_returnsMet();

    // FTMS control point: the ERG target must always reach the trainer
    void ftms_targetWaitsForControlThenIsSent();
    void ftms_oneOpInFlightAndNewestTargetWins();
    void ftms_rideStartResendsTargetTheTrainerAlreadyConfirmed();
    void ftms_controlPermissionLostRequestsControlAndRestoresTarget();
    void ftms_trainerResetRestoresTarget();
    void ftms_targetRefusedForControlRequestsControlAgain();
    void ftms_otherRefusalIsNotRetriedInALoop();
    void ftms_unansweredRequestControlIsRetried();
    void ftms_failedWriteIsRetried();
    void ftms_newConnectionKeepsTheWantedTarget();
    void ftms_refusedControlIsRequestedAgain();
    void ftms_startOrResumeComesBetweenControlAndTarget();
    void ftms_startOrResumeNotSupportedStillSendsTarget();
    void ftms_unansweredStartOrResumeDoesNotHoldTheTargetBack();
    void ftms_trainerStoppedIsResumedAndTargetRestored();
    void ftms_rideStartResumesTheTrainerAgain();
    void ftms_targetSetBeforeTheTrainerIsDiscoveredIsKept();
    void zwiftClick_stopCutsHubsOffBeforeClosingThem();
    void zwiftClick_quickShiftsAllCountEchoesDoNot();
    void ftms_ergAfterSimulationResetsTheTrainerFirst();
    void ftms_simulationAfterErgResetsTheTrainerFirst();
    void ftms_sameRoadAfterErgIsSentAgain();
    void ftms_resistanceAfterSimulationResetsTheTrainerFirst();
    void ftms_resetNotSupportedSendsTheTargetDirectly();
    void ftms_newConnectionResetsTheTrainerOnce();
    void ftms_resetNotSupportedOnConnectStillSendsTarget();

private:
    BtleHub *hub = nullptr;
};

// ─────────────────────────────────────────────────────────────────────────────
void TstBtleHub::init()
{
    delete hub;
    hub = new BtleHub();
}

void TstBtleHub::cleanup()
{
    delete hub;
    hub = nullptr;
}

// ─────────────────────────────────────────────────────────────────────────────
// Heart Rate tests
// ─────────────────────────────────────────────────────────────────────────────

void TstBtleHub::testHr_uint8()
{
    QSignalSpy spy(hub, &BtleHub::signal_hr);
    hub->simulateNotification(BTLE_UUID_HR_MEASUREMENT,
                              BtlePacketBuilder::heartRate(145));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 145);
}

void TstBtleHub::testHr_uint16()
{
    QSignalSpy spy(hub, &BtleHub::signal_hr);
    hub->simulateNotification(BTLE_UUID_HR_MEASUREMENT,
                              BtlePacketBuilder::heartRate(200, /*use16bit=*/true));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 200);
}

void TstBtleHub::testHr_uint8WithRR()
{
    // RR-interval data should be silently ignored; HR must still be parsed.
    QSignalSpy spy(hub, &BtleHub::signal_hr);
    hub->simulateNotification(BTLE_UUID_HR_MEASUREMENT,
                              BtlePacketBuilder::heartRateWithRR(160, 375));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 160);
}

void TstBtleHub::testHr_zero()
{
    QSignalSpy spy(hub, &BtleHub::signal_hr);
    hub->simulateNotification(BTLE_UUID_HR_MEASUREMENT,
                              BtlePacketBuilder::heartRate(0));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 0);
}

void TstBtleHub::testHr_maxBpm()
{
    QSignalSpy spy(hub, &BtleHub::signal_hr);
    hub->simulateNotification(BTLE_UUID_HR_MEASUREMENT,
                              BtlePacketBuilder::heartRate(255));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 255);
}

// ─────────────────────────────────────────────────────────────────────────────
// CSC tests
// ─────────────────────────────────────────────────────────────────────────────

void TstBtleHub::testCsc_firstMeasurementDiscarded()
{
    // First packet establishes the baseline; no signal should be emitted yet.
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);

    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(100, 1024, 50, 512, true, true));

    QCOMPARE(spyCad.count(), 0);
    QCOMPARE(spySpd.count(), 0);
}

void TstBtleHub::testCsc_crankOnly()
{
    // First packet: baseline.  Second packet: exactly 1 crank revolution in
    // exactly 0.5 s (512 ticks at 1/1024 s/tick) → 120 RPM.
    QSignalSpy spy(hub, &BtleHub::signal_cadence);

    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(0, 0, 10, 0, false, true));     // baseline
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(0, 0, 11, 512, false, true));   // +1 rev / 512 ticks

    QCOMPARE(spy.count(), 1);
    // 1 rev × 60 × 1024 / 512 ticks = 120 RPM
    QCOMPARE(spy.at(0).at(1).toInt(), 120);
}

void TstBtleHub::testCsc_wheelOnly()
{
    // 2100 mm wheel (default), 1 rev in 512 ticks (0.5 s) → speed
    // speed_ms = (2.1 m × 1 rev × 1024) / 512 = 4.2 m/s = 15.12 km/h
    QSignalSpy spy(hub, &BtleHub::signal_speed);

    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(0, 0, 0, 0, true, false));      // baseline
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(1, 512, 0, 0, true, false));    // +1 rev / 512 ticks

    QCOMPARE(spy.count(), 1);
    double speed = spy.at(0).at(1).toDouble();
    QVERIFY2(qAbs(speed - 15.12) < SPEED_TOLERANCE,
             qPrintable(QString("Expected ~15.12 km/h, got %1").arg(speed)));
}

void TstBtleHub::testCsc_combined()
{
    // Both crank and wheel data in the same packet.
    // 90 RPM cadence: 1 rev in 682 ticks (61440/682 = 90.08, truncated to 90 RPM)
    // 30 km/h speed with 2100 mm wheel:
    //   speed_ms = 30/3.6 = 8.333 m/s
    //   ticks_per_rev = 2100/1000 × 1024 / 8.333 = 258 ticks
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);

    // Baseline
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(0, 0, 0, 0, true, true));
    // Second packet: +1 crank rev at 682 ticks, +1 wheel rev at 258 ticks
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(1, 258, 1, 682, true, true));

    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spySpd.count(), 1);

    double cadence = spyCad.at(0).at(1).toDouble();
    // 1 × 60 × 1024 / 682 = 90.08 → int 90 RPM
    QVERIFY2(qAbs(cadence - 90.0) <= CADENCE_TOLERANCE,
             qPrintable(QString("Expected ~90 RPM, got %1").arg(cadence)));

    double speed = spySpd.at(0).at(1).toDouble();
    // speed = 2.1 × 1 × 1024 / 258 × 3.6 ≈ 30.0 km/h
    QVERIFY2(qAbs(speed - 30.0) < SPEED_TOLERANCE,
             qPrintable(QString("Expected ~30 km/h, got %1").arg(speed)));
}

void TstBtleHub::testCsc_uint16Rollover()
{
    // Event time is uint16; values wrap around from 65535 to small positive.
    // Rollover-safe subtraction should still yield a correct result.
    // crankTime wraps: prev=65000, next=265 → delta = 65535 - 65000 + 265 + 1 = 801
    // 1 crank rev in 801 ticks → cadence = 1 × 60 × 1024 / 801 ≈ 76.7 RPM
    QSignalSpy spy(hub, &BtleHub::signal_cadence);

    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(0, 0, 0, 65000, false, true));  // baseline
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(0, 0, 1, 265, false, true));    // 1 rev, wrapped time

    QCOMPARE(spy.count(), 1);
    int cadence = spy.at(0).at(1).toInt();
    // 1 × 60 × 1024 / (65535 - 65000 + 265 + 1) = 61440 / 801 ≈ 76
    QVERIFY2(qAbs(cadence - 76) <= 1,
             qPrintable(QString("Expected ~76 RPM after rollover, got %1").arg(cadence)));
}

void TstBtleHub::testCsc_standstill()
{
    // When the same crank values are reported twice, delta revs = 0 and
    // delta time = 0 (or very large), so cadence should be emitted as 0.
    QSignalSpy spy(hub, &BtleHub::signal_cadence);

    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(0, 0, 5, 100, false, true));  // baseline
    // Same cumulative values → no new crank event
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
        BtlePacketBuilder::csc(0, 0, 5, 100, false, true));  // standstill

    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// Cycling Power tests
// ─────────────────────────────────────────────────────────────────────────────

void TstBtleHub::testPower_positive()
{
    QSignalSpy spy(hub, &BtleHub::signal_power);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT,
                              BtlePacketBuilder::cyclingPower(250));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 250);
}

void TstBtleHub::testPower_zero()
{
    QSignalSpy spy(hub, &BtleHub::signal_power);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT,
                              BtlePacketBuilder::cyclingPower(0));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 0);
}

void TstBtleHub::testPower_negative()
{
    // Negative power is theoretically invalid but some implementations send -1
    // as a "no data" sentinel; the parser must not crash.
    QSignalSpy spy(hub, &BtleHub::signal_power);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT,
                              BtlePacketBuilder::cyclingPower(-1));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), -1);
}

void TstBtleHub::testPower_tooShort_ignored()
{
    // A packet with fewer than 4 bytes must be silently discarded.
    QSignalSpy spy(hub, &BtleHub::signal_power);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT,
                              QByteArray::fromHex("0000FF")); // only 3 bytes
    QCOMPARE(spy.count(), 0);
}

// A trainer's cadence and power wind down with its flywheel; the crank count stops at once.
void TstBtleHub::testCrankStall_stopsAfterNoRevolutions()
{
    CrankStall crank;
    QVERIFY(!crank.stopped(0));                    // nothing heard yet
    crank.update(10, 0);
    crank.update(11, 700);
    QVERIFY(!crank.stopped(1000));
    crank.update(11, 2000);
    QVERIFY(!crank.stopped(2000));                 // 1.3 s without a revolution: a slow pedal stroke
    crank.update(11, 3300);
    QVERIFY(crank.stopped(3300));                  // 2.6 s: stopped
    crank.update(12, 4000);
    QVERIFY(!crank.stopped(4000));                 // pedalling again
    crank.update(12, 7000);
    QVERIFY(!crank.stopped(13000));                // the sensor went quiet: no opinion
}

// A trainer's FTMS power winds down with its flywheel after a stop; its
// Speed and Cadence service's crank count stops at once, and zeroes it.
void TstBtleHub::testCscCrankCount_stopsTrainerPower()
{
    QSignalSpy power(hub, &BtleHub::signal_power);
    const QByteArray ftmsCadenceAndPower = QByteArray::fromHex("4500B200C800");   // 89 rpm, 200 W
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("020A000004"));
    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, ftmsCadenceAndPower);
    QCOMPARE(power.last().at(1).toInt(), 200);
    QTest::qWait(static_cast<int>(CrankStall::kStoppedAfterMs) + 100);
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("020A000004"));   // no new revolution
    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, ftmsCadenceAndPower);
    QCOMPARE(power.last().at(1).toInt(), 0);
}

// A trainer that drops the crank count when the crank stops and goes on
// sending its coasting flywheel's wheel count: cadence still falls to 0.
void TstBtleHub::testCscWheelOnlyAfterCrank_zeroesCadence()
{
    QSignalSpy cadence(hub, &BtleHub::signal_cadence);
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("020A000004"));
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("020B000008"));   // one turn in 1 s: 60 rpm
    QCOMPARE(cadence.last().at(1).toInt(), 60);
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("016400000000F0"));
    QCOMPARE(cadence.last().at(1).toInt(), 60);   // a moment without a turn: a slow stroke
    QTest::qWait(static_cast<int>(CrankStall::kStoppedAfterMs) + 100);
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("01C800000000F4"));
    QCOMPARE(cadence.last().at(1).toInt(), 0);
}

// Flags 0x0020 (crank data): power, then crank revolutions and last crank event time.
void TstBtleHub::testPowerWithCrankData_powerStillRead()
{
    QSignalSpy power(hub, &BtleHub::signal_power);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT, QByteArray::fromHex("2000C8000A000004"));
    QCOMPARE(power.count(), 1);
    QCOMPARE(power.at(0).at(1).toInt(), 200);
}

// Cycling Power Measurement (0x2A63) pedal power balance. Packet layout:
// flags (uint16 LE; bit 0 = balance present, bit 1 = reference is left),
// instantaneous power (sint16 LE), then balance (uint8, 1/2 %, valid 0-200).
// signal_balance carries the right pedal share.
void TstBtleHub::testPowerBalance_referenceLeft()
{
    QSignalSpy power(hub, &BtleHub::signal_power);
    QSignalSpy balance(hub, &BtleHub::signal_balance);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT, QByteArray::fromHex("0300FA0068")); // 52 % left
    QCOMPARE(power.count(), 1);
    QCOMPARE(power.at(0).at(1).toInt(), 250);
    QCOMPARE(balance.count(), 1);
    QCOMPARE(balance.at(0).at(1).toInt(), 48);
}

void TstBtleHub::testPowerBalance_referenceUnknownTreatedAsLeft()
{
    QSignalSpy balance(hub, &BtleHub::signal_balance);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT, QByteArray::fromHex("0100FA0058")); // 44 %
    QCOMPARE(balance.count(), 1);
    QCOMPARE(balance.at(0).at(1).toInt(), 56);
}

void TstBtleHub::testPowerBalance_flagClear_noBalance()
{
    QSignalSpy power(hub, &BtleHub::signal_power);
    QSignalSpy balance(hub, &BtleHub::signal_balance);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT, QByteArray::fromHex("0000FA0068"));
    QCOMPARE(power.count(), 1);
    QCOMPARE(balance.count(), 0);
}

void TstBtleHub::testPowerBalance_truncated_powerOnly()
{
    QSignalSpy power(hub, &BtleHub::signal_power);
    QSignalSpy balance(hub, &BtleHub::signal_balance);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT, QByteArray::fromHex("0100FA00"));
    QCOMPARE(power.count(), 1);
    QCOMPARE(balance.count(), 0);
}

void TstBtleHub::testPowerBalance_outOfRange_ignored()
{
    // 0xFF would decode to 128 % left / -28 % right.
    QSignalSpy power(hub, &BtleHub::signal_power);
    QSignalSpy balance(hub, &BtleHub::signal_balance);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT, QByteArray::fromHex("0300FA00FF"));
    QCOMPARE(power.count(), 1);
    QCOMPARE(balance.count(), 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// FTMS Indoor Bike Data tests
// ─────────────────────────────────────────────────────────────────────────────

void TstBtleHub::testFtms_speedOnly()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA,
        BtlePacketBuilder::ftmsIndoorBikeData(25.0, 0.0, 0,
            /*includeSpeed=*/true, /*includeCadence=*/false, /*includePower=*/false));

    QCOMPARE(spySpd.count(), 1);
    QVERIFY2(qAbs(spySpd.at(0).at(1).toDouble() - 25.0) < SPEED_TOLERANCE,
             "Speed mismatch");
    QCOMPARE(spyCad.count(), 0);
    QCOMPARE(spyPwr.count(), 0);
}

void TstBtleHub::testFtms_cadenceOnly()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA,
        BtlePacketBuilder::ftmsIndoorBikeData(0.0, 90.0, 0,
            /*includeSpeed=*/false, /*includeCadence=*/true, /*includePower=*/false));

    QCOMPARE(spySpd.count(), 0);
    QCOMPARE(spyCad.count(), 1);
    // 90 RPM encoded as quint16(90 / 0.5) = 180, decoded as int(180 * 0.5) = 90
    QCOMPARE(spyCad.at(0).at(1).toInt(), 90);
    QCOMPARE(spyPwr.count(), 0);
}

void TstBtleHub::testFtms_powerOnly()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA,
        BtlePacketBuilder::ftmsIndoorBikeData(0.0, 0.0, 300,
            /*includeSpeed=*/false, /*includeCadence=*/false, /*includePower=*/true));

    QCOMPARE(spySpd.count(), 0);
    QCOMPARE(spyCad.count(), 0);
    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 300);
}

// ─────────────────────────────────────────────────────────────────────────────
// FTMS Rower Data (0x2AD1) — Rowing (Beta)
// ─────────────────────────────────────────────────────────────────────────────
void TstBtleHub::testFtmsRower_allFields()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    // 28 spm, 120 strokes, 2:05 /500 m (125 s), 180 W
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA,
        BtlePacketBuilder::ftmsRowerData(28.0, 120, 125, 180));

    // Stroke rate arrives on the cadence channel.
    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 28);

    // Pace arrives on the speed channel as its km/h equivalent: 1800/125 = 14.4.
    QCOMPARE(spySpd.count(), 1);
    QVERIFY2(qAbs(spySpd.at(0).at(1).toDouble() - 14.4) < 0.01, "Pace mismatch");

    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 180);
}

void TstBtleHub::testFtmsRower_invalidPace()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);

    // 0xFFFF pace = invalid per FTMS — must report 0, not a bogus speed.
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA,
        BtlePacketBuilder::ftmsRowerData(30.0, 10, 0xFFFF, 200));

    QCOMPARE(spySpd.count(), 1);
    QCOMPARE(spySpd.at(0).at(1).toDouble(), 0.0);
}

void TstBtleHub::testFtmsRower_strokeOnly()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA,
        BtlePacketBuilder::ftmsRowerData(26.0, 55, 0, 0,
            /*includeStroke=*/true, /*includePace=*/false, /*includePower=*/false));

    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 26);
    QCOMPARE(spySpd.count(), 0);
    QCOMPARE(spyPwr.count(), 0);
}

void TstBtleHub::testFtmsRower_distanceOnly()
{
    QSignalSpy spyDist(hub, &BtleHub::signal_rowerDistance);
    QSignalSpy spyStrokes(hub, &BtleHub::signal_rowerStrokeCount);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);

    BtlePacketBuilder::FtmsRowerFields fields;
    fields.totalDistanceM = 2350;
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA, BtlePacketBuilder::ftmsRowerData(fields));

    QCOMPARE(spyDist.count(), 1);
    QCOMPARE(spyDist.at(0).at(1).toInt(), 2350);
    QCOMPARE(spyStrokes.count(), 0);
    QCOMPARE(spyCad.count(), 0);
}

void TstBtleHub::testFtmsRower_strokeCountAndDistance()
{
    QSignalSpy spyDist(hub, &BtleHub::signal_rowerDistance);
    QSignalSpy spyStrokes(hub, &BtleHub::signal_rowerStrokeCount);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);

    BtlePacketBuilder::FtmsRowerFields fields;
    fields.strokeRateSpm = 24.0;
    fields.strokeCount = 311;
    fields.totalDistanceM = 1500;
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA, BtlePacketBuilder::ftmsRowerData(fields));

    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 24);
    QCOMPARE(spyStrokes.count(), 1);
    QCOMPARE(spyStrokes.at(0).at(1).toInt(), 311);
    QCOMPARE(spyDist.count(), 1);
    QCOMPARE(spyDist.at(0).at(1).toInt(), 1500);
}

void TstBtleHub::testFtmsRower_everyField()
{
    QSignalSpy spyDist(hub, &BtleHub::signal_rowerDistance);
    QSignalSpy spyStrokes(hub, &BtleHub::signal_rowerStrokeCount);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    // Every optional field before power must be skipped by its exact size,
    // or the later ones read garbage.
    BtlePacketBuilder::FtmsRowerFields fields;
    fields.strokeRateSpm = 30.0;
    fields.strokeCount = 1000;
    fields.averageStrokeRateSpm = 27.5;
    fields.totalDistanceM = 70000;
    fields.paceSecPer500 = 110;
    fields.averagePaceSec = 115;
    fields.powerW = 240;
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA, BtlePacketBuilder::ftmsRowerData(fields));

    QCOMPARE(spyCad.at(0).at(1).toInt(), 30);
    QCOMPARE(spyStrokes.at(0).at(1).toInt(), 1000);
    QCOMPARE(spyDist.at(0).at(1).toInt(), 70000);
    QVERIFY(qAbs(spySpd.at(0).at(1).toDouble() - 1800.0 / 110) < 0.01);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 240);
}

void TstBtleHub::testFtmsRower_distanceU24Max()
{
    QSignalSpy spyDist(hub, &BtleHub::signal_rowerDistance);

    BtlePacketBuilder::FtmsRowerFields fields;
    fields.totalDistanceM = 0xFFFFFF;
    fields.powerW = 150;
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA, BtlePacketBuilder::ftmsRowerData(fields));

    QCOMPARE(spyDist.count(), 1);
    QCOMPARE(spyDist.at(0).at(1).toInt(), 16777215);
}

void TstBtleHub::testFtmsRower_truncatedPacket()
{
    QSignalSpy spyDist(hub, &BtleHub::signal_rowerDistance);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    BtlePacketBuilder::FtmsRowerFields fields;
    fields.totalDistanceM = 900;
    fields.powerW = 150;
    QByteArray packet = BtlePacketBuilder::ftmsRowerData(fields);
    packet.chop(3);   // power and the top distance byte missing
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA, packet);

    QCOMPARE(spyDist.count(), 0);
    QCOMPARE(spyPwr.count(), 0);
}

void TstBtleHub::testPm5_decodeGeneralStatus()
{
    const auto status = Pm5::GeneralStatus::parse(BtlePacketBuilder::Pm5Packet::generalStatus(754.32, 2345.6, 118));
    QVERIFY(status.has_value());
    QCOMPARE(status.value_or(Pm5::GeneralStatus()).elapsedSec, 754.32);
    QCOMPARE(status.value_or(Pm5::GeneralStatus()).distanceM, 2345.6);
    QCOMPARE(status.value_or(Pm5::GeneralStatus()).dragFactor, 118);
    QCOMPARE(status.value_or(Pm5::GeneralStatus()).rowingState, 1);

    // u24 maximum on both counters, drag factor at 255.
    const auto max = Pm5::GeneralStatus::parse(BtlePacketBuilder::Pm5Packet::generalStatus(167772.15, 1677721.5, 255));
    QCOMPARE(max.value_or(Pm5::GeneralStatus()).elapsedSec, 167772.15);
    QCOMPARE(max.value_or(Pm5::GeneralStatus()).distanceM, 1677721.5);
    QCOMPARE(max.value_or(Pm5::GeneralStatus()).dragFactor, 255);
}

void TstBtleHub::testPm5_decodeAdditionalStatus1()
{
    const auto status = Pm5::AdditionalStatus1::parse(
        BtlePacketBuilder::Pm5Packet::additionalStatus1(4.167, 28, 152, 120.0, 121.5));
    QVERIFY(status.has_value());
    const Pm5::AdditionalStatus1 value = status.value_or(Pm5::AdditionalStatus1());
    QCOMPARE(value.speedMps, 4.167);
    QCOMPARE(value.strokeRateSpm, 28);
    QCOMPARE(value.heartRateBpm, 152);
    QCOMPARE(value.currentPaceSec, 120.0);
    QCOMPARE(value.averagePaceSec, 121.5);

    // 255 = no heart rate.
    const auto noHr = Pm5::AdditionalStatus1::parse(BtlePacketBuilder::Pm5Packet::additionalStatus1(4.0, 24, 255, 125, 125));
    QCOMPARE(noHr.value_or(Pm5::AdditionalStatus1()).heartRateBpm, 0);
}

void TstBtleHub::testPm5_decodeAdditionalStatus2()
{
    const auto status = Pm5::AdditionalStatus2::parse(
        BtlePacketBuilder::Pm5Packet::additionalStatus2(3, 205, 87, 119.8, 500));
    QVERIFY(status.has_value());
    const Pm5::AdditionalStatus2 value = status.value_or(Pm5::AdditionalStatus2());
    QCOMPARE(value.intervalCount, 3);
    QCOMPARE(value.averagePowerW, 205);
    QCOMPARE(value.totalCalories, 87);
    QCOMPARE(value.splitAveragePaceSec, 120.0);
    QCOMPARE(value.lastSplitTimeSec, 119.8);
    QCOMPARE(value.lastSplitDistanceM, 500);
}

void TstBtleHub::testPm5_decodeStrokeAndSplit()
{
    const auto stroke = Pm5::StrokeData::parse(BtlePacketBuilder::Pm5Packet::strokeData(512.3, 0.82, 1.64, 64));
    QVERIFY(stroke.has_value());
    const Pm5::StrokeData strokeValue = stroke.value_or(Pm5::StrokeData());
    QCOMPARE(strokeValue.distanceM, 512.3);
    QCOMPARE(strokeValue.driveTimeSec, 0.82);
    QCOMPARE(strokeValue.recoveryTimeSec, 1.64);
    QCOMPARE(strokeValue.driveLengthM, 1.40);
    QCOMPARE(strokeValue.strokeCount, 64);

    const auto extra = Pm5::AdditionalStrokeData::parse(BtlePacketBuilder::Pm5Packet::additionalStrokeData(231, 65));
    QCOMPARE(extra.value_or(Pm5::AdditionalStrokeData()).strokePowerW, 231);
    QCOMPARE(extra.value_or(Pm5::AdditionalStrokeData()).strokeCount, 65);

    const auto split = Pm5::SplitData::parse(BtlePacketBuilder::Pm5Packet::splitData(118.7, 500, 2));
    QVERIFY(split.has_value());
    const Pm5::SplitData splitValue = split.value_or(Pm5::SplitData());
    QCOMPARE(splitValue.splitTimeSec, 118.7);
    QCOMPARE(splitValue.splitDistanceM, 500);
    QCOMPARE(splitValue.splitNumber, 2);
}

void TstBtleHub::testPm5_shortPacketsDecodeNothing()
{
    QByteArray general = BtlePacketBuilder::Pm5Packet::generalStatus(10, 10, 100);
    general.chop(1);
    QVERIFY(!Pm5::GeneralStatus::parse(general).has_value());
    QVERIFY(!Pm5::AdditionalStatus1::parse(QByteArray(16, '\0')).has_value());
    QVERIFY(!Pm5::AdditionalStatus2::parse(QByteArray(19, '\0')).has_value());
    QVERIFY(!Pm5::StrokeData::parse(QByteArray(19, '\0')).has_value());
    QVERIFY(!Pm5::SplitData::parse(QByteArray(17, '\0')).has_value());
    QVERIFY(!Pm5::AdditionalStrokeData::parse(QByteArray(8, '\0')).has_value());

    QSignalSpy spyDist(hub, &BtleHub::signal_rowerDistance);
    hub->simulatePm5Notification(Pm5::kGeneralStatus, general);
    QCOMPARE(spyDist.count(), 0);
    QVERIFY(!hub->pm5DataActive());
}

void TstBtleHub::testPm5_hubEmitsRowingMetrics()
{
    QSignalSpy spyDist(hub, &BtleHub::signal_rowerDistance);
    QSignalSpy spyDrag(hub, &BtleHub::signal_rowerDragFactor);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyHr(hub, &BtleHub::signal_hr);
    QSignalSpy spyStrokes(hub, &BtleHub::signal_rowerStrokeCount);
    QSignalSpy spyTiming(hub, &BtleHub::signal_rowerStrokeTiming);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);
    QSignalSpy spySplit(hub, &BtleHub::signal_rowerSplit);

    using namespace BtlePacketBuilder::Pm5Packet;
    hub->simulatePm5Notification(Pm5::kGeneralStatus, generalStatus(300, 1234.5, 121));
    hub->simulatePm5Notification(Pm5::kAdditionalStatus1, additionalStatus1(4.2, 27, 148, 125.0, 126.0));
    hub->simulatePm5Notification(Pm5::kStrokeData, strokeData(1234.5, 0.80, 1.70, 140));
    hub->simulatePm5Notification(Pm5::kAdditionalStroke, additionalStrokeData(212, 140));
    hub->simulatePm5Notification(Pm5::kSplitData, splitData(119.5, 500, 2));

    QVERIFY(hub->pm5DataActive());
    QCOMPARE(spyDist.at(0).at(1).toInt(), 1234);
    QCOMPARE(spyDrag.at(0).at(1).toInt(), 121);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 27);
    QVERIFY(qAbs(spySpd.at(0).at(1).toDouble() - 1800.0 / 125.0) < 0.01);
    QCOMPARE(spyHr.at(0).at(1).toInt(), 148);
    QCOMPARE(spyStrokes.at(0).at(1).toInt(), 140);
    QCOMPARE(spyTiming.at(0).at(1).toDouble(), 0.80);
    QCOMPARE(spyTiming.at(0).at(2).toDouble(), 1.70);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 212);
    QCOMPARE(spySplit.at(0).at(1).toInt(), 2);
    QCOMPARE(spySplit.at(0).at(2).toDouble(), 119.5);
    QCOMPARE(spySplit.at(0).at(3).toInt(), 500);
}

void TstBtleHub::testPm5_sourceSelection_ftmsIgnoredOncePm5Sends()
{
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);
    QSignalSpy spyDist(hub, &BtleHub::signal_rowerDistance);

    // FTMS alone: FTMS is the source.
    BtlePacketBuilder::FtmsRowerFields fields;
    fields.strokeRateSpm = 22.0;
    fields.strokeCount = 10;
    fields.totalDistanceM = 100;
    fields.powerW = 150;
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA, BtlePacketBuilder::ftmsRowerData(fields));
    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyDist.count(), 1);

    // The PM5 service sends: from now on FTMS adds nothing.
    hub->simulatePm5Notification(Pm5::kGeneralStatus,
                                 BtlePacketBuilder::Pm5Packet::generalStatus(60, 120.0, 110));
    QCOMPARE(spyDist.count(), 2);
    hub->simulateNotification(BTLE_UUID_FTMS_ROWER_DATA, BtlePacketBuilder::ftmsRowerData(fields));
    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyDist.count(), 2);
}

void TstBtleHub::testPm5_noHeartRateWhenNoStrap()
{
    QSignalSpy spyHr(hub, &BtleHub::signal_hr);
    QSignalSpy spyBridge(hub, &BtleHub::signal_trainerProvidesHr);
    hub->simulatePm5Notification(Pm5::kAdditionalStatus1,
                                 BtlePacketBuilder::Pm5Packet::additionalStatus1(4.0, 24, 255, 125, 125));
    QCOMPARE(spyHr.count(), 0);
    QCOMPARE(spyBridge.count(), 0);
}

void TstBtleHub::testPm5_deviceInfo()
{
    QSignalSpy spyInfo(hub, &BtleHub::signal_rowerDeviceInfo);
    hub->simulatePm5Notification(Pm5::kSerialNumber, QByteArray("431234567"));
    hub->simulatePm5Notification(Pm5::kHardwareVersion, QByteArray("634"));
    hub->simulatePm5Notification(Pm5::kFirmwareVersion, QByteArray("210", 3) + QByteArray(1, '\0'));
    QCOMPARE(spyInfo.count(), 3);
    QCOMPARE(spyInfo.last().at(0).toString(), QStringLiteral("431234567"));
    QCOMPARE(spyInfo.last().at(1).toString(), QStringLiteral("634"));
    QCOMPARE(spyInfo.last().at(2).toString(), QStringLiteral("210"));
}

void TstBtleHub::testPm5_uuidAndName()
{
    QCOMPARE(Pm5::uuid(Pm5::kRowingService), QBluetoothUuid(QStringLiteral("{CE060030-43E5-11E4-916C-0800200C9A66}")));
    QCOMPARE(Pm5::uuid(Pm5::kStrokeData), QBluetoothUuid(QStringLiteral("{CE060035-43E5-11E4-916C-0800200C9A66}")));
    QVERIFY(Pm5::isPm5Name(QStringLiteral("PM5 431234567 Row")));
    QVERIFY(!Pm5::isPm5Name(QStringLiteral("KICKR CORE 1234")));
    QVERIFY(BtleSensorStore::serviceUuidsForRole(BtleSensorRole::Rower).contains(Pm5::uuid(Pm5::kDiscoveryService)));
}

void TstBtleHub::testFtms_allThree()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA,
        BtlePacketBuilder::ftmsIndoorBikeData(32.4, 88.0, 195));

    QCOMPARE(spySpd.count(), 1);
    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyPwr.count(), 1);

    QVERIFY2(qAbs(spySpd.at(0).at(1).toDouble() - 32.4) < SPEED_TOLERANCE,
             "Speed mismatch");
    // 88.0 / 0.5 = 176, decode: int(176 * 0.5) = 88
    QCOMPARE(spyCad.at(0).at(1).toInt(), 88);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 195);
}

void TstBtleHub::testFtms_zeroValues()
{
    // Trainer at rest must emit zeros (not crash or skip).
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA,
        BtlePacketBuilder::ftmsIndoorBikeData(0.0, 0.0, 0));

    QCOMPARE(spySpd.count(), 1);
    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spySpd.at(0).at(1).toDouble(), 0.0);
    QCOMPARE(spyCad.at(0).at(1).toInt(),    0);
    QCOMPARE(spyPwr.at(0).at(1).toInt(),    0);
}

void TstBtleHub::testFtms_tooShort_ignored()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, QByteArray(1, '\x00'));
    QCOMPARE(spySpd.count(), 0);
}

void TstBtleHub::testFtmsFeature_resistanceSupported()
{
    // 0x2ACC = [Machine Features (4)][Target Setting Features (4)], LE. This is
    // the JetBlack Victory's real value; Target Setting Features = 0x0000E00C,
    // bit2 (Resistance Target Setting) set ⇒ supported = true.
    QSignalSpy spy(hub, &BtleHub::signal_resistanceLevelSupported);
    hub->simulateNotification(BTLE_UUID_FTMS_FEATURE, QByteArray::fromHex("874400000ce00000"));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toBool(), true);
    QVERIFY(hub->resistanceLevelSupported());
}

void TstBtleHub::testFtmsFeature_resistanceNotSupported()
{
    // Target Setting Features = 0x00000008 (bit3 Power only, bit2 clear).
    QSignalSpy spy(hub, &BtleHub::signal_resistanceLevelSupported);
    hub->simulateNotification(BTLE_UUID_FTMS_FEATURE, QByteArray::fromHex("0000000008000000"));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(0).toBool(), false);
    QVERIFY(!hub->resistanceLevelSupported());
}

// ─────────────────────────────────────────────────────────────────────────────
// Trainer simulation tests
// ─────────────────────────────────────────────────────────────────────────────

/**
 * Elite Direto / Suito – single FTMS packet at a realistic indoor workout value.
 * Cadence: 95 RPM, Speed: 34.5 km/h, Power: 230 W.
 */
void TstBtleHub::testEliteTrainer_singlePacket()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    EliteTrainerSim::Reading r{ 34.5, 95.0, 230 };
    hub->simulateNotification(EliteTrainerSim::characteristicUuid(),
                              EliteTrainerSim::buildPacket(r));

    QCOMPARE(spySpd.count(), 1);
    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyPwr.count(), 1);
    QVERIFY2(qAbs(spySpd.at(0).at(1).toDouble() - 34.5) < SPEED_TOLERANCE,
             "Elite speed mismatch");
    QCOMPARE(spyCad.at(0).at(1).toInt(), 95);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 230);
}

/**
 * Elite trainer – a short sequence of increasing-power packets simulating
 * a ramp-up phase (think SFR intervals).
 */
void TstBtleHub::testEliteTrainer_sequence()
{
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    QList<qint16> powerValues = { 150, 175, 200, 225, 250 };
    for (qint16 w : powerValues) {
        EliteTrainerSim::Reading r{ 25.0 + w / 25.0, 85.0, w };
        hub->simulateNotification(EliteTrainerSim::characteristicUuid(),
                                  EliteTrainerSim::buildPacket(r));
    }

    QCOMPARE(spyPwr.count(), powerValues.size());
    for (int i = 0; i < powerValues.size(); ++i) {
        QCOMPARE(spyPwr.at(i).at(1).toInt(), static_cast<int>(powerValues[i]));
    }
}

/**
 * Wahoo KICKR Core – power via Cycling Power + cadence/speed via CSC.
 *
 * 90 RPM cadence: 1 crank rev in 1024/1.5 ≈ 683 ticks
 * 300 W output at 90 RPM
 * Speed: 2100 mm wheel at 90 RPM → ~28.3 km/h (gear dependent in reality,
 *         but the KICKR reports wheel revs directly from flywheel encoder)
 */
void TstBtleHub::testWahooKickr_powerAndCsc()
{
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);

    // Power packet
    hub->simulateNotification(WahooKickrSim::powerCharUuid(),
                              WahooKickrSim::buildPowerPacket(300));

    // CSC baseline then one interval packet (1 crank rev in 683 ticks)
    hub->simulateNotification(WahooKickrSim::cscCharUuid(),
                              WahooKickrSim::buildCscPacket(0, 0, 0, 0));
    hub->simulateNotification(WahooKickrSim::cscCharUuid(),
                              WahooKickrSim::buildCscPacket(1, 258, 1, 683));

    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 300);

    QCOMPARE(spyCad.count(), 1);
    int cadence = spyCad.at(0).at(1).toInt();
    // 1 × 60 × 1024 / 683 ≈ 89.9 → 89 or 90
    QVERIFY2(qAbs(cadence - 90) <= 1,
             qPrintable(QString("Expected ~90 RPM, got %1").arg(cadence)));
}

/**
 * Wahoo KICKR – verify uint16 event-time rollover is handled correctly.
 * This is a common failure point at high cadence (>120 RPM for long sessions).
 */
void TstBtleHub::testWahooKickr_cscRollover()
{
    QSignalSpy spy(hub, &BtleHub::signal_cadence);

    // Start near the uint16 boundary: prevTime = 65400
    hub->simulateNotification(WahooKickrSim::cscCharUuid(),
                              WahooKickrSim::buildCscPacket(0, 0, 0, 65400));
    // After rollover: nextTime = 200 (wrapped), 1 rev
    // deltaTime = (65535 - 65400) + 200 + 1 = 336 ticks
    // cadence = 1 × 60 × 1024 / 336 ≈ 182.9 RPM
    hub->simulateNotification(WahooKickrSim::cscCharUuid(),
                              WahooKickrSim::buildCscPacket(0, 0, 1, 200));

    QCOMPARE(spy.count(), 1);
    int cadence = spy.at(0).at(1).toInt();
    // Expected: ~182 RPM  (very high – simulating a sprint)
    QVERIFY2(cadence > 170 && cadence < 195,
             qPrintable(QString("Expected 170-195 RPM after rollover, got %1").arg(cadence)));
}

/**
 * Garmin Tacx Neo 2 – FTMS for speed + power, separate CSC for cadence.
 */
void TstBtleHub::testGarminTacx_ftmsPlusCsc()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    // FTMS packet: 38.0 km/h, 280 W, no cadence from FTMS
    GarminTacxSim::FtmsReading r{ 38.0, 280 };
    hub->simulateNotification(GarminTacxSim::ftmsCharUuid(),
                              GarminTacxSim::buildFtmsPacket(r));

    // CSC crank-only: baseline + 1 rev in 512 ticks = 120 RPM
    hub->simulateNotification(GarminTacxSim::cscCharUuid(),
                              GarminTacxSim::buildCscCrankPacket(0, 0));
    hub->simulateNotification(GarminTacxSim::cscCharUuid(),
                              GarminTacxSim::buildCscCrankPacket(1, 512));

    QCOMPARE(spySpd.count(), 1);
    QVERIFY2(qAbs(spySpd.at(0).at(1).toDouble() - 38.0) < SPEED_TOLERANCE,
             "Tacx speed mismatch");

    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 280);

    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 120);
}

// ─────────────────────────────────────────────────────────────────────────────
// SimulatorHub verification tests
// ─────────────────────────────────────────────────────────────────────────────

void TstBtleHub::testSimulator_emitsHr()
{
    SimulatorHub sim;
    QSignalSpy spy(&sim, &SimulatorHub::signal_hr);
    sim.start();
    QVERIFY(spy.wait(2000));
    sim.stop();
    QVERIFY(spy.count() > 0);
}

void TstBtleHub::testSimulator_emitsCadence()
{
    SimulatorHub sim;
    QSignalSpy spy(&sim, &SimulatorHub::signal_cadence);
    sim.start();
    QVERIFY(spy.wait(2000));
    sim.stop();
    QVERIFY(spy.count() > 0);
}

void TstBtleHub::testSimulator_emitsSpeed()
{
    SimulatorHub sim;
    QSignalSpy spy(&sim, &SimulatorHub::signal_speed);
    sim.start();
    QVERIFY(spy.wait(2000));
    sim.stop();
    QVERIFY(spy.count() > 0);
}

void TstBtleHub::testSimulator_emitsPower()
{
    SimulatorHub sim;
    QSignalSpy spy(&sim, &SimulatorHub::signal_power);
    sim.start();
    QVERIFY(spy.wait(2000));
    sim.stop();
    QVERIFY(spy.count() > 0);
}

void TstBtleHub::testSimulator_valuesInRange()
{
    SimulatorHub sim;
    QSignalSpy spyHr(&sim,      &SimulatorHub::signal_hr);
    QSignalSpy spyCad(&sim,     &SimulatorHub::signal_cadence);
    QSignalSpy spySpd(&sim,     &SimulatorHub::signal_speed);
    QSignalSpy spyPwr(&sim,     &SimulatorHub::signal_power);

    sim.start();
    QTest::qWait(1500);
    sim.stop();

    QVERIFY(spyHr.count() > 0);
    int hr = spyHr.last().at(1).toInt();
    QVERIFY2(hr >= 110 && hr <= 180,
             qPrintable(QString("HR %1 out of range [110,180]").arg(hr)));

    QVERIFY(spyCad.count() > 0);
    int cad = spyCad.last().at(1).toInt();
    QVERIFY2(cad >= 70 && cad <= 110,
             qPrintable(QString("Cadence %1 out of range [70,110]").arg(cad)));

    QVERIFY(spySpd.count() > 0);
    double spd = spySpd.last().at(1).toDouble();
    QVERIFY2(spd >= 20.0 && spd <= 38.0,
             qPrintable(QString("Speed %1 out of range [20,38]").arg(spd)));

    QVERIFY(spyPwr.count() > 0);
    int pwr = spyPwr.last().at(1).toInt();
    QVERIFY2(pwr >= 150 && pwr <= 260,
             qPrintable(QString("Power %1 out of range [150,260]").arg(pwr)));
}

void TstBtleHub::testSimulator_stopStopsSignals()
{
    SimulatorHub sim;
    QSignalSpy spyHr(&sim, &SimulatorHub::signal_hr);

    sim.start();
    QVERIFY(spyHr.wait(2000));  // at least one signal received
    sim.stop();

    int countAfterStop = spyHr.count();
    QTest::qWait(500);          // wait a bit more – no new signals should arrive
    QCOMPARE(spyHr.count(), countAfterStop);
}

// ─────────────────────────────────────────────────────────────────────────────
// Short-packet rejection tests — no crash on truncated characteristic data
// ─────────────────────────────────────────────────────────────────────────────

/**
 * HR Measurement that is too short to hold even the flags byte should be
 * silently ignored without emitting any signal or crashing.
 */
void TstBtleHub::testHr_tooShort_ignored()
{
    QSignalSpy spy(hub, &BtleHub::signal_hr);
    hub->simulateNotification(BTLE_UUID_HR_MEASUREMENT, QByteArray()); // empty
    hub->simulateNotification(BTLE_UUID_HR_MEASUREMENT, QByteArray(1, 0x00)); // flags-only
    QCOMPARE(spy.count(), 0);
}

/**
 * CSC Measurement with too-short payload for the flags it claims to contain
 * should be silently ignored.
 */
void TstBtleHub::testCsc_tooShort_ignored()
{
    QSignalSpy spy(hub, &BtleHub::signal_cadence);
    // Flags byte claims crank data (bit1), but only 2 bytes follow instead of 5
    QByteArray shortCsc;
    shortCsc.append(char(0x02)); // flags: crank data present
    shortCsc.append(char(0xFF)); // partial crank revs (only 1 byte, needs 4)
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT, shortCsc);
    QCOMPARE(spy.count(), 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// FTMS multi-field layout tests
// ─────────────────────────────────────────────────────────────────────────────

/**
 * FTMS Indoor Bike Data with all optional fields before "Instantaneous Power"
 * present: speed (bit0=0), average speed (bit1=1), cadence (bit2=1),
 * average cadence (bit3=1), total distance (bit4=1), resistance (bit5=1),
 * power (bit6=1).
 * Verifies the parser correctly skips 2+2+2+2+3+2 = 13 bytes before reaching
 * the power field at offset 15 (2 flags + 13 skipped bytes).
 *
 * Raw packet layout (little-endian):
 *   [0-1]  flags  = 0x007E  (bits 1-6 set; bit 0 clear)
 *   [2-3]  speed  = 3800  (38.00 km/h)
 *   [4-5]  avgSpd = 3600
 *   [6-7]  cad    = 180   (90.0 rpm in 0.5 rpm units)
 *   [8-9]  avgCad = 160
 *   [10-12] totalDist = 0x0F4240 = 1 000 000 m (3-byte LE)
 *   [13-14] resistance = 50
 *   [15-16] power = 250 W
 */
void TstBtleHub::testFtms_allOptionalFieldsBeforePowerSkipped()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    // flags: bit0=0 (spd present), bit1=1 (avgSpd present), bit2=1 (cad present),
    //        bit3=1 (avgCad present), bit4=1 (dist present), bit5=1 (res present),
    //        bit6=1 (power present)
    // => 0b01111110 = 0x7E, high byte = 0x00
    QByteArray pkt;
    auto appendLE16 = [&](quint16 v) {
        pkt.append(char(v & 0xFF));
        pkt.append(char((v >> 8) & 0xFF));
    };
    appendLE16(0x007E);     // flags
    appendLE16(3800);       // speed: 38.00 km/h
    appendLE16(3600);       // average speed (skipped)
    appendLE16(180);        // cadence: 90.0 rpm
    appendLE16(160);        // average cadence (skipped)
    // total distance (3 bytes LE, skipped)
    pkt.append(char(0x40)); pkt.append(char(0x42)); pkt.append(char(0x0F));
    appendLE16(50);         // resistance level (skipped)
    appendLE16(250);        // instantaneous power: 250 W

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, pkt);

    QCOMPARE(spySpd.count(), 1);
    QVERIFY2(qAbs(spySpd.at(0).at(1).toDouble() - 38.0) < SPEED_TOLERANCE,
             "FTMS speed with all-fields present mismatch");

    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 90);

    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 250);
}

/**
 * FTMS Indoor Bike Data with a negative Instantaneous Power value.
 * Negative power can occur on trainers with regenerative braking or
 * when the rider free-wheels against a strong tailwind in slope mode.
 * The field is a signed int16 — verify it is decoded as negative watts.
 */
void TstBtleHub::testFtms_negativeInstantPower()
{
    QSignalSpy spy(hub, &BtleHub::signal_power);

    // flags = 0x0044: bit0=0 (speed present), bit2=1 (cadence present),
    // bit6=1 (power present).
    // Build a packet with speed+cadence+power, power = -10 W (int16 LE 0xFFF6)
    QByteArray pkt;
    pkt.append(char(0x44)); pkt.append(char(0x00)); // flags: spd, cad, pwr present
    pkt.append(char(0x00)); pkt.append(char(0x00)); // speed = 0 km/h
    pkt.append(char(0x00)); pkt.append(char(0x00)); // cadence = 0 rpm
    pkt.append(char(0xF6)); pkt.append(char(0xFF)); // power = -10 (int16 LE)

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, pkt);

    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), -10);
}

/**
 * Regression: FTMS Indoor Bike Data as sent by a Wahoo KICKR CORE.
 * Flags 0x0044 = bit 2 (Instantaneous Cadence present) + bit 6
 * (Instantaneous Power present); bit 0 clear, so speed is present too.
 * Bits 2 and 6 mean "present" when SET — only bit 0 ("More Data") is
 * inverted. Built from raw bytes (not BtlePacketBuilder) so the test does
 * not share the encoder's reading of the flags.
 *
 *   [0-1] flags   = 0x0044
 *   [2-3] speed   = 2950 (29.50 km/h)
 *   [4-5] cadence = 176  (88.0 rpm in 0.5 rpm units)
 *   [6-7] power   = 156 W
 */
void TstBtleHub::testFtms_kickrCoreFlags_cadenceAndPowerPresent()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    QByteArray pkt;
    pkt.append(char(0x44)); pkt.append(char(0x00)); // flags
    pkt.append(char(0x86)); pkt.append(char(0x0B)); // speed = 2950
    pkt.append(char(0xB0)); pkt.append(char(0x00)); // cadence = 176
    pkt.append(char(0x9C)); pkt.append(char(0x00)); // power = 156

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, pkt);

    QCOMPARE(spySpd.count(), 1);
    QVERIFY2(qAbs(spySpd.at(0).at(1).toDouble() - 29.5) < SPEED_TOLERANCE,
             "KICKR CORE FTMS speed mismatch");

    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 88);

    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 156);
}

/**
 * Regression: real FTMS Indoor Bike Data packet captured from a Wahoo
 * KICKR CORE (hardware rev 1, firmware 1.3.17), crank turned by hand:
 *   44-00-8E-01-00-00-00-00
 * Flags 0x0044 = speed + cadence + power present. Cadence and power are 0
 * (no load from hand-cranking), but each field must still be read.
 */
void TstBtleHub::testFtms_kickrCoreCapturedPacket()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    const QByteArray pkt = QByteArray::fromHex("44008E0100000000");
    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, pkt);

    QCOMPARE(spySpd.count(), 1);
    QVERIFY2(qAbs(spySpd.at(0).at(1).toDouble() - 3.98) < SPEED_TOLERANCE,
             "KICKR CORE captured packet speed mismatch");

    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 0);

    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 0);
}

/**
 * Flags promise speed + cadence + power but the payload stops after the flags.
 * Missing fields must not be reported as 0 (a phantom 0 rpm trips the default
 * cadence auto-pause and drags the 1 s power average down).
 */
void TstBtleHub::testFtms_truncatedPacket_noPhantomZeros()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, QByteArray::fromHex("4400"));

    QCOMPARE(spySpd.count(), 0);
    QCOMPARE(spyCad.count(), 0);
    QCOMPARE(spyPwr.count(), 0);
}

/**
 * Speed fits but cadence is cut off mid-field: speed is reported, cadence and
 * the power after it are not.
 */
void TstBtleHub::testFtms_partialPacket_emitsOnlyCompleteFields()
{
    QSignalSpy spySpd(hub, &BtleHub::signal_speed);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, QByteArray::fromHex("4400860BB0"));

    QCOMPARE(spySpd.count(), 1);
    QCOMPARE(spyCad.count(), 0);
    QCOMPARE(spyPwr.count(), 0);
}

/**
 * A KICKR CORE exposes Cycling Power (0x2A63) and FTMS Indoor Bike Data
 * (0x2AD2) on one connection and the hub subscribes to both. Once CPS has
 * reported, FTMS power is dropped so the workout sees a single stream.
 */
void TstBtleHub::testKickrCore_cpsAndFtms_singlePowerStream()
{
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);

    const QByteArray ftms = QByteArray::fromHex("4400860BB0009A00"); // 154 W
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT, BtlePacketBuilder::cyclingPower(156));
    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, ftms);
    hub->simulateNotification(BTLE_UUID_POWER_MEASUREMENT, BtlePacketBuilder::cyclingPower(160));
    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA, ftms);

    QCOMPARE(spyPwr.count(), 2);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 156);
    QCOMPARE(spyPwr.at(1).at(1).toInt(), 160);
    // No CSC on this device, so FTMS stays the cadence source.
    QCOMPARE(spyCad.count(), 2);
}

/**
 * A device with a CSC crank sensor and FTMS cadence: CSC owns cadence, FTMS
 * still provides power.
 */
void TstBtleHub::testFtmsPlusCsc_cscOwnsCadence()
{
    QSignalSpy spyCad(hub, &BtleHub::signal_cadence);
    QSignalSpy spyPwr(hub, &BtleHub::signal_power);

    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
                              GarminTacxSim::buildCscCrankPacket(0, 0));
    hub->simulateNotification(BTLE_UUID_FTMS_BIKE_DATA,
                              BtlePacketBuilder::ftmsIndoorBikeData(30.0, 60.0, 200));
    hub->simulateNotification(BTLE_UUID_CSC_MEASUREMENT,
                              GarminTacxSim::buildCscCrankPacket(1, 512));

    QCOMPARE(spyCad.count(), 1);
    QCOMPARE(spyCad.at(0).at(1).toInt(), 120);
    QCOMPARE(spyPwr.count(), 1);
    QCOMPARE(spyPwr.at(0).at(1).toInt(), 200);
}

void TstBtleHub::testTrainerSuppliesCadence_data()
{
    QTest::addColumn<QList<BtleSensorRole>>("roles");
    QTest::addColumn<bool>("expected");

    QTest::newRow("trainer only")
        << QList<BtleSensorRole>{BtleSensorRole::Trainer} << true;
    QTest::newRow("trainer + power meter")
        << QList<BtleSensorRole>{BtleSensorRole::Trainer, BtleSensorRole::Power} << true;
    QTest::newRow("trainer + cadence sensor")
        << QList<BtleSensorRole>{BtleSensorRole::Trainer, BtleSensorRole::CadenceSpeed} << false;
    QTest::newRow("rower + cadence sensor")
        << QList<BtleSensorRole>{BtleSensorRole::Rower, BtleSensorRole::CadenceSpeed} << true;
}

void TstBtleHub::testTrainerSuppliesCadence()
{
    QFETCH(QList<BtleSensorRole>, roles);
    QFETCH(bool, expected);
    QCOMPARE(trainerSuppliesCadence(roles), expected);
}

/**
 * The trainer bridges its HR strap over a standard 0x180D Heart Rate service
 * (the JetBlack Victory does this). The first such reading latches
 * signal_trainerProvidesHr — once per connection — so the UI can mark the Heart
 * Rate slot "provided by trainer".
 */
void TstBtleHub::testHrService_firesTrainerProvidesHr()
{
    QSignalSpy spy(hub, &BtleHub::signal_trainerProvidesHr);

    hub->simulateNotification(0x2A37, BtlePacketBuilder::heartRate(138));
    QCOMPARE(spy.count(), 1);

    hub->simulateNotification(0x2A37, BtlePacketBuilder::heartRate(141));
    QCOMPARE(spy.count(), 1); // latched: once per connection
}

// ─────────────────────────────────────────────────────────────────────────────
// SimulatorHub no-op slot tests
// ─────────────────────────────────────────────────────────────────────────────

/**
 * SimulatorHub::setLoad() and setSlope() are no-ops (the simulator ignores
 * ERG load commands). Verify they do not crash and do not emit any extra signal.
 */
void TstBtleHub::testSimulator_noOpSetLoad()
{
    SimulatorHub sim;
    QSignalSpy spyPwr(&sim, &SimulatorHub::signal_power);
    // setLoad must not crash even when the simulator is not running
    sim.setLoad(0, 250.0);
    sim.setLoad(1, 0.0);
    // No power signal should be emitted by a load command
    QTest::qWait(50);
    QCOMPARE(spyPwr.count(), 0);
}

void TstBtleHub::testSimulator_noOpSetSlope()
{
    SimulatorHub sim;
    QSignalSpy spySpd(&sim, &SimulatorHub::signal_speed);
    sim.setSlope(0, 5.0);
    sim.setSlope(0, -3.0);
    QTest::qWait(50);
    QCOMPARE(spySpd.count(), 0);
}

// ─────────────────────────────────────────────────────────────────────────────
// Battery Level parsing tests (issue #156)
// ─────────────────────────────────────────────────────────────────────────────

/// Empty payload — must be silently ignored, no signal emitted.
void TstBtleHub::testBattery_tooShort_ignored()
{
    QSignalSpy spy(hub, &BtleHub::signal_battery);
    hub->simulateNotification(BTLE_UUID_BATTERY_LEVEL, QByteArray());
    QCOMPARE(spy.count(), 0);
}

/// Battery level at 15% — signal emitted with correct percentage.
void TstBtleHub::testBattery_belowThreshold_emits()
{
    QSignalSpy spy(hub, &BtleHub::signal_battery);
    hub->simulateNotification(BTLE_UUID_BATTERY_LEVEL, QByteArray(1, char(15)));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 15);
}

/// At the threshold boundary (exactly threshold value) — signal emitted.
void TstBtleHub::testBattery_atThreshold_emits()
{
    QSignalSpy spy(hub, &BtleHub::signal_battery);
    hub->simulateNotification(BTLE_UUID_BATTERY_LEVEL, QByteArray(1, char(20)));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 20);
}

/// Above threshold (75%) — signal still emitted (threshold filtering is in WorkoutDialog).
void TstBtleHub::testBattery_aboveThreshold_emits()
{
    QSignalSpy spy(hub, &BtleHub::signal_battery);
    hub->simulateNotification(BTLE_UUID_BATTERY_LEVEL, QByteArray(1, char(75)));
    // BtleHub emits for any reading; WorkoutDialog applies the threshold
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 75);
}

/// Value > 100 must be clamped to 100.
void TstBtleHub::testBattery_clamped()
{
    QSignalSpy spy(hub, &BtleHub::signal_battery);
    hub->simulateNotification(BTLE_UUID_BATTERY_LEVEL, QByteArray(1, char(200)));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toInt(), 100);
}

// ─────────────────────────────────────────────────────────────────────────────
// Interval summary — power-adherence classification
// ─────────────────────────────────────────────────────────────────────────────
using PA = IntervalSummaryUtil::PowerAdherence;

void TstBtleHub::testIntervalSummary_met_exactTarget()
{
    QCOMPARE(IntervalSummaryUtil::classifyPowerAdherence(200.0, 200.0), PA::Met);
}

void TstBtleHub::testIntervalSummary_met_upperBoundary()
{
    // exactly +5% → still Met
    QCOMPARE(IntervalSummaryUtil::classifyPowerAdherence(210.0, 200.0), PA::Met);
}

void TstBtleHub::testIntervalSummary_met_lowerBoundary()
{
    // exactly -5% → still Met
    QCOMPARE(IntervalSummaryUtil::classifyPowerAdherence(190.0, 200.0), PA::Met);
}

void TstBtleHub::testIntervalSummary_nearMiss_upperBoundary()
{
    // +7% → NearMiss
    QCOMPARE(IntervalSummaryUtil::classifyPowerAdherence(214.0, 200.0), PA::NearMiss);
}

void TstBtleHub::testIntervalSummary_nearMiss_lowerBoundary()
{
    // -7% → NearMiss
    QCOMPARE(IntervalSummaryUtil::classifyPowerAdherence(186.0, 200.0), PA::NearMiss);
}

void TstBtleHub::testIntervalSummary_missed_above()
{
    // +15% → Missed
    QCOMPARE(IntervalSummaryUtil::classifyPowerAdherence(230.0, 200.0), PA::Missed);
}

void TstBtleHub::testIntervalSummary_missed_below()
{
    // -15% → Missed
    QCOMPARE(IntervalSummaryUtil::classifyPowerAdherence(170.0, 200.0), PA::Missed);
}

void TstBtleHub::testIntervalSummary_zeroTarget_returnsMet()
{
    // no power target (e.g. HR-only or free-ride interval) → always Met
    QCOMPARE(IntervalSummaryUtil::classifyPowerAdherence(0.0, 0.0), PA::Met);
}

// ─────────────────────────────────────────────────────────────────────────────
void TstBtleHub::testCsc_wheelOnlyFirstPacketGivesNoCadenceSpike()
{
    BtleHub hub;
    QSignalSpy cadence(&hub, &BtleHub::signal_cadence);
    // Wheel only, then wheel + crank with a counter that has been running for a while.
    hub.simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("01" "01000000" "0004"));
    hub.simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("03" "02000000" "0008" "e803" "0010"));
    QVERIFY(cadence.isEmpty());
    // One turn in 1024/1024 s: 60 rpm.
    hub.simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("03" "03000000" "000c" "e903" "0014"));
    QCOMPARE(cadence.size(), 1);
    QCOMPARE(cadence.first().at(1).toInt(), 60);
}

void TstBtleHub::testCsc_implausibleCadenceIsDropped()
{
    BtleHub hub;
    QSignalSpy cadence(&hub, &BtleHub::signal_cadence);
    hub.simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("02" "0000" "0000"));
    hub.simulateNotification(BTLE_UUID_CSC_MEASUREMENT, QByteArray::fromHex("02" "2800" "0004"));   // 40 revs in 1 s
    QVERIFY(cadence.isEmpty());
}

// ─────────────────────────────────────────────────────────────────────────────
// FTMS control point (ERG delivery). Regression guard for v0.0.350: the trainer
// link outlives rides, and a trainer that dropped control (or never set it up)
// kept every ERG target queued, so the trainer stayed at its default load.
// ─────────────────────────────────────────────────────────────────────────────
namespace {
const QByteArray kRequestControl = QByteArray(1, '\x00');
const QByteArray kStartOrResume = QByteArray(1, '\x07');
const QByteArray kReset = QByteArray(1, '\x01');

QByteArray flatRoad()
{
    QByteArray command(7, '\0');
    command[0] = 0x11;
    return command;
}

QByteArray resistanceLevel(int tenths)
{
    QByteArray command(3, '\0');
    command[0] = 0x04;
    command[1] = char(tenths & 0xFF);
    command[2] = char((tenths >> 8) & 0xFF);
    return command;
}

QByteArray targetPower(int watts)
{
    QByteArray command(3, '\0');
    command[0] = 0x05;
    command[1] = char(watts & 0xFF);
    command[2] = char((watts >> 8) & 0xFF);
    return command;
}

QByteArray answer(quint8 opcode, quint8 result)
{
    QByteArray indication(3, '\0');
    indication[0] = char(0x80);
    indication[1] = char(opcode);
    indication[2] = char(result);
    return indication;
}

QByteArray lastWrite(const QSignalSpy &writes)
{
    return writes.isEmpty() ? QByteArray() : writes.last().at(0).toByteArray();
}

// The first grant on a connection is followed by Reset, which drops control.
void clearConnectMode(FtmsControl &control, QSignalSpy &writes)
{
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x01));
    QCOMPARE(lastWrite(writes), kRequestControl);
    control.onControlPointIndication(answer(0x00, 0x01));
}

void grantControl(FtmsControl &control, QSignalSpy &writes)
{
    control.setReady();
    QCOMPARE(lastWrite(writes), kRequestControl);
    control.onControlPointIndication(answer(0x00, 0x01));
    QVERIFY(control.controlGranted());
    clearConnectMode(control, writes);
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
}

void grantAgain(FtmsControl &control, QSignalSpy &writes)
{
    QCOMPARE(lastWrite(writes), kRequestControl);
    control.onControlPointIndication(answer(0x00, 0x01));
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
}
} // namespace

void TstBtleHub::ftms_targetWaitsForControlThenIsSent()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    control.setTarget(targetPower(150));
    QCOMPARE(writes.count(), 0);

    control.setReady();
    QCOMPARE(lastWrite(writes), kRequestControl);
    control.onControlPointIndication(answer(0x00, 0x01));
    clearConnectMode(control, writes);
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(lastWrite(writes), targetPower(150));
    QCOMPARE(writes.count(), 5);
}

void TstBtleHub::ftms_oneOpInFlightAndNewestTargetWins()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);

    control.setTarget(targetPower(100));
    QCOMPARE(lastWrite(writes), targetPower(100));
    const int sent = writes.count();
    control.setTarget(targetPower(120));
    control.setTarget(targetPower(150));
    QCOMPARE(writes.count(), sent);

    control.onControlPointIndication(answer(0x05, 0x01));
    QCOMPARE(writes.count(), sent + 1);
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_rideStartResendsTargetTheTrainerAlreadyConfirmed()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(150));
    control.onControlPointIndication(answer(0x05, 0x01));

    const int sent = writes.count();
    control.setTarget(targetPower(150));
    QCOMPARE(writes.count(), sent);   // a confirmed duplicate is not BLE noise

    control.reassert();
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(writes.count(), sent + 2);
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_controlPermissionLostRequestsControlAndRestoresTarget()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(150));
    control.onControlPointIndication(answer(0x05, 0x01));

    control.onMachineStatus(QByteArray(1, char(0xFF)));
    QVERIFY(!control.controlGranted());
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_trainerResetRestoresTarget()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(200));
    control.onControlPointIndication(answer(0x05, 0x01));

    control.onMachineStatus(QByteArray(1, char(0x01)));
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), targetPower(200));
}

void TstBtleHub::ftms_targetRefusedForControlRequestsControlAgain()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(150));

    control.onControlPointIndication(answer(0x05, 0x05));   // control not permitted
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_otherRefusalIsNotRetriedInALoop()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(4000));
    control.onControlPointIndication(answer(0x05, 0x03));   // invalid parameter
    const int sent = writes.count();
    QTest::qWait(50);
    QCOMPARE(writes.count(), sent);

    control.setTarget(targetPower(150));
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_unansweredRequestControlIsRetried()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    control.setTarget(targetPower(150));
    control.setReady();
    QCOMPARE(writes.count(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(writes.count(), 2, FtmsControl::kOpTimeoutMs + 1000);
    QCOMPARE(lastWrite(writes), kRequestControl);
    control.onControlPointIndication(answer(0x00, 0x01));
    clearConnectMode(control, writes);
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_failedWriteIsRetried()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(150));
    const int sent = writes.count();
    control.onWriteFailed();
    QTRY_COMPARE_WITH_TIMEOUT(writes.count(), sent + 1, FtmsControl::kRetryDelayMs + 1000);
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_newConnectionKeepsTheWantedTarget()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(150));
    control.onControlPointIndication(answer(0x05, 0x01));

    control.reset();
    QVERIFY(!control.controlGranted());
    grantControl(control, writes);
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_refusedControlIsRequestedAgain()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    control.setTarget(targetPower(150));
    control.setReady();
    control.onControlPointIndication(answer(0x00, 0x05));
    QVERIFY(!control.controlGranted());
    QTRY_COMPARE_WITH_TIMEOUT(writes.count(), 2, FtmsControl::kRetryDelayMs + 1000);
    QCOMPARE(lastWrite(writes), kRequestControl);
    control.onControlPointIndication(answer(0x00, 0x01));
    clearConnectMode(control, writes);
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(lastWrite(writes), targetPower(150));
}

// Some trainers (Van Rysel D100, PR #529) acknowledge Set Target Power without
// Start or Resume and keep their old resistance.
void TstBtleHub::ftms_startOrResumeComesBetweenControlAndTarget()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    control.setTarget(targetPower(150));
    control.setReady();
    control.onControlPointIndication(answer(0x00, 0x01));
    clearConnectMode(control, writes);
    QCOMPARE(lastWrite(writes), kStartOrResume);
    QCOMPARE(writes.count(), 4);   // the target waits for the answer
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_startOrResumeNotSupportedStillSendsTarget()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    control.setTarget(targetPower(150));
    control.setReady();
    control.onControlPointIndication(answer(0x00, 0x01));
    clearConnectMode(control, writes);
    control.onControlPointIndication(answer(0x07, 0x02));   // op code not supported
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_unansweredStartOrResumeDoesNotHoldTheTargetBack()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    control.setTarget(targetPower(150));
    control.setReady();
    control.onControlPointIndication(answer(0x00, 0x01));
    clearConnectMode(control, writes);
    QCOMPARE(lastWrite(writes), kStartOrResume);
    QTRY_COMPARE_WITH_TIMEOUT(lastWrite(writes), targetPower(150), FtmsControl::kOpTimeoutMs + 1000);
    QCOMPARE(writes.count(), 5);
}

void TstBtleHub::ftms_trainerStoppedIsResumedAndTargetRestored()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(150));
    control.onControlPointIndication(answer(0x05, 0x01));

    control.onMachineStatus(QByteArray(1, char(0x02)));   // stopped or paused
    QVERIFY(control.controlGranted());
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(lastWrite(writes), targetPower(150));
}

void TstBtleHub::ftms_rideStartResumesTheTrainerAgain()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(150));
    control.onControlPointIndication(answer(0x05, 0x01));

    control.reassert();
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(lastWrite(writes), targetPower(150));
}

// A workout wired to the trainer while it reconnects sets its target before
// the FTMS service is back; that target must reach the trainer afterwards.
void TstBtleHub::ftms_targetSetBeforeTheTrainerIsDiscoveredIsKept()
{
    BtleHub trainer;
    trainer.setLoad(1, 150);
    auto *control = trainer.findChild<FtmsControl*>();
    QVERIFY(control);
    QCOMPARE(control->target(), targetPower(150));
}

// On Windows a controller reports its link closed while it is being torn down;
// that report used to reach forgetHub mid-stop() and crashed the app when
// Simulated Sensors was switched on.
void TstBtleHub::zwiftClick_stopCutsHubsOffBeforeClosingThem()
{
    ZwiftClickManager manager;
    manager.connectDevice(QBluetoothDeviceInfo(QBluetoothAddress(QStringLiteral("11:22:33:44:55:01")),
                                               QStringLiteral("Zwift Ride"), 0));
    manager.connectDevice(QBluetoothDeviceInfo(QBluetoothAddress(QStringLiteral("11:22:33:44:55:02")),
                                               QStringLiteral("Zwift Ride"), 0));
    const QList<ZwiftClickHub*> hubs = manager.findChildren<ZwiftClickHub*>();
    QCOMPARE(hubs.size(), 2);
    QSignalSpy dropped(&manager, &ZwiftClickManager::deviceDisconnected);
    QSignalSpy changed(&manager, &ZwiftClickManager::connectionChanged);

    manager.stop();
    for (ZwiftClickHub *hub : hubs) {
        emit hub->disconnected();
        emit hub->connectionError(QStringLiteral("closed"));
    }
    QCOMPARE(dropped.count(), 0);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(manager.connectedCount(), 0);

    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(manager.findChildren<ZwiftClickHub*>().isEmpty());
}

void TstBtleHub::zwiftClick_quickShiftsAllCountEchoesDoNot()
{
    ZwiftClickManager manager;
    manager.connectDevice(QBluetoothDeviceInfo(QBluetoothAddress(QStringLiteral("11:22:33:44:55:01")), QStringLiteral("Zwift Click"), 0));
    manager.connectDevice(QBluetoothDeviceInfo(QBluetoothAddress(QStringLiteral("11:22:33:44:55:02")), QStringLiteral("Zwift Click"), 0));
    const QList<ZwiftClickHub*> hubs = manager.findChildren<ZwiftClickHub*>();
    QCOMPARE(hubs.size(), 2);
    QSignalSpy ups(&manager, &ZwiftClickManager::shiftUp);
    for (int press = 1; press <= 3; ++press) {
        emit hubs.at(0)->buttonPressed(ZwiftClick::ButtonYBit);
        QCOMPARE(ups.count(), press);   // at once
        emit hubs.at(0)->buttonPressed(ZwiftClick::ButtonYBit);   // a bounce
        emit hubs.at(1)->buttonPressed(ZwiftClick::ButtonYBit);   // the pair's echo
        QCOMPARE(ups.count(), press);
        QTest::qWait(120);
    }
}

// Qt's BlueZ backend marks a service discovered only after its last
// FullDiscovery value read succeeds; one NotPermitted descriptor (Van Rysel
// D100, PR #529) left FTMS discovering forever, so ERG was never set up. The
// values the hub needs are read explicitly instead.
void TstBtleHub::testDetailsDiscoverySkipsValueReads()
{
    QCOMPARE(BtleHub::kDetailsDiscoveryMode, QLowEnergyService::SkipValueDiscovery);
}

// 28 Nov (v0.0.353): closing a ride put the trainer on a flat road (0x11); the
// next ride's Set Target Power was confirmed every second but the trainer
// stayed on the flat road at ~50 W. A fresh connection used to clear the mode.
void TstBtleHub::ftms_ergAfterSimulationResetsTheTrainerFirst()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(248));
    control.onControlPointIndication(answer(0x05, 0x01));
    control.setTarget(flatRoad());                       // the ride closes
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x01));
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), flatRoad());
    control.onControlPointIndication(answer(0x11, 0x01));

    control.reassert();                                  // the next ride starts
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.setTarget(targetPower(142));
    control.onControlPointIndication(answer(0x07, 0x04));   // already started
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x01));
    QVERIFY(!control.controlGranted());
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), targetPower(142));
}

void TstBtleHub::ftms_simulationAfterErgResetsTheTrainerFirst()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(targetPower(200));
    control.onControlPointIndication(answer(0x05, 0x01));
    control.setTarget(resistanceLevel(40));
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x01));
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), resistanceLevel(40));
}

// Watts lock on a course: the road, ERG while locked, then the very same road
// again: it must reach the trainer even though it was confirmed before.
void TstBtleHub::ftms_sameRoadAfterErgIsSentAgain()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(flatRoad());
    control.onControlPointIndication(answer(0x11, 0x01));
    control.setTarget(targetPower(216));
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x01));
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), targetPower(216));
    control.onControlPointIndication(answer(0x05, 0x01));
    control.setTarget(targetPower(217));
    QCOMPARE(lastWrite(writes), targetPower(217));   // within ERG: no reset
    control.onControlPointIndication(answer(0x05, 0x01));
    control.setTarget(flatRoad());
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x01));
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), flatRoad());
}

// 28 Nov course: the ride before left the trainer a flat road (0x11); the
// course's Resistance Level commands were confirmed and ignored.
void TstBtleHub::ftms_resistanceAfterSimulationResetsTheTrainerFirst()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(flatRoad());
    control.onControlPointIndication(answer(0x11, 0x01));
    control.setTarget(resistanceLevel(14));
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x01));
    grantAgain(control, writes);
    QCOMPARE(lastWrite(writes), resistanceLevel(14));
    control.onControlPointIndication(answer(0x04, 0x01));

    // Gear changes within the same mode need no reset.
    const int sent = writes.count();
    control.setTarget(resistanceLevel(18));
    QCOMPARE(writes.count(), sent + 1);
    QCOMPARE(lastWrite(writes), resistanceLevel(18));
    control.onControlPointIndication(answer(0x04, 0x01));
    control.setTarget(targetPower(150));
    QCOMPARE(lastWrite(writes), kReset);
}

void TstBtleHub::ftms_resetNotSupportedSendsTheTargetDirectly()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(flatRoad());
    control.onControlPointIndication(answer(0x11, 0x01));
    control.setTarget(targetPower(150));
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x02));   // op code not supported
    QVERIFY(control.controlGranted());
    QCOMPARE(lastWrite(writes), targetPower(150));
    control.onControlPointIndication(answer(0x05, 0x01));

    control.setTarget(flatRoad());   // not asked again on this connection
    QCOMPARE(lastWrite(writes), flatRoad());
}

// 28 Nov (v0.0.354): the trainer was still a flat road from the previous app
// run, so the first ride's ERG target was confirmed and ignored. Every new
// connection resets the trainer once, then needs no second reset.
void TstBtleHub::ftms_newConnectionResetsTheTrainerOnce()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    grantControl(control, writes);
    control.setTarget(flatRoad());
    control.onControlPointIndication(answer(0x11, 0x01));

    control.reset();                       // the app restarts / reconnects
    control.setTarget(targetPower(141));
    control.setReady();
    control.onControlPointIndication(answer(0x00, 0x01));
    QCOMPARE(lastWrite(writes), kReset);   // not the target
    control.onControlPointIndication(answer(0x01, 0x01));
    QVERIFY(!control.controlGranted());
    QCOMPARE(lastWrite(writes), kRequestControl);
    control.onControlPointIndication(answer(0x00, 0x01));
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(lastWrite(writes), targetPower(141));
    control.onControlPointIndication(answer(0x05, 0x01));

    control.reassert();                    // ride start on the same connection
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x04));
    QCOMPARE(lastWrite(writes), targetPower(141));   // re-sent, no reset
    control.onControlPointIndication(answer(0x05, 0x01));
    const int sent = writes.count();
    control.setTarget(targetPower(142));
    QCOMPARE(writes.count(), sent + 1);
    QCOMPARE(lastWrite(writes), targetPower(142));
}

void TstBtleHub::ftms_resetNotSupportedOnConnectStillSendsTarget()
{
    FtmsControl control;
    QSignalSpy writes(&control, &FtmsControl::writeRequested);
    control.setTarget(targetPower(150));
    control.setReady();
    control.onControlPointIndication(answer(0x00, 0x01));
    QCOMPARE(lastWrite(writes), kReset);
    control.onControlPointIndication(answer(0x01, 0x02));   // op code not supported
    QVERIFY(control.controlGranted());
    QCOMPARE(lastWrite(writes), kStartOrResume);
    control.onControlPointIndication(answer(0x07, 0x01));
    QCOMPARE(lastWrite(writes), targetPower(150));
}

QTEST_MAIN(TstBtleHub)
#include "tst_btle_hub.moc"
