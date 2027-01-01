#ifndef JOINGROUPDIALOG_H
#define JOINGROUPDIALOG_H

#include "groupsession.h"
#include "racecourse.h"
#include "workout.h"

#include <QDialog>
#include <QPointer>

#include <optional>

class QLabel;
class QLineEdit;
class QPushButton;

/// Asks for a room code and display name, joins the room and waits for the
/// host's workout. Hands the connected session over with workoutReady().
class JoinGroupDialog : public QDialog
{
    Q_OBJECT

public:
    /// \a askName: not signed in, so \a name can be typed (and is remembered).
    JoinGroupDialog(const QUrl &relayBaseUrl, const QString &name, bool askName, QWidget *parent = nullptr);
    ~JoinGroupDialog() override;

    /// Rowers and riders do not share a course: the room must be for \a rowing or not.
    void setRowing(bool rowing) { m_rowing = rowing; }
    /// Why a shared ride cannot be ridden here, or empty; \a course is set when it can.
    static QString describeRelayError(const QString &errorCode);
    static QString whyNot(const GroupProtocol::SharedWorkout &shared, bool rowing, std::optional<RaceCourse> *course);

signals:
    /// Ownership of the session passes to the receiver.
    /// No \a workout: a free ride on the course.
    void workoutReady(GroupSession *session, const std::optional<Workout> &workout, const RaceCourse &course, bool keepTogether);

private:
    void join();
    void showError(const QString &message);
    void setBusy(bool busy, const QString &status);

    bool m_rowing = false;
    QUrl m_relayBaseUrl;
    QLineEdit *m_codeEdit = nullptr;
    QLineEdit *m_nameEdit = nullptr;
    bool m_askName = false;
    QLabel *m_statusLabel = nullptr;
    QPushButton *m_joinButton = nullptr;
    QPointer<GroupSession> m_session;
};

#endif // JOINGROUPDIALOG_H
