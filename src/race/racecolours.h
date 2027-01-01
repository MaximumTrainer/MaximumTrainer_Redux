#ifndef RACECOLOURS_H
#define RACECOLOURS_H

#include <QColor>

#include <algorithm>
#include <array>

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
// A rider's skin and hair, light to dark; the picks are kept by number, so only add at the end.
inline const std::array<QColor, 9> kSkins{QColor(0xf0, 0xc8, 0xa4), QColor(0xe2, 0xb0, 0x88), QColor(0xcf, 0x9a, 0x70), QColor(0xb7, 0x80, 0x58),
                                          QColor(0x9a, 0x66, 0x42), QColor(0x7a, 0x4c, 0x30), QColor(0x5c, 0x38, 0x24),
                                          QColor(0x44, 0x2a, 0x1e), QColor(0x2f, 0x20, 0x1a)};
inline const std::array<QColor, 7> kHairs{QColor(0x1c, 0x1a, 0x1c), QColor(0x3c, 0x28, 0x1c), QColor(0x6e, 0x40, 0x22), QColor(0xa0, 0x4a, 0x24),
                                          QColor(0xd8, 0xa8, 0x54), QColor(0x9c, 0x9c, 0xa0), QColor(0xe4, 0xe2, 0xdc)};
inline constexpr int kYourSkin = 2, kYourHair = 2;   // until you pick
inline const std::array<QColor, 4> kGlasses{QColor(), QColor(0x20, 0x22, 0x28), QColor(0xd8, 0x4a, 0x32), QColor(0x3a, 0x86, 0xd8)};   // RiderShape::Glasses
inline const QColor kRobotLight(0x5c, 0xff, 0xa8);   // the pace rider's eyes and chest
inline const QColor kRobotShell(0xdc, 0xe2, 0xe8), kRobotMetal(0x8e, 0x98, 0xa4), kRobotDark(0x2c, 0x32, 0x3a);
inline const QColor kGhost(0x8f, 0xd8, 0xf5);       // your best time up a climb, raced as a ghost
inline const QColor kRideGhost(0xd6, 0x8c, 0xff);   // your best time trial, raced as a ghost
inline const QColor kRideGhostGlow(0x9a, 0x1e, 0xff);   // its light, deep enough to stay purple over a sunlit road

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
