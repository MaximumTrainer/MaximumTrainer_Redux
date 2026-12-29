#ifndef RACEPOSE_H
#define RACEPOSE_H

#include <algorithm>
#include <cmath>

namespace RacePose {

constexpr int kStandBelowRpm = 65;
constexpr int kSitAboveRpm = 70;
/// No cadence reading for this long: the sensor stopped sending.
constexpr double kStaleCadenceSec = 5.0;
/// On a climb this steep a slow cadence means out of the saddle; on the flat
/// or downhill it does only with real power behind it (pushing a big gear),
/// otherwise it is easing off or coasting (a trainer's cadence winds down).
constexpr double kStandFromGrade = 0.03;
constexpr double kStandOnTheFlatShareOfFtp = 0.9;
constexpr double kSitDownhillFromGrade = -0.02;   // descending fast, you stay seated whatever the power

/// Whether you ride out of the saddle this frame: on a climb, or on the flat
/// pushing at least 90 % of your FTP, you stand up below 65 rpm and sit
/// again above 70 rpm; you always sit once the cadence is gone or stale, you
/// stop pedalling, or you have finished. \a shareOfFtp is your power over
/// your FTP (0 when unknown).
inline bool youStanding(bool standingNow, int cadenceRpm, double cadenceAgeSec, bool pedalling, bool finished,
                        double grade, double shareOfFtp = 0.0)
{
    if (finished || !pedalling || cadenceRpm <= 0 || cadenceAgeSec > kStaleCadenceSec)
        return false;
    if (grade < kStandFromGrade && (shareOfFtp < kStandOnTheFlatShareOfFtp || grade < kSitDownhillFromGrade))
        return false;
    if (cadenceRpm < kStandBelowRpm)
        return true;
    if (cadenceRpm > kSitAboveRpm)
        return false;
    return standingNow;
}

enum class Effort { Seated, Climbing, Sprinting };

/// The cadence a rider without a sensor is drawn turning: each bot its own
/// steady 82-92 rpm, slower out of the saddle on a climb, faster in a
/// sprint, and still while freewheeling.
inline int botCadenceRpm(int riderIndex, bool pedalling, Effort effort)
{
    if (!pedalling)
        return 0;
    switch (effort) {
    case Effort::Sprinting:
        return 118;
    case Effort::Climbing:
        return 74;
    case Effort::Seated:
        break;
    }
    return 82 + (riderIndex * 7) % 11;
}

/// How hard a rider works, 0 easy to 1 well over their FTP: how much the
/// upper body moves with it.
inline double effortFor(double shareOfFtp)
{
    return std::clamp((shareOfFtp - 0.5) / 0.7, 0.0, 1.0);
}

/// Bike and body answer the pedals a little late: they lean furthest with the
/// foot near the bottom of its stroke, not as it pushes past level.
constexpr double kBodyLagRad = 0.9;

/// How the seated body moves with the pedals, metres. \a drive is 1 with the
/// right leg down, -1 with the left. Back, shoulders and head lean as one
/// from the hips: the head, further from them, moves a touch more.
struct PedalSway {
    double hipDropM = 0.0;        // the pushing side's hip down, the other's up
    double shouldersAcrossM = 0.0;
    double headAcrossM = 0.0;
    double upperDownM = 0.0;      // shoulders and head, a little on each push
};

inline PedalSway pedalSway(double drive, double effort)
{
    const double shouldersM = (0.004 + 0.009 * effort) * drive;
    return {(0.006 + 0.008 * effort) * drive, shouldersM, 1.2 * shouldersM, (0.001 + 0.004 * effort) * (2.0 * drive * drive - 1.0)};
}

/// What cobbles do to bike and rider, metres. The wheels jump from stone to
/// stone; the legs, back and arms soak that up, so shoulders and head only
/// bob, slower and together.
struct CobbleJolt {
    double backWheelM = 0.0;
    double frontWheelM = 0.0;
    double bikeRollRad = 0.0;
    double hipsM = 0.0;
    double shouldersM = 0.0;
    double headM = 0.0;
};

inline CobbleJolt cobbleJolt(double sec, double speedMps, int riderIndex)
{
    constexpr double kTurn = 2.0 * 3.14159265358979323846;
    const double shake = std::clamp(speedMps / 8.0, 0.0, 1.0);
    const double beat = sec * kTurn + riderIndex * 1.3;
    // Never below the road: the tyres only leave it upwards.
    auto wheel = [&](double at) { return shake * 0.006 * (1.0 + 0.6 * std::sin(at * 9.0) + 0.4 * std::sin(at * 13.7)); };
    auto body = [&](double at) { return shake * (0.65 * std::sin(at * 2.3) + 0.35 * std::sin(at * 3.7)); };
    CobbleJolt jolt;
    jolt.backWheelM = wheel(beat);
    jolt.frontWheelM = wheel(beat + 1.9);
    jolt.bikeRollRad = shake * 0.009 * (std::sin(beat * 7.3) + 0.5 * std::sin(beat * 11.1));
    jolt.hipsM = 0.4 * jolt.backWheelM + 0.004 * body(beat);
    jolt.shouldersM = 0.1 * jolt.frontWheelM + 0.010 * body(beat - 0.1);
    jolt.headM = 0.010 * body(beat - 0.1);
    return jolt;
}

} // namespace RacePose

#endif // RACEPOSE_H
