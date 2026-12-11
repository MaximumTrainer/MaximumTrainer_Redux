#ifndef ROWINGPHYSICS_H
#define ROWINGPHYSICS_H

#include <algorithm>
#include <cmath>

/*
 * Power -> speed for a boat on still water:
 *
 *     F_drag = k*v^2,   a = (P/v - F_drag) / m
 *
 * k is Concept2's: an ergometer shows the pace of a boat needing
 * P = 2.80 * v^3 watts, so a rower's pace on the water here is the pace
 * their machine shows them.
 */
namespace RowingPhysics {

constexpr double kDragFactor = 2.80;      // W per (m/s)^3
constexpr double kSingleScullKg = 14.0;   // a racing single, with its oars
constexpr double kStandstillMps = 0.5;    // floor for P/v at rest

/// The speed held at \a watts, once the boat has got going.
inline double steadySpeed(double watts)
{
    return watts > 0.0 ? std::cbrt(watts / kDragFactor) : 0.0;
}

/// The watts that hold \a vMps.
inline double steadyPower(double vMps)
{
    return kDragFactor * vMps * vMps * vMps;
}

/// The boat's speed after \a dtSec at \a powerW (a boat glides on without
/// power, slowed by the water only).
inline double stepSpeed(double vMps, double powerW, double massKg, double dtSec)
{
    const double v = std::max(vMps, kStandstillMps);
    const double accel = (std::max(0.0, powerW) / v - kDragFactor * vMps * vMps) / massKg;
    return std::max(0.0, vMps + accel * dtSec);
}

/// The watts behind a change of speed over \a dtSec (the inverse of stepSpeed).
inline double powerForStep(double vMps, double nextMps, double massKg, double dtSec)
{
    const double v = std::max(vMps, kStandstillMps);
    return std::max(0.0, steadyPower(v) + massKg * (nextMps - vMps) / dtSec * v);
}

/// Seconds per 500 m at \a vMps, the pace rowers read; 0 at a standstill.
inline double paceSecPer500(double vMps)
{
    return vMps > 0.05 ? 500.0 / vMps : 0.0;
}

} // namespace RowingPhysics

#endif // ROWINGPHYSICS_H
