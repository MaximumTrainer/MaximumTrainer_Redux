#ifndef WORKOUTPROFILE_H
#define WORKOUTPROFILE_H

#include <QPixmap>
#include <QRectF>
#include <QVector>

class QPainter;
class Workout;

/// A workout drawn as zone-coloured blocks, one per interval: width is its
/// duration, height its % of FTP (ramps slope). Used where the workout is a
/// small picture: the workout list and the course workout card.
namespace WorkoutProfile {

/// Height of the drawing in fraction of FTP, so rows of a list share a scale
/// and an endurance ride looks low next to a VO2 session.
double scaleTopFtp(const Workout &workout);

/// \a progress (0..1) marks how far through the workout the rider is; negative
/// draws no marker.
void paint(QPainter *painter, const QRectF &rect, const Workout &workout, const QVector<int> &zoneBounds,
           double progress = -1.0);

/// paint() into a cached pixmap of \a size (logical pixels).
QPixmap pixmap(const Workout &workout, const QVector<int> &zoneBounds, const QSize &size, qreal devicePixelRatio);

} // namespace WorkoutProfile

#endif // WORKOUTPROFILE_H
