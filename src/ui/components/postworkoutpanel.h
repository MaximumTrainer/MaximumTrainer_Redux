#ifndef POSTWORKOUTPANEL_H
#define POSTWORKOUTPANEL_H

#include <QList>
#include <QString>
#include <QWidget>

#include "achievement.h"
#include "ridesummary.h"

class Account;
class QNetworkReply;
class QTimer;
class QBoxLayout;
class QLabel;

/// Overlay shown when a workout finishes: the ride summary (stats and time in
/// power zones), earned achievements, an FTP suggestion, plus Strava and
/// Intervals.icu upload of the recorded FIT file (manual button or automatic,
/// with Strava token refresh, a one-shot 401 retry and upload status polling).
class PostWorkoutPanel : public QWidget
{
    Q_OBJECT

public:
    /// "Workout" or "Course", for the "... logged with MaximumTrainer" line.
    void setActivityKind(const QString &kind) { m_activityKind = kind; }
    /// The ride followed a course's road (its FIT file has the GPS).
    void setVirtualRide(bool virtualRide) { m_virtualRide = virtualRide; }
    /// Ridden on simulated sensors: nothing uploads unless asked (call right after construction).
    void setSimulated(bool simulated) { m_simulated = simulated; }
    /// After a trial ride on simulated sensors: a button to pair your own.
    void offerPairing();
    /// A course ride's laps, climbs and finish against your bests, under the ride.
    void setCourseSummary(const struct CourseRideSummary &summary);
    PostWorkoutPanel(Account *account, const QList<Achievement> &earnedAchievements,
                     const QString &fitFilePath, const QString &fitFileName,
                     const QString &fitFileDescription, QWidget *parent,
                     const QString &recordingPath = QString());
    /// With a recordingPath, the ride is finished but not saved yet:
    /// fitFilePath is a snapshot of it, nothing uploads, and the buttons are
    /// Save ride and Keep riding. Without, the saved ride uploads and the
    /// button closes the window.
    bool isPendingSave() const { return !m_recordingPath.isEmpty(); }
    /// An upload is starting or running (closing now would cut it off).
    bool uploadsInFlight() const;

    /// A line under the title about the profile update (e.g. a test result
    /// saved to Intervals.icu). Can be called again when the save finishes.
    void setProfileNote(const QString &text);

signals:
    /// The rider accepted a detected FTP; zones and targets need recomputing.
    void ftpUpdated(int ftpWatts);
    /// The rider dismissed the summary to keep pedaling after the workout.
    void keepRidingRequested();
    void saveRideRequested();
    void closeRequested();
    void pairTrainerRequested();
    /// Every upload in flight has finished (or failed).
    void uploadsSettled();

private slots:
    void uploadToStrava();
    void doStravaUpload();   ///< the actual upload, after any token refresh
    void uploadToIntervalsIcu();
    void slotPostIntervalsIcuUploadDone();
    void slotPostStravaUploadDone();
    void slotPostStravaCheckStatus();
    void slotPostStravaStatusDone();
    void uploadToConcept2();

private:
    void fitToContents();
    class QHBoxLayout *m_buttons = nullptr;
    void addRideSummary(QBoxLayout *layout);
    void addWeeklyGoal(QBoxLayout *layout);
    void addFtpSuggestion(QBoxLayout *layout);
    void addRideTrend(QBoxLayout *layout);
    void acceptFtp(int ftpWatts);
    void setStravaPostStatus(const QString &text, bool retryable);
    void setIntervalsIcuPostStatus(const QString &text, bool retryable);

    Account *account;
    const QString fitFilePath;
    const QString fitFileName;
    const QString fitFileDescription;
    QString m_activityKind = QStringLiteral("Workout");
    bool m_virtualRide = false;
    bool m_simulated = false;
    class QVBoxLayout *m_rideColumn = nullptr;

    QNetworkReply *replyPostStravaUpload       = nullptr;
    QString m_recordingPath;
    bool m_uploadsQueued = false;
    bool m_stravaRefreshing = false;
    void settleLater();
    QNetworkReply *replyPostStravaStatus       = nullptr;
    QTimer        *timerPostStravaStatus       = nullptr;
    qint64         stravaUploadID_post         = 0;
    QNetworkReply *replyPostIntervalsIcuUpload = nullptr;
    bool           m_stravaUpload401Retried    = false;
    bool           m_concept2Uploading         = false;
    QLabel        *m_ftpStatus                 = nullptr;
    QLabel        *m_profileNote               = nullptr;
    RideTrend      m_trend;
};

#endif // POSTWORKOUTPANEL_H
