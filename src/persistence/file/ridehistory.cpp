#include "ridehistory.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSaveFile>
#include <QStandardPaths>

#include "account_scope.h"
#include "fitactivityreader.h"

namespace RideHistory {

namespace {

// Bump when a summary gains a field or changes meaning: every ride is then decoded again.
constexpr int kCacheVersion = 1;
constexpr int kFieldCount = 16;

using Summaries = QHash<QString, WorkoutHistorySummary>;

QMutex s_mutex;

QString keyOf(const QFileInfo &info)
{
    return QStringLiteral("%1|%2|%3").arg(info.fileName()).arg(info.size()).arg(info.lastModified().toMSecsSinceEpoch());
}

QJsonArray toJson(const WorkoutHistorySummary &ride)
{
    return {ride.startTime.isValid() ? QJsonValue(static_cast<double>(ride.startTime.toMSecsSinceEpoch())) : QJsonValue(),
            ride.workoutName, ride.durationSec, ride.avgPowerW, ride.normalizedPower, ride.avgHrBpm, ride.avgCadence,
            ride.tss, ride.totalDistanceKm, ride.climbM, ride.calories, ride.maxHrBpm, ride.totalStrokes,
            ride.rowing, ride.simulated, ride.valid};
}

WorkoutHistorySummary fromJson(const QJsonArray &values)
{
    WorkoutHistorySummary ride;
    if (values.at(0).isDouble())
        ride.startTime = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(values.at(0).toDouble()));
    ride.workoutName     = values.at(1).toString();
    ride.durationSec     = values.at(2).toInt();
    ride.avgPowerW       = values.at(3).toInt();
    ride.normalizedPower = values.at(4).toInt();
    ride.avgHrBpm        = values.at(5).toInt();
    ride.avgCadence      = values.at(6).toInt();
    ride.tss             = values.at(7).toDouble();
    ride.totalDistanceKm = values.at(8).toDouble();
    ride.climbM          = values.at(9).toDouble();
    ride.calories        = values.at(10).toInt();
    ride.maxHrBpm        = values.at(11).toInt();
    ride.totalStrokes    = values.at(12).toInt();
    ride.rowing          = values.at(13).toBool();
    ride.simulated       = values.at(14).toBool();
    ride.valid           = values.at(15).toBool();
    return ride;
}

Summaries load(const QString &path)
{
    Summaries summaries;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return summaries;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    if (root.value(QStringLiteral("version")).toInt() != kCacheVersion)
        return summaries;
    const QJsonObject rides = root.value(QStringLiteral("rides")).toObject();
    for (auto it = rides.constBegin(); it != rides.constEnd(); ++it)
        if (const QJsonArray values = it.value().toArray(); values.size() == kFieldCount)
            summaries.insert(it.key(), fromJson(values));
    return summaries;
}

void save(const QString &path, const Summaries &summaries)
{
    QJsonObject rides;
    for (auto it = summaries.cbegin(); it != summaries.cend(); ++it)
        rides.insert(it.key(), toJson(it.value()));
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    file.write(QJsonDocument(QJsonObject{{QStringLiteral("version"), kCacheVersion}, {QStringLiteral("rides"), rides}})
                   .toJson(QJsonDocument::Compact));
    file.commit();
}

} // namespace

QList<WorkoutHistorySummary> read(const QString &folder, const QString &cachePath)
{
    QMutexLocker lock(&s_mutex);
    const Summaries known = load(cachePath);
    Summaries updated;
    QList<WorkoutHistorySummary> history;
    bool changed = false;
    const QFileInfoList files = QDir(folder).entryInfoList({QStringLiteral("*.fit")}, QDir::Files, QDir::Name);
    for (const QFileInfo &info : files) {
        const QString key = keyOf(info);
        WorkoutHistorySummary ride;
        if (const auto it = known.constFind(key); it != known.cend()) {
            ride = it.value();
            ride.filePath = info.filePath();
        } else {
            ride = FitActivityReader::readFile(info.filePath());
            changed = true;
        }
        updated.insert(key, ride);
        history.append(ride);
    }
    // Also drops the rides deleted since.
    if (changed || updated.size() != known.size())
        save(cachePath, updated);
    return history;
}

QString cacheFilePath()
{
    return AccountScope::folder(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        + QStringLiteral("/ride-history-cache.json");
}

} // namespace RideHistory
