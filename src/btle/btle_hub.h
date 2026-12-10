#ifndef BTLE_HUB_H
#define BTLE_HUB_H

#include "crank_stall.h"
#include <QHash>
#include <QSet>
#include <QObject>
#include <QBluetoothDeviceInfo>
#include <QBluetoothUuid>
#include <QLowEnergyController>
#include <QLowEnergyService>
#include <QLowEnergyCharacteristic>
#include <QTimer>

class FtmsControl;

/*
 * BtleHub
 *
 * Connects to a Bluetooth Low Energy cycling device and emits
 * sensor-data signals, allowing WorkoutDialog to receive data
 * without knowledge of the underlying connection method.
 *
 * Supported standard BTLE profiles:
 *   - Cycling Speed & Cadence Service  (0x1816)  cadence + speed
 *   - Heart Rate Service               (0x180D)  heart rate
 *   - Cycling Power Service            (0x1818)  power
 *   - Fitness Machine Service / FTMS   (0x1826)  indoor-bike data + resistance control
 *   - Moxy Muscle Oxygen Service (0xAAB0) SmO2 + tHb
 */
class BtleHub : public QObject
{
    Q_OBJECT

public:
    /// Service details are discovered without reading values (see setupService).
    static constexpr QLowEnergyService::DiscoveryMode kDetailsDiscoveryMode =
        QLowEnergyService::SkipValueDiscovery;
    explicit BtleHub(QObject *parent = nullptr);
    ~BtleHub() override;

    // Connect to the selected BLE device. Call after the scanner dialog has
    // chosen a device.
    void connectToDevice(const QBluetoothDeviceInfo &device);
    void disconnectFromDevice();

    bool isConnected() const;

signals:
    // ----------- Data signals (same signatures as Hub) ---------------------
    void signal_hr(int userID, int hr);
    void signal_cadence(int userID, int cadence);
    void signal_speed(int userID, double speed);       // km/h
    void signal_power(int userID, int power);          // watts
    void signal_balance(int userID, int rightPedalPercentage); // L/R pedal balance, right pedal %
    void signal_oxygen(int userID, double smo2Percent, double thbGdL);
    /// FTMS rower's own counters, as the monitor shows them (they don't start
    /// at 0 with the workout). Total distance wraps at 2^24 m, stroke count at 2^16.
    void signal_rowerDistance(int userID, int totalMeters);
    void signal_rowerStrokeCount(int userID, int totalStrokes);
    /// Concept2 PM5 only (its own rowing service).
    void signal_rowerDragFactor(int userID, int dragFactor);
    void signal_rowerStrokeTiming(int userID, double driveSec, double recoverySec);
    void signal_rowerSplit(int userID, int splitNumber, double splitTimeSec, int splitDistanceM);
    void signal_rowerDeviceInfo(const QString &serialNumber, const QString &hardwareVersion,
                                const QString &firmwareVersion);
    /// Emitted when the connected device's Battery Service reports a level.
    /// \param sensorType  Human-readable sensor name ("Heart Rate", "Power", …)
    /// \param percentage  Battery level 0–100 (%)
    void signal_battery(QString sensorType, int percentage);

    /// Emitted once per connection, the first time it produces a heart-rate
    /// reading. Trainers that bridge an HR strap expose it as a standard 0x180D
    /// Heart Rate service on the trainer connection; wired only for the trainer
    /// hub, this lets the UI mark the Heart Rate slot "provided by trainer".
    void signal_trainerProvidesHr(int userID);

    // ----------- Connection status signals ---------------------------------
    void deviceConnected();
    void deviceDisconnected();
    void connectionError(const QString &errorString);
    void serviceDiscoveryFinished();
    /// Emitted once the FTMS Feature char is read: whether the trainer supports
    /// Set Target Resistance Level (0x04). Drives ERG-vs-resistance gear mode.
    void signal_resistanceLevelSupported(bool supported);

public slots:
    // Slots with same signatures as Hub::setLoad / Hub::setSlope so they can
    // be wired up identically from WorkoutDialog signals.
    void setLoad(int deviceId, double watts);
    void setSlope(int deviceId, double grade);
    /// Whether the connected trainer advertised Set Target Resistance Level
    /// (0x04) support in its FTMS feature char. Valid after discovery.
    bool resistanceLevelSupported() const { return m_resistanceLevelSupported; }
    // FTMS Set Target Resistance Level (opcode 0x04). levelTenths is the raw
    // resistance level in 0.1 units (the 2AD6 "Supported Resistance Level Range"
    // representation). Unlike ERG, this sets a fixed brake — resistance changes
    // instantly and power follows effort, so virtual gears feel like real gears.
    void setResistanceLevel(int deviceId, int levelTenths);
    void stopDecodingMsg();
    /// A ride starts on this connection: make sure the trainer is under our
    /// control and holds the current target (it may have dropped either since
    /// the connection was opened).
    void reassertControl();
    bool ftmsControlGranted() const;

    // Test hook: inject raw BLE notification bytes as if received from hardware.
    // uuid is the 16-bit BT SIG characteristic UUID (e.g. 0x2A37 = Heart Rate).
    // Signals (signal_hr / signal_cadence / signal_speed / signal_power) are
    // emitted exactly as they would be on real hardware.
    void simulateNotification(quint16 characteristicUuid, const QByteArray &data);
    /// Test hook: a Concept2 PM5 notification (shortId = 0x0031 … 0x0037, or an
    /// information characteristic), as if received from the PM5 rowing service.
    void simulatePm5Notification(quint16 shortId, const QByteArray &data);
    bool pm5DataActive() const { return m_pm5DataSeen; }

private slots:
    void onControllerConnected();
    void onControllerDisconnected();
    void onControllerError(QLowEnergyController::Error error);
    void onServiceDiscovered(const QBluetoothUuid &serviceUuid);
    void onDiscoveryFinished();

    void onServiceStateChanged(QLowEnergyService::ServiceState state);
    void onCharacteristicChanged(const QLowEnergyCharacteristic &characteristic,
                                 const QByteArray &value);
    void onDescriptorWritten(const QLowEnergyDescriptor &descriptor,
                             const QByteArray &value);
    void onCscStopTimer();
    void onReconnectTimer();

private:
    // (Re)create the controller and start a connection to m_reconnectDevice
    // without touching m_reconnectAttempts, so connect-phase retries keep a
    // running count against MAX_RECONNECT_ATTEMPTS.
    void attemptConnection();
    void setupService(QLowEnergyService *service);
    void enableNotification(QLowEnergyService *service,
                            const QLowEnergyCharacteristic &characteristic);
    void enableIndication(QLowEnergyService *service,
                          const QLowEnergyCharacteristic &characteristic);
    void writeFtmsControlPoint(const QByteArray &payload);
    void onFtmsSetupWatchdog();
    void reconnectForFtmsSetup();

    void parseHrMeasurement(const QByteArray &data);
    void parseCscMeasurement(const QByteArray &data);
    void parsePowerMeasurement(const QByteArray &data);
    void parseFtmsIndoorBikeData(const QByteArray &data);
    void parseFtmsRowerData(const QByteArray &data);
    void parsePm5(quint16 shortId, const QByteArray &data);
    /// True (and logged once) when the device is a PM5, whose targets are advisory.
    bool pm5Advisory();
    void parseFtmsFeature(const QByteArray &data);
    void parseMoxyMeasurement(const QByteArray &data);
    void parseBatteryLevel(const QByteArray &data);
    QString determineSensorType() const; ///< Infer sensor type from connected services

    QLowEnergyController *m_controller = nullptr;

    QLowEnergyService *m_hrService       = nullptr;
    QLowEnergyService *m_cscService      = nullptr;
    QLowEnergyService *m_powerService    = nullptr;
    QLowEnergyService *m_ftmsService     = nullptr;
    QLowEnergyService *m_moxyService     = nullptr;
    QLowEnergyService *m_batteryService  = nullptr;
    QLowEnergyService *m_pm5RowingService = nullptr;
    QLowEnergyService *m_pm5InfoService   = nullptr;
    bool m_pm5DataSeen = false;
    bool m_pm5AdvisoryLogged = false;
    QString m_pm5Serial;
    QString m_pm5Hardware;
    QString m_pm5Firmware;

    bool m_resistanceLevelSupported = false;   // FTMS 0x04 (from 0x2ACC feature)

    FtmsControl *m_ftmsControl = nullptr;
    // Reconnects when FTMS control is not up a while after discovery (a failed
    // service detail discovery leaves the Control Point unusable for good).
    QTimer *m_ftmsSetupWatchdog = nullptr;
    int m_ftmsSetupReconnects = 0;
    static constexpr int FTMS_SETUP_TIMEOUT_MS = 10000;
    static constexpr int FTMS_SETUP_RETRY_MS = 1000;
    static constexpr int MAX_FTMS_SETUP_RECONNECTS = 3;

    // Zero-out cadence / speed after a few missed messages
    QTimer *m_cscStopTimer = nullptr;
    static constexpr int CSC_STOP_TIMEOUT_MS    = 3000;

    // Auto-reconnect
    QTimer              *m_reconnectTimer    = nullptr;
    QBluetoothDeviceInfo m_reconnectDevice;
    int                  m_reconnectAttempts = 0;
    // Set by disconnectFromDevice() so an intentional teardown (rescan, Skip,
    // workout close, device removed) does NOT schedule an auto-reconnect — a
    // stale hub reconnecting mid-teardown issued reads against a controller
    // being destroyed ("A method was called at an unexpected time"). Mirrors
    // BtleHubWasm. Cleared by connectToDevice() (an intentional connect).
    bool                 m_userDisconnect    = false;
    static constexpr int MAX_RECONNECT_ATTEMPTS = 3;
    static constexpr int RECONNECT_INTERVAL_MS  = 5000;

    // Fixed wheel circumference (700c / 29") used to convert CSC wheel
    // revolutions to speed. There is no UI to change it, so it's a constant.
    static constexpr int DEFAULT_WHEEL_CIRC_MM  = 2100;

    // WorkoutDialog indexes its per-user data arrays as arrDataWorkout[userID-1],
    // so a single rider must be userID 1 (matching SimulatorHub). Emitting 0 here
    // produces an out-of-bounds arrDataWorkout[-1] access on every live packet.
    static constexpr int SOLO_USER_ID = 1;

    // Rider id emitted in every data signal.
    const int m_userID = SOLO_USER_ID;

    int m_wheelCircMm = DEFAULT_WHEEL_CIRC_MM;

    // CSC state – mirrors the cadence / speed controller logic
    quint32 m_lastWheelRevolutions  = 0;
    quint16 m_lastWheelEventTime    = 0;
    quint16 m_lastCrankRevolutions  = 0;
    quint16 m_lastCrankEventTime    = 0;
    bool    m_wheelBaselineSet      = false;
    bool    m_crankBaselineSet      = false;
    static constexpr int MAX_PLAUSIBLE_CADENCE_RPM = 250;

    // Devices exposing CPS or CSC alongside FTMS report the same quantity
    // twice; the dedicated service wins so the workout sees one stream.
    bool    m_cpsPowerSeen          = false;
    bool    m_cscCadenceSeen        = false;
    CrankStall m_crank;   // the crank count from the Cycling Power or Speed and Cadence service, when one sends it
    bool    m_crankStoppedLogged    = false;
    // Logs when each source's cadence or power stops (and starts) to show
    // which one lags when you stop pedalling: the trainer's speed/cadence
    // service, its FTMS data, its power service.
    void noteStop(const QString &source, int value);
    QHash<QString, int> m_lastBySource;
    // What each stream sends, logged once a connection; and its readings of
    // the last 30 s, logged when one drops to 0, to see how a trainer stops.
    void noteFields(const QString &stream, quint16 flags, const QStringList &fields);
    QSet<QString> m_fieldsLogged;
    struct Reading { qint64 ms; int value; };
    QHash<QString, QVector<Reading>> m_recentBySource;
    qint64 m_traceLoggedMs = 0;

    // Latched once this connection has produced a heart-rate reading (via the
    // 0x180D service), so signal_trainerProvidesHr fires only once.
    bool    m_hrSeen               = false;
};

#endif // BTLE_HUB_H
