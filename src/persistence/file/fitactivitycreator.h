#ifndef FITACTIVITYCREATOR_H
#define FITACTIVITYCREATOR_H


#include <QString>
#include <QDateTime>

#include <optional>

#include "fit_encode.hpp"
#include <fstream>

#include <iostream>


class FitActivityCreator
{

public:
    FitActivityCreator();


    QString getFilename() {
        return fileName;
    }
    bool getFileIsComplete() {
        return fileIsComplete;
    }


    void initialize_FIT_File(QString username, QString name, QDateTime startTimeWorkout, bool rowing = false,
                             const QString &deviceTag = QString(), const QString &subfolder = QString());
    void close_FIT_File();
    void writeEndFile(double timeNow,
                      double avgIntervalSpeedKph, double avgCadence, double avgPower, double avgHr,
                      double maxSpeedKph, double maxCadence, double maxPower, double maxHr,
                      double calories, double normalizedPower, double intensityFactor, double trainingStressScore,
                      double nbLaps);

    void writeLapMesg(double timeStarted, double timeNow, int timePaused_msec,
                      double avgIntervalSpeedKph, double avgCadence, double avgPower, double avgHr,
                      double maxSpeedKph, double maxCadence, double maxPower, double maxHr,
                      double lapCalories);
    void writeRecord(int timeNow,
                     double averageHr1sec, double averageCadence1sec, double averageSpeed1sec, double averagePower1sec,
                     double rightPedal,
                     double saturatedHemoglobinPercent, double totalHemoglobinConc);


    void closeAndDeleteFile();
    /// A complete copy of the file so far, ended as writeEndFile() would end
    /// it, written to `path`; this file stays open and keeps recording.
    bool writeSnapshot(const QString &path, double timeNow,
                       double avgSpeedKph, double avgCadence, double avgPower, double avgHr,
                       double maxSpeedKph, double maxCadence, double maxPower, double maxHr,
                       double calories, double normalizedPower, double intensityFactor, double trainingStressScore,
                       double nbLaps);

    /// A ride on a real road (a course): records carry its position, and the
    /// session is a virtual ride whose distance is the road ridden.
    void setVirtualRoute(bool virtualRoute) { m_virtualRoute = virtualRoute; }
    /// Ridden on simulated sensors: the file says so (see kSimulatedSensorsName).
    void setSimulated(bool simulated) { m_simulated = simulated; }
    /// The device name that marks such a ride.
    static constexpr const wchar_t *kSimulatedSensorsName = L"Simulated sensors";
    /// Where the rider is on the road; the next record carries it, and its
    /// distance and speed in place of the speed sensor's.
    struct RoutePoint {
        double latitude = 0.0;
        double longitude = 0.0;
        double altitudeM = 0.0;
        double distanceM = 0.0;
        double speedMps = 0.0;
    };
    void setRoutePoint(const RoutePoint &point) { m_routePoint = point; }
    /// A rower's own meters and strokes for this workout so far: from here
    /// records, laps and the session carry them in place of the distance
    /// derived from speed.
    void setDeviceDistance(double meters) { m_deviceDistanceM = meters; }
    void setTotalStrokes(qint64 strokes) { m_totalStrokes = strokes; }


private :
    void writeEndMesgs(fit::Encode &encoder, double timeNow,
                       double avgSpeedKph, double avgCadence, double avgPower, double avgHr,
                       double maxSpeedKph, double maxCadence, double maxPower, double maxHr,
                       double calories, double normalizedPower, double intensityFactor, double trainingStressScore,
                       double nbLaps);
    bool m_rowing = false; ///< Rowing (Beta): FIT sport for session/lap
    bool m_virtualRoute = false;
    bool m_simulated = false;
    std::optional<RoutePoint> m_routePoint;
    double m_routeDistanceM = 0.0;            // the last distance written on the road
    double m_routeDistanceAtLapStartM = 0.0;
    std::optional<double> m_deviceDistanceM;
    double m_deviceDistanceAtLapStartM = 0.0;
    std::optional<qint64> m_totalStrokes;
    qint64 m_strokesAtLapStart = 0;
    QString generateFileName(QString username, QString name, QDateTime startTimeWorkout,
                             const QString &deviceTag, const QString &subfolder);


private :
    QString fileName;
    bool fileIsComplete;
    bool fileIsOpen;


    fit::Encode encode{fit::ProtocolVersion::V10};
    std::fstream file;

    int timeSecLastWriteRecord;
    double accumulatedDistance;
    double totalTimePaused;
    qint64 secStartedWorkout;

    double convertKphToMs;
};

#endif // FITACTIVITYCREATOR_H
