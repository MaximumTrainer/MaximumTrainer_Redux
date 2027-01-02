#ifndef COUNTRYFLAGS_H
#define COUNTRYFLAGS_H

#include <QPixmap>
#include <QRectF>
#include <QString>

class QPainter;

/// Country flags beside the names of a group ride, by two-letter code ("ca").
/// Pictures, as Windows has no flag emoji.
namespace CountryFlags {

bool known(const QString &code);
void paint(QPainter &painter, const QRectF &box, const QString &code);
QPixmap picture(const QString &code);

/// The code of a country named in English ("Canada"), as Intervals.icu profiles do, or given by its code; empty: none such.
QString codeOf(const QString &country);
/// Where you are: your Intervals.icu profile's country, else your computer's time zone's.
QString detected();
/// What the others in a room see: your pick in Settings, or detected(); empty: no flag.
QString yours();

inline constexpr const char *kNone = "none";

} // namespace CountryFlags

#endif // COUNTRYFLAGS_H
