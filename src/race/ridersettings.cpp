#include "ridersettings.h"

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMap>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QToolButton>
#include <QVBoxLayout>

#include "countryflags.h"
#include "racecolours.h"
#include "usage_stats.h"

namespace {
constexpr int kPortraitPx = 88;
}

RiderSettings::RiderSettings(QWidget *parent) : QGroupBox(tr("Your rider"), parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("How you look on a course. Your height and weight shape your rider."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    const bool fromProfile = !AppSettings::read(SettingKeys::Account::Sex).isEmpty();
    auto *row = new QHBoxLayout();
    m_bodies = new QButtonGroup(this);
    for (const bool woman : {false, true}) {
        const QString key = woman ? QStringLiteral("woman") : QStringLiteral("man");
        auto *button = new QToolButton(this);
        button->setObjectName(QStringLiteral("avatar_") + key);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setIconSize({kPortraitPx, kPortraitPx});
        button->setText(woman ? tr("Female") : tr("Male"));
        button->setCheckable(true);
        button->setChecked(isWoman() == woman);
        if (fromProfile) {   // your picture alone, not a choice
            button->setVisible(isWoman() == woman);
            button->setAttribute(Qt::WA_TransparentForMouseEvents);
            button->setFocusPolicy(Qt::NoFocus);
        } else {
            button->setCursor(Qt::PointingHandCursor);
        }
        button->setStyleSheet(QStringLiteral("QToolButton { border: 3px solid transparent; border-radius: 8px; padding: 6px; }"
                                             "QToolButton:hover { border-color: palette(mid); }"
                                             "QToolButton:checked { border-color: palette(highlight); }"));
        m_bodies->addButton(button, woman ? 1 : 0);
        row->addWidget(button);
        connect(button, &QToolButton::toggled, this, [key](bool on) {
            QSettings settings;
            if (on)
                AppSettings::write(settings, SettingKeys::Courses::Avatar, key);
            UsageStats::note(UsageStats::Daily::RiderLook);
        });
    }
    row->addStretch(1);
    layout->addLayout(row);
    if (fromProfile) {
        auto *source = new QLabel(tr("From your Intervals.icu profile. Change it in <a href=\"https://intervals.icu/settings\">Intervals.icu "
                                     "settings</a>; it updates here at your next sign-in."), this);
        source->setObjectName(QStringLiteral("label_riderSource"));
        source->setOpenExternalLinks(true);
        source->setWordWrap(true);
        source->setStyleSheet(QStringLiteral("color: #888; font-size: 11px;"));
        layout->addWidget(source);
    }

    namespace Keys = SettingKeys::Courses;
    using namespace RaceColours;
    const RiderShape now = yourShape();
    auto *form = new QFormLayout();
    form->addRow(tr("Skin:"), picks(QStringLiteral("skin"), Keys::Skin, {}, {kSkins.cbegin(), kSkins.cend()}, now.skin));
    form->addRow(tr("Hair:"), picks(QStringLiteral("hairColour"), Keys::HairColour, {}, {kHairs.cbegin(), kHairs.cend()}, now.hairColour));
    // Numbered as RiderShape::Hair, whose Auto shows as what it gives.
    const int hair = static_cast<int>(now.ponytail() ? RiderShape::Hair::Ponytail : RiderShape::Hair::Short);
    form->addRow(QString(), picks(QStringLiteral("hair"), Keys::Hair, {QString(), tr("Short"), tr("Ponytail")}, {}, hair));
    form->addRow(tr("Glasses:"), picks(QStringLiteral("glasses"), Keys::Glasses, {tr("None"), tr("Dark"), tr("Red"), tr("Blue")}, {}, static_cast<int>(now.glasses)));
    form->addRow(tr("Helmet:"), picks(QStringLiteral("helmet"), Keys::Helmet, {tr("Off"), tr("On")}, {}, now.helmet ? 1 : 0));
    auto *flag = new QComboBox(this);
    flag->setObjectName(QStringLiteral("riderFlag"));
    flag->setToolTip(tr("Beside your name in group rides, for the others to see"));
    const QString here = CountryFlags::detected();
    const auto countryName = [](const QString &code) { return QLocale::territoryToString(QLocale::codeToTerritory(code)); };
    flag->addItem(CountryFlags::picture(here), here.isEmpty() ? tr("Automatic") : tr("Automatic (%1)").arg(countryName(here)), QString());
    flag->addItem(tr("None"), QString::fromLatin1(CountryFlags::kNone));
    QMap<QString, QString> countries;
    for (int at = QLocale::AnyTerritory + 1; at <= QLocale::LastTerritory; ++at) {
        const QString code = QLocale::territoryToCode(static_cast<QLocale::Territory>(at)).toLower();
        if (CountryFlags::known(code))
            countries.insert(countryName(code), code);
    }
    for (auto country = countries.cbegin(); country != countries.cend(); ++country)
        flag->addItem(CountryFlags::picture(country.value()), country.key(), country.value());
    flag->setCurrentIndex(std::max(0, flag->findData(AppSettings::read(Keys::Flag))));
    connect(flag, &QComboBox::activated, this, [flag]() { AppSettings::write(Keys::Flag, flag->currentData().toString()); });
    form->addRow(tr("Flag:"), flag);
    layout->addLayout(form);
    drawPortraits();
}

// A row of buttons, one of them down: colours, or words (an empty one is not offered).
QWidget *RiderSettings::picks(const QString &name, const SettingKey<int> &key, const QStringList &labels, const QVector<QColor> &colours, int current)
{
    auto *row = new QWidget(this);
    auto *layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    const int choices = static_cast<int>(std::max(labels.size(), colours.size()));
    for (int choice = 0; choice < choices; ++choice) {
        if (colours.isEmpty() && labels.at(choice).isEmpty())
            continue;
        auto *button = new QToolButton(row);
        button->setObjectName(QStringLiteral("%1_%2").arg(name).arg(choice));
        button->setCheckable(true);
        button->setCursor(Qt::PointingHandCursor);
        if (colours.isEmpty()) {
            button->setText(labels.at(choice));
            button->setStyleSheet(QStringLiteral("QToolButton { border: 2px solid rgba(128, 128, 128, 110); border-radius: 6px; padding: 4px 10px; }"
                                                 "QToolButton:hover { border-color: palette(light); }"
                                                 "QToolButton:checked { border-color: palette(highlight); background: palette(highlight); color: palette(highlighted-text); }"));
        } else {
            button->setAccessibleName(tr("Colour %1").arg(choice + 1));
            button->setFixedSize(30, 30);
            button->setStyleSheet(QStringLiteral("QToolButton { background: %1; border: 3px solid transparent; border-radius: 15px; }"
                                                 "QToolButton:hover { border-color: palette(mid); }"
                                                 "QToolButton:checked { border-color: palette(highlight); }").arg(colours.at(choice).name()));
        }
        button->setAutoExclusive(true);
        button->setChecked(choice == current);
        layout->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, key, choice]() {
            AppSettings::write(key, choice);
            UsageStats::note(UsageStats::Daily::RiderLook);
            drawPortraits();
        });
    }
    layout->addStretch(1);
    return row;
}

void RiderSettings::drawPortraits()
{
    RiderShape look = yourShape();
    for (const bool woman : {false, true}) {
        look.woman = woman;
        m_bodies->button(woman ? 1 : 0)->setIcon(portrait(look, kPortraitPx, devicePixelRatioF()));
    }
}

bool RiderSettings::isWoman()
{
    const QString sex = AppSettings::read(SettingKeys::Account::Sex);
    return sex.isEmpty() ? AppSettings::read(SettingKeys::Courses::Avatar) == QLatin1String("woman") : sex == QLatin1String("F");
}

RiderShape RiderSettings::yourShape()
{
    namespace Keys = SettingKeys::Courses;
    RiderShape shape = RiderShape::of(isWoman(), AppSettings::read(SettingKeys::Account::HeightCm), AppSettings::read(SettingKeys::Account::WeightKg));
    // Not picked yet: named all the same, so friends see what you see.
    const int skin = AppSettings::read(Keys::Skin), hairColour = AppSettings::read(Keys::HairColour);
    shape.skin = skin >= 0 ? skin : RaceColours::kYourSkin;
    shape.hairColour = hairColour >= 0 ? hairColour : RaceColours::kYourHair;
    shape.hair = RiderShape::hairOf(AppSettings::read(Keys::Hair));
    shape.glasses = RiderShape::glassesOf(AppSettings::read(Keys::Glasses));
    shape.helmet = AppSettings::read(Keys::Helmet) != 0;
    return shape;
}

QPixmap RiderSettings::portrait(const RiderShape &look, int sizePx, qreal devicePixelRatio)
{
    const bool woman = look.woman;
    const bool ponytail = look.ponytail();
    QPixmap picture(QSize(sizePx, sizePx) * devicePixelRatio);
    picture.setDevicePixelRatio(devicePixelRatio);
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(sizePx / 100.0, sizePx / 100.0);   // drawn on a 100 by 100 sheet
    const QPen ink(QColor(0x1e, 0x1f, 0x24), 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    auto picked = [](const auto &colours, int pick, int yours) { return colours.at(static_cast<std::size_t>(pick >= 0 ? pick : yours) % colours.size()); };
    const QColor skin = picked(RaceColours::kSkins, look.skin, RaceColours::kYourSkin);
    const QColor hair = picked(RaceColours::kHairs, look.hairColour, RaceColours::kYourHair);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x9f, 0xc9, 0xe8));
    painter.drawEllipse(QRectF(4, 4, 92, 92));
    QPainterPath disc;
    disc.addEllipse(QRectF(4, 4, 92, 92));
    painter.setClipPath(disc);
    painter.setPen(ink);

    if (ponytail) {   // over one shoulder
        QPainterPath tail(QPointF(60, 42));
        tail.cubicTo(QPointF(80, 42), QPointF(80, 62), QPointF(73, 82));
        tail.cubicTo(QPointF(66, 76), QPointF(62, 66), QPointF(58, 56));
        tail.closeSubpath();
        painter.setBrush(hair);
        painter.drawPath(tail);
    }
    // Shoulders in the orange jersey, with its collar.
    const double halfM = woman ? 25.0 : 33.0;
    QPainterPath body(QPointF(50 - halfM, 104));
    body.cubicTo(QPointF(50 - halfM, 80), QPointF(50 - halfM * 0.8, 74), QPointF(41, 71));
    body.lineTo(59, 71);
    body.cubicTo(QPointF(50 + halfM * 0.8, 74), QPointF(50 + halfM, 80), QPointF(50 + halfM, 104));
    body.closeSubpath();
    painter.setBrush(RaceColours::kYou);
    painter.drawPath(body);
    const double neckHalf = woman ? 6.0 : 8.5;
    painter.setBrush(skin);
    painter.drawRect(QRectF(50 - neckHalf, 58, 2 * neckHalf, 14));
    painter.setBrush(RaceColours::kYou.darker(130));
    painter.drawRoundedRect(QRectF(50 - neckHalf - 3, 69, 2 * neckHalf + 6, 5), 2, 2);
    // Before the ears, longer with a ponytail.
    const double lockM = ponytail ? 22.0 : 15.0;
    painter.setBrush(hair);
    painter.drawEllipse(QRectF(31, 36, 9, lockM));
    painter.drawEllipse(QRectF(60, 36, 9, lockM));
    // The face: a rounder chin or a squarer jaw.
    QPainterPath face(QPointF(34, 36));
    if (woman) {
        face.cubicTo(QPointF(34, 56), QPointF(41, 65), QPointF(50, 65));
        face.cubicTo(QPointF(59, 65), QPointF(66, 56), QPointF(66, 36));
    } else {
        face.cubicTo(QPointF(33, 54), QPointF(37, 61), QPointF(43, 66));
        face.lineTo(57, 66);
        face.cubicTo(QPointF(63, 61), QPointF(67, 54), QPointF(66, 36));
    }
    face.closeSubpath();
    painter.setBrush(skin);
    painter.drawPath(face);
    painter.setBrush(Qt::NoBrush);
    painter.drawArc(QRectF(44, 52, 12, 8), 200 * 16, 140 * 16);   // the smile
    // Eyes under the brows, then the hair or the helmet over the brow.
    for (const double centre : {42.0, 58.0}) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawEllipse(QPointF(centre, 45.5), 4.2, 3.2);
        painter.setBrush(QColor(0x3a, 0x2a, 0x1e));
        painter.drawEllipse(QPointF(centre, 45.8), 2.3, 2.5);
        painter.setBrush(Qt::white);
        painter.drawEllipse(QPointF(centre + 0.8, 45.0), 0.7, 0.7);
        painter.setPen(QPen(hair.darker(120), 1.8, Qt::SolidLine, Qt::RoundCap));
        painter.setBrush(Qt::NoBrush);
        painter.drawLine(QPointF(centre - 4.0, 40.6), QPointF(centre + 4.0, 40.0 + (centre < 50.0 ? 0.0 : 0.6)));
    }
    if (look.glasses != RiderShape::Glasses::None) {
        painter.setPen(QPen(QColor(0x1c, 0x1d, 0x22), 1.8));
        painter.setBrush(RaceColours::kGlasses.at(static_cast<std::size_t>(look.glasses)));
        painter.drawLine(QPointF(34, 43), QPointF(66, 43));
        for (const double centre : {42.0, 58.0})
            painter.drawRoundedRect(QRectF(centre - 7.0, 41.0, 14.0, 9.0), 4.5, 4.5);
    }
    painter.setPen(ink);
    if (!look.helmet) {   // the crown, and a fringe swept to one side
        QPainterPath crown(QPointF(32, 44));
        crown.cubicTo(QPointF(27, 20), QPointF(39, 12), QPointF(51, 12));
        crown.cubicTo(QPointF(63, 12), QPointF(73, 21), QPointF(68, 44));
        crown.cubicTo(QPointF(67, 37), QPointF(65, 34), QPointF(61, 31));
        crown.cubicTo(QPointF(55, 35), QPointF(45, 36), QPointF(39, 32));
        crown.cubicTo(QPointF(35, 35), QPointF(33, 39), QPointF(32, 44));
        painter.setBrush(hair);
        painter.drawPath(crown);
        return picture;
    }
    QPainterPath helmet(QPointF(29, 39));
    helmet.cubicTo(QPointF(28, 16), QPointF(40, 11), QPointF(50, 11));
    helmet.cubicTo(QPointF(60, 11), QPointF(72, 16), QPointF(71, 39));
    helmet.cubicTo(QPointF(60, 34), QPointF(40, 34), QPointF(29, 39));
    painter.setBrush(QColor(0xf4, 0xf4, 0xf0));
    painter.drawPath(helmet);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x2c, 0x2e, 0x34));
    for (const double across : {39.0, 50.0, 61.0})
        painter.drawRoundedRect(QRectF(across - 2.2, 16 + std::abs(across - 50.0) * 0.25, 4.4, 14), 2.2, 2.2);
    return picture;
}
