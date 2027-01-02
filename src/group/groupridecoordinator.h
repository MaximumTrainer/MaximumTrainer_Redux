#ifndef GROUPRIDECOORDINATOR_H
#define GROUPRIDECOORDINATOR_H

#include <QObject>
#include <QPointer>
#include <QTimer>
#include <functional>
#include <optional>

#include "groupprotocol.h"

class GroupSession;

/// Drives one rider's side of a group ride from inside a workout: waits for
/// the scheduled start (with a countdown), starts the ride, and sends this
/// rider's telemetry every second or two. Widget-free; the workout dialog reacts to
/// its signals and supplies the ride state through a snapshot callback.
class GroupRideCoordinator : public QObject
{
    Q_OBJECT

public:
    /// The workout's state at the moment telemetry is sent.
    struct RideSnapshot {
        bool started = false;
        bool paused = false;
        bool over = false;
        double elapsedSeconds = 0.0;
        int intervalIndex = 0;
        int targetPowerWatts = 0;   // <= 0: no power target
        int ftpWatts = 0;
        std::optional<double> distanceM;   // along the course
        std::optional<double> speedMps;
        std::optional<double> lateralM;
        bool joinedLate = false;
        bool freeRide = false;
        double riderKg = 0.0;             // for W/kg; never sent
        std::optional<double> averageWattsPerKg = {};
        double accelMps2 = 0.0;
        QStringList groupOrder = {};
        bool setsPace = false;
        std::optional<double> finishedInSec;   // past the finish of a free ride, riding on
    };

    static constexpr int kStartDelayMs = 10000;
    static constexpr qint64 kSensorFreshMs = 3000;
    static constexpr int kCountdownTickMs = 250;
    static constexpr qint64 kLateAfterMs = 10000;   // sooner than that you start from the line, just behind
    static constexpr qint64 kHearRoomMs = 2500;     // time for everyone's place to come in
    static constexpr qint64 kClockAtMostMs = 5000;  // ...and for the clock that dates them, on a slow connection no longer

    GroupRideCoordinator(GroupSession *session, std::function<RideSnapshot()> snapshot,
                         QObject *parent = nullptr);

    /// How often this rider's numbers go out while riding.
    void setTelemetryIntervalMs(int intervalMs) { m_rideIntervalMs = intervalMs; }

    /// Joining a ride under way waits (joiningLate()) for joinNow(), to put you beside the others then.
    void setLateJoinBesideOthers(bool beside) { m_lateJoinBesideOthers = beside; }
    bool joiningLate() const { return m_awaitingStart && m_joiningLate; }
    bool cameLate() const { return m_joiningLate; }
    /// Once your course is ready, as often as you like: starts your ride as soon as everyone's place is known.
    void joinNow();
    /// Seconds on the room's clock since its start, whenever you joined.
    double secondsSinceRoomStart() const;

    /// Marks this rider ready and catches up with a start that is already
    /// scheduled. Call once the signals below are connected.
    void begin();

    bool awaitingStart() const { return m_awaitingStart; }
    /// Local wall-clock start time, or 0 while no start is scheduled.
    qint64 scheduledStartLocalMs() const { return m_startLocalMs; }
    bool isHost() const;

    /// Host: schedule the start kStartDelayMs from now, unless already scheduled.
    /// Since the start everyone in the room shares; 0 when you joined after it.
    double secondsSinceSharedStart() const;
    /// How late your own clock began, from a finish at \a sharedSec on the room's clock and \a ownSec on
    /// yours. 0 when they are too far apart to be that: you joined late, or did not ride in real time.
    static double startLagSec(double sharedSec, double ownSec);
    void requestStart();

    void recordPower(int watts);
    void recordHeartRate(int bpm);
    void recordCadence(int rpm);

signals:
    void startScheduled(qint64 localStartMs);
    /// The scheduled start has arrived (or had already passed): ride now.
    void rideStarted();
    void telemetrySent(const GroupProtocol::RiderTelemetry &telemetry);
    /// Something the countdown / roster message shows has changed.
    void statusChanged();

private:
    struct Sample { int value = 0; qint64 atMs = 0; };

    void onStartScheduled(qint64 localStartMs);
    void beginRide();
    void sendTelemetry();
    static void record(Sample &sample, int value);

    QPointer<GroupSession> m_session;
    std::function<RideSnapshot()> m_snapshot;
    QTimer m_startTimer;
    QTimer m_countdownTimer;
    QTimer m_telemetryTimer;
    bool m_awaitingStart = true;
    bool m_lateJoinBesideOthers = false;
    bool m_joiningLate = false;
    qint64 m_begunMs = 0;
    qint64 m_startLocalMs = 0;
    int m_rideIntervalMs = GroupProtocol::kTelemetryIntervalMs;
    bool m_startedWithRoom = false;
    bool m_dailyStarted = false;
    qint64 m_lastSentMs = 0;
    double m_lastSentDistanceM = 0.0;
    GroupProtocol::RiderStatus m_lastSentStatus = GroupProtocol::RiderStatus::Riding;
    Sample m_power;
    Sample m_heartRate;
    Sample m_cadence;
};

#endif // GROUPRIDECOORDINATOR_H
