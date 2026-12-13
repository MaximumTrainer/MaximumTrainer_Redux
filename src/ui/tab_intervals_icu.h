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
/// Shows the user's Intervals.icu calendar for the selected week and allows
/// downloading a planned workout as a .zwo file directly into the local
/// workout folder.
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

    /// Fetch calendar for [from, to] and import every event that has a workout
    /// file.  Results are communicated via syncFinished() / syncFailed().
    /// Non-blocking — the current week view is not affected.
    void startBatchSync(const QDate &from, const QDate &to);

    /// For screenshots: \a entries show in the calendar alongside your rides,
    /// as if Intervals.icu had planned them, with no request made.
    void showPreview(const QVector<CalendarGrid::Entry> &entries);

signals:
    /// Emitted after a .zwo file has been written to disk.
    /// @param workoutName  base name (without extension) of the saved file.
    void workoutDownloaded(const QString &workoutName);

    /// Emitted when a batch sync completes successfully.
    /// @param count  number of workouts successfully imported.
    void syncFinished(int count);

    /// Emitted when a batch sync fails before any imports complete.
    void syncFailed(const QString &errorMessage);

private slots:
    void onRefreshClicked();
    void onPrevWeekClicked();
    void onNextWeekClicked();
    void onLoadWorkoutClicked();
    void onCalendarFetchFinished();
    void onWorkoutDownloadFinished();

    void onSyncAllClicked();
    void onSyncCalendarFetched();
    void onSyncWorkoutDownloaded();

protected:
    void showEvent(QShowEvent *event) override;

private:
    /// Loads the displayed week while the tab is on screen, unless it is
    /// already loaded and younger than \a maxAgeSeconds (0 = always).
    void autoRefresh(qint64 maxAgeSeconds);
    /// "Updated 2 min ago" next to the reload button.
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

    void downloadNextSyncWorkout();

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
    QLabel *m_updatedLabel = nullptr;
    QPushButton *m_thisWeekButton = nullptr;

    QNetworkReply *m_calendarReply  = nullptr;
    QNetworkReply *m_downloadReply  = nullptr;
    QString        m_pendingWorkoutName; ///< name captured at download start


    // Batch sync state
    QNetworkReply *m_syncCalendarReply  = nullptr;
    QNetworkReply *m_syncDownloadReply  = nullptr;
    QList<IntervalsIcuService::CalendarEvent> m_syncQueue;
    QString m_pendingSyncWorkoutName;
    int m_syncCount  = 0;
    int m_syncTotal  = 0;
};

#endif // TAB_INTERVALS_ICU_H
