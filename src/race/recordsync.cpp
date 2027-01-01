#include "recordsync.h"

#include "account_scope.h"
#include "courserecords.h"
#include "logger.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr int kSyncAfterMs = 3000;
constexpr int kTimeoutMs = 20000;
constexpr qsizetype kMaxTrackChars = 65536;   // the worker's
constexpr qsizetype kMaxTracksAtOnceChars = 262144;

const QString kRide = QStringLiteral("ride");
const QString kClimb = QStringLiteral("climb");
const QString kTimeTrial = QStringLiteral("tt-");   // before a ride's laps; an app without time trials skips those

QString keyOf(const QString &course, const QString &kind, const QString &which)
{
    return course + QLatin1Char('/') + kind + QLatin1Char('/') + which;
}

QJsonObject record(double seconds, double roadM, const QDateTime &date)
{
    // One without a date gives way to any other on a road that changed.
    const QDateTime when = date.isValid() ? date : QDateTime(QDate(2020, 1, 1), QTime(0, 0));
    return {{QStringLiteral("seconds"), seconds}, {QStringLiteral("roadM"), roadM}, {QStringLiteral("at"), when.toUTC().toString(Qt::ISODate)}};
}

QJsonObject bestsHere()
{
    QJsonObject bests;
    for (const QStringList courses = CourseRecords::courses(); const QString &course : courses) {
        const CourseRecords records = CourseRecords::load(course);
        for (auto it = records.rides().cbegin(); it != records.rides().cend(); ++it)
            bests.insert(keyOf(course, kRide, QString::number(it.key())), record(it->seconds, it->lapDistanceM, it->date));
        for (auto it = records.timeTrials().cbegin(); it != records.timeTrials().cend(); ++it)
            bests.insert(keyOf(course, kRide, kTimeTrial + QString::number(it.key())), record(it->seconds, it->lapDistanceM, it->date));
        for (auto it = records.climbs().cbegin(); it != records.climbs().cend(); ++it)
            bests.insert(keyOf(course, kClimb, it.key()), record(it->seconds, it->lengthM, it->date));
    }
    return bests;
}

struct Key {
    QString course;
    QString kind;
    QString which;
};

// The course's name becomes a file name: nothing but ours.
std::optional<Key> readKey(const QString &text)
{
    static const QRegularExpression form(QStringLiteral("^([a-z0-9-]{1,48})/(ride|climb)/(.{1,120})$"));
    const QRegularExpressionMatch match = form.match(text);
    if (!match.hasMatch())
        return std::nullopt;
    return Key{match.captured(1), match.captured(2), match.captured(3)};
}

QString trackOf(const Key &key)
{
    const CourseRecords records = CourseRecords::load(key.course);
    if (key.kind == kRide && key.which.startsWith(kTimeTrial))
        return RecordSync::packTrack(records.timeTrials().value(key.which.mid(kTimeTrial.size()).toInt()).track);
    if (key.kind == kRide)
        return RecordSync::packTrack(records.rides().value(key.which.toInt()).track);
    return RecordSync::packTrack(records.climbs().value(key.which).track);
}

} // namespace

RecordSync::RecordSync(QNetworkAccessManager *network, const QUrl &worker, const QString &token, QObject *parent)
    : QObject(parent), m_network(network), m_worker(worker), m_token(token), m_scope(AccountScope::current().settingsPrefix)
{
    m_soon.setSingleShot(true);
    m_soon.setInterval(kSyncAfterMs);
    connect(&m_soon, &QTimer::timeout, this, &RecordSync::sync);
}

QString RecordSync::packTrack(const QVector<float> &track)
{
    QByteArray steps;
    steps.reserve(track.size() * 2);
    qint64 before = 0;
    for (const float metres : track) {
        constexpr qint64 kFurthest = std::numeric_limits<qint16>::max();
        const qint64 step = std::clamp(std::llround(static_cast<double>(metres) * 10.0) - before, -kFurthest, kFurthest);
        before += step;
        const qint16 little = qToLittleEndian(static_cast<qint16>(step));
        steps.append(reinterpret_cast<const char *>(&little), sizeof little);
    }
    return QString::fromLatin1(qCompress(steps, 9).toBase64());
}

std::optional<QVector<float>> RecordSync::unpackTrack(const QString &text)
{
    const QByteArray steps = qUncompress(QByteArray::fromBase64(text.toLatin1()));
    if (steps.size() % 2 != 0)
        return std::nullopt;
    QVector<float> track;
    track.reserve(steps.size() / 2);
    qint64 at = 0;
    for (qsizetype byte = 0; byte < steps.size(); byte += 2) {
        at += qFromLittleEndian<qint16>(steps.constData() + byte);
        track.append(static_cast<float>(static_cast<double>(at) / 10.0));
    }
    return track;
}

bool RecordSync::ready() const
{
    return m_network && !m_worker.isEmpty() && !m_token.isEmpty() && AccountScope::current().settingsPrefix == m_scope;
}

void RecordSync::schedule()
{
    if (ready() && !m_soon.isActive())
        m_soon.start();
}

void RecordSync::sync()
{
    if (!ready())
        return;
    if (m_busy) {
        m_soon.start();
        return;
    }
    if (m_syncedOnce && bestsHere() == m_known)
        return;
    m_sent.clear();
    send({});
}

void RecordSync::send(const QStringList &wanted)
{
    const QJsonObject bests = bestsHere();
    QJsonObject records;
    qsizetype chars = 0;
    for (const QString &name : wanted) {
        const auto key = readKey(name);
        if (!key || !bests.contains(name) || m_sent.contains(name))
            continue;
        const QString track = trackOf(*key);
        if (chars > 0 && chars + track.size() > kMaxTracksAtOnceChars)
            break;   // asked for again in the answer
        m_sent.insert(name);
        if (track.size() > kMaxTrackChars)
            continue;
        chars += track.size();
        QJsonObject one = bests.value(name).toObject();
        one.insert(QStringLiteral("track"), track);
        records.insert(name, one);
    }
    if (!wanted.isEmpty() && records.isEmpty())
        return;

    QUrl url = m_worker;
    url.setPath(QStringLiteral("/v1/records"));
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + m_token.toUtf8());
    request.setTransferTimeout(kTimeoutMs);
    m_busy = true;
    QNetworkReply *reply = m_network->post(
        request, QJsonDocument(QJsonObject{{QStringLiteral("have"), bests}, {QStringLiteral("records"), records}}).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
        m_busy = false;
        if (!ready())
            return;
        if (reply->error() != QNetworkReply::NoError) {
            m_syncedOnce = false;
            LOG_DEBUG("Records", QStringLiteral("not kept online yet: ") + reply->errorString());
            return;
        }
        take(QJsonDocument::fromJson(reply->readAll()).object());
    });
}

void RecordSync::take(const QJsonObject &answer)
{
    const QJsonValue records = answer.value(QStringLiteral("records"));
    if (!records.isObject())
        return;
    QHash<QString, CourseRecords> changed;
    int taken = 0;
    const QJsonObject better = records.toObject();
    for (auto it = better.constBegin(); it != better.constEnd(); ++it) {
        const auto key = readKey(it.key());
        const QJsonObject one = it.value().toObject();
        const auto track = unpackTrack(one.value(QStringLiteral("track")).toString());
        if (!key || !track)
            continue;
        const double seconds = one.value(QStringLiteral("seconds")).toDouble();
        const double roadM = one.value(QStringLiteral("roadM")).toDouble();
        const QDateTime date = QDateTime::fromString(one.value(QStringLiteral("at")).toString(), Qt::ISODate).toLocalTime();
        CourseRecords ours = changed.contains(key->course) ? changed.value(key->course) : CourseRecords::load(key->course);
        const bool timeTrial = key->kind == kRide && key->which.startsWith(kTimeTrial);
        if (timeTrial             ? ours.mergeTimeTrial({seconds, date, roadM, *track, key->which.mid(kTimeTrial.size()).toInt()})
            : key->kind == kRide ? ours.mergeRide({seconds, date, roadM, *track, key->which.toInt()})
                                 : ours.mergeClimb(key->which, {seconds, date, roadM, *track})) {
            changed.insert(key->course, ours);
            ++taken;
        }
    }
    for (const CourseRecords &course : std::as_const(changed))
        if (!course.save())
            qWarning() << "Could not save the course records for" << course.courseId();
    m_syncedOnce = true;
    m_known = bestsHere();
    if (taken > 0) {
        LOG_INFO("Records", QStringLiteral("%1 brought from another computer").arg(taken));
        emit received();
    }
    QStringList wanted;
    for (const QJsonArray names = answer.value(QStringLiteral("wanted")).toArray(); const auto &name : names)
        wanted.append(name.toString());
    if (!wanted.isEmpty())
        send(wanted);
}
