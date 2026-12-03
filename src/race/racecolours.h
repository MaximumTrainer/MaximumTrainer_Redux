#ifndef RACECOLOURS_H
#define RACECOLOURS_H

#include <QColor>

/// Colours shared by the race view's top and chase cameras. Fixed rather than
/// from the palette: the workout window's theme makes "mid" nearly the
/// background colour, and the road vanished.
namespace RaceColours {

inline const QColor kYou(0xf0, 0x8a, 0x44);
inline const QColor kRider(0x7f, 0x9f, 0xd6);
inline const QColor kDraft(0x4c, 0xc0, 0x8f);
inline const QColor kSprint(0xef, 0x4b, 0x3f);
inline const QColor kRoad(0x5b, 0x62, 0x6c);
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

} // namespace RaceColours

#endif // RACECOLOURS_H
