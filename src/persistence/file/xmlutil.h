#ifndef XMLUTIL_H
#define XMLUTIL_H

#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <workout.h>
#include <interval.h>
#include "repeatwidget.h"
#include "account.h"
#include "settings.h"
#include "trackpoint.h"



class XmlUtil: public QObject
{
    Q_OBJECT

public:
    XmlUtil(QObject *parent = nullptr);


    QList<Workout> parseWorkoutLstPath(QStringList lstPath, Workout::WORKOUT_NAME workoutType);


    static bool createWorkoutXml(Workout workout, QString destinationPath);


    QString parseFileNameFromPath(QString filePath);


    // Workouts from ressource
    QList<Workout> getLstWorkoutFtpKickstart();
    QList<Workout> getLstWorkoutPolarized3x();
    QList<Workout> getLstWorkoutVo2ShockBlock();
    QList<Workout> getLstWorkoutBaseCamp();
    QList<Workout> getLstWorkoutLunchCrunch();
    /// Rowing (Beta): the bundled rowing plan (activity = rowing, spm targets).
    QList<Workout> getLstWorkoutRowBase();
    QList<Workout> getLstWorkoutHeartRateBase();


    QList<Workout> getLstUserWorkout();


    //parse .save file and load data in Settings and Account
    static void parseLocalSaveFile(Account *account);

    //Save data from Settings and Account to .save file
    static bool saveLocalSaveFile(Account *account);



    Workout parseSingleWorkoutXml(QString filePath);
    Interval parseInterval(QXmlStreamReader&);
    RepeatData parseRepeat(QXmlStreamReader&);


    Trackpoint parseTrackpoint(QXmlStreamReader&);



signals:
    void workoutListIsReady();




};

#endif // XMLUTIL_H
