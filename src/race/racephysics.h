#ifndef RACEPHYSICS_H
#define RACEPHYSICS_H

#include "cyclingphysics.h"

#include <QVector>

#include <algorithm>
#include <functional>
#include <cmath>

/*
 * Power -> speed on a graded road with drafting:
 *
 *     F_resist = m*g*(Crr*cos(theta) + sin(theta)) + 1/2*rho*CdA*(1 - draft)*v^2
 *     a        = (P/v - F_resist) / m
 *
 * draft is the fraction of air drag a rider saves by sitting behind others.
 */
namespace RacePhysics {

// One wheel at ~1 m: 38 % less drag (Belloli et al. 2016, pedalling riders in a
// wind tunnel; Kyle 1979, coast-down). Sheltered in a group of three or four:
// about 60 %, deep in a peloton over 90 % (Blocken et al.). How it fades out to 10 m is our choice.
constexpr double kMaxDraftReduction = 0.70;   // only a big pack gets here
constexpr double kWheelDraftReduction = 0.38;
constexpr double kDraftRangeM = 10.0;
constexpr double kExtraRiderBonus = 0.07;       // each further rider ahead, at full strength

/// Flemish cobbles roll nearly twice as hard as asphalt: some 25 W more at
/// 30 km/h. An estimate; tests on cobbles vary widely with the stones and the tyres.
constexpr double kCobblesCrr = 0.009;

/// A rider's CdA from their weight, given the CdA of a 75 kg rider in the
/// same position. Frontal area grows with body size, about mass^0.425 at a
/// given height; cdaForHeight() adds the height. So a light rider pushes less air than a heavy one and can
/// hold their wheel at the same W/kg, as on the road.
constexpr double kReferenceRiderKg = 75.0;
inline double cdaForWeight(double referenceCda, double riderKg)
{
    return referenceCda * std::pow(std::clamp(riderKg, 40.0, 150.0) / kReferenceRiderKg, 0.425);
}

/// The same for a rider's height: at one weight a taller body is a bigger one,
/// by height^0.725, as body surface grows (Du Bois). Unknown (0): 1.75 m.
constexpr double kReferenceRiderCm = 175.0;
inline double cdaForHeight(double referenceCda, double riderCm)
{
    return riderCm > 0.0 ? referenceCda * std::pow(std::clamp(riderCm, 120.0, 220.0) / kReferenceRiderCm, 0.725) : referenceCda;
}

inline double stepSpeed(double vMps, double powerW, double massKg, double cda,
                        double grade, double draftReduction, double dtSec,
                        double crr = CyclingPhysics::kCrr)
{
    using namespace CyclingPhysics;
    const double v = (vMps < 0.5) ? 0.5 : vMps;   // floor avoids P/v blow-up at rest
    const double theta = std::atan(grade);
    const double fGravityRolling = massKg * kGravity * (crr * std::cos(theta) + std::sin(theta));
    const double fAir = 0.5 * kAirDensity * cda * (1.0 - draftReduction) * v * v;
    const double accel = (powerW / v - fGravityRolling - fAir) / massKg;
    const double next = vMps + accel * dtSec;
    return next < 0.0 ? 0.0 : next;
}

/// The watts needed to hold \a vMps on this road (negative when coasting
/// would already be faster).
inline double steadyPower(double vMps, double massKg, double cda, double grade, double draftReduction,
                          double crr = CyclingPhysics::kCrr)
{
    using namespace CyclingPhysics;
    const double theta = std::atan(grade);
    return vMps * (massKg * kGravity * (crr * std::cos(theta) + std::sin(theta))
                   + 0.5 * kAirDensity * cda * (1.0 - draftReduction) * vMps * vMps);
}

/// The watts behind a change of speed over \a dtSec (the inverse of stepSpeed);
/// 0 when the rider is coasting or braking.
inline double powerForStep(double vMps, double nextMps, double massKg, double cda, double grade,
                           double draftReduction, double dtSec, double crr = CyclingPhysics::kCrr)
{
    const double watts = steadyPower(std::max(vMps, 0.5), massKg, cda, grade, draftReduction, crr)
        + massKg * (nextMps - vMps) / dtSec * std::max(vMps, 0.5);
    return std::max(0.0, watts);
}

/// How much of the draft a wheel \a gapM ahead gives: all of it at 1 m or
/// closer, fading in a straight line to none at 10 m.
inline double draftFade(double gapM)
{
    if (gapM <= 0.0 || gapM > kDraftRangeM)
        return 0.0;
    return gapM <= 1.0 ? 1.0 : 1.0 - (gapM - 1.0) / (kDraftRangeM - 1.0);
}

/// How much of a wheel's draft reaches a rider \a sidewaysM to one side of
/// it: all of it right behind, a little once the two are a shoulder apart
/// (the bunch around you still breaks the wind), none from further out.
constexpr double kFullShelterSidewaysM = 0.3;
constexpr double kNoShelterSidewaysM = 0.9;
constexpr double kBunchShelterSidewaysM = 1.6;
constexpr double kBunchShelter = 0.3;
inline double sideFade(double sidewaysM)
{
    const double off = std::abs(sidewaysM);
    if (off <= kFullShelterSidewaysM)
        return 1.0;
    if (off <= kNoShelterSidewaysM)
        return 1.0 - (1.0 - kBunchShelter) * (off - kFullShelterSidewaysM) / (kNoShelterSidewaysM - kFullShelterSidewaysM);
    return std::max(0.0, kBunchShelter * (1.0 - (off - kNoShelterSidewaysM) / (kBunchShelterSidewaysM - kNoShelterSidewaysM)));
}

/// Air-drag reduction from the riders ahead, each given as the share of a
/// full wheel's draft it passes back (draftFade times sideFade). The best
/// gives up to 38 %, each further one adds up to 7 %; capped at 70 %.
inline double draftFromShelters(QVector<double> fades)
{
    fades.erase(std::remove_if(fades.begin(), fades.end(), [](double fade) { return fade <= 0.0; }), fades.end());
    if (fades.isEmpty())
        return 0.0;
    std::sort(fades.begin(), fades.end(), std::greater<>());
    double reduction = kWheelDraftReduction * fades.constFirst();
    for (qsizetype index = 1; index < fades.size(); ++index)
        reduction += kExtraRiderBonus * fades.at(index);
    return std::min(kMaxDraftReduction, reduction);
}

/// What a rider close behind gives the one in front: their high pressure fills the low pressure
/// at the front rider's back. Up to about 2.5 % less drag with the wheels nearly touching, gone
/// a metre apart (Blocken et al. 2013, "CFD simulations of the aerodynamic drag of two drafting
/// cyclists"). \a wheelGapM is from the front rider's back wheel to the other's front wheel.
constexpr double kFrontRiderReduction = 0.025;
inline double frontRiderReduction(double wheelGapM)
{
    return kFrontRiderReduction * std::clamp(1.0 - wheelGapM, 0.0, 1.0);
}

/// Air-drag reduction for a rider right behind riders \a gapsAheadM ahead
/// (in line): the closest wheel gives up to 38 % (at 1 m or closer, none at
/// 10 m), each further rider up to 7 %, so a line in front shelters you more.
inline double draftReduction(const QVector<double> &gapsAheadM)
{
    QVector<double> fades;
    for (const double gap : gapsAheadM)
        fades.append(draftFade(gap));
    return draftFromShelters(fades);
}

/// The power saved by drafting, as a share of the power needed to ride at
/// \a vMps without it. This is what riders see ("saving 24 %"): large on the
/// flat, small on a climb where air drag matters less. Gravity helping on a
/// descent is left out of the total, so the saving never exceeds the drag
/// reduction itself.
inline double powerSaving(double vMps, double massKg, double cda, double grade, double draftReduction,
                          double crr = CyclingPhysics::kCrr)
{
    using namespace CyclingPhysics;
    if (vMps <= 0.0 || draftReduction <= 0.0)
        return 0.0;
    const double theta = std::atan(grade);
    const double pAir = 0.5 * kAirDensity * cda * vMps * vMps * vMps;
    const double pRolling = massKg * kGravity * crr * std::cos(theta) * vMps;
    const double pClimbing = std::max(0.0, massKg * kGravity * std::sin(theta) * vMps);
    return draftReduction * pAir / (pAir + pRolling + pClimbing);
}

} // namespace RacePhysics

#endif // RACEPHYSICS_H
