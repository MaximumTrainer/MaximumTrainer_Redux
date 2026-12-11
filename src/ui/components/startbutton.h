#ifndef STARTBUTTON_H
#define STARTBUTTON_H

#include <QPushButton>
#include <QStyle>

/// The green button that starts the picked workout or course: double-click
/// starts it too, but nothing on screen says so.
inline QPushButton *makeStartButton(const QString &text, QWidget *parent)
{
    auto *button = new QPushButton(parent->style()->standardIcon(QStyle::SP_MediaPlay), text, parent);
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
