#include "raceweather.h"

#include <QtGlobal>

#include <algorithm>

namespace RaceWeather {

namespace {

constexpr double kGreyCover = 0.85;
constexpr double kShowerChance = 0.25;
constexpr double kMountainShowerChance = 0.45;
constexpr double kShortestShowerM = 1500.0;
constexpr double kLongestShowerM = 5000.0;
constexpr double kLongestShowerShare = 0.35;   // of the ride
constexpr double kShortestRideM = 3000.0;      // too short a ride for a shower to come and go
// The sky greys well before the rain and clears slowly after it; the drops
// come and go over a few hundred metres; the road takes a while to soak
// and longer to dry.
constexpr double kCloudsInM = 900.0;
constexpr double kCloudsOutM = 1200.0;
constexpr double kRainInM = 250.0;
constexpr double kRainOutM = 300.0;
constexpr double kSoakM = 400.0;
constexpr double kDryM = 2000.0;

// The same number for the same course on the same day.
quint32 seedFor(const QString &courseId, const QDate &day, quint32 salt)
{
    quint32 seed = 2166136261U ^ static_cast<quint32>(day.toJulianDay());
    for (const QChar letter : courseId)
        seed = (seed ^ letter.unicode()) * 16777619U;
    if (salt != 0) {
        seed = (seed ^ salt) * 16777619U;
        seed ^= seed >> 15;
        seed *= 2246822519U;
        seed ^= seed >> 13;
    }
    return seed;
}

double rollOf(quint32 seed)
{
    return static_cast<double>(seed % 1000U) / 1000.0;
}

QString forcedOr(const QString &choice)
{
    return qEnvironmentVariableIsSet("MT_RACE_WEATHER") ? qEnvironmentVariable("MT_RACE_WEATHER") : choice;
}

// 0 before \a from, 1 after \a to, smooth between.
double ramp(double distanceM, double from, double to)
{
    const double share = std::clamp((distanceM - from) / (to - from), 0.0, 1.0);
    return share * share * (3.0 - 2.0 * share);
}

} // namespace

Kind kindOn(const QString &courseId, const QString &choice, const QDate &day)
{
    const QString forced = forcedOr(choice);
    if (forced == QLatin1String("fair") || forced == QLatin1String("shower"))
        return Kind::Fair;
    if (forced == QLatin1String("grey"))
        return Kind::Grey;
    if (forced == QLatin1String("rain"))
        return Kind::Rain;
    const double roll = rollOf(seedFor(courseId, day, 0));
    return roll < 0.72 ? Kind::Fair : roll < 0.9 ? Kind::Grey : Kind::Rain;
}

std::optional<Shower> showerOn(const QString &courseId, const QString &choice, double rideLengthM, bool mountains,
                               const QDate &day)
{
    const QString forced = forcedOr(choice);
    const bool force = forced == QLatin1String("shower");
    const bool random = forced.isEmpty() || forced == QLatin1String("random");
    if ((!force && !random) || rideLengthM < kShortestRideM)
        return std::nullopt;
    if (!force) {
        if (kindOn(courseId, choice, day) == Kind::Rain)
            return std::nullopt;
        if (rollOf(seedFor(courseId, day, 1)) >= (mountains ? kMountainShowerChance : kShowerChance))
            return std::nullopt;
    }
    const double lengthM = std::min(kShortestShowerM + rollOf(seedFor(courseId, day, 2)) * (kLongestShowerM - kShortestShowerM),
                                    kLongestShowerShare * rideLengthM);
    // Somewhere from a fifth of the way in, done by four fifths.
    const double earliest = 0.2 * rideLengthM;
    const double latest = std::max(earliest, 0.8 * rideLengthM - lengthM);
    const double startM = earliest + rollOf(seedFor(courseId, day, 3)) * (latest - earliest);
    return Shower{startM, startM + lengthM};
}

State stateAt(Kind kind, const std::optional<Shower> &shower, double distanceM)
{
    State state;
    state.grey = kind == Kind::Fair ? 0.0 : kind == Kind::Grey ? kGreyCover : 1.0;
    state.rain = kind == Kind::Rain ? 1.0 : 0.0;
    state.wet = state.rain;
    if (!shower || kind == Kind::Rain)
        return state;
    const double clouds = ramp(distanceM, shower->startM - kCloudsInM, shower->startM)
        * (1.0 - ramp(distanceM, shower->endM, shower->endM + kCloudsOutM));
    const double rain = ramp(distanceM, shower->startM - kRainInM, shower->startM)
        * (1.0 - ramp(distanceM, shower->endM, shower->endM + kRainOutM));
    const double wet = ramp(distanceM, shower->startM - kRainInM, shower->startM + kSoakM)
        * (1.0 - ramp(distanceM, shower->endM, shower->endM + kDryM));
    state.grey = std::max(state.grey, clouds);
    state.rain = rain;
    state.wet = wet;
    return state;
}

} // namespace RaceWeather
