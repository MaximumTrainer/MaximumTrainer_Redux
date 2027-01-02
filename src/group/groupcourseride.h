#ifndef GROUPCOURSERIDE_H
#define GROUPCOURSERIDE_H

#include "groupprotocol.h"
#include "groupridersmodel.h"
#include "racesimulation.h"

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>

class GroupSession;
class QLineEdit;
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
    /// Where you set off in a ride under way, at your first pedal stroke: in the workout group,
    /// or in today's ride without a workout where SharedRoad::startM() says.
    void startAmongOthers();
    /// On your own on a road a workout group shares: no workout, or done with it.
    bool isFreeRide() const { return sharesRoad() && !m_keepTogether; }
    /// Your workout is over: from where the group is, you ride on as you like.
    void workoutDone();
    /// Kept together: your W/kg over the last seconds, and whether the group follows you.
    std::optional<double> averageToSend() const { return m_keepTogether ? std::optional(yourAverage()) : std::nullopt; }
    bool setsPace() const { return m_setsPace; }
    /// Setting the pace: how the others line up behind you.
    QStringList orderToSend() const { return m_setsPace ? m_bunchOrder.mid(1) : QStringList(); }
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
    bool isInBunch(int row) const;
    int bunchLeaderRow() const;   // -1: nobody is on a workout
    double yourAverage() const;
    QString paceText() const;
    int paceClaim(const GroupRidersModel::RiderRow &rider) const;
    void averageYourEffort(const GroupProtocol::RiderTelemetry &telemetry);
    void takeOrLeaveThePace();
    void orderBunch();
    void followPace();
    QList<int> listOrder();
    void followBunch();
    void placeOnSharedRoad();
    RaceSimulation::Moving placeNow(const GroupProtocol::RiderTelemetry &telemetry) const;
    QString statusLine() const;

    QPointer<GroupSession> m_session;
    RaceSimulation *m_race;
    RaceView *m_view;
    GroupRidersModel *m_riders;
    bool m_keepTogether;
    const bool m_roomTogether;   // as the ride began: yours may be over
    bool m_workoutDone = false;
    double m_yourAverage = 0.0;   // W/kg
    double m_averagedToSec = -1.0;
    bool m_setsPace = false;
    QElapsedTimer m_sinceBack;   // reconnected: first hear who sets the pace now
    double m_strongerSinceSec = -1.0;
    QStringList m_bunchOrder;   // front to back
    QStringList m_listed;
    bool m_rideStarted = false;
    double m_yourStartLagSec = 0.0;
    QElapsedTimer m_sinceStart;
    bool m_codeCopied = false;
    QHash<QString, int> m_onRoad;   // rider id to index in the race
    QStringList m_joinOrder;
    std::optional<RaceSimulation::Moving> m_bunch;   // the front of the workout group, now
    QHash<QString, QString> m_flags;   // rider id to a country's code
    QString m_previewCode;
    QLineEdit *m_chatEdit;
    QList<qint64> m_emotesSentMs;   // in the last hour
    QTimer m_refreshTimer;
};

#endif // GROUPCOURSERIDE_H
