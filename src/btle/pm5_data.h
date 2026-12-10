#ifndef PM5_DATA_H
#define PM5_DATA_H

#include <QBluetoothUuid>
#include <QByteArray>
#include <QString>
#include <QtGlobal>

#include <optional>

/*
 * Concept2 PM5 rowing service (Concept2 "PM5 Bluetooth Smart Interface"
 * spec): UUIDs and decoders for the notifications MaximumTrainer reads.
 * All multi-byte fields are little-endian. A decoder returns nothing when
 * the packet is shorter than its fixed layout.
 */
namespace Pm5 {

/// CE06xxxx-43E5-11E4-916C-0800200C9A66
inline QBluetoothUuid uuid(quint16 shortId)
{
    return QBluetoothUuid(QStringLiteral("{ce06%1-43e5-11e4-916c-0800200c9a66}")
                              .arg(shortId, 4, 16, QLatin1Char('0')));
}

// Services
constexpr quint16 kDiscoveryService   = 0x0000;   ///< advertised by the PM5
constexpr quint16 kInformationService = 0x0010;
constexpr quint16 kRowingService      = 0x0030;
// Device information characteristics
constexpr quint16 kSerialNumber    = 0x0012;
constexpr quint16 kHardwareVersion = 0x0013;
constexpr quint16 kFirmwareVersion = 0x0014;
// Rowing characteristics
constexpr quint16 kGeneralStatus     = 0x0031;
constexpr quint16 kAdditionalStatus1 = 0x0032;
constexpr quint16 kAdditionalStatus2 = 0x0033;
constexpr quint16 kStrokeData        = 0x0035;
constexpr quint16 kAdditionalStroke  = 0x0036;
constexpr quint16 kSplitData         = 0x0037;

/// The PM5 names itself "PM5 <serial>" (with " Row", " Bike" or " Ski" on newer firmware).
inline bool isPm5Name(const QString &name)
{
    return name.startsWith(QLatin1String("PM5"));
}

namespace detail {
inline quint32 u8(const QByteArray &d, int i)  { return static_cast<quint8>(d[i]); }
inline quint32 u16(const QByteArray &d, int i) { return u8(d, i) | (u8(d, i + 1) << 8); }
inline quint32 u24(const QByteArray &d, int i) { return u16(d, i) | (u8(d, i + 2) << 16); }
}

/// 0x0031 Rowing General Status
struct GeneralStatus
{
    double elapsedSec = 0;
    double distanceM = 0;
    int workoutType = 0;
    int intervalType = 0;
    int workoutState = 0;
    int rowingState = 0;     ///< 0 inactive, 1 active
    int strokeState = 0;
    int totalWorkDistanceM = 0;
    int dragFactor = 0;

    static std::optional<GeneralStatus> parse(const QByteArray &d)
    {
        using namespace detail;
        if (d.size() < 19)
            return std::nullopt;
        GeneralStatus s;
        s.elapsedSec = u24(d, 0) / 100.0;
        s.distanceM = u24(d, 3) / 10.0;
        s.workoutType = int(u8(d, 6));
        s.intervalType = int(u8(d, 7));
        s.workoutState = int(u8(d, 8));
        s.rowingState = int(u8(d, 9));
        s.strokeState = int(u8(d, 10));
        s.totalWorkDistanceM = int(u24(d, 11));
        s.dragFactor = int(u8(d, 18));
        return s;
    }
};

/// 0x0032 Rowing Additional Status 1
struct AdditionalStatus1
{
    double elapsedSec = 0;
    double speedMps = 0;
    int strokeRateSpm = 0;
    int heartRateBpm = 0;    ///< 0 when no strap (the PM5 sends 255)
    double currentPaceSec = 0;   ///< per 500 m, 0 when not rowing
    double averagePaceSec = 0;
    int machineType = 0;

    static std::optional<AdditionalStatus1> parse(const QByteArray &d)
    {
        using namespace detail;
        if (d.size() < 17)
            return std::nullopt;
        AdditionalStatus1 s;
        s.elapsedSec = u24(d, 0) / 100.0;
        s.speedMps = u16(d, 3) / 1000.0;
        s.strokeRateSpm = int(u8(d, 5));
        const int hr = int(u8(d, 6));
        s.heartRateBpm = hr == 255 ? 0 : hr;
        s.currentPaceSec = u16(d, 7) / 100.0;
        s.averagePaceSec = u16(d, 9) / 100.0;
        s.machineType = int(u8(d, 16));
        return s;
    }
};

/// 0x0033 Rowing Additional Status 2
struct AdditionalStatus2
{
    double elapsedSec = 0;
    int intervalCount = 0;
    int averagePowerW = 0;
    int totalCalories = 0;
    double splitAveragePaceSec = 0;
    int splitAveragePowerW = 0;
    double lastSplitTimeSec = 0;
    int lastSplitDistanceM = 0;

    static std::optional<AdditionalStatus2> parse(const QByteArray &d)
    {
        using namespace detail;
        if (d.size() < 20)
            return std::nullopt;
        AdditionalStatus2 s;
        s.elapsedSec = u24(d, 0) / 100.0;
        s.intervalCount = int(u8(d, 3));
        s.averagePowerW = int(u16(d, 4));
        s.totalCalories = int(u16(d, 6));
        s.splitAveragePaceSec = u16(d, 8) / 100.0;
        s.splitAveragePowerW = int(u16(d, 10));
        s.lastSplitTimeSec = u24(d, 14) / 10.0;
        s.lastSplitDistanceM = int(u24(d, 17));
        return s;
    }
};

/// 0x0035 Stroke Data, one per stroke
struct StrokeData
{
    double elapsedSec = 0;
    double distanceM = 0;
    double driveLengthM = 0;
    double driveTimeSec = 0;
    double recoveryTimeSec = 0;
    double strokeDistanceM = 0;
    double peakForceLbs = 0;
    double averageForceLbs = 0;
    double workPerStrokeJ = 0;
    int strokeCount = 0;

    static std::optional<StrokeData> parse(const QByteArray &d)
    {
        using namespace detail;
        if (d.size() < 20)
            return std::nullopt;
        StrokeData s;
        s.elapsedSec = u24(d, 0) / 100.0;
        s.distanceM = u24(d, 3) / 10.0;
        s.driveLengthM = u8(d, 6) / 100.0;
        s.driveTimeSec = u8(d, 7) / 100.0;
        s.recoveryTimeSec = u16(d, 8) / 100.0;
        s.strokeDistanceM = u16(d, 10) / 100.0;
        s.peakForceLbs = u16(d, 12) / 10.0;
        s.averageForceLbs = u16(d, 14) / 10.0;
        s.workPerStrokeJ = u16(d, 16) / 10.0;
        s.strokeCount = int(u16(d, 18));
        return s;
    }
};

/// 0x0036 Additional Stroke Data, one per stroke
struct AdditionalStrokeData
{
    double elapsedSec = 0;
    int strokePowerW = 0;
    int strokeCaloriesPerHour = 0;
    int strokeCount = 0;

    static std::optional<AdditionalStrokeData> parse(const QByteArray &d)
    {
        using namespace detail;
        if (d.size() < 9)
            return std::nullopt;
        AdditionalStrokeData s;
        s.elapsedSec = u24(d, 0) / 100.0;
        s.strokePowerW = int(u16(d, 3));
        s.strokeCaloriesPerHour = int(u16(d, 5));
        s.strokeCount = int(u16(d, 7));
        return s;
    }
};

/// 0x0037 Split/Interval Data, at the end of each split or interval
struct SplitData
{
    double elapsedSec = 0;
    double distanceM = 0;
    double splitTimeSec = 0;
    int splitDistanceM = 0;
    int restTimeSec = 0;
    int restDistanceM = 0;
    int splitType = 0;
    int splitNumber = 0;

    static std::optional<SplitData> parse(const QByteArray &d)
    {
        using namespace detail;
        if (d.size() < 18)
            return std::nullopt;
        SplitData s;
        s.elapsedSec = u24(d, 0) / 100.0;
        s.distanceM = u24(d, 3) / 10.0;
        s.splitTimeSec = u24(d, 6) / 10.0;
        s.splitDistanceM = int(u24(d, 9));
        s.restTimeSec = int(u16(d, 12));
        s.restDistanceM = int(u16(d, 14));
        s.splitType = int(u8(d, 16));
        s.splitNumber = int(u8(d, 17));
        return s;
    }
};

} // namespace Pm5

#endif // PM5_DATA_H
