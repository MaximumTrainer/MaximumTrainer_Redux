#ifndef MAIN_WORKOUTPAGE_H
#define MAIN_WORKOUTPAGE_H

#include <optional>
#include <QWidget>
#include <QLabel>
#include <QMenu>
#include <QNetworkReply>

#include "workouttablemodel.h"
#include "sortfilterproxymodel.h"
#include "delegaterowhover.h"
#include "xmlutil.h"
#include "settings.h"
#include "radio.h"



namespace Ui {
class Main_WorkoutPage;
}

class Main_WorkoutPage : public QWidget
{
    Q_OBJECT

public:
    explicit Main_WorkoutPage(QWidget *parent = nullptr);
    ~Main_WorkoutPage() override;


    void parseIncludedWorkouts();
    void parseMapWorkout(int userFTP);
    void parseUserWorkouts();

    void paintEvent(QPaintEvent *) override;
    bool eventFilter(QObject *watched, QEvent *event) override;




signals :
    void editWorkout(Workout);

    void executeWorkout(Workout);





public:
    std::optional<Workout> selectedWorkout() const;
    /// Every workout in the list (included and yours), in list order.
    QList<Workout> allWorkouts() const;

public slots:
    void addWorkout(const Workout&);
    void overwriteWorkout(const Workout&);
    void updateTableViewMetrics();
    void filterChangedWorkoutType(bool includedWorkout);

    void setFilterPlanName(const QString& name);
    /// Rowing (Beta) toggled: list or hide the bundled rowing plan.
    void setRowingMode(bool rowing);
    void setFilterWorkoutName(const QString& name);

    void refreshUserWorkout();
    void refreshMapWorkout();

    void saveFilterFields();
    void loadFilterFields();



private slots:
#ifndef GC_WASM_BUILD
    void exportForBikeComputer();
#endif

private slots:

    void applyFiltersToInputs();
    void on_pushButton_filter_clear_clicked();


    void on_tableView_workout_doubleClicked(const QModelIndex &index);

    void customMenuRequested(const QPoint& p);
    void tableViewSelectionChanged(QItemSelection,QItemSelection);
    void editWorkout();
    void deleteWorkout();
    void toggleFavourite();
    void applyLengthFilter(int bucket);
    void openFolderWorkout();



    void on_checkBox_clicked(bool checked);




public:
    /// Its button picks the workout for the Courses page rather than starting it.
    void setSelectsForCourse(bool selects);

private:
    /// Share the list's free width between the graph and the name.
    void fitGraphAndNameColumns();
    int m_nameWidth = 280;          // the name column's width, as the user last dragged it
    bool m_fittingColumns = false;
    /// When each workout was last ridden, from the History folder's file names.
    void refreshLastRidden();
    void setupWeeklyGoal();
    QLabel *m_weeklyGoalLabel = nullptr;
    class QPushButton *m_startWorkout = nullptr;
    /// Show the empty-list hint and Reset only while a filter is on.
    void updateFilterState();
    QString searchFilter;
    QLabel *m_noMatch = nullptr;
    QLabel *m_matchCount = nullptr;   // how many workouts the filters leave


    Ui::Main_WorkoutPage *ui;

    XmlUtil *xmlUtil;
    Account *account;
    Settings *settings;

    WorkoutTableModel *tableModel;
    SortFilterProxyModel *proxyModel;
    delegateRowHover *delegateRow;

    QMenu *contextMenu;
    QAction *actionEdit;
    QAction *actionDelete;
    QAction *actionFavourite = nullptr;
    class QComboBox *m_lengthFilter = nullptr;
    class QCheckBox *m_favouritesOnly = nullptr;
    QAction *actionOpenFolder;
    QAction *actionExportFit = nullptr;
    QAction *actionRefresh;
    QModelIndex indexSourceSelected;
};

#endif // MAIN_WORKOUTPAGE_H
