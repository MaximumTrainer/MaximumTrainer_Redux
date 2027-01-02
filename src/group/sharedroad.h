#ifndef SHAREDROAD_H
#define SHAREDROAD_H

#include <QList>

#include <algorithm>
#include <cmath>
#include <optional>

/// Today's ride with both: people on a workout, kept together as one group at one place, and free
/// riders each at their own. Everyone is counted on the lap they share, so nobody is ever further
/// than half a lap away, however long they have been riding.
namespace SharedRoad {

inline constexpr double kChaseM = 300.0;     ///< behind the nearest rider, when nobody is near the start
inline constexpr double kNearStartM = 1000.0;

/// \a apartM of road, the short way round a lap.
inline double onLap(double apartM, double lapM)
{
    return lapM > 0.0 ? std::remainder(apartM, lapM) : apartM;
}

/// Where a free rider sets off with \a othersM on the road: the start line, unless everyone is too
/// far from it to meet; then a little behind the first rider up the road (nullopt: the line).
inline std::optional<double> startM(const QList<double> &othersM, double lapM)
{
    double nearestM = lapM;
    for (const double other : othersM) {
        if (std::abs(onLap(other, lapM)) <= kNearStartM)
            return std::nullopt;
        nearestM = std::min(nearestM, other - std::floor(other / lapM) * lapM);
    }
    return nearestM < lapM ? std::optional(nearestM - kChaseM) : std::nullopt;
}

} // namespace SharedRoad

#endif // SHAREDROAD_H
