// BtleHubWasm (the web build's hub) decodes FTMS Rower Data with the same
// shared decoder as the desktop BtleHub, and its cycling data is unchanged.
#include <QSignalSpy>
#include <QtTest/QtTest>

#include "../../src/btle/btle_hub_wasm.h"
#include "../btle/btle_device_simulator.h"

using BtlePacketBuilder::FtmsRowerFields;

class TestBtleHubWasm : public QObject
{
    Q_OBJECT

private slots:
    void rowerData_emitsStrokeRatePacePowerAndTotals();
    void rowerData_noPaceReportsZeroSpeed();
    void rowerData_truncatedPacketKeepsLeadingFields();
    void rowerData_cyclingPowerMeterOwnsPower();
    void indoorBikeData_unchanged();
};

void TestBtleHubWasm::rowerData_emitsStrokeRatePacePowerAndTotals()
{
    BtleHubWasm hub;
    QSignalSpy cadence(&hub, &BtleHubWasm::signal_cadence);
    QSignalSpy speed(&hub, &BtleHubWasm::signal_speed);
    QSignalSpy power(&hub, &BtleHubWasm::signal_power);
    QSignalSpy distance(&hub, &BtleHubWasm::signal_rowerDistance);
    QSignalSpy strokes(&hub, &BtleHubWasm::signal_rowerStrokeCount);

    FtmsRowerFields fields;
    fields.strokeRateSpm = 24.0;
    fields.strokeCount = 312;
    fields.totalDistanceM = 2750;
    fields.paceSecPer500 = 120;
    fields.powerW = 205;
    hub.simulateNotification(0x2AD1, BtlePacketBuilder::ftmsRowerData(fields));

    QCOMPARE(cadence.count(), 1);
    QCOMPARE(cadence.at(0).at(1).toInt(), 24);
    QCOMPARE(strokes.count(), 1);
    QCOMPARE(strokes.at(0).at(1).toInt(), 312);
    QCOMPARE(distance.count(), 1);
    QCOMPARE(distance.at(0).at(1).toInt(), 2750);
    QCOMPARE(speed.count(), 1);
    QCOMPARE(speed.at(0).at(1).toDouble(), 15.0); // 2:00 /500 m = 15 km/h
    QCOMPARE(power.count(), 1);
    QCOMPARE(power.at(0).at(1).toInt(), 205);
    QCOMPARE(cadence.at(0).at(0).toInt(), 1);
}

void TestBtleHubWasm::rowerData_noPaceReportsZeroSpeed()
{
    BtleHubWasm hub;
    QSignalSpy speed(&hub, &BtleHubWasm::signal_speed);

    FtmsRowerFields fields;
    fields.paceSecPer500 = 0xFFFF;
    hub.simulateNotification(0x2AD1, BtlePacketBuilder::ftmsRowerData(fields));

    QCOMPARE(speed.count(), 1);
    QCOMPARE(speed.at(0).at(1).toDouble(), 0.0);
}

void TestBtleHubWasm::rowerData_truncatedPacketKeepsLeadingFields()
{
    BtleHubWasm hub;
    QSignalSpy cadence(&hub, &BtleHubWasm::signal_cadence);
    QSignalSpy power(&hub, &BtleHubWasm::signal_power);

    FtmsRowerFields fields;
    fields.strokeRateSpm = 30.0;
    fields.strokeCount = 5;
    fields.powerW = 180;
    QByteArray packet = BtlePacketBuilder::ftmsRowerData(fields);
    packet.chop(1);
    hub.simulateNotification(0x2AD1, packet);

    QCOMPARE(cadence.count(), 1);
    QCOMPARE(power.count(), 0);
}

void TestBtleHubWasm::rowerData_cyclingPowerMeterOwnsPower()
{
    BtleHubWasm hub;
    QSignalSpy power(&hub, &BtleHubWasm::signal_power);

    hub.simulateNotification(0x2A63, QByteArray::fromHex("0000fa00")); // 250 W
    FtmsRowerFields fields;
    fields.powerW = 180;
    hub.simulateNotification(0x2AD1, BtlePacketBuilder::ftmsRowerData(fields));

    QCOMPARE(power.count(), 1);
    QCOMPARE(power.at(0).at(1).toInt(), 250);
}

void TestBtleHubWasm::indoorBikeData_unchanged()
{
    BtleHubWasm hub;
    QSignalSpy cadence(&hub, &BtleHubWasm::signal_cadence);
    QSignalSpy speed(&hub, &BtleHubWasm::signal_speed);
    QSignalSpy power(&hub, &BtleHubWasm::signal_power);
    QSignalSpy distance(&hub, &BtleHubWasm::signal_rowerDistance);

    hub.simulateNotification(0x2AD2, BtlePacketBuilder::ftmsIndoorBikeData(32.5, 90.0, 240));

    QCOMPARE(speed.count(), 1);
    QCOMPARE(speed.at(0).at(1).toDouble(), 32.5);
    QCOMPARE(cadence.count(), 1);
    QCOMPARE(cadence.at(0).at(1).toInt(), 90);
    QCOMPARE(power.count(), 1);
    QCOMPARE(power.at(0).at(1).toInt(), 240);
    QCOMPARE(distance.count(), 0);
}

QTEST_GUILESS_MAIN(TestBtleHubWasm)
#include "tst_btle_hub_wasm.moc"
