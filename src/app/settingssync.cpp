#include "settingssync.h"

#include "account_scope.h"
#include "logger.h"
#include "setting_keys.h"

#include <QDateTime>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>

#include <functional>

namespace {

constexpr int kLookEveryMs = 20000;
constexpr int kTimeoutMs = 20000;

struct Synced {
    QString path;
    std::function<QJsonValue(const QSettings &)> read;
    std::function<void(QSettings &, const QJsonValue &)> write;
};

template <typename T>
Synced synced(const SettingKey<T> &key)
{
    return {QString::fromLatin1(key.path),
            [key](const QSettings &settings) { return QJsonValue::fromVariant(QVariant::fromValue(AppSettings::read(settings, key))); },
            [key](QSettings &settings, const QJsonValue &value) { AppSettings::write(settings, key, value.toVariant().value<T>()); }};
}

template <typename... Keys>
QVector<Synced> list(const Keys &...keys) { return {synced(keys)...}; }

const QVector<Synced> &syncedSettings()
{
    namespace A = SettingKeys::Account;
    namespace D = SettingKeys::DisplayPrefs;
    namespace C = SettingKeys::Courses;
    static const QVector<Synced> kAll =
        list(A::NbSecShowInterval, A::NbSecShowIntervalBefore, A::ErgSmoothingDurationS, A::SensorDropoutEnabled, A::IntervalSummaryEnabled,
             A::IntervalsIcuAutoUpload,
             D::ShowHrWidget, D::ShowPowerWidget, D::ShowPowerBalanceWidget, D::ShowCadenceWidget, D::ShowCaloriesWidget, D::ShowOxygenWidget,
             D::DisplayHr, D::DisplayPower, D::DisplayPowerBalance, D::DisplayCadence, D::StartTrigger,
             D::DistanceInKm, D::ShowIncludedWorkout, D::ShowIntervalRemaining, D::ShowWorkoutRemaining, D::ShowElapsed, D::ShowCurrentTarget,
             D::ShowSeperatorInterval, D::ShowGrid, D::ShowHrTarget, D::ShowPowerTarget, D::ShowCadenceTarget, D::ShowHrCurve, D::ShowPowerCurve,
             D::ShowCadenceCurve, D::EnableSound, D::SoundInterval, D::SoundPauseResumeWorkout, D::SoundAchievement, D::SoundEndWorkout,
             D::SoundAlertPowerUnderTarget, D::SoundAlertPowerAboveTarget, D::SoundAlertCadenceUnderTarget, D::SoundAlertCadenceAboveTarget,
             C::Bots, C::BotsOn, C::PaceRider, C::PaceRiderWatts, C::TimeTrial, C::BoatsOnWater, C::MinWattsPerKg, C::MaxWattsPerKg, C::BotsFollowWorkout, C::Field, C::Rival, C::Weather, C::Camera,
             C::SoundBike, C::SoundWeather, C::SoundNature, C::Avatar, C::Skin, C::HairColour, C::Hair, C::Helmet, C::Glasses, C::Laps,
             SettingKeys::WorkoutFilter::Favourites, SettingKeys::Training::WeeklyGoalHours, SettingKeys::Training::FtpSuggestionDismissedW,
             SettingKeys::Calendar::MonthView);
    return kAll;
}

// Those ever saved here: a default is nobody's choice.
QJsonObject settingsHere()
{
    const QSettings settings;
    QJsonObject here;
    for (const Synced &one : syncedSettings())
        if (settings.contains(AccountScope::settingsPath(one.path)))
            here.insert(one.path, one.read(settings));
    return here;
}

QJsonObject stored(const SettingKey<QString> &key)
{
    return QJsonDocument::fromJson(AppSettings::read(key).toUtf8()).object();
}

void store(const SettingKey<QString> &key, const QJsonObject &object)
{
    const QString text = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
    if (AppSettings::read(key) != text)
        AppSettings::write(key, text);
}

// What changed here since the worker and this computer last agreed, each with
// when. The first time nobody knows when: the oldest, so what the rider has
// online already wins.
QJsonObject changesHere(const QJsonObject &here)
{
    const bool first = !AppSettings::contains(QSettings(), SettingKeys::Online::SettingsAgreed);
    const QJsonObject agreed = stored(SettingKeys::Online::SettingsAgreed);
    const QJsonObject seenBefore = stored(SettingKeys::Online::SettingsChangedAt);
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
    QJsonObject changes, seen;
    for (auto it = here.constBegin(); it != here.constEnd(); ++it) {
        if (!first && agreed.value(it.key()) == it.value())
            continue;
        const QString at = first ? QStringLiteral("2000-01-01T00:00:00Z") : seenBefore.value(it.key()).toString(now);
        changes.insert(it.key(), QJsonObject{{QStringLiteral("v"), it.value()}, {QStringLiteral("at"), at}});
        if (!first)
            seen.insert(it.key(), at);
    }
    store(SettingKeys::Online::SettingsChangedAt, seen);
    return changes;
}

} // namespace

SettingsSync::SettingsSync(QNetworkAccessManager *network, const QUrl &worker, const QString &token, QObject *parent)
    : QObject(parent), m_network(network), m_worker(worker), m_token(token), m_scope(AccountScope::current().settingsPrefix)
{
    m_look.setInterval(kLookEveryMs);
    connect(&m_look, &QTimer::timeout, this, &SettingsSync::sendChanges);
}

bool SettingsSync::ready() const
{
    return m_network && !m_worker.isEmpty() && !m_token.isEmpty() && AccountScope::current().settingsPrefix == m_scope;
}

QNetworkReply *SettingsSync::send(const QJsonObject &settings, int timeoutMs)
{
    QUrl url = m_worker;
    url.setPath(QStringLiteral("/v1/settings"));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    request.setTransferTimeout(timeoutMs);
    m_reply = m_network->post(request, QJsonDocument(QJsonObject{{QStringLiteral("settings"), settings}}).toJson(QJsonDocument::Compact));
    return m_reply;
}

void SettingsSync::pull(int timeoutMs)
{
    if (!ready()) {
        emit pulled(false);
        return;
    }
    const QJsonObject here = settingsHere();
    QNetworkReply *reply = send(changesHere(here), timeoutMs);
    connect(reply, &QNetworkReply::finished, this, [this, reply, here]() {
        reply->deleteLater();
        m_reply = nullptr;
        if (!ready() || reply->error() != QNetworkReply::NoError) {
            LOG_DEBUG("Settings", QStringLiteral("not in step with the online ones yet: ") + reply->errorString());
            emit pulled(false);
            return;
        }
        apply(reply->readAll(), here);
    });
}

void SettingsSync::apply(const QByteArray &answer, const QJsonObject &before)
{
    const QJsonValue online = QJsonDocument::fromJson(answer).object().value(QStringLiteral("settings"));
    if (!online.isObject()) {
        emit pulled(false);
        return;
    }
    const QJsonObject theirs = online.toObject();
    int taken = 0;
    {
        QSettings settings;
        for (const Synced &one : syncedSettings()) {
            const QJsonValue value = theirs.value(one.path).toObject().value(QStringLiteral("v"));
            if (value.isUndefined() || value.isNull() || value == before.value(one.path))
                continue;
            one.write(settings, value);
            ++taken;
        }
    }
    store(SettingKeys::Online::SettingsAgreed, settingsHere());
    store(SettingKeys::Online::SettingsChangedAt, {});
    if (taken > 0)
        LOG_INFO("Settings", QStringLiteral("%1 brought from another computer").arg(taken));
    emit pulled(taken > 0);
}

void SettingsSync::watch()
{
    m_look.start();
}

void SettingsSync::sendChanges()
{
    // Never in step yet: the next sign-in has to look at what is online first.
    if (!ready() || m_reply || !AppSettings::contains(QSettings(), SettingKeys::Online::SettingsAgreed))
        return;
    const QJsonObject changes = changesHere(settingsHere());
    if (changes.isEmpty())
        return;
    QNetworkReply *reply = send(changes, kTimeoutMs);
    connect(reply, &QNetworkReply::finished, this, [this, reply, changes]() {
        reply->deleteLater();
        m_reply = nullptr;
        if (!ready() || reply->error() != QNetworkReply::NoError)
            return;
        // Others' changes wait for the next sign-in.
        QJsonObject agreed = stored(SettingKeys::Online::SettingsAgreed);
        for (auto it = changes.constBegin(); it != changes.constEnd(); ++it)
            agreed.insert(it.key(), it.value().toObject().value(QStringLiteral("v")));
        store(SettingKeys::Online::SettingsAgreed, agreed);
        changesHere(settingsHere());   // forgets when those were changed
    });
}

void SettingsSync::flush(int timeoutMs)
{
    m_look.stop();
#ifndef Q_OS_WASM   // no event loop in an event loop there
    sendChanges();
    if (!m_reply)
        return;
    QEventLoop loop;
    connect(m_reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec(QEventLoop::ExcludeUserInputEvents);
#else
    Q_UNUSED(timeoutMs)
#endif
}
