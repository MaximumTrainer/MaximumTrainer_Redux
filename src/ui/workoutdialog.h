#ifndef WORKOUTDIALOG_H
#define WORKOUTDIALOG_H

#include <QDialog>

#include "courserecords.h"
#include "courseridesummary.h"
#include "racebot.h"
#include "usage_stats.h"
#include <QElapsedTimer>
#include <array>
#include <memory>
#include <QTime>
#include <QTimer>
#include <QPointer>

#include "virtual_gear.h"
#include <QHash>
#include <QKeyEvent>
#include <QNetworkReply>

#include "account.h"
#include "workout.h"
#include "sensor.h"
#include "workoutplot.h"
#include "settings.h"
#include "dataworkout.h"
#include "managerachievement.h"
#include "achievement.h"
#include "soundplayer.h"

#include "faderlabel.h"
#include "radio.h"
#ifdef GC_HAVE_QTMULTIMEDIA
#include "qtmediaplayer.h"
#endif
#include "myconstants.h"
#include "maptesttracker.h"
#include "targetalert.h"
#include "sensorsecondaccumulator.h"
#include "device_counter.h"
#include "keepawake.h"

#ifdef Q_OS_MAC
#include "macutils.h"
#endif


class DialogConfig;     // forward declaration
class WebBrowserView;   // forward declaration (lazily created web video player)
class ZwiftClickManager;     // Zwift Click v2 (right) controller input, direct BLE
class AchievementToast;      // in-workout "Achievement unlocked" banner
class TrendChart;            // live 30 s trend in a metric card
class GroupSession;
class GroupCourseRide;
class RaceCourse;
class RaceSimulation;
class RaceView;
class CourseSoundPlayer;
class GroupRideCoordinator;

namespace Ui {
class WorkoutDialog;
}

class WorkoutDialog : public QDialog
{
    Q_OBJECT

public:
    /// Dual recording: also save \a secondaryName's power to its own .fit file (in
    /// History/Dual recording); \a mainName tags the main file. Call before the start.
    void setDualRecording(const QString &mainName, const QString &secondaryName);
    static constexpr const char *kDualRecordingFolder = "Dual recording";
    /// Borrows the app's Zwift Click connection; the dialog does not own it.
    void useZwiftClickManager(ZwiftClickManager *manager);
    /// Scans for Zwift Click controllers when the rider uses them. Not done in
    /// the constructor: on Windows a Bluetooth scan spins an event loop.
    void startZwiftClick();
    explicit WorkoutDialog(Workout workout, QList<Radio> lstRadio, QWidget *parent = nullptr);
    ~WorkoutDialog() override;

    void reject() override;

    /// Mark a controllable trainer (FTMS / simulator) as wired for this solo
    /// workout so sendLoads()/sendSlopes() emit ERG targets.  Historically
    /// the trainer id came from the removed maximumtrainer.com sensor list,
    /// which left trainerControlUserId at -1 and silently disabled trainer control
    /// for every BLE workout.  Solo hubs ignore the id (1 = solo rider).
    void enableTrainerControl();   // sets the solo id and reveals the gear indicator

    /// Devices > Simulated Sensors is on: say so in the middle of the graph
    /// until shortly after the workout starts.
    void showSimulatedDataNotice(bool thisRideOnly = false);
    /// Nothing paired: nobody can see the rider pedal, so the button starts it.
    void rideWithoutSensors();

    /// A gear up (+1) or down (-1): Zwift Click, the toolbar, the keys or the simulated trainer.
    void shiftGear(int delta);

    /// Course ride without a workout: lock the trainer (ERG) at the power you
    /// ride now, or unlock it back to the road's gradient (or the gears).
    void toggleWattsLock();
    /// Move the locked target by \a deltaWatts (- / +, held, or a Zwift Click).
    void nudgeWattsLock(int deltaWatts);
    bool wattsLockOn() const { return m_wattsLockOn; }
    int wattsLockWatts() const { return m_wattsLockWatts; }

    /// Chips showing the sensors connecting for this ride (created on first use,
    /// top-left of the main graph).
    class SensorStatusStrip *sensorStrip();


    /// A trainer was (re)wired after the workout opened: take control and send it
    /// the current target, which was emitted before anyone was listening.
    void trainerConnected();

    void showVideoPlayer(int choice);

    /// A workout on a course with friends (after setWorkoutCourse()): they ride
    /// on your road, and the start waits for the host's. The session is owned
    /// by the caller.
    /// A free ride without a finish, as in today's ride.
    void setOpenRoad(const RaceCourse &course);
    void setGroupSession(GroupSession *session, bool keepTogether);

    /// Bot race (hidden RACEBETA test): replaces the video and graph with the
    /// race view, races you against the bot field and drives the trainer's
    /// slope from the road. Call on a free ride, before the dialog is shown.
    void setRace(const RaceCourse &course, const RaceBot::FieldSettings &bots);
    /// Ride this workout on a course's road, like a course ride (bots,
    /// standings, metrics) with the workout's graph under it: the workout
    /// sets the trainer and ends the ride, and the road never runs out. No
    /// ghosts or records: in ERG the workout, not your legs, sets the pace.
    void setWorkoutCourse(const RaceCourse &course, const RaceBot::FieldSettings &bots);
    /// A workout's description for its upload, saying which course it was ridden on.
    static QString describeWorkoutOnCourse(const QString &description, const QString &courseName, const QString &place);
    const RaceSimulation *race() const { return m_race.get(); }
    RaceSimulation *race() { return m_race.get(); }

    void showHeartRateDisplayWidget(int display);
    void showPowerDisplayWidget(int display);
    void showCadenceDisplayWidget(int display);
    void showCaloriesDisplayWidget();
    void showOxygenDisplayWidget();
    void showPowerBalanceWidget(int display);


    void setMessagePlot();
    void layoutBottomWidgets();
    /// Folds the cards' Avg / Max rows away when the bottom pane is short or
    /// the rider turned them off (right-click the pane).
    void updateBottomCompaction();
    static constexpr int kCompactPaneHeight = 130;
    static constexpr int kStatsMinPaneHeight = 240;
    static constexpr int kCompactGraphHeight = 50;
    bool m_showMetricStats = true;
    bool m_metricStatsShown = true;
    /// "Pedalling": the first steady pedal strokes start the ride; nothing pauses it.
    void startWhenPedalling(QElapsedTimer &since, bool pedalling);

    ///timers
    void showTimerIntervalRemaining(bool);
    void showTimerWorkoutRemaining(bool);
    void showTimerWorkoutElapsed(bool);
    void showTimerCurrentTarget(bool);


signals:
    /// After a trial ride on simulated sensors: open the Devices page once the window closes.
    void pairTrainerRequested();
    ///Clock
    void startClock();
    void pauseClock();
    void resumeClock();
    void finishClock();
    void sendUserInfo(double cda, double weight);
    void sendPowerData(int userID, int power);
    void sendSlopeData(int userID, double slope);
    void startClockSpeed();


    void stopDecodingMsgHub();

    // Commands to the trainer (BLE FTMS)
    void setLoad(int deviceId, double load);
    void setSlope(int deviceId, double slope);
    // Virtual-shifting resistance level (FTMS 0x04, 0.1 units) — instant gear feel.
    void setResistance(int deviceId, int levelTenths);

    void increaseDifficulty();
    void decreaseDifficulty();

    void permissionGrantedControl(int deviceId, int hubID);


    /// After data passing thru xDataReceived Slot
    //    void powerChangedAfterTreatment(int power);


    void ftp_lthr_changed();
    void fitFileReady(QString filename, QString nameOnly, QString description);

    void playPlayer();
    void pausePlayer();


    void insideConfig(bool inside);

    // Radio
    void F6previous();
    void F7playPause();
    void F8next();

    // Emitted when the user requests a reconnect after a BLE disconnection.
    // Connect to BtleHub::scanForDevice() (WASM) or BtleHub::connectToDevice()
    // (desktop) in MainWindow::executeWorkout().
    void reconnectDevice();


public slots:
    // control list master of QThreads hub
    void addToControlList(int deviceId, int fromHubNumber);

    /// Whether the connected trainer supports FTMS Set Target Resistance Level
    /// (0x04). When true, virtual shifting uses resistance level (instant, gear-
    /// like); otherwise it falls back to cadence-aware ERG.
    void setResistanceLevelSupported(bool supported) { m_trainerSupportsResistanceLevel = supported; }

    ///Connected to Clock
    void update1sec(double totalTimeElapsed_sec);
    void updateRealTimeGraph(double totalTimeElapsed_msec);
    void updatePausedTime(double totalTimePaused_msec);



    void batteryStatusReceived(QString sensorType, int percentage);


    void HrDataReceived(int userID, int value);
    void CadenceDataReceived(int userID, int value);
    void PowerDataReceived(int userID, int value);
    /// Dual recording only: goes to the second .fit file, never to the ride itself.
    void SecondaryPowerDataReceived(int userID, int watts);
    void PowerBalanceDataReceived(int userID, int rightPedalPercentage);
    void VirtualSpeedDataReceived(int userID, double value, double timeAtThisSpeedSec);
    /// Rowing: the rower's own running totals (FTMS Rower Data). They become
    /// the workout's distance and stroke count, counting only while it records.
    void RowerDistanceReceived(int userID, int totalMeters);
    void RowerStrokeCountReceived(int userID, int totalStrokes);
    /// Concept2 PM5 extras, shown on the workout card in Rowing mode.
    void RowerDragFactorReceived(int userID, int dragFactor);
    void RowerStrokeTimingReceived(int userID, double driveSec, double recoverySec);
    void RowerSplitReceived(int userID, int splitNumber, double splitTimeSec, int splitDistanceM);
    void OxygenValueChanged(int userID, double, double);

    void start_or_pause_workout();
    /// The start button: as start_or_pause_workout(), and the host's starts the group.
    void startClicked();
    /// Start, pause or resume asked for by the rider: with friends there is no pause, and it says so.
    void pauseByHand();

    // Invoked when the BLE hub emits connectionError() — on WASM the DOM overlay
    // already shows the Reconnect button; this slot logs and pauses the workout.
    void onBleConnectionError(const QString &errorString);

    void showDropoutMessage(const QString &message);
    void checkSensorDropout();   ///< 1-Hz watchdog for sensor dropout auto-pause

    void ignoreClickPlot();

    void activateSoundBool();

    // QNetwork reply


    void achievementReceived(Achievement achievement);


private slots:

    void speedDataChosen(double value);

    void closeWindow();
    void expandWindow();
    void showConfig();
    void toggleTransparent();

    void insertInterval();
    void moveToInterval(int nb, double secWorkout, double startIntervalSec, bool showConfirmation);
    // Confirmed half of moveToInterval (runs after the async confirmation).
    void applyMoveToInterval(int nbIntervalToDelete);
    void adjustWorkoutDifficulty(int percentage);

    // Post-workout upload slots


private:
    bool m_simulatedDataNotice = false;
    bool m_trialRide = false;   // simulated for this ride only
    bool m_withoutSensors = false;
    bool m_pm5AdvisoryNoticeShown = false;
    /// Cycling workout in Rowing mode (rpm targets dropped), or a rowing
    /// workout ridden in cycling mode: said on the graph until the start.
    QString m_activityNotice;
    class SensorStatusStrip *m_sensorStrip = nullptr;
    double m_lastPowerTargetPct = 0.0;
    int m_lastPowerTargetRange = 0;

    void keyPressEvent(QKeyEvent *event) override;
    void showEvent(QShowEvent *event) override;

    void checkFitFileCreated();
    void showPostWorkoutPanel(const QString &recordingPath = QString());
    void closeFitFiles(double timeElapsed_sec);
    void closeAndDeleteFitFile();
    void changeIntervalsDataWorkout(double, double, int, bool, bool);
    void initDataWorkout();
    void connectDataWorkout();
    void showIntervalSummaryOverlay(double avgPower, double avgHr, double avgCad,
                                    int durationSec, double targetPowerFraction);

    void sendUserInfoToClock();

    void showTestResult();


    void sendTargetsPower(double percentageTarget, int range);
    void sendTargetsCadence(int target, int range);
    void sendTargetsHr(double percentageTarget, int range);

    void sendLoads(double percentageFTP);
    void sendSlopes(double slope);


    void showFullScreenWin();
    void showNormalWin();
    void loadInterface();
    void saveInterface();
    void checkMAPTestOver();
    void recordRiderSecond(int riderIndex, int seconds);
    void markSensorPaired(bool &pairingDone, QLabel *pairingLabel);


    bool eventFilter(QObject *watched, QEvent *event) override;

    void initUI();
    double calculateNewTargetPower();
    int calculateNewTargetCadence();
    double calculateNewTargetHr();
    void startWorkout();
    Q_INVOKABLE void workoutOver();   // by name from the app checks
    void endRideEarly();
    /// The finished or saved ride, for the usage counts.
    void countRide(bool completed) const;
    UsageStats::Ride m_used;   // the features used so far
    void moveToNextInterval();

    void targetPowerChanged_f(double percentageTarget, int range);
    void targetCadenceChanged_f(int target, int range);
    void targetHrChanged_f(double percentageTarget, int range);
    void setWidgetsStopped(bool b);


    void sendLastSecondData(int seconds);
    /// A workout on a course: the card under the map follows the workout.
    void updateCourseWorkoutCard(int elapsedSec);
    void refreshCourseWorkoutProfile();
    /// An interval's message: on the workout graph, and over the road on a course.
    void showIntervalMessage(bool next, const QString &message);
    /// A workout on a course whose road cannot be drawn: a notice that fades.
    void showCourseUnavailableNotice(const QString &why);
    /// A course: the window's bar drawn over the road (\a overTheRoad), or the bar itself.
    void setCourseTopBar(bool overTheRoad);
    void pushCourseTopBar();
    void changeCamera();
    /// The road's sounds: \a riding, or fading out.
    void hearCourse(bool riding);
    /// The course card's skip button: on to the next interval (as clicking it on the graph).
    bool canSkipInterval() const;
    void adjustTargets(Interval interval);

    void sureYouWantToQuit();


private:
    bool isUsingSlopeMode;

    // Virtual shifting (#293): on single-cog trainers, slope/test intervals
    // otherwise send resistance 0 and the rider spins out. Up/Down shift a
    // virtual gear that drives the trainer via the (working) FTMS ERG path,
    // cadence-aware so it feels like a gear rather than a flat ERG clamp.
    static constexpr int kVirtualGearCount = VirtualGear::Count;
    int  m_virtualGear = VirtualGear::DefaultStartGear;   // start in an easy gear
    bool m_trainerSupportsResistanceLevel = false;       // FTMS 0x04 available?
    bool virtualShiftingActive() const;           // a trainer is under our control
    bool ergOwnsThisInterval() const;             // ERG enabled + active power target
    bool gearsDriveNow() const;                   // gears are the active resistance source
    int  gearTargetWatts(int gear, double cadence) const;
    double gearRoadFactor() const;                // a course's grade makes every gear harder or easier
    void sendGearLoad();                          // emit setLoad for current gear
    void leaveGroupAfterWorkout();
    qint64 m_rodeOnAtMs = 0;
    void startFreeRideAfterWorkout();             // trainer -> gears / flat road once finished
    bool m_freeRideAfterWorkout = false;
    bool m_wattsLockOn = false;
    int m_wattsLockWatts = 0;
    QTimer *m_wattsLockSend = nullptr;            // coalesces held - / + into one ERG write
    bool wattsLockOffered() const;
    void updateWattsLockView();
    bool m_courseCard = false;   // a workout on a course drawn in 3D: the card under the map, messages over the road
    QTimer *m_freeRideGearTimer = nullptr;
    void updateGearIndicator();                   // refresh the top-bar gear UI

    // Zwift Click v2 RIGHT controller, read over its own BLE link (separate from
    // the trainer — ERG unaffected). Opt-in via account.use_zwift_click. Owned by
    // this dialog; scanning/connections are freed when the workout closes.
    void connectZwiftClick();
    void saveTestResult(int ftpWatts, int lthrBpm);
#ifndef Q_OS_WASM
    QPointer<ZwiftClickManager> m_clickManager;
#endif

    //Internet radio player
#ifdef GC_HAVE_QTMULTIMEDIA
    QtMediaPlayer *radioPlayer;
#endif

    // Embedded web video player (QWebEngine-based), created and loaded in the
    // background when the dialog opens (see showEvent).
    WebBrowserView *webPlayer = nullptr;
    /// Returns the web player, creating it (inside widget_webPlayer) on first call.
    WebBrowserView *ensureWebPlayer();
    /// Guards the one-time background load of the web player done in showEvent().
    bool webPlayerLoaded = false;


    DialogConfig *dconfig;
    QList<Radio> lstRadio;

    ///Clock thread
    QThread *thread;

    /// Pairing window
    QWidget *widgetLoading;
    FaderLabel *labelPairHr;
    FaderLabel *labelSpeedCadence;
    FaderLabel *labelCadence;
    FaderLabel *labelFEC;
    FaderLabel *labelOxygen;
    FaderLabel *labelPower;
    FaderLabel *labelCtPower;

    /// Battery status
    QWidget *widgetBattery;
    FaderLabel *labelBattery;
    FaderLabel *labelBatteryStatus;

    bool isAskingUserQuestion;


    /// Achievement window
    int m_lastAchievementMinute = 0;
    QString m_profileNote;   ///< test result save status, shown on the post-workout panel
    AchievementToast *m_achievementToast = nullptr;
    TrendChart *m_balanceTrend = nullptr;
    TrendChart *m_oxygenTrend  = nullptr;

    // Post-workout summary: achievements earned this session
    QList<Achievement> earnedAchievements;

    // Post-workout upload panel and stored FIT file info
    class PostWorkoutPanel *widgetPostWorkout = nullptr;
    class QPushButton *m_summaryTab = nullptr;   ///< minimized post-workout panel
    void startRideOnClock();
    void minimizePostWorkoutPanel();
    void restorePostWorkoutPanel();
    void placePostWorkoutOverlays();
    QString fitFilePath;
    QString fitFileName;
    QString fitFileDescription;


    QString msgPairingDone;
    bool hrPairingDone;
    bool scPairingDone;
    bool cadencePairingDone;
    bool powerPairingDone;
    bool fecPairingDone;
    bool oxygenPairingDone;


    /// Identify sensors (solo)
    Sensor sensorHr;
    Sensor sensorCadence;
    Sensor sensorPower;
    Sensor sensorFEC;
    Sensor sensorOxygen;


    bool usingHr;
    bool usingCadence;
    bool usingPower;
    bool usingPowerSensorForCadence;
    bool usingOxygen;

    int trainerControlUserId;


    void checkPairingCompleted();


    QString bakStylesheet;
    bool isTransparent;
    bool wasFullscreenOnOpen;
    bool isFullScreenFlag;
    QSize lastNormalSize;
    Ui::WorkoutDialog *ui;


    QHash<int,int> hashControlList; //addId, hubId


    Workout workout;
    bool isTestWorkout;
    DataWorkout *m_dataWorkout = nullptr;
    DataWorkout *m_secondaryWorkout = nullptr;   ///< dual recording, power from the 2nd meter
    QString m_mainPowerName;
    QString m_secondaryPowerName;
    double m_secondaryPowerSum = 0;
    int m_secondaryPowerSamples = 0;
    bool m_secondaryPowerSeen = false;
    QList<QPair<qint64, int>> m_mainPowerWindow;       ///< last 3 s, for the 2nd-meter gap
    QList<QPair<qint64, int>> m_secondaryPowerWindow;
    QTimer *m_secondaryStaleTimer = nullptr;
    void showSecondaryPower(int watts);
    void showSecondaryReading(int watts, const QString &gap, bool record);
    SoundPlayer *soundPlayer;

    QTimer *timer_sec;

    Account *account;
    Settings *settings;
    ManagerAchievement *achievementManager;


    // For Rolling Averaging Power
    //    QQueue<double> queuePower;
    //to calculate mean every second ,[0] = Rider#1
    SensorSecondAccumulator m_secondSamples{1};
    bool powerBalanceDataSeen = false; ///< a balance-capable power meter has reported


    double lastIntervalEndTime_sec;

    //to determine pausedTime
    int lastIntervalTotalTimePausedWorkout_msec;
    int totalTimePausedWorkout_msec;

    int lastIntervalEndTime_msec;
    double timeElapsed_sec;

    // The clock thread ticks every 25ms (40Hz) so virtual-speed physics stays
    // smooth, but the three scrolling mini-graphs only need a fraction of that
    // to look fluid (their data changes at the ~1-4Hz sensor rate). Coalesce
    // their replot() calls to this cadence instead of replotting 40x/sec.
    // The bottom mini-graphs scroll on their own ~60 fps timer, between the
    // clock's 25 ms ticks, so frames are evenly spaced.
    void scrollMiniGraphs();
    QTimer        *m_miniGraphTimer = nullptr;
    QElapsedTimer  m_sinceClockTick;
    double         m_lastClockElapsed_msec = -1.0;
    double         m_lastScrolled_msec = -1.0;
    bool           m_clockAdvancing = false;

    QTime timeWorkoutRemaining;
    QTime timeElapsedTotal;
    QTime m_elapsedAtFinish;
    QElapsedTimer m_sinceFinish;          ///< riding on after the finish: the elapsed time keeps going
    QTimer *m_rideOnClockTimer = nullptr;
    // Past the finish the activity stays open until the ride is saved (Save
    // ride, End ride or closing the window): riding on is part of it.
    bool m_finishUnsaved = false;
    bool m_closeWhenUploaded = false;
    double m_finishElapsedSec = 0.0;
    QString m_finishSnapshotPath;
    QTimer *m_rideOnRecordTimer = nullptr;
    DeviceCounter m_rowerDistance;
    DeviceCounter m_rowerStrokes;
    bool recordingSamples() const { return (!isWorkoutPaused && !isWorkoutOver) || m_finishUnsaved; }
    void keepRecordingPastTheFinish();
    void recordRideOnSecond();
    void saveFinishedRide();
    void fillFitFileFields(const QString &fitFilename);
    QTime timeInterval;


    bool isWorkoutStarted = false;
    bool isWorkoutOver = false;
    bool isWorkoutPaused = true;

    bool groupKeepsGoing() const;
    bool m_leavingRide = false;
    QPointer<GroupSession> m_groupSession;
    GroupCourseRide *m_groupCourse = nullptr;   // goes with the course view
    GroupRideCoordinator *m_groupRide = nullptr;

    void passTargetToCourse();
    std::optional<CourseRecords::Ride> bestOnCourse() const;
    void stepRace();
    void noteCourseRecords();   // climb times at each top, the ride at the finish
    void showFinishPlace();
    double m_groupStartLagSec = 0.0;   // how much later than the room's start your clock began
    double raceTrainerSlopePercent() const;
    std::unique_ptr<RaceSimulation> m_race;
    bool m_workoutOnCourse = false;
    bool m_botsFollowWorkout = false;   // the bots ride the workout's targets too
    bool m_courseRidingOn = false;   // "Keep riding" after a course's finish
    void rideOnAfterCourse();
    void followRoadSlope();
    bool isCourseRide() const { return m_race && !m_workoutOnCourse; }
    void showRaceView();
    std::unique_ptr<CourseRecords> m_courseRecords;   // your bests on the course: the ghost and climb times
    qsizetype m_climbEffortsSeen = 0;
    bool m_courseRecordsFinished = false;
    CourseRideSummary m_courseSummary;   // laps, climbs and finish, against your bests
    void showHeldInGroup();
    int m_heldShownSec = 0;
    int m_courseLapsSeen = -1;   // of a ride joined late
    double m_courseLapStartSec = 0.0;
    void noteCourseLaps();
    void writeCourseLap(bool last);
    RaceView *m_raceView = nullptr;
    QTimer *m_raceTimer = nullptr;
    static constexpr int kRaceFrameMs = 33;
    static constexpr int kRaceSmoothFrameMs = 16;       // 60 a second on a PC with room for it
    static constexpr double kRaceSmoothCostMs = 12.0;   // a frame's CPU cost under this: 60
    static constexpr double kRaceBackTo30CostMs = 14.5; // over this at 60: back to 30
    double m_raceCostMs = 0.0;
    // Simulated rides with MT_FAST_FORWARD set: ] and [ run the course
    // faster to look it over; a warped ride saves no course records.
    int m_raceWarp = 1;
    bool m_raceWarped = false;
    static constexpr int kRaceSlowFrameMs = 50;
    static constexpr double kRaceSlowPaintMs = 28.0;   // over this, 20 frames a second
    static constexpr double kRaceFastPaintMs = 22.0;   // back to 30 under this
    QElapsedTimer m_raceClock;
    std::array<QElapsedTimer, 2> m_pedallingSince;   ///< before the start, by cadence and by power: valid while the rider pedals
    CourseSoundPlayer *m_courseSound = nullptr;   // made at the first metre with sounds on
    int m_racePowerW = 0;
    int m_raceCadence = 0;
    int m_raceHeartRate = 0;
    qint64 m_racePowerAtMs = 0;
    bool testResultShown;
    /// One automatic refresh-and-retry when a Strava upload answers 401.


    KeepAwake m_keepAwake;   // no screen saver or sleep while this window is open
#ifdef Q_OS_MAC
    MacUtils macUtil;
#endif

    bool bignoreClickPlot;
    QTimer *timerIgnoreClickPlot;

    ///------ Sounds ----------------------
    QTimer *timerCheckToActivateSound;
    bool soundsActive;

    TargetAlert m_powerAlert;
    TargetAlert m_cadenceAlert;
    ///---------------------------------------

    MapTestTracker m_mapTest;


    int currentTargetPower;
    int currentTargetPowerRange;
    int currentTargetCadence;
    int currentTargetCadenceRange;

    Interval currentIntervalObj;
    int currentInterval;
    bool changeIntervalDisplayNextSecond;
    bool ignoreCondition;

    int currentWorkoutDifficultyPercentage; //0 = Normal

    ///------ Sensor dropout auto-pause ----------------------
    qint64 m_lastPowerMs       = 0;  ///< Timestamp (ms) of last valid power reading
    qint64 m_lastHrMs          = 0;  ///< Timestamp (ms) of last valid HR reading
    bool   m_dropoutPaused     = false; ///< True when workout is paused due to dropout
    QString m_dropoutMessage;
    int    m_recoveryCountdown = 0;  ///< Countdown (s) before auto-resume after recovery
    QTimer *m_dropoutWatchdog  = nullptr;
    ///-------------------------------------------------------

    /// Battery warning tracking (issue #156): sensorType → last warned percentage.
    /// A warning is suppressed for a sensor unless the level drops ≥ 5 % below
    /// the level at which the last warning was shown.
    QHash<QString, int> m_warnedBatteryLevels;

    WorkoutPlot *mainPlot;
    friend class DialogConfig;

    // ERG mode resistance smoothing
    QTimer    *m_ergSmoothTimer   = nullptr;
    double     m_ergSmoothFrom    = 0.0;    ///< Starting watts when ramp began
    double     m_ergSmoothTo      = 0.0;    ///< Target watts for the ramp
    double     m_ergSmoothLast    = 0.0;    ///< Most-recently emitted watts (for mid-ramp retargeting)
    int        m_ergSmoothStep    = 0;      ///< Steps elapsed so far
    int        m_ergSmoothSteps   = 0;      ///< Total steps in current ramp
    int        m_ergSmoothDeviceId   = -1;     ///< device id to target

    void startErgSmoothing(double fromWatts, double toWatts);
    void forgetErgTarget();
    void stopErgSmoothing();
    void ergSmoothStep();
};

#endif // WORKOUTDIALOG_H
