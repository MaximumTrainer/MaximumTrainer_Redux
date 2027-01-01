#include "app_version.h"
#include "setting_keys.h"
#include "usage_stats.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

/// Answers every request with a status, and keeps the events it was sent.
class CountServer : public QTcpServer
{
public:
    int status = 200;
    QByteArrayList bodies;
    QByteArray lastHead;

    CountServer()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket *socket = nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                m_received[socket] += socket->readAll();
                const QByteArray &request = m_received[socket];
                const qsizetype split = request.indexOf("\r\n\r\n");
                static const QRegularExpression length(QStringLiteral("content-length: (\\d+)"), QRegularExpression::CaseInsensitiveOption);
                if (split < 0 || request.size() - split - 4 < length.match(QString::fromLatin1(request)).captured(1).toInt())
                    return;
                lastHead = request.left(split).toLower();
                bodies.append(request.mid(split + 4));
                m_received.remove(socket);
                socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
                socket->disconnectFromHost();
            });
        });
    }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1/count").arg(serverPort())); }
    QStringList names(qsizetype at) const
    {
        QStringList names;
        for (const QJsonValue &event : QJsonDocument::fromJson(bodies.at(at)).object().value(QStringLiteral("events")).toArray())
            names.append(event.toArray().at(1).toString());
        return names;
    }

private:
    QHash<QTcpSocket *, QByteArray> m_received;
};

class TstUsageStats : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("MaximumTrainerTests"));
        QCoreApplication::setApplicationName(QStringLiteral("usage_stats"));
    }

    void init()
    {
        UsageStats::stop();
        QSettings().clear();
    }

    void cleanupTestCase() { QSettings().clear(); }

    void nothingIsCountedBeforeStart()
    {
        UsageStats::note(UsageStats::Each::WorkoutGraph);
        QVERIFY(AppSettings::read(SettingKeys::Usage::Queue).isEmpty());
    }

    void aDevelopersBuildSendsNowhere()
    {
#ifdef APP_RELEASE_BUILD
        QSKIP("a release build");
#endif
        QVERIFY(UsageStats::countUrl().isEmpty());
    }

    void onlyTheSystemAndEventsAreSent()
    {
        CountServer server;
        QNetworkAccessManager network;
        UsageStats::start(&network, server.url());
        QTRY_COMPARE_WITH_TIMEOUT(server.bodies.size(), 1, 6000);
        QCOMPARE(server.names(0), QStringList{QStringLiteral("app_open")});
        QVERIFY(server.lastHead.contains("x-mt-client: desktop"));
        QTRY_VERIFY(AppSettings::read(SettingKeys::Usage::Queue).isEmpty());
        // Only the system and the events: nothing that tells who.
        QCOMPARE(QJsonDocument::fromJson(server.bodies.at(0)).object().keys(), (QStringList{QStringLiteral("events"), QStringLiteral("os")}));
    }

    void aDailyEventCountsOnceADay()
    {
        QNetworkAccessManager network;
        UsageStats::start(&network, QUrl(QStringLiteral("http://127.0.0.1:1/")), UsageStats::Daily::Offline);
        UsageStats::noteDaily(UsageStats::Daily::PageCourses);
        UsageStats::noteDaily(UsageStats::Daily::PageCourses);
        UsageStats::note(UsageStats::Each::WorkoutGraph);
        UsageStats::note(UsageStats::Each::WorkoutGraph);
        const QStringList queued = AppSettings::read(SettingKeys::Usage::Queue);
        QCOMPARE(queued.filter(QStringLiteral("page_courses")).size(), 1);
        QCOMPARE(queued.filter(QStringLiteral("app_open")).size(), 1);
        QCOMPARE(queued.filter(QStringLiteral("open_offline")).size(), 1);
        QCOMPARE(queued.filter(QStringLiteral("workout_graph")).size(), 2);
        // Yesterday's list does not hold back today's.
        AppSettings::write(SettingKeys::Usage::NotedToday, {QStringLiteral("2020-01-01"), QStringLiteral("page_courses")});
        UsageStats::noteDaily(UsageStats::Daily::PageCourses);
        QCOMPARE(AppSettings::read(SettingKeys::Usage::Queue).filter(QStringLiteral("page_courses")).size(), 2);
        // Left open past midnight: a page opened today makes its rider one of today's people.
        QCOMPARE(AppSettings::read(SettingKeys::Usage::Queue).filter(QStringLiteral("app_open")).size(), 2);
        QCOMPARE(AppSettings::read(SettingKeys::Usage::Queue).filter(QStringLiteral("open_offline")).size(), 2);
    }

    void aFailedSendIsKept()
    {
        CountServer server;
        server.status = 500;
        QNetworkAccessManager network;
        UsageStats::start(&network, server.url());
        QTRY_COMPARE_WITH_TIMEOUT(server.bodies.size(), 1, 6000);
        QTest::qWait(200);
        QCOMPARE(AppSettings::read(SettingKeys::Usage::Queue).size(), 1);
    }

    void ridesAreCountedByKind()
    {
        UsageStats::Ride ride;
        ride.completed = true;
        QCOMPARE(UsageStats::rideEvents(ride), QStringList{QStringLiteral("workout_graph")});
        ride.workoutOnCourse = true;
        ride.gears = true;
        QCOMPARE(UsageStats::rideEvents(ride), (QStringList{QStringLiteral("workout_course"), QStringLiteral("ride_gears")}));
        ride.completed = false;
        QCOMPARE(UsageStats::rideEvents(ride).constFirst(), QStringLiteral("ride_ended_early"));
        ride = {};
        ride.completed = true;
        ride.course = true;
        ride.rowing = true;
        QCOMPARE(UsageStats::rideEvents(ride), (QStringList{QStringLiteral("course_ride"), QStringLiteral("ride_rowing")}));
        ride.camera = ride.courseSound = true;
        QCOMPARE(UsageStats::rideEvents(ride), (QStringList{QStringLiteral("course_ride"), QStringLiteral("ride_rowing"), QStringLiteral("ride_camera"), QStringLiteral("ride_course_sound")}));
        ride.camera = ride.courseSound = false;
        ride.timeTrial = true;
        QCOMPARE(UsageStats::rideEvents(ride).constLast(), QStringLiteral("ride_time_trial"));
        ride.paceRider = true;
        QCOMPARE(UsageStats::rideEvents(ride).constLast(), QStringLiteral("ride_pace_rider"));
        ride = {};
        ride.completed = ride.workoutOnCourse = ride.group = ride.groupLost = true;
        QCOMPARE(UsageStats::rideEvents(ride), (QStringList{QStringLiteral("workout_course"), QStringLiteral("ride_group"), QStringLiteral("group_lost")}));
        ride = {};
        ride.simulated = true;
        QCOMPARE(UsageStats::rideEvents(ride), QStringList{QStringLiteral("ride_simulated")});
    }

    // An event the worker does not know is dropped there without a word.
    void theWorkerKnowsEveryEvent()
    {
        QFile header(QStringLiteral(MT_USAGE_HEADER));
        QFile worker(QStringLiteral(MT_USAGE_WORKER));
        QVERIFY(header.open(QIODevice::ReadOnly) && worker.open(QIODevice::ReadOnly));
        const QString known = QString::fromUtf8(worker.readAll());
        static const QRegularExpression event(QStringLiteral("= \"([a-z0-9_]+)\";"));
        int events = 0;
        for (auto match = event.globalMatch(QString::fromUtf8(header.readAll())); match.hasNext(); ++events) {
            const QString name = match.next().captured(1);
            QVERIFY2(known.contains(QLatin1Char('\'') + name + QLatin1Char('\'')), qPrintable(name));
        }
        QCOMPARE(events, 49);
    }
};

QTEST_GUILESS_MAIN(TstUsageStats)
#include "tst_usage_stats.moc"
