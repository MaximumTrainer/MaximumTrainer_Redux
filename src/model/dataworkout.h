#ifndef DATAWORKOUT_H
#define DATAWORKOUT_H

#include <QDateTime>
#include <QList>
#include <QVector>
#include <QDebug>

#include "intervaldata.h"
#include "settings.h"
#include "workout.h"
#include "fitactivitycreator.h"

class DataWorkout : public QObject
{
    Q_OBJECT


public:
    DataWorkout(Workout workout, int userftp, QObject *parent = nullptr);
    ~DataWorkout() override; // closeFitFile


    void updateData(int secReceived,
                    double hr, double cadence, double speed, double power,
                    double rightPedal,
                    double saturatedHemoglobinPercent, double totalHemoglobinConc);
    void checkUpdateMaxHr(int);
    void checkUpdateMaxCad(int);
    void checkUpdateMaxSpeed(double);
    void checkUpdateMaxPower(int);
    void updateDistance(double kmToAdd);
    /// Rowing: the rower's own meters and strokes for this workout. Once set,
    /// they replace the speed-derived distance (updateDistance is ignored).
    void setDeviceDistance(double metersThisWorkout);
    void setDeviceStrokes(qint64 strokesThisWorkout);
    double totalDistanceMeters() const { return totalMeters; }


    void changeInterval(double timeStarted, double timeNow, int timePaused_msec, bool workoutOver, bool testInterval);
    void writeEndFile(double timeNow);
    /// The ride so far as a complete FIT file at `path`; recording goes on.
    bool writeSnapshot(const QString &path, double timeNow);
    /// The file being recorded (getFitFilename() is empty until it is closed).
    QString recordingFilename() { return fitCreator.getFilename(); }
    /// From here the lap stats start over (the ride on after a finish).
    void startNewLap();
    /// \a deviceTag (e.g. the power meter's name) is appended to the file name in
    /// brackets; \a subfolder is created under the History folder.
    void initFitFile(QString username, QString nameWorkout, QDateTime timeStarted, bool rowing = false,
                     const QString &deviceTag = QString(), const QString &subfolder = QString());
    /// Off for a background recording (dual power): its samples stay off the live graphs.
    void setFeedsGraphs(bool feeds) { m_feedsGraphs = feeds; }
    void closeFitFile();
    void closeAndDeleteFitFile();
    /// A course: the FIT file follows the road (see FitActivityCreator).
    void setVirtualRoute(bool virtualRoute) { fitCreator.setVirtualRoute(virtualRoute); }
    void setSimulated(bool simulated) { fitCreator.setSimulated(simulated); }
    void setRoutePoint(const FitActivityCreator::RoutePoint &point) { fitCreator.setRoutePoint(point); }

    QString getFitFilename();


    void setStartTimeWorkout(QDateTime dt);


    // Retrive Test results
    int getFTP();
    int getLTHR();

    // Interval average accessors — valid until the next changeInterval() call
    double getAvgIntervalPower() const { return avgIntervalPower; }
    double getAvgIntervalHr()    const { return avgIntervalHr; }
    double getAvgIntervalCad()   const { return avgIntervalCad; }
    int    getNbPointsIntervalPower() const { return nbPointsIntervalPower; }


signals:
    void maxCadenceIntervalChanged(double cadence);
    void maxCadenceWorkoutChanged(double cadence);
    void avgCadenceIntervalChanged(double cadence);
    void avgCadenceWorkoutChanged(double cadence);

    void maxPowerIntervalChanged(double cadence);
    void maxPowerWorkoutChanged(double cadence);
    void avgPowerIntervalChanged(double power);
    void avgPowerWorkoutChanged(double power);

    void maxHrIntervalChanged(double cadence);
    void maxHrWorkoutChanged(double cadence);
    void avgHrIntervalChanged(double hr);
    void avgHrWorkoutChanged(double hr);

    void maxSpeedIntervalChanged(double cadence);
    void maxSpeedWorkoutChanged(double cadence);
    void avgSpeedIntervalChanged(double speed);
    void avgSpeedWorkoutChanged(double speed);


    void normalizedPowerChanged(double NP);
    void intensityFactorChanged(double IF);
    void tssChanged(double TSS);

    void caloriesWorkoutChanged(double calories);
    void totalDistanceChanged(double distanceMeters);


private :
    void hrDataReceived(double averageHr1sec);
    void cadDataReceived(double averageCadence1sec);
    void speedDataReceived(double averageSpeed1sec);
    void powerDataReceived(int secReceived, double averageCadence1sec);

    void updateWorkoutMetrics(int secReceived, double power);


    //-- helpers getPowerResultTest
    int getFTP_normal();
    int getFTP_8min();


private:
    bool m_feedsGraphs = true;
    bool m_deviceDistance = false;
    FitActivityCreator fitCreator;
    Workout workout;


    int ftp;
    QDateTime startTimeWorkout;


    /// Real-time Workout Stats calculation
    int nbPoints30SecPower;
    double totalSumExp4;
    double last30secMean;
    double nb30secMean;

    double normalizedPower;
    double intensityFactor;
    double trainingStressScore;


    // To keep lap average data
    int nbLap;
    QList<double> meanHr;
    QList<double> meanCad;
    QList<double> meanSpeed;
    QList<double> meanPower;
    // To keep lap average for test interval only
    QList<double> meanHrTest;
    QList<double> meanCadTest;
    QList<double> meanSpeedTest;
    QList<double> meanPowerTest;


    /// Hr -------------------------
    double avgIntervalHr;
    double maxIntervalHr;
    int nbPointsIntervalHr;

    double avgWorkoutHr;
    double maxWorkoutHr;
    int nbPointsWorkoutHr;


    /// Cadence -------------------------
    double avgIntervalCad;
    double maxIntervalCad;
    int nbPointsIntervalCad;

    double avgWorkoutCad;
    int maxWorkoutCad;
    int nbPointsWorkoutCad;


    /// Speed -------------------------
    double avgIntervalSpeed;
    double maxIntervalSpeed;
    int nbPointsIntervalSpeed;

    double avgWorkoutSpeed;
    int maxWorkoutSpeed;
    int nbPointsWorkoutSpeed;


    /// Power -------------------------
    double avgIntervalPower;
    double maxIntervalPower;
    int nbPointsIntervalPower;

    double avgWorkoutPower;
    int maxWorkoutPower;
    int nbPointsWorkoutPower;


    /// Calories
    double calories;
    double lapCalories;

    ///distance
    double totalMeters;


    ///Last Used Value (to fix dropouts)
    double lastHr = -1;
    double lastCadence = -1;
    double lastSpeed = -1;
    double lastPower = -1;
    double lastRightPedal = -1;
    double lastSaturatedHemoglobinPercent = -1;
    double lastTotalHemoglobinConc = -1;

    int numberTimeUsedLastHr = 0;
    int numberTimeUsedLastCadence = 0;
    int numberTimeUsedLastSpeed = 0;
    int numberTimeUsedLastPower = 0;
    int numberTimeUsedLastRightPedal = 0;
    int numberTimeUsedLastSaturatedHemoglobinPercent = 0;


};


#endif // DATAWORKOUT_H
