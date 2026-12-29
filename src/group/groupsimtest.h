#ifndef GROUPSIMTEST_H
#define GROUPSIMTEST_H

#include "groupsession.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QUrl>

/// Headless check of a group-workout room: N simulated riders in one process
/// host/join a room on the relay, start together, stream 1 Hz telemetry, and
/// one rider drops and reconnects mid-ride. Prints a report and exits non-zero
/// if delivery, start sync or the reconnect fail.
class GroupCourseRide;
class RaceSimulation;
class RaceView;

class GroupSimTest : public QObject
{
    Q_OBJECT

public:
    /// With \a joinRoomCode set, every simulated rider joins that room (hosted
    /// elsewhere, e.g. from the app) and rides once its host starts it.
    GroupSimTest(const QUrl &relayBaseUrl, int riderCount, int rideSeconds,
                 const QString &joinRoomCode = QString(), QObject *parent = nullptr);
    void start();

    /// \a friends made-up riders beside you on \a race, for the docs' pictures.
    static GroupCourseRide *previewGroup(RaceSimulation *race, RaceView *view, int friends);
    /// Their numbers now, yours at \a yourWatts.
    static void updatePreview(GroupCourseRide *group, int friends, int yourWatts, double seconds = 0.0);

signals:
    void finished(int exitCode);

private:
    struct SimRider {
        GroupSession *session = nullptr;
        QString name;
        int basePowerWatts = 200;
        qint64 scheduledLocalStartMs = 0;
        qint64 actualStartMs = 0;
        double distanceM = 0.0;
        int telemetrySent = 0;
        int telemetryReceived = 0;
        QTimer *startTimer = nullptr;
        QTimer *telemetryTimer = nullptr;
        bool done = false;
    };

    void onHostJoined(const QString &roomCode);
    void maybeStartRide();
    void onRiderStart(int riderIndex);
    void sendTelemetry(int riderIndex);
    void dropAndRejoinOneRider();
    void finish();
    void fail(const QString &reason);
    static QByteArray sampleWorkoutXml();

    QUrl m_relayBaseUrl;
    bool m_keepTogether = true;   // as the room says
    int m_riderCount;
    int m_rideSeconds;
    QList<SimRider> m_riders;
    QString m_roomCode;
    QString m_joinRoomCode;
    bool m_rideStarted = false;
    bool m_finished = false;
    QHash<QString, qint64> m_sentAtMs;          // "riderId/seq" -> local ms
    QList<qint64> m_latenciesMs;
    QString m_droppedRiderId;
    bool m_droppedRiderRejoinedSameId = false;
    QElapsedTimer m_wallClock;
    QTimer m_deadline;
};

#endif // GROUPSIMTEST_H
