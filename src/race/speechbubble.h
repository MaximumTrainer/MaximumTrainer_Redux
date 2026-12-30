#ifndef SPEECHBUBBLE_H
#define SPEECHBUBBLE_H

#include "gearshifts.h"

#include <QFont>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QStringList>

class QPainter;

/// A rider's words in a cartoon cloud over their head: flat colours, a dark
/// outline and curls, popping up with a bounce and leaving in puffs of smoke.
namespace SpeechBubble {

inline constexpr int kMostLines = 2;
inline constexpr double kPopMs = 420.0;
inline constexpr double kLeaveMs = 380.0;

struct Words {
    QStringList lines;
    QSizeF size;   ///< the cloud around them, without its tail
};

/// \a text on kMostLines lines at most \a mostWidth wide, ending in "…" when it is longer.
Words wrap(const QString &text, const QFont &font, double mostWidth);

/// How long \a text stays up: time to read it, and the road is clear again.
qint64 shownMs(const QString &text);

/// The cloud in \a box, its tail reaching \a mouth. \a ageMs since it popped up,
/// \a leavingMs since it started to leave (negative: it is staying).
void paint(QPainter &painter, const QRectF &box, const QPointF &mouth, const Words &words, const QFont &font,
           double ageMs, double leavingMs);

/// The gear cloud's size, before its scale.
inline constexpr QSizeF kGearBox(82.0, 46.0);

/// The gear you shifted to (empty: only the arrow), in a small cloud round
/// \a centre with a tail towards the \a hand on the lever: an arrow and a gust
/// of wind up for a harder gear, down for an easier one.
void paintGear(QPainter &painter, const QPointF &centre, const QPointF &hand, const QString &gear, int direction, const QFont &font,
               double scale, const GearShifts::Callout &when);

} // namespace SpeechBubble

#endif // SPEECHBUBBLE_H
