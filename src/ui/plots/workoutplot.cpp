#include "zoneblock.h"
#include "powerzones.h"
#include "workoutplot.h"

#include <QPen>
#include "qwt_text.h"
#include <QLabel>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QApplication>
#include <QCursor>
#include <QTimer>
#include <QToolButton>
#include <QKeyEvent>

#include "qwt_date_scale_draw.h"
#include "qwt_plot_zoneitem.h"
#include "qwt_plot_layout.h"

#include "util.h"
#include "curvedatacadence.h"
#include "curvedatapower.h"
#include "curvedataheartrate.h"


/// TimeScaleDraw
class TimeScaleDraw: public QwtScaleDraw {
public:
    TimeScaleDraw( const QTime &base ):
        baseTime( base )
    {
    }
    QwtText label( double v ) const override {
        QTime upTime = baseTime.addSecs( static_cast<int>( v ) );
        return Util::showQTimeAsString(upTime);
    }
private:
    QTime baseTime;
};


WorkoutPlot::~WorkoutPlot() {

    qDeleteAll(lstPlotMarket);
    qDeleteAll(lstPlotMarkerSeperatorInterval);
    qDeleteAll(lstTargetPower);
    qDeleteAll(lstTargetCadence);
    qDeleteAll(lstTargetHr);
    lstTargetPower.clear();
    lstTargetCadence.clear();
    lstTargetHr.clear();
    lstPlotMarket.clear();
    lstPlotMarkerSeperatorInterval.clear();

}


WorkoutPlot::WorkoutPlot(QWidget *parent) : QwtPlot(parent) {


    isStopped = true;
    lastXClicked = 0;
    max_power = 200;

    // Remove the extra on the right in the canvas caused by extra label width on bottom axis scale
    this->plotLayout()->setAlignCanvasToScales(true);

    bottomAxisLimitSec = 300;
    showingMessage = false;

    d_picker = new MyQwtPlotPicker( QwtPlot::xBottom, QwtPlot::yLeft,
                                    QwtPlotPicker::CrossRubberBand, QwtPicker::AlwaysOn,
                                    this->canvas());

    QPen pen(Qt::white, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    d_picker->setTrackerPen(pen);
    pickerMachine = new MyQwtPickerMachine();
    d_picker->setStateMachine(pickerMachine );
    connect(d_picker, qOverload<const QPointF&>(&MyQwtPlotPicker::selected), this, &WorkoutPlot::pointClicked);

    canvas()->setStyleSheet(" QwtPlotCanvas { background-color: rgb(35, 35, 35); }");
    canvas()->setCursor(Qt::CrossCursor);


}


void WorkoutPlot::clearPlot() {

    //Delete old target
    for (int i=0; i<lstTargetPower.size(); i++) {
        lstTargetPower.at(i)->detach();
    }
    for (int i=0; i<lstTargetCadence.size(); i++) {
        lstTargetCadence.at(i)->detach();
    }
    for (int i=0; i<lstTargetHr.size(); i++) {
        lstTargetHr.at(i)->detach();
    }
    for (int i=0; i<lstPlotMarket.size(); i++) {
        lstPlotMarket.at(i)->detach();
    }
    for (int i=0; i<lstPlotMarkerSeperatorInterval.size(); i++) {
        lstPlotMarkerSeperatorInterval.at(i)->detach();
    }

}

void WorkoutPlot::setUserData(double FTP, double LTHR) {
    this->FTP = FTP;
    this->LTHR = LTHR;
}


void WorkoutPlot::setWorkoutData(Workout workout, bool firstInit) {

    this->workout = std::move(workout);

    if (!firstInit) {
        clearPlot();
    }

    init(firstInit);
    replot();
}


void WorkoutPlot::updateAxisHelper() {


    max_power = workout.getMaxPowerPourcent() * FTP;
    if (max_power < 200)
        max_power = 200;
    if (max_power < FTP)
        max_power = FTP;

    setAxisScale( QwtPlot::yLeft, 0.0, max_power+50, 50);
    QTime timeStartWorkout(0, 0, 0);
    setAxisScaleDraw( QwtPlot::xBottom, new TimeScaleDraw( timeStartWorkout ) );

    if (workout.getWorkoutNameEnum() == Workout::OPEN_RIDE) {

        QList<double> minorTicks;
        QList<double> mediumTicks;
        QList<double> majorTicks;

        minorTicks.append(60);
        minorTicks.append(120);
        minorTicks.append(180);
        minorTicks.append(240);

        majorTicks.append(0);
        majorTicks.append(300);

        QwtScaleDiv myDiv(0, 300, minorTicks, mediumTicks, majorTicks);
        setAxisScaleDiv(QwtPlot::xBottom, myDiv);
    }
    else {
        int secTotal = Util::convertQTimeToSecD(workout.getDurationQTime());
        //----------------------------- 90min (1:30) -----------------------
        if (secTotal <= 5400) {

            QList<double> minorTicks;
            QList<double> mediumTicks;
            QList<double> majorTicks;

            int tick = 60; //1min
            int lastValue = 0;
            for (int i=1; i<=secTotal/60; i++) {
                minorTicks.append(tick + lastValue);
                lastValue += tick;
            }


            tick = 300; //5min
            lastValue = 0;
            majorTicks.append(0);
            for (int i=1; i<=secTotal/300; i++) {
                majorTicks.append(tick + lastValue);
                lastValue += tick;
            }


            QwtScaleDiv myDiv(0, secTotal, minorTicks, mediumTicks, majorTicks);
            setAxisScaleDiv(QwtPlot::xBottom, myDiv);
        }
        //----------------------------- 90min-180 (1:30-3:00) -----------------------
        else if (secTotal > 5400 && secTotal <= 10800) {

            QList<double> minorTicks;
            QList<double> mediumTicks;
            QList<double> majorTicks;

            int tick = 60; //1min
            int lastValue = 0;
            for (int i=1; i<=secTotal/60; i++) {
                minorTicks.append(tick + lastValue);
                lastValue += tick;
            }


            tick = 300; //5min
            lastValue = 0;
            for (int i=1; i<=secTotal/300; i++) {
                mediumTicks.append(tick + lastValue);
                lastValue += tick;
            }

            tick = 600; //10min
            lastValue = 0;
            majorTicks.append(0);
            for (int i=1; i<=secTotal/600; i++) {
                majorTicks.append(tick + lastValue);
                lastValue += tick;
            }


            QwtScaleDiv myDiv(0, secTotal, minorTicks, mediumTicks, majorTicks);
            setAxisScaleDiv(QwtPlot::xBottom, myDiv);
        }
        //----------------------------- > 3:00  -----------------------
        else {

            QList<double> minorTicks;
            QList<double> mediumTicks;
            QList<double> majorTicks;

            int tick = 300; //5min
            int lastValue = 0;
            for (int i=1; i<=secTotal/300; i++) {
                mediumTicks.append(tick + lastValue);
                lastValue += tick;
            }

            tick = 600; //10min
            lastValue = 0;
            majorTicks.append(0);
            for (int i=1; i<=secTotal/600; i++) {
                majorTicks.append(tick + lastValue);
                lastValue += tick;
            }


            QwtScaleDiv myDiv(0, secTotal, minorTicks, mediumTicks, majorTicks);
            setAxisScaleDiv(QwtPlot::xBottom, myDiv);
        }
    }

}

bool WorkoutPlot::eventFilter(QObject *watched, QEvent *event) {


    if (watched == widgetDifficulty || watched == labelDifficulty
            || watched == btnDecreaseDifficulty || watched == btnIncreaseDifficulty
            || (m_topLeftStrip && watched == m_topLeftStrip)) {
        if (event->type() == QEvent::Enter || event->type() == QEvent::Leave)
            QTimer::singleShot(0, this, &WorkoutPlot::updatePickerForPointer);
    }
    return false;
}

// The hover readout and click-to-seek belong to the graph itself: off while the
// pointer is over an overlay (difficulty buttons, sensor chips), so no stale
// value is left behind.
void WorkoutPlot::updatePickerForPointer() {
    const bool overGraph = QApplication::widgetAt(QCursor::pos()) == canvas();
    if (d_picker->isEnabled() == overGraph)
        return;
    d_picker->setEnabled(overGraph);
    d_picker->setTrackerMode(overGraph ? QwtPicker::AlwaysOn : QwtPicker::AlwaysOff);
}


void WorkoutPlot::init(bool firstInit) {

    setAutoReplot(false);

    updateAxisHelper();


    if (firstInit) {
        labelMsg = new FaderLabel(this);
        // White text: this label sits on the always-dark plot canvas. Set it
        // explicitly rather than relying on a cascading QLabel rule.
        labelMsg->setStyleSheet("color : white;");
        labelMsg->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
        labelMsg->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
        labelMsg->hide();


        labelAlertMessage = new FaderLabel(this);
        labelAlertMessage->setMargin(10);
        labelAlertMessage->setStyleSheet("background-color : rgba(1,1,1,220);"
                                         "border-radius: 10px;"
                                         "border: 1px solid beige;"
                                         "color : white;");
        labelAlertMessage->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
        labelAlertMessage->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        labelAlertMessage->hide();


        labelNotice = new FaderLabel(this);
        labelNotice->setObjectName(QStringLiteral("labelNotice"));
        labelNotice->setStyleSheet("background-color: rgba(20, 20, 24, 225);"
                                   "border-radius: 10px;"
                                   "border: 1px solid #f2a33a;"
                                   "color: white; padding: 8px 14px;");
        labelNotice->setAlignment(Qt::AlignCenter);
        labelNotice->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        labelNotice->hide();


        labelMsgInterval = new FaderLabel(this);
        labelMsgInterval->setObjectName(QStringLiteral("labelMsgInterval"));
        labelMsgInterval->setStyleSheet("background-color : rgba(1,1,1,220);"
                                        "border-radius: 15px;"
                                        "border: 1px solid beige;"
                                        "color : white;");
        labelMsgInterval->setMinimumHeight(75);
        labelMsgInterval->setWordWrap(true);
        labelMsgInterval->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Minimum);
        labelMsgInterval->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
        labelMsgInterval->hide();


        labelIntervalSummary = new FaderLabel(this);
        labelIntervalSummary->setObjectName(QStringLiteral("labelIntervalSummary"));
        labelIntervalSummary->setAlignment(Qt::AlignCenter);
        labelIntervalSummary->setTextFormat(Qt::RichText);
        labelIntervalSummary->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        labelIntervalSummary->hide();


        // Difficulty nudge: explicit -/+ buttons around a read-only label. A
        // QSpinBox here rendered its native +/- buttons wrong under the app-wide
        // stylesheet on Windows (the up-button collapsed onto the line edit, so
        // "+" showed a text cursor and did nothing — #302). The value is not
        // directly editable; it is only changed via the buttons / arrow keys.
        difficultyPercent = 0;

        btnDecreaseDifficulty = new QToolButton(this);
        btnDecreaseDifficulty->setText(QStringLiteral("−"));
        btnDecreaseDifficulty->setCursor(Qt::PointingHandCursor);
        btnDecreaseDifficulty->setFocusPolicy(Qt::NoFocus);
        btnDecreaseDifficulty->setAutoRepeat(true);
        btnDecreaseDifficulty->setFixedSize(40, 40);

        btnIncreaseDifficulty = new QToolButton(this);
        btnIncreaseDifficulty->setText(QStringLiteral("+"));
        btnIncreaseDifficulty->setCursor(Qt::PointingHandCursor);
        btnIncreaseDifficulty->setFocusPolicy(Qt::NoFocus);
        btnIncreaseDifficulty->setAutoRepeat(true);
        btnIncreaseDifficulty->setFixedSize(40, 40);

        labelDifficulty = new QLabel(QStringLiteral("0%"), this);
        labelDifficulty->setObjectName(QStringLiteral("labelDifficulty"));
        labelDifficulty->setAlignment(Qt::AlignCenter);
        labelDifficulty->setMinimumWidth(56);

        widgetDifficulty = new QWidget(this);
        widgetDifficulty->setObjectName(QStringLiteral("widgetDifficulty"));
        widgetDifficulty->setFixedHeight(40);
        widgetDifficulty->setCursor(Qt::ArrowCursor);
        widgetDifficulty->setStyleSheet(
            "QWidget#widgetDifficulty { background-color: rgb(35,35,35); border-radius: 4px; }"
            "QLabel { color: white; font-weight: bold; }"
            "QToolButton { background-color: rgb(60,60,60); color: white; border: none;"
            "              border-radius: 3px; font-size: 22px; font-weight: bold; }"
            "QToolButton:hover { background-color: rgb(90,90,90); }"
            "QToolButton:pressed { background-color: rgb(120,120,120); }");

        QHBoxLayout *layoutDifficulty = new QHBoxLayout(widgetDifficulty);
        layoutDifficulty->setContentsMargins(0, 0, 0, 0);
        layoutDifficulty->setSpacing(0);
        layoutDifficulty->addWidget(btnDecreaseDifficulty);
        layoutDifficulty->addWidget(labelDifficulty);
        layoutDifficulty->addWidget(btnIncreaseDifficulty);

        connect(btnIncreaseDifficulty, &QToolButton::clicked, this, &WorkoutPlot::increaseDifficulty);
        connect(btnDecreaseDifficulty, &QToolButton::clicked, this, &WorkoutPlot::decreaseDifficulty);


        QFont fontBig;
        fontBig.setPointSize(20);
        labelMsg->setFont(fontBig);
        labelMsgInterval->setFont(fontBig);

        QFont fontAlert;
        fontAlert.setPointSize(12);
        labelAlertMessage->setFont(fontAlert);
        QFont fontNotice;
        fontNotice.setPointSize(12);
        labelNotice->setFont(fontNotice);
        labelIntervalSummary->setFont(fontNotice);


        widgetCanvas = this->canvas();
        QGridLayout *gridLayout = new QGridLayout();
        gridLayout->setContentsMargins(0, 0, 0, 0);
        gridLayout->setSpacing(0);
        gridLayout->setContentsMargins(0,0,0,0);
        gridLayout->addWidget(widgetDifficulty, 0, 1, 1, 1, Qt::AlignRight | Qt::AlignTop);
        auto *topLeft = new QWidget(this);
        topLeft->setAttribute(Qt::WA_TranslucentBackground);
        topLeftLayout = new QVBoxLayout(topLeft);
        topLeftLayout->setContentsMargins(0, 0, 0, 0);
        topLeftLayout->setSpacing(4);
        topLeftLayout->addWidget(labelAlertMessage, 0, Qt::AlignLeft);
        gridLayout->addWidget(topLeft, 0, 0, 0, 0, Qt::AlignLeft | Qt::AlignTop);
        gridLayout->addWidget(labelMsg, 0, 0, 2, 2);
        gridLayout->addWidget(labelMsgInterval, 0, 0, 2, 2, Qt::AlignBottom);
        // At the top: the interval messages come up at the bottom.
        gridLayout->addWidget(labelIntervalSummary, 0, 0, 2, 2, Qt::AlignHCenter | Qt::AlignTop);
        gridLayout->addWidget(labelNotice, 0, 0, 2, 2, Qt::AlignHCenter | Qt::AlignTop);
        widgetCanvas->setLayout(gridLayout);

        // Suppress the plot's click-picker while the pointer is over the
        // difficulty control so button clicks don't also register on the graph.
        widgetDifficulty->installEventFilter(this);
        labelDifficulty->installEventFilter(this);
        btnDecreaseDifficulty->installEventFilter(this);
        btnIncreaseDifficulty->installEventFilter(this);
//        this->installEventFilter(this);

        labelMsg->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        labelAlertMessage->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        labelMsgInterval->setAttribute(Qt::WA_TransparentForMouseEvents, true);


        QColor colorCadence = Util::getColor(Util::LINE_CADENCE);
        QColor colorPower = Util::getColor(Util::LINE_POWER);
        QColor colorHeartRate = Util::getColor(Util::LINE_HEARTRATE);


        grid = new QwtPlotGrid();
        grid->setZ(1);
        grid->enableX(false);
        grid->attach( this );
        grid->enableXMin(false);
        grid->enableYMin(false);
        grid->setMajorPen(QPen(Qt::gray, 0, Qt::DotLine));
        grid->setMinorPen(QPen(Qt::gray, 0, Qt::DotLine));

        hrCurve = new QwtPlotCurve();
        hrCurve->setRenderHint( QwtPlotItem::RenderAntialiased, true );
        hrCurve->setStyle( QwtPlotCurve::Lines );
        hrCurve->setPaintAttribute( QwtPlotCurve::ClipPolygons, false );
        hrCurve->setZ(20);
        hrCurve->setPen( QPen( colorHeartRate, 1.5 ) );
        hrCurve->setPaintAttribute(QwtPlotCurve::FilterPoints, true);
        hrCurve->setData(new CurveDataHeartRate() );
        hrCurve->attach(this);

        powerCurve = new QwtPlotCurve();
        powerCurve->setRenderHint( QwtPlotItem::RenderAntialiased, true );
        powerCurve->setStyle( QwtPlotCurve::Lines );
        powerCurve->setPaintAttribute( QwtPlotCurve::ClipPolygons, false );
        powerCurve->setZ(22);
        powerCurve->setPen( QPen( colorPower, 1.5 ) );
        powerCurve->setPaintAttribute(QwtPlotCurve::FilterPoints, true);
        powerCurve->setData(new CurveDataPower() );
        powerCurve->attach(this);

        cadenceCurve = new QwtPlotCurve();
        cadenceCurve->setRenderHint( QwtPlotItem::RenderAntialiased, true );
        cadenceCurve->setStyle( QwtPlotCurve::Lines );
        cadenceCurve->setPaintAttribute( QwtPlotCurve::ClipPolygons, false );
        cadenceCurve->setZ(21);
        cadenceCurve->setPen( QPen( colorCadence, 1.5 ) );
        cadenceCurve->setPaintAttribute(QwtPlotCurve::FilterPoints, true);
        cadenceCurve->setData(new CurveDataCadence() );
        cadenceCurve->attach(this);
    }


    zoneDone = new ZoneItem( "Zone Done");
    zoneDone->setColor( Util::getColor(Util::DONE) );
    zoneDone->setInterval( 0, 0 );
    zoneDone->setVisible( true );
    zoneDone->attach( this );


    if (workout.getWorkoutNameEnum() != Workout::OPEN_RIDE) {

        drawGraphIntervals();

        zoneToDo = new ZoneItem( "Zone ToDo");
        zoneToDo->setColor( Util::getColor(Util::NOT_DONE) );
        zoneToDo->setInterval( 0, Util::convertQTimeToSecD(workout.getDurationQTime()) );
        zoneToDo->setVisible( true );
        zoneToDo->attach( this );
    }
    else {

        zoneToDo = new ZoneItem( "Zone ToDo");
        zoneToDo->setColor( Util::getColor(Util::NOT_DONE) );
        zoneToDo->setInterval( 0, 300 );
        zoneToDo->setVisible( true );
        zoneToDo->attach( this );
    }


}


void WorkoutPlot::setStopped(bool stopped) {


    this->isStopped = stopped;


}


void WorkoutPlot::setMessage(QString msg) {

    labelMsg->setText(msg);
    labelMsg->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);
    labelMsg->setStyleSheet("background-color : rgba(1,1,1,140); color : white;");
    labelMsg->show();
    labelMsg->fadeIn(300);
    showingMessage = true;


}
void WorkoutPlot::updateMessageText(const QString &msg) {
    if (!showingMessage) {
        setMessage(msg);
        return;
    }
    labelMsg->setText(msg);
}

void WorkoutPlot::removeMainMessage() {
    labelMsg->fadeOut(300);
    showingMessage = false;
}


void WorkoutPlot::setMessageEndWorkout() {


    QString msgEndWorkout = tr("Workout completed!");
    labelMsg->setText(msgEndWorkout);
    labelMsg->setAlignment(Qt::AlignHCenter | Qt::AlignVCenter);


    //    labelMsg->setMaximumHeight(60);
    //    labelMsg->setStyleSheet("background-color : rgba(1,1,1,140);"
    //                            "border-radius: 15px;"
    //                            "border: 1px solid beige;");

    labelMsg->show();
    labelMsg->fadeInAndFadeOutAfterPause(300,2000,5000);

}


/// setDisplayMessage
void WorkoutPlot::setDisplayIntervalMessage(bool fadeIn, QString text, int timeToDisplayInSec) {

    labelMsgInterval->setText(text);
    labelMsgInterval->show();

    if (fadeIn)
        labelMsgInterval->fadeInAndFadeOutAfterPause(400, 1000, timeToDisplayInSec*1000);
    else
        labelMsgInterval->fadeInAndFadeOutAfterPause(1, 1000, timeToDisplayInSec*1000);


}


void WorkoutPlot::showIntervalSummary(const IntervalSummary &summary) {

    labelIntervalSummary->setStyleSheet(QStringLiteral("background-color: rgba(20, 20, 24, 225); border-radius: 10px;"
                                                       "border: 1px solid %1; color: white; padding: 6px 16px;")
                                            .arg(summary.colour.name()));
    QString html = QStringLiteral("<div style='font-size:10pt; color:#b8b8c0;'>%1</div>"
                                  "<div><b><span style='font-size:16pt; color:%2;'>%3</span></b>")
                       .arg(summary.title.toHtmlEscaped(), summary.colour.name(), summary.power.toHtmlEscaped());
    if (!summary.others.isEmpty())
        html += QStringLiteral("&nbsp;&nbsp;&nbsp;") + summary.others.toHtmlEscaped();
    labelIntervalSummary->setText(html + QStringLiteral("</div>"));
    labelIntervalSummary->show();
    labelIntervalSummary->fadeInAndFadeOutAfterPause(400, 1000, IntervalSummary::kShownSeconds * 1000);
}

void WorkoutPlot::setAlertMessage(bool fadeIn, bool fadeOut, QString text, int timeToDisplay) {

    labelAlertMessage->setText(text);
    labelAlertMessage->show();


    if (!fadeOut) {
        if (fadeIn)
            labelAlertMessage->fadeIn(400);
    }
    else {
        if (fadeIn)
            labelAlertMessage->fadeInAndFadeOutAfterPause(400, 1000, timeToDisplay);
        else
            labelAlertMessage->fadeInAndFadeOutAfterPause(1, 1000, timeToDisplay);
    }


}

void WorkoutPlot::showNotice(const QString &text) {
    labelNotice->setText(text);
    labelNotice->show();
    labelNotice->fadeIn(300);
}

void WorkoutPlot::setTopLeftStrip(QWidget *strip) {
    topLeftLayout->insertWidget(0, strip, 0, Qt::AlignLeft);
    m_topLeftStrip = strip;
    strip->installEventFilter(this);
}

void WorkoutPlot::hideNotice() {
    if (!labelNotice->isVisible())
        return;
    labelNotice->fadeOut(600);
    QTimer::singleShot(650, labelNotice, &QWidget::hide);
}


void WorkoutPlot::removeAlertMessage() {
    labelAlertMessage->fadeOut(300);
}


/// drawGraphIntervals
void WorkoutPlot::drawGraphIntervals() {


    const Account *zoneAccount = qApp->property("Account").value<Account*>();
    const QVector<int> zoneBounds = PowerZones::boundsPct(zoneAccount ? zoneAccount->power_zones_pct : QList<int>{});
    QColor colorCadence = Util::getColor(Util::SQUARE_CADENCE);
    QColor colorHr = Util::getColor(Util::SQUARE_HEARTRATE);

    QList<QPointF> lstPointsCadence;
    QPointF btnLeftC;
    QPointF topLeftC;
    QPointF topRightC;
    QPointF btnRightC;
    QList<QPointF> lstPointsHr;
    QPointF btnLeftH;
    QPointF topLeftH;
    QPointF topRightH;
    QPointF btnRightH;


    double time = 0;
    int i=0;
    Interval lastVal;

    for (const Interval &val : workout.getLstInterval()) {


        double secInterval = Util::convertQTimeToSecD(val.getDurationQTime());


        /// POWER SHAPE
        if (val.getPowerStepType() != Interval::NONE) {
            const QList<QwtPlotShapeItem *> blocks
                = ZoneBlock::shapes(time, secInterval, val, FTP, zoneBounds, ZoneBlock::Shape::Block, 150, 9)
                  + ZoneBlock::targetLines(time, secInterval, val, FTP, zoneBounds, 11);
            for (QwtPlotShapeItem *block : blocks) {
                block->attach(this);
                lstTargetPower.append(block);
            }
        }


        /// CADENCE SHAPE
        lstPointsCadence.clear();
        if (val.getCadenceStepType() != Interval::NONE) {
            /// CADENCE PARALLELOGRAM --------------------------------------------------------
            btnLeftC = QPointF(time, val.getCadence_start() - val.getCadence_range() );
            topLeftC = QPointF(time, val.getCadence_start() + val.getCadence_range() );

            btnRightC = QPointF(time + secInterval, val.getCadence_end() - val.getCadence_range() );
            topRightC = QPointF(time + secInterval, val.getCadence_end() + val.getCadence_range() );

            lstPointsCadence.append(btnLeftC);
            lstPointsCadence.append(topLeftC);
            lstPointsCadence.append(topRightC);
            lstPointsCadence.append(btnRightC);
            if (val.getCadenceStepType() == Interval::PROGRESSIVE)
                addShapeFromPoints("PARALLELOGRAM_CADENCE", colorCadence, lstPointsCadence, 10, true);
            else
                addShapeFromPoints("PARALLELOGRAM_CADENCE", colorCadence, lstPointsCadence, 10, false);
        }


        /// HR SHAPE
        lstPointsHr.clear();
        if (val.getHRStepType() != Interval::NONE) {
            /// HR PARALLELOGRAM --------------------------------------------------------
            btnLeftH = QPointF(time, val.getHR_start()*LTHR - val.getHR_range() );
            topLeftH = QPointF(time, val.getHR_start()*LTHR + val.getHR_range() );
            btnRightH = QPointF(time + secInterval, val.getHR_end()*LTHR - val.getHR_range() );
            topRightH = QPointF(time + secInterval, val.getHR_end()*LTHR + val.getHR_range() );

            lstPointsHr.append(btnLeftH);
            lstPointsHr.append(topLeftH);
            lstPointsHr.append(topRightH);
            lstPointsHr.append(btnRightH);
            if (val.getHRStepType() == Interval::PROGRESSIVE)
                addShapeFromPoints("PARALLELOGRAM_HR", colorHr, lstPointsHr, 10, true);
            else
                addShapeFromPoints("PARALLELOGRAM_HR", colorHr, lstPointsHr, 10, false);
        }


        /// Power Balance
        if (val.getRightPowerTarget() != -1) {
            QwtPlotMarker *d_markerBalance = new QwtPlotMarker();
            d_markerBalance->setValue( time + secInterval - (secInterval/2.0), 0.0 );
            d_markerBalance->setLineStyle( QwtPlotMarker::NoLine );
            d_markerBalance->setLabelAlignment( Qt::AlignHCenter | Qt::AlignTop );
            d_markerBalance->setLinePen( Qt::lightGray, 0, Qt::SolidLine );
            d_markerBalance->setZ(99);
            d_markerBalance->attach( this );

            QFont fontBold;
            fontBold.setPointSize(12);
            fontBold.setBold(true);
            QwtText balanceTxt("B");
            balanceTxt.setFont(fontBold);
            balanceTxt.setColor(Util::getColor(Util::BALANCE_POWER_TXT));
            d_markerBalance->setLabel(balanceTxt);
            lstPlotMarket.append(d_markerBalance);
        }


        /// Test Interval
        if (val.isTestInterval()) {
            QwtPlotMarker *d_markerTest = new QwtPlotMarker();
            d_markerTest->setValue( time + secInterval - (secInterval/2.0), max_power);
            d_markerTest->setLineStyle( QwtPlotMarker::NoLine );
            d_markerTest->setLabelAlignment( Qt::AlignHCenter | Qt::AlignTop );
            d_markerTest->setLinePen( Qt::lightGray, 0, Qt::SolidLine );
            d_markerTest->setZ(99);
            d_markerTest->attach( this );

            QFont font;
            font.setPointSize(8);
            font.setBold(true);
            QwtText testText("Test");
            testText.setFont(font);
            testText.setColor(Util::getColor(Util::BALANCE_POWER_TXT));
            d_markerTest->setLabel(testText);
            lstPlotMarket.append(d_markerTest);
        }


        /// MARKER SEPARATE INTERVALS
        if (i!=0 && i < workout.getNbInterval() ) {
            QwtPlotMarker *d_marker1 = new QwtPlotMarker();
            d_marker1->setValue( time, 0.0 );
            d_marker1->setLineStyle( QwtPlotMarker::VLine );
            d_marker1->setLinePen( Qt::lightGray, 0, Qt::DashLine );
            d_marker1->setZ(3);
            d_marker1->attach( this );
            lstPlotMarkerSeperatorInterval.append(d_marker1);


        }
        time += secInterval;
        i++;
        lastVal = val;
    }

}

void WorkoutPlot::setSpinBoxDisabled() {

    widgetDifficulty->hide();
}


void WorkoutPlot::addMarkerInterval(double time) {

    QwtPlotMarker *d_marker1 = new QwtPlotMarker();
    d_marker1->setValue( time, 0.0 );
    d_marker1->setLineStyle( QwtPlotMarker::VLine );
    d_marker1->setLinePen( Qt::lightGray, 0, Qt::DashLine );
    d_marker1->setZ(3);
    d_marker1->attach( this );
}

void WorkoutPlot::increaseDifficulty() {
    adjustDifficultyBy(1);
}

void WorkoutPlot::decreaseDifficulty() {
    adjustDifficultyBy(-1);
}

void WorkoutPlot::adjustDifficultyBy(int percentagePoints) {
    setDifficulty(difficultyPercent + percentagePoints);
}

void WorkoutPlot::flashDifficulty(bool increase) {
    QToolButton *btn = increase ? btnIncreaseDifficulty : btnDecreaseDifficulty;
    if (!btn)
        return;
    // The resting look comes from widgetDifficulty's stylesheet (QToolButton
    // selector), so the button's own stylesheet is empty at rest — restore to
    // that. Keep border-radius so the green pulse matches the button shape.
    btn->setStyleSheet(QStringLiteral(
        "background-color: #4caf50; color: white; border: none;"
        " border-radius: 3px; font-size: 22px; font-weight: bold;"));
    QTimer::singleShot(180, btn, [btn]() { btn->setStyleSheet(QString()); });
}

void WorkoutPlot::setDifficulty(int percentageIncrease) {

    const int clamped = qBound(-100, percentageIncrease, 100);
    if (clamped == difficultyPercent)
        return;

    difficultyPercent = clamped;
    labelDifficulty->setText((clamped > 0 ? QStringLiteral("+") : QString())
                             + QString::number(clamped) + QStringLiteral("%"));
    emit workoutDifficultyChanged(clamped);
}


void WorkoutPlot::pointClicked(QPointF pt) {


    if (lastXClicked == pt.x())
        return;
    lastXClicked = pt.x();


    //find interval clicked
    int secCounter = 0;
    int nbIntervalClicked = 0;
    for (int i=0; i<workout.getLstInterval().size(); i++) {

        Interval interval = workout.getInterval(i);
        double secInterval = Util::convertQTimeToSecD(interval.getDurationQTime());
        if (pt.x() >= secCounter && pt.x() < secCounter+secInterval ) {
            nbIntervalClicked = i;
            break;
        }
        secCounter += secInterval;
    }


    emit intervalClicked(nbIntervalClicked, pt.x(), secCounter, true);
}


void WorkoutPlot::updateMarkerTimeNow(double timeNow_sec) {


    bool updateAxisBottom = false;


    if (showingMessage) {
        removeMainMessage();
    }


    if (workout.getWorkoutNameEnum() == Workout::OPEN_RIDE) {

        /// Only ajust axes once every 5min
        if (timeNow_sec >= bottomAxisLimitSec ) {
            bottomAxisLimitSec += 300;
            updateAxisBottom = true;
        }

        if (updateAxisBottom) {
            //-----------------------------------  <1:30 ------------------------
            if (timeNow_sec < 5400) {

                QList<double> minorTicks;
                QList<double> mediumTicks;
                QList<double> majorTicks;

                int tick = 60; //1min
                int lastValue = 0;
                for (int i=1; i<=bottomAxisLimitSec/60; i++) {
                    minorTicks.append(tick + lastValue);
                    lastValue += tick;
                }


                tick = 300; //5min
                lastValue = 0;
                majorTicks.append(0);
                for (int i=1; i<=bottomAxisLimitSec/300; i++) {
                    majorTicks.append(tick + lastValue);
                    lastValue += tick;
                }


                QwtScaleDiv myDiv(0, bottomAxisLimitSec, minorTicks, mediumTicks, majorTicks);
                setAxisScaleDiv(QwtPlot::xBottom, myDiv);
            }
            //-----------------------------------  <3:00 --------------------------
            else if (timeNow_sec < 10800)  {

                QList<double> minorTicks;
                QList<double> mediumTicks;
                QList<double> majorTicks;

                int tick = 60; //1min
                int lastValue = 0;
                for (int i=1; i<=bottomAxisLimitSec/60; i++) {
                    minorTicks.append(tick + lastValue);
                    lastValue += tick;
                }


                tick = 300; //5min
                lastValue = 0;
                for (int i=1; i<=bottomAxisLimitSec/300; i++) {
                    mediumTicks.append(tick + lastValue);
                    lastValue += tick;
                }

                tick = 600; //10min
                lastValue = 0;
                majorTicks.append(0);
                for (int i=1; i<=bottomAxisLimitSec/600; i++) {
                    majorTicks.append(tick + lastValue);
                    lastValue += tick;
                }


                QwtScaleDiv myDiv(0, bottomAxisLimitSec, minorTicks, mediumTicks, majorTicks);
                setAxisScaleDiv(QwtPlot::xBottom, myDiv);
            }
            //-----------------------------------  > 3:00 --------------------------
            else {

                QList<double> minorTicks;
                QList<double> mediumTicks;
                QList<double> majorTicks;

                int tick = 300; //5min
                int lastValue = 0;
                for (int i=1; i<=bottomAxisLimitSec/300; i++) {
                    mediumTicks.append(tick + lastValue);
                    lastValue += tick;
                }

                tick = 600; //10min
                lastValue = 0;
                majorTicks.append(0);
                for (int i=1; i<=bottomAxisLimitSec/600; i++) {
                    majorTicks.append(tick + lastValue);
                    lastValue += tick;
                }


                QwtScaleDiv myDiv(0, bottomAxisLimitSec, minorTicks, mediumTicks, majorTicks);
                setAxisScaleDiv(QwtPlot::xBottom, myDiv);
            }
        }
    }

    zoneDone->setInterval( 0, timeNow_sec );
    if (workout.getWorkoutNameEnum() == Workout::OPEN_RIDE)
        zoneToDo->setInterval( timeNow_sec, bottomAxisLimitSec );
    else
        zoneToDo->setInterval( timeNow_sec, Util::convertQTimeToSecD(workout.getDurationQTime()) );


    replot();


}


void WorkoutPlot::showHideTargetPower(bool show) {
    for (QwtPlotShapeItem *item : std::as_const(lstTargetPower)) {
        item->setVisible(show);
    }
    replot();
}
void WorkoutPlot::showHideTargetCadence(bool show) {
    for (QwtPlotShapeItem *item : std::as_const(lstTargetCadence)) {
        item->setVisible(show);
    }
    replot();
}
void WorkoutPlot::showHideTargetHr(bool show) {
    for (QwtPlotShapeItem *item : std::as_const(lstTargetHr)) {
        item->setVisible(show);
    }
    replot();
}
void WorkoutPlot::showHideCurvePower(bool show) {
    powerCurve->setVisible(show);
    replot();
}
void WorkoutPlot::showHideCurveCadence(bool show) {
    cadenceCurve->setVisible(show);
    replot();
}
void WorkoutPlot::showHideCurveHeartRate(bool show) {
    hrCurve->setVisible(show);
    replot();
}


void WorkoutPlot::showHideGrid(bool show) {
    grid->setVisible(show);
    replot();
}
void WorkoutPlot::showHideSeperator(bool show) {
    for (int i=0; i<lstPlotMarkerSeperatorInterval.size(); i++) {
        lstPlotMarkerSeperatorInterval.at(i)->setVisible(show);
    }
    replot();
}


void WorkoutPlot::addShapeFromPoints(const QString &title, const QColor &color, QList<QPointF> lstPoints, int positionZ, bool antiliasing, const QBrush &zoneBrush) {

    QwtPlotShapeItem  *item = new QwtPlotShapeItem(title);
    item->setRenderHint(QwtPlotItem::RenderAntialiased, antiliasing);
    item->setShape( ShapeFactory::path(lstPoints));

    QColor fillColor = color;
    fillColor.setAlpha(200);
    // Cadence (dashed) and heart rate (dotted) are outlines, so they never read
    // as a power zone block or an off-target colour.
    const bool outline = title == QLatin1String("PARALLELOGRAM_CADENCE")
                         || title == QLatin1String("PARALLELOGRAM_HR");
    if (outline)
        fillColor.setAlpha(40);
    QPen pen(color, outline ? 1.5 : 1);
    if (outline)
        pen.setStyle(title == QLatin1String("PARALLELOGRAM_HR") ? Qt::DotLine : Qt::DashLine);
    pen.setJoinStyle(Qt::MiterJoin);
    if (zoneBrush.gradient())
        pen.setBrush(zoneBrush);
    item->setPen(pen);
    item->setBrush(zoneBrush.style() == Qt::NoBrush ? QBrush(fillColor) : zoneBrush);
    item->setZ(positionZ);
    item->attach(this);

    if (outline) {
        // A target line, not a box over the power blocks.
        item->setShape(ZoneBlock::midline(lstPoints));
        item->setRenderHint(QwtPlotItem::RenderAntialiased, true);
        item->setBrush(Qt::NoBrush);
        item->setPen(QPen(color, 1.5, Qt::DotLine));
    }

    if (title == "PARALLELOGRAM_CADENCE") {
        lstTargetCadence.append(item);
    }
    else if (title == "PARALLELOGRAM_HR") {
        lstTargetHr.append(item);
    }
}
