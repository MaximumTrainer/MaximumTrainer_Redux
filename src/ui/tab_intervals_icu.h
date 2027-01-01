#ifndef TAB_INTERVALS_ICU_H
#define TAB_INTERVALS_ICU_H

#include <QWidget>
#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QVector>
#include <QList>
#include <QNetworkReply>

#include "intervalsicuservice.h"
#include "calendargrid.h"

class QLabel;
class QPushButton;
class CalendarGrid;

namespace Ui {
class TabIntervalsIcu;
}

///
/// Native Qt widget that replaces the former TrainerDay WebView tab.
///
/// Shows the user's Intervals.icu calendar for a week or a month, kept up to
/// date by itself. A planned workout starts from here; today's is picked
/// already. Its right-click menu also saves it among the local workouts.
///
class TabIntervalsIcu : public QWidget
{
    Q_OBJECT

public:
    explicit TabIntervalsIcu(QWidget *parent = nullptr);
    ~TabIntervalsIcu() override;

    /// Call this once the Account credentials are available (or after they
    /// change in the preferences dialog).
    void refreshCredentials();

    /// Update the widget for the current network state.
    /// When \a isOnline is false the calendar controls are hidden and an
    /// offline banner is shown.
    void setOnlineMode(bool isOnline);

    /// For screenshots: \a entries show in the calendar alongside your rides,
    /// as if Intervals.icu had planned them, with no request made.
    void showPreview(const QVector<CalendarGrid::Entry> &entries);

signals:
    /// Emitted after a .zwo file has been written to disk.
    /// @param workoutName  base name (without extension) of the saved file.
    void workoutDownloaded(const QString &workoutName);

    /// A planned workout is to be ridden.
    void startRequested(const Workout &workout);

private slots:
    void refresh();
    void onPrevWeekClicked();
    void onNextWeekClicked();
    void startPicked();
    void addPickedToLibrary();
    void onCalendarFetchFinished();
    void onWorkoutDownloadFinished();

public:
    /// Its button picks the workout for the Courses page rather than starting it.
    void setSelectsForCourse(bool selects);

protected:
    void showEvent(QShowEvent *event) override;

private:
    /// Loads the displayed week while the tab is on screen, unless it is
    /// already loaded and younger than \a maxAgeSeconds (0 = always).
    void autoRefresh(qint64 maxAgeSeconds);
    /// "Updated 2 min ago", at the end of the top row.
    void updateFreshnessLabel();
    void updateWeekLabel();
    /// Shows the week starting on \a monday and loads it.
    void showWeek(const QDate &monday);
    /// Shows the month of \a day (six weeks from the Monday on or before its 1st) and loads it.
    void showMonth(const QDate &day);
    /// Shows the days from \a firstDay (a Monday) in the current view and loads them.
    void showRange(const QDate &firstDay);
    /// Week or month, kept for next time.
    void setMonthView(bool month);
    /// Days shown: a week, or the six weeks round a month.
    int rangeDays() const { return m_monthView ? 42 : 7; }
    static QDate currentMonday();
    void populateTable(const QList<IntervalsIcuService::CalendarEvent> &events);
    /// The shown days: your rides from History, then what Intervals.icu plans.
    void fillWeek();
    /// A ride's power for its calendar card, by FIT path, kept while the file is unchanged.
    struct RideGraph { QDateTime modified; QVector<float> powerFtp; };
    QHash<QString, RideGraph> m_rideGraphs;
    QVector<float> rideGraph(const QString &fitPath, int ftp);
    QList<IntervalsIcuService::CalendarEvent> m_events;   ///< Intervals.icu's, for m_eventsStart
    QVector<CalendarGrid::Entry> m_previewEntries;
    QDate m_eventsStart;
    void setStatus(const QString &msg);
    void setBusy(bool busy);
    /// Shows the calendar controls, or hides them behind \a banner.
    void setCalendarAvailable(bool available, const QString &banner = QString());
    void abortCalendarRequests();

    /// Today's planned workout is picked when nothing else is.
    void pickToday();
    /// The bottom button names the workout it starts.
    void updateStartButton();
    void showPickedMenu(const QPoint &globalPos);
    void downloadPicked(bool thenStart);

    Ui::TabIntervalsIcu *ui;

    IntervalsIcuService *m_service;
    QDate m_rangeStart;   ///< Monday of the first day shown
    bool m_monthView = false;
    QDate m_month;        ///< the 1st of the month shown, in the month view
    CalendarGrid *m_grid = nullptr;
    QPushButton *m_weekButton = nullptr;
    QPushButton *m_monthButton = nullptr;
    class QButtonGroup *m_viewGroup = nullptr;
    bool  m_networkOnline = true;
    bool  m_calendarAvailable = false;
    QDate m_fetchingStart;      ///< week of the calendar request in flight
    QDate m_loadedStart;        ///< week shown in the table
    QDateTime m_loadedAt;
    QDateTime m_triedAt;        ///< the last request, answered or not
    QLabel *m_updatedLabel = nullptr;
    QPushButton *m_thisWeekButton = nullptr;
    QPushButton *m_startWorkout = nullptr;
    bool m_selectsForCourse = false;

    QNetworkReply *m_calendarReply  = nullptr;
    QNetworkReply *m_downloadReply  = nullptr;
    QString        m_pendingWorkoutName; ///< name captured at download start
    bool           m_startDownloaded = false; ///< ride the download, or keep it in the library
};

#endif // TAB_INTERVALS_ICU_H
