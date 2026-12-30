#include "achievementsync.h"

#include "account_scope.h"
#include "achievementstore.h"
#include "logger.h"
#include "setting_keys.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

namespace {
constexpr int kSyncAfterMs = 3000;   // a ride's achievements go together
constexpr int kTimeoutMs = 20000;
}

AchievementSync::AchievementSync(QNetworkAccessManager *network, const QUrl &worker, const QString &token, QObject *parent)
    : QObject(parent), m_network(network), m_worker(worker), m_token(token),
      m_scope(AccountScope::current().settingsPrefix)
{
    m_soon.setSingleShot(true);
    m_soon.setInterval(kSyncAfterMs);
    connect(&m_soon, &QTimer::timeout, this, &AchievementSync::sync);
}

QUrl AchievementSync::workerUrl()
{
    if (qEnvironmentVariableIsSet("MT_RIDER_DATA_URL"))
        return QUrl(qEnvironmentVariable("MT_RIDER_DATA_URL"));
#ifdef APP_RELEASE_BUILD
    return QUrl(QStringLiteral("https://mt-rider-data.intervals-login.workers.dev"));
#else
    return {};   // a developer's own build
#endif
}

bool AchievementSync::enabled()
{
    return AppSettings::read(SettingKeys::Online::KeepAchievements);
}

void AchievementSync::setEnabled(bool on)
{
    AppSettings::write(SettingKeys::Online::KeepAchievements, on);
    AppSettings::write(SettingKeys::Online::ForgetPending, !on);
    if (m_reply)
        m_reply->abort();
    m_syncedOnce = false;
    schedule();
}

void AchievementSync::schedule()
{
    if (m_network && !m_worker.isEmpty() && !m_token.isEmpty() && !m_soon.isActive())
        m_soon.start();
}

QNetworkReply *AchievementSync::send(const QByteArray &method, const QString &path, const QByteArray &body)
{
    QUrl url = m_worker;
    url.setPath(path);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    request.setTransferTimeout(kTimeoutMs);
    return m_network->sendCustomRequest(request, method, body);
}

void AchievementSync::sync()
{
    if (!m_network || AccountScope::current().settingsPrefix != m_scope)
        return;
    if (m_reply) {
        m_soon.start();
        return;
    }
    if (!enabled()) {
        if (AppSettings::read(SettingKeys::Online::ForgetPending))
            forget();
        return;
    }
    const QMap<QString, QDateTime> earned = AchievementStore::unlocked();
    if (m_syncedOnce && earned == m_known)
        return;

    QJsonObject list;
    for (auto it = earned.cbegin(); it != earned.cend(); ++it)
        if (it.value().isValid())
            list.insert(it.key(), it.value().toUTC().toString(Qt::ISODate));
    m_reply = send("POST", QStringLiteral("/v1/achievements"),
                   QJsonDocument(QJsonObject{{QStringLiteral("earned"), list}}).toJson(QJsonDocument::Compact));
    connect(m_reply, &QNetworkReply::finished, this, [this, reply = m_reply.data(), earned]() {
        reply->deleteLater();
        m_reply = nullptr;
        if (AccountScope::current().settingsPrefix != m_scope)
            return;
        if (reply->error() != QNetworkReply::NoError) {
            LOG_DEBUG("Achievements", QStringLiteral("not kept online yet: ") + reply->errorString());
            return;
        }
        add(reply->readAll(), earned);
    });
}

void AchievementSync::add(const QByteArray &answer, const QMap<QString, QDateTime> &sent)
{
    const QJsonValue earned = QJsonDocument::fromJson(answer).object().value(QStringLiteral("earned"));
    if (!earned.isObject())
        return;
    const QJsonObject list = earned.toObject();
    int added = 0;
    for (auto it = list.constBegin(); it != list.constEnd(); ++it) {
        const QDateTime when = QDateTime::fromString(it.value().toString(), Qt::ISODate);
        if (when.isValid() && AchievementStore::addEarlier(it.key(), when.toLocalTime()))
            ++added;
    }
    const QMap<QString, QDateTime> now = AchievementStore::unlocked();
    m_known = now;
    m_known.removeIf([&](const auto &one) { return !list.contains(one.key()) && !sent.contains(one.key()); });
    m_syncedOnce = true;
    if (m_known != now)   // one earned while the request was on its way
        schedule();
    if (added > 0) {
        LOG_INFO("Achievements", QStringLiteral("%1 brought from another computer").arg(added));
        emit received();
    }
}

void AchievementSync::forget()
{
    m_reply = send("DELETE", QStringLiteral("/v1/rider"));
    connect(m_reply, &QNetworkReply::finished, this, [this, reply = m_reply.data()]() {
        reply->deleteLater();
        m_reply = nullptr;
        if (reply->error() != QNetworkReply::NoError) {
            LOG_DEBUG("Achievements", QStringLiteral("online copy not deleted yet: ") + reply->errorString());
            return;
        }
        if (AccountScope::current().settingsPrefix == m_scope && !enabled())
            AppSettings::write(SettingKeys::Online::ForgetPending, false);
    });
}
