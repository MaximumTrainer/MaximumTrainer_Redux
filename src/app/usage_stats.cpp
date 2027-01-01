#include "usage_stats.h"

#include "app_version.h"
#include "logger.h"
#include "setting_keys.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>

#ifdef Q_OS_WASM
#include <emscripten/val.h>
#include <string>
#endif

namespace UsageStats {
namespace {

constexpr qsizetype kMostQueued = 200;   // as the worker accepts at once
constexpr int kSendAfterMs = 3000;       // a ride's events go together

struct State {
    QPointer<QNetworkAccessManager> network;
    QUrl url;
    const char *account = nullptr;
    bool sending = false;
    bool scheduled = false;
};

State &state()
{
    static State instance;
    return instance;
}

QString today() { return QDateTime::currentDateTimeUtc().date().toString(Qt::ISODate); }

QString systemName()
{
#if defined(Q_OS_WASM)
    return QStringLiteral("web");
#elif defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("mac");
#else
    return QStringLiteral("linux");
#endif
}

bool counting() { return state().network; }

void send()
{
    State &now = state();
    now.scheduled = false;
    if (now.sending || !counting())
        return;
    const QStringList queued = AppSettings::read(SettingKeys::Usage::Queue);
    if (queued.isEmpty())
        return;
    QJsonArray events;
    for (const QString &entry : queued)
        events.append(QJsonArray{entry.section(QLatin1Char(' '), 0, 0), entry.section(QLatin1Char(' '), 1)});
    QNetworkRequest request(now.url);
    // text/plain: a plain request, which a browser sends without asking the server first.
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/plain"));
#ifndef Q_OS_WASM
    request.setRawHeader("X-MT-Client", "desktop");
#endif
    now.sending = true;
    QNetworkReply *reply = now.network->post(
        request, QJsonDocument(QJsonObject{{QStringLiteral("os"), systemName()}, {QStringLiteral("events"), events}})
                     .toJson(QJsonDocument::Compact));
    QObject::connect(reply, &QNetworkReply::finished, reply, [reply, sent = queued.size()]() {
        reply->deleteLater();
        state().sending = false;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // Refused for good (400): the same events would be refused again.
        if (reply->error() != QNetworkReply::NoError && status != 400) {
            LOG_DEBUG("UsageStats", QStringLiteral("not sent, kept for later: ") + reply->errorString());
            return;
        }
        // Events noted meanwhile were added after the ones sent.
        const QStringList left = AppSettings::read(SettingKeys::Usage::Queue).mid(sent);
        AppSettings::write(SettingKeys::Usage::Queue, left);
        if (!left.isEmpty())
            send();
    });
}

void scheduleSend()
{
    State &now = state();
    if (now.scheduled || !now.network)
        return;
    now.scheduled = true;
    QTimer::singleShot(kSendAfterMs, now.network, &send);
}

void queue(const QString &event)
{
    QStringList queued = AppSettings::read(SettingKeys::Usage::Queue);
    queued.append(today() + QLatin1Char(' ') + event);
    if (queued.size() > kMostQueued)
        queued = queued.last(kMostQueued);
    AppSettings::write(SettingKeys::Usage::Queue, queued);
    scheduleSend();
}

} // namespace

QStringList rideEvents(const Ride &ride)
{
    if (ride.simulated)
        return {QLatin1String(Each::Simulated)};
    QStringList events;
    if (!ride.completed)
        events.append(QLatin1String(Each::EndedEarly));
    else if (ride.course)
        events.append(QLatin1String(Each::CourseRide));
    else
        events.append(QLatin1String(ride.workoutOnCourse ? Each::WorkoutCourse : Each::WorkoutGraph));
    const std::initializer_list<std::pair<bool, const char *>> used{
        {ride.rowing, Each::Rowing},       {ride.group, Each::Group}, {ride.groupFree, Each::GroupFree}, {ride.groupLate, Each::GroupLate}, {ride.groupLost, Each::GroupLost},           {ride.test, Each::Test},
        {ride.gears, Each::Gears},         {ride.zwiftClick, Each::ZwiftClick}, {ride.videoWeb, Each::VideoWeb},
        {ride.videoFile, Each::VideoFile}, {ride.radio, Each::Radio}, {ride.camera, Each::Camera},
        {ride.courseSound, Each::CourseSound}, {ride.timeTrial, Each::TimeTrial},
        {ride.paceRider, Each::PaceRider}};
    for (const auto &[was, event] : used)
        if (was)
            events.append(QLatin1String(event));
    return events;
}

QUrl countUrl()
{
    if (qEnvironmentVariableIsSet("MT_USAGE_URL"))
        return QUrl(qEnvironmentVariable("MT_USAGE_URL"));
#ifndef APP_RELEASE_BUILD
    return {};   // a developer's own build
#else
#ifdef Q_OS_WASM
    // Only people on the published page: not a local server, nor a browser driven by the UI tests.
    const std::string host = emscripten::val::global("location")["hostname"].as<std::string>();
    if (!QString::fromStdString(host).endsWith(QLatin1String(".github.io"))
        || emscripten::val::global("navigator")["webdriver"].isTrue())
        return {};
#endif
    return QUrl(QStringLiteral("https://mt-usage-stats.intervals-login.workers.dev/count"));
#endif
}

void start(QNetworkAccessManager *network, const QUrl &url, const char *account)
{
    if (!network || !url.isValid())
        return;
    state().network = network;
    state().url = url;
    state().account = account;
    noteDaily(Daily::AppOpen);
    if (account)
        noteDaily(account);
    scheduleSend();   // what an earlier run could not send
}

void stop() { state() = State(); }

void noteDaily(const char *event)
{
    if (!counting())
        return;
    const QString day = today();
    QStringList noted = AppSettings::read(SettingKeys::Usage::NotedToday);   // the day, then its events
    if (noted.value(0) != day)
        noted = {day};
    const QString name = QLatin1String(event);
    if (noted.contains(name))
        return;
    // Left open since yesterday: whoever uses a page today is also one of today's people.
    QStringList fresh{name};
    if (const QString open = QLatin1String(Daily::AppOpen); !noted.contains(open) && name != open) {
        fresh.prepend(open);
        if (state().account && name != QLatin1String(state().account))
            fresh.append(QLatin1String(state().account));
    }
    AppSettings::write(SettingKeys::Usage::NotedToday, noted + fresh);
    for (const QString &each : std::as_const(fresh))
        queue(each);
}

void note(const char *event)
{
    if (!counting())
        return;
    noteDaily(Daily::AppOpen);
    queue(QLatin1String(event));
}

void noteRide(const Ride &ride)
{
    for (const QString &event : rideEvents(ride))
        note(event.toLatin1().constData());
}

} // namespace UsageStats
