#ifndef RACEPOSE_H
#define RACEPOSE_H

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

} // namespace RacePose

#endif // RACEPOSE_H
