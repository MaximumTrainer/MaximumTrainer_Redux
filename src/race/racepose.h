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

/// Whether a rider tucks down for a descent: fast, downhill and the pedals
/// still; up again once slower, off the hill or pedalling, however lightly.
inline bool tucking(bool tuckedNow, bool pedalling, double speedMps, double grade, double shareOfFtp)
{
    if (pedalling)
        return false;
    if (tuckedNow)
        return speedMps > 10.5 && grade < -0.01 && shareOfFtp < 0.45;
    return speedMps > 12.5 && grade < -0.025 && shareOfFtp < 0.3;
}

/// Whether a seated rider holds the drops: riding hard and fast on the flat,
/// for a while, then back on the hoods, each rider in their own time.
inline bool inTheDrops(bool dropsNow, double speedMps, double grade, double shareOfFtp, double sec, int riderIndex)
{
    constexpr double kTurnSec = 90.0;
    constexpr double kDropsSec = 40.0;
    if (std::fmod(sec + riderIndex * 23.0, kTurnSec) >= kDropsSec || std::abs(grade) > 0.025)
        return false;
    return speedMps > (dropsNow ? 7.5 : 8.5) && shareOfFtp > (dropsNow ? 0.75 : 0.85);
}

/// A drink from the bottle: down to the cage, up to the mouth, back again.
constexpr double kDrinkSec = 5.2;

/// When it is quiet enough to drink: seated, not working hard, no steep road.
inline bool canDrink(double speedMps, double grade, double shareOfFtp)
{
    return speedMps > 4.0 && speedMps < 12.0 && std::abs(grade) < 0.03 && shareOfFtp < 0.9;
}

/// Changing gear: how far the fingers have the lever pushed in, 0..1, \a sec
/// after the shift. In at once, so the first frame after it shows the hand move,
/// then a slower release. Shifting again with the lever still in (\a from), the
/// fingers let go of it a little and push again.
constexpr double kShiftSec = 0.4;
inline double shiftPushAt(double sec, double from = 0.0)
{
    if (sec < 0.0 || sec >= kShiftSec)
        return 0.0;
    constexpr double kFirstFramePush = 0.35;
    constexpr double kInSec = 0.05, kAgainSec = 0.09, kHeldToSec = 0.15;
    if (from > kFirstFramePush && sec < kAgainSec) {
        const double share = sec / kAgainSec;
        return from + (1.0 - from) * share - 0.6 * std::sin(share * 3.14159265358979323846);
    }
    if (sec < kInSec) {
        const double left = 1.0 - sec / kInSec;
        return 1.0 - (1.0 - kFirstFramePush) * left * left;
    }
    const double share = std::min(1.0, (kShiftSec - sec) / (kShiftSec - kHeldToSec));
    return share * share * (3.0 - 2.0 * share);
}

struct Drink {
    double toCage = 0.0;    // the hand from the bar to the bottle's cage, 0..1
    double toMouth = 0.0;   // on from the cage to the mouth, 0..1
    double tipBack = 0.0;   // head and bottle tipped back, 0..1
    bool holding = false;   // the bottle is in the hand, not in its cage
    double splashSec = -1.0;   // since the last drops flew off, or none
};

inline Drink drinkAt(double sec)
{
    auto rise = [sec](double from, double to) {
        const double share = std::clamp((sec - from) / (to - from), 0.0, 1.0);
        return share * share * (3.0 - 2.0 * share);
    };
    Drink drink;
    drink.toCage = rise(0.0, 0.7) - rise(4.4, kDrinkSec);
    drink.toMouth = rise(0.8, 1.6) - rise(3.5, 4.3);
    drink.tipBack = rise(1.5, 1.9) - rise(3.1, 3.5);
    drink.holding = sec > 0.75 && sec < 4.35;
    constexpr double kSplashFromSec = 3.1, kSplashSec = 0.75;
    if (sec >= kSplashFromSec && sec < kSplashFromSec + kSplashSec)
        drink.splashSec = sec - kSplashFromSec;
    return drink;
}

/// An arm up to the others: a fist pumped to encourage them, or a wave goodbye.
enum class Gesture { None, Fist, Wave };
constexpr double kFistSec = 2.9;
constexpr double kWaveSec = 3.4;

struct ArmUp {
    Gesture gesture = Gesture::None;
    double raised = 0.0;   // the hand from the bar to beside the head, 0..1
    double pump = 0.0;     // the fist higher yet, 0..1
    double swing = 0.0;    // the open hand from side to side, -1..1
};

inline ArmUp armUpAt(Gesture gesture, double sec)
{
    const double lasts = gesture == Gesture::Wave ? kWaveSec : kFistSec;
    if (gesture == Gesture::None || sec < 0.0 || sec >= lasts)
        return {};
    auto rise = [sec](double from, double to) {
        const double share = std::clamp((sec - from) / (to - from), 0.0, 1.0);
        return share * share * (3.0 - 2.0 * share);
    };
    constexpr double kTurn = 2.0 * 3.14159265358979323846;
    constexpr double kUpSec = 0.45;
    ArmUp arm;
    arm.gesture = gesture;
    arm.raised = rise(0.0, kUpSec) - rise(lasts - 0.5, lasts);
    const double going = rise(kUpSec - 0.1, kUpSec + 0.15) - rise(lasts - 0.65, lasts - 0.4);
    if (gesture == Gesture::Fist)
        arm.pump = going * (0.5 - 0.5 * std::cos(kTurn * 1.7 * (sec - kUpSec)));
    else
        arm.swing = going * std::sin(kTurn * 1.5 * (sec - kUpSec));
    return arm;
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
