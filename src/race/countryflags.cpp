#include "countryflags.h"

#include <QImage>
#include <QLocale>
#include <QPainter>
#include <QTimeZone>

#include "setting_keys.h"

namespace CountryFlags {

namespace {

// flags.png: a row for a code's first letter, a column for its second.
constexpr int kWidthPx = 48;
constexpr int kHeightPx = 36;

const QImage &sheet()
{
    static const QImage image = QImage(QStringLiteral(":/image/icon/flags")).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    return image;
}

QRect placeOf(const QString &code)
{
    if (code.size() != 2 || code.at(0) < QLatin1Char('a') || code.at(0) > QLatin1Char('z') || code.at(1) < QLatin1Char('a') || code.at(1) > QLatin1Char('z'))
        return {};
    return {(code.at(1).unicode() - 'a') * kWidthPx, (code.at(0).unicode() - 'a') * kHeightPx, kWidthPx, kHeightPx};
}

} // namespace

bool known(const QString &code)
{
    const QRect place = placeOf(code);
    return !place.isNull() && sheet().rect().contains(place) && qAlpha(sheet().pixel(place.center())) > 0;
}

void paint(QPainter &painter, const QRectF &box, const QString &code)
{
    if (!known(code))
        return;
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(box, sheet(), placeOf(code));
    painter.setRenderHint(QPainter::Antialiasing, false);
    painter.setPen(QPen(QColor(0, 0, 0, 90), 1));   // a white flag on a light ground
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(box);
    painter.restore();
}

QPixmap picture(const QString &code)
{
    return known(code) ? QPixmap::fromImage(sheet().copy(placeOf(code))) : QPixmap();
}

QString codeOf(const QString &country)
{
    const QString name = country.trimmed();
    if (name.size() == 2 && known(name.toLower()))
        return name.toLower();
    if (name.isEmpty())
        return {};
    for (int at = QLocale::AnyTerritory + 1; at <= QLocale::LastTerritory; ++at) {
        const auto territory = static_cast<QLocale::Territory>(at);
        if (QLocale::territoryToString(territory).compare(name, Qt::CaseInsensitive) == 0) {
            const QString code = QLocale::territoryToCode(territory).toLower();
            return known(code) ? code : QString();
        }
    }
    return {};
}

QString detected()
{
    if (const QString code = codeOf(AppSettings::read(SettingKeys::Account::Country)); !code.isEmpty())
        return code;
#if QT_CONFIG(timezone)
    const QLocale::Territory territory = QTimeZone::systemTimeZone().territory();
#else   // the web version has no time zones
    const QLocale::Territory territory = QLocale::system().territory();
#endif
    const QString code = QLocale::territoryToCode(territory).toLower();
    return known(code) ? code : QString();
}

QString yours()
{
    const QString picked = AppSettings::read(SettingKeys::Courses::Flag);
    if (picked == QLatin1String(kNone))
        return {};
    return known(picked) ? picked : detected();
}

} // namespace CountryFlags
