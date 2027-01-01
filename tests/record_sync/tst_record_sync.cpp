#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <memory>

#include "account_scope.h"
#include "courserecords.h"
#include "recordsync.h"

namespace {

const QDateTime kMarch(QDate(2026, 3, 1), QTime(8, 0));
const QDateTime kApril(QDate(2026, 4, 1), QTime(8, 0));
const QString kCourse = QStringLiteral("flanders");
const QString kClimb = QStringLiteral("Côte d'à côté@9000-11200");
const QString kRideKey = QStringLiteral("flanders/ride/2");
const QString kClimbKey = QStringLiteral("flanders/climb/") + kClimb;
constexpr int kWaitMs = 8000;

// The worker (workers/rider-data), for one rider.
class Worker : public QTcpServer
{
public:
    int status = 200;
    int requests = 0;
    int tracksGot = 0;
    QByteArray lastHead;
    QJsonObject records;

    Worker()
    {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket *socket = nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                m_received[socket] += socket->readAll();
                const QByteArray request = m_received.value(socket);
                const qsizetype split = request.indexOf("\r\n\r\n");
                static const QRegularExpression length(QStringLiteral("content-length: (\\d+)"), QRegularExpression::CaseInsensitiveOption);
                if (split < 0 || request.size() - split - 4 < length.match(QString::fromLatin1(request)).captured(1).toInt())
                    return;
                m_received.remove(socket);
                lastHead = request.left(split);
                ++requests;
                const QByteArray body = status == 200 ? answer(QJsonDocument::fromJson(request.mid(split + 4)).object()) : QByteArray();
                socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Length: " + QByteArray::number(body.size())
                              + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
    }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(serverPort())); }

private:
    static bool isBetter(const QJsonValue &a, const QJsonValue &b)
    {
        if (std::abs(a[QStringLiteral("roadM")].toDouble() - b[QStringLiteral("roadM")].toDouble()) > 5.0)
            return a[QStringLiteral("at")].toString() > b[QStringLiteral("at")].toString();
        return a[QStringLiteral("seconds")].toDouble() < b[QStringLiteral("seconds")].toDouble();
    }
    QByteArray answer(const QJsonObject &body)
    {
        const QJsonObject have = body.value(QStringLiteral("have")).toObject();
        const QJsonObject sent = body.value(QStringLiteral("records")).toObject();
        for (auto it = sent.constBegin(); it != sent.constEnd(); ++it) {
            ++tracksGot;
            if (!records.contains(it.key()) || isBetter(it.value(), records.value(it.key())))
                records.insert(it.key(), it.value());
        }
        QJsonObject better;
        QJsonArray wanted;
        for (auto it = records.constBegin(); it != records.constEnd(); ++it)
            if (!have.contains(it.key()) || isBetter(it.value(), have.value(it.key())))
                better.insert(it.key(), it.value());
        for (auto it = have.constBegin(); it != have.constEnd(); ++it)
            if (!records.contains(it.key()) || isBetter(it.value(), records.value(it.key())))
                wanted.append(it.key());
        return QJsonDocument(QJsonObject{{QStringLiteral("records"), better}, {QStringLiteral("wanted"), wanted}}).toJson(QJsonDocument::Compact);
    }

    QHash<QTcpSocket *, QByteArray> m_received;
};

void ride(double seconds, const QDateTime &when = kMarch, double lapM = 11000.0)
{
    CourseRecords records = CourseRecords::load(kCourse);
    records.offerRide({seconds, when, lapM, {0.0f, 5.5f, 16.4f}, 2});
    QVERIFY(records.save());
}

} // namespace

class TstRecordSync : public QObject
{
    Q_OBJECT

    QNetworkAccessManager m_network;
    std::unique_ptr<QTemporaryDir> m_here;
    std::unique_ptr<QTemporaryDir> m_there;

    static void useComputer(const QTemporaryDir &directory) { CourseRecords::setDirectoryForTesting(directory.path()); }

    void bothComputersEndWithTheBest(const QUrl &url)
    {
        const QString token = QStringLiteral("token-anna");
        useComputer(*m_here);
        ride(1800.25);
        CourseRecords mine = CourseRecords::load(kCourse);
        mine.offerClimb(kClimb, {400.0, kMarch, 2200.0, {0.0f, 4.0f, 8.3f}});
        mine.offerTimeTrial({1900.0, kMarch, 11000.0, {0.0f, 5.0f}, 2});
        QVERIFY(mine.save());
        RecordSync first(&m_network, url, token);
        const QSignalSpy receivedHere(&first, &RecordSync::received);
        first.schedule();
        QTest::qWait(4500);
        QCOMPARE(receivedHere.size(), 0);

        // The other computer: faster over the course, slower up the climb.
        useComputer(*m_there);
        ride(1700.5, kApril);
        CourseRecords others = CourseRecords::load(kCourse);
        others.offerClimb(kClimb, {410.0, kApril, 2200.0, {0.0f}});
        QVERIFY(others.save());
        RecordSync second(&m_network, url, token);
        const QSignalSpy receivedThere(&second, &RecordSync::received);
        second.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(receivedThere.size(), 1, kWaitMs);
        QTest::qWait(500);
        const CourseRecords there = CourseRecords::load(kCourse);
        QCOMPARE(there.bestOn(11000.0, 2)->seconds, 1700.5);
        QCOMPARE(there.climb(kClimb)->seconds, 400.0);
        QCOMPARE(there.bestTimeTrialOn(11000.0, 2)->seconds, 1900.0);   // apart from the best ride
        QCOMPARE(there.bestTimeTrialOn(11000.0, 2)->track, (QVector<float>{0.0f, 5.0f}));
        QCOMPARE(there.climb(kClimb)->track, (QVector<float>{0.0f, 4.0f, 8.3f}));   // the ghost comes too
        QCOMPARE(there.climb(kClimb)->date, kMarch);

        // Back at the first, the next day.
        useComputer(*m_here);
        RecordSync again(&m_network, url, token);
        const QSignalSpy receivedAgain(&again, &RecordSync::received);
        again.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(receivedAgain.size(), 1, kWaitMs);
        const CourseRecords here = CourseRecords::load(kCourse);
        QCOMPARE(here.bestOn(11000.0, 2)->seconds, 1700.5);
        QCOMPARE(here.bestOn(11000.0, 2)->track, (QVector<float>{0.0f, 5.5f, 16.4f}));
        QCOMPARE(here.climb(kClimb)->seconds, 400.0);
    }

private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }
    void init()
    {
        AccountScope::set({});
        m_here = std::make_unique<QTemporaryDir>();
        m_there = std::make_unique<QTemporaryDir>();
        useComputer(*m_here);
    }
    void cleanupTestCase() { CourseRecords::setDirectoryForTesting(QString()); }

    void aTrackSurvivesPacking()
    {
        QVector<float> hour;
        for (int second = 0; second < 3600; ++second)
            hour.append(static_cast<float>(std::round(100.0 * second + 20.0 * std::sin(second / 30.0)) / 10.0));
        const QString packed = RecordSync::packTrack(hour);
        QVERIFY2(packed.size() < 9000, qPrintable(QString::number(packed.size())));
        const auto back = RecordSync::unpackTrack(packed);
        QVERIFY(back);
        QCOMPARE(*back, hour);
        QCOMPARE(RecordSync::unpackTrack(RecordSync::packTrack({}))->size(), 0);
    }

    void bothComputersEndWithTheBest()
    {
        Worker worker;
        bothComputersEndWithTheBest(worker.url());
        QVERIFY(worker.lastHead.contains("Bearer token-anna"));
        QCOMPARE(worker.tracksGot, 4);   // two rides, a climb and a time trial
    }

    void theRealWorkerAgrees()
    {
        if (!qEnvironmentVariableIsSet("RIDER_DATA_TEST_URL"))
            QSKIP("RIDER_DATA_TEST_URL: a local worker with its test's Intervals.icu");
        bothComputersEndWithTheBest(QUrl(qEnvironmentVariable("RIDER_DATA_TEST_URL")));
    }

    void onlyWhatIsNewIsSent()
    {
        Worker worker;
        ride(1800.0);
        RecordSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(worker.requests, 2, kWaitMs);   // what it has, then the track asked for
        QVERIFY(worker.records.contains(kRideKey));
        sync.schedule();
        QTest::qWait(3500);
        QCOMPARE(worker.requests, 2);
        ride(1750.0);
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(worker.requests, 4, kWaitMs);
        QCOMPARE(worker.records.value(kRideKey)[QStringLiteral("seconds")].toDouble(), 1750.0);
    }

    void aFailureLosesNothing()
    {
        Worker worker;
        worker.status = 502;
        ride(1800.0);
        RecordSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(worker.requests, 1, kWaitMs);
        QTest::qWait(200);
        QVERIFY(CourseRecords::load(kCourse).bestOn(11000.0, 2));
        worker.status = 200;
        sync.schedule();
        QTRY_VERIFY_WITH_TIMEOUT(worker.records.contains(kRideKey), kWaitMs);
    }

    void onARoadThatChangedTheLaterRideCounts()
    {
        Worker worker;
        worker.records.insert(kRideKey, QJsonObject{{QStringLiteral("seconds"), 1500.0},
                                                    {QStringLiteral("roadM"), 10900.0},
                                                    {QStringLiteral("at"), kMarch.toUTC().toString(Qt::ISODate)},
                                                    {QStringLiteral("track"), RecordSync::packTrack({0.0f})}});
        ride(1800.0, kApril);
        RecordSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(worker.tracksGot, 1, kWaitMs);
        QCOMPARE(worker.records.value(kRideKey)[QStringLiteral("seconds")].toDouble(), 1800.0);
        QCOMPARE(CourseRecords::load(kCourse).bestOn(11000.0, 2)->seconds, 1800.0);
    }

    void aStrangeAnswerWritesNoFile()
    {
        Worker worker;
        const QJsonObject one{{QStringLiteral("seconds"), 1.0}, {QStringLiteral("roadM"), 1.0},
                              {QStringLiteral("at"), QStringLiteral("2026-03-01T08:00:00Z")}, {QStringLiteral("track"), RecordSync::packTrack({0.0f})}};
        worker.records = {{QStringLiteral("../../evil/ride/1"), one}, {QStringLiteral("flanders/swim/1"), one}, {QStringLiteral("flanders/ride/none"), one}};
        RecordSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        const QSignalSpy received(&sync, &RecordSync::received);
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(worker.requests, 1, kWaitMs);
        QTest::qWait(300);
        QCOMPARE(received.size(), 0);
        QVERIFY(CourseRecords::courses().isEmpty());
    }

    void theNextAccountGetsNoneOfThese()
    {
        Worker worker;
        ride(1800.0);
        RecordSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        sync.schedule();
        AccountScope::set({QStringLiteral("accounts/other/data/"), QString(), QString()});
        QTest::qWait(3500);
        QCOMPARE(worker.requests, 0);
    }
};

QTEST_GUILESS_MAIN(TstRecordSync)
#include "tst_record_sync.moc"
