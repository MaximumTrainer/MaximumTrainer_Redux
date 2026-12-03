#ifndef RACEPOSE_H
#define RACEPOSE_H

namespace RacePose {

constexpr int kStandBelowRpm = 65;
constexpr int kSitAboveRpm = 70;
/// A cadence that has not moved for this long is a sensor that stopped
/// sending, not a rider still grinding at that cadence.
constexpr double kStaleCadenceSec = 5.0;

/// Whether you ride out of the saddle this frame: you stand up below
/// 65 rpm and sit again above 70 rpm; you always sit once the cadence is
/// gone or stale, you stop pedalling, or you have finished.
inline bool youStanding(bool standingNow, int cadenceRpm, double cadenceUnchangedSec, bool pedalling, bool finished)
{
    if (finished || !pedalling || cadenceRpm <= 0 || cadenceUnchangedSec > kStaleCadenceSec)
        return false;
    if (cadenceRpm < kStandBelowRpm)
        return true;
    if (cadenceRpm > kSitAboveRpm)
        return false;
    return standingNow;
}

} // namespace RacePose

#endif // RACEPOSE_H
