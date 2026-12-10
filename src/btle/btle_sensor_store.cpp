#include "btle_sensor_store.h"
#include "pm5_data.h"

#include <QSettings>
#include <QObject>
#include <QBluetoothAddress>
#include <QBluetoothUuid>

QList<BtleSensorRole> BtleSensorStore::allRoles()
{
    // Trainer first: it is the primary device and, when paired, covers the
    // Power and Cadence/Speed slots listed directly beneath it. The Rower is
    // the FTMS slot shown instead of the Trainer in rowing mode — a separate
    // saved pairing, so switching modes never re-pairs (callers filter which
    // of the two applies to the current mode).
    return {
        BtleSensorRole::Trainer,
        BtleSensorRole::Rower,
        BtleSensorRole::Power,
        BtleSensorRole::CadenceSpeed,
        BtleSensorRole::HeartRate,
        BtleSensorRole::Oxygen,
        BtleSensorRole::SecondaryPower
    };
}

bool BtleSensorStore::roleCoveredByTrainer(BtleSensorRole role)
{
    return role == BtleSensorRole::Power || role == BtleSensorRole::CadenceSpeed;
}

static constexpr const char *kTrainerProvidesHrKey = "trainerProvidesHr";

bool BtleSensorStore::trainerProvidesHr()
{
    QSettings settings;
    settings.beginGroup(QLatin1String(kGroup));
    const bool provides = settings.value(QLatin1String(kTrainerProvidesHrKey), false).toBool();
    settings.endGroup();
    return provides;
}

void BtleSensorStore::setTrainerProvidesHr(bool provides)
{
    QSettings settings;
    settings.beginGroup(QLatin1String(kGroup));
    settings.setValue(QLatin1String(kTrainerProvidesHrKey), provides);
    settings.endGroup();
}

QString BtleSensorStore::roleKey(BtleSensorRole role)
{
    switch (role) {
    case BtleSensorRole::HeartRate:    return QStringLiteral("hr");
    case BtleSensorRole::Power:        return QStringLiteral("power");
    case BtleSensorRole::CadenceSpeed: return QStringLiteral("csc");
    case BtleSensorRole::Trainer:      return QStringLiteral("trainer");
    case BtleSensorRole::Oxygen:       return QStringLiteral("oxygen");
    case BtleSensorRole::Rower:        return QStringLiteral("rower");
    case BtleSensorRole::SecondaryPower: return QStringLiteral("power2");
    }
    return QStringLiteral("unknown");
}

QString BtleSensorStore::roleDisplayName(BtleSensorRole role)
{
    switch (role) {
    case BtleSensorRole::HeartRate:    return QObject::tr("Heart Rate");
    case BtleSensorRole::Power:        return QObject::tr("Power");
    case BtleSensorRole::CadenceSpeed: return QObject::tr("Cadence");
    case BtleSensorRole::Trainer:      return QObject::tr("Trainer");
    case BtleSensorRole::Oxygen:       return QObject::tr("Oxygen");
    case BtleSensorRole::Rower:        return QObject::tr("Rower");
    case BtleSensorRole::SecondaryPower: return QObject::tr("2nd power meter");
    }
    return QString();
}

QList<QBluetoothUuid> BtleSensorStore::serviceUuidsForRole(BtleSensorRole role)
{
    // 16-bit assigned GATT service UUIDs. A smart trainer (FTMS, 0x1826) also
    // satisfies the Power and Cadence/Speed slots because many trainers report
    // those metrics over FTMS without advertising the dedicated services.
    constexpr quint16 HeartRate           = 0x180D;
    constexpr quint16 CyclingPower        = 0x1818;
    constexpr quint16 CyclingSpeedCadence = 0x1816;
    constexpr quint16 FitnessMachine      = 0x1826;
    constexpr quint16 MoxyOxygen          = 0xAAB0;

    switch (role) {
    case BtleSensorRole::HeartRate:
        return { QBluetoothUuid(HeartRate) };
    case BtleSensorRole::Power:
        return { QBluetoothUuid(CyclingPower), QBluetoothUuid(FitnessMachine) };
    case BtleSensorRole::CadenceSpeed:
        return { QBluetoothUuid(CyclingSpeedCadence), QBluetoothUuid(FitnessMachine) };
    case BtleSensorRole::Trainer:
        return { QBluetoothUuid(FitnessMachine) };
    case BtleSensorRole::Oxygen:
        return { QBluetoothUuid(MoxyOxygen) };
    case BtleSensorRole::Rower:
        // A Concept2 PM5 advertises its own discovery service.
        return { QBluetoothUuid(FitnessMachine), Pm5::uuid(Pm5::kDiscoveryService) };
    case BtleSensorRole::SecondaryPower:
        return { QBluetoothUuid(CyclingPower) };
    }
    return {};
}

QMap<BtleSensorRole, BtleSavedSensor> BtleSensorStore::loadAll()
{
    QMap<BtleSensorRole, BtleSavedSensor> result;

    QSettings settings;
    settings.beginGroup(QLatin1String(kGroup));
    for (BtleSensorRole role : allRoles()) {
        const QString key = roleKey(role);

        BtleSavedSensor s;
        s.role       = role;
        s.name       = settings.value(key + QLatin1String("/name")).toString();
        s.address    = settings.value(key + QLatin1String("/address")).toString();
        s.deviceUuid = settings.value(key + QLatin1String("/deviceUuid")).toString();
        s.enabled    = settings.value(key + QLatin1String("/enabled"), true).toBool();
        s.serialNumber    = settings.value(key + QLatin1String("/serialNumber")).toString();
        s.hardwareVersion = settings.value(key + QLatin1String("/hardwareVersion")).toString();
        s.firmwareVersion = settings.value(key + QLatin1String("/firmwareVersion")).toString();

        if (s.isValid())
            result.insert(role, s);
    }
    settings.endGroup();

    return result;
}

void BtleSensorStore::saveSensor(const BtleSavedSensor &sensor)
{
    const QString key = roleKey(sensor.role);

    QSettings settings;
    settings.beginGroup(QLatin1String(kGroup));
    settings.setValue(key + QLatin1String("/name"),       sensor.name);
    settings.setValue(key + QLatin1String("/address"),    sensor.address);
    settings.setValue(key + QLatin1String("/deviceUuid"), sensor.deviceUuid);
    settings.setValue(key + QLatin1String("/enabled"),    sensor.enabled);
    // A newly paired device starts without the details of the one it replaces.
    settings.setValue(key + QLatin1String("/serialNumber"),    sensor.serialNumber);
    settings.setValue(key + QLatin1String("/hardwareVersion"), sensor.hardwareVersion);
    settings.setValue(key + QLatin1String("/firmwareVersion"), sensor.firmwareVersion);
    settings.endGroup();
}

void BtleSensorStore::saveDeviceDetails(BtleSensorRole role, const QString &serialNumber,
                                        const QString &hardwareVersion, const QString &firmwareVersion)
{
    const QString key = roleKey(role);
    QSettings settings;
    settings.beginGroup(QLatin1String(kGroup));
    if (!settings.contains(key + QLatin1String("/name"))) {
        settings.endGroup();
        return;
    }
    if (!serialNumber.isEmpty())
        settings.setValue(key + QLatin1String("/serialNumber"), serialNumber);
    if (!hardwareVersion.isEmpty())
        settings.setValue(key + QLatin1String("/hardwareVersion"), hardwareVersion);
    if (!firmwareVersion.isEmpty())
        settings.setValue(key + QLatin1String("/firmwareVersion"), firmwareVersion);
    settings.endGroup();
}

void BtleSensorStore::clearSensor(BtleSensorRole role)
{
    const QString key = roleKey(role);

    QSettings settings;
    settings.beginGroup(QLatin1String(kGroup));
    settings.remove(key);
    settings.endGroup();
}

BtleSavedSensor BtleSensorStore::fromDeviceInfo(BtleSensorRole role,
                                                const QBluetoothDeviceInfo &info)
{
    BtleSavedSensor s;
    s.role    = role;
    s.name    = info.name();
    s.enabled = true;

#ifdef Q_OS_MACOS
    // CoreBluetooth never exposes the hardware MAC; it gives a per-host UUID.
    s.deviceUuid = info.deviceUuid().toString();
#else
    s.address = info.address().toString();
#endif

    return s;
}

bool BtleSensorStore::matchesDiscovered(const BtleSavedSensor &saved,
                                        const QBluetoothDeviceInfo &discovered)
{
#ifdef Q_OS_MACOS
    return !saved.deviceUuid.isEmpty()
        && saved.deviceUuid == discovered.deviceUuid().toString();
#else
    return !saved.address.isEmpty()
        && saved.address == discovered.address().toString();
#endif
}
