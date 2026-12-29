#include "calendargrid.h"

#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>

#include "powerzones.h"
#include "workoutprofile.h"

#include <algorithm>

namespace {

constexpr int kDays = 7;
constexpr double kHeaderPx = 26.0;
constexpr double kDateRowPx = 24.0;
constexpr double kPadPx = 4.0;
constexpr double kWeekCardPx = 46.0;
constexpr double kMonthCardPx = 20.0;
constexpr double kCardGapPx = 3.0;
constexpr double kWeekGraphPx = 52.0;
constexpr double kMonthGraphPx = 30.0;

QString durationText(int seconds)
{
    if (seconds <= 0)
        return {};
    const int hours = seconds / 3600;
    const int minutes = (seconds % 3600) / 60;
    return hours > 0 ? QStringLiteral("%1h%2").arg(hours).arg(minutes, 2, 10, QLatin1Char('0'))
                     : QStringLiteral("%1 min").arg(minutes);
}

/// "Endurance · 45 min", either part left out when unknown.
QString detailText(const QString &type, int seconds)
{
    QStringList parts;
    if (!type.isEmpty())
        parts << type;
    if (const QString duration = durationText(seconds); !duration.isEmpty())
        parts << duration;
    return parts.join(QStringLiteral(" \u00b7 "));
}

struct CardColours {
    QColor fill;
    QColor accent;
    QColor text;
};

} // namespace

CalendarGrid::CalendarGrid(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("calendarGrid"));
    m_zoneBounds = PowerZones::boundsPct({});
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void CalendarGrid::setRange(const QDate &firstDay, int weeks, const QDate &month)
{
    m_firstDay = firstDay;
    m_weeks = std::max(1, weeks);
    m_month = month;
    m_laidOutFor = QSize();
    update();
}

void CalendarGrid::setEntries(const QVector<Entry> &entries)
{
    const QString picked = selectedEventId();
    m_entries = entries;
    m_selected = -1;
    if (!picked.isEmpty())
        for (int index = 0; index < m_entries.size(); ++index)
            if (m_entries.at(index).eventId == picked)
                m_selected = index;
    m_hovered = -1;
    m_laidOutFor = QSize();
    update();
    if (!picked.isEmpty() && m_selected < 0)
        emit selectionChanged();
}

QString CalendarGrid::selectedEventId() const
{
    return m_selected >= 0 && m_selected < m_entries.size() ? m_entries.at(m_selected).eventId : QString();
}

const CalendarGrid::Entry *CalendarGrid::selectedEntry() const
{
    return m_selected >= 0 && m_selected < m_entries.size() ? &m_entries.at(m_selected) : nullptr;
}

void CalendarGrid::clearSelection()
{
    if (m_selected < 0)
        return;
    m_selected = -1;
    update();
    emit selectionChanged();
}

void CalendarGrid::select(const QString &eventId)
{
    for (int index = 0; index < m_entries.size(); ++index) {
        if (eventId.isEmpty() || m_entries.at(index).eventId != eventId || index == m_selected)
            continue;
        m_selected = index;
        update();
        emit selectionChanged();
        return;
    }
}

QSize CalendarGrid::minimumSizeHint() const
{
    return {kDays * 90, static_cast<int>(kHeaderPx) + (m_weeks == 1 ? 160 : m_weeks * 70)};
}

QRectF CalendarGrid::dayBox(int index) const
{
    const double cellW = static_cast<double>(width()) / kDays;
    const double cellH = (height() - kHeaderPx) / m_weeks;
    const int row = index / kDays;
    return {(index % kDays) * cellW, kHeaderPx + row * cellH, cellW, cellH};
}

void CalendarGrid::layOut()
{
    if (m_laidOutFor == size())
        return;
    m_laidOutFor = size();
    m_cards.clear();
    for (int day = 0; day < kDays * m_weeks; ++day) {
        const QDate date = m_firstDay.addDays(day);
        QVector<int> onDay;
        for (int index = 0; index < m_entries.size(); ++index)
            if (m_entries.at(index).date == date)
                onDay.append(index);
        const QRectF box = dayBox(day);
        const double top = box.top() + kDateRowPx;
        const double bottom = box.bottom() - kPadPx;
        double y = top;
        int shown = 0;
        for (; shown < onDay.size(); ++shown) {
            const double cardH = cardHeight(m_entries.at(onDay.at(shown)));
            // The last card may use the room the "+N more" line would take.
            const bool last = shown + 1 == onDay.size();
            if (y + cardH > (last ? bottom : bottom - kMonthCardPx - kCardGapPx))
                break;
            m_cards.append({onDay.at(shown), QRectF(box.left() + kPadPx, y, box.width() - 2 * kPadPx, cardH), 0, date});
            y += cardH + kCardGapPx;
        }
        if (shown < onDay.size() && y + kMonthCardPx <= bottom)
            m_cards.append({-1, QRectF(box.left() + kPadPx, y, box.width() - 2 * kPadPx, kMonthCardPx),
                            static_cast<int>(onDay.size()) - shown, date});
    }
}

double CalendarGrid::cardHeight(const Entry &entry) const
{
    const bool week = m_weeks == 1;
    return (week ? kWeekCardPx : kMonthCardPx) + (entry.hasGraph() ? (week ? kWeekGraphPx : kMonthGraphPx) : 0.0);
}

void CalendarGrid::paintGraph(QPainter &painter, const QRectF &area, const Entry &entry, bool dark) const
{
    QPainterPath backdrop;
    backdrop.addRoundedRect(area, 3, 3);
    painter.fillPath(backdrop, dark ? QColor(0, 0, 0, 90) : QColor(255, 255, 255, 170));
    const QRectF inner = area.adjusted(2, 2, -2, -1);
    if (entry.plan) {
        painter.save();
        painter.setClipPath(backdrop);
        WorkoutProfile::paint(&painter, inner, *entry.plan, m_zoneBounds);
        painter.restore();
        return;
    }
    const QVector<float> &power = entry.ridePowerFtp;
    // Each ride on its own scale, its top a little over its 98th percentile, so an easy ride
    // shows its shape instead of a flat line under a sprint's spike.
    QVector<float> sorted = power;
    std::sort(sorted.begin(), sorted.end());
    const double high = sorted.at(static_cast<qsizetype>(0.98 * static_cast<double>(sorted.size() - 1)));
    const double top = std::max(0.6, high * 1.15);
    const double step = inner.width() / static_cast<double>(power.size());
    painter.setPen(Qt::NoPen);
    for (qsizetype index = 0; index < power.size(); ++index) {
        const double share = std::clamp(static_cast<double>(power.at(index)) / top, 0.0, 1.0);
        if (share <= 0.0)
            continue;
        const double left = inner.left() + static_cast<double>(index) * step;
        const double height = std::max(1.0, share * inner.height());
        const QColor zone = PowerZones::color(PowerZones::zoneForPct(power.at(index) * 100.0, m_zoneBounds));
        painter.setBrush(dark ? zone.lighter(125) : zone);
        painter.drawRect(QRectF(left, inner.bottom() - height, step + 0.5, height));
    }
}

int CalendarGrid::cardAt(const QPointF &pos) const
{
    for (int index = 0; index < m_cards.size(); ++index)
        if (m_cards.at(index).rect.contains(pos))
            return index;
    return -1;
}

void CalendarGrid::paintEvent(QPaintEvent *)
{
    layOut();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const QPalette &colours = palette();
    const bool dark = colours.color(QPalette::Window).lightnessF() < 0.5;
    const QColor text = colours.color(QPalette::WindowText);
    // Hairlines a little off the page, on a dark or a light theme.
    const QColor base = colours.color(QPalette::Base);
    constexpr double kLineShare = 0.18;
    const QColor line = QColor::fromRgbF(static_cast<float>(base.redF() + (text.redF() - base.redF()) * kLineShare),
                                         static_cast<float>(base.greenF() + (text.greenF() - base.greenF()) * kLineShare),
                                         static_cast<float>(base.blueF() + (text.blueF() - base.blueF()) * kLineShare));
    const QColor faint = colours.color(QPalette::PlaceholderText);
    const QColor accent(0x3f, 0x86, 0xd0);
    const QDate today = QDate::currentDate();
    const QLocale locale;

    // The weekdays along the top.
    QFont headerFont = font();
    headerFont.setBold(true);
    painter.setFont(headerFont);
    for (int day = 0; day < kDays; ++day) {
        const QRectF cell(dayBox(day).left(), 0.0, dayBox(day).width(), kHeaderPx);
        const QDate date = m_firstDay.addDays(day);
        QString title = locale.dayName(date.dayOfWeek(), QLocale::ShortFormat);
        painter.setPen(m_weeks == 1 && date == today ? accent : faint);
        painter.drawText(cell.adjusted(kPadPx + 2, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, title.toUpper());
    }

    const QColor dayFill = colours.color(QPalette::Base);
    const QColor outsideFill = dark ? dayFill.darker(125) : dayFill.darker(106);
    for (int day = 0; day < kDays * m_weeks; ++day) {
        const QRectF box = dayBox(day);
        const QDate date = m_firstDay.addDays(day);
        const bool inMonth = !m_month.isValid() || (date.month() == m_month.month() && date.year() == m_month.year());
        painter.fillRect(box, inMonth ? dayFill : outsideFill);
        painter.setPen(line);
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(box.adjusted(0, 0, -0.5, -0.5));
        // The date: today's in a blue disc.
        QFont dateFont = font();
        dateFont.setBold(date == today);
        painter.setFont(dateFont);
        const QString number = m_weeks == 1 || date.day() != 1
            ? QString::number(date.day())
            : locale.monthName(date.month(), QLocale::ShortFormat) + QLatin1Char(' ') + QString::number(date.day());
        const QRectF dateRect(box.left() + kPadPx, box.top() + 2, box.width() - 2 * kPadPx, kDateRowPx - 4);
        if (date == today) {
            const double side = kDateRowPx - 4;
            const double discW = std::max(side, painter.fontMetrics().horizontalAdvance(number) + 10.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            painter.drawRoundedRect(QRectF(dateRect.left(), dateRect.top(), discW, side), side / 2, side / 2);
            painter.setPen(Qt::white);
            painter.drawText(QRectF(dateRect.left(), dateRect.top(), discW, side), Qt::AlignCenter, number);
        } else {
            painter.setPen(inMonth ? text : faint);
            painter.drawText(dateRect.adjusted(4, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, number);
        }
    }

    // The cards: green what you rode, blue a planned workout, grey other events.
    const bool week = m_weeks == 1;
    for (int index = 0; index < m_cards.size(); ++index) {
        const Card &card = m_cards.at(index);
        QFont cardFont = font();
        if (card.entry < 0) {
            cardFont.setPointSizeF(cardFont.pointSizeF() * 0.9);
            painter.setFont(cardFont);
            painter.setPen(faint);
            painter.drawText(card.rect.adjusted(6, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, tr("+%1 more").arg(card.moreCount));
            continue;
        }
        const Entry &entry = m_entries.at(card.entry);
        CardColours look;
        if (entry.ridden)
            look = {dark ? QColor(0x24, 0x4a, 0x31) : QColor(0xd7, 0xf0, 0xdf), QColor(0x2f, 0xaf, 0x5a), text};
        else if (!entry.eventId.isEmpty())
            look = {dark ? QColor(0x23, 0x3d, 0x5c) : QColor(0xd9, 0xe8, 0xf8), accent, text};
        else
            look = {dark ? QColor(0x3a, 0x3d, 0x42) : QColor(0xe6, 0xe8, 0xeb), faint, text};
        if (entry.dimmed)
            look.text = faint;
        if (index == m_hovered)
            look.fill = dark ? look.fill.lighter(125) : look.fill.darker(106);
        QPainterPath shape;
        shape.addRoundedRect(card.rect, 4, 4);
        painter.fillPath(shape, look.fill);
        painter.fillRect(QRectF(card.rect.left(), card.rect.top() + 2, 3, card.rect.height() - 4), look.accent);
        if (card.entry == m_selected) {
            painter.setPen(QPen(colours.color(QPalette::Highlight), 2));
            painter.setBrush(Qt::NoBrush);
            painter.drawPath(shape);
        }
        const double textH = week ? kWeekCardPx : kMonthCardPx;
        const QRectF inside = QRectF(card.rect.left(), card.rect.top(), card.rect.width(), textH).adjusted(8, 2, -4, -2);
        if (entry.hasGraph())
            paintGraph(painter, QRectF(card.rect.left() + 7, card.rect.top() + textH - 2, card.rect.width() - 10,
                                       card.rect.height() - textH - 1),
                       entry, dark);
        const QString name = (entry.ridden ? QStringLiteral("✔ ") : QString()) + entry.name;
        painter.setPen(look.text);
        if (week) {
            QFont nameFont = cardFont;
            nameFont.setBold(true);
            painter.setFont(nameFont);
            const QRectF nameRect(inside.left(), inside.top(), inside.width(), inside.height() / 2);
            painter.drawText(nameRect, Qt::AlignLeft | Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(name, Qt::ElideRight, static_cast<int>(nameRect.width())));
            painter.setFont(cardFont);
            painter.setPen(faint);
            const QString detail = detailText(entry.type, entry.durationSec);
            const QRectF detailRect(inside.left(), inside.top() + inside.height() / 2, inside.width(), inside.height() / 2);
            painter.drawText(detailRect, Qt::AlignLeft | Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(detail, Qt::ElideRight, static_cast<int>(detailRect.width())));
        } else {
            cardFont.setPointSizeF(cardFont.pointSizeF() * 0.9);
            painter.setFont(cardFont);
            painter.drawText(inside, Qt::AlignLeft | Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(name, Qt::ElideRight, static_cast<int>(inside.width())));
        }
    }
}

void CalendarGrid::mousePressEvent(QMouseEvent *event)
{
    layOut();
    const int at = cardAt(event->position());
    const int entry = at >= 0 ? m_cards.at(at).entry : -1;
    // Only a planned workout can be picked: it is what Start rides.
    const int picked = entry >= 0 && !m_entries.at(entry).eventId.isEmpty() ? entry : -1;
    if (picked != m_selected) {
        m_selected = picked;
        update();
        emit selectionChanged();
    }
    QWidget::mousePressEvent(event);
}

void CalendarGrid::mouseDoubleClickEvent(QMouseEvent *event)
{
    layOut();
    const int at = cardAt(event->position());
    if (at >= 0 && m_cards.at(at).entry >= 0) {
        const QString eventId = m_entries.at(m_cards.at(at).entry).eventId;
        if (!eventId.isEmpty())
            emit activated(eventId);
    }
    QWidget::mouseDoubleClickEvent(event);
}

void CalendarGrid::contextMenuEvent(QContextMenuEvent *event)
{
    layOut();
    const int at = cardAt(event->pos());
    if (at < 0 || m_cards.at(at).entry < 0 || m_entries.at(m_cards.at(at).entry).eventId.isEmpty())
        return;
    select(m_entries.at(m_cards.at(at).entry).eventId);
    emit menuRequested(event->globalPos());
}

void CalendarGrid::mouseMoveEvent(QMouseEvent *event)
{
    layOut();
    const int at = cardAt(event->position());
    if (at != m_hovered) {
        m_hovered = at;
        const bool pickable = at >= 0 && m_cards.at(at).entry >= 0 && !m_entries.at(m_cards.at(at).entry).eventId.isEmpty();
        setCursor(pickable ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
    QWidget::mouseMoveEvent(event);
}

void CalendarGrid::leaveEvent(QEvent *event)
{
    if (m_hovered >= 0) {
        m_hovered = -1;
        update();
    }
    QWidget::leaveEvent(event);
}

bool CalendarGrid::event(QEvent *event)
{
    if (event->type() == QEvent::ToolTip) {
        layOut();
        auto *help = static_cast<QHelpEvent *>(event);
        const int at = cardAt(help->pos());
        if (at < 0) {
            QToolTip::hideText();
            event->ignore();
            return true;
        }
        const Card &card = m_cards.at(at);
        QStringList lines;
        if (card.entry < 0) {
            for (const Entry &entry : std::as_const(m_entries))
                if (entry.date == card.day)
                    lines << entry.name;
        } else {
            const Entry &entry = m_entries.at(card.entry);
            lines << entry.name;
            if (const QString detail = detailText(entry.type, entry.durationSec); !detail.isEmpty())
                lines << detail;
            if (!entry.toolTip.isEmpty())
                lines << entry.toolTip;
            if (!entry.eventId.isEmpty() && !entry.dimmed)
                lines << tr("Double-click to start it");
        }
        QToolTip::showText(help->globalPos(), lines.join(QLatin1Char('\n')), this);
        return true;
    }
    if (event->type() == QEvent::Resize)
        m_laidOutFor = QSize();
    return QWidget::event(event);
}
