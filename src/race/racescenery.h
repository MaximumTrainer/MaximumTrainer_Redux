#ifndef RACESCENERY_H
#define RACESCENERY_H

#include <QPointF>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <limits>

namespace RaceScenery {

/// Shortest distance (m) from \a point to the polyline \a route (map metres).
/// Used to keep trees and posts off every stretch of road, including the
/// other legs of a hairpin.
inline double distanceToRoute(const QVector<QPointF> &route, const QPointF &point)
{
    double best = std::numeric_limits<double>::max();
    for (qsizetype index = 1; index < route.size(); ++index) {
        const QPointF a = route.at(index - 1);
        const QPointF ab = route.at(index) - a;
        const double lengthSq = ab.x() * ab.x() + ab.y() * ab.y();
        const double t = lengthSq > 0.0
            ? std::clamp(((point.x() - a.x()) * ab.x() + (point.y() - a.y()) * ab.y()) / lengthSq, 0.0, 1.0)
            : 0.0;
        const QPointF nearest = a + ab * t;
        best = std::min(best, std::hypot(point.x() - nearest.x(), point.y() - nearest.y()));
    }
    return best;
}

} // namespace RaceScenery

#endif // RACESCENERY_H
