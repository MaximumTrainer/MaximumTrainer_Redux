#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QtTest/QtTest>

#include "concept2_client.h"
#include "concept2_mock_network.h"
#include "concept2_result.h"
#include "concept2_uploader.h"
#include "fitactivitycreator.h"
#include "setting_keys.h"

namespace {
constexpr qint64 kNow = 1'800'000'000;

WorkoutHistorySummary steadySummary()
{
    WorkoutHistorySummary summary;
    summary.valid = true;
    summary.rowing = true;
    summary.workoutName = QStringLiteral("Steady 30");
    summary.startTime = QDateTime(QDate(2026, 12, 1), QTime(18, 0, 0), QTimeZone("Europe/London"));
    summary.durationSec = 1800;
    summary.totalDistanceKm = 6.5004;
    summary.avgCadence = 22;
    summary.totalStrokes = 660;
    summary.avgHrBpm = 140;
    summary.calories = 420;
    return summary;
}

WorkoutHistoryDetail recordsWithHr()
{
    WorkoutHistoryDetail detail;
    detail.valid = true;
    for (int second = 1; second <= 4; ++second) {
        ActivityRecordPoint point;
        point.elapsedSec = second;
        point.distanceKm = second * 0.004; // 4 m/s -> 2:05.0 /500 m
        point.cadence = 24;
        point.heartRate = 130 + second;
        detail.records.append(point);
    }
    return detail;
}

Concept2ResultExtras londonExtras()
{
    Concept2ResultExtras extras;
    extras.timeZone = QTimeZone("Europe/London");
    extras.clientVersion = QStringLiteral("1.2.3");
    return extras;
}

QString writeActivityFile(bool rowing, const QString &name)
{
    FitActivityCreator fit;
    fit.initialize_FIT_File(QStringLiteral("test"), name,
                            QDateTime(QDate(2026, 12, 1), QTime(18, 0, 0), QTimeZone::utc()), rowing);
    constexpr int kSeconds = 120;
    for (int second = 1; second <= kSeconds; ++second)
        fit.writeRecord(second, 140, 24, 14.4, 200, -1, -1, -1);
    fit.writeLapMesg(0, 60, 0, 14.4, 24, 200, 140, 14.4, 26, 220, 150, 20);
    fit.writeLapMesg(60, kSeconds, 0, 14.4, 24, 200, 140, 14.4, 26, 220, 150, 20);
    fit.writeEndFile(kSeconds, 14.4, 24, 200, 140, 14.4, 26, 220, 150, 40, 200, 0.8, 5, 2);
    fit.close_FIT_File();
    return fit.getFilename();
}
} // namespace

class TestConcept2Upload : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void result_steadyPiece();
    void result_intervalWorkout();
    void result_withoutHeartRate();
    void result_withPm5Details();
    void result_strokeData();

    void upload_createsResultAndRemembersId();
    void upload_duplicateIsNotSentAgain();
    void upload_logbookDuplicateIsRemembered();
    void upload_validationErrorIsReadable();
    void upload_revokedLinkAsksToReconnect();
    void upload_cyclingIsNeverSent();

private:
    Concept2Client *linkedClient(Concept2MockNetwork &network);
    QStringList m_files;
};

void TestConcept2Upload::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QStringLiteral("MaximumTrainerTests"));
    QCoreApplication::setApplicationName(QStringLiteral("concept2_upload_tests"));
}

void TestConcept2Upload::init()
{
    AppSettings::remove(SettingKeys::Concept2::UploadedResults);
    for (const QString &file : std::as_const(m_files))
        QFile::remove(file);
    m_files.clear();
}

Concept2Client *TestConcept2Upload::linkedClient(Concept2MockNetwork &network)
{
    auto *client = new Concept2Client(&network, &network);
    client->nowSecs = []() { return kNow; };
    client->setTokens({QStringLiteral("access-1"), QStringLiteral("refresh-1"), kNow + 3600});
    return client;
}

void TestConcept2Upload::result_steadyPiece()
{
    const QJsonObject result = Concept2Result::build(steadySummary(), WorkoutHistoryDetail(), londonExtras());
    QCOMPARE(result.value("type").toString(), QStringLiteral("rower"));
    QCOMPARE(result.value("date").toString(), QStringLiteral("2026-12-01 18:30:00"));
    QCOMPARE(result.value("timezone").toString(), QStringLiteral("Europe/London"));
    QCOMPARE(result.value("distance").toInt(), 6500);
    QCOMPARE(result.value("time").toInt(), 18000);
    QCOMPARE(result.value("weight_class").toString(), QStringLiteral("H"));
    QCOMPARE(result.value("workout_type").toString(), QStringLiteral("JustRow"));
    QCOMPARE(result.value("stroke_rate").toInt(), 22);
    QCOMPARE(result.value("stroke_count").toInt(), 660);
    QCOMPARE(result.value("calories_total").toInt(), 420);
    QCOMPARE(result.value("heart_rate").toObject().value("average").toInt(), 140);
    QCOMPARE(result.value("comments").toString(), QStringLiteral("Steady 30"));
    QVERIFY(!result.contains("workout"));
    QVERIFY(!result.contains("drag_factor"));
    QCOMPARE(result.value("metadata").toObject().value("client_version").toString(), QStringLiteral("1.2.3"));
}

void TestConcept2Upload::result_intervalWorkout()
{
    WorkoutHistoryDetail detail;
    detail.laps = {{300, 0, 0, 0, 150, 160, 28, 1.25}, {120, 0, 0, 0, 120, 130, 18, 0.4}};
    const QJsonObject result = Concept2Result::build(steadySummary(), detail, londonExtras());
    QCOMPARE(result.value("workout_type").toString(), QStringLiteral("VariableInterval"));
    QCOMPARE(result.value("rest_time").toInt(), 0);
    const QJsonArray intervals = result.value("workout").toObject().value("intervals").toArray();
    QCOMPARE(intervals.size(), 2);
    const QJsonObject first = intervals.at(0).toObject();
    QCOMPARE(first.value("type").toString(), QStringLiteral("time"));
    QCOMPARE(first.value("time").toInt(), 3000);
    QCOMPARE(first.value("distance").toInt(), 1250);
    QCOMPARE(first.value("rest_time").toInt(), 0);
    QCOMPARE(first.value("stroke_rate").toInt(), 28);
    QCOMPARE(first.value("heart_rate").toObject().value("average").toInt(), 150);
    QCOMPARE(first.value("heart_rate").toObject().value("max").toInt(), 160);
}

void TestConcept2Upload::result_withoutHeartRate()
{
    WorkoutHistorySummary summary = steadySummary();
    summary.avgHrBpm = 0;
    const QJsonObject result = Concept2Result::build(summary, WorkoutHistoryDetail(), londonExtras());
    QVERIFY(!result.contains("heart_rate"));
    for (const QJsonValue sample : result.value("stroke_data").toArray())
        QVERIFY(!sample.toObject().contains("hr"));
}

void TestConcept2Upload::result_withPm5Details()
{
    Concept2ResultExtras extras = londonExtras();
    extras.dragFactor = 118;
    extras.pm5SerialNumber = QStringLiteral("430123456");
    extras.pm5FirmwareVersion = QStringLiteral("210");
    const QJsonObject result = Concept2Result::build(steadySummary(), WorkoutHistoryDetail(), extras);
    QCOMPARE(result.value("drag_factor").toInt(), 118);
    const QJsonObject metadata = result.value("metadata").toObject();
    QCOMPARE(metadata.value("serial_number").toString(), QStringLiteral("430123456"));
    QCOMPARE(metadata.value("firmware_version").toString(), QStringLiteral("210"));
}

void TestConcept2Upload::result_strokeData()
{
    const QJsonObject result = Concept2Result::build(steadySummary(), recordsWithHr(), londonExtras());
    const QJsonArray samples = result.value("stroke_data").toArray();
    QCOMPARE(samples.size(), 4);
    const QJsonObject second = samples.at(1).toObject();
    QCOMPARE(second.value("t").toInt(), 20);
    QCOMPARE(second.value("d").toInt(), 80);
    QCOMPARE(second.value("p").toInt(), 1250);
    QCOMPARE(second.value("spm").toInt(), 24);
    QCOMPARE(second.value("hr").toInt(), 132);
    const QJsonObject heartRate = result.value("heart_rate").toObject();
    QCOMPARE(heartRate.value("min").toInt(), 131);
    QCOMPARE(heartRate.value("max").toInt(), 134);
    QCOMPARE(heartRate.value("ending").toInt(), 134);
}

void TestConcept2Upload::upload_createsResultAndRemembersId()
{
    const QString file = writeActivityFile(true, QStringLiteral("row-upload"));
    m_files << file;
    Concept2MockNetwork network;
    network.respond(201, R"({"data":{"id":339,"type":"rower"}})");
    Concept2Uploader uploader(linkedClient(network));
    QSignalSpy finished(&uploader, &Concept2Uploader::finished);

    uploader.upload(file, londonExtras());
    QVERIFY(finished.wait());
    QCOMPARE(finished.first().at(0).value<Concept2Uploader::Outcome>(), Concept2Uploader::Outcome::Uploaded);
    QCOMPARE(finished.first().at(1).toLongLong(), qint64(339));
    QCOMPARE(Concept2Uploader::uploadedResultId(file), qint64(339));

    QCOMPARE(network.sent.size(), 1);
    const auto &request = network.sent.first();
    QCOMPARE(request.request.url(), QUrl(QStringLiteral("https://log.concept2.com/api/users/me/results")));
    QCOMPARE(request.request.rawHeader("Authorization"), QByteArray("Bearer access-1"));
    const QJsonObject posted = QJsonDocument::fromJson(request.body).object();
    QCOMPARE(posted.value("type").toString(), QStringLiteral("rower"));
    QCOMPARE(posted.value("time").toInt(), 1200);
    QVERIFY(posted.value("distance").toInt() > 400);
    QCOMPARE(posted.value("workout").toObject().value("intervals").toArray().size(), 2);
}

void TestConcept2Upload::upload_duplicateIsNotSentAgain()
{
    const QString file = writeActivityFile(true, QStringLiteral("row-twice"));
    m_files << file;
    Concept2MockNetwork network;
    network.respond(201, R"({"data":{"id":77}})");
    Concept2Uploader uploader(linkedClient(network));
    QSignalSpy finished(&uploader, &Concept2Uploader::finished);

    uploader.upload(file, londonExtras());
    QVERIFY(finished.wait());
    uploader.upload(file, londonExtras());
    QCOMPARE(finished.size(), 2);
    QCOMPARE(finished.at(1).at(0).value<Concept2Uploader::Outcome>(), Concept2Uploader::Outcome::AlreadyUploaded);
    QCOMPARE(network.sent.size(), 1);
}

void TestConcept2Upload::upload_logbookDuplicateIsRemembered()
{
    const QString file = writeActivityFile(true, QStringLiteral("row-409"));
    m_files << file;
    Concept2MockNetwork network;
    network.respond(409, R"({"message":"Duplicate result.","status_code":409})");
    Concept2Uploader uploader(linkedClient(network));
    QSignalSpy finished(&uploader, &Concept2Uploader::finished);

    uploader.upload(file, londonExtras());
    QVERIFY(finished.wait());
    QCOMPARE(finished.first().at(0).value<Concept2Uploader::Outcome>(), Concept2Uploader::Outcome::AlreadyUploaded);
    QVERIFY(Concept2Uploader::uploadedResultId(file) != 0);
}

void TestConcept2Upload::upload_validationErrorIsReadable()
{
    const QString file = writeActivityFile(true, QStringLiteral("row-422"));
    m_files << file;
    Concept2MockNetwork network;
    network.respond(422, R"({"message":"Could not create result.","status_code":422,"errors":{"distance":["The distance field is required."]}})");
    Concept2Uploader uploader(linkedClient(network));
    QSignalSpy finished(&uploader, &Concept2Uploader::finished);

    uploader.upload(file, londonExtras());
    QVERIFY(finished.wait());
    QCOMPARE(finished.first().at(0).value<Concept2Uploader::Outcome>(), Concept2Uploader::Outcome::Rejected);
    QVERIFY(finished.first().at(2).toString().contains(QStringLiteral("The distance field is required.")));
    QCOMPARE(Concept2Uploader::uploadedResultId(file), qint64(0));
}

void TestConcept2Upload::upload_revokedLinkAsksToReconnect()
{
    const QString file = writeActivityFile(true, QStringLiteral("row-401"));
    m_files << file;
    Concept2MockNetwork network;
    network.respond(401);
    network.respond(400, R"({"error":"invalid_request"})");
    Concept2Client *client = linkedClient(network);
    Concept2Uploader uploader(client);
    QSignalSpy finished(&uploader, &Concept2Uploader::finished);
    QSignalSpy reconnect(client, &Concept2Client::reconnectNeeded);

    uploader.upload(file, londonExtras());
    QVERIFY(finished.wait());
    QCOMPARE(finished.first().at(0).value<Concept2Uploader::Outcome>(), Concept2Uploader::Outcome::NotConnected);
    QCOMPARE(reconnect.count(), 1);
}

void TestConcept2Upload::upload_cyclingIsNeverSent()
{
    const QString file = writeActivityFile(false, QStringLiteral("ride"));
    m_files << file;
    Concept2MockNetwork network;
    Concept2Uploader uploader(linkedClient(network));
    QSignalSpy finished(&uploader, &Concept2Uploader::finished);

    uploader.upload(file, londonExtras());
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.first().at(0).value<Concept2Uploader::Outcome>(), Concept2Uploader::Outcome::NotRowing);
    QCOMPARE(network.sent.size(), 0);
}

QTEST_GUILESS_MAIN(TestConcept2Upload)
#include "tst_concept2_upload.moc"
