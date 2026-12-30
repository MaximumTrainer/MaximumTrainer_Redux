#include <QJsonArray>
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
#include "setting_keys.h"
#include "settingssync.h"

namespace {

namespace C = SettingKeys::Courses;

const QString kBots = QStringLiteral("courses/bots");

QJsonObject one(const QJsonValue &value, const QString &at) { return {{QStringLiteral("v"), value}, {QStringLiteral("at"), at}}; }

// The worker (workers/rider-data), for one rider.
class Worker : public QTcpServer
{
public:
    int status = 200;
    bool silent = false;
    int requests = 0;
    QByteArray lastHead;
    QJsonObject online;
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
                ++requests;
                if (silent)
                    return;
                lastHead = request.left(split);
                lastSent = QJsonDocument::fromJson(request.mid(split + 4)).object().value(QStringLiteral("settings")).toObject();
                const auto at = [](const QJsonValue &value) {
                    return QDateTime::fromString(value.toObject().value(QStringLiteral("at")).toString(), Qt::ISODateWithMs);
                };
                if (status == 200)
                    for (auto it = lastSent.constBegin(); it != lastSent.constEnd(); ++it)
                        if (!online.contains(it.key()) || at(online.value(it.key())) < at(it.value()))
                            online.insert(it.key(), it.value());
                const QByteArray body = QJsonDocument(QJsonObject{{QStringLiteral("settings"), online}}).toJson(QJsonDocument::Compact);
                socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Length: " + QByteArray::number(body.size())
                              + "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            });
        });
    }
    QUrl url() const { return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(serverPort())); }
    QJsonValue value(const QString &key) const { return online.value(key).toObject().value(QStringLiteral("v")); }

private:
    QHash<QTcpSocket *, QByteArray> m_received;
};

constexpr int kWaitMs = 8000;

} // namespace

class TstSettingsSync : public QObject
{
    Q_OBJECT

    QNetworkAccessManager m_network;

    // A sign-in; whether it changed settings here.
    bool signIn(const Worker &worker, int timeoutMs = kWaitMs)
    {
        SettingsSync sync(&m_network, worker.url(), QStringLiteral("secret"));
        QSignalSpy pulled(&sync, &SettingsSync::pulled);
        sync.pull(timeoutMs);
        if (pulled.isEmpty() && !pulled.wait(kWaitMs))
            QTest::qFail("no answer", __FILE__, __LINE__);
        return pulled.value(0).value(0).toBool();
    }
    // The app closes.
    void close(const Worker &worker)
    {
        SettingsSync(&m_network, worker.url(), QStringLiteral("secret")).flush(kWaitMs);
    }

private slots:
    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("MaximumTrainerTests"));
        QCoreApplication::setApplicationName(QStringLiteral("settings_sync"));
    }
    void init()
    {
        QSettings().clear();
        AccountScope::set({});
    }
    void cleanupTestCase() { QSettings().clear(); }

    void onlyTheRidersOwnGo()
    {
        Worker worker;
        AppSettings::write(C::Bots, 12);
        AppSettings::write(C::Graphics, QStringLiteral("high"));
        AppSettings::write(SettingKeys::Account::Ftp, 250);
        QVERIFY(!signIn(worker));
        QVERIFY(worker.lastHead.contains("Bearer secret"));
        QCOMPARE(worker.lastSent.keys(), QStringList{kBots});
        QCOMPARE(worker.value(kBots).toInt(), 12);
    }

    void aNewComputerTakesWhatIsOnline()
    {
        Worker worker;
        worker.online = {{kBots, one(7, QStringLiteral("2026-03-01T08:00:00.000Z"))},
                         {QStringLiteral("Filter/favourites"), one(QJsonArray{QStringLiteral("A, B"), QStringLiteral("C")}, QStringLiteral("2026-03-01T08:00:00.000Z"))},
                         {QStringLiteral("courses/graphics"), one(QStringLiteral("high"), QStringLiteral("2026-03-01T08:00:00.000Z"))}};
        AppSettings::write(C::Bots, 12);   // from before: the online ones win
        QVERIFY(signIn(worker));
        QCOMPARE(AppSettings::read(C::Bots), 7);
        QCOMPARE(AppSettings::read(SettingKeys::WorkoutFilter::Favourites), (QStringList{QStringLiteral("A, B"), QStringLiteral("C")}));
        QVERIFY(!AppSettings::contains(QSettings(), C::Graphics));
        QVERIFY(!signIn(worker));
        QVERIFY(worker.lastSent.isEmpty());
    }

    void theLastChangeWins()
    {
        Worker worker;
        AppSettings::write(C::Bots, 12);
        signIn(worker);
        AppSettings::write(C::Bots, 20);
        close(worker);
        QCOMPARE(worker.lastSent.keys(), QStringList{kBots});
        QCOMPARE(worker.value(kBots).toInt(), 20);
        const int requests = worker.requests;
        close(worker);
        QCOMPARE(worker.requests, requests);   // nothing new, nothing sent

        worker.online.insert(kBots, one(3, QDateTime::currentDateTimeUtc().addSecs(1).toString(Qt::ISODateWithMs)));   // elsewhere
        QVERIFY(signIn(worker));
        QCOMPARE(AppSettings::read(C::Bots), 3);
    }

    void aChangeOfflineKeepsItsTime()
    {
        Worker worker;
        AppSettings::write(C::Bots, 12);
        signIn(worker);
        worker.status = 502;
        AppSettings::write(C::Bots, 20);
        close(worker);
        QVERIFY(!signIn(worker));
        QCOMPARE(AppSettings::read(C::Bots), 20);
        QTest::qWait(20);
        worker.status = 200;
        worker.online.insert(kBots, one(3, QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)));   // changed since, elsewhere
        QVERIFY(signIn(worker));
        QCOMPARE(AppSettings::read(C::Bots), 3);
    }

    void aSlowWorkerDoesNotHoldTheSignIn()
    {
        Worker worker;
        worker.silent = true;
        AppSettings::write(C::Bots, 12);
        QElapsedTimer timer;
        timer.start();
        QVERIFY(!signIn(worker, 300));
        QVERIFY(timer.elapsed() < 3000);
        QCOMPARE(AppSettings::read(C::Bots), 12);
        worker.silent = false;
        close(worker);
        QCOMPARE(worker.requests, 1);   // what is online was never seen: nothing over it
    }

    void nowhereToAsk()
    {
        SettingsSync sync(&m_network, QUrl(), QStringLiteral("secret"));
        const QSignalSpy pulled(&sync, &SettingsSync::pulled);
        sync.pull(kWaitMs);
        QCOMPARE(pulled.size(), 1);
        sync.flush(kWaitMs);
    }
};

QTEST_GUILESS_MAIN(TstSettingsSync)
#include "tst_settings_sync.moc"
