// MainWindow's demo and test tooling: the --screenshots tour, the
// --sensor-check BLE validation run and the demo workout view. Kept out
// of mainwindow.cpp so product code and tooling don't interleave.
#include <QPainter>
#include "mainwindow.h"
#include "clock.h"
#include "setting_keys.h"
#include "ui_mainwindow.h"

#include <QDebug>
#include <QSettings>
#include <QSet>
#include <QDateTime>
#include <QMessageBox>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QApplication>
#include <QFileDialog>
#include <QElapsedTimer>
#include <QScreen>
#include <QPointer>
#include <QTimer>
#include <QDir>
#include <cmath>
#include <QFile>
#include <QTextStream>
#include <QGuiApplication>
#include <QStyleHints>
#include <QScopeGuard>
#include <functional>
#include <QLabel>
#include <QTableView>

#include "util.h"
#include "bottombar.h"
#include "sensorstatusstrip.h"
#ifndef GC_WASM_BUILD
#include "sensor_connector.h"
#endif
#include "infowidget.h"
#ifndef GC_WASM_BUILD
#include "device_session.h"
#include "btle_hub.h"
#endif
#include "logger.h"
#include "environnement.h"
#include "soundplayer.h"
#include "settingspage.h"
#include "workoutdialog.h"
#include "racecourse.h"
#include "raceview.h"
#include "countryflags.h"
#include "ridersettings.h"
#include "workout.h"
#include "mycreatorplot.h"
#include "importerworkout.h"
#include "importerworkoutzwo.h"
#include "intervalsicudao.h"
#include "xmlutil.h"
#include "managerachievement.h"
#include "racesimulation.h"
#include "groupconfig.h"
#include "groupsession.h"
#include "groupworkoutcodec.h"
#include "simulator_hub.h"
#include <QKeyEvent>
#include "networkmonitor.h"
#include "dialogkeyboardshortcuts.h"
#include "apptheme.h"

#include <QDir>
#include <QMenu>
#include <QRegularExpression>
#include <QWebEngineView>
#include <QWebEngineProfile>
#include <QWebEngineScript>
#include <QWebEnginePage>
#include <QWebEngineScriptCollection>
#include <QWebChannel>
#ifndef GC_WASM_BUILD
#include <QtWebEngineCore/QWebEngineDownloadRequest>
#endif
#include "myqwebenginepage.h"

#include "extrequest.h"
#include "strava_service.h"
#ifdef GC_WASM_BUILD
#include "btle_scanner_dialog_wasm.h"
#else
#include "btle_scanner_dialog.h"
#include "btle_sensor_store.h"
#endif
#include "sensorswidget.h"
#include "tab_intervals_icu.h"
#include "calendargrid.h"
#include "asyncdialogs.h"
#include "groupconfig.h"
#include "groupsession.h"
#include "groupworkoutcodec.h"

namespace {

/// A demo week for the calendar screenshot: rides done on the days before
/// today, workouts planned from today on, as if from Intervals.icu.
QVector<CalendarGrid::Entry> demoCalendarWeek()
{
    struct Step { int seconds; double from; double to; };
    auto ride = [](const QVector<Step> &steps) {
        int total = 0;
        for (const Step &step : steps)
            total += step.seconds;
        constexpr int kPoints = 160;
        QVector<float> power;
        power.reserve(kPoints);
        for (int point = 0; point < kPoints; ++point) {
            double at = (point + 0.5) * total / kPoints;
            double target = 0.0;
            for (const Step &step : steps) {
                if (at <= step.seconds) {
                    target = step.from + (step.to - step.from) * at / step.seconds;
                    break;
                }
                at -= step.seconds;
            }
            const double wobble = 0.025 * std::sin(point * 1.7) + 0.015 * std::sin(point * 4.3);
            power.append(static_cast<float>(target + wobble));
        }
        return power;
    };
    auto zwo = [](const char *name, const char *steps) {
        return ImporterWorkoutZwo::importFromByteArray(
            QByteArray("<workout_file><name>") + name + "</name><sportType>bike</sportType><workout>" + steps
                + "</workout></workout_file>",
            QString::fromLatin1(name));
    };
    const QDate today = QDate::currentDate();
    const QDate monday = today.addDays(1 - today.dayOfWeek());
    QVector<CalendarGrid::Entry> entries;
    auto ridden = [&](int day, const char *name, const QVector<Step> &steps) {
        if (monday.addDays(day) >= today)
            return;
        CalendarGrid::Entry entry;
        entry.date = monday.addDays(day);
        entry.name = QString::fromLatin1(name);
        entry.type = TabIntervalsIcu::tr("Ridden");
        for (const Step &step : steps)
            entry.durationSec += step.seconds;
        entry.ridden = true;
        entry.ridePowerFtp = ride(steps);
        entries.append(entry);
    };
    ridden(0, "Sweet Spot 3x12", {{600, 0.5, 0.75}, {720, 0.86, 0.86}, {300, 0.55, 0.55}, {720, 0.86, 0.86}, {300, 0.55, 0.55},
                                  {720, 0.86, 0.86}, {480, 0.65, 0.45}});
    ridden(1, "Endurance 75 min", {{600, 0.5, 0.68}, {3600, 0.68, 0.68}, {300, 0.6, 0.45}});
    ridden(3, "VO2 Max 5x3", {{600, 0.5, 0.75}, {180, 1.15, 1.15}, {180, 0.5, 0.5}, {180, 1.15, 1.15}, {180, 0.5, 0.5},
                              {180, 1.15, 1.15}, {180, 0.5, 0.5}, {180, 1.15, 1.15}, {180, 0.5, 0.5}, {180, 1.15, 1.15},
                              {420, 0.6, 0.45}});
    ridden(5, "Long Ride", {{900, 0.5, 0.7}, {6300, 0.7, 0.66}, {600, 0.6, 0.45}});
    auto planned = [&](int day, const char *name, const char *steps) {
        const QDate date = monday.addDays(day);
        if (date < today)
            return;
        CalendarGrid::Entry entry;
        entry.date = date;
        entry.name = QString::fromLatin1(name);
        entry.type = QStringLiteral("Ride");
        entry.eventId = QStringLiteral("demo-%1").arg(day);
        entry.plan = zwo(name, steps);
        entry.durationSec = static_cast<int>(entry.plan->getDurationQTime().msecsSinceStartOfDay() / 1000);
        entries.append(entry);
    };
    planned(2, "Recovery Spin", "<SteadyState Duration=\"2700\" Power=\"0.55\"/>");
    planned(4, "Tempo 3x15", "<Warmup Duration=\"600\" PowerLow=\"0.5\" PowerHigh=\"0.75\"/>"
                             "<IntervalsT Repeat=\"3\" OnDuration=\"900\" OffDuration=\"300\" OnPower=\"0.83\" OffPower=\"0.55\"/>"
                             "<Cooldown Duration=\"600\" PowerLow=\"0.65\" PowerHigh=\"0.45\"/>");
    planned(6, "Threshold 2x20", "<Warmup Duration=\"600\" PowerLow=\"0.5\" PowerHigh=\"0.75\"/>"
                                 "<SteadyState Duration=\"1200\" Power=\"0.97\"/><SteadyState Duration=\"300\" Power=\"0.55\"/>"
                                 "<SteadyState Duration=\"1200\" Power=\"0.97\"/>"
                                 "<Cooldown Duration=\"600\" PowerLow=\"0.65\" PowerHigh=\"0.45\"/>");
    return entries;
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────
// Screenshot mode
//
// Invoked via `--screenshots [dir]` CLI flag.  MainWindow is shown without a
// login dialog and a timer-driven state machine navigates through the key UI
// views, capturing one PNG per view.  The app quits automatically when done.
// ─────────────────────────────────────────────────────────────────────────────

// Delays (ms) applied AFTER completing each step, before starting the next.
// Indexed by the step index that just finished: ssDelays[step] → next step.
constexpr double kScreenshotTimeScale = 40.0;

static const int ssDelays[] = {
    800,   // after step  0 (captured main window)      → switch to WorkoutCreator
    1000,  // after step  1 (loaded WorkoutCreator)     → capture WorkoutCreator
    500,   // after step  2 (captured WorkoutCreator)   → launch WorkoutDialog
    26000, // after step  3 (started the demo at 40x)  → capture it about halfway (~17 of 35 min)
    200,   // after step  4 (captured workout)          → close WorkoutDialog
    0,     // after step  5 (closed WorkoutDialog)      → (unused)
    0,     // after step  6 (unused)
    500,   // after step  7 (unused)                    → switch to Intervals.icu
    1500,  // after step  8 (switched to Intervals.icu) → capture Intervals.icu
    0,     // after step  9 (captured Intervals.icu)    → (unused)
    0,     // after step 10 (unused)
    500,   // after step 11 (unused)                    → switch to History
    1500,  // after step 12 (switched to History)       → capture History
};

Workout MainWindow::makeDemoWorkout() const
{
    // Build a representative structured threshold workout for screenshots.
    Interval i1;
    i1.setTime(QTime(0, 10, 0));
    i1.setDisplayMsg(tr("Warm-up Build"));
    i1.setPowerStepType(Interval::PROGRESSIVE);
    i1.setTargetFTP_start(0.60); i1.setTargetFTP_end(0.75); i1.setTargetFTP_range(10);
    i1.setRightPowerTarget(-1.0);
    i1.setCadenceStepType(Interval::FLAT);
    i1.setTargetCadence_start(85); i1.setTargetCadence_end(90); i1.setTargetCadence_range(5);

    Interval i2;
    i2.setTime(QTime(0, 8, 0));
    i2.setDisplayMsg(tr("Threshold Interval"));
    i2.setPowerStepType(Interval::FLAT);
    i2.setTargetFTP_start(0.95); i2.setTargetFTP_end(0.95); i2.setTargetFTP_range(5);
    i2.setRightPowerTarget(-1.0);
    i2.setCadenceStepType(Interval::FLAT);
    i2.setTargetCadence_start(90); i2.setTargetCadence_end(90); i2.setTargetCadence_range(5);

    Interval i3;
    i3.setTime(QTime(0, 4, 0));
    i3.setDisplayMsg(tr("Recovery"));
    i3.setPowerStepType(Interval::FLAT);
    i3.setTargetFTP_start(0.50); i3.setTargetFTP_end(0.50); i3.setTargetFTP_range(10);
    i3.setRightPowerTarget(-1.0);
    i3.setCadenceStepType(Interval::FLAT);
    i3.setTargetCadence_start(80); i3.setTargetCadence_end(80); i3.setTargetCadence_range(10);

    Interval i4;
    i4.setTime(QTime(0, 8, 0));
    i4.setDisplayMsg(tr("Threshold Interval"));
    i4.setPowerStepType(Interval::FLAT);
    i4.setTargetFTP_start(0.95); i4.setTargetFTP_end(0.95); i4.setTargetFTP_range(5);
    i4.setRightPowerTarget(-1.0);
    i4.setCadenceStepType(Interval::FLAT);
    i4.setTargetCadence_start(90); i4.setTargetCadence_end(90); i4.setTargetCadence_range(5);

    Interval i5;
    i5.setTime(QTime(0, 5, 0));
    i5.setDisplayMsg(tr("Cool Down"));
    i5.setPowerStepType(Interval::PROGRESSIVE);
    i5.setTargetFTP_start(0.65); i5.setTargetFTP_end(0.50); i5.setTargetFTP_range(10);
    i5.setRightPowerTarget(-1.0);
    i5.setCadenceStepType(Interval::FLAT);
    i5.setTargetCadence_start(85); i5.setTargetCadence_end(85); i5.setTargetCadence_range(10);

    QList<Interval> intervals;
    intervals << i1 << i2 << i3 << i4 << i5;

    return Workout("screenshot_demo.workout", Workout::USER_MADE, intervals,
                   tr("My Threshold Workout"), "MaximumTrainer",
                   tr("A structured threshold workout"), "Base", Workout::T_THRESHOLD);
}

void MainWindow::launchDemoWorkout()
{
    ftb->setCurrentIndex(0);
    ui->tabWidget_workout->setCurrentIndex(0);

    m_ssSimHub = new SimulatorHub(this);
    m_ssSimHub->setRowingMode(account->rowing_mode); // demo follows the app mode
    m_ssWorkoutDlg = new WorkoutDialog(makeDemoWorkout(), lstRadio, this);

    connectSimulatorHub(m_ssSimHub, m_ssWorkoutDlg);

    m_ssSimHub->start();
    m_ssWorkoutDlg->enableTrainerControl();   // demo represents a trainer workout (shows the gear UI)
    m_ssWorkoutDlg->show();
    m_ssWorkoutDlg->raise();
    m_ssWorkoutDlg->activateWindow();
    QCoreApplication::processEvents();
}

// ── BLE sensor-check (headless) ──────────────────────────────────────────────
// Drives a demo workout, then injects each sensor type one at a time and grabs
// a screenshot per type, while capturing the trainer-control output (setLoad /
// setSlope) so ERG can be regression-checked.
void MainWindow::runSensorCheck(const QString &outDir)
{
    QDir().mkpath(outDir);
    m_scOutDir = outDir;
    m_scStep = 0;
    m_scReport.clear();
    m_scLoadLog.clear();

    if (auto *acct = qApp->property("Account").value<Account*>())
        acct->isOffline = true;

    // Make every per-metric widget visible so each injected sensor is observable
    // (oxygen and L/R balance are off by default), and use the plain video pane
    // so the metric band is unobstructed.
    account->show_hr_widget            = true;
    account->show_power_widget         = true;
    account->show_cadence_widget       = true;
    account->show_calories_widget      = true;
    account->show_oxygen_widget        = true;
    account->show_power_balance_widget = true;
    account->display_video             = 0;
    account->start_trigger             = Account::StartByButton;

    resize(1280, 900);
    move(60, 40);

    // Reuse the demo-workout setup (creates m_ssSimHub + m_ssWorkoutDlg, wires
    // the sim's sensor signals to the dialog, and shows it).
    launchDemoWorkout();

    // Stop the simulator feed so each manually-injected sensor value is the only
    // thing on screen when grabbed (otherwise the sim overwrites it next tick).
    if (m_ssSimHub) m_ssSimHub->stop();

    // Capture trainer-control output — proves ERG actually drives the trainer
    // (the regression class where trainerControlUserId stayed -1 and nothing was
    // sent). Pretend a controllable trainer is wired.
    connect(m_ssWorkoutDlg, &WorkoutDialog::setLoad, this, [this](int deviceId, double watts) {
        m_scLoadLog << QStringLiteral("setLoad  dev=%1  %2 W").arg(deviceId).arg(watts, 0, 'f', 1);
    });
    connect(m_ssWorkoutDlg, &WorkoutDialog::setSlope, this, [this](int deviceId, double grade) {
        m_scLoadLog << QStringLiteral("setSlope dev=%1  grade=%2").arg(deviceId).arg(grade, 0, 'f', 3);
    });
    m_ssWorkoutDlg->enableTrainerControl();

    // Start the workout so targets/ERG engage (then loads should be emitted).
    QMetaObject::invokeMethod(m_ssWorkoutDlg, "start_or_pause_workout", Qt::QueuedConnection);

    QTimer::singleShot(3000, this, &MainWindow::sensorCheckNextStep);
}

void MainWindow::sensorCheckNextStep()
{
    const int step = m_scStep++;
    auto grab = [this](const QString &name) {
        if (!m_ssWorkoutDlg) return;
        m_ssWorkoutDlg->raise();
        QCoreApplication::processEvents();
        m_ssWorkoutDlg->grab().save(m_scOutDir + QLatin1String("/sensor_") + name + QLatin1String(".png"), "PNG");
    };
    if (!m_ssWorkoutDlg) { qApp->quit(); return; }

    switch (step) {
    case 0:   // Heart rate
        m_ssWorkoutDlg->HrDataReceived(1, 152);
        grab(QStringLiteral("hr"));
        m_scReport << QStringLiteral("HR       : injected 152 bpm   -> sensor_hr.png");
        break;
    case 1:   // Power
        m_ssWorkoutDlg->PowerDataReceived(1, 255);
        grab(QStringLiteral("power"));
        m_scReport << QStringLiteral("POWER    : injected 255 W     -> sensor_power.png");
        break;
    case 2:   // Cadence
        m_ssWorkoutDlg->CadenceDataReceived(1, 92);
        grab(QStringLiteral("cadence"));
        m_scReport << QStringLiteral("CADENCE  : injected 92 rpm    -> sensor_cadence.png");
        break;
    case 3:   // Speed
        m_ssWorkoutDlg->VirtualSpeedDataReceived(1, 34.5 / 3.6, 0.0);
        grab(QStringLiteral("speed"));
        m_scReport << QStringLiteral("SPEED    : injected 34.5 km/h (virtual, Workout card) -> sensor_speed.png");
        break;
    case 4:   // Oxygen (Moxy SmO2 / tHb)
        m_ssWorkoutDlg->OxygenValueChanged(1, 62.0, 12.5);
        grab(QStringLiteral("oxygen"));
        m_scReport << QStringLiteral("OXYGEN   : injected 62%/12.5  -> sensor_oxygen.png");
        break;
    case 5:   // L/R balance + pedal metrics (now decoded + wired)
        m_ssWorkoutDlg->PowerBalanceDataReceived(1, 53);
        grab(QStringLiteral("balance_only"));  // what a Bluetooth power meter provides
        m_scReport << QStringLiteral("BALANCE  : Right 53%% -> sensor_balance_only.png (decoded from CPM 0x2A63)");
        break;
    case 6:   // ERG / trainer-control output captured since start
        grab(QStringLiteral("erg"));
        m_scReport << QStringLiteral("ERG/CTRL : %1 trainer-control command(s) captured:").arg(m_scLoadLog.size());
        for (const QString &l : m_scLoadLog)
            m_scReport << QStringLiteral("           ") + l;
        if (m_scLoadLog.isEmpty())
            m_scReport << QStringLiteral("           *** NONE — ERG is NOT driving the trainer (regression!) ***");
        break;
    default: {
        QFile f(m_scOutDir + QLatin1String("/sensor_check_report.txt"));
        if (f.open(QIODevice::WriteOnly | QIODevice::Text))
            QTextStream(&f) << m_scReport.join(QLatin1Char('\n')) << '\n';
        qInfo().noquote() << "\n===== SENSOR CHECK REPORT =====\n" << m_scReport.join(QLatin1Char('\n'));
        qApp->quit();
        return;
    }
    }
    QTimer::singleShot(900, this, &MainWindow::sensorCheckNextStep);
}


void MainWindow::startScreenshotMode(const QString &outputDir)
{
    qInfo() << "Screenshot mode: output dir =" << outputDir;
    QDir().mkpath(outputDir);
    m_ssOutputDir = outputDir;
    m_ssStep      = 0;

    // The device bar as a rider sees it, without touching Bluetooth.
    auto *demoBar = new SensorStatusStrip(this);
    demoBar->setAutoHide(false);
    demoBar->layout()->setContentsMargins(4, 2, 4, 2);
#ifndef GC_WASM_BUILD
    // The saved sensors, as on the Devices page, shown connected.
    for (const SensorConnector::Slot &slot : SensorConnector::slotsFor(BtleSensorStore::loadAll(), account->rowing_mode)) {
        demoBar->addSensor(int(slot.role), BtleSensorStore::roleDisplayName(slot.role), slot.saved.name);
        demoBar->setState(int(slot.role), SensorStatusStrip::State::Connected);
    }
#endif
    if (account->use_zwift_click)
        demoBar->addSensor(1000, tr("Zwift Click"));   // shown searching, as before it wakes
    ui->widget_bottomMenu->setStatusWidget(demoBar);

    // Force offline so WorkoutDialog skips the online session check.
    // There is no server to reach in screenshot/CI mode, and the blocking
    // "could not retrieve session" message-box that appears after 3 failed
    // putAccount retries would otherwise cause the child process to hang.
    // Note: MainWindow already obtains the Account singleton via
    // qApp->property("Account") in many other methods; this is consistent
    // with that established pattern for an inherently offline code-path.
    if (auto *acct = qApp->property("Account").value<Account*>())
        acct->isOffline = true;

    // Navigate ALL WebEngine views (including nested ones in child widgets) to
    // blank HTML.  External pages depend on jQuery / RxJS loaded from CDN; in
    // a CI environment without internet access the CDN requests fail, producing
    // console errors and, in some configurations (macOS, Windows), crashes.
    // Using findChildren covers webView_workouts (Main_WorkoutPage) and
    // webView_createWorkout (WorkoutCreator) in addition to the direct children
    // of MainWindow's UI — all would otherwise try to run jQuery code against
    // a page that never loaded jQuery.
    // (No real QtWebEngine on WASM — QWebEngineView is a stub without Q_OBJECT,
    // so findChildren<QWebEngineView*> would not compile, and there are no web
    // pages to blank anyway.)
#ifndef GC_WASM_BUILD
    static const QString kBlankHtml =
        QStringLiteral("<html><body></body></html>");
    for (auto *wv : findChildren<QWebEngineView*>())
        wv->setHtml(kBlankHtml);
#endif

    resize(1280, 720);
    move(100, 50);
    QCoreApplication::processEvents();

    // Kick off the first step after the window has had time to fully paint.
    QTimer::singleShot(2000, this, &MainWindow::screenshotNextStep);
}

void MainWindow::screenshotNextStep()
{
    const int step = m_ssStep++;

    switch (step) {

    // ── Step 0: main window – workout list ────────────────────────────────
    case 0:
        ftb->setCurrentIndex(0);
        ui->tabWidget_workout->setCurrentIndex(0);
        QCoreApplication::processEvents();
        // Down to the stretch of the list with the most hard workouts, so the
        // graphs show their orange and red zones, not only endurance blue.
        if (auto *workoutTable = findChild<QTableView *>(QStringLiteral("tableView_workout")); workoutTable && workoutTable->model()) {
            const QAbstractItemModel *workoutModel = workoutTable->model();
            int maxFtpColumn = -1;
            for (int column = 0; column < workoutModel->columnCount(); ++column)
                if (workoutModel->headerData(column, Qt::Horizontal).toString() == tr("Max FTP"))
                    maxFtpColumn = column;
            constexpr int kRowsShown = 8;
            constexpr int kHardPercent = 106;   // orange zones
            constexpr int kRedPercent = 120;    // red beyond
            int bestRow = 0;
            int bestHard = -1;
            for (int row = 0; maxFtpColumn >= 0 && row + kRowsShown <= workoutModel->rowCount(); ++row) {
                int hard = 0;
                for (int shown = row; shown < row + kRowsShown; ++shown) {
                    const int maxFtp = workoutModel->index(shown, maxFtpColumn).data().toInt();
                    hard += (maxFtp >= kHardPercent ? 1 : 0) + (maxFtp > kRedPercent ? 2 : 0);
                }
                if (hard > bestHard) {
                    bestHard = hard;
                    bestRow = row;
                }
            }
            workoutTable->scrollTo(workoutModel->index(bestRow, 0), QAbstractItemView::PositionAtTop);
            QCoreApplication::processEvents();
        }
        grab().save(m_ssOutputDir + QLatin1String("/screenshot_main_window.png"), "PNG");
        qInfo() << "Screenshot: main_window";
        ftb->setCurrentIndex(m_tabs.settings);
        for (const auto &[section, name] : std::initializer_list<std::pair<SettingsPage::Section, const char *>>{
                 {SettingsPage::Section::Profile, "settings_profile"},
                 {SettingsPage::Section::Accounts, "settings_accounts"},
                 {SettingsPage::Section::Ride, "settings_ride"},
                 {SettingsPage::Section::RideScreen, "settings_ride_screen"},
                 {SettingsPage::Section::Sounds, "settings_sounds"},
                 {SettingsPage::Section::Media, "settings_media"},
                 {SettingsPage::Section::Courses, "settings"},
                 {SettingsPage::Section::General, "settings_general"},
                 {SettingsPage::Section::Logs, "settings_logs"},
                 {SettingsPage::Section::Help, "settings_help"}}) {
            dconfig->showSection(section);
            QCoreApplication::processEvents();
            grab().save(m_ssOutputDir + QStringLiteral("/screenshot_%1.png").arg(QLatin1String(name)), "PNG");
        }
        dconfig->showSection(SettingsPage::Section::Profile);
        qInfo() << "Screenshot: settings";
        ftb->setCurrentIndex(m_tabs.courses);
        QCoreApplication::processEvents();
        grab().save(m_ssOutputDir + QLatin1String("/screenshot_courses.png"), "PNG");
        qInfo() << "Screenshot: courses";
        ftb->setCurrentIndex(m_tabs.intervals);
        ui->tab_intervals_icu->showPreview(demoCalendarWeek());
        QCoreApplication::processEvents();
        grab().save(m_ssOutputDir + QLatin1String("/screenshot_calendar.png"), "PNG");
        qInfo() << "Screenshot: calendar";
        // The Devices page hosts sensor pairing plus the trainer/sensor settings.
        ftb->setCurrentIndex(m_tabs.devices);
        QCoreApplication::processEvents();
        grab().save(m_ssOutputDir + QLatin1String("/screenshot_sensors.png"), "PNG");
        qInfo() << "Screenshot: sensors";
        ftb->setCurrentIndex(0);
        QCoreApplication::processEvents();
        break;

    // ── Step 1: switch to WorkoutCreator and load demo workout ───────────
    case 1:
        ftb->setCurrentIndex(0);
        ui->tabWidget_workout->setCurrentIndex(1);
        ui->tab_create->editWorkout(makeDemoWorkout());
        QCoreApplication::processEvents();
        break;

    // ── Step 2: capture WorkoutCreator ───────────────────────────────────
    case 2:
        grab().save(m_ssOutputDir + QLatin1String("/screenshot_workout_editor.png"), "PNG");
        qInfo() << "Screenshot: workout_editor";
        break;

    // ── Step 3: launch WorkoutDialog with SimulatorHub (non-modal) ───────
    case 3:
        // A real ride on the simulated sensors, sped up so the shot shows a
        // workout half done rather than the start prompt.
        Clock::setTimeScale(kScreenshotTimeScale);
        // The ERG ramp runs on a real-time timer: at 40x a 3 s ramp would
        // smear every step change over two workout minutes.
        m_ssErgSmoothing = account->erg_smoothing_duration_s;
        account->erg_smoothing_duration_s = 0;
        launchDemoWorkout();
        m_ssSimHub->setTimeScale(kScreenshotTimeScale);
        connect(m_ssWorkoutDlg, &WorkoutDialog::setLoad, m_ssSimHub, &SimulatorHub::setLoad);
        QMetaObject::invokeMethod(m_ssWorkoutDlg, "start_or_pause_workout", Qt::QueuedConnection);
        break;

    // ── Step 4: capture workout running ──────────────────────────────────
    case 4:
        if (m_ssWorkoutDlg) {
            m_ssWorkoutDlg->raise();
            QCoreApplication::processEvents();
            const QImage ride = m_ssWorkoutDlg->grab().toImage();
            ride.save(m_ssOutputDir + QLatin1String("/screenshot_workout_running.png"), "PNG");
            qInfo() << "Screenshot: workout_running";
        }
        break;

    // ── Step 5: close WorkoutDialog ───────────────────────────────────────
    case 5:
        if (m_ssWorkoutDlg) {
            // Use hide() rather than close() to avoid triggering reject() →
            // sureYouWantToQuit() → start_or_pause_workout(), which would
            // show a blocking "save progress?" message-box in screenshot mode.
            m_ssWorkoutDlg->hide();
            delete m_ssWorkoutDlg;
            m_ssWorkoutDlg = nullptr;
        }
        if (m_ssSimHub) {
            m_ssSimHub->stopDecodingMsg();
            delete m_ssSimHub;
            m_ssSimHub = nullptr;
        }
        Clock::setTimeScale(1.0);
        account->erg_smoothing_duration_s = m_ssErgSmoothing;
        QCoreApplication::processEvents();
        break;

    // Steps 6-7 used to capture the removed Studio page.
    case 6:
    case 7:
        break;

    // ── Step 8: switch to Intervals.icu tab (tab 1) ─────────────────────
    case 8:
        ftb->setCurrentIndex(m_tabs.intervals);
        raise();
        activateWindow();
        QCoreApplication::processEvents();
        break;

    // ── Step 9: capture Intervals.icu ────────────────────────────────────
    case 9:
        grab().save(m_ssOutputDir + QLatin1String("/screenshot_activity_history.png"), "PNG");
        qInfo() << "Screenshot: activity_history (Intervals.icu tab)";
        break;

    // Steps 10-11 used to capture the removed Plan page.
    case 10:
    case 11:
        break;

    // ── Step 12: switch to History tab (tab 4) ────────────────────────────
    case 12:
        ftb->setCurrentIndex(m_tabs.history);
        raise();
        activateWindow();
        QCoreApplication::processEvents();
        break;

    // ── Step 13: capture History ─────────────────────────────────────────
    case 13:
        grab().save(m_ssOutputDir + QLatin1String("/screenshot_history.png"), "PNG");
        qInfo() << "Screenshot: history";
        break;

    default:
        scheduleScreenshotQuit();
        return;
    }

    // Schedule the next step after its delay.
    const int numDelays = static_cast<int>(sizeof(ssDelays) / sizeof(ssDelays[0]));
    if (step < numDelays)
        QTimer::singleShot(ssDelays[step], this, &MainWindow::screenshotNextStep);
    else
        scheduleScreenshotQuit();
}

// ─────────────────────────────────────────────────────────────────────────────
// Workout benchmark (--bench-workout [seconds])
//
// Runs the simulated demo workout and reports the CPU the whole process used
// while it ran, as a repeatable baseline for performance work. The first few
// seconds (dialog construction, first layout) are excluded.
// ─────────────────────────────────────────────────────────────────────────────
#if !defined(Q_OS_WIN) && !defined(Q_OS_WASM)
#include <sys/resource.h>

static double processCpuSeconds()
{
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return usage.ru_utime.tv_sec + usage.ru_utime.tv_usec / 1e6
         + usage.ru_stime.tv_sec + usage.ru_stime.tv_usec / 1e6;
}

void MainWindow::runWorkoutBenchmark(int seconds)
{
    // Phase 1: the workout screen open but not started (what a rider sees
    // before pedalling). Phase 2: the workout running.
    struct Window { double cpu; qint64 wallMs; };
    auto measure = [](const Window &start, const QElapsedTimer &wall, const char *label) {
        const double cpu = processCpuSeconds() - start.cpu;
        const double elapsed = (wall.elapsed() - start.wallMs) / 1000.0;
        const QString line = QStringLiteral("BENCH %1: %2 s wall, %3 s CPU, %4 % of one core")
                                 .arg(QLatin1String(label)).arg(elapsed, 0, 'f', 1).arg(cpu, 0, 'f', 2)
                                 .arg(100.0 * cpu / elapsed, 0, 'f', 1);
        fprintf(stderr, "%s\n", qPrintable(line));
        LOG_INFO("Benchmark", line);
        return elapsed;
    };
    launchDemoWorkout();
    auto *wall = new QElapsedTimer;
    wall->start();
    QTimer::singleShot(3000, this, [this, seconds, wall, measure]() {
        const Window idle{processCpuSeconds(), wall->elapsed()};
        QTimer::singleShot(15000, this, [this, seconds, wall, measure, idle]() {
            measure(idle, *wall, "idle (not started)");
            QMetaObject::invokeMethod(m_ssWorkoutDlg, "start_or_pause_workout", Qt::DirectConnection);
            QTimer::singleShot(3000, this, [this, seconds, wall, measure]() {
                const Window running{processCpuSeconds(), wall->elapsed()};
                QTimer::singleShot(seconds * 1000, this, [wall, measure, running]() {
                    measure(running, *wall, "running");
                    delete wall;
                    QCoreApplication::quit();
                });
            });
        });
    });
}
#else
void MainWindow::runWorkoutBenchmark(int seconds)
{
    Q_UNUSED(seconds)
    fprintf(stderr, "--bench-workout is not supported on this platform\n");
    QCoreApplication::quit();
}
#endif


void MainWindow::runDeviceSessionCheck(const QString &outDir)
{
#ifndef GC_WASM_BUILD
    QDir().mkpath(outDir);
    account->use_simulated_sensors = false;
    account->isOffline = true;
    account->start_trigger = Account::StartByButton;   // started from here
    account->display_video = 0;
    resize(1280, 800);
    startDevices();

    auto *clock = new QElapsedTimer;
    clock->start();
    auto *report = new QStringList;
    const auto note = [clock, report](const QString &line) {
        const QString stamped = QStringLiteral("[%1 s] %2").arg(clock->elapsed() / 1000.0, 0, 'f', 1).arg(line);
        qInfo().noquote() << "DeviceSessionCheck" << stamped;
        report->append(stamped);
    };
    const auto finish = [this, outDir, report, clock](int code) {
        grab().save(outDir + QLatin1String("/main_window.png"), "PNG");
        QFile file(outDir + QLatin1String("/report.txt"));
        if (file.open(QIODevice::WriteOnly | QIODevice::Text))
            QTextStream(&file) << report->join(QLatin1Char('\n')) << '\n';
        delete report;
        delete clock;
        QTimer::singleShot(500, qApp, [code]() { qApp->exit(code); });
    };
    const auto findRide = []() -> WorkoutDialog * {
        for (QWidget *top : QApplication::topLevelWidgets())
            if (auto *ride = qobject_cast<WorkoutDialog *>(top))
                if (ride->isVisible())
                    return ride;
        return nullptr;
    };
    // Polls \a done every 250 ms for up to \a timeoutMs, then runs \a next(ok).
    const auto waitFor = [](std::function<bool()> done, int timeoutMs, std::function<void(bool)> next) {
        auto *poll = new QTimer;
        auto *waited = new QElapsedTimer;
        waited->start();
        QObject::connect(poll, &QTimer::timeout, poll, [poll, waited, done, timeoutMs, next]() {
            const bool ok = done();
            if (!ok && waited->elapsed() < timeoutMs)
                return;
            poll->deleteLater();
            delete waited;
            next(ok);
        });
        poll->start(250);
    };
    // Counts power packets the open ride receives, to prove the hub is wired to it.
    auto *packets = new int(0);
    const auto countPower = [this, packets]() {
        *packets = 0;
        if (BtleHub *trainer = m_devices->trainerHub())
            connect(trainer, &BtleHub::signal_power, m_devices, [packets](int, int) { ++*packets; });
    };

    // Nobody pedals during the check, so one 222 W packet goes through the real
    // hub; the open ride's power box must show it (read before the trainer's
    // next real 0 W packet overwrites it).
    const auto ridePowerShows222 = [this, findRide]() {
        BtleHub *trainer = m_devices->trainerHub();
        WorkoutDialog *ride = findRide();
        if (!trainer || !ride)
            return false;
        // The JetBlack reports power over Cycling Power (FTMS power is then ignored).
        trainer->simulateNotification(0x2A63, QByteArray::fromHex("0000de00"));
        auto *box = ride->findChild<QWidget *>(QStringLiteral("wid_2_infoBoxPower"));
        auto *value = box ? box->findChild<QLabel *>(QStringLiteral("label_currentValue")) : nullptr;
        return value && value->text().contains(QLatin1String("222"));
    };

    note(QStringLiteral("session mode %1, %2 device(s)").arg(int(m_devices->mode())).arg(m_devices->items().size()));
    waitFor([this]() { return m_devices->trainerHub() != nullptr; }, 90000,
            [=, this](bool trainerUp) {
        note(trainerUp ? QStringLiteral("trainer connected at startup") : QStringLiteral("FAIL trainer never connected"));
        if (!trainerUp) { finish(1); return; }
        countPower();
        grab().save(outDir + QLatin1String("/main_window_connected.png"), "PNG");

        executeWorkout(makeDemoWorkout());
        WorkoutDialog *first = findRide();
        note(first ? QStringLiteral("ride 1 open") : QStringLiteral("FAIL ride 1 did not open"));
        if (!first) { finish(1); return; }
        const int before = *packets;
        QTimer::singleShot(6000, this, [=, this]() {
            note(QStringLiteral("ride 1: %1 real power packet(s) from the trainer in 6 s").arg(*packets - before));
            const bool wired1 = ridePowerShows222();
            note(wired1 ? QStringLiteral("ride 1 shows power from the trainer hub")
                        : QStringLiteral("FAIL ride 1 is not wired to the trainer hub"));
            if (WorkoutDialog *ride = findRide())
                ride->grab().save(outDir + QLatin1String("/ride1.png"), "PNG");
            if (WorkoutDialog *ride = findRide())
                QMetaObject::invokeMethod(ride, "reject");
            QTimer::singleShot(4000, this, [=, this]() {
                const bool stillUp = m_devices->trainerHub() && m_devices->trainerHub()->isConnected();
                note(stillUp ? QStringLiteral("trainer still connected after closing ride 1")
                             : QStringLiteral("FAIL trainer dropped after closing ride 1"));
                QElapsedTimer *opened = new QElapsedTimer;
                opened->start();
                const int atOpen = *packets;
                executeWorkout(makeDemoWorkout());
                Q_UNUSED(atOpen)
                waitFor(ridePowerShows222, 15000, [=, this](bool flowing) {
                    note(flowing ? QStringLiteral("ride 2 shows power from the trainer hub %1 ms after opening").arg(opened->elapsed())
                                 : QStringLiteral("FAIL ride 2 is not wired to the trainer hub"));
                    if (WorkoutDialog *ride = findRide())
                        if (auto *power = ride->findChild<InfoWidget *>(QStringLiteral("wid_2_infoBoxPower")); power && !power->secondaryReading().isEmpty())
                            note(QStringLiteral("2nd power reading: %1").arg(power->secondaryReading()));
                    delete opened;
                    if (WorkoutDialog *ride = findRide()) {
                        ride->grab().save(outDir + QLatin1String("/ride2.png"), "PNG");
                        QMetaObject::invokeMethod(ride, "reject");
                    }
                    QTimer::singleShot(3000, this, [=, this]() {
                        const bool up = m_devices->trainerHub() && m_devices->trainerHub()->isConnected();
                        note(up ? QStringLiteral("trainer still connected after closing ride 2")
                                : QStringLiteral("FAIL trainer dropped after closing ride 2"));
                        const int trainerKey = int(account->rowing_mode ? BtleSensorRole::Rower : BtleSensorRole::Trainer);
                        m_devices->disconnectDevice(trainerKey);
                        // One background-retry tick must not bring it back.
                        QTimer::singleShot(35000, this, [=, this]() {
                            const bool off = m_devices->trainerHub() == nullptr;
                            note(off ? QStringLiteral("trainer stayed disconnected through a retry tick")
                                     : QStringLiteral("FAIL disconnected trainer came back on its own"));
                            grab().save(outDir + QLatin1String("/main_window_trainer_off.png"), "PNG");
                            m_devices->retry(trainerKey);
                            waitFor([this]() { return m_devices->trainerHub() != nullptr; }, 30000, [=](bool back) {
                                note(back ? QStringLiteral("trainer reconnected on request")
                                          : QStringLiteral("FAIL trainer did not reconnect"));
                                finish(wired1 && stillUp && flowing && up && off && back ? 0 : 1);
                            });
                        });
                    });
                });
            });
        });
    });
#else
    Q_UNUSED(outDir)
    qApp->quit();
#endif
}

void MainWindow::runCourseCheck(const QString &courseId, const QString &outDir, int seconds)
{
    QDir().mkpath(outDir);
    account->use_simulated_sensors = true;
    account->isOffline = true;
    account->start_trigger = Account::StartByButton;   // started from here
    auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
    if (!course) {
        qWarning() << "CourseCheck: no course" << courseId;
        QTimer::singleShot(0, qApp, []() { qApp->exit(2); });
        return;
    }
    // MT_COURSE_CHECK_NAME: how the others see this copy in a group.
    // MT_COURSE_CHECK_LAPS=n: that many laps of a loop.
    if (const int laps = qEnvironmentVariableIntValue("MT_COURSE_CHECK_LAPS"); laps > 0)
        course = course->withLaps(laps);
    // MT_COURSE_CHECK_NO_WORKOUT=1: a free ride to the finish instead.
    // MT_COURSE_CHECK_ROOM=n: the demo workout in a room opened on MT_GROUP_RELAY_URL
    // (its code is logged), started once n riders are in it (--group-sim --join
    // brings some). MT_COURSE_CHECK_APART=1: each at their own distance.
    if (const int riders = qEnvironmentVariableIntValue("MT_COURSE_CHECK_ROOM"); riders > 0) {
        // MT_COURSE_CHECK_FREE=1: one interval without a target instead, everyone on their own watts.
        Interval free;
        free.setTime(QTime(0, 20, 0));
        free.setPowerStepType(Interval::NONE);
        free.setRightPowerTarget(-1.0);
        const Workout freeInterval("free.workout", Workout::USER_MADE, {free}, "Free interval", "MaximumTrainer", "", "Race", Workout::T_OTHERS);
        const bool noWorkout = qEnvironmentVariableIsSet("MT_COURSE_CHECK_NO_WORKOUT");
        const std::optional<Workout> workout = noWorkout ? std::nullopt
            : std::optional<Workout>(qEnvironmentVariableIsSet("MT_COURSE_CHECK_FREE") ? freeInterval : makeDemoWorkout());
        openGroupRoom(workout, *course, qEnvironmentVariable("MT_COURSE_CHECK_NAME", QStringLiteral("Host")), !noWorkout && !qEnvironmentVariableIsSet("MT_COURSE_CHECK_APART"));
    } else
    // MT_COURSE_CHECK_DAILY=1: the demo workout in today's ride, on the day's course (MT_COURSE_CHECK_NO_WORKOUT=1: a free ride in it).
    if (qEnvironmentVariableIsSet("MT_COURSE_CHECK_DAILY")) {
        auto *session = new GroupSession(GroupConfig::relayBaseUrl(), this);
        connect(session, &GroupSession::workoutReceived, this, [this, session](const GroupProtocol::SharedWorkout &shared) {
            session->disconnect(this);
            const std::optional<RaceCourse> todays = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(shared.courseId));
            const bool free = qEnvironmentVariableIsSet("MT_COURSE_CHECK_NO_WORKOUT");
            if (todays)
                startGroupWorkout(free ? std::nullopt : std::optional(makeDemoWorkout()), *todays, session, !free);
        }, Qt::QueuedConnection);
        session->setLook(RiderSettings::yourShape().toWire());
        session->setFlag(CountryFlags::yours());
        session->joinDailyRoom(false, qEnvironmentVariable("MT_COURSE_CHECK_NAME", QStringLiteral("You")));
    } else
    // MT_COURSE_CHECK_JOIN=code: in a room another copy of the app opened that way.
    if (const QString code = qEnvironmentVariable("MT_COURSE_CHECK_JOIN"); !code.isEmpty()) {
        auto *session = new GroupSession(GroupConfig::relayBaseUrl(), this);
        connect(session, &GroupSession::workoutReceived, this, [this, session, course = *course](const GroupProtocol::SharedWorkout &shared) {
            session->disconnect(this);
            if (const std::optional<Workout> workout = GroupWorkoutCodec::decode(shared); workout || shared.isFreeRide())
                startGroupWorkout(workout, course, session, shared.keepTogether);
        }, Qt::QueuedConnection);
        session->setLook(RiderSettings::yourShape().toWire());
        session->setFlag(CountryFlags::yours());
        session->joinRoom(code, qEnvironmentVariable("MT_COURSE_CHECK_NAME", QStringLiteral("Friend")));
    } else
    // MT_COURSE_CHECK_WORKOUT=1: the demo workout on the course, card and all.
    if (qEnvironmentVariableIsSet("MT_COURSE_CHECK_WORKOUT")) {
        m_pendingRaceCourse = *course;
        m_pendingRaceBots = RaceBot::FieldSettings();
        m_pendingWorkoutOnCourse = true;
        executeWorkout(makeDemoWorkout());
        m_pendingRaceCourse.reset();
        m_pendingWorkoutOnCourse = false;
    } else {
        rideCourse(*course, RaceBot::FieldSettings());
    }
    auto *poll = new QTimer(this);
    auto *clock = new QElapsedTimer;
    clock->start();
    connect(poll, &QTimer::timeout, this, [this, poll, clock, outDir, seconds]() {
        WorkoutDialog *ride = nullptr;
        for (QWidget *top : QApplication::topLevelWidgets())
            if (auto *dialog = qobject_cast<WorkoutDialog *>(top); dialog && dialog->isVisible())
                ride = dialog;
        if (!ride) {
            if (clock->elapsed() > 20000) {
                qWarning() << "CourseCheck: FAIL the ride never opened";
                poll->stop();
                qApp->exit(1);
            }
            return;
        }
        auto *view = ride->findChild<RaceView *>();
        if (!view)
            return;
        poll->stop();
        poll->deleteLater();
        // MT_COURSE_CHECK_SIZE=WxH: the window at that size, as on a small screen.
        if (const QStringList size = qEnvironmentVariable("MT_COURSE_CHECK_SIZE").split(QLatin1Char('x')); size.size() == 2) {
            ride->showNormal();
            ride->resize(size.at(0).toInt(), size.at(1).toInt());
        }
        qInfo() << "CourseCheck: ride open, course view on the" << (view->drawsOnGpu() ? "GPU" : "CPU");
        if (const int riders = qEnvironmentVariableIntValue("MT_COURSE_CHECK_ROOM"); riders > 0) {
            auto *everyoneIn = new QTimer(ride);
            connect(everyoneIn, &QTimer::timeout, ride, [ride, view, everyoneIn, riders]() {
                if (view->groupCard().rows.size() < riders)
                    return;
                everyoneIn->stop();
                QMetaObject::invokeMethod(ride, "startClicked");
            });
            everyoneIn->start(500);
        } else if (!qEnvironmentVariableIsSet("MT_COURSE_CHECK_JOIN")) {
            QMetaObject::invokeMethod(ride, "start_or_pause_workout");
        }
        // MT_COURSE_CHECK_PLACES=1: where everyone is on this copy's road, four times a second,
        // to lay beside another copy's.
        if (qEnvironmentVariableIsSet("MT_COURSE_CHECK_PLACES")) {
            auto *places = new QTimer(ride);
            connect(places, &QTimer::timeout, ride, [ride]() {
                if (!ride->race())
                    return;
                QStringList line;
                for (const RaceSimulation::Rider &rider : ride->race()->riders())
                    line << QStringLiteral("%1=%2/%3").arg(rider.name).arg(rider.distanceM, 0, 'f', 2).arg(rider.away ? 1 : 0);
                const RaceSimulation::Rider &you = ride->race()->you();
                line << QStringLiteral("watts %1 km/h %2 saving %3%").arg(you.powerW, 0, 'f', 0).arg(you.speedMps * 3.6, 0, 'f', 1).arg(you.powerSaving * 100.0, 0, 'f', 0);
                qInfo().noquote() << "Places" << QDateTime::currentMSecsSinceEpoch() << line.join(QLatin1Char(' '));
            });
            places->start(250);
        }
        // MT_COURSE_CHECK_FROM_M=m: sets off m metres up the road, to have a long one's far end in a short check.
        if (const int fromM = qEnvironmentVariableIntValue("MT_COURSE_CHECK_FROM_M"); fromM > 0 && ride->race())
            ride->race()->joinLate(fromM, 0.0, 0.0);
        // MT_COURSE_CHECK_WORKOUT_OVER=s: the workout ends after s seconds.
        if (const int overAfterSec = qEnvironmentVariableIntValue("MT_COURSE_CHECK_WORKOUT_OVER"); overAfterSec > 0)
            QTimer::singleShot(overAfterSec * 1000, ride, [ride]() { QMetaObject::invokeMethod(ride, "workoutOver"); });
        // MT_COURSE_CHECK_PAUSE=from,to: paused between those seconds of the check.
        if (const QStringList pause = qEnvironmentVariable("MT_COURSE_CHECK_PAUSE").split(QLatin1Char(',')); pause.size() == 2)
            for (const QString &atSec : pause)
                QTimer::singleShot(atSec.toInt() * 1000, ride, [ride]() { QMetaObject::invokeMethod(ride, "start_or_pause_workout"); });
        // MT_FAST_FORWARD=1 with MT_COURSE_CHECK_WARP=n: ']' n times, to reach a spot sooner.
        const int warps = qEnvironmentVariableIntValue("MT_COURSE_CHECK_WARP");
        for (int press = 0; press < warps; ++press) {
            QKeyEvent faster(QEvent::KeyPress, Qt::Key_BracketRight, Qt::NoModifier, QStringLiteral("]"));
            QApplication::sendEvent(ride, &faster);
        }
        // MT_COURSE_CHECK_WATTS_LOCK=s: the watts lock on after s seconds, then + held a moment.
        if (const int lockAfterSec = qEnvironmentVariableIntValue("MT_COURSE_CHECK_WATTS_LOCK"); lockAfterSec > 0)
            QTimer::singleShot(lockAfterSec * 1000, ride, [ride]() {
                ride->toggleWattsLock();
                constexpr int kPresses = 12;
                for (int press = 0; press < kPresses; ++press)
                    ride->nudgeWattsLock(1);
            });
        // MT_COURSE_CHECK_WARP_TO_M=m: back to real time once you are m metres in
        // (the same spot on every computer, where a time depends on its speed).
        if (const int warpToM = qEnvironmentVariableIntValue("MT_COURSE_CHECK_WARP_TO_M"); warps > 0 && warpToM > 0) {
            auto *watch = new QTimer(ride);
            connect(watch, &QTimer::timeout, ride, [ride, watch, warps, warpToM]() {
                if (!ride->race() || ride->race()->you().distanceM < warpToM)
                    return;
                watch->stop();
                watch->deleteLater();
                for (int press = 0; press < warps; ++press) {
                    QKeyEvent slower(QEvent::KeyPress, Qt::Key_BracketLeft, Qt::NoModifier, QStringLiteral("["));
                    QApplication::sendEvent(ride, &slower);
                }
            });
            watch->start(20);
        }
        // MT_COURSE_CHECK_WARP_FOR=s: back to real time after s seconds.
        if (const int warpForSec = qEnvironmentVariableIntValue("MT_COURSE_CHECK_WARP_FOR"); warps > 0 && warpForSec > 0)
            QTimer::singleShot(warpForSec * 1000, ride, [ride, warps]() {
                for (int press = 0; press < warps; ++press) {
                    QKeyEvent slower(QEvent::KeyPress, Qt::Key_BracketLeft, Qt::NoModifier, QStringLiteral("["));
                    QApplication::sendEvent(ride, &slower);
                }
            });
        auto *shot = new QTimer(this);
        auto *shots = new int(0);
        connect(shot, &QTimer::timeout, this, [this, ride, view, shot, shots, outDir, seconds]() {
            ++*shots;
            // Frames drawn on screen since the last shot, before the grab draws one more.
            qInfo().noquote() << QStringLiteral("CourseCheck: %1 GPU frames on screen so far").arg(view->gpuFrames());
            // What the window really shows (not drawn again for the grab).
            // Pictures hold the ride up for half a second: none while places are measured.
            const bool pictures = !qEnvironmentVariableIsSet("MT_COURSE_CHECK_PLACES");
            if (QScreen *screen = pictures ? ride->screen() : nullptr)
                screen->grabWindow(ride->winId())
                    .save(QStringLiteral("%1/screen-%2.png").arg(outDir).arg(*shots + 1, 2, 10, QLatin1Char('0')));
            if (pictures)
                ride->grab().save(QStringLiteral("%1/ride-%2.png").arg(outDir).arg(*shots, 2, 10, QLatin1Char('0')));
            qInfo().noquote() << QStringLiteral("CourseCheck: %1 s, paint %2 ms, GPU record %3 ms, %4x%5")
                                     .arg(*shots * 5).arg(view->recentPaintMs(), 0, 'f', 1).arg(view->gpuRecordMs(), 0, 'f', 2)
                                     .arg(view->width()).arg(view->height());
            if (*shots * 5 < seconds)
                return;
            shot->stop();
            delete shots;
            // Leave without saving: the "not completed" question gets No.
            QMetaObject::invokeMethod(ride, "reject");
            QTimer::singleShot(500, this, [this, ride = QPointer<WorkoutDialog>(ride)]() {
                if (ride)
                    for (auto *box : ride->findChildren<QMessageBox *>())
                        if (QAbstractButton *no = box->button(QMessageBox::No))
                            no->click();
                // Closed as a rider would: Qt WebEngine crashes when the app just exits.
                QTimer::singleShot(1500, this, [this, ride]() {
                    if (ride)
                        ride->close();
                    close();
                });
            });
        });
        shot->start(5000);
    });
    poll->start(250);
}
