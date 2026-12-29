#ifndef RACECOLOURS_H
#define RACECOLOURS_H

#include <QColor>

#include <algorithm>

/// Colours shared by the race view's top and chase cameras. Fixed rather than
/// from the palette: the workout window's theme makes "mid" nearly the
/// background colour, and the road vanished.
namespace RaceColours {

inline const QColor kYou(0xf0, 0x8a, 0x44);
inline const QColor kRider(0x7f, 0x9f, 0xd6);
inline const QColor kDraft(0x4c, 0xc0, 0x8f);
inline const QColor kSprint(0xef, 0x4b, 0x3f);
inline const QColor kRoad(0x63, 0x62, 0x5f);   // warm grey: the sun warms it, the shade cools it
inline const QColor kCobbles(0x82, 0x84, 0x86);   // Flemish porphyry, dusty
inline const QColor kGhost(0x8f, 0xd8, 0xf5);   // your best ride, raced as a ghost

/// Green (flat) to red (over 9 %).
inline QColor grade(double grade)
{
    if (grade < 0.03)
        return {0x7c, 0xc4, 0x7f};
    if (grade < 0.06)
        return {0xe0, 0xc3, 0x41};
    if (grade < 0.09)
        return {0xe8, 0xa2, 0x3a};
    return {0xd6, 0x55, 0x3d};
}

/// The grade's colour blended smoothly across each step (over a percent
/// either side of 3, 6 and 9 %), for colour that runs along the road: it
/// never flickers where a climb hovers round a step.
inline QColor gradeBlended(double grade)
{
    const QColor flat = RaceColours::grade(0.0);
    double red = flat.redF();
    double green = flat.greenF();
    double blue = flat.blueF();
    for (const double step : {0.03, 0.06, 0.09}) {
        const double within = std::clamp((grade - (step - 0.01)) / 0.02, 0.0, 1.0);
        const double share = within * within * (3.0 - 2.0 * within);
        const QColor next = RaceColours::grade(step + 0.001);
        red += (next.redF() - red) * share;
        green += (next.greenF() - green) * share;
        blue += (next.blueF() - blue) * share;
    }
    return QColor::fromRgbF(static_cast<float>(red), static_cast<float>(green), static_cast<float>(blue));
}

} // namespace RaceColours

#endif // RACECOLOURS_H
