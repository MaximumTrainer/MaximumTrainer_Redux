/*
 * tst_intervals_icu_integration.cpp
 *
 * Live integration tests for IntervalsIcuApi.
 *
 * These tests make REAL HTTP requests to https://intervals.icu/api/v1 using
 * a dedicated test account.  Credentials are read from environment variables:
 *
 *   INTERVALS_ICU_API_KEY    – personal API key (Settings → API on intervals.icu)
 *   INTERVALS_ICU_ATHLETE_ID – athlete ID, e.g. i12345
 *
 * Every test calls QSKIP when credentials are absent, so the suite degrades
 * gracefully in local development and fork PRs that cannot access GitHub Secrets.
 *
 * A real QNetworkAccessManager is registered as the "NetworkManagerWS" application
 * property — the same pattern used by IntervalsIcuApi in production.
 *
 * Test groups
 * ──────────────────────────────────────────────────────────────────────────────
 * testGetAthlete    – GET /athlete/{id} → 200 OK, JSON "id" matches athleteId
 * testGetEvents     – GET /athlete/{id}/events?... → 200 OK, JSON array
 * testEventsCarryWorkoutZwo – a WORKOUT event listed with ext=zwo comes with its .zwo
 * testGetWorkouts   – GET /athlete/{id}/workouts → 200 OK, JSON array
 * testBadApiKey     – GET /athlete/{id} with wrong key → HTTP 4xx (401 or 403)
 */

#include "tst_intervals_icu_integration.h"

#include <QCoreApplication>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDate>
#include <QEventLoop>
#include <QTimer>
#include <QScopeGuard>

#include "intervals_icu_api.h"
#include "../integration/live_service.h"

static constexpr int TIMEOUT_MS = 30'000;  // 30 s per request

// ─────────────────────────────────────────────────────────────────────────────
// Helper: spin the event loop until the reply finishes or the timeout fires.
// ─────────────────────────────────────────────────────────────────────────────
static bool waitForReply(QNetworkReply *reply)
{
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(TIMEOUT_MS, &loop, &QEventLoop::quit);
    loop.exec();
    return reply->isFinished();
}

// ─────────────────────────────────────────────────────────────────────────────
// Test slot implementations
// ─────────────────────────────────────────────────────────────────────────────

void TstIntervalsIcuIntegration::initTestCase()
{
    m_apiKey    = qEnvironmentVariable("INTERVALS_ICU_API_KEY");
    m_athleteId = qEnvironmentVariable("INTERVALS_ICU_ATHLETE_ID");

    if (m_apiKey.isEmpty() || m_athleteId.isEmpty()) {
        QSKIP("Set INTERVALS_ICU_API_KEY and INTERVALS_ICU_ATHLETE_ID to run "
              "live Intervals.icu integration tests.");
    }

    m_manager = new QNetworkAccessManager(this);
    qApp->setProperty("NetworkManagerWS",
                      QVariant::fromValue<QNetworkAccessManager*>(m_manager));
}

void TstIntervalsIcuIntegration::cleanupTestCase()
{
    qApp->setProperty("NetworkManagerWS", QVariant());
}

void TstIntervalsIcuIntegration::testGetAthlete()
{
    QNetworkReply *reply = IntervalsIcuApi::getAthlete(m_athleteId, m_apiKey);
    QVERIFY2(reply, "getAthlete returned nullptr — NetworkManagerWS not registered");

    QVERIFY2(waitForReply(reply), "getAthlete timed out after 30 s");
    MT_SKIP_IF_SERVICE_DOWN(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
    QCOMPARE(reply->error(), QNetworkReply::NoError);

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QCOMPARE(status, 200);

    const QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
    QVERIFY2(!obj.isEmpty(), "getAthlete: response body is not a JSON object");
    QCOMPARE(obj.value(QStringLiteral("id")).toString(), m_athleteId);

    reply->deleteLater();
}

void TstIntervalsIcuIntegration::testGetEvents()
{
    const QDate today = QDate::currentDate();
    QNetworkReply *reply = IntervalsIcuApi::getEvents(
        m_athleteId, m_apiKey,
        today.addDays(-7),
        today.addDays(7));
    QVERIFY2(reply, "getEvents returned nullptr — NetworkManagerWS not registered");

    QVERIFY2(waitForReply(reply), "getEvents timed out after 30 s");
    MT_SKIP_IF_SERVICE_DOWN(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
    QCOMPARE(reply->error(), QNetworkReply::NoError);

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QCOMPARE(status, 200);

    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    QVERIFY2(doc.isArray(), "getEvents: response body is not a JSON array");

    reply->deleteLater();
}

void TstIntervalsIcuIntegration::testEventsCarryWorkoutZwo()
{
    // The calendar draws each planned workout from the .zwo the list attaches.
    const QDate day = QDate::currentDate().addDays(20);
    QJsonObject event;
    event[QStringLiteral("category")] = QStringLiteral("WORKOUT");
    event[QStringLiteral("type")] = QStringLiteral("Ride");
    event[QStringLiteral("name")] = QStringLiteral("MT calendar graph check");
    event[QStringLiteral("start_date_local")] = day.toString(Qt::ISODate) + QStringLiteral("T00:00:00");
    event[QStringLiteral("description")] = QStringLiteral("- 10m 60%\n- 5m 100%\n- 5m 50%");
    QNetworkReply *created = IntervalsIcuApi::createEvent(m_athleteId, m_apiKey, QJsonDocument(event).toJson());
    QVERIFY(created);
    QVERIFY(waitForReply(created));
    MT_SKIP_IF_SERVICE_DOWN(created->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
    QCOMPARE(created->error(), QNetworkReply::NoError);
    const QString eventId = QString::number(QJsonDocument::fromJson(created->readAll()).object()
                                                .value(QStringLiteral("id")).toVariant().toLongLong());
    created->deleteLater();
    QVERIFY(eventId != QStringLiteral("0"));
    const auto removeEvent = qScopeGuard([&] {
        QNetworkReply *removed = IntervalsIcuApi::deleteEvent(m_athleteId, eventId, m_apiKey);
        if (removed) {
            waitForReply(removed);
            removed->deleteLater();
        }
    });

    QNetworkReply *listed = IntervalsIcuApi::getEvents(m_athleteId, m_apiKey, day, day, QStringLiteral("zwo"));
    QVERIFY(listed);
    QVERIFY(waitForReply(listed));
    MT_SKIP_IF_SERVICE_DOWN(listed->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
    QCOMPARE(listed->error(), QNetworkReply::NoError);
    QByteArray zwo;
    const QJsonArray events = QJsonDocument::fromJson(listed->readAll()).array();
    listed->deleteLater();
    for (const QJsonValue &value : events)
        if (QString::number(value.toObject().value(QStringLiteral("id")).toVariant().toLongLong()) == eventId)
            zwo = QByteArray::fromBase64(value.toObject().value(QStringLiteral("workout_file_base64")).toString().toLatin1());
    QVERIFY2(zwo.contains("<workout_file"), zwo.left(200).constData());
    QVERIFY2(zwo.count("Duration=") >= 3, zwo.constData());
}

void TstIntervalsIcuIntegration::testGetWorkouts()
{
    QNetworkReply *reply = IntervalsIcuApi::getWorkouts(m_athleteId, m_apiKey);
    QVERIFY2(reply, "getWorkouts returned nullptr — NetworkManagerWS not registered");

    QVERIFY2(waitForReply(reply), "getWorkouts timed out after 30 s");
    MT_SKIP_IF_SERVICE_DOWN(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
    QCOMPARE(reply->error(), QNetworkReply::NoError);

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QCOMPARE(status, 200);

    const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    QVERIFY2(doc.isArray(), "getWorkouts: response body is not a JSON array");

    reply->deleteLater();
}

void TstIntervalsIcuIntegration::testBadApiKey()
{
    QNetworkReply *reply = IntervalsIcuApi::getAthlete(
        m_athleteId, QStringLiteral("invalid-key-xyz"));
    QVERIFY2(reply, "getAthlete(bad key) returned nullptr — NetworkManagerWS not registered");

    QVERIFY2(waitForReply(reply), "getAthlete(bad key) timed out after 30 s");
    MT_SKIP_IF_SERVICE_DOWN(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());

    // intervals.icu returns 401 or 403 depending on endpoint/version for bad credentials.
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QVERIFY2(status == 401 || status == 403,
             qPrintable(QStringLiteral("Expected 401 or 403, got %1").arg(status)));

    reply->deleteLater();
}

QTEST_MAIN(TstIntervalsIcuIntegration)
