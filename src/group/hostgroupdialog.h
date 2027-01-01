#ifndef HOSTGROUPDIALOG_H
#define HOSTGROUPDIALOG_H

#include <QDialog>

class QCheckBox;
class QLineEdit;

/// Before opening a room: what everyone will ride, and whether the
/// group stays together on the road.
class HostGroupDialog : public QDialog
{
    Q_OBJECT

public:
    /// An empty \a workoutName: a free ride on the course.
    /// \a askName: not signed in, so \a name can be typed (and is remembered).
    HostGroupDialog(const QString &workoutName, const QString &courseName, const QString &name, bool askName, QWidget *parent = nullptr);

signals:
    void roomRequested(const QString &displayName, bool keepTogether);

private:
    QLineEdit *m_name;
    QCheckBox *m_keepTogether;
};

#endif // HOSTGROUPDIALOG_H
