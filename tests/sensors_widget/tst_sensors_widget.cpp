// Devices page: which FTMS machine (Trainer or Rower) marks the Power and
// Cadence/Speed slots as covered, per app mode.
#include <QtTest>
#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

#include "account.h"
#include "btle_sensor_store.h"
#include "btle_scanner_dialog.h"
#include "sensorswidget.h"
#include <QGroupBox>

class TstSensorsWidget : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void rowingMode_savedRower_coversPowerAndCadence();
    void rowingMode_savedRowerAndPowerMeter_keepsNameAndClear();
    void cyclingMode_savedRowerOnly_leavesSlotsScannable();
    void cyclingMode_savedTrainer_providedByTrainerUnchanged();
    void rowingMode_savedTrainerOnly_leavesSlotsScannable();
    void rowingMode_heartRate_annotatedOnlyWhenRowerBridgesHr();
    void toggleRowingModeLive_updatesCaptions();
    void trainerComesFirstOnItsOwn();
    void aFailedScanSaysWhatToDo();

private:
    static void saveDevice(BtleSensorRole role, const QString &name, const QString &address);
    QLabel *deviceLabel(SensorsWidget &widget, BtleSensorRole role) const;
    QPushButton *button(SensorsWidget &widget, const char *kind, BtleSensorRole role) const;

    QTemporaryDir m_dir;
    Account *m_account = nullptr;
};

void TstSensorsWidget::initTestCase()
{
    QVERIFY(m_dir.isValid());
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QStringLiteral("MaximumTrainerSensorsWidgetTest"));
    QCoreApplication::setApplicationName(QStringLiteral("SensorsWidgetTest"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_dir.path());
}

void TstSensorsWidget::init()
{
    QSettings settings;
    settings.clear();
    settings.sync();
    m_account = new Account();
    m_account->rowing_mode = false;
    qApp->setProperty("Account", QVariant::fromValue<Account*>(m_account));
}

void TstSensorsWidget::cleanup()
{
    qApp->setProperty("Account", QVariant());
    delete m_account;
    m_account = nullptr;
}

void TstSensorsWidget::saveDevice(BtleSensorRole role, const QString &name, const QString &address)
{
    BtleSavedSensor sensor;
    sensor.role = role;
    sensor.name = name;
    sensor.address = address;
    BtleSensorStore::saveSensor(sensor);
}

QLabel *TstSensorsWidget::deviceLabel(SensorsWidget &widget, BtleSensorRole role) const
{
    return widget.findChild<QLabel*>(QStringLiteral("deviceLabel_%1").arg(int(role)));
}

QPushButton *TstSensorsWidget::button(SensorsWidget &widget, const char *kind, BtleSensorRole role) const
{
    return widget.findChild<QPushButton*>(QStringLiteral("%1_%2").arg(QLatin1String(kind)).arg(int(role)));
}

void TstSensorsWidget::rowingMode_savedRower_coversPowerAndCadence()
{
    m_account->rowing_mode = true;
    saveDevice(BtleSensorRole::Rower, QStringLiteral("PM5 431234567 Row"), QStringLiteral("AA:BB:CC:DD:EE:01"));

    SensorsWidget widget;
    for (BtleSensorRole role : {BtleSensorRole::Power, BtleSensorRole::CadenceSpeed}) {
        QCOMPARE(deviceLabel(widget, role)->text(), QStringLiteral("Provided by rower"));
        QVERIFY(!button(widget, "scanButton", role)->isEnabled());
        QVERIFY(!button(widget, "clearButton", role)->isEnabled());
    }
}

void TstSensorsWidget::rowingMode_savedRowerAndPowerMeter_keepsNameAndClear()
{
    m_account->rowing_mode = true;
    saveDevice(BtleSensorRole::Rower, QStringLiteral("PM5"), QStringLiteral("AA:BB:CC:DD:EE:01"));
    saveDevice(BtleSensorRole::Power, QStringLiteral("Stages"), QStringLiteral("AA:BB:CC:DD:EE:02"));

    SensorsWidget widget;
    QCOMPARE(deviceLabel(widget, BtleSensorRole::Power)->text(), QStringLiteral("Stages (provided by rower)"));
    QVERIFY(!button(widget, "scanButton", BtleSensorRole::Power)->isEnabled());
    QVERIFY(button(widget, "clearButton", BtleSensorRole::Power)->isEnabled());
}

void TstSensorsWidget::cyclingMode_savedRowerOnly_leavesSlotsScannable()
{
    saveDevice(BtleSensorRole::Rower, QStringLiteral("PM5"), QStringLiteral("AA:BB:CC:DD:EE:01"));

    SensorsWidget widget;
    for (BtleSensorRole role : {BtleSensorRole::Power, BtleSensorRole::CadenceSpeed}) {
        QVERIFY(!deviceLabel(widget, role)->text().contains(QStringLiteral("rovided by")));
        QVERIFY(button(widget, "scanButton", role)->isEnabled());
    }
}

void TstSensorsWidget::cyclingMode_savedTrainer_providedByTrainerUnchanged()
{
    saveDevice(BtleSensorRole::Trainer, QStringLiteral("KICKR"), QStringLiteral("AA:BB:CC:DD:EE:03"));

    SensorsWidget widget;
    for (BtleSensorRole role : {BtleSensorRole::Power, BtleSensorRole::CadenceSpeed}) {
        QCOMPARE(deviceLabel(widget, role)->text(), QStringLiteral("Provided by trainer"));
        QVERIFY(!button(widget, "scanButton", role)->isEnabled());
    }
}

void TstSensorsWidget::rowingMode_savedTrainerOnly_leavesSlotsScannable()
{
    m_account->rowing_mode = true;
    saveDevice(BtleSensorRole::Trainer, QStringLiteral("KICKR"), QStringLiteral("AA:BB:CC:DD:EE:03"));

    SensorsWidget widget;
    QVERIFY(!deviceLabel(widget, BtleSensorRole::Power)->text().contains(QStringLiteral("rovided by")));
    QVERIFY(button(widget, "scanButton", BtleSensorRole::Power)->isEnabled());
}

void TstSensorsWidget::rowingMode_heartRate_annotatedOnlyWhenRowerBridgesHr()
{
    m_account->rowing_mode = true;
    saveDevice(BtleSensorRole::Rower, QStringLiteral("PM5"), QStringLiteral("AA:BB:CC:DD:EE:01"));
    {
        SensorsWidget widget;
        QVERIFY(!deviceLabel(widget, BtleSensorRole::HeartRate)->text().contains(QStringLiteral("rovided by")));
    }
    BtleSensorStore::setTrainerProvidesHr(true);
    SensorsWidget widget;
    QCOMPARE(deviceLabel(widget, BtleSensorRole::HeartRate)->text(), QStringLiteral("Provided by rower"));
    // HR can drop off the rower, so its slot stays scannable.
    QVERIFY(button(widget, "scanButton", BtleSensorRole::HeartRate)->isEnabled());
}

void TstSensorsWidget::toggleRowingModeLive_updatesCaptions()
{
    saveDevice(BtleSensorRole::Rower, QStringLiteral("PM5"), QStringLiteral("AA:BB:CC:DD:EE:01"));

    SensorsWidget widget;
    QVERIFY(!deviceLabel(widget, BtleSensorRole::Power)->text().contains(QStringLiteral("rovided by")));

    m_account->rowing_mode = true;
    widget.refreshRowingMode();
    QCOMPARE(deviceLabel(widget, BtleSensorRole::Power)->text(), QStringLiteral("Provided by rower"));
    QVERIFY(!button(widget, "scanButton", BtleSensorRole::Power)->isEnabled());

    m_account->rowing_mode = false;
    widget.refreshRowingMode();
    QVERIFY(!deviceLabel(widget, BtleSensorRole::Power)->text().contains(QStringLiteral("rovided by")));
    QVERIFY(button(widget, "scanButton", BtleSensorRole::Power)->isEnabled());
}

void TstSensorsWidget::trainerComesFirstOnItsOwn()
{
    {
        SensorsWidget widget;
        const auto *machine = widget.findChild<QGroupBox *>(QStringLiteral("machineGroup"));
        QVERIFY(machine);
        QVERIFY(machine->isAncestorOf(button(widget, "scanButton", BtleSensorRole::Trainer)));
        QVERIFY(!machine->isAncestorOf(button(widget, "scanButton", BtleSensorRole::HeartRate)));
        QCOMPARE(button(widget, "scanButton", BtleSensorRole::Trainer)->text(), QStringLiteral("Pair my trainer"));
        QVERIFY(widget.findChild<QLabel *>(QStringLiteral("machineHint"))->text().contains(QStringLiteral("all you need")));
    }
    saveDevice(BtleSensorRole::Trainer, QStringLiteral("KICKR"), QStringLiteral("AA:BB:CC:DD:EE:03"));
    SensorsWidget widget;
    QCOMPARE(button(widget, "scanButton", BtleSensorRole::Trainer)->text(), QStringLiteral("Change…"));
}

void TstSensorsWidget::aFailedScanSaysWhatToDo()
{
    using Agent = QBluetoothDeviceDiscoveryAgent;
    using System = BtleScannerDialog::System;
    QVERIFY(BtleScannerDialog::errorHelp(Agent::PoweredOffError, System::Windows).contains(QStringLiteral("Bluetooth &amp; devices")));
    QVERIFY(BtleScannerDialog::errorHelp(Agent::PoweredOffError, System::Mac).contains(QStringLiteral("System Settings > Bluetooth")));
    QVERIFY(BtleScannerDialog::errorHelp(Agent::InvalidBluetoothAdapterError, System::Linux).contains(QStringLiteral("USB Bluetooth adapter")));
    QVERIFY(BtleScannerDialog::errorHelp(Agent::MissingPermissionsError, System::Mac).contains(QStringLiteral("Privacy &amp; Security")));
    QVERIFY(!BtleScannerDialog::errorHelp(Agent::UnknownError, System::Windows).isEmpty());
    QVERIFY(BtleScannerDialog::nothingFoundHelp(BtleSensorRole::Trainer).contains(QStringLiteral("pedal")));
    QVERIFY(BtleScannerDialog::nothingFoundHelp(BtleSensorRole::HeartRate).contains(QStringLiteral("strap")));
}

QTEST_MAIN(TstSensorsWidget)
#include "tst_sensors_widget.moc"
