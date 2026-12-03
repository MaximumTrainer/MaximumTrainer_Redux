#ifndef RACEPOSE_H
#define RACEPOSE_H

namespace RacePose {

constexpr int kStandBelowRpm = 65;
constexpr int kSitAboveRpm = 70;
/// No cadence reading for this long: the sensor stopped sending.
constexpr double kStaleCadenceSec = 5.0;

/// Whether you ride out of the saddle this frame: you stand up below
/// 65 rpm and sit again above 70 rpm; you always sit once the cadence is
/// gone or stale, you stop pedalling, or you have finished.
inline bool youStanding(bool standingNow, int cadenceRpm, double cadenceAgeSec, bool pedalling, bool finished)
{
    if (finished || !pedalling || cadenceRpm <= 0 || cadenceAgeSec > kStaleCadenceSec)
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
        return 105;
    case Effort::Climbing:
        return 68;
    case Effort::Seated:
        break;
    }
    return 82 + (riderIndex * 7) % 11;
}

} // namespace RacePose

#endif // RACEPOSE_H
