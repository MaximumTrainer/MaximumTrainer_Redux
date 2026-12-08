#include "delegaterowhover.h"

#include <QApplication>
#include <QPainter>

#include "account.h"
#include "powerzones.h"
#include "workout.h"
#include "workoutprofile.h"

delegateRowHover::delegateRowHover(QObject *parent) : QStyledItemDelegate(parent) {}

void delegateRowHover::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);

    const bool selected = option.state & QStyle::State_Selected;
    if (selected) {
        painter->fillRect(option.rect, option.palette.color(QPalette::Active, QPalette::Highlight));
        opt.palette.setColor(QPalette::Text, option.palette.color(QPalette::Active, QPalette::HighlightedText));
    }
    opt.state &= ~(QStyle::State_Selected | QStyle::State_HasFocus | QStyle::State_MouseOver);
    opt.backgroundBrush = Qt::NoBrush;

    if (index.column() == kGraphColumn) {
        const Workout workout = index.data(Qt::UserRole).value<Workout>();
        const auto *account = qApp->property("Account").value<Account *>();
        const QVector<int> bounds = PowerZones::boundsPct(account ? account->power_zones_pct : QList<int>{});
        const QRect area = option.rect.adjusted(6, 8, -6, -8);
        const qreal dpr = option.widget ? option.widget->devicePixelRatioF() : 1.0;
        painter->drawPixmap(area.topLeft(), WorkoutProfile::pixmap(workout, bounds, area.size(), dpr));
        return;
    }
    if (index.column() == 0) {
        opt.font.setBold(true);
#if defined(Q_OS_MAC)
        opt.font.setPointSize(12);
#else
        opt.font.setPointSize(10);
#endif
    }
    QStyledItemDelegate::paint(painter, opt, index);
}
