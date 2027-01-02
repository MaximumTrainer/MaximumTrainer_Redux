#include "groupridecoordinator.h"

#include <QDateTime>
#include <QDebug>

#include <cmath>
#include <utility>

#include "groupsession.h"

GroupRideCoordinator::GroupRideCoordinator(GroupSession *session,
                                           std::function<RideSnapshot()> snapshot,
                                           QObject *parent)
    : QObject(parent), m_session(session), m_snapshot(std::move(snapshot))
{
    m_startTimer.setSingleShot(true);
    m_startTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_startTimer, &QTimer::timeout, this, &GroupRideCoordinator::beginRide);

    m_countdownTimer.setInterval(kCountdownTickMs);
    connect(&m_countdownTimer, &QTimer::timeout, this, &GroupRideCoordinator::statusChanged);

    m_telemetryTimer.setInterval(GroupProtocol::kTelemetryIntervalMs);
    connect(&m_telemetryTimer, &QTimer::timeout, this, &GroupRideCoordinator::sendTelemetry);

    if (!session)
        return;
    connect(session, &GroupSession::startScheduled, this, &GroupRideCoordinator::onStartScheduled);
    connect(session, &GroupSession::rosterChanged, this, &GroupRideCoordinator::statusChanged);
    connect(session, &GroupSession::relayError, this, [](const QString &errorCode) {
        qWarning() << "Group relay error:" << errorCode;
    });
}

void GroupRideCoordinator::begin()
{
    if (!m_session)
        return;
    m_begunMs = QDateTime::currentMSecsSinceEpoch();
    m_session->setReady(true, GroupProtocol::SharedSensors{true, true, true});
    if (m_session->isDaily()) {   // everyone starts when they like: nothing goes out until you do
        m_awaitingStart = false;
        m_telemetryTimer.start();
        return;
    }
    if (const std::optional<qint64> alreadyScheduled = m_session->scheduledStartLocalMs())
        onStartScheduled(*alreadyScheduled);
}

bool GroupRideCoordinator::isHost() const
{
    return m_session && m_session->isHost();
}

void GroupRideCoordinator::requestStart()
{
    if (m_session && m_startLocalMs == 0)
        m_session->startIn(kStartDelayMs);
}

double GroupRideCoordinator::secondsSinceSharedStart() const
{
    return m_startedWithRoom ? static_cast<double>(QDateTime::currentMSecsSinceEpoch() - m_startLocalMs) / 1000.0 : 0.0;
}

double GroupRideCoordinator::secondsSinceRoomStart() const
{
    return m_startLocalMs > 0 ? static_cast<double>(QDateTime::currentMSecsSinceEpoch() - m_startLocalMs) / 1000.0 : 0.0;
}

void GroupRideCoordinator::joinNow()
{
    const qint64 waitedMs = QDateTime::currentMSecsSinceEpoch() - m_begunMs;
    if (joiningLate() && waitedMs >= (m_session && m_session->clockSettled() ? kHearRoomMs : kClockAtMostMs))
        beginRide();
}

double GroupRideCoordinator::startLagSec(double sharedSec, double ownSec)
{
    constexpr double kMostSec = 10.0;
    const double lag = sharedSec - ownSec;
    return std::abs(lag) < kMostSec ? lag : 0.0;
}

void GroupRideCoordinator::record(Sample &sample, int value)
{
    sample = { value, QDateTime::currentMSecsSinceEpoch() };
}

void GroupRideCoordinator::recordPower(int watts)
{
    record(m_power, watts);
}

void GroupRideCoordinator::recordHeartRate(int bpm) { record(m_heartRate, bpm); }
void GroupRideCoordinator::recordCadence(int rpm)
{
    record(m_cadence, rpm);
}

void GroupRideCoordinator::onStartScheduled(qint64 localStartMs)
{
    if (!m_awaitingStart)
        return;
    m_startLocalMs = localStartMs;
    emit startScheduled(localStartMs);

    const qint64 delayMs = localStartMs - QDateTime::currentMSecsSinceEpoch();
    if (m_lateJoinBesideOthers && delayMs <= -kLateAfterMs) {
        m_joiningLate = true;
        emit statusChanged();
        return;
    }
    if (delayMs <= 0) {
        // Joined after the start: ride from the beginning of the workout.
        beginRide();
        return;
    }
    m_startedWithRoom = true;
    m_startTimer.start(static_cast<int>(delayMs));
    m_countdownTimer.start();
    emit statusChanged();
}

void GroupRideCoordinator::beginRide()
{
    if (!m_awaitingStart)
        return;
    m_awaitingStart = false;
    m_startTimer.stop();
    m_countdownTimer.stop();
    emit rideStarted();
    m_telemetryTimer.start();
    sendTelemetry();
}

void GroupRideCoordinator::sendTelemetry()
{
    RideSnapshot ride = m_snapshot ? m_snapshot() : RideSnapshot{};
    if (!ride.started)
        return;
    // Pedalling as the road appears: first hear where the others are, to set off among them.
    if (m_session && m_session->isDaily() && !m_dailyStarted && m_session->roster().size() > 1
        && QDateTime::currentMSecsSinceEpoch() - m_begunMs < kHearRoomMs)
        return;
    if (m_session && m_session->isDaily() && !std::exchange(m_dailyStarted, true)) {
        emit rideStarted();
        ride = m_snapshot();   // a free rider has just been put among the others
    }
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    const auto fresh = [nowMs](const Sample &sample) -> std::optional<int> {
        if (sample.atMs == 0 || nowMs - sample.atMs > kSensorFreshMs)
            return std::nullopt;
        return sample.value;
    };

    GroupProtocol::RiderTelemetry telemetry;
    telemetry.elapsedWorkoutSeconds = ride.finishedInSec.value_or(ride.elapsedSeconds);
    telemetry.intervalIndex = ride.intervalIndex;
    telemetry.status = ride.over ? GroupProtocol::RiderStatus::Done
                     : ride.paused ? GroupProtocol::RiderStatus::Paused
                                   : GroupProtocol::RiderStatus::Riding;
    telemetry.powerWatts = fresh(m_power);
    telemetry.heartRateBpm = fresh(m_heartRate);
    telemetry.cadenceRpm = fresh(m_cadence);
    if (ride.targetPowerWatts > 0)
        telemetry.targetPowerWatts = ride.targetPowerWatts;
    if (telemetry.powerWatts && ride.ftpWatts > 0)
        telemetry.percentFtp = qRound(100.0 * *telemetry.powerWatts / ride.ftpWatts);

    telemetry.distanceM = ride.distanceM;
    telemetry.speedMps = ride.speedMps;
    telemetry.lateralM = ride.lateralM;
    telemetry.joinedLate = ride.joinedLate;
    telemetry.freeRide = ride.freeRide;
    if (telemetry.powerWatts && ride.riderKg > 0.0)
        telemetry.wattsPerKg = *telemetry.powerWatts / ride.riderKg;
    telemetry.averageWattsPerKg = ride.averageWattsPerKg;
    telemetry.setsPace = ride.setsPace;
    telemetry.groupOrder = ride.groupOrder;
    telemetry.accelMps2 = ride.accelMps2;

    emit telemetrySent(telemetry);   // your own row, every second
    const bool changed = telemetry.status != m_lastSentStatus;
    // Past the finish and standing still, only that you are still there.
    const bool resting = ride.finishedInSec && std::abs(ride.distanceM.value_or(0.0) - m_lastSentDistanceM) < 1.0;
    const int intervalMs = telemetry.status == GroupProtocol::RiderStatus::Paused || resting
        ? GroupProtocol::kPausedTelemetryIntervalMs
        : ride.setsPace ? GroupProtocol::kTelemetryIntervalMs : m_rideIntervalMs;
    constexpr int kTimerSlackMs = 100;
    if (m_session && (changed || m_lastSentMs == 0 || nowMs - m_lastSentMs >= intervalMs - kTimerSlackMs)) {
        m_session->sendTelemetry(telemetry);
        m_lastSentMs = nowMs;
        m_lastSentStatus = telemetry.status;
        m_lastSentDistanceM = ride.distanceM.value_or(0.0);
    }
    if (ride.over && !ride.finishedInSec)   // past a course's finish you are still on the road
        m_telemetryTimer.stop();
}
