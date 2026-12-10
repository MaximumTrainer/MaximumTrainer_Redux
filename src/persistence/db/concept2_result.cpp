#include "concept2_result.h"

#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace {

int tenths(double seconds) { return static_cast<int>(std::lround(seconds * 10.0)); }

struct HeartRateStats
{
    int average = 0;
    int min = 0;
    int max = 0;
    int ending = 0;
};

HeartRateStats heartRateOf(const QVector<ActivityRecordPoint> &records)
{
    HeartRateStats stats;
    qint64 sum = 0;
    int count = 0;
    for (const ActivityRecordPoint &point : records) {
        if (point.heartRate <= 0)
            continue;
        sum += point.heartRate;
        ++count;
        stats.min = stats.min == 0 ? point.heartRate : std::min(stats.min, point.heartRate);
        stats.max = std::max(stats.max, point.heartRate);
        stats.ending = point.heartRate;
    }
    if (count > 0)
        stats.average = static_cast<int>(std::lround(double(sum) / count));
    return stats;
}

QJsonObject heartRateJson(const HeartRateStats &stats)
{
    QJsonObject heartRate;
    heartRate.insert(QStringLiteral("average"), stats.average);
    if (stats.min > 0)
        heartRate.insert(QStringLiteral("min"), stats.min);
    if (stats.max > 0)
        heartRate.insert(QStringLiteral("max"), stats.max);
    if (stats.ending > 0)
        heartRate.insert(QStringLiteral("ending"), stats.ending);
    return heartRate;
}

// One sample per record: t in tenths, d in decimetres, p (pace per 500 m) in
// tenths from the distance covered since the previous sample.
QJsonArray strokeDataOf(const QVector<ActivityRecordPoint> &records)
{
    QJsonArray samples;
    int previousSec = -1;
    double previousKm = -1.0;
    for (const ActivityRecordPoint &point : records) {
        if (point.distanceKm < 0)
            continue;
        QJsonObject sample;
        sample.insert(QStringLiteral("t"), point.elapsedSec * 10);
        sample.insert(QStringLiteral("d"), static_cast<int>(std::lround(point.distanceKm * 10000.0)));
        int paceTenths = 0;
        if (previousSec >= 0 && point.elapsedSec > previousSec && point.distanceKm > previousKm) {
            const double metresPerSec = (point.distanceKm - previousKm) * 1000.0 / (point.elapsedSec - previousSec);
            paceTenths = tenths(500.0 / metresPerSec);
        }
        sample.insert(QStringLiteral("p"), paceTenths);
        sample.insert(QStringLiteral("spm"), std::max(point.cadence, 0));
        if (point.heartRate > 0)
            sample.insert(QStringLiteral("hr"), point.heartRate);
        samples.append(sample);
        previousSec = point.elapsedSec;
        previousKm = point.distanceKm;
    }
    return samples;
}

} // namespace

namespace Concept2Result {

QString logbookDate(const QDateTime &start, int durationSec, const QTimeZone &timeZone)
{
    const QDateTime end = start.addSecs(durationSec);
#if QT_CONFIG(timezone)
    if (timeZone.isValid())
        return end.toTimeZone(timeZone).toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
#else
    Q_UNUSED(timeZone);
#endif
    return end.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"));
}

QJsonObject build(const WorkoutHistorySummary &summary, const WorkoutHistoryDetail &detail,
                  const Concept2ResultExtras &extras)
{
    QJsonObject result;
    result.insert(QStringLiteral("type"), QStringLiteral("rower"));
    result.insert(QStringLiteral("date"), logbookDate(summary.startTime, summary.durationSec, extras.timeZone));
#if QT_CONFIG(timezone)
    if (extras.timeZone.isValid())
        result.insert(QStringLiteral("timezone"), QString::fromUtf8(extras.timeZone.id()));
#endif
    result.insert(QStringLiteral("distance"), static_cast<int>(std::lround(summary.totalDistanceKm * 1000.0)));
    result.insert(QStringLiteral("time"), summary.durationSec * 10);
    result.insert(QStringLiteral("weight_class"), extras.weightClass);
    if (summary.avgCadence > 0)
        result.insert(QStringLiteral("stroke_rate"), summary.avgCadence);
    if (summary.totalStrokes > 0)
        result.insert(QStringLiteral("stroke_count"), summary.totalStrokes);
    if (summary.calories > 0)
        result.insert(QStringLiteral("calories_total"), summary.calories);
    if (extras.dragFactor > 0)
        result.insert(QStringLiteral("drag_factor"), extras.dragFactor);

    HeartRateStats heartRate = heartRateOf(detail.records);
    if (heartRate.average == 0)
        heartRate.average = summary.avgHrBpm;
    if (heartRate.max == 0)
        heartRate.max = summary.maxHrBpm;
    if (heartRate.average > 0)
        result.insert(QStringLiteral("heart_rate"), heartRateJson(heartRate));

    QString comments = extras.comments;
    if (!summary.workoutName.isEmpty())
        comments = comments.isEmpty() ? summary.workoutName : summary.workoutName + QStringLiteral("\r\n") + comments;
    if (!comments.isEmpty())
        result.insert(QStringLiteral("comments"), comments);

    // Each lap of a structured workout is one interval of continuous rowing.
    if (detail.laps.size() > 1) {
        QJsonArray intervals;
        for (const ActivityLap &lap : detail.laps) {
            QJsonObject interval;
            interval.insert(QStringLiteral("type"), QStringLiteral("time"));
            interval.insert(QStringLiteral("time"), lap.durationSec * 10);
            interval.insert(QStringLiteral("distance"), static_cast<int>(std::lround(lap.distanceKm * 1000.0)));
            interval.insert(QStringLiteral("rest_time"), 0);
            if (lap.avgCadence > 0)
                interval.insert(QStringLiteral("stroke_rate"), lap.avgCadence);
            if (lap.avgHrBpm > 0) {
                QJsonObject lapHeartRate;
                lapHeartRate.insert(QStringLiteral("average"), lap.avgHrBpm);
                if (lap.maxHrBpm > 0)
                    lapHeartRate.insert(QStringLiteral("max"), lap.maxHrBpm);
                interval.insert(QStringLiteral("heart_rate"), lapHeartRate);
            }
            intervals.append(interval);
        }
        result.insert(QStringLiteral("workout_type"), QStringLiteral("VariableInterval"));
        result.insert(QStringLiteral("rest_time"), 0);
        result.insert(QStringLiteral("rest_distance"), 0);
        QJsonObject workout;
        workout.insert(QStringLiteral("intervals"), intervals);
        result.insert(QStringLiteral("workout"), workout);
    } else {
        result.insert(QStringLiteral("workout_type"), QStringLiteral("JustRow"));
    }

    const QJsonArray strokeData = strokeDataOf(detail.records);
    if (!strokeData.isEmpty())
        result.insert(QStringLiteral("stroke_data"), strokeData);

    QJsonObject metadata;
    metadata.insert(QStringLiteral("device"), QStringLiteral("MaximumTrainer"));
    if (!extras.clientVersion.isEmpty())
        metadata.insert(QStringLiteral("client_version"), extras.clientVersion);
    if (!extras.pm5SerialNumber.isEmpty()) {
        metadata.insert(QStringLiteral("serial_number"), extras.pm5SerialNumber);
    }
    if (!extras.pm5FirmwareVersion.isEmpty())
        metadata.insert(QStringLiteral("firmware_version"), extras.pm5FirmwareVersion);
    result.insert(QStringLiteral("metadata"), metadata);
    return result;
}

} // namespace Concept2Result
