#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QRegularExpression>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

#include "account_scope.h"
#include "achievementstore.h"
#include "achievementsync.h"
#include "setting_keys.h"

namespace {

const QDateTime kMarch(QDate(2026, 3, 1), QTime(8, 0));
const QDateTime kApril(QDate(2026, 4, 1), QTime(8, 0));

QString utc(const QDateTime &when) { return when.toUTC().toString(Qt::ISODateWithMs); }

// The worker (workers/rider-data), for one rider.
class Worker : public QTcpServer
{
public:
    int status = 200;
    QByteArrayList requests;   // "POST /v1/achievements"
    QByteArray lastHead;
    QJsonObject earned;
    QJsonObject lastSent;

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
                requests.append(lastHead.left(lastHead.indexOf(" HTTP")));
                if (status == 200 && requests.last().startsWith("DELETE"))
                    earned = {};
                if (requests.last().startsWith("POST")) {
                    lastSent = QJsonDocument::fromJson(request.mid(split + 4)).object().value(QStringLiteral("earned")).toObject();
                    for (auto it = lastSent.constBegin(); it != lastSent.constEnd(); ++it)
                        if (!earned.contains(it.key()))
                            earned.insert(it.key(), it.value());
                }
                const QByteArray body = QJsonDocument(QJsonObject{{QStringLiteral("earned"), earned}}).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Length: " + QByteArray::number(body.size())
                              + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
    }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(serverPort())); }

private:
    QHash<QTcpSocket *, QByteArray> m_received;
};

constexpr int kWaitMs = 8000;

} // namespace

class TstAchievementSync : public QObject
{
    Q_OBJECT

    QNetworkAccessManager m_network;

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("MaximumTrainerTests"));
        QCoreApplication::setApplicationName(QStringLiteral("achievement_sync"));
    }
    void init()
    {
        QSettings().clear();
        AccountScope::set({});
    }
    void cleanupTestCase() { QSettings().clear(); }

    void aDevelopersBuildSendsNowhere()
    {
#ifdef APP_RELEASE_BUILD
        QSKIP("a release build");
#endif
        if (qEnvironmentVariableIsSet("MT_RIDER_DATA_URL"))
            QSKIP("pointed at a worker");
        QVERIFY(AchievementSync::workerUrl().isEmpty());
    }

    void bothComputersEndWithTheSame()
    {
        Worker worker;
        worker.earned = {{QStringLiteral("km_100"), utc(kApril)}, {QStringLiteral("rides_10"), utc(kMarch)}};
        AchievementStore::unlock(QStringLiteral("rides_10"), kApril);
        AchievementStore::unlock(QStringLiteral("first_test"), kMarch);
        AchievementSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        const QSignalSpy received(&sync, &AchievementSync::received);
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, kWaitMs);

        QVERIFY(worker.lastHead.contains("Bearer secret"));
        QCOMPARE(worker.lastSent.value(QStringLiteral("first_test")).toString(), kMarch.toUTC().toString(Qt::ISODate));
        const QMap<QString, QDateTime> earned = AchievementStore::unlocked();
        QCOMPARE(earned.keys(), (QStringList{QStringLiteral("first_test"), QStringLiteral("km_100"), QStringLiteral("rides_10")}));
        QCOMPARE(earned.value(QStringLiteral("rides_10")), kMarch);   // the first time counts
        QCOMPARE(earned.value(QStringLiteral("km_100")), kApril);

        // Nothing new: nothing to send. One more earned: it goes too.
        sync.schedule();
        QTest::qWait(3500);
        QCOMPARE(worker.requests.size(), 1);
        AchievementStore::unlock(QStringLiteral("km_500"), kApril);
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(worker.requests.size(), 2, kWaitMs);
        QVERIFY(worker.lastSent.contains(QStringLiteral("km_500")));
        QCOMPARE(received.size(), 1);
    }

    void aFailureLosesNothing()
    {
        Worker worker;
        worker.status = 502;
        AchievementStore::unlock(QStringLiteral("rides_10"), kMarch);
        AchievementSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(worker.requests.size(), 1, kWaitMs);
        QTest::qWait(200);
        QCOMPARE(AchievementStore::unlocked().size(), 1);
        worker.status = 200;
        sync.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(worker.requests.size(), 2, kWaitMs);
    }

    void turnedOffTheOnlineCopyIsDeleted()
    {
        Worker worker;
        worker.earned = {{QStringLiteral("rides_10"), utc(kMarch)}};
        worker.status = 502;
        AchievementStore::unlock(QStringLiteral("rides_10"), kMarch);
        AchievementSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        sync.setEnabled(false);
        QTRY_COMPARE_WITH_TIMEOUT(worker.requests.size(), 1, kWaitMs);
        QCOMPARE(worker.requests.last(), QByteArray("DELETE /v1/rider"));
        QTest::qWait(200);
        QVERIFY(AppSettings::read(SettingKeys::Online::ForgetPending));   // tried again at the next start

        worker.status = 200;
        sync.schedule();
        QTRY_VERIFY_WITH_TIMEOUT(!AppSettings::read(SettingKeys::Online::ForgetPending), kWaitMs);
        QVERIFY(worker.earned.isEmpty());
        sync.schedule();
        QTest::qWait(3500);
        QCOMPARE(worker.requests.size(), 2);
        QCOMPARE(AchievementStore::unlocked().size(), 1);   // still on this computer
    }

    void theNextAccountGetsNoneOfThese()
    {
        Worker worker;
        worker.earned = {{QStringLiteral("rides_10"), utc(kMarch)}};
        AchievementSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        sync.schedule();
        AccountScope::set({QStringLiteral("accounts/i2/data/"), QStringLiteral("-i2"), QStringLiteral("Accounts/i2")});
        QTest::qWait(3500);
        QCOMPARE(worker.requests.size(), 0);
        QVERIFY(AchievementStore::unlocked().isEmpty());
    }

    // Against a local worker (workers/rider-data/README.md), signed in as MT_RIDER_DATA_TOKEN.
    void theRealWorker()
    {
        const QUrl url(qEnvironmentVariable("MT_RIDER_DATA_URL"));
        const QString token = qEnvironmentVariable("MT_RIDER_DATA_TOKEN");
        if (url.isEmpty() || token.isEmpty())
            QSKIP("MT_RIDER_DATA_URL and MT_RIDER_DATA_TOKEN are not set");
        AchievementStore::unlock(QStringLiteral("rides_10"), kMarch);
        AchievementSync here(&m_network, url, token);
        here.schedule();
        QTest::qWait(5000);

        QSettings().clear();   // the other computer
        AchievementSync there(&m_network, url, token);
        const QSignalSpy received(&there, &AchievementSync::received);
        there.schedule();
        QTRY_COMPARE_WITH_TIMEOUT(received.size(), 1, kWaitMs);
        QCOMPARE(AchievementStore::unlocked().value(QStringLiteral("rides_10")), kMarch);

        there.setEnabled(false);
        QTRY_VERIFY_WITH_TIMEOUT(!AppSettings::read(SettingKeys::Online::ForgetPending), kWaitMs);
    }
};

QTEST_GUILESS_MAIN(TstAchievementSync)
#include "tst_achievement_sync.moc"
