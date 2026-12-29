#ifndef WORKOUTPLOT_H
#define WORKOUTPLOT_H

#include "intervalsummary.h"
#include "qwt_plot.h"
#include "qwt_plot_grid.h"
#include "qwt_plot_curve.h"
#include "qwt_plot_histogram.h"
#include "qwt_plot_marker.h"
#include "qwt_plot_textlabel.h"
#include "qwt_plot_shapeitem.h"

#include "settings.h"
#include "account.h"
#include "zoneitem.h"
#include "shapefactory.h"
#include "workout.h"
#include "faderlabel.h"

#include "myqwtplotpicker.h"
#include "myqwtpickermachine.h"

class QLabel;
class QToolButton;
class QVBoxLayout;


class QwtPlotCurve;
class QwtPlotDirectPainter;


class WorkoutPlot : public QwtPlot
{
    Q_OBJECT

public:

    ~WorkoutPlot() override;
    WorkoutPlot(QWidget *parent = nullptr);
    void setWorkoutData(Workout workout, bool firstInit);
    void setUserData(double FTP, double LTHR);


    void showHideTargetPower(bool show);
    void showHideTargetCadence(bool show);
    void showHideTargetHr(bool show);
    void showHideCurvePower(bool show);
    void showHideCurveCadence(bool show);
    void showHideCurveHeartRate(bool show);

    void showHideGrid(bool show);
    void showHideSeperator(bool show);


    void setMessageEndWorkout();
    void setMessage(QString msg);
    /// Changes the text of a message already on screen without replaying its fade-in.
    void updateMessageText(const QString &msg);
    void setDisplayIntervalMessage(bool fadeIn, QString text, int timeToDisplay);
    /// How the interval that just ended went, at the top of the graph.
    void showIntervalSummary(const IntervalSummary &summary);
    void setAlertMessage(bool fadeIn, bool fadeOut, QString text, int timeToDisplay);
    void removeAlertMessage();
    /// Centred notice that stays until hideNotice().
    void showNotice(const QString &text);
    /// Puts \a strip in the top-left corner, above the alert message.
    void setTopLeftStrip(QWidget *strip);
    void hideNotice();
    void removeMainMessage();


    void setStopped(bool stopped);
    void setSpinBoxDisabled();

    void addMarkerInterval(double time);

    bool eventFilter(QObject *watched, QEvent *event) override;


signals:
    void workoutDifficultyChanged(int percentageIncrease);
    void intervalClicked(int positionInterval, double secondClicked, double startIntervalSec, bool showConfirmation);


public slots:
    void updateMarkerTimeNow(double sec);
    void pointClicked(QPointF);

    void increaseDifficulty();
    void decreaseDifficulty();
    /// Apply a relative percentage-point change through the same state path as
    /// the on-screen buttons, keeping the value label and emitted target in sync.
    void adjustDifficultyBy(int percentagePoints);

    // Pulse the matching +/− button green on any difficulty change (keys
    // or on-screen), mirroring the gear/radio flash.
    void flashDifficulty(bool increase);


private :
    void init(bool firstInit);
    void clearPlot();
    void updateAxisHelper();
    void drawGraphIntervals();
    void addShapeFromPoints(const QString &title, const QColor &color, QList<QPointF> lstPoints, int positionZ, bool antiliasing,
                            const QBrush &zoneBrush = QBrush());


private:
    int max_power;

    bool isStopped;
    int bottomAxisLimitSec;

    Workout workout;
    double FTP;
    double LTHR;


    MyQwtPlotPicker *d_picker;
    MyQwtPickerMachine *pickerMachine;
    QWidget *m_topLeftStrip = nullptr;
    void updatePickerForPointer();

    // Difficulty (intensity) nudge control: two buttons around a read-only
    // label. Replaces a QSpinBox whose native +/- buttons mis-rendered under
    // the app stylesheet on Windows (#302).
    QWidget *widgetDifficulty;
    QToolButton *btnDecreaseDifficulty;
    QToolButton *btnIncreaseDifficulty;
    QLabel *labelDifficulty;
    int difficultyPercent;
    void setDifficulty(int percentageIncrease);

    QwtPlotGrid *grid;


    QList<QwtPlotMarker*> lstPlotMarket;
    QList<QwtPlotMarker*> lstPlotMarkerSeperatorInterval;

    QList<QwtPlotShapeItem*> lstTargetPower;
    QList<QwtPlotShapeItem*> lstTargetCadence;
    QList<QwtPlotShapeItem*> lstTargetHr;
    ZoneItem* zoneDone;
    ZoneItem* zoneToDo;


    /// Display Message
    FaderLabel *labelMsg;
    FaderLabel *labelMsgInterval;
    FaderLabel *labelAlertMessage;
    FaderLabel *labelNotice = nullptr;
    FaderLabel *labelIntervalSummary = nullptr;
    QVBoxLayout *topLeftLayout = nullptr;
    QWidget *widgetCanvas;


    QwtPlotCurve *hrCurve;
    QwtPlotCurve *powerCurve;
    QwtPlotCurve *cadenceCurve;

    bool showingMessage;


    //to ignore clicked signal emits 2 times in a row
    double lastXClicked;


};

#endif // WORKOUTPLOT_H
