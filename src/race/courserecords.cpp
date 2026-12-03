#include "courserecords.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <cmath>

namespace {
QString s_directoryOverride;
constexpr double kSameRoadM = 5.0;

QVector<float> readTrack(const QJsonValue &value)
{
    const QJsonArray array = value.toArray();
    QVector<float> track;
    track.reserve(array.size());
    for (const auto &distance : array)
        track.append(static_cast<float>(distance.toDouble()));
    return track;
}

QJsonArray writeTrack(const QVector<float> &track)
{
    QJsonArray array;
    for (const float distance : track)
        array.append(std::round(static_cast<double>(distance) * 10.0) / 10.0);
    return array;
}

QString filePath(const QString &courseId)
{
    return CourseRecords::directory() + QLatin1Char('/') + courseId + QStringLiteral(".json");
}
}

QString CourseRecords::directory()
{
    if (!s_directoryOverride.isEmpty())
        return s_directoryOverride;
    return QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/course-records");
}

void CourseRecords::setDirectoryForTesting(const QString &directory)
{
    s_directoryOverride = directory;
}

CourseRecords CourseRecords::load(const QString &courseId)
{
    CourseRecords records;
    records.m_courseId = courseId;
    QFile file(filePath(courseId));
    if (!file.open(QIODevice::ReadOnly))
        return records;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonObject best = root.value(QStringLiteral("best")).toObject();
    if (best.value(QStringLiteral("seconds")).toDouble() > 0.0) {
        Ride ride;
        ride.seconds = best.value(QStringLiteral("seconds")).toDouble();
        ride.date = QDateTime::fromString(best.value(QStringLiteral("date")).toString(), Qt::ISODate);
        ride.lapDistanceM = best.value(QStringLiteral("lapDistanceM")).toDouble();
        ride.track = readTrack(best.value(QStringLiteral("track")));
        records.m_best = ride;
    }
    const QJsonObject climbs = root.value(QStringLiteral("climbs")).toObject();
    for (auto it = climbs.constBegin(); it != climbs.constEnd(); ++it) {
        const QJsonObject climb = it.value().toObject();
        const double seconds = climb.value(QStringLiteral("seconds")).toDouble();
        if (seconds > 0.0)
            records.m_climbs.insert(it.key(), {seconds,
                                               QDateTime::fromString(climb.value(QStringLiteral("date")).toString(), Qt::ISODate),
                                               climb.value(QStringLiteral("lengthM")).toDouble(),
                                               readTrack(climb.value(QStringLiteral("track")))});
    }
    return records;
}

bool CourseRecords::save() const
{
    if (m_courseId.isEmpty() || !QDir().mkpath(directory()))
        return false;
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    if (m_best) {
        root.insert(QStringLiteral("best"), QJsonObject{
            {QStringLiteral("seconds"), m_best->seconds},
            {QStringLiteral("date"), m_best->date.toString(Qt::ISODate)},
            {QStringLiteral("lapDistanceM"), m_best->lapDistanceM},
            {QStringLiteral("track"), writeTrack(m_best->track)},
        });
    }
    QJsonObject climbs;
    for (auto it = m_climbs.constBegin(); it != m_climbs.constEnd(); ++it)
        climbs.insert(it.key(), QJsonObject{{QStringLiteral("seconds"), it->seconds},
                                            {QStringLiteral("date"), it->date.toString(Qt::ISODate)},
                                            {QStringLiteral("lengthM"), it->lengthM},
                                            {QStringLiteral("track"), writeTrack(it->track)}});
    root.insert(QStringLiteral("climbs"), climbs);
    QSaveFile file(filePath(m_courseId));
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    return file.commit();
}

std::optional<CourseRecords::Ride> CourseRecords::bestOn(double lapDistanceM) const
{
    if (!m_best || std::abs(m_best->lapDistanceM - lapDistanceM) > kSameRoadM)
        return std::nullopt;
    return m_best;
}

std::optional<CourseRecords::Climb> CourseRecords::climb(const QString &key) const
{
    const auto found = m_climbs.constFind(key);
    return found == m_climbs.constEnd() ? std::nullopt : std::optional<Climb>(*found);
}

std::optional<CourseRecords::Climb> CourseRecords::climbOn(const QString &key, double lengthM) const
{
    std::optional<Climb> best = climb(key);
    if (!best || std::abs(best->lengthM - lengthM) > kSameRoadM)
        return std::nullopt;
    return best;
}

bool CourseRecords::offerRide(const Ride &ride)
{
    if (ride.seconds <= 0.0)
        return false;
    if (const auto current = bestOn(ride.lapDistanceM); current && current->seconds <= ride.seconds)
        return false;
    m_best = ride;
    return true;
}

bool CourseRecords::offerClimb(const QString &key, const Climb &climb)
{
    if (climb.seconds <= 0.0)
        return false;
    if (const auto current = climbOn(key, climb.lengthM); current && current->seconds <= climb.seconds)
        return false;
    m_climbs.insert(key, climb);
    return true;
}
