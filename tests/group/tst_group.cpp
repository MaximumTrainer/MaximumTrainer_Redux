#include <QtTest/QtTest>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QUrlQuery>
#include <QWebSocket>
#include <QWebSocketServer>

#include "sharedroad.h"
#include "groupprotocol.h"
#include "groupsession.h"
#include "groupridersmodel.h"
#include "groupridecoordinator.h"

using namespace GroupProtocol;

class TstGroup : public QObject
{
    Q_OBJECT

private slots:
    void normalizeRoomCode_data();
    void normalizeRoomCode();
    void joinUrlCarriesVersionCodeNameAndToken();
    void createUrlKeepsRelayPathPrefix();
    void dailyRoom_urlAndShortName();
    void dailyRoom_startsWhenYouDo();
    void telemetryRoundTripsAndOmitsMissingSensors();
    void decodeWelcomeWithWorkoutAndStart();
    void decodeRoster();
    void decodeErrorAndGarbage();
    void clockOffsetUsesShortestRoundTrip();
    void clockOffsetIgnoresImpossibleSamples();
    void ridersModelPutsYouFirstThenJoinOrder();
    void chatEncodesTrimmedAndCapped();
    void emotesAndFlagsOnTheWire();
    void freeRidersOnTheWire();
    void freeRideStartsNearOthers();
    void chatDecodesAndShowsForAWhile();
    void ridersModelStates();
    void ridersModelDetailShowsBehindAndAhead();
    void ridersModelKeepsTelemetryAcrossRosterChanges();
    void coordinatorPastStartRidesAtOnceAndSendsTelemetry();
    void coordinatorFutureStartCountsDownThenRides();
    void coordinatorOmitsMissingSensorsAndStopsWhenDone();
    void coordinatorIgnoresStartAfterRideBegan();
    void joiningLateWaitsForEveryonesPlace();
    void courseAndKeepTogetherAreShared();
    void aFreeRideIsACourseWithoutAWorkout();
    void coordinatorKeepsSendingPastTheFinish();
    void finishTimesCountFromTheRoomsStart();
    void aPausedRiderIsNotLost();
    void joiningLateStillSetsTheClockRight();
    void liveTwoRidersShareStartAndTelemetry();
    void liveHostReadyAfterDelaySurvivesJoins();

private:
    static QList<RosterEntry> roster(std::initializer_list<const char *> ids) {
        QList<RosterEntry> entries;
        for (const char *id : ids) {
            RosterEntry entry;
            entry.riderId = QString::fromLatin1(id);
            entry.name = QStringLiteral("Name ") + entry.riderId;
            entry.isReady = true;
            entries.append(entry);
        }
        return entries;
    }
    static RiderTelemetry tel(const char *id, std::optional<int> power, std::optional<int> target, double elapsed = 100) {
        RiderTelemetry telemetry;
        telemetry.riderId = QString::fromLatin1(id);
        telemetry.powerWatts = power;
        telemetry.targetPowerWatts = target;
        telemetry.elapsedWorkoutSeconds = elapsed;
        return telemetry;
    }
    static QJsonObject parse(const QByteArray &frame) { return QJsonDocument::fromJson(frame).object(); }
};

void TstGroup::normalizeRoomCode_data() {
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("expected");
    QTest::newRow("display form") << "GRP-7KQ2" << "7KQ2";
    QTest::newRow("lowercase + spaces") << "  grp-7kq2 " << "7KQ2";
    QTest::newRow("bare code") << "7KQ2" << "7KQ2";
    QTest::newRow("O/I/L typed for 0/1") << "OIL2" << "0112";
    QTest::newRow("U is not in the alphabet") << "7KU2" << "";
    QTest::newRow("too short") << "7KQ" << "";
    QTest::newRow("too long") << "7KQ22" << "";
}

void TstGroup::normalizeRoomCode() {
    QFETCH(QString, input);
    QFETCH(QString, expected);
    QCOMPARE(GroupProtocol::normalizeRoomCode(input), expected);
}

void TstGroup::joinUrlCarriesVersionCodeNameAndToken() {
    const QUrl url = joinRoomUrl(QUrl("wss://relay.example/"), "grp-7kq2", "Julie D", "tok123");
    QCOMPARE(url.scheme(), QStringLiteral("wss"));
    QCOMPARE(url.path(), QStringLiteral("/ws"));
    const QUrlQuery query(url);
    QCOMPARE(query.queryItemValue("v"), QString::number(kProtocolVersion));
    QCOMPARE(query.queryItemValue("code"), QStringLiteral("7KQ2"));
    QCOMPARE(query.queryItemValue("name", QUrl::FullyDecoded), QStringLiteral("Julie D"));
    QCOMPARE(query.queryItemValue("token"), QStringLiteral("tok123"));
    QVERIFY(!QUrlQuery(joinRoomUrl(QUrl("ws://h"), "7KQ2", "A")).hasQueryItem("token"));
}

void TstGroup::createUrlKeepsRelayPathPrefix() {
    QVERIFY(createRoomUrl(QUrl("wss://example.com"), "Host", "w42").query().contains("look=w42"));
    const QUrl url = createRoomUrl(QUrl("wss://example.com/relay"), "Host");
    QCOMPARE(url.path(), QStringLiteral("/relay/ws"));
    QCOMPARE(QUrlQuery(url).queryItemValue("create"), QStringLiteral("1"));
}

void TstGroup::dailyRoom_urlAndShortName() {
    const QUrl base(QStringLiteral("wss://relay.test"));
    const QUrlQuery first(dailyRoomUrl(base, false, QStringLiteral("Julie R.")));
    QCOMPARE(first.queryItemValue(QStringLiteral("daily")), QStringLiteral("cycling"));
    QVERIFY(!first.hasQueryItem(QStringLiteral("token")) && !first.hasQueryItem(QStringLiteral("create")));
    const QUrlQuery back(dailyRoomUrl(base, true, QStringLiteral("Julie R."), {}, QStringLiteral("DAILY-rowing-20819-1"), QStringLiteral("abc")));
    QCOMPARE(back.queryItemValue(QStringLiteral("daily")), QStringLiteral("rowing"));
    QCOMPARE(back.queryItemValue(QStringLiteral("code")), QStringLiteral("DAILY-rowing-20819-1"));
    QCOMPARE(back.queryItemValue(QStringLiteral("token")), QStringLiteral("abc"));
    QCOMPARE(shortName(QStringLiteral("Julie Roy")), QStringLiteral("Julie R."));
    QCOMPARE(shortName(QStringLiteral(" Anne Marie de la tour ")), QStringLiteral("Anne T."));
    QCOMPARE(shortName(QStringLiteral("Julie")), QStringLiteral("Julie"));
    QCOMPARE(shortName(QString()), QString());
}

// Nothing goes out, and the ride has not begun, until you start yours.
void TstGroup::dailyRoom_startsWhenYouDo() {
    GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:1")));
    session.joinDailyRoom(false, QStringLiteral("Julie"));
    bool started = false;
    GroupRideCoordinator coordinator(&session, [&started] {
        GroupRideCoordinator::RideSnapshot ride;
        ride.started = started;
        return ride;
    });
    QSignalSpy began(&coordinator, &GroupRideCoordinator::rideStarted);
    QSignalSpy sent(&coordinator, &GroupRideCoordinator::telemetrySent);
    coordinator.begin();
    QVERIFY(!coordinator.awaitingStart());
    QTest::qWait(1300);
    QCOMPARE(began.size() + sent.size(), 0);
    started = true;
    QTRY_VERIFY_WITH_TIMEOUT(sent.size() >= 2, 4000);
    QCOMPARE(began.size(), 1);
}

void TstGroup::freeRidersOnTheWire() {
    RiderTelemetry sent;
    sent.freeRide = true;
    QJsonObject object = parse(encodeTelemetry(sent));
    QVERIFY(!object.contains("aw") && !object.contains("lead") && !object.contains("wkg"));
    object.insert("id", "r3");
    QVERIFY(decode(QJsonDocument(object).toJson(QJsonDocument::Compact)).telemetry.freeRide);

    sent.freeRide = false;
    sent.averageWattsPerKg = 3.14;
    sent.setsPace = true;
    object = parse(encodeTelemetry(sent));
    QVERIFY(!object.contains("fr"));
    object.insert("id", "r3");
    const IncomingMessage message = decode(QJsonDocument(object).toJson(QJsonDocument::Compact));
    QVERIFY(!message.telemetry.freeRide);
    QCOMPARE(message.telemetry.averageWattsPerKg, std::optional<double>(3.1));
    QVERIFY(message.telemetry.setsPace);
}

void TstGroup::freeRideStartsNearOthers() {
    constexpr double kLapM = 10000.0;
    QVERIFY(!SharedRoad::startM({}, kLapM));
    QVERIFY(!SharedRoad::startM({5000.0, 900.0}, kLapM));
    QVERIFY(!SharedRoad::startM({9500.0}, kLapM));     // about to come round to the line
    QCOMPARE(SharedRoad::startM({7000.0, 4000.0}, kLapM), std::optional<double>(3700.0));
    QCOMPARE(SharedRoad::startM({24000.0}, kLapM), std::optional<double>(3700.0));   // on their third lap
    QCOMPARE(SharedRoad::onLap(9800.0, kLapM), -200.0);
}

void TstGroup::telemetryRoundTripsAndOmitsMissingSensors() {
    RiderTelemetry sent;
    sent.elapsedWorkoutSeconds = 1934.24;
    sent.powerWatts = 281;
    sent.targetPowerWatts = 290;
    sent.percentFtp = 105;
    sent.distanceM = 15321.44;
    sent.accelMps2 = -0.25;
    sent.groupOrder = {QStringLiteral("r3"), QStringLiteral("r1")};
    sent.speedMps = 11.236;
    sent.lateralM = -1.204;
    sent.sentServerMs = 1798544263824;
    sent.intervalIndex = 6;
    sent.status = RiderStatus::Paused;

    const QByteArray frame = encodeTelemetry(sent);
    const QJsonObject object = parse(frame);
    QCOMPARE(object.value("type").toString(), QStringLiteral("tel"));
    QVERIFY(!object.contains("hr"));
    QVERIFY(!object.contains("cad"));
    QVERIFY(frame.size() < 160);

    QJsonObject relayed = object;
    relayed.insert("id", "r3");
    const IncomingMessage message = decode(QJsonDocument(relayed).toJson(QJsonDocument::Compact));
    QCOMPARE(message.type, MessageType::Telemetry);
    QCOMPARE(message.telemetry.riderId, QStringLiteral("r3"));
    QCOMPARE(message.telemetry.elapsedWorkoutSeconds, 1934.2);
    QCOMPARE(message.telemetry.powerWatts, std::optional<int>(281));
    QCOMPARE(message.telemetry.targetPowerWatts, std::optional<int>(290));
    QCOMPARE(message.telemetry.percentFtp, std::optional<int>(105));
    QVERIFY(!message.telemetry.heartRateBpm.has_value());
    QCOMPARE(message.telemetry.distanceM, std::optional<double>(15321.44));
    QCOMPARE(message.telemetry.accelMps2, -0.25);
    QCOMPARE(message.telemetry.groupOrder, QStringList({"r3", "r1"}));
    QCOMPARE(message.telemetry.speedMps, std::optional<double>(11.24));
    QCOMPARE(message.telemetry.lateralM, std::optional<double>(-1.2));
    QCOMPARE(message.telemetry.sentServerMs, std::optional<qint64>(1798544263824));
    QCOMPARE(message.telemetry.intervalIndex, 6);
    QCOMPARE(message.telemetry.status, RiderStatus::Paused);
}

void TstGroup::decodeWelcomeWithWorkoutAndStart() {
    const QByteArray frame = R"({"type":"welcome","protocol":1,"code":"GRP-7KQ2","you":"r2","token":"abc",
        "host":false,"serverMs":1794580368903,"maxRiders":20,"startAt":1794580400000,
        "workout":{"name":"Over-Unders","xml":"<Workout/>"}})";
    const IncomingMessage message = decode(frame);
    QCOMPARE(message.type, MessageType::Welcome);
    QCOMPARE(message.welcome.roomCode, QStringLiteral("7KQ2"));
    QCOMPARE(message.welcome.yourRiderId, QStringLiteral("r2"));
    QCOMPARE(message.welcome.rejoinToken, QStringLiteral("abc"));
    QVERIFY(!message.welcome.isHost);
    QCOMPARE(message.welcome.serverMs, qint64(1794580368903));
    QCOMPARE(message.welcome.startAtServerMs, std::optional<qint64>(1794580400000));
    QVERIFY(message.welcome.workout.has_value());
    QCOMPARE(message.welcome.workout->name, QStringLiteral("Over-Unders"));
    QCOMPARE(message.welcome.workout->xml, QByteArray("<Workout/>"));

    const IncomingMessage fresh = decode(R"({"type":"welcome","startAt":null,"workout":null})");
    QVERIFY(!fresh.welcome.startAtServerMs.has_value());
    QVERIFY(!fresh.welcome.workout.has_value());
}

void TstGroup::decodeRoster() {
    const IncomingMessage message = decode(R"({"type":"roster","hostId":"r1","riders":[
        {"id":"r1","name":"Host","look":"w42","host":true,"ready":true,"sensors":{"power":true,"hr":true,"cad":false}},
        {"id":"r2","name":"Julie","host":false,"ready":false,"sensors":{}}]})");
    QCOMPARE(message.type, MessageType::Roster);
    QCOMPARE(message.hostRiderId, QStringLiteral("r1"));
    QCOMPARE(message.roster.size(), 2);
    QCOMPARE(message.roster[0].look, QStringLiteral("w42"));
    QVERIFY(message.roster[1].look.isEmpty());
    QVERIFY(message.roster[0].isHost);
    QVERIFY(message.roster[0].isReady);
    QVERIFY(message.roster[0].sensors.heartRate);
    QVERIFY(!message.roster[0].sensors.cadence);
    QCOMPARE(message.roster[1].name, QStringLiteral("Julie"));
    QVERIFY(!message.roster[1].isReady);
}

void TstGroup::decodeErrorAndGarbage() {
    const IncomingMessage error = decode(R"({"type":"error","code":"room_full","max":20})");
    QCOMPARE(error.type, MessageType::Error);
    QCOMPARE(error.errorCode, QStringLiteral("room_full"));
    QCOMPARE(decode("not json").type, MessageType::Unknown);
    QCOMPARE(decode("[1,2]").type, MessageType::Unknown);
    QCOMPARE(decode(R"({"type":"from_the_future"})").type, MessageType::Unknown);
}

void TstGroup::clockOffsetUsesShortestRoundTrip() {
    // Server is 5000 ms ahead. The slow sample's reply sat in a queue, which
    // would skew its midpoint; the fastest one should win.
    const QList<ClockSample> samples{
        {1000, 1400, 6050},   // 400 ms round trip
        {2000, 2020, 7010},   // 20 ms round trip -> offset exactly 5000
        {3000, 3100, 8090},
    };
    QCOMPARE(estimateServerOffsetMs(samples), std::optional<qint64>(5000));
    QVERIFY(!estimateServerOffsetMs({}).has_value());
}

void TstGroup::clockOffsetIgnoresImpossibleSamples() {
    const QList<ClockSample> samples{{2000, 1990, 0}, {1000, 1010, 1505}};
    QCOMPARE(estimateServerOffsetMs(samples), std::optional<qint64>(500));
}

void TstGroup::chatEncodesTrimmedAndCapped() {
    const QJsonObject sent = QJsonDocument::fromJson(
        GroupProtocol::encodeChat(QStringLiteral("  hi all  ") + QString(200, QLatin1Char('x')))).object();
    QCOMPARE(sent.value("type").toString(), QStringLiteral("chat"));
    QVERIFY(sent.value("text").toString().startsWith(QStringLiteral("hi all  x")));
    QCOMPARE(sent.value("text").toString().size(), GroupProtocol::kMaxChatLength);
}

void TstGroup::emotesAndFlagsOnTheWire() {
    const QJsonObject sent = QJsonDocument::fromJson(GroupProtocol::encodeEmote(GroupProtocol::Emote::Bye)).object();
    QCOMPARE(sent.value("type").toString(), QStringLiteral("emote"));
    QCOMPARE(sent.value("kind").toString(), QStringLiteral("bye"));
    const IncomingMessage cheer = decode(R"({"type":"emote","id":"r1","name":"Julie","kind":"cheer"})");
    QCOMPARE(cheer.type, MessageType::Emote);
    QCOMPARE(cheer.emote.emote, GroupProtocol::Emote::Cheer);
    QCOMPARE(decode(R"({"type":"emote","id":"r1","kind":"somersault"})").type, MessageType::Unknown);

    QCOMPARE(QUrlQuery(joinRoomUrl(QUrl("ws://h"), "7KQ2", "A", {}, {}, "ca")).queryItemValue("flag"), QStringLiteral("ca"));
    QVERIFY(!QUrlQuery(createRoomUrl(QUrl("ws://h"), "A")).hasQueryItem("flag"));
    QCOMPARE(QUrlQuery(dailyRoomUrl(QUrl("ws://h"), false, "A", {}, {}, {}, "fr")).queryItemValue("flag"), QStringLiteral("fr"));
    QCOMPARE(decode(R"({"type":"roster","riders":[{"id":"r1","name":"A","flag":"be"}]})").roster.at(0).flag, QStringLiteral("be"));
}

void TstGroup::chatDecodesAndShowsForAWhile() {
    const IncomingMessage message = decode(R"({"type":"chat","id":"r1","name":"Julie","text":"Last one!","at":1})");
    QCOMPARE(message.type, MessageType::Chat);
    QCOMPARE(message.chat.riderId, QStringLiteral("r1"));
    QCOMPARE(message.chat.name, QStringLiteral("Julie"));
    QCOMPARE(message.chat.text, QStringLiteral("Last one!"));

    GroupRidersModel model;
    model.setRoster(roster({"r1", "r2"}), "r2");
    const qint64 now = 1'000'000;
    model.setChat("r1", message.chat.text, now);
    const int julie = model.rowAt(0).riderId == QLatin1String("r1") ? 0 : 1;
    QCOMPARE(model.recentChat(model.rowAt(julie), now + 1000), QStringLiteral("Last one!"));
    QVERIFY(model.recentChat(model.rowAt(julie), now + GroupRidersModel::kChatShownMs + 1).isEmpty());
    QVERIFY(model.recentChat(model.rowAt(1 - julie), now).isEmpty());
}

void TstGroup::ridersModelPutsYouFirstThenJoinOrder() {
    GroupRidersModel model;
    model.setRoster(roster({"r1", "r2", "r3"}), "r2");
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.rowAt(0).riderId, QStringLiteral("r2"));
    QVERIFY(model.rowAt(0).isYou);
    QCOMPARE(model.rowAt(1).riderId, QStringLiteral("r1"));
    QCOMPARE(model.rowAt(2).riderId, QStringLiteral("r3"));
}

void TstGroup::ridersModelStates() {
    using State = GroupRidersModel::RowState;
    GroupRidersModel model;
    QList<RosterEntry> entries = roster({"me", "a", "b", "c", "d", "e"});
    entries[5].isReady = false;
    model.setRoster(entries, "me");
    const qint64 now = 1'000'000;
    model.updateTelemetry(tel("a", 210, 200), now);            // +5%: on target
    model.updateTelemetry(tel("b", 170, 200), now);            // -15%: off target
    RiderTelemetry paused = tel("c", 0, 200);
    paused.status = RiderStatus::Paused;
    model.updateTelemetry(paused, now);
    model.updateTelemetry(tel("d", 200, 200), now - GroupRidersModel::kStaleAfterMs - 1);

    QCOMPARE(model.stateOf(model.rowAt(0), now), State::Waiting);
    QCOMPARE(model.stateOf(model.rowAt(1), now), State::OnTarget);
    QCOMPARE(model.stateOf(model.rowAt(2), now), State::OffTarget);
    QCOMPARE(model.stateOf(model.rowAt(3), now), State::Paused);
    QCOMPARE(model.stateOf(model.rowAt(4), now), State::Stale);
    QCOMPARE(model.stateOf(model.rowAt(5), now), State::Connecting);

    // Your own row never goes stale: it is fed locally, not by the relay.
    model.updateOwnTelemetry(tel("", 200, 0), now - 60'000);
    QCOMPARE(model.stateOf(model.rowAt(0), now), State::OnTarget);
}

void TstGroup::ridersModelDetailShowsBehindAndAhead() {
    GroupRidersModel model;
    model.setRoster(roster({"me", "late", "early", "close"}), "me");
    const qint64 now = 5'000;
    model.updateOwnTelemetry(tel("", 200, 200, 600), now);
    RiderTelemetry late = tel("late", 200, 200, 576);
    late.percentFtp = 105;
    late.cadenceRpm = 92;
    model.updateTelemetry(late, now);
    model.updateTelemetry(tel("early", 200, 200, 671), now);
    model.updateTelemetry(tel("close", 200, 200, 597), now);

    QCOMPARE(model.detailLine(model.rowAt(1), now), QStringLiteral("105% FTP · 92 rpm · 0:24 behind"));
    QCOMPARE(model.detailLine(model.rowAt(2), now), QStringLiteral("1:11 ahead"));
    QCOMPARE(model.detailLine(model.rowAt(3), now), QString());
}

void TstGroup::ridersModelKeepsTelemetryAcrossRosterChanges() {
    GroupRidersModel model;
    model.setRoster(roster({"me", "a"}), "me");
    model.updateTelemetry(tel("a", 250, 250), 1000);
    model.setRoster(roster({"me", "a", "b"}), "me");
    QCOMPARE(model.rowCount(), 3);
    QVERIFY(model.rowAt(1).telemetry.has_value());
    QCOMPARE(model.rowAt(1).telemetry->powerWatts, std::optional<int>(250));
    model.setRoster(roster({"me", "b"}), "me");
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.rowAt(1).riderId, QStringLiteral("b"));
}

void TstGroup::liveTwoRidersShareStartAndTelemetry() {
    const QByteArray relay = qgetenv("GROUP_RELAY_URL");
    if (relay.isEmpty()) QSKIP("GROUP_RELAY_URL not set (run `npx wrangler dev` in workers/group-relay)");

    GroupSession host(QUrl(QString::fromUtf8(relay)));
    GroupSession rider(QUrl(QString::fromUtf8(relay)));
    QSignalSpy hostJoined(&host, &GroupSession::joined);
    host.hostRoom("Host");
    QVERIFY(hostJoined.wait(5000));
    QVERIFY(host.isHost());

    QSignalSpy riderWorkout(&rider, &GroupSession::workoutReceived);
    host.shareWorkout(SharedWorkout{"Test", "<Workout/>"});
    rider.joinRoom(host.roomCode(), "Rider");
    QVERIFY(riderWorkout.wait(5000));
    QCOMPARE(riderWorkout.first().first().value<SharedWorkout>().name, QStringLiteral("Test"));

    QSignalSpy hostStart(&host, &GroupSession::startScheduled);
    QSignalSpy riderStart(&rider, &GroupSession::startScheduled);
    host.startIn(3000);
    QVERIFY(riderStart.wait(5000));
    if (hostStart.isEmpty()) QVERIFY(hostStart.wait(5000));
    const qint64 hostLocalStart = hostStart.first().first().toLongLong();
    const qint64 riderLocalStart = riderStart.first().first().toLongLong();
    QVERIFY2(qAbs(hostLocalStart - riderLocalStart) < 100, "same machine, so both starts must agree");

    QSignalSpy riderTelemetry(&rider, &GroupSession::telemetryReceived);
    RiderTelemetry telemetry;
    telemetry.powerWatts = 250;
    host.sendTelemetry(telemetry);
    QVERIFY(riderTelemetry.wait(5000));
    QCOMPARE(riderTelemetry.first().first().value<RiderTelemetry>().powerWatts, std::optional<int>(250));
    QCOMPARE(riderTelemetry.first().first().value<RiderTelemetry>().riderId, host.riderId());

    GroupSession stranger(QUrl(QString::fromUtf8(relay)));
    QSignalSpy strangerError(&stranger, &GroupSession::relayError);
    stranger.joinRoom("ZZZZ", "Nobody");
    QVERIFY(strangerError.wait(5000));
    QCOMPARE(strangerError.first().first().toString(), QStringLiteral("room_not_found"));

    rider.leave();
    host.leave();
}

void TstGroup::liveHostReadyAfterDelaySurvivesJoins() {
    const QByteArray relay = qgetenv("GROUP_RELAY_URL");
    if (relay.isEmpty()) QSKIP("GROUP_RELAY_URL not set");
    const QUrl relayUrl(QString::fromUtf8(relay));

    GroupSession host(relayUrl);
    QSignalSpy hostJoined(&host, &GroupSession::joined);
    host.hostRoom("Host");
    QVERIFY(hostJoined.wait(5000));
    host.shareWorkout(SharedWorkout{"Test", "<Workout/>"});
    QTest::qWait(3000);                       // rider picks a connection method
    host.setReady(true, SharedSensors{true, true, true});
    QTest::qWait(1000);

    QList<GroupSession *> riders;
    for (int index = 0; index < 5; ++index) {
        auto *rider = new GroupSession(relayUrl, this);
        rider->joinRoom(host.roomCode(), QStringLiteral("R%1").arg(index));
        riders.append(rider);
    }
    QTRY_COMPARE_WITH_TIMEOUT(host.roster().size(), 6, 10000);
    for (const RosterEntry &entry : host.roster())
        if (entry.riderId == host.riderId()) QVERIFY2(entry.isReady, "host lost its ready flag");
    for (GroupSession *rider : riders) { rider->leave(); rider->deleteLater(); }
    host.leave();
}

void TstGroup::coordinatorPastStartRidesAtOnceAndSendsTelemetry()
{
    GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:9")));
    GroupRideCoordinator::RideSnapshot ride;
    ride.elapsedSeconds = 12.5;
    ride.intervalIndex = 3;
    ride.targetPowerWatts = 220;
    ride.ftpWatts = 200;
    GroupRideCoordinator coordinator(&session, [&ride]() { return ride; });
    QSignalSpy scheduled(&coordinator, &GroupRideCoordinator::startScheduled);
    QSignalSpy started(&coordinator, &GroupRideCoordinator::rideStarted);
    QSignalSpy sent(&coordinator, &GroupRideCoordinator::telemetrySent);
    connect(&coordinator, &GroupRideCoordinator::rideStarted, this, [&ride]() { ride.started = true; });
    coordinator.begin();
    QVERIFY(coordinator.awaitingStart());

    coordinator.recordPower(250);
    coordinator.recordHeartRate(150);
    const qint64 alreadyStarted = QDateTime::currentMSecsSinceEpoch() - 2000;
    emit session.startScheduled(alreadyStarted);

    QCOMPARE(scheduled.count(), 1);
    QCOMPARE(scheduled.first().first().toLongLong(), alreadyStarted);
    QCOMPARE(started.count(), 1);
    QVERIFY(!coordinator.awaitingStart());
    QCOMPARE(sent.count(), 1);
    const auto telemetry = sent.first().first().value<RiderTelemetry>();
    QCOMPARE(telemetry.elapsedWorkoutSeconds, 12.5);
    QCOMPARE(telemetry.intervalIndex, 3);
    QCOMPARE(telemetry.powerWatts, std::optional<int>(250));
    QCOMPARE(telemetry.heartRateBpm, std::optional<int>(150));
    QVERIFY(!telemetry.cadenceRpm);
    QCOMPARE(telemetry.targetPowerWatts, std::optional<int>(220));
    QCOMPARE(telemetry.percentFtp, std::optional<int>(125));
    QCOMPARE(telemetry.status, RiderStatus::Riding);
}

void TstGroup::coordinatorFutureStartCountsDownThenRides()
{
    GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:9")));
    GroupRideCoordinator::RideSnapshot ride;
    GroupRideCoordinator coordinator(&session, [&ride]() { return ride; });
    QSignalSpy started(&coordinator, &GroupRideCoordinator::rideStarted);
    QSignalSpy status(&coordinator, &GroupRideCoordinator::statusChanged);
    coordinator.begin();

    const qint64 startAt = QDateTime::currentMSecsSinceEpoch() + 600;
    emit session.startScheduled(startAt);
    QCOMPARE(coordinator.scheduledStartLocalMs(), startAt);
    QCOMPARE(started.count(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(status.count() >= 2, 2000);   // countdown ticks
    QTRY_COMPARE_WITH_TIMEOUT(started.count(), 1, 3000);
    QVERIFY(QDateTime::currentMSecsSinceEpoch() >= startAt - 20);
}

void TstGroup::coordinatorOmitsMissingSensorsAndStopsWhenDone()
{
    GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:9")));
    GroupRideCoordinator::RideSnapshot ride;
    ride.started = true;
    ride.over = true;
    ride.ftpWatts = 200;
    GroupRideCoordinator coordinator(&session, [&ride]() { return ride; });
    QSignalSpy sent(&coordinator, &GroupRideCoordinator::telemetrySent);
    coordinator.begin();
    emit session.startScheduled(QDateTime::currentMSecsSinceEpoch() - 1);

    QCOMPARE(sent.count(), 1);
    const auto telemetry = sent.first().first().value<RiderTelemetry>();
    QVERIFY(!telemetry.powerWatts);
    QVERIFY(!telemetry.percentFtp);
    QVERIFY(!telemetry.targetPowerWatts);
    QCOMPARE(telemetry.status, RiderStatus::Done);
    // Done: the 1 s telemetry timer is stopped, so nothing more is sent.
    QTest::qWait(GroupProtocol::kTelemetryIntervalMs + 300);
    QCOMPARE(sent.count(), 1);
}

void TstGroup::coordinatorIgnoresStartAfterRideBegan()
{
    GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:9")));
    GroupRideCoordinator coordinator(&session, []() { return GroupRideCoordinator::RideSnapshot{}; });
    QSignalSpy started(&coordinator, &GroupRideCoordinator::rideStarted);
    coordinator.begin();
    emit session.startScheduled(QDateTime::currentMSecsSinceEpoch() - 1);
    emit session.startScheduled(QDateTime::currentMSecsSinceEpoch() - 1);
    QCOMPARE(started.count(), 1);
}

void TstGroup::joiningLateWaitsForEveryonesPlace()
{
    GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:9")));
    GroupRideCoordinator coordinator(&session, []() { return GroupRideCoordinator::RideSnapshot{}; });
    coordinator.setLateJoinBesideOthers(true);
    QSignalSpy started(&coordinator, &GroupRideCoordinator::rideStarted);
    coordinator.begin();
    emit session.startScheduled(QDateTime::currentMSecsSinceEpoch() - 600000);
    QVERIFY(coordinator.joiningLate() && coordinator.awaitingStart());
    QVERIFY(std::abs(coordinator.secondsSinceRoomStart() - 600.0) < 1.0);
    coordinator.joinNow();   // the others' places are still on their way
    QCOMPARE(started.count(), 0);
    QTest::qWait(GroupRideCoordinator::kHearRoomMs + 100);
    coordinator.joinNow();   // no clock yet to date them by
    QCOMPARE(started.count(), 0);
    QTest::qWait(GroupRideCoordinator::kClockAtMostMs - GroupRideCoordinator::kHearRoomMs);
    QCOMPARE(started.count(), 0);   // your course may still be loading
    coordinator.joinNow();
    QCOMPARE(started.count(), 1);
    QVERIFY(coordinator.cameLate() && !coordinator.joiningLate());

    // A few seconds after the start is not late: from the line, just behind.
    GroupRideCoordinator justAfter(&session, []() { return GroupRideCoordinator::RideSnapshot{}; });
    justAfter.setLateJoinBesideOthers(true);
    QSignalSpy startedAtOnce(&justAfter, &GroupRideCoordinator::rideStarted);
    justAfter.begin();
    emit session.startScheduled(QDateTime::currentMSecsSinceEpoch() - 3000);
    QCOMPARE(startedAtOnce.count(), 1);
    QVERIFY(!justAfter.cameLate());

    RiderTelemetry late;
    late.joinedLate = true;
    QVERIFY(decode(encodeTelemetry(late)).telemetry.joinedLate);
    QVERIFY(!decode(encodeTelemetry({})).telemetry.joinedLate);
}

void TstGroup::courseAndKeepTogetherAreShared()
{
    const IncomingMessage shared = decode(encodeWorkout({QStringLiteral("Tempo"), "<Workout/>", QStringLiteral("longchamp"), false}));
    QCOMPARE(shared.workout.courseId, QStringLiteral("longchamp"));
    QVERIFY(!shared.workout.keepTogether);
    // From an app before courses: no course, and nothing assumed about it.
    const IncomingMessage old = decode(R"({"type":"workout","name":"Tempo","xml":"<Workout/>","course":null})");
    QVERIFY(old.workout.courseId.isEmpty());
    QVERIFY(old.workout.keepTogether);
}

void TstGroup::aFreeRideIsACourseWithoutAWorkout()
{
    const IncomingMessage shared = decode(encodeWorkout({QStringLiteral("Longchamp"), {}, QStringLiteral("longchamp"), false}));
    QVERIFY(shared.workout.isFreeRide());
    QVERIFY(!shared.workout.keepTogether);
    QVERIFY(!(SharedWorkout{QStringLiteral("Tempo"), "<Workout/>", QStringLiteral("longchamp"), false}.isFreeRide()));
    QVERIFY(!SharedWorkout{}.isFreeRide());
}

// Over the line of a free ride you ride on: your friends still see where, and the time stays the one you finished in.
void TstGroup::coordinatorKeepsSendingPastTheFinish()
{
    GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:9")));
    GroupRideCoordinator::RideSnapshot ride;
    ride.started = ride.over = true;
    ride.elapsedSeconds = 1300.0;
    ride.finishedInSec = 1234.5;
    ride.distanceM = 14300.0;
    GroupRideCoordinator coordinator(&session, [&ride]() { return ride; });
    QSignalSpy sent(&coordinator, &GroupRideCoordinator::telemetrySent);
    coordinator.begin();
    emit session.startScheduled(QDateTime::currentMSecsSinceEpoch() - 1);
    QTRY_VERIFY_WITH_TIMEOUT(sent.count() >= 2, 3000);
    const auto telemetry = sent.last().first().value<RiderTelemetry>();
    QCOMPARE(telemetry.status, RiderStatus::Done);
    QCOMPARE(telemetry.elapsedWorkoutSeconds, 1234.5);
    QCOMPARE(telemetry.distanceM, std::optional<double>(14300.0));
}

void TstGroup::finishTimesCountFromTheRoomsStart()
{
    QCOMPARE(GroupRideCoordinator::startLagSec(524.3, 523.5), 524.3 - 523.5);
    QCOMPARE(GroupRideCoordinator::startLagSec(0.0, 523.5), 0.0);     // joined late: your own time
    QCOMPARE(GroupRideCoordinator::startLagSec(40.0, 2489.0), 0.0);   // fast forward
}

// The course is loading when the first clock probe comes back: one slow sample would put everyone else metres off.
void TstGroup::joiningLateStillSetsTheClockRight()
{
    constexpr qint64 kServerAheadMs = 5000;
    constexpr int kSlowMs = 900;
    const auto serverMs = [] { return QDateTime::currentMSecsSinceEpoch() + kServerAheadMs; };
    QWebSocketServer server(QStringLiteral("relay"), QWebSocketServer::NonSecureMode);
    QVERIFY(server.listen(QHostAddress::LocalHost));
    int probes = 0;
    connect(&server, &QWebSocketServer::newConnection, this, [&] {
        QWebSocket *socket = server.nextPendingConnection();
        socket->setParent(&server);   // ours to delete otherwise
        const auto reply = [socket](const QJsonObject &message) {
            socket->sendTextMessage(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        connect(socket, &QWebSocket::textMessageReceived, socket, [&probes, reply, serverMs, socket](const QString &text) {
            const QJsonObject ping = parse(text.toUtf8());
            if (ping.value(QStringLiteral("type")) != QLatin1String("ping"))
                return;
            const QJsonObject pong{{QStringLiteral("type"), QStringLiteral("pong")}, {QStringLiteral("t0"), ping.value(QStringLiteral("t0"))},
                                   {QStringLiteral("serverMs"), static_cast<double>(serverMs())}};
            QTimer::singleShot(++probes <= 6 ? kSlowMs : 0, socket, [reply, pong] { reply(pong); });
        });
        reply({{QStringLiteral("type"), QStringLiteral("welcome")}, {QStringLiteral("code"), QStringLiteral("ABCD")},
               {QStringLiteral("you"), QStringLiteral("r2")}, {QStringLiteral("token"), QStringLiteral("t")},
               {QStringLiteral("serverMs"), static_cast<double>(serverMs())},
               {QStringLiteral("startAt"), static_cast<double>(serverMs() - 600000)}});
    });
    GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(server.serverPort())));
    session.joinRoom(QStringLiteral("ABCD"), QStringLiteral("Late"));
    QTRY_VERIFY_WITH_TIMEOUT(probes >= 7, 10000);
    QTRY_VERIFY2_WITH_TIMEOUT(std::abs(session.serverOffsetMs() - kServerAheadMs) < 60,
                              qPrintable(QStringLiteral("off by %1 ms").arg(session.serverOffsetMs() - kServerAheadMs)), 3000);
    QTest::qWait(1500);
    const int settled = probes;
    QTest::qWait(1500);
    QVERIFY(session.clockSettled());
    QCOMPARE(probes, settled);   // and then no more, the relay's messages are counted
}

void TstGroup::aPausedRiderIsNotLost()
{
    GroupRidersModel model;
    RosterEntry entry;
    entry.riderId = QStringLiteral("r2");
    entry.isReady = true;
    model.setRoster({entry}, QStringLiteral("r1"));
    RiderTelemetry telemetry;
    telemetry.riderId = entry.riderId;
    telemetry.powerWatts = 212;
    telemetry.targetPowerWatts = 220;
    telemetry.wattsPerKg = 2.94;
    model.updateTelemetry(telemetry, 1000);
    QCOMPARE(model.powerText(model.rowAt(0), 1000), QStringLiteral("2.9 W/kg"));
    // They send only every kPausedTelemetryIntervalMs then.
    const qint64 laterMs = 1000 + kPausedTelemetryIntervalMs + 2000;
    QCOMPARE(model.stateOf(model.rowAt(0), laterMs), GroupRidersModel::RowState::Stale);
    telemetry.status = RiderStatus::Paused;
    model.updateTelemetry(telemetry, 1000);
    QCOMPARE(model.stateOf(model.rowAt(0), laterMs), GroupRidersModel::RowState::Paused);
    QVERIFY(model.powerText(model.rowAt(0), laterMs).isEmpty());
}

QTEST_MAIN(TstGroup)
#include "tst_group.moc"
