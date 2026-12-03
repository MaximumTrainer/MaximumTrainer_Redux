#include "courseridesummary.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFile>
#include <QSaveFile>

namespace {
constexpr int kVersion = 1;

QJsonValue optionalSeconds(const std::optional<double> &seconds)
{
    return seconds ? QJsonValue(*seconds) : QJsonValue();
}

std::optional<double> readSeconds(const QJsonValue &value)
{
    return value.isDouble() ? std::optional<double>(value.toDouble()) : std::nullopt;
}
} // namespace

QString CourseRideSummary::pathFor(const QString &fitFilePath)
{
    QString path = fitFilePath;
    if (path.endsWith(QLatin1String(".fit"), Qt::CaseInsensitive))
        path.chop(4);
    return path + QStringLiteral(".course.json");
}

bool CourseRideSummary::save(const QString &path) const
{
    QJsonArray lapsJson;
    for (double seconds : lapSeconds)
        lapsJson.append(seconds);
    QJsonArray climbsJson;
    for (const Climb &climb : climbs) {
        climbsJson.append(QJsonObject{{QStringLiteral("name"), climb.name},
                                      {QStringLiteral("lap"), climb.lap},
                                      {QStringLiteral("seconds"), climb.seconds},
                                      {QStringLiteral("previousBest"), optionalSeconds(climb.previousBestSec)}});
    }
    const QJsonObject root{{QStringLiteral("version"), kVersion},
                           {QStringLiteral("course"), courseId},
                           {QStringLiteral("name"), courseName},
                           {QStringLiteral("courseLaps"), laps},
                           {QStringLiteral("laps"), lapsJson},
                           {QStringLiteral("climbs"), climbsJson},
                           {QStringLiteral("finish"), optionalSeconds(finishSec)},
                           {QStringLiteral("previousBestFinish"), optionalSeconds(previousBestFinishSec)}};
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    return file.commit();
}

std::optional<CourseRideSummary> CourseRideSummary::load(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    if (root.value(QStringLiteral("version")).toInt() != kVersion)
        return std::nullopt;
    CourseRideSummary summary;
    summary.courseId = root.value(QStringLiteral("course")).toString();
    summary.courseName = root.value(QStringLiteral("name")).toString();
    summary.laps = root.value(QStringLiteral("courseLaps")).toInt(1);
    for (const auto &lap : root.value(QStringLiteral("laps")).toArray())
        summary.lapSeconds.append(lap.toDouble());
    for (const auto &value : root.value(QStringLiteral("climbs")).toArray()) {
        const QJsonObject climb = value.toObject();
        summary.climbs.append({climb.value(QStringLiteral("name")).toString(), climb.value(QStringLiteral("lap")).toInt(1),
                               climb.value(QStringLiteral("seconds")).toDouble(),
                               readSeconds(climb.value(QStringLiteral("previousBest")))});
    }
    summary.finishSec = readSeconds(root.value(QStringLiteral("finish")));
    summary.previousBestFinishSec = readSeconds(root.value(QStringLiteral("previousBestFinish")));
    return summary;
}
