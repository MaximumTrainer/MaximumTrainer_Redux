#pragma once

#include <QDate>
#include <QString>

#include <optional>

/// The weather on a course ride. With Random on the Courses page each course
/// has its own weather for the day, fair, grey or rainy, and some fair or
/// grey days bring one passing shower somewhere along the ride (more often
/// in the mountains); a weather picked by name holds for the whole ride.
namespace RaceWeather {

enum class Kind { Fair, Grey, Rain };

/// One frame's weather, each 0..1.
struct State {
    double grey = 0.0;   ///< cloud cover: a pale sky, flat light
    double rain = 0.0;   ///< rain falling
    double wet = 0.0;    ///< the road's water, drying after the rain stops
};

/// Where a shower falls along the ride (metres from the start).
struct Shower {
    double startM = 0.0;
    double endM = 0.0;
};

/// The day's weather on \a courseId: \a choice (fair, grey or rain) when
/// picked, else the day's roll; MT_RACE_WEATHER overrides both.
Kind kindOn(const QString &courseId, const QString &choice, const QDate &day = QDate::currentDate());

/// The day's shower on a \a rideLengthM ride of \a courseId, if it has one:
/// only on Random, on a fair or grey day. MT_RACE_WEATHER=shower forces one.
std::optional<Shower> showerOn(const QString &courseId, const QString &choice, double rideLengthM, bool mountains,
                               const QDate &day = QDate::currentDate());

/// The weather \a distanceM into the ride.
State stateAt(Kind kind, const std::optional<Shower> &shower, double distanceM);

} // namespace RaceWeather
