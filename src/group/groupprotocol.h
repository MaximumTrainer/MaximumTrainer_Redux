#ifndef GROUPPROTOCOL_H
#define GROUPPROTOCOL_H

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <optional>

/// Wire format shared with workers/group-relay/worker.js. Pure functions only,
/// so everything here is unit-tested without a socket.
namespace GroupProtocol {

constexpr int kProtocolVersion = 1;
constexpr int kMaxRiders = 20;
constexpr int kTelemetryIntervalMs = 1000;
/// Each message counts against the relay's free daily limit. Kept together,
/// nobody's place depends on it, unless you set the pace; paused, only that you are still there.
constexpr int kTogetherTelemetryIntervalMs = 2000;
constexpr int kPausedTelemetryIntervalMs = 10000;

enum class RiderStatus { Riding, Paused, Done };

struct RiderTelemetry {
    QString riderId;                     // filled by the relay on receipt
    double elapsedWorkoutSeconds = 0.0;  // once Done at the finish of a free ride: the time they finished in
    std::optional<int> powerWatts;
    std::optional<int> targetPowerWatts;
    std::optional<int> heartRateBpm;
    std::optional<int> cadenceRpm;
    std::optional<double> distanceM;     // along the course
    std::optional<double> speedMps;      // there, and how far right of its middle; neither from an older app
    std::optional<double> lateralM;
    double accelMps2 = 0.0;
    std::optional<qint64> sentServerMs;  // on the relay's clock, which every rider knows
    std::optional<int> percentFtp;       // power as % of the rider's FTP; FTP itself is never sent
    bool joinedLate = false;             // a ride under way, beside the others: no finish time
    bool freeRide = false;               // no workout, or done with it: at their own place on the road
    std::optional<double> wattsPerKg;
    std::optional<double> averageWattsPerKg;   // kept together: over the last seconds, for their place in the group
    bool setsPace = false;               // ...the one it follows: its place is theirs
    QStringList groupOrder = {};         // ...who says how the others line up behind, or each app would have its own order
    int intervalIndex = 0;
    RiderStatus status = RiderStatus::Riding;
};

struct SharedSensors {
    bool power = false;
    bool heartRate = false;
    bool cadence = false;
};

struct RosterEntry {
    QString riderId;
    QString name;
    QString look = {};                   // RiderShape::toWire(); empty: an older app
    QString flag = {};                   // a country's code; empty: none shown
    bool isHost = false;
    bool isReady = false;
    SharedSensors sensors;
};

struct SharedWorkout {
    QString name;
    QByteArray xml;
    QString courseId = {};     // empty: shared by an app from before courses were
    bool keepTogether = true;

    /// No workout: everyone rides the course at their own pace, to its finish.
    bool isFreeRide() const { return xml.isEmpty() && !courseId.isEmpty(); }
};

struct Welcome {
    QString roomCode;
    QString yourRiderId;
    QString rejoinToken;
    bool isHost = false;
    qint64 serverMs = 0;
    int maxRiders = kMaxRiders;
    std::optional<qint64> startAtServerMs;
    std::optional<SharedWorkout> workout;
};

/// A chat line as the relay forwards it (already trimmed and length-capped).
struct ChatMessage {
    QString riderId;
    QString name;
    QString text;
};

/// One key: a gesture on the road, no words, so strangers can be allowed it too.
enum class Emote { Cheer, Bye };
struct EmoteMessage {
    QString riderId;
    QString name;
    Emote emote = Emote::Cheer;
};

/// Kept in sync with the relay (workers/group-relay/worker.js).
inline constexpr int kMinEmoteIntervalMs = 10000;
inline constexpr int kMaxEmotesPerHour = 20;
inline constexpr int kMaxChatLength = 120;
inline constexpr int kMinChatIntervalMs = 2000;

struct ClockSample {
    qint64 localSendMs = 0;
    qint64 localReceiveMs = 0;
    qint64 serverMs = 0;
};

enum class MessageType { Unknown, Welcome, Roster, Workout, Start, Telemetry, Pong, Error, Keepalive, Chat, Emote };

struct IncomingMessage {
    MessageType type = MessageType::Unknown;
    Welcome welcome;
    QList<RosterEntry> roster;
    QString hostRiderId;
    SharedWorkout workout;
    qint64 startAtServerMs = 0;
    RiderTelemetry telemetry;
    ClockSample pong;            // localSendMs + serverMs; caller fills localReceiveMs
    QString errorCode;
    QString errorDetail;
    ChatMessage chat;
    EmoteMessage emote;
};

QString normalizeRoomCode(const QString &userInput);   // "grp-7kq2" -> "7KQ2", empty if invalid

/// \a look: RiderShape::toWire(), \a flag: a country's code; both for the others to see.
QUrl createRoomUrl(const QUrl &relayBaseUrl, const QString &displayName, const QString &look = QString(), const QString &flag = QString());
QUrl joinRoomUrl(const QUrl &relayBaseUrl, const QString &roomCode,
                 const QString &displayName, const QString &rejoinToken = QString(),
                 const QString &look = QString(), const QString &flag = QString());
/// Today's open room; \a roomCode and \a rejoinToken to get back into the one you were in.
QUrl dailyRoomUrl(const QUrl &relayBaseUrl, bool rowing, const QString &displayName, const QString &look = QString(),
                  const QString &roomCode = QString(), const QString &rejoinToken = QString(), const QString &flag = QString());
/// "Maxime B." of a whole name: in a room open to everyone.
QString shortName(const QString &name);

QByteArray encodePing(qint64 localSendMs);
QByteArray encodeReady(bool isReady, const SharedSensors &sensors);
QByteArray encodeWorkout(const SharedWorkout &workout);
QByteArray encodeStart(qint64 startAtServerMs);
QByteArray encodeTelemetry(const RiderTelemetry &telemetry);
QByteArray encodeLeave();
QByteArray encodeChat(const QString &text);
QByteArray encodeEmote(Emote emote);

IncomingMessage decode(const QByteArray &frame);

QString statusToWire(RiderStatus status);
RiderStatus statusFromWire(const QString &wire);

/// Offset to add to the local clock to get server time, taken from the sample
/// with the shortest round trip (the least queueing noise). nullopt if empty.
std::optional<qint64> estimateServerOffsetMs(const QList<ClockSample> &samples);

} // namespace GroupProtocol

#endif // GROUPPROTOCOL_H
