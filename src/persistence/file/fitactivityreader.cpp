#include "fitactivityreader.h"

#include "fitactivitycreator.h"

#include <fstream>

#include <QDebug>
#include <QFileInfo>
#include <QTimeZone>

#include "fit_decode.hpp"
#include "fit_mesg_broadcaster.hpp"
#include "fit_runtime_exception.hpp"

// Garmin FIT epoch is Dec 31 1989 00:00:00 UTC.
// Unix epoch is Jan 1 1970 00:00:00 UTC.
// Delta = 631065600 seconds.
static constexpr qint64 FIT_EPOCH_OFFSET = 631065600LL;

WorkoutHistorySummary FitActivityReader::readFile(const QString &filePath)
{
    FitActivityReader reader;
    reader.m_summary.filePath = filePath;

    std::ifstream stream;
#ifdef Q_OS_WIN32
    stream.open(filePath.toStdWString(), std::ios::in | std::ios::binary);
#else
    stream.open(filePath.toStdString(), std::ios::in | std::ios::binary);
#endif

    if (!stream.is_open())
        return reader.m_summary;

    fit::Decode       decoder;
    fit::MesgBroadcaster broadcaster;
    broadcaster.AddListener(static_cast<fit::SessionMesgListener &>(reader));
    broadcaster.AddListener(static_cast<fit::DeviceInfoMesgListener &>(reader));
    broadcaster.AddListener(static_cast<fit::RecordMesgListener &>(reader));

    try {
        decoder.Read(stream, broadcaster, broadcaster);
    } catch (const fit::RuntimeException &) {
        // partial decode — return whatever we extracted
    } catch (...) {
        qWarning() << "[FitActivityReader] Unexpected exception decoding" << filePath;
    }

    // Derive workout name from filename if not populated from session data
    if (reader.m_summary.workoutName.isEmpty())
        reader.m_summary.workoutName = workoutNameFromFileName(filePath);

    return reader.m_summary;
}

QString FitActivityReader::workoutNameFromFileName(const QString &filePath)
{
    QString base = QFileInfo(filePath).completeBaseName();
    const int idx = base.indexOf(QLatin1String("-MT-"));
    if (idx < 0)
        return base;
    QString rest = base.mid(idx + 4); // skip "-MT-"
    const int dash = rest.indexOf(QLatin1Char('-'));
    return dash >= 0 ? rest.mid(dash + 1) : rest;
}

QDate FitActivityReader::dateFromFileName(const QString &filePath)
{
    return QDate::fromString(QFileInfo(filePath).fileName().left(10), QStringLiteral("yyyy-MM-dd"));
}

void FitActivityReader::OnMesg(fit::DeviceInfoMesg &mesg)
{
    if (mesg.IsProductNameValid() && mesg.GetProductName() == FitActivityCreator::kSimulatedSensorsName)
        m_summary.simulated = true;
}

void FitActivityReader::OnMesg(fit::RecordMesg &mesg)
{
    if (!mesg.IsEnhancedAltitudeValid())
        return;
    // More than anyone climbs between two records: put beside the group, not ridden.
    constexpr double kMostBetweenRecordsM = 10.0;
    const double altitudeM = mesg.GetEnhancedAltitude();
    const double riseM = altitudeM - m_lastAltitudeM.value_or(altitudeM);
    if (riseM > 0.0 && riseM < kMostBetweenRecordsM)
        m_summary.climbM += riseM;
    m_lastAltitudeM = altitudeM;
}

void FitActivityReader::OnMesg(fit::SessionMesg &mesg)
{
    m_summary.valid = true;

    if (mesg.IsStartTimeValid()) {
        qint64 unixSec = static_cast<qint64>(mesg.GetStartTime()) + FIT_EPOCH_OFFSET;
        m_summary.startTime = QDateTime::fromSecsSinceEpoch(unixSec, QTimeZone::UTC).toLocalTime();
    }

    if (mesg.IsTotalTimerTimeValid())
        m_summary.durationSec = static_cast<int>(mesg.GetTotalTimerTime());

    if (mesg.IsAvgPowerValid())
        m_summary.avgPowerW = static_cast<int>(mesg.GetAvgPower());

    if (mesg.IsNormalizedPowerValid())
        m_summary.normalizedPower = static_cast<int>(mesg.GetNormalizedPower());

    if (mesg.IsAvgHeartRateValid())
        m_summary.avgHrBpm = static_cast<int>(mesg.GetAvgHeartRate());

    if (mesg.IsAvgCadenceValid())
        m_summary.avgCadence = static_cast<int>(mesg.GetAvgCadence());

    if (mesg.IsTrainingStressScoreValid())
        m_summary.tss = static_cast<double>(mesg.GetTrainingStressScore());

    if (mesg.IsTotalDistanceValid())
        m_summary.totalDistanceKm = static_cast<double>(mesg.GetTotalDistance()) / 1000.0;

    if (mesg.IsTotalCaloriesValid())
        m_summary.calories = static_cast<int>(mesg.GetTotalCalories());

    if (mesg.IsMaxHeartRateValid())
        m_summary.maxHrBpm = static_cast<int>(mesg.GetMaxHeartRate());

    if (mesg.IsTotalStrokesValid())
        m_summary.totalStrokes = static_cast<int>(mesg.GetTotalStrokes());

    if (mesg.IsSportValid())
        m_summary.rowing = mesg.GetSport() == FIT_SPORT_ROWING;
}
