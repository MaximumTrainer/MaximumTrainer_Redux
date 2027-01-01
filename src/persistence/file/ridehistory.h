#ifndef RIDEHISTORY_H
#define RIDEHISTORY_H

#include <QList>
#include <QString>

#include "workouthistorysummary.h"

/// The saved rides. Each file is decoded once: its summary is kept in a small
/// cache, so reading the history again only decodes new or changed rides.
namespace RideHistory {

/// Every .fit file of \a folder, by name; ones that are not a ride have valid == false.
/// Can be called from any thread, with \a cachePath worked out on the main one.
QList<WorkoutHistorySummary> read(const QString &folder, const QString &cachePath);

/// The signed-in rider's.
QString cacheFilePath();

} // namespace RideHistory

#endif // RIDEHISTORY_H
