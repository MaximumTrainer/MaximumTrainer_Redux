#include "groupprotocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QUrlQuery>

#include <algorithm>
#include <cmath>
#include <limits>

namespace GroupProtocol {

namespace {

const QString kCodeAlphabet = QStringLiteral("0123456789ABCDEFGHJKMNPQRSTVWXYZ");
constexpr int kCodeLength = 4;

QByteArray toFrame(const QJsonObject &object) {
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

QUrl wsUrl(const QUrl &relayBaseUrl, const QUrlQuery &query) {
    QUrl url(relayBaseUrl);
    QString path = url.path();
    if (path.endsWith(QLatin1Char('/'))) path.chop(1);
    url.setPath(path + QStringLiteral("/ws"));
    url.setQuery(query);
    return url;
}

std::optional<int> optionalInt(const QJsonObject &object, const QString &key) {
    const QJsonValue value = object.value(key);
    if (!value.isDouble()) return std::nullopt;
    return qRound(value.toDouble());
}

SharedSensors sensorsFromJson(const QJsonObject &object) {
    SharedSensors sensors;
    sensors.power = object.value(QStringLiteral("power")).toBool();
    sensors.heartRate = object.value(QStringLiteral("hr")).toBool();
    sensors.cadence = object.value(QStringLiteral("cad")).toBool();
    return sensors;
}

SharedWorkout workoutFromJson(const QJsonObject &object) {
    SharedWorkout workout;
    workout.name = object.value(QStringLiteral("name")).toString();
    workout.xml = object.value(QStringLiteral("xml")).toString().toUtf8();
    workout.courseId = object.value(QStringLiteral("course")).toString();
    workout.keepTogether = object.value(QStringLiteral("together")).toBool(true);
    return workout;
}

} // namespace

QString normalizeRoomCode(const QString &userInput) {
    QString code = userInput.trimmed().toUpper();
    if (code.startsWith(QStringLiteral("GRP-"))) code.remove(0, 4);
    code.replace(QLatin1Char('O'), QLatin1Char('0'));
    code.replace(QLatin1Char('I'), QLatin1Char('1'));
    code.replace(QLatin1Char('L'), QLatin1Char('1'));
    if (code.size() != kCodeLength) return QString();
    for (const QChar character : code)
        if (!kCodeAlphabet.contains(character)) return QString();
    return code;
}

QUrl createRoomUrl(const QUrl &relayBaseUrl, const QString &displayName, const QString &look, const QString &flag) {
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("v"), QString::number(kProtocolVersion));
    query.addQueryItem(QStringLiteral("create"), QStringLiteral("1"));
    query.addQueryItem(QStringLiteral("name"), displayName);
    if (!look.isEmpty()) query.addQueryItem(QStringLiteral("look"), look);
    if (!flag.isEmpty()) query.addQueryItem(QStringLiteral("flag"), flag);
    return wsUrl(relayBaseUrl, query);
}

QUrl joinRoomUrl(const QUrl &relayBaseUrl, const QString &roomCode,
                 const QString &displayName, const QString &rejoinToken, const QString &look, const QString &flag) {
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("v"), QString::number(kProtocolVersion));
    query.addQueryItem(QStringLiteral("code"), normalizeRoomCode(roomCode));
    query.addQueryItem(QStringLiteral("name"), displayName);
    if (!rejoinToken.isEmpty()) query.addQueryItem(QStringLiteral("token"), rejoinToken);
    if (!look.isEmpty()) query.addQueryItem(QStringLiteral("look"), look);
    if (!flag.isEmpty()) query.addQueryItem(QStringLiteral("flag"), flag);
    return wsUrl(relayBaseUrl, query);
}

QUrl dailyRoomUrl(const QUrl &relayBaseUrl, bool rowing, const QString &displayName, const QString &look,
                  const QString &roomCode, const QString &rejoinToken, const QString &flag) {
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("v"), QString::number(kProtocolVersion));
    query.addQueryItem(QStringLiteral("daily"), rowing ? QStringLiteral("rowing") : QStringLiteral("cycling"));
    query.addQueryItem(QStringLiteral("name"), displayName);
    if (!rejoinToken.isEmpty()) {
        query.addQueryItem(QStringLiteral("code"), roomCode);
        query.addQueryItem(QStringLiteral("token"), rejoinToken);
    }
    if (!look.isEmpty()) query.addQueryItem(QStringLiteral("look"), look);
    if (!flag.isEmpty()) query.addQueryItem(QStringLiteral("flag"), flag);
    return wsUrl(relayBaseUrl, query);
}

QString shortName(const QString &name) {
    const QStringList words = name.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.size() < 2) return words.value(0);
    return words.constFirst() + QLatin1Char(' ') + words.constLast().left(1).toUpper() + QLatin1Char('.');
}

QByteArray encodePing(qint64 localSendMs) {
    return toFrame({{QStringLiteral("type"), QStringLiteral("ping")},
                    {QStringLiteral("t0"), double(localSendMs)}});
}

QByteArray encodeReady(bool isReady, const SharedSensors &sensors) {
    const QJsonObject sensorsJson{{QStringLiteral("power"), sensors.power},
                                  {QStringLiteral("hr"), sensors.heartRate},
                                  {QStringLiteral("cad"), sensors.cadence}};
    return toFrame({{QStringLiteral("type"), QStringLiteral("ready")},
                    {QStringLiteral("ready"), isReady},
                    {QStringLiteral("sensors"), sensorsJson}});
}

QByteArray encodeWorkout(const SharedWorkout &workout) {
    return toFrame({{QStringLiteral("type"), QStringLiteral("workout")},
                    {QStringLiteral("name"), workout.name},
                    {QStringLiteral("xml"), QString::fromUtf8(workout.xml)},
                    {QStringLiteral("course"), workout.courseId},
                    {QStringLiteral("together"), workout.keepTogether}});
}

QByteArray encodeStart(qint64 startAtServerMs) {
    return toFrame({{QStringLiteral("type"), QStringLiteral("start")},
                    {QStringLiteral("at"), double(startAtServerMs)}});
}

QByteArray encodeTelemetry(const RiderTelemetry &telemetry) {
    QJsonObject object{{QStringLiteral("type"), QStringLiteral("tel")},
                       {QStringLiteral("t"), qRound(telemetry.elapsedWorkoutSeconds * 10.0) / 10.0},
                       {QStringLiteral("iv"), telemetry.intervalIndex},
                       {QStringLiteral("st"), statusToWire(telemetry.status)}};
    if (telemetry.powerWatts) object.insert(QStringLiteral("p"), *telemetry.powerWatts);
    if (telemetry.targetPowerWatts) object.insert(QStringLiteral("tgt"), *telemetry.targetPowerWatts);
    if (telemetry.heartRateBpm) object.insert(QStringLiteral("hr"), *telemetry.heartRateBpm);
    if (telemetry.cadenceRpm) object.insert(QStringLiteral("cad"), *telemetry.cadenceRpm);
    if (telemetry.percentFtp) object.insert(QStringLiteral("pf"), *telemetry.percentFtp);
    if (telemetry.sentServerMs) object.insert(QStringLiteral("at"), static_cast<double>(*telemetry.sentServerMs));
    if (telemetry.distanceM) object.insert(QStringLiteral("d"), std::round(*telemetry.distanceM * 100.0) / 100.0);
    if (telemetry.speedMps) object.insert(QStringLiteral("v"), qRound(*telemetry.speedMps * 100.0) / 100.0);
    if (telemetry.lateralM) object.insert(QStringLiteral("x"), qRound(*telemetry.lateralM * 100.0) / 100.0);
    if (const double accel = std::round(telemetry.accelMps2 * 100.0) / 100.0; accel != 0.0) object.insert(QStringLiteral("a"), accel);
    if (telemetry.joinedLate) object.insert(QStringLiteral("late"), true);
    if (telemetry.freeRide) object.insert(QStringLiteral("fr"), true);
    if (telemetry.wattsPerKg) object.insert(QStringLiteral("wkg"), qRound(*telemetry.wattsPerKg * 10.0) / 10.0);
    if (telemetry.averageWattsPerKg) object.insert(QStringLiteral("aw"), qRound(*telemetry.averageWattsPerKg * 10.0) / 10.0);
    if (telemetry.setsPace) object.insert(QStringLiteral("lead"), true);
    if (!telemetry.groupOrder.isEmpty()) object.insert(QStringLiteral("ord"), QJsonArray::fromStringList(telemetry.groupOrder));
    return toFrame(object);
}

QByteArray encodeLeave() {
    return toFrame({{QStringLiteral("type"), QStringLiteral("leave")}});
}

QByteArray encodeChat(const QString &text) {
    return toFrame({{QStringLiteral("type"), QStringLiteral("chat")},
                    {QStringLiteral("text"), text.trimmed().left(kMaxChatLength)}});
}

QByteArray encodeEmote(Emote emote) {
    return toFrame({{QStringLiteral("type"), QStringLiteral("emote")},
                    {QStringLiteral("kind"), emote == Emote::Bye ? QStringLiteral("bye") : QStringLiteral("cheer")}});
}

QString statusToWire(RiderStatus status) {
    switch (status) {
    case RiderStatus::Paused: return QStringLiteral("paused");
    case RiderStatus::Done:   return QStringLiteral("done");
    case RiderStatus::Riding: break;
    }
    return QStringLiteral("riding");
}

RiderStatus statusFromWire(const QString &wire) {
    if (wire == QLatin1String("paused")) return RiderStatus::Paused;
    if (wire == QLatin1String("done")) return RiderStatus::Done;
    return RiderStatus::Riding;
}

IncomingMessage decode(const QByteArray &frame) {
    IncomingMessage message;
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(frame, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) return message;
    const QJsonObject object = document.object();
    const QString type = object.value(QStringLiteral("type")).toString();

    if (type == QLatin1String("welcome")) {
        message.type = MessageType::Welcome;
        Welcome &welcome = message.welcome;
        const QString relayCode = object.value(QStringLiteral("code")).toString();
        const QString bareCode = normalizeRoomCode(relayCode);
        welcome.roomCode = bareCode.isEmpty() ? relayCode : bareCode;
        welcome.yourRiderId = object.value(QStringLiteral("you")).toString();
        welcome.rejoinToken = object.value(QStringLiteral("token")).toString();
        welcome.isHost = object.value(QStringLiteral("host")).toBool();
        welcome.serverMs = qint64(object.value(QStringLiteral("serverMs")).toDouble());
        welcome.maxRiders = object.value(QStringLiteral("maxRiders")).toInt(kMaxRiders);
        if (object.value(QStringLiteral("startAt")).isDouble())
            welcome.startAtServerMs = qint64(object.value(QStringLiteral("startAt")).toDouble());
        if (object.value(QStringLiteral("workout")).isObject())
            welcome.workout = workoutFromJson(object.value(QStringLiteral("workout")).toObject());
    } else if (type == QLatin1String("roster")) {
        message.type = MessageType::Roster;
        message.hostRiderId = object.value(QStringLiteral("hostId")).toString();
        const QJsonArray riders = object.value(QStringLiteral("riders")).toArray();
        for (const QJsonValue value : riders) {
            const QJsonObject rider = value.toObject();
            RosterEntry entry;
            entry.riderId = rider.value(QStringLiteral("id")).toString();
            entry.name = rider.value(QStringLiteral("name")).toString();
            entry.look = rider.value(QStringLiteral("look")).toString();
            entry.flag = rider.value(QStringLiteral("flag")).toString();
            entry.isHost = rider.value(QStringLiteral("host")).toBool();
            entry.isReady = rider.value(QStringLiteral("ready")).toBool();
            entry.sensors = sensorsFromJson(rider.value(QStringLiteral("sensors")).toObject());
            message.roster.append(entry);
        }
    } else if (type == QLatin1String("workout")) {
        message.type = MessageType::Workout;
        message.workout = workoutFromJson(object);
    } else if (type == QLatin1String("start")) {
        message.type = MessageType::Start;
        message.startAtServerMs = qint64(object.value(QStringLiteral("at")).toDouble());
    } else if (type == QLatin1String("tel")) {
        message.type = MessageType::Telemetry;
        RiderTelemetry &telemetry = message.telemetry;
        telemetry.riderId = object.value(QStringLiteral("id")).toString();
        telemetry.elapsedWorkoutSeconds = object.value(QStringLiteral("t")).toDouble();
        telemetry.joinedLate = object.value(QStringLiteral("late")).toBool();
        telemetry.freeRide = object.value(QStringLiteral("fr")).toBool();
        constexpr double kMostWattsPerKg = 30.0;
        if (const QJsonValue wattsPerKg = object.value(QStringLiteral("wkg")); wattsPerKg.isDouble())
            telemetry.wattsPerKg = std::clamp(wattsPerKg.toDouble(), 0.0, kMostWattsPerKg);
        if (const QJsonValue average = object.value(QStringLiteral("aw")); average.isDouble())
            telemetry.averageWattsPerKg = std::clamp(average.toDouble(), 0.0, kMostWattsPerKg);
        telemetry.setsPace = object.value(QStringLiteral("lead")).toBool();
        constexpr qsizetype kMostRiders = 100;
        const QJsonArray order = object.value(QStringLiteral("ord")).toArray();
        for (const QJsonValue riderId : order)
            if (telemetry.groupOrder.size() < kMostRiders)
                telemetry.groupOrder.append(riderId.toString());
        telemetry.powerWatts = optionalInt(object, QStringLiteral("p"));
        telemetry.targetPowerWatts = optionalInt(object, QStringLiteral("tgt"));
        telemetry.heartRateBpm = optionalInt(object, QStringLiteral("hr"));
        telemetry.cadenceRpm = optionalInt(object, QStringLiteral("cad"));
        telemetry.percentFtp = optionalInt(object, QStringLiteral("pf"));
        if (const QJsonValue distance = object.value(QStringLiteral("d")); distance.isDouble())
            telemetry.distanceM = distance.toDouble();
        if (const QJsonValue speed = object.value(QStringLiteral("v")); speed.isDouble())
            telemetry.speedMps = std::clamp(speed.toDouble(), 0.0, 40.0);
        constexpr double kMostAccelMps2 = 3.0;
        telemetry.accelMps2 = std::clamp(object.value(QStringLiteral("a")).toDouble(), -kMostAccelMps2, kMostAccelMps2);
        if (const QJsonValue across = object.value(QStringLiteral("x")); across.isDouble())
            telemetry.lateralM = std::clamp(across.toDouble(), -5.0, 5.0);
        if (const QJsonValue sentAt = object.value(QStringLiteral("at")); sentAt.isDouble())
            telemetry.sentServerMs = static_cast<qint64>(sentAt.toDouble());
        telemetry.intervalIndex = object.value(QStringLiteral("iv")).toInt();
        telemetry.status = statusFromWire(object.value(QStringLiteral("st")).toString());
    } else if (type == QLatin1String("pong")) {
        message.type = MessageType::Pong;
        message.pong.localSendMs = qint64(object.value(QStringLiteral("t0")).toDouble());
        message.pong.serverMs = qint64(object.value(QStringLiteral("serverMs")).toDouble());
    } else if (type == QLatin1String("error")) {
        message.type = MessageType::Error;
        message.errorCode = object.value(QStringLiteral("code")).toString();
        message.errorDetail = object.value(QStringLiteral("detail")).toString();
    } else if (type == QLatin1String("keepalive")) {
        message.type = MessageType::Keepalive;
    } else if (type == QLatin1String("chat")) {
        message.type = MessageType::Chat;
        message.chat.riderId = object.value(QStringLiteral("id")).toString();
        message.chat.name = object.value(QStringLiteral("name")).toString();
        message.chat.text = object.value(QStringLiteral("text")).toString().left(kMaxChatLength);
    } else if (const QString kind = object.value(QStringLiteral("kind")).toString();
               type == QLatin1String("emote") && (kind == QLatin1String("cheer") || kind == QLatin1String("bye"))) {   // a later app's others: not known here
        message.type = MessageType::Emote;
        message.emote = {object.value(QStringLiteral("id")).toString(), object.value(QStringLiteral("name")).toString(),
                         kind == QLatin1String("bye") ? Emote::Bye : Emote::Cheer};
    }
    return message;
}

std::optional<qint64> estimateServerOffsetMs(const QList<ClockSample> &samples) {
    std::optional<qint64> bestOffset;
    qint64 bestRoundTrip = std::numeric_limits<qint64>::max();
    for (const ClockSample &sample : samples) {
        const qint64 roundTrip = sample.localReceiveMs - sample.localSendMs;
        if (roundTrip < 0 || roundTrip >= bestRoundTrip) continue;
        bestRoundTrip = roundTrip;
        const qint64 localMidpoint = sample.localSendMs + roundTrip / 2;
        bestOffset = sample.serverMs - localMidpoint;
    }
    return bestOffset;
}

} // namespace GroupProtocol
