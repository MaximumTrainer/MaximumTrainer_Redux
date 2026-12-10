#ifndef COURSESPAGE_H
#define COURSESPAGE_H

#include "racebot.h"
#include "racecourse.h"

#include <QIcon>
#include <QVector>
#include <QWidget>

class QComboBox;
class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;
class QLineEdit;
class QTreeWidget;
class QTreeWidgetItem;

/// The Courses tab: pick a real road and ride it against a field of bots.
/// Your weight is shown for a check before starting, since it sets your
/// speed on the climbs.
class CoursesPage : public QWidget
{
    Q_OBJECT

public:
    explicit CoursesPage(QWidget *parent = nullptr);

    /// The courses bundled under :/courses, flattest first.
    static QVector<RaceCourse> bundledCourses();
    const QVector<RaceCourse> &courses() const { return m_courses; }
    static double climbM(const RaceCourse &course);
    /// The left-bar icon: a climb profile in the gradient colours.
    static QIcon tabIcon();

    /// The rider's profile (from Intervals.icu): sets the weight shown and the
    /// estimated times.
    /// \a fromIntervals: the weight comes from Intervals.icu and is shown
    /// read-only; otherwise it can be edited here (weightEdited).
    void setProfile(int ftpWatts, double weightKg, double bikeKg, double cda, bool fromIntervals);
    /// Your time riding \a course alone at \a watts.
    static double estimatedSeconds(const RaceCourse &course, double watts, double riderKg, double bikeKg, double cda);
    /// The bots as the page has them set.
    RaceBot::FieldSettings fieldSettings() const;

    /// The workouts offered under "Workout" (by name, in this order).
    void setWorkoutNames(const QStringList &names);
    /// Pick a workout (an index into the names) to ride on the next course;
    /// -1 for none, a plain course ride.
    void selectWorkout(int index);
    int selectedWorkout() const;

signals:
    void rideRequested(const RaceCourse &course, const RaceBot::FieldSettings &bots);
    /// The rider changed their weight here (not signed in with Intervals.icu).
    void weightEdited(double weightKg);

private:
    void showBests();
    /// A course's row: its laps, length and climbing, your best and time.
    void showCourseRow(QTreeWidgetItem *item);
    void showEstimate(QTreeWidgetItem *item);
    void setLaps(QTreeWidgetItem *item, int laps);

    void showWorkoutChoice();

    QVector<RaceCourse> m_courses;
    QComboBox *m_workout = nullptr;
    class QToolButton *m_clearWorkout = nullptr;
    QLabel *m_workoutNote = nullptr;
    QLineEdit *m_search = nullptr;
    QTreeWidget *m_courseList = nullptr;
    class CoursePreview *m_preview = nullptr;
    void showPreview();
    QLabel *m_weight = nullptr;
    QDoubleSpinBox *m_weightEdit = nullptr;
    int m_ftpWatts = 0;
    double m_bikeKg = 0.0;
    double m_cda = 0.0;
    double m_weightKg = 0.0;
    QSpinBox *m_botCount = nullptr;
    QDoubleSpinBox *m_minWattsPerKg = nullptr;
    QDoubleSpinBox *m_maxWattsPerKg = nullptr;
    QCheckBox *m_botsFollowWorkout = nullptr;
    QComboBox *m_field = nullptr;
    QLabel *m_fieldRange = nullptr;
    QWidget *m_customRange = nullptr;
    QCheckBox *m_rival = nullptr;
    double yourWattsPerKg() const;
    void showField();
};

#endif // COURSESPAGE_H
