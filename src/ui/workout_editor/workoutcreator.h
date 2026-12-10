#ifndef WORKOUTCREATOR_H
#define WORKOUTCREATOR_H

#include <QWidget>
#include <QItemSelection>
#include <QMenu>

class QComboBox;
#include "intervaltablemodel.h"
#include "repeatwidget.h"
#include "interval.h"
#include "workout.h"
#include "account.h"


namespace Ui {
class WorkoutCreator;
}

class WorkoutCreator : public QWidget
{
    Q_OBJECT

public:
    explicit WorkoutCreator(QWidget *parent = nullptr);
    ~WorkoutCreator() override;

    void paintEvent(QPaintEvent *) override;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void showEvent(QShowEvent *event) override;



public slots:
    void computeWorkout();

    void resetWorkout();
    void editWorkout(Workout);
    void createWorkout(const QString& name, const QString& plan, const QString& creator, const QString& description, int type_workout);
    void checkToEnableButtonSave();

    void unselectSelectionNow();



signals :
    void workoutCreated(const Workout&);
    void workoutOverwrited(const Workout&);
    void showStatusBarMessage(const QString& msg, int timeDisplay);



private slots:
    void populateInputsFromWorkout();
    void on_pushButton_save_workout_clicked();



    void on_pushButton_add_clicked();
    void on_pushButton_copy_clicked();
    void on_pushButton_delete_clicked();
    void on_pushButton_repeat_clicked();

    void hightlightSelectedSourceRow(QString sourceRowIdentifier);
    void rightClickedGraph(QPointF);

    void customMenuRequested(QPoint pos);
    void tableViewSelectionChanged(QItemSelection,QItemSelection);

    void deletedRepeatWidget(int id);
    void updatedRepeatWidget(int id);
    void onActivityChanged(int index);






private :
    void restoreRepeatWidgetInterface();
    void ajustRepeatWidgetPosition();
    void distributeColumnWidths();
    void setActivity(Workout::Activity activity);
    /// The Cycling / Rowing choice is part of Rowing mode (Beta): shown when
    /// the mode is on, or when the workout being edited is a rowing one.
    void updateActivityVisibility();



private:
    Ui::WorkoutCreator *ui;

    Account *account;
    Workout workout;
    QList<RepeatWidget*> lstRepeatWidget;
    QList<RepeatData> lstRepeatData;
    int idRepeatWidget;


    IntervalTableModel *intervalModel;
    int totalWidthColumms;
    int widthLast2Column;
    QMenu *contextMenu;
    QComboBox *comboBoxActivity = nullptr;
    QAction *actionDelete;
    QAction *actionCopy;
    QAction *actionRepeat;




};

#endif // WORKOUTCREATOR_H
