#ifndef GROUPCOURSERIDE_H
#define GROUPCOURSERIDE_H

#include "groupprotocol.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>

class GroupRidersModel;
class GroupSession;
class QLineEdit;
class RaceSimulation;
class RaceView;

/// The other riders of a room on your course: puts them on the road, and
/// everyone's numbers and messages on the course's group card. A child of the
/// course view, so it goes with it.
class GroupCourseRide : public QObject
{
    Q_OBJECT

public:
    /// \a session may be null, for previews.
    GroupCourseRide(GroupSession *session, RaceSimulation *race, RaceView *view, bool keepTogether);

    GroupRidersModel *ridersModel() const { return m_riders; }
    void setRoster(const QList<GroupProtocol::RosterEntry> &roster, const QString &yourRiderId);
    void setTelemetry(const GroupProtocol::RiderTelemetry &telemetry);
    /// Your own numbers come from the workout, not the relay.
    void setOwnTelemetry(const GroupProtocol::RiderTelemetry &telemetry);
    void setRoomCodeForPreview(const QString &roomCode) { m_previewCode = roomCode; refresh(); }
    /// Their finish times count from the room's start; your own clock began \a seconds after it.
    void setYourStartLag(double seconds) { m_yourStartLagSec = seconds; }
    void setRideStarted();
    /// Puts you on the last wheel of the biggest bunch on the road, before your first step.
    /// False, and nothing changed, when nobody is out there: start from the line.
    bool joinFriends();
    /// Today's ride without a workout: where you set off (SharedRoad::startM()), at your first pedal stroke.
    void startAmongOthers();
    bool isFreeRide() const { return isDaily() && !m_keepTogether; }
    /// Where the workout group is, for the others to agree on; only from someone in it.
    std::optional<double> bunchToSend() const { return isDaily() && m_keepTogether ? m_bunchM : std::nullopt; }
    void showChat(const GroupProtocol::ChatMessage &message);
    /// Encourages the others or says bye: an arm up on the road. Not in a boat, both hands on the oars.
    /// Every 10 s at most, and 20 an hour; the relay holds everyone to it.
    void sendEmote(GroupProtocol::Emote emote);
    /// Until you may send the next one; 0: now.
    qint64 emoteWaitMs();
    void showEmote(const GroupProtocol::EmoteMessage &message);
    /// A line of the app's own, among the messages.
    void showNote(const QString &note);
    /// Opens the message box over the road (the T key); it goes once sent or left.
    void openChat();
    void copyRoomCode();
    void refresh();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    qint64 reportAgeMs(const GroupProtocol::RiderTelemetry &telemetry) const;
    void putOnRoad(const GroupProtocol::RiderTelemetry &telemetry);
    void closeChat();
    bool hasFinished(const GroupProtocol::RiderTelemetry &telemetry) const;
    void placeRiders();
    bool isDaily() const;
    bool sharesRoad() const;
    int bunchLeaderRow() const;   // -1: nobody is on a workout
    void followBunch();
    void placeOnSharedRoad();
    double placeNowM(const GroupProtocol::RiderTelemetry &telemetry) const;
    QString statusLine() const;

    QPointer<GroupSession> m_session;
    RaceSimulation *m_race;
    RaceView *m_view;
    GroupRidersModel *m_riders;
    bool m_keepTogether;
    bool m_rideStarted = false;
    double m_yourStartLagSec = 0.0;
    QElapsedTimer m_sinceStart;
    bool m_codeCopied = false;
    QHash<QString, int> m_onRoad;   // rider id to index in the race
    QStringList m_joinOrder;
    std::optional<double> m_bunchM;   // the workout group's place: its longest there moves it, the others follow
    double m_bunchMps = 0.0;
    double m_bunchMovedAtM = 0.0;   // where you were when it last moved
    QHash<QString, QString> m_flags;   // rider id to a country's code
    QString m_previewCode;
    QLineEdit *m_chatEdit;
    QList<qint64> m_emotesSentMs;   // in the last hour
    QTimer m_refreshTimer;
};

#endif // GROUPCOURSERIDE_H
