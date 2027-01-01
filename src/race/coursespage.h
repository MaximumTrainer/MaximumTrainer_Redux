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

    /// The rider's profile: sets the estimated times and the bots' level.
    void setProfile(int ftpWatts, double weightKg, double bikeKg, double cda);
    /// Rowing mode lists the courses on water, cycling the roads; each keeps its own field size.
    void setSport(RaceCourse::Sport sport);
    /// Your time riding \a course alone at \a watts.
    static double estimatedSeconds(const RaceCourse &course, double watts, double riderKg, double bikeKg, double cda);
    /// The bots as the page has them set.
    RaceBot::FieldSettings fieldSettings() const;

    /// The workouts offered under "Workout" (by name, in this order).
    void setWorkoutNames(const QStringList &names);
    bool eventFilter(QObject *watched, QEvent *event) override;
    /// Pick a workout (an index into the names) to ride on the next course;
    /// -1 for none, a plain course ride.
    void selectWorkout(int index);
    /// Your best times changed.
    void refreshBests();
    int selectedWorkout() const;

signals:
    /// Open a room for friends on \a course, with the chosen workout.
    void hostRequested(const RaceCourse &course);
    void joinRequested();
    void rideRequested(const RaceCourse &course, const RaceBot::FieldSettings &bots);

private:
    void showBests();
    /// A course's row: its laps, length and climbing, your best and time.
    void showCourseRow(QTreeWidgetItem *item);
    void showEstimate(QTreeWidgetItem *item);
    void setLaps(QTreeWidgetItem *item, int laps);

    void showWorkoutChoice();
    /// Starts the course on \a item's row with the bots as set.
    void startCourse(QTreeWidgetItem *item);
    /// The profile takes the list's spare width.
    void fitProfileColumn();
    bool m_fittingColumns = false;
    class QPushButton *m_start = nullptr;
    /// Shows the courses of the sport that match the search.
    void filterCourses();

    QVector<RaceCourse> m_courses;
    RaceCourse::Sport m_sport = RaceCourse::Sport::Cycling;
    QLabel *m_intro = nullptr;
    QComboBox *m_workout = nullptr;
    class QToolButton *m_clearWorkout = nullptr;
    QLabel *m_workoutNote = nullptr;
    QLineEdit *m_search = nullptr;
    QTreeWidget *m_courseList = nullptr;
    class CoursePreview *m_preview = nullptr;
    void showPreview();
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
    QCheckBox *m_rideGhost = nullptr;
    QCheckBox *m_paceRider = nullptr;
    QSpinBox *m_paceWatts = nullptr;
    bool m_paceWattsPicked = false;   // else it follows your FTP
    double yourWattsPerKg() const;
    void suggestPaceWatts();
    void showField();
};

#endif // COURSESPAGE_H
