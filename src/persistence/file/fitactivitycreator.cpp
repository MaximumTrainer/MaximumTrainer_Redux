#include "fitactivitycreator.h"

#include <sstream>

#include <QFile>
#include "fit_crc.hpp"

#include <cmath>

#include <QTimeZone>


#include "fit_decode.hpp"
#include "fit_mesg_broadcaster.hpp"
#include "fit_file_id_mesg.hpp"

// An 8-byte FIT_UINT32 makes the encoder declare 32-bit fields 8 bytes wide,
// producing files strict decoders (Garmin's own SDK) reject.
static_assert(sizeof(FIT_UINT32) == 4, "FIT SDK must be built with FIT_USE_STDINT_H");


//#include <cstdlib>


#include <QFile>

#include "account.h"
#include "util.h"


FitActivityCreator::FitActivityCreator() {


    fileIsComplete = false;
    fileIsOpen = false;
    totalTimePaused = 0.0;
    accumulatedDistance = 0.0;
    timeSecLastWriteRecord = 0;

    convertKphToMs = 0.277778;

}


QString FitActivityCreator::generateFileName(QString username, QString nameWorkout, QDateTime startTimeWorkout,
                                             const QString &deviceTag, const QString &subfolder) {


    QString nameFile = Util::getSystemPathHistory() + "/";
    if (!subfolder.isEmpty()) {
        nameFile += subfolder + "/";
        QDir().mkpath(nameFile);
    }
    nameFile += startTimeWorkout.toLocalTime().toString("yyyy-MM-dd(hh-mm-ss)") + "-MT-" + username + "-" + nameWorkout;
    if (!deviceTag.trimmed().isEmpty())
        nameFile += " [" + Util::cleanForOsSaving(deviceTag.trimmed()) + "]";
    nameFile += ".fit";


    return nameFile;
}


void FitActivityCreator::initialize_FIT_File(QString username, QString nameWorkout, QDateTime startTimeWorkout, bool rowing,
                                             const QString &deviceTag, const QString &subfolder) {
    m_rowing = rowing;


    fileName = generateFileName(username, nameWorkout, startTimeWorkout, deviceTag, subfolder);


#ifdef Q_OS_WIN32
    file.open(fileName.toStdWString(), std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
#else
    // macOS, Linux, and WebAssembly all use a UTF-8 std::string path.
    file.open(fileName.toStdString(), std::ios::in | std::ios::out | std::ios::binary | std::ios::trunc);
#endif


    if (!file.is_open()) {
        qWarning() << "Error opening file" << fileName;
        return;
    }

    encode.Open(file);
    fileIsOpen = true;


    // TimeCreated - seconds since UTC 00:00 Dec 31 1989
    QDateTime now =  QDateTime::currentDateTime().toUTC();
    QDateTime ref = QDateTime(QDate(1989,12,31), QTime(0,0), QTimeZone::UTC);
    secStartedWorkout = ref.secsTo(now);


    // --------------- FileIdMesg ------------------
    fit::FileIdMesg fileIdMesg;
    fileIdMesg.SetTimeCreated(secStartedWorkout);
    fileIdMesg.SetManufacturer(FIT_MANUFACTURER_DEVELOPMENT);
    fileIdMesg.SetType(FIT_FILE_ACTIVITY);
    encode.Write(fileIdMesg);


    fit::FileCreatorMesg fileCreatorMesg;
    fileCreatorMesg.SetSoftwareVersion(303);  //3.03
    encode.Write(fileCreatorMesg);

    // deviceInfo - needed for Garmin Connect upload...
    fit::DeviceInfoMesg deviceInfo;
    deviceInfo.SetTimestamp(secStartedWorkout);
    deviceInfo.SetManufacturer(FIT_MANUFACTURER_DEVELOPMENT);
    encode.Write(deviceInfo);


}


void FitActivityCreator::close_FIT_File() {


    if (!fileIsOpen)
        return;


    if (!encode.Close()) {
        qWarning() << "Error closing FIT encoder";
    }
    file.close();


    fileIsComplete = true;


}


void FitActivityCreator::closeAndDeleteFile() {

    if (!fileIsOpen)
        return;

    close_FIT_File();

    QFile myfile(fileName);
    myfile.remove();


}

void FitActivityCreator::writeEndFile(double timeNow,
                                      double avgSpeedKph, double avgCadence, double avgPower, double avgHr,
                                      double maxSpeedKph, double maxCadence, double maxPower, double maxHr,
                                      double calories, double normalizedPower, double intensityFactor, double trainingStressScore,
                                      double nbLaps ) {
    if (!fileIsOpen)
        return;
    writeEndMesgs(encode, timeNow, avgSpeedKph, avgCadence, avgPower, avgHr, maxSpeedKph, maxCadence, maxPower, maxHr,
                  calories, normalizedPower, intensityFactor, trainingStressScore, nbLaps);
}

namespace {
void putUint16(std::string &bytes, std::size_t at, FIT_UINT16 value) {
    bytes[at] = static_cast<char>(value & 0xFFU);
    bytes[at + 1] = static_cast<char>(value >> 8U);
}
FIT_UINT16 crcOf(const std::string &bytes, std::size_t count) {
    FIT_UINT16 crc = 0;
    for (std::size_t index = 0; index < count; ++index)
        crc = fit::CRC::Get16(crc, static_cast<FIT_UINT8>(bytes[index]));
    return crc;
}
}

bool FitActivityCreator::writeSnapshot(const QString &path, double timeNow,
                                       double avgSpeedKph, double avgCadence, double avgPower, double avgHr,
                                       double maxSpeedKph, double maxCadence, double maxPower, double maxHr,
                                       double calories, double normalizedPower, double intensityFactor,
                                       double trainingStressScore, double nbLaps) {
    if (!fileIsOpen)
        return false;
    // The records so far, as written (the header's size and the CRC are only
    // filled in on close).
    file.flush();
    const std::streampos end = file.tellp();
    std::string bytes(static_cast<std::size_t>(end), '\0');
    file.seekg(0);
    file.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.clear();
    file.seekp(end);
    if (bytes.size() < 14)
        return false;

    // The end messages from an encoder of their own: its definitions simply
    // redefine the local message types, which FIT allows anywhere.
    std::stringstream tailStream(std::ios::in | std::ios::out | std::ios::binary);
    fit::Encode tail{fit::ProtocolVersion::V10};
    tail.Open(tailStream);
    writeEndMesgs(tail, timeNow, avgSpeedKph, avgCadence, avgPower, avgHr, maxSpeedKph, maxCadence, maxPower, maxHr,
                  calories, normalizedPower, intensityFactor, trainingStressScore, nbLaps);
    if (!tail.Close())
        return false;
    const std::string tailBytes = tailStream.str();
    const auto tailHeader = static_cast<std::size_t>(static_cast<unsigned char>(tailBytes.at(0)));
    bytes += tailBytes.substr(tailHeader, tailBytes.size() - tailHeader - 2);

    const auto header = static_cast<std::size_t>(static_cast<unsigned char>(bytes.at(0)));
    const auto dataSize = static_cast<FIT_UINT32>(bytes.size() - header);
    for (int shift = 0; shift < 4; ++shift)
        bytes[4 + static_cast<std::size_t>(shift)] = static_cast<char>((dataSize >> (8U * static_cast<unsigned>(shift))) & 0xFFU);
    if (header >= 14)
        putUint16(bytes, 12, crcOf(bytes, 12));
    bytes.append(2, '\0');
    putUint16(bytes, bytes.size() - 2, crcOf(bytes, bytes.size() - 2));

    QFile out(path);
    if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return out.write(bytes.data(), static_cast<qint64>(bytes.size())) == static_cast<qint64>(bytes.size());
}

void FitActivityCreator::writeEndMesgs(fit::Encode &encoder, double timeNow,
                                      double avgSpeedKph, double avgCadence, double avgPower, double avgHr,
                                      double maxSpeedKph, double maxCadence, double maxPower, double maxHr,
                                      double calories, double normalizedPower, double intensityFactor, double trainingStressScore,
                                      double nbLaps ) {

    if (m_simulated) {
        fit::DeviceInfoMesg sensors;
        sensors.SetTimestamp(secStartedWorkout + static_cast<qint64>(timeNow));
        sensors.SetDeviceIndex(1);
        sensors.SetManufacturer(FIT_MANUFACTURER_DEVELOPMENT);
        sensors.SetProductName(kSimulatedSensorsName);
        encoder.Write(sensors);
    }

    // --------------- SessionMesg ------------------
    fit::SessionMesg sessionMesg;
    sessionMesg.SetTimestamp(secStartedWorkout+timeNow);
    sessionMesg.SetStartTime(secStartedWorkout);
    sessionMesg.SetTotalElapsedTime(timeNow + totalTimePaused); //Total number of msec since timer started (includes pauses)
    sessionMesg.SetTotalTimerTime(timeNow); //Timer Time (excludes pauses)
    sessionMesg.SetSport(m_rowing ? FIT_SPORT_ROWING : FIT_SPORT_CYCLING);
    sessionMesg.SetSubSport(m_virtualRoute ? FIT_SUB_SPORT_VIRTUAL_ACTIVITY : FIT_SUB_SPORT_INDOOR_CYCLING);
    sessionMesg.SetMessageIndex(0);
    sessionMesg.SetFirstLapIndex(0);
    sessionMesg.SetNumLaps(nbLaps);
    sessionMesg.SetTrigger(FIT_SESSION_TRIGGER_ACTIVITY_END);


    if (m_virtualRoute && timeNow > 0) {
        sessionMesg.SetTotalDistance(m_routeDistanceM);
        sessionMesg.SetAvgSpeed(m_routeDistanceM / timeNow);
    } else if (m_deviceDistanceM && timeNow > 0) {
        sessionMesg.SetTotalDistance(*m_deviceDistanceM);
        sessionMesg.SetAvgSpeed(*m_deviceDistanceM / timeNow);
    } else if (avgSpeedKph > 0) {
        double timeHrs = timeNow/3600.0;
        double distanceM = avgSpeedKph * timeHrs *1000;
        sessionMesg.SetTotalDistance(distanceM);

        sessionMesg.SetAvgSpeed(avgSpeedKph*convertKphToMs);
        sessionMesg.SetMaxSpeed(maxSpeedKph);
    }
    if (m_totalStrokes) {
        sessionMesg.SetTotalCycles(static_cast<FIT_UINT32>(*m_totalStrokes));
        sessionMesg.SetTotalStrokes(static_cast<FIT_UINT32>(*m_totalStrokes));
    }
    if (avgCadence > 0) {
        sessionMesg.SetAvgCadence(avgCadence);
        sessionMesg.SetMaxCadence(maxCadence);
    }
    if (avgPower > 0) {
        sessionMesg.SetAvgPower(avgPower);
        sessionMesg.SetMaxPower(maxPower);
    }
    if (avgHr > 0) {
        sessionMesg.SetAvgHeartRate(avgHr);
        sessionMesg.SetMaxHeartRate(maxHr);
    }
    if (normalizedPower > 0) {
        sessionMesg.SetTotalCalories(calories);
        sessionMesg.SetNormalizedPower(normalizedPower);
        sessionMesg.SetIntensityFactor(intensityFactor);
        sessionMesg.SetTrainingStressScore(trainingStressScore);
    }


    encoder.Write(sessionMesg);


    // --------------- ActivityMesg ------------------
    fit::ActivityMesg activityMesg;
    activityMesg.SetTimestamp(secStartedWorkout+timeNow);
    activityMesg.SetTotalTimerTime(timeNow);
    activityMesg.SetNumSessions(1);  // Always 1 session (1 workout per file)
    activityMesg.SetType(0);
    activityMesg.SetEvent(FIT_EVENT_ACTIVITY);
    activityMesg.SetEventType(FIT_EVENT_TYPE_STOP);
    encoder.Write(activityMesg);


}


void FitActivityCreator::writeLapMesg(double timeStarted, double timeNow, int timePaused_msec,
                                      double avgSpeedKph, double avgCadence, double avgPower, double avgHr,
                                      double maxSpeedKph, double maxCadence, double maxPower, double maxHr,
                                      double lapCalories) {

    if (!fileIsOpen)
        return;

    double durationInterval = timeNow - timeStarted;
    double durationPause = timePaused_msec /1000.0;

    totalTimePaused += durationPause;


    if (!fileIsOpen)
        return;


    fit::LapMesg lapMesg;
    lapMesg.SetTimestamp(secStartedWorkout+timeNow);
    lapMesg.SetStartTime(secStartedWorkout + timeStarted + 1);
    lapMesg.SetTotalElapsedTime(durationInterval + durationPause ); //includes pauses
    lapMesg.SetTotalTimerTime(durationInterval);  //excludes pauses


    if (m_virtualRoute && durationInterval > 0) {
        const double lapDistanceM = m_routeDistanceM - m_routeDistanceAtLapStartM;
        lapMesg.SetTotalDistance(lapDistanceM);
        lapMesg.SetAvgSpeed(lapDistanceM / durationInterval);
        m_routeDistanceAtLapStartM = m_routeDistanceM;
    } else if (m_deviceDistanceM && durationInterval > 0) {
        const double lapDistanceM = *m_deviceDistanceM - m_deviceDistanceAtLapStartM;
        lapMesg.SetTotalDistance(lapDistanceM);
        lapMesg.SetAvgSpeed(lapDistanceM / durationInterval);
        m_deviceDistanceAtLapStartM = *m_deviceDistanceM;
    } else if (avgSpeedKph > 0) {
        double timeHrs = durationInterval/3600.0;
        double distanceM = avgSpeedKph * timeHrs *1000;
        lapMesg.SetTotalDistance(distanceM);

        lapMesg.SetAvgSpeed(avgSpeedKph*convertKphToMs);
        lapMesg.SetMaxSpeed(maxSpeedKph);
    }
    if (m_totalStrokes) {
        const auto lapStrokes = static_cast<FIT_UINT32>(*m_totalStrokes - m_strokesAtLapStart);
        lapMesg.SetTotalCycles(lapStrokes);
        lapMesg.SetTotalStrokes(lapStrokes);
        m_strokesAtLapStart = *m_totalStrokes;
    }
    if (avgCadence > 0) {
        lapMesg.SetAvgCadence(avgCadence);
        lapMesg.SetMaxCadence(maxCadence);
    }
    if (avgPower > 0) {
        lapMesg.SetAvgPower(avgPower);
        lapMesg.SetMaxPower(maxPower);
    }
    if (avgHr > 0) {
        lapMesg.SetAvgHeartRate(avgHr);
        lapMesg.SetMaxHeartRate(maxHr);
    }

    if (lapCalories > 0) {
        lapMesg.SetTotalCalories(lapCalories);
    }


    lapMesg.SetEvent(FIT_EVENT_LAP);
    lapMesg.SetEventType(FIT_EVENT_TYPE_STOP);
    lapMesg.SetIntensity(FIT_INTENSITY_ACTIVE);
    lapMesg.SetLapTrigger(FIT_LAP_TRIGGER_TIME);
    lapMesg.SetSport(m_rowing ? FIT_SPORT_ROWING : FIT_SPORT_CYCLING);
    encode.Write(lapMesg);


    //#define FIT_INTENSITY_ACTIVE                                                     ((FIT_INTENSITY)0)
    //#define FIT_INTENSITY_REST                                                       ((FIT_INTENSITY)1)
    //#define FIT_INTENSITY_WARMUP                                                     ((FIT_INTENSITY)2)
    //#define FIT_INTENSITY_COOLDOWN                                                   ((FIT_INTENSITY)3)
    //#define FIT_INTENSITY_COUNT                                                      4
    //    lapMesg.SetIntensity();
}


void FitActivityCreator::writeRecord(int timeNow,
                                     double averageHr1sec, double averageCadence1sec, double averageSpeed1sec, double averagePower1sec,
                                     double rightPedal,
                                     double saturatedHemoglobinPercent, double totalHemoglobinConc) {


    if (!fileIsOpen)
        return;

    fit::RecordMesg recordMesg;
    recordMesg.SetTimestamp(secStartedWorkout+timeNow);


    if (averageHr1sec != -1) {
        recordMesg.SetHeartRate(qRound(averageHr1sec));
    }

    if (averageCadence1sec != -1) {
        recordMesg.SetCadence(qRound(averageCadence1sec));
    }

    if (averageSpeed1sec != -1) {

        double speedms = averageSpeed1sec*convertKphToMs;
        recordMesg.SetSpeed(speedms);

        // Compute Accumulated Distance
        if (averageSpeed1sec > 0) {
            int timeSec = timeNow - timeSecLastWriteRecord;
            double timeHrs = timeSec/3600.0;
            double distanceM = averageSpeed1sec * timeHrs *1000;
            accumulatedDistance += distanceM;
            recordMesg.SetDistance(accumulatedDistance);
        }
        else {
            recordMesg.SetDistance(accumulatedDistance);
        }
        timeSecLastWriteRecord = timeNow;
    }


    if (m_deviceDistanceM)
        recordMesg.SetDistance(static_cast<FIT_FLOAT32>(*m_deviceDistanceM));

    if (m_routePoint) {
        constexpr double kSemicirclesPerDegree = 2147483648.0 / 180.0;
        recordMesg.SetPositionLat(static_cast<FIT_SINT32>(std::lround(m_routePoint->latitude * kSemicirclesPerDegree)));
        recordMesg.SetPositionLong(static_cast<FIT_SINT32>(std::lround(m_routePoint->longitude * kSemicirclesPerDegree)));
        recordMesg.SetEnhancedAltitude(static_cast<FIT_FLOAT32>(m_routePoint->altitudeM));
        recordMesg.SetDistance(static_cast<FIT_FLOAT32>(m_routePoint->distanceM));
        recordMesg.SetSpeed(static_cast<FIT_FLOAT32>(m_routePoint->speedMps));
        m_routeDistanceM = m_routePoint->distanceM;
        m_routePoint.reset();
    }

    if (averagePower1sec != -1) {
        recordMesg.SetPower(qRound(averagePower1sec));
    }

    if (rightPedal != -1) {
        recordMesg.SetLeftRightBalance(128 + rightPedal);
    }
    if (saturatedHemoglobinPercent != -1 && totalHemoglobinConc != -1) {
        recordMesg.SetSaturatedHemoglobinPercent(saturatedHemoglobinPercent);
        recordMesg.SetTotalHemoglobinConc(totalHemoglobinConc);
    }


    encode.Write(recordMesg);
}
