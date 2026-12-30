#ifndef STARTBUTTON_H
#define STARTBUTTON_H

#include <QGuiApplication>
#include <QPainter>
#include <QPushButton>

/// A play triangle in the button's text colours: the desktop's own play icon
/// is black, green or missing, depending on the computer.
inline QIcon startIcon()
{
    constexpr int kSidePx = 16;
    const qreal ratio = qApp->devicePixelRatio();
    QIcon icon;
    for (const auto &[mode, colour] : {std::pair(QIcon::Normal, QColor(Qt::white)), std::pair(QIcon::Disabled, QColor(0x9a, 0xa0, 0xa6))}) {
        QPixmap pixmap(QSize(kSidePx, kSidePx) * ratio);
        pixmap.setDevicePixelRatio(ratio);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(colour);
        painter.drawPolygon(QPolygonF({{3.5, 2.5}, {13.5, 8.0}, {3.5, 13.5}}));
        painter.end();
        icon.addPixmap(pixmap, mode);
    }
    return icon;
}

/// The green button that starts the picked workout or course: double-click
/// starts it too, but nothing on screen says so.
inline QPushButton *makeStartButton(const QString &text, QWidget *parent)
{
    auto *button = new QPushButton(startIcon(), text, parent);
    button->setCursor(Qt::PointingHandCursor);
    // Taking the focus would clear the list's selection (TableViewHover drops it on focus out).
    button->setFocusPolicy(Qt::NoFocus);
    button->setMinimumHeight(32);
    button->setStyleSheet(QStringLiteral(
        "QPushButton { background: #2f9e5b; color: white; font-weight: bold; border: none;"
        " border-radius: 4px; padding: 4px 18px; }"
        "QPushButton:hover { background: #38b56a; }"
        "QPushButton:pressed { background: #278a4e; }"
        "QPushButton:disabled { background: #4a4f55; color: #9aa0a6; }"));
    return button;
}

#endif // STARTBUTTON_H
