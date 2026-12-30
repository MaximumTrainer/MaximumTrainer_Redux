#ifndef RACECAMERA_H
#define RACECAMERA_H

#include <QString>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

/// Where a course is watched from. TV cuts between the others by itself.
namespace RaceCamera {

enum class View { Behind, FirstPerson, Front, Helicopter, Tv, Side, Roadside };

/// The views you pick from, in the order the camera button goes through them;
/// the side and roadside cameras are TV's own.
inline constexpr std::array<View, 5> kChoices{View::Behind, View::FirstPerson, View::Front, View::Helicopter, View::Tv};

inline constexpr std::array<std::pair<View, const char *>, 5> kKeys{{{View::Behind, "behind"}, {View::FirstPerson, "first_person"},
                                                                    {View::Front, "front"}, {View::Helicopter, "helicopter"},
                                                                    {View::Tv, "tv"}}};

/// A rower sits with their back to the bow: nothing to see from their eyes.
inline bool offered(View view, bool onWater) { return view != View::FirstPerson || !onWater; }

inline QString key(View view)
{
    for (const auto &[each, name] : kKeys)
        if (each == view)
            return QLatin1String(name);
    return {};
}

inline View fromKey(const QString &key)
{
    for (const auto &[view, name] : kKeys)
        if (key == QLatin1String(name))
            return view;
    return View::Behind;
}

inline View next(View view, bool onWater)
{
    for (std::size_t at = 0; at < kChoices.size(); ++at)
        if (kChoices.at(at) == view)
        {
            const View after = kChoices.at((at + 1) % kChoices.size());
            return offered(after, onWater) ? after : next(after, onWater);
        }
    return View::Behind;
}

/// TV's cut at \a sceneSec: shots of ten seconds or so, back behind you every
/// other one so you can read the road.
struct TvShot {
    View view = View::Behind;
    int number = 0;      // counts the cuts
    double startSec = 0.0;
};
inline TvShot tvShot(double sceneSec)
{
    struct Cut { View view; double lengthSec; };
    constexpr std::array<Cut, 7> kCuts{{{View::Behind, 12.0}, {View::Side, 9.0}, {View::Behind, 10.0}, {View::Roadside, 8.0},
                                        {View::Helicopter, 11.0}, {View::Behind, 12.0}, {View::Front, 9.0}}};
    double roundSec = 0.0;
    for (const Cut &cut : kCuts)
        roundSec += cut.lengthSec;
    const double at = std::max(0.0, sceneSec);
    const int rounds = static_cast<int>(at / roundSec);
    double startSec = rounds * roundSec;
    for (std::size_t index = 0; index < kCuts.size(); ++index) {
        const Cut &cut = kCuts.at(index);
        if (at < startSec + cut.lengthSec || index + 1 == kCuts.size())
            return {cut.view, rounds * static_cast<int>(kCuts.size()) + static_cast<int>(index), startSec};
        startSec += cut.lengthSec;
    }
    return {};
}

/// Which side of you a camera stands on (-1 left, 1 right): over the road from
/// your line, where there is room. Weaving in a bunch must not throw it about.
class SideOfYou
{
public:
    /// Your line is \a lateralM right of the road's middle at \a sceneSec. A new
    /// \a shot starts on the right side at once; TV's own (\a held) then keep it.
    void follow(double lateralM, double sceneSec, int shot, bool held)
    {
        constexpr double kNearMiddleM = 0.6;
        constexpr double kStaysSec = 5.0;
        constexpr double kEaseSec = 1.2;
        const double stepSec = std::clamp(sceneSec - m_atSec, 0.0, 0.2);
        m_atSec = sceneSec;
        const double wanted = std::abs(lateralM) < kNearMiddleM ? m_cut : (lateralM > 0.0 ? -1.0 : 1.0);
        if (shot != m_shot) {
            m_shot = shot;
            m_cut = m_eased = wanted;
        }
        m_wrongSec = wanted == m_cut ? 0.0 : m_wrongSec + stepSec;
        if (!held && m_wrongSec > kStaysSec) {
            m_cut = wanted;
            m_wrongSec = 0.0;
        }
        m_eased += (m_cut - m_eased) * (1.0 - std::exp(-stepSec / kEaseSec));
    }
    /// For a camera beside you: it cuts across, as it cannot pass through you.
    double cut() const { return m_cut; }
    /// For one ahead or above: it glides across.
    double eased() const { return m_eased; }

private:
    double m_cut = -1.0;
    double m_eased = -1.0;
    double m_wrongSec = 0.0;
    double m_atSec = 0.0;
    int m_shot = -1;
};

} // namespace RaceCamera

#endif // RACECAMERA_H
