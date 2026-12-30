#include "ridersettings.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QToolButton>
#include <QVBoxLayout>

#include "racecolours.h"
#include "setting_keys.h"

RiderSettings::RiderSettings(QWidget *parent) : QGroupBox(tr("Your rider"), parent)
{
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("How you look on a course. Your height and weight shape your rider."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    constexpr int kPortraitPx = 88;
    const bool fromProfile = !AppSettings::read(SettingKeys::Account::Sex).isEmpty();
    auto *row = new QHBoxLayout();
    m_bodies = new QButtonGroup(this);
    for (const bool woman : {false, true}) {
        const QString key = woman ? QStringLiteral("woman") : QStringLiteral("man");
        auto *button = new QToolButton(this);
        button->setObjectName(QStringLiteral("avatar_") + key);
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setIcon(portrait(woman, kPortraitPx, devicePixelRatioF()));
        button->setIconSize({kPortraitPx, kPortraitPx});
        button->setText(woman ? tr("Female") : tr("Male"));
        button->setCheckable(true);
        button->setChecked(isWoman() == woman);
        button->setEnabled(!fromProfile);
        button->setCursor(Qt::PointingHandCursor);
        button->setStyleSheet(QStringLiteral("QToolButton { border: 3px solid transparent; border-radius: 8px; padding: 6px; }"
                                             "QToolButton:hover { border-color: palette(mid); }"
                                             "QToolButton:checked { border-color: palette(highlight); }"));
        m_bodies->addButton(button);
        row->addWidget(button);
        connect(button, &QToolButton::toggled, this, [key](bool on) {
            QSettings settings;
            if (on)
                AppSettings::write(settings, SettingKeys::Courses::Avatar, key);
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
}

bool RiderSettings::isWoman()
{
    const QString sex = AppSettings::read(SettingKeys::Account::Sex);
    return sex.isEmpty() ? AppSettings::read(SettingKeys::Courses::Avatar) == QLatin1String("woman") : sex == QLatin1String("F");
}

RiderShape RiderSettings::yourShape()
{
    return RiderShape::of(isWoman(), AppSettings::read(SettingKeys::Account::HeightCm), AppSettings::read(SettingKeys::Account::WeightKg));
}

QPixmap RiderSettings::portrait(bool woman, int sizePx, qreal devicePixelRatio)
{
    QPixmap picture(QSize(sizePx, sizePx) * devicePixelRatio);
    picture.setDevicePixelRatio(devicePixelRatio);
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(sizePx / 100.0, sizePx / 100.0);   // drawn on a 100 by 100 sheet
    const QPen ink(QColor(0x1e, 0x1f, 0x24), 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    const QColor skin(0xd9, 0xa4, 0x7c);
    const QColor hair(0x6e, 0x40, 0x22);

    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x9f, 0xc9, 0xe8));
    painter.drawEllipse(QRectF(4, 4, 92, 92));
    QPainterPath disc;
    disc.addEllipse(QRectF(4, 4, 92, 92));
    painter.setClipPath(disc);
    painter.setPen(ink);

    if (woman) {   // the ponytail, over one shoulder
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
    if (woman) {   // in front of the ears
        painter.setBrush(hair);
        painter.drawEllipse(QRectF(31, 36, 9, 22));
        painter.drawEllipse(QRectF(60, 36, 9, 22));
    }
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
    // Eyes under the brows, then the helmet over the brow with its vents.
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
    painter.setPen(ink);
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
