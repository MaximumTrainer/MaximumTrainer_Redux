#ifndef CALENDARGRID_H
#define CALENDARGRID_H

#include <QDate>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>
#include <optional>

#include "workout.h"

/// A week or a month of days as boxes, as in a desk calendar: each day lists
/// what you rode (green) and what is planned (blue) as cards. A planned
/// workout's card is picked with a click and started with a double-click.
class CalendarGrid : public QWidget
{
    Q_OBJECT

public:
    struct Entry {
        QDate date;
        QString name;
        QString type;
        int durationSec = 0;
        bool ridden = false;
        QString eventId;      ///< a workout that can be downloaded; empty for others
        QString toolTip;
        bool dimmed = false;  ///< shown greyed (a workout Intervals.icu could not read)
        std::optional<Workout> plan;  ///< a planned workout's steps, drawn as its profile
        QVector<float> ridePowerFtp;  ///< a ride's power, evenly spaced, in fraction of FTP
        bool hasGraph() const { return plan.has_value() || !ridePowerFtp.isEmpty(); }
    };

    explicit CalendarGrid(QWidget *parent = nullptr);

    /// Shows \a weeks weeks from \a firstDay (a Monday); in a month view the
    /// days outside \a month are greyed. No month: every day is in it.
    void setRange(const QDate &firstDay, int weeks, const QDate &month = QDate());
    void setEntries(const QVector<Entry> &entries);
    /// The athlete's power zones (PowerZones::boundsPct) the graphs are coloured by.
    void setZoneBounds(const QVector<int> &bounds) { m_zoneBounds = bounds; update(); }
    const QVector<Entry> &entries() const { return m_entries; }
    QDate firstDay() const { return m_firstDay; }
    int weeks() const { return m_weeks; }

    /// The picked planned workout's event id; empty if none.
    QString selectedEventId() const;
    /// The picked entry; nullptr if none.
    const Entry *selectedEntry() const;
    void clearSelection();
    /// Picks the planned workout with this event id, if it is shown.
    void select(const QString &eventId);

    QSize minimumSizeHint() const override;

signals:
    void selectionChanged();
    /// A planned workout's card was double-clicked.
    void activated(const QString &eventId);
    /// A planned workout's card was right-clicked (and is now picked).
    void menuRequested(const QPoint &globalPos);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    bool event(QEvent *event) override;

private:
    struct Card {
        int entry = -1;   ///< index into m_entries; -1 for the "+N more" line
        QRectF rect;
        int moreCount = 0;
        QDate day;
    };
    /// Where each day's box and each card lie for the current size.
    void layOut();
    int cardAt(const QPointF &pos) const;
    QRectF dayBox(int index) const;

    QDate m_firstDay;
    int m_weeks = 1;
    QDate m_month;
    QVector<Entry> m_entries;
    QVector<int> m_zoneBounds;
    double cardHeight(const Entry &entry) const;
    void paintGraph(QPainter &painter, const QRectF &area, const Entry &entry, bool dark) const;
    QVector<Card> m_cards;
    QSize m_laidOutFor;
    int m_selected = -1;   ///< index into m_entries
    int m_hovered = -1;    ///< index into m_cards
};

#endif // CALENDARGRID_H
