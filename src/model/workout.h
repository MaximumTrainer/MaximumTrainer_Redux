#ifndef WORKOUT_H
#define WORKOUT_H


#include <QString>
#include <QList>

#include "interval.h"
#include "repeatdata.h"


class Workout
{
    //http://qt-project.org/doc/qt-4.8/containers.html#assignable-data-types
public:

    enum Type
    {
        T_ENDURANCE,
        T_INTERVAL,
        T_TEMPO,
        T_TEST,
        T_OTHERS,
        T_THRESHOLD,
    };

    QString getTypeToString() const;

    /// What the workout is for. Saved in .workout files as <Activity>; files
    /// without it are cycling. Interval cadence targets are rpm for cycling
    /// and stroke rate (spm) for rowing.
    enum class Activity
    {
        Cycling,
        Rowing,
    };
    static constexpr int kRowingSpmMin = 10;
    static constexpr int kRowingSpmMax = 50;
    static QString activityToXml(Activity activity);
    static Activity activityFromXml(const QString &text);
    /// "rpm" or "spm".
    static QString cadenceUnit(Activity activity);


    enum WORKOUT_NAME
    {
        USER_MADE,

        FTP_TEST,
        FTP8min_TEST,
        MAP_TEST,

        INCLUDED_WORKOUT,
        OPEN_RIDE,
    };


    Workout();
    Workout(QString filePath, WORKOUT_NAME workout_name_enum, QList<Interval> lstIntervalSource, QList<RepeatData> lstRepeat,
            QString name, QString createdBy, QString description, QString plan, Type type);

    Workout(QString filePath, WORKOUT_NAME workout_name_enum, QList<Interval> lstInterval,
            QString name, QString createdBy, QString description, QString plan, Type type);


    void computeWorkout();
    void computeWorkoutTotalTime();

    /// update NP, IF, TSS
    void initializeArrayFTP();
    void calculateWorkoutMetrics();


    const QList<Interval> &getLstInterval() const;
    QList<Interval> getLstIntervalSource() const;
    QList<RepeatData> getLstRepeat() const;

    QString getFilePath() const;
    WORKOUT_NAME getWorkoutNameEnum() const;
    QString getName() const;
    QString getCreatedBy() const;
    QString getDescription() const;
    Type getType() const;
    QString getPlan() const;

    double getMaxPowerPourcent() const;
    QString getMaxPowerPourcentQString() const;
    int getNbInterval() const;
    Interval getInterval(int nb) const;
    QTime getDurationQTime() const;

    double getAveragePower() const;
    double getNormalizedPower() const;
    double getIntensityFactor() const;
    double getTrainingStressScore() const;


    void setFilePath(QString filePath) {
        this->filePath = std::move(filePath);
    }
    void setWorkout_name_enum(Workout::WORKOUT_NAME workout_name_enum) {
        this->workout_name_enum = workout_name_enum;
    }
    void setName(QString name) {
        this->name = std::move(name);
    }
    void setCreator(QString createdBy) {
        this->createdBy = std::move(createdBy);
    }
    void setDescription(QString description) {
        this->description = std::move(description);
    }
    void setPlan(QString plan) {
        this->plan = std::move(plan);
    }
    void setType(Type type) {
        this->type = type;
    }
    Activity getActivity() const { return activity; }
    void setActivity(Activity activity) { this->activity = activity; }
    bool hasCadenceTargets() const;

    /// The workout as the player runs it in the app's current mode. Cadence
    /// targets made for the other activity (rpm against stroke rate, or spm
    /// against pedalling) are dropped, power targets stay;
    /// \a cadenceTargetsDropped says so.
    Workout forPlayerMode(bool rowingMode, bool *cadenceTargetsDropped = nullptr) const;


private :

    QList<Interval> lstInterval;
    QList<Interval> lstIntervalSource;
    QList<RepeatData> lstRepeatData;


    QString filePath;
    WORKOUT_NAME workout_name_enum;
    QString name;
    QString createdBy;
    QString description;
    Type type;
    Activity activity = Activity::Cycling;
    QString plan;
    double maxPowerPourcent;
    QTime durationQTime;

    /// metrics related to user FTP
    double averagePower;
    double normalizedPower;
    double intensityFactor;
    double trainingStressScore;


    /// Used to calculate metrics
    QVector<double> vecFtp1sec;
    QVector<double> vecFtp30sec;

};
Q_DECLARE_METATYPE(Workout)

#endif // WORKOUT_H
