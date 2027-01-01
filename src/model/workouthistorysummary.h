#ifndef WORKOUTHISTORYSUMMARY_H
#define WORKOUTHISTORYSUMMARY_H

#include <QString>
#include <QDateTime>

struct WorkoutHistorySummary
{
    QString   filePath;
    QDateTime startTime;
    QString   workoutName;
    int       durationSec    = 0;
    int       avgPowerW      = 0;
    int       normalizedPower= 0;
    int       avgHrBpm       = 0;
    int       avgCadence     = 0;
    double    tss            = 0.0;
    double    totalDistanceKm= 0.0;
    double    climbM         = 0.0;   ///< metres climbed on a course; 0 without a road
    int       calories       = 0;
    int       maxHrBpm       = 0;
    int       totalStrokes   = 0;
    bool      rowing         = false; ///< session sport is rowing
    bool      simulated      = false; ///< ridden on simulated sensors
    bool      valid          = false;
};

#endif // WORKOUTHISTORYSUMMARY_H
