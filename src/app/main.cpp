#include "mainwindow.h"
#include "stravarelink.h"
#include "usage_stats.h"

#include <QDebug>
#include <QMessageBox>
#include <QTimer>
#include <functional>
#include <QFontDatabase>
#ifdef Q_OS_WIN
#include <QOperatingSystemVersion>
#endif

#include "z_stylesheet.h"
#include "dialoglogin.h"
#include "globalvars.h"
#include "logger.h"
#include "splashscreen.h"
#include "account.h"
#include "xmlutil.h"
#include "apptheme.h"
#include "env_config.h"
#include "config_bootstrap.h"
#include "environnement.h"
#include "startup_trace.h"
#include "stallwatchdog.h"

#include <QElapsedTimer>
#include <QSurfaceFormat>
#include <QDir>
#include <exception>
#include <memory>

#ifndef Q_OS_WASM
#include <QUrl>
#include "zwift_click_test.h"
#include "postworkoutpanel.h"
#include "fitactivitycreator.h"
#include "account.h"
#include <QFileInfo>
#include "groupcourseride.h"
#include "groupsimtest.h"
#include "racesimulation.h"
#include "raceview.h"
#include "workout.h"
#include "interval.h"
#include "powerzones.h"
#ifdef MT_COURSE_GPU
#include "graphicsbenchmark.h"
#endif
#include "apptheme.h"
#endif


#ifndef Q_OS_WASM
namespace {

// The previews' top bar: Pause, the ride time, the gear, the radio.
void showPreviewTopBar(RaceView &view, bool pauseOffered = true)
{
    RaceView::TopBar bar = view.topBar();
    bar.start = pauseOffered ? RaceView::TopBar::Start::Pause : RaceView::TopBar::Start::Hidden;
    bar.startText = QStringLiteral("Pause");
    bar.rideTime = QStringLiteral("10:00");
    view.setTopBar(bar);
    view.setTopBarShown(true);
    view.setGear(7, 24, true);
    view.setRadioStatus(QStringLiteral("<b>Radio Paradise</b>"));
}

// The previews' workout: an interval at \a targetWatts (of a 250 W FTP)
// under way, \a seconds into the preview (its clocks run on from 16:00 in).
void showPreviewWorkout(RaceView &view, double seconds, int targetWatts = 238)
{
    constexpr double kFtpWatts = 250.0;
    constexpr int kThresholdPct = 91;
    constexpr int kElapsedSec = 960;
    constexpr int kIntervalLeftSec = 102;
    constexpr int kTotalSec = 2340;
    if (!view.workoutMode()) {
        auto step = [](double share, int stepSeconds) {
            Interval interval;
            interval.setTime(QTime(0, 0, 0).addSecs(stepSeconds));
            interval.setPowerStepType(Interval::FLAT);
            interval.setTargetFTP_start(share);
            interval.setTargetFTP_end(share);
            return interval;
        };
        const Workout workout(QStringLiteral("preview.workout"), Workout::USER_MADE,
                              {step(0.55, 600), step(targetWatts / kFtpWatts, 480), step(0.55, 180), step(1.05, 480), step(0.5, 600)},
                              QStringLiteral("MT4 Opener"), QStringLiteral("MaximumTrainer"), QString(), QStringLiteral("Base"),
                              Workout::T_THRESHOLD);
        view.setWorkoutMode(true);
        view.setWorkoutProfile(workout);
        RaceView::TopBar bar = view.topBar();
        bar.title = QStringLiteral("MT4 Opener");
        view.setTopBar(bar);
    }
    const int ran = static_cast<int>(seconds);
    const int elapsed = kElapsedSec + ran;
    const int pct = static_cast<int>(std::lround(targetWatts * 100.0 / kFtpWatts));
    const bool threshold = pct >= kThresholdPct;
    view.setWorkoutCard({2, 5, threshold ? QStringLiteral("Z4 THRESHOLD") : QStringLiteral("Z3 TEMPO"), threshold ? 3 : 2,
                         targetWatts, pct, std::max(0, kIntervalLeftSec - ran),
                         QStringLiteral("Next 3:00 @ 55 %"), static_cast<double>(elapsed) / kTotalSec, elapsed, kTotalSec});
    RaceView::TopBar bar = view.topBar();
    bar.rideTime = QStringLiteral("%1:%2").arg(elapsed / 60).arg(elapsed % 60, 2, 10, QLatin1Char('0'));
    view.setTopBar(bar);
}

} // namespace
#endif

int main(int argc, char *argv[]) {

    QElapsedTimer startupTimer;
    startupTimer.start();

    // Identity and the log file come first, before QApplication and the splash:
    // the Windows build is a GUI-subsystem exe with no console, so a failure
    // during startup is only diagnosable if the file sink is already open.
    QStringList rawArgs;
    for (int i = 0; i < argc; ++i)
        rawArgs << QString::fromLocal8Bit(argv[i]);
    ConfigBootstrap::applyAppIdentity(Environnement::getVersion());
    Logger::instance().bootstrap(rawArgs);
    Logger::install();
    StartupTrace::installCrashHandlers();

#if defined(Q_OS_LINUX) && !defined(Q_OS_WASM)
    // Force the xcb platform (via XWayland) under a native Wayland session.
    // QtWebEngine and embedded native child widgets are markedly more stable
    // on xcb than on the Wayland QPA plugin; native Wayland exposed several
    // event-routing / rendering issues. Only do this when we detect Wayland
    // and the user has not pinned a platform with QT_QPA_PLATFORM.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        const QByteArray sessionType = qgetenv("XDG_SESSION_TYPE");
        const bool isWayland = sessionType.compare("wayland", Qt::CaseInsensitive) == 0
                            || !qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY");
        if (isWayland)
            qputenv("QT_QPA_PLATFORM", "xcb");
    }

    // Select the xdg-desktop-portal platform theme so the app tracks the
    // desktop's light/dark preference. Under xcb (which we force above on
    // Wayland) Qt does not auto-select a platform theme that exposes the
    // GNOME/KDE colour scheme, so QStyleHints::colorScheme() — read by
    // AppTheme::resolveMode() for "System" mode — reports Light regardless of
    // the desktop being in dark mode. The xdgdesktopportal theme reads the
    // standard org.freedesktop.appearance color-scheme over D-Bus and works
    // across desktops. Only set it when the user has not pinned a theme; with
    // no portal running it harmlessly falls back (System resolves to Light,
    // same as before). The plugin (and libQt6DBus) must be bundled in the
    // AppImage — see release-linux.yml.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORMTHEME"))
        qputenv("QT_QPA_PLATFORMTHEME", "xdgdesktopportal");

    // Use the PulseAudio audio backend rather than Qt's default PipeWire-native
    // one. On PipeWire systems the native backend enumerates only the ALSA
    // sinks, misses Bluetooth outputs entirely, and reports the wrong default —
    // so playback gets stuck on e.g. HDMI and never follows the user's
    // headphones. The PulseAudio backend (served by pipewire-pulse on modern
    // desktops, or PulseAudio proper) sees every sink incl. Bluetooth and tracks
    // the system default correctly. If PulseAudio isn't available Qt logs a
    // notice and falls back to its default backend, so this is safe to force.
    if (qEnvironmentVariableIsEmpty("QT_AUDIO_BACKEND"))
        qputenv("QT_AUDIO_BACKEND", "pulseaudio");
#endif

    // QtWebEngine requires the GUI thread and Chromium's GPU process to share
    // an OpenGL context. On Qt6 this is enforced strictly: without
    // AA_ShareOpenGLContexts (set BEFORE QApplication is constructed) an
    // embedded QWebEngineView can fail to create its GL surface and tear down
    // itself and its host widget — e.g. the workout dialog vanishing when the
    // web video player is shown. Qt5 was more lenient, which is why this
    // surfaced only after the Qt6 migration.
    QApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
#ifdef Q_OS_LINUX
    // The workout window has GL content (video, web), so every widget repaint
    // is presented through a GL swap. Under XWayland that swap waits on vsync and
    // stalled the whole UI for ~150 ms every ~11 s (mini-graphs froze). The
    // repaints are already paced by their own timers, so don't block on vsync.
    {
        QSurfaceFormat format = QSurfaceFormat::defaultFormat();
        format.setSwapInterval(0);
        QSurfaceFormat::setDefaultFormat(format);
    }
#endif

    // The workout view has NATIVE children (QVideoWidget, QtWebEngine). By
    // default Qt makes every sibling of a native child native too, and the media
    // player's overlay hint label then stops compositing until a hide/show cycle.
    QApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);

    std::unique_ptr<QApplication> appHolder;
    {
        StartupStep step("main: QApplication");
        appHolder = std::make_unique<QApplication>(argc, argv);
    }
    QApplication &app = *appHolder;
    if (app.arguments().contains(QLatin1String("--stall-check"), Qt::CaseInsensitive))
        StallWatchdog::start();

    // Bundled UI font: one family with a deliberate weight scale on every
    // platform, instead of whatever each OS defaults to. Inter (SIL OFL,
    // resources/fonts/INTER-LICENSE.txt) — chosen for its legible numerals
    // on the live workout displays.
    for (const char *fontFile : { ":/fonts/resources/fonts/Inter-Regular.ttf",
                                  ":/fonts/resources/fonts/Inter-SemiBold.ttf",
                                  ":/fonts/resources/fonts/Inter-Bold.ttf" }) {
        if (QFontDatabase::addApplicationFont(QLatin1String(fontFile)) == -1)
            qWarning() << "Could not load bundled font" << fontFile;
    }
    {
        QFont uiFont(QStringLiteral("Inter"));
        uiFont.setPointSize(10);
        app.setFont(uiFont);
    }

    // Do NOT auto-quit when the last window closes. On Qt6, QtWebEngine spins up
    // transient helper windows (e.g. when the embedded web video player is
    // shown); their lifecycle can momentarily leave zero top-level windows and
    // trigger quitOnLastWindowClosed, terminating the whole app while a workout
    // dialog is open. The app instead quits explicitly from MainWindow::closeEvent.
    app.setQuitOnLastWindowClosed(false);

#ifdef Q_OS_WIN
    // Windows 10 version 1809 (build 17763) is Qt 6.11's minimum supported
    // Windows; it also covers the WinRT Bluetooth LE APIs (1703+).
    if (QOperatingSystemVersion::current() <
            QOperatingSystemVersion(QOperatingSystemVersion::Windows, 10, 0, 17763)) {
        QMessageBox::critical(nullptr,
            QObject::tr("Unsupported Windows Version"),
            QObject::tr("MaximumTrainer requires Windows 10 version 1809 or later.\n"
                        "Windows 7, 8, and 8.1 are not supported (missing WinRT Bluetooth LE APIs).\n\n"
                        "Please upgrade your operating system."));
        return 1;
    }
#endif

#ifndef Q_OS_WASM
    // Show the splash screen during the initialisation phase.
    // QSplashScreen is not available in WebAssembly builds because there is
    // no native windowing system; the browser page itself serves that purpose.
    SplashScreen splash;
    splash.show();
    QApplication::processEvents();

    splash.setStatusMessage(QObject::tr("Loading configuration…"));
    splash.setProgress(10);
#endif // Q_OS_WASM

    // Configuration bootstrap and the global objects. Any exception escaping
    // here is reported to the user instead of leaving the splash up forever.
    std::unique_ptr<GlobalVars> globalVars;
    const auto loadConfiguration = [&globalVars]() {
        {
            StartupStep step("main: configuration bootstrap (migration + defaults)");
            ConfigBootstrap::run(Logger::instance().defaultLogFilePath());
        }
        {
            StartupStep step("main: apply logging preferences");
            Logger::instance().loadConfig();
        }
        {
            // Account, Settings, SoundPlayer and QNetworkAccessManager
            StartupStep step("main: GlobalVars");
            globalVars = std::make_unique<GlobalVars>();
        }
    };
    QString startupFailure;
#ifdef Q_OS_WASM
    loadConfiguration();    // WebAssembly builds have exceptions disabled
#else
    try {
        loadConfiguration();
    } catch (const std::exception &e) {
        startupFailure = QString::fromLocal8Bit(e.what());
    } catch (...) {
        startupFailure = QStringLiteral("unknown exception");
    }
#endif
    if (!startupFailure.isEmpty()) {
        const QString logPath = Logger::instance().isFileLoggingEnabled()
            ? QDir::toNativeSeparators(Logger::instance().logFilePath())
            : QObject::tr("(no log file could be written)");
        LOG_ERROR("Startup", QStringLiteral("Startup failed while loading configuration: %1").arg(startupFailure));
#ifndef Q_OS_WASM
        splash.hide();
#endif
        if (!QCoreApplication::arguments().contains(QLatin1String("--startup-check"), Qt::CaseInsensitive))
            QMessageBox::critical(nullptr,
                QObject::tr("MaximumTrainer could not start"),
                QObject::tr("MaximumTrainer failed while loading its configuration:\n%1\n\n"
                            "Details have been written to the log file:\n%2")
                    .arg(startupFailure, logPath));
        return 2;
    }

    if (Logger::hasDebugSwitch(QCoreApplication::arguments()))
        LOG_INFO("main", QStringLiteral("Debug mode enabled via command-line switch"));

    LOG_INFO("main", QStringLiteral("MaximumTrainer starting"));

    // MT_NO_NETWORK=1 forces offline mode, disabling all network activity.
    // See env_config.h for the full list of supported environment variables.
    if (qEnvironmentVariableIntValue(EnvConfig::NoNetwork) != 0) {
        if (auto *acct = qApp->property("Account").value<Account*>())
            acct->isOffline = true;
        LOG_INFO("main", QStringLiteral("Network disabled (MT_NO_NETWORK=1)"));
    }


#ifndef Q_OS_WASM
    splash.setStatusMessage(QObject::tr("Initializing user profile…"));
    splash.setProgress(30);
#endif // Q_OS_WASM

    {
        /// App Stylesheet — apply light theme as baseline; re-applied after login
        /// based on the user's saved theme preference (Light / Dark / System).
        StartupStep step("main: stylesheet / theme");
        Z_StyleSheet styleSheetDummy;
        const QString lightQss = styleSheetDummy.styleSheet();
        qApp->setProperty("lightStylesheet", lightQss);
        // The theme belongs to the computer, not the rider: the login and the
        // account picker already wear it.
        const auto *rider = qApp->property("Account").value<Account *>();
        AppTheme::apply(qApp, rider ? static_cast<AppTheme::Mode>(rider->app_theme) : AppTheme::Light);
    }

    // --screenshots [dir] / /screenshots [dir]: bypass login, capture UI
    // screenshots to [dir] (default: <appdir>/screenshots), then quit.
    const QStringList &cliArgs = QCoreApplication::arguments();
    [[maybe_unused]] const bool screenshotMode = cliArgs.contains(QLatin1String("--screenshots"), Qt::CaseInsensitive)
                             || cliArgs.contains(QLatin1String("/screenshots"),  Qt::CaseInsensitive);

#ifndef Q_OS_WASM
    // --zwift-click-test [nameFilter] [seconds]: headless test of Zwift Click v2
    // controller INPUT read over a direct BLE connection to the controller (its
    // own peripheral — never touches the trainer, so ERG/FTMS is unaffected).
    // Connects to the controller(s), then prints the mapped action for every
    // button press. Proves button reading on hardware before any UI wiring.
    if (cliArgs.contains(QLatin1String("--zwift-click-test"), Qt::CaseInsensitive)) {
        splash.hide();
        const int idx = cliArgs.indexOf(QLatin1String("--zwift-click-test"));
        QString nameFilter;
        int runSeconds = 120;
        if (idx >= 0 && idx + 1 < cliArgs.size()
            && !cliArgs.at(idx + 1).startsWith(QLatin1Char('-'))) {
            bool isNum = false;
            const int n = cliArgs.at(idx + 1).toInt(&isNum);
            if (isNum) runSeconds = n;            // first arg numeric ⇒ duration
            else       nameFilter = cliArgs.at(idx + 1);
        }
        if (idx >= 0 && idx + 2 < cliArgs.size()) {
            bool isNum = false;
            const int n = cliArgs.at(idx + 2).toInt(&isNum);
            if (isNum) runSeconds = n;
        }
        // --one: connect to only one controller, to test whether a single link
        // surfaces every button (the linked pair may echo both units' presses).
        const bool singleDevice = cliArgs.contains(QLatin1String("--one"), Qt::CaseInsensitive);
        auto *t = new ZwiftClickTest(&app);
        QObject::connect(t, &ZwiftClickTest::finished, &app, &QCoreApplication::quit);
        t->start(nameFilter, /*scanSeconds=*/8, runSeconds, singleDevice);
        return app.exec();
    }

    // --post-ride-shot ride.fit out.png: the end-of-workout panel for a saved
    // ride (layout check; MT_POST_FTP sets the FTP, 250 W by default).
    if (cliArgs.contains(QLatin1String("--post-ride-shot"))) {
        splash.hide();
        const int idx = cliArgs.indexOf(QLatin1String("--post-ride-shot"));
        if (idx + 2 >= cliArgs.size())
            return 2;
        if (qEnvironmentVariableIsSet("MT_PREVIEW_DARK")) qApp->setPalette(AppTheme::darkPalette());
        auto *rider = new Account(qApp);
        rider->FTP = qEnvironmentVariableIntValue("MT_POST_FTP") > 0 ? qEnvironmentVariableIntValue("MT_POST_FTP") : 250;
        rider->isOffline = true;
        qApp->setProperty("Account", QVariant::fromValue<Account *>(rider));
        QString ridePath = cliArgs.at(idx + 1);
        // "sample": two rides of one interval workout, a week apart, into the profile's history.
        if (ridePath == QLatin1String("sample")) {
            struct Lap { int seconds; int watts; int heartRate; };
            const QVector<Lap> laps{{600, 150, 118}, {300, 265, 158}, {180, 120, 132}, {300, 265, 163},
                                    {180, 120, 136}, {300, 268, 167}, {300, 130, 128}};
            for (const int week : {1, 0}) {
                FitActivityCreator fit;
                fit.initialize_FIT_File(QStringLiteral("sample"), QStringLiteral("3x5 Threshold"),
                                        QDateTime::currentDateTime().addDays(-7LL * week));
                int clock = 0;
                for (const Lap &lap : laps) {
                    const int heartRate = lap.heartRate + 4 * week;
                    const int from = clock;
                    for (int second = 0; second < lap.seconds; ++second)
                        fit.writeRecord(++clock, heartRate, 90, 30.0, lap.watts - 3 * week, -1, -1, -1);
                    fit.writeLapMesg(from, clock, 0, 30.0, 90, lap.watts - 3 * week, heartRate, 32.0, 95, lap.watts + 20,
                                     heartRate + 5, lap.seconds * lap.watts / 1000.0);
                }
                fit.writeEndFile(clock, 30.0, 90, 190, 140, 35.0, 100, 300, 170, 600, 215, 0.86, 62, laps.size());
                fit.close_FIT_File();
                ridePath = fit.getFilename();
            }
        }
        PostWorkoutPanel panel(rider, {}, ridePath, QFileInfo(ridePath).fileName(), QString(), nullptr);
        panel.setSimulated(true);
        panel.resize(1100, 760);
        panel.show();
        QCoreApplication::processEvents();
        return panel.grab().save(cliArgs.at(idx + 2)) ? 0 : 1;
    }

    // --race-shot out.png [course] [seconds]: ride a bot race at 3 W/kg for the
    // given time and save the race view (layout check without a trainer).
    if (cliArgs.contains(QLatin1String("--race-shot"))) {
        splash.hide();
        const int idx = cliArgs.indexOf(QLatin1String("--race-shot"));
        const QString outPath = idx + 1 < cliArgs.size() ? cliArgs.at(idx + 1) : QStringLiteral("race.png");
        const QString courseId = idx + 2 < cliArgs.size() ? cliArgs.at(idx + 2) : QStringLiteral("longchamp");
        const double seconds = idx + 3 < cliArgs.size() ? cliArgs.at(idx + 3).toDouble() : 600.0;
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
        if (!course) return 1;
        if (qEnvironmentVariableIsSet("MT_PREVIEW_DARK")) qApp->setPalette(AppTheme::darkPalette());
        constexpr double kRiderKg = 72.0;
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        for (const RaceBot &bot : RaceBot::defaultField(42)) race.addBot(bot);
        if (qEnvironmentVariableIsSet("MT_PREVIEW_GHOST")) {
            // A best ride a little stronger than this one, to race up the climbs.
            RaceSimulation best(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
            const double ghostWattsPerKg = qEnvironmentVariable("MT_PREVIEW_GHOST").toDouble();
            best.setYourPower((ghostWattsPerKg > 0.0 ? ghostWattsPerKg : 3.05) * kRiderKg);
            while (!best.youFinished())
                best.step(0.25);
            race.setTimeTrial(qEnvironmentVariableIsSet("MT_PREVIEW_TIME_TRIAL"));
            race.setBestRide(RaceGhost(best.yourTrack(), best.you().finishTimeSec.value_or(best.elapsedSec()),
                                       course->totalDistanceM()));
            for (const RaceSimulation::ClimbEffort &effort : best.climbEfforts()) {
                const RaceCourse::NamedClimb &climb = course->climbs().at(effort.climb);
                if (!race.hasClimbGhost(climb.key))
                    race.setClimbGhost(climb.key, RaceGhost(effort.track, effort.seconds, climb.lengthM));
            }
        }
        RaceView view(&race);
        view.setZones(250, PowerZones::boundsPct({}));
        view.setFtpWattsPerKg(250 / kRiderKg);
        const int ticks = static_cast<int>(seconds * 4.0);   // 0.25 s steps
        for (int tick = 0; tick < ticks && !race.youFinished(); ++tick) {
            // Around 3 W/kg, with surges and easier spells, like a real ride.
            race.setYourPower(3.0 * kRiderKg * (1.0 + 0.35 * std::sin(tick / 40.0)));
            race.step(0.25);
            view.addRideTime(0.25);
        }
        if (qEnvironmentVariableIsSet("MT_PREVIEW_TOPBAR"))
            showPreviewTopBar(view);
        if (qEnvironmentVariableIsSet("MT_PREVIEW_WORKOUT"))
            showPreviewWorkout(view, 0.0);
        view.resize(1350, 640);
        constexpr int kSettleFrames = 50;   // dots glide to their place frame by frame
        for (int frame = 0; frame < kSettleFrames; ++frame) {
            race.step(0.04);
            view.grab();
        }
        return view.grab().save(outPath) ? 0 : 1;
    }

#ifdef MT_COURSE_GPU
    // --graphics-bench [seconds]: Auto detect's runs, printed (nothing saved).
    if (cliArgs.contains(QLatin1String("--graphics-bench"))) {
        splash.hide();
        const int idx = cliArgs.indexOf(QLatin1String("--graphics-bench"));
        const double seconds = idx + 1 < cliArgs.size() && cliArgs.at(idx + 1).toDouble() > 0.0 ? cliArgs.at(idx + 1).toDouble() : 3.0;
        const GraphicsBenchmark::Result result = GraphicsBenchmark::run(QGuiApplication::primaryScreen(), seconds, {}, cliArgs.contains(QLatin1String("--all")));
        for (const GraphicsBenchmark::Run &each : result.runs)
            qInfo().noquote() << QStringLiteral("GRAPHICS %1 %2 fps (fair %7, rain %8, paint %3 ms, record %4 ms, riders %5 ms, GPU %6 ms)")
                                     .arg(GraphicsQuality::key(each.level)).arg(each.framesPerSecond, 0, 'f', 1)
                                     .arg(each.paintMs, 0, 'f', 1).arg(each.recordMs, 0, 'f', 1).arg(each.sceneMs, 0, 'f', 1)
                                     .arg(each.drawMs, 0, 'f', 1).arg(each.fairFps, 0, 'f', 1).arg(each.rainFps, 0, 'f', 1);
        qInfo().noquote() << QStringLiteral("GRAPHICS target %1 fps, suggested %2%3")
                                 .arg(result.targetFps, 0, 'f', 0).arg(GraphicsQuality::key(result.suggested))
                                 .arg(result.cancelled ? QStringLiteral(" (cancelled)") : QString());
        return 0;
    }
#endif
    // --race-video DIR [course] [metres]: the end of a course without riding
    // it - a bot race fast-forwarded to \a metres before the line, then one
    // frame every 0.08 s (twice real time at 25 fps) through the finish, Keep
    // riding, and 40 s riding on. Frames land in DIR as frame-00000.png.
    if (cliArgs.contains(QLatin1String("--race-video"))) {
        splash.hide();
        const int idx = cliArgs.indexOf(QLatin1String("--race-video"));
        const QString outDir = idx + 1 < cliArgs.size() ? cliArgs.at(idx + 1) : QStringLiteral("race-video");
        const QString courseId = idx + 2 < cliArgs.size() ? cliArgs.at(idx + 2) : QStringLiteral("alpe-dhuez");
        const double beforeLineM = idx + 3 < cliArgs.size() ? cliArgs.at(idx + 3).toDouble() : 250.0;
        auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
        if (!course || !QDir().mkpath(outDir)) return 1;
        if (qEnvironmentVariableIsSet("MT_PREVIEW_DARK")) qApp->setPalette(AppTheme::darkPalette());
        // MT_PREVIEW_THERE_AND_BACK: a point-to-point road as a workout rides it, [metres] before it turns round at the end.
        const double toTheLineM = course->totalDistanceM();
        if (qEnvironmentVariableIsSet("MT_PREVIEW_THERE_AND_BACK"))
            *course = course->endless(3.0 * toTheLineM);
        constexpr double kRiderKg = 72.0;
        // MT_RACE_VIDEO_FPS: frames per second of ride (12.5 by default).
        const double kFrameSec = qEnvironmentVariableIntValue("MT_RACE_VIDEO_FPS") > 0
            ? 1.0 / qEnvironmentVariableIntValue("MT_RACE_VIDEO_FPS") : 0.08;
        constexpr double kRideOnSec = 40.0;
        constexpr double kHoldAtLineSec = 4.0;
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceBot::FieldSettings field;
        if (qEnvironmentVariableIntValue("MT_RACE_VIDEO_BOTS") > 0)
            field.count = std::min(RaceBot::kMaxBots, qEnvironmentVariableIntValue("MT_RACE_VIDEO_BOTS"));
        field.paceRiderWatts = qEnvironmentVariableIntValue("MT_RACE_VIDEO_PACE");
        // MT_PREVIEW_GROUP=n: a group ride with n made-up friends, no bots.
        const int friends = qEnvironmentVariableIntValue("MT_PREVIEW_GROUP");
        if (friends == 0)
            for (const RaceBot &bot : RaceBot::field(field, 42)) race.addBot(bot);
        if (qEnvironmentVariableIsSet("MT_PREVIEW_GHOST")) {
            RaceSimulation best(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
            const double ghostWattsPerKg = qEnvironmentVariable("MT_PREVIEW_GHOST").toDouble();
            best.setYourPower((ghostWattsPerKg > 0.0 ? ghostWattsPerKg : 3.3) * kRiderKg);
            while (!best.youFinished())
                best.step(0.25);
            race.setTimeTrial(qEnvironmentVariableIsSet("MT_PREVIEW_TIME_TRIAL"));
            race.setBestRide(RaceGhost(best.yourTrack(), best.you().finishTimeSec.value_or(best.elapsedSec()),
                                       course->totalDistanceM()));
            for (const RaceSimulation::ClimbEffort &effort : best.climbEfforts()) {
                const RaceCourse::NamedClimb &climb = course->climbs().at(effort.climb);
                if (!race.hasClimbGhost(climb.key))
                    race.setClimbGhost(climb.key, RaceGhost(effort.track, effort.seconds, climb.lengthM));
            }
        }
        RaceView view(&race);
        view.setZones(250, PowerZones::boundsPct({}));
        view.setFtpWattsPerKg(250 / kRiderKg);
        view.setRiderName(qEnvironmentVariable("MT_RACE_VIDEO_NAME"));
        GroupCourseRide *group = friends > 0 ? GroupSimTest::previewGroup(&race, &view, friends) : nullptr;
        // MT_PREVIEW_TOPBAR / MT_PREVIEW_WORKOUT: as --race-shot, the workout's
        // clocks running and its target the rider's power (set at each frame).
        if (qEnvironmentVariableIsSet("MT_PREVIEW_TOPBAR"))
            showPreviewTopBar(view, friends == 0);   // no pause in a group
        if (qEnvironmentVariableIsSet("MT_RACE_VIDEO_SIZE")) {
            const QStringList size = qEnvironmentVariable("MT_RACE_VIDEO_SIZE").split(QLatin1Char('x'));
            view.resize(size.value(0).toInt(), size.value(1).toInt());
        } else {
            view.resize(1350, 640);
        }
        const double wattsPerKg = qEnvironmentVariableIsSet("MT_RACE_VIDEO_WKG")
            ? qEnvironmentVariable("MT_RACE_VIDEO_WKG").toDouble() : 3.2;
        double power = wattsPerKg * kRiderKg;
        while (race.you().distanceM < toTheLineM - beforeLineM) {
            race.setYourPower(power);
            race.step(0.25);
            view.addRideTime(0.25);
        }
        // The GPU course view needs a window: show it (not with MT_COURSE_GPU=0).
        if (RaceView::gpuWanted()) {
            view.prepareGpu();
            view.setAttribute(Qt::WA_DontShowOnScreen);   // frames only, nothing in the way of what you are doing
            view.show();
            QCoreApplication::processEvents();
            // The world is built on another thread: shoot once it is on the card.
            QElapsedTimer loading;
            loading.start();
            while (view.courseLoading() && loading.elapsed() < 30000)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            for (int settle = 0; settle < 3; ++settle)
                QCoreApplication::processEvents();
        }
        // MT_RACE_VIDEO_CADENCE: a cadence sensor reading every frame (0 = coasting),
        // with MT_RACE_VIDEO_HR the heart rate beside it.
        const bool cadenceGiven = qEnvironmentVariableIsSet("MT_RACE_VIDEO_CADENCE");
        const int cadenceRpm = qEnvironmentVariableIntValue("MT_RACE_VIDEO_CADENCE");
        int frame = 0;
        // MT_PREVIEW_CHAT: a group's messages, "seconds|name|text;seconds|name|text".
        const QStringList previewChat = qEnvironmentVariable("MT_PREVIEW_CHAT").split(QLatin1Char(';'), Qt::SkipEmptyParts);
        // MT_PREVIEW_EMOTE: a group's, by rider (0: you), "seconds|rider|name|cheer or bye|phrase".
        const QStringList previewEmotes = qEnvironmentVariable("MT_PREVIEW_EMOTE").split(QLatin1Char(';'), Qt::SkipEmptyParts);
        // MT_PREVIEW_SHIFT: gear shifts up (1) and down (-1), "seconds|1;seconds|-1".
        const QStringList previewShifts = qEnvironmentVariable("MT_PREVIEW_SHIFT").split(QLatin1Char(';'), Qt::SkipEmptyParts);
        constexpr int kPreviewGears = 30;
        int previewGear = 14;
        if (!previewShifts.isEmpty())
            view.setGear(previewGear, kPreviewGears, true);
        QElapsedTimer grabTimer;
        double grabWorstMs = 0.0;
        double grabTotalMs = 0.0;
        auto shoot = [&]() {
            view.setSceneClockForPreview(frame * kFrameSec);
            if (!previewChat.isEmpty() || !previewShifts.isEmpty() || !previewEmotes.isEmpty())
                view.setMessageClockForPreview(std::llround(frame * kFrameSec * 1000.0));
            if (qEnvironmentVariableIsSet("MT_PREVIEW_WORKOUT"))
                showPreviewWorkout(view, frame * kFrameSec, static_cast<int>(std::lround(power)));
            if (group)
                GroupSimTest::updatePreview(group, friends, static_cast<int>(std::lround(power)), frame * kFrameSec);
            for (const QString &emote : previewEmotes) {
                const QStringList parts = emote.split(QLatin1Char('|'));
                if (group && static_cast<int>(std::lround(parts.value(0).toDouble() / kFrameSec)) == frame)
                    group->showEmote({QStringLiteral("r") + parts.value(1), parts.value(2),
                                      parts.value(3) == QLatin1String("bye") ? GroupProtocol::Emote::Bye : GroupProtocol::Emote::Cheer, parts.value(4).toInt()});
            }
            for (const QString &shift : previewShifts) {
                if (static_cast<int>(std::lround(shift.section(QLatin1Char('|'), 0, 0).toDouble() / kFrameSec)) != frame)
                    continue;
                const int direction = shift.section(QLatin1Char('|'), 1, 1).toInt();
                previewGear += direction;
                view.setGear(previewGear, kPreviewGears, true);
                view.flashShift(direction);
            }
            if (!previewShifts.isEmpty())
                view.nextFrame();   // the cards of this very frame, as in a ride
            for (const QString &line : previewChat) {
                const double atSec = line.section(QLatin1Char('|'), 0, 0).toDouble();
                if (static_cast<int>(std::lround(atSec / kFrameSec)) != frame)
                    continue;
                const QString name = line.section(QLatin1Char('|'), 1, 1);
                const QString text = line.section(QLatin1Char('|'), 2);
                view.addGroupMessage(name, text);
                for (int rider = 1; rider < race.riders().size(); ++rider)
                    if (race.riders().at(rider).name == name)
                        view.say(rider, text);
            }
            if (cadenceGiven) {
                view.setLiveMetrics(cadenceRpm, qEnvironmentVariableIntValue("MT_RACE_VIDEO_HR"));
                view.noteCadenceReading();
            }
            grabTimer.start();
            const QPixmap shot = view.grab();
            const double ms = grabTimer.nsecsElapsed() / 1.0e6;
            grabWorstMs = std::max(grabWorstMs, ms);
            grabTotalMs += ms;
            if (qEnvironmentVariableIsSet("MT_RACE_VIDEO_TIMING") && frame % 50 == 49)
                qInfo().noquote() << QStringLiteral("frames to %1 at %2 m: %3 ms average, %4 ms worst (paint %5 ms, GPU record %6 ms, GPU draw %7 ms)")
                                         .arg(frame + 1).arg(race.you().distanceM, 0, 'f', 0)
                                         .arg(grabTotalMs / 50, 0, 'f', 1).arg(grabWorstMs, 0, 'f', 1)
                                         .arg(view.recentPaintMs(), 0, 'f', 1).arg(view.gpuRecordMs(), 0, 'f', 2)
                                         .arg(view.gpuDrawMs(), 0, 'f', 2);
            if (frame % 50 == 49) { grabTotalMs = 0.0; grabWorstMs = 0.0; }
            if (qEnvironmentVariableIsSet("MT_RACE_VIDEO_TIMING")) { ++frame; return; }
            shot.save(QStringLiteral("%1/frame-%2.png").arg(outDir).arg(frame++, 5, 10, QLatin1Char('0')));
        };
        const int maxFrames = qEnvironmentVariableIsSet("MT_RACE_VIDEO_FRAMES")
            ? qEnvironmentVariable("MT_RACE_VIDEO_FRAMES").toInt() : -1;
        // MT_RACE_VIDEO_SPRINT: "seconds|W/kg", the power from then on.
        const QString sprint = qEnvironmentVariable("MT_RACE_VIDEO_SPRINT");
        while (!race.youFinished()) {
            if (!sprint.isEmpty() && frame * kFrameSec >= sprint.section(QLatin1Char('|'), 0, 0).toDouble())
                power = sprint.section(QLatin1Char('|'), 1, 1).toDouble() * kRiderKg;
            race.setYourPower(power);
            race.step(kFrameSec);
            view.addRideTime(kFrameSec);
            shoot();
            if (maxFrames > 0 && frame >= maxFrames)
                return 0;
        }
        for (int held = 0; held < static_cast<int>(kHoldAtLineSec / kFrameSec); ++held) {
            race.step(kFrameSec);
            shoot();
        }
        race.rideOn(course->endless(250000.0));
        view.rideOn();
        for (int rode = 0; rode < static_cast<int>(kRideOnSec / kFrameSec); ++rode) {
            race.setYourPower(power);
            race.step(kFrameSec);
            view.addRideTime(kFrameSec);
            shoot();
        }
        return 0;
    }

    // --group-sim [riders] [seconds] [--relay URL] [--join CODE]: headless
    // group-workout room check (default relay: a local `wrangler dev` on port
    // 8787). With --join, the simulated riders join a room hosted in the app.
    if (cliArgs.contains(QLatin1String("--group-sim"), Qt::CaseInsensitive)) {
        splash.hide();
        const int idx = cliArgs.indexOf(QLatin1String("--group-sim"));
        int riderCount = 20;
        int rideSeconds = 30;
        if (idx + 1 < cliArgs.size() && cliArgs.at(idx + 1).toInt() > 0) riderCount = cliArgs.at(idx + 1).toInt();
        if (idx + 2 < cliArgs.size() && cliArgs.at(idx + 2).toInt() > 0) rideSeconds = cliArgs.at(idx + 2).toInt();
        QUrl relayUrl(QStringLiteral("ws://127.0.0.1:8787"));
        const int relayIdx = cliArgs.indexOf(QLatin1String("--relay"));
        if (relayIdx >= 0 && relayIdx + 1 < cliArgs.size()) relayUrl = QUrl(cliArgs.at(relayIdx + 1));
        const int joinIdx = cliArgs.indexOf(QLatin1String("--join"));
        const QString joinCode = joinIdx >= 0 && joinIdx + 1 < cliArgs.size() ? cliArgs.at(joinIdx + 1) : QString();
        auto *groupSim = new GroupSimTest(relayUrl, riderCount, rideSeconds, joinCode, &app);
        QObject::connect(groupSim, &GroupSimTest::finished, &app, &QCoreApplication::exit);
        groupSim->start();
        return app.exec();
    }
#endif

    // Creates and shows the MainWindow once login has completed (or has been
    // bypassed in screenshot mode). Heap-allocated so it outlives this scope;
    // the app quits explicitly from MainWindow::closeEvent (we disabled
    // quitOnLastWindowClosed above).
    // Mutually-recursive: launching the main window wires Log Out back to
    // showLogin(), and a successful login launches the main window. Declared as
    // std::function so each can call the other (both live for the whole run).
    std::function<MainWindow *()> launchMainWindow;
    std::function<void(bool)> showLogin;   // true: open on the accounts (Switch Account)

    launchMainWindow = [&]() -> MainWindow * {
        // Re-apply theme based on user preference now that the Account is loaded.
        if (auto *account = qApp->property("Account").value<Account*>())
            AppTheme::apply(qApp, static_cast<AppTheme::Mode>(account->app_theme));

        auto *mainWin = new MainWindow();
        // Log Out tears this window down and returns to the login screen
        // in-process (no app relaunch).
        QObject::connect(mainWin, &MainWindow::logoutRequested, mainWin, [&showLogin, mainWin]() {
            const bool pickAccount = mainWin->switchingAccount();
            mainWin->deleteLater();
            showLogin(pickAccount);
        });
#ifndef Q_OS_WASM
        splash.setProgress(100);
        splash.finish(mainWin);
#endif
        mainWin->show();
        // Bring the window to the front and give it focus. After the non-modal
        // login dialog is dismissed some window managers (notably on Linux) leave
        // the freshly-shown MainWindow stacked behind other windows; raise() +
        // activateWindow() forces it on top and focused.
        mainWin->raise();
        mainWin->activateWindow();
        // On X11/Wayland the window is not yet mapped when show() returns, so the
        // raise()/activateWindow() above can be a no-op and the window comes up
        // behind others. Re-issue them once the event loop has processed the map.
        QTimer::singleShot(0, mainWin, [mainWin]() {
            mainWin->raise();
            mainWin->activateWindow();
        });
        return mainWin;
    };

#ifndef Q_OS_WASM
    splash.setStatusMessage(QObject::tr("Applying theme…"));
    splash.setProgress(55);

    // --sensor-check [dir]: bypass login, run the headless BLE sensor-validation
    // pass (inject each sensor type → screenshot + capture trainer-control), quit.
    // --bench-workout [seconds]: CPU usage of a running simulated workout.
    if (cliArgs.contains(QLatin1String("--bench-workout"), Qt::CaseInsensitive)) {
        splash.hide();
        MainWindow *w = launchMainWindow();
        int seconds = 60;
        const int idx = cliArgs.indexOf(QLatin1String("--bench-workout"));
        if (idx >= 0 && idx + 1 < cliArgs.size() && cliArgs.at(idx + 1).toInt() > 0)
            seconds = cliArgs.at(idx + 1).toInt();
        QMetaObject::invokeMethod(w, "runWorkoutBenchmark", Qt::QueuedConnection, Q_ARG(int, seconds));
        return app.exec();
    }

    if (cliArgs.contains(QLatin1String("--device-session-check"), Qt::CaseInsensitive)) {
        splash.hide();
        MainWindow *w = launchMainWindow();
        QString outDir = QCoreApplication::applicationDirPath() + QLatin1String("/device-session-check");
        const int idx = cliArgs.indexOf(QLatin1String("--device-session-check"));
        if (idx >= 0 && idx + 1 < cliArgs.size() && !cliArgs.at(idx + 1).startsWith(QLatin1Char('-')))
            outDir = cliArgs.at(idx + 1);
        QMetaObject::invokeMethod(w, "runDeviceSessionCheck", Qt::QueuedConnection, Q_ARG(QString, outDir));
        return app.exec();
    }

    if (cliArgs.contains(QLatin1String("--ride-course"), Qt::CaseInsensitive)) {
        splash.hide();
        MainWindow *w = launchMainWindow();
        const int idx = cliArgs.indexOf(QLatin1String("--ride-course"));
        const QString courseId = idx + 1 < cliArgs.size() ? cliArgs.at(idx + 1) : QStringLiteral("mont-ventoux");
        const QString outDir = idx + 2 < cliArgs.size() ? cliArgs.at(idx + 2)
                                                        : QCoreApplication::applicationDirPath() + QLatin1String("/ride-course");
        const int seconds = idx + 3 < cliArgs.size() ? cliArgs.at(idx + 3).toInt() : 30;
        QMetaObject::invokeMethod(w, "runCourseCheck", Qt::QueuedConnection, Q_ARG(QString, courseId),
                                  Q_ARG(QString, outDir), Q_ARG(int, std::max(5, seconds)));
        return app.exec();
    }

    if (cliArgs.contains(QLatin1String("--sensor-check"), Qt::CaseInsensitive)) {
        splash.hide();
        MainWindow *w = launchMainWindow();
        QString outDir = QCoreApplication::applicationDirPath() + QLatin1String("/sensor-check");
        const int idx = cliArgs.indexOf(QLatin1String("--sensor-check"));
        if (idx >= 0 && idx + 1 < cliArgs.size() && !cliArgs.at(idx + 1).startsWith(QLatin1Char('-')))
            outDir = cliArgs.at(idx + 1);
        QMetaObject::invokeMethod(w, "runSensorCheck", Qt::QueuedConnection,
                                  Q_ARG(QString, outDir));
        return app.exec();
    }

    if (screenshotMode) {
        // Bypass login entirely and capture UI screenshots, then quit.
        splash.hide();
        MainWindow *w = launchMainWindow();

        // Determine output directory from optional positional argument after the flag.
        QString outDir = QCoreApplication::applicationDirPath() + QLatin1String("/screenshots");
        // QList::indexOf has no CaseSensitivity overload; flags are always lowercase.
        int flagIdx = cliArgs.indexOf(QLatin1String("--screenshots"));
        if (flagIdx < 0)
            flagIdx = cliArgs.indexOf(QLatin1String("/screenshots"));
        if (flagIdx >= 0 && flagIdx + 1 < cliArgs.size()) {
            const QString &next = cliArgs.at(flagIdx + 1);
            // Accept any argument that does not begin with '-' (Unix/Windows flag)
            // or '//' (Windows UNC path used as a flag form).  On Unix, absolute
            // paths start with '/' and must be accepted as valid output directories.
            const bool looksLikeFlag = next.startsWith(QLatin1Char('-'))
                                    || next == QLatin1String("/screenshots")
                                    || next == QLatin1String("/debug");
            if (!looksLikeFlag)
                outDir = next;
        }
        QMetaObject::invokeMethod(w, "startScreenshotMode", Qt::QueuedConnection,
                                  Q_ARG(QString, outDir));
        return app.exec();
    }

    splash.setStatusMessage(QObject::tr("Preparing login…"));
    splash.setProgress(80);
    // Hide the splash before showing the login dialog so the two windows do not
    // overlap on small displays.
    splash.hide();
#endif // Q_OS_WASM

    // Show the login dialog NON-MODALLY on the main event loop, on every
    // platform. The embedded Intervals.icu OAuth QWebEngineView reparents
    // widgets when its web contents initialise, which destroys and recreates
    // the dialog's native window. Inside a nested QDialog::exec() loop that
    // window-destroy calls QEventLoop::exit() on the modal loop, so exec()
    // returns Rejected and the whole app silently quits the moment the user
    // clicks "Sign in with Intervals.icu". Running on the main app.exec() loop
    // (as the WASM path always has) removes that nested loop and the hazard.
    // MainWindow is created only once the user has successfully logged in.
    showLogin = [&](bool pickAccount) {
        auto *loginDlg = new DialogLogin(nullptr, false, pickAccount);
        QObject::connect(loginDlg, &QDialog::accepted, loginDlg, [&launchMainWindow, loginDlg]() {
            MainWindow *mainWindow = launchMainWindow();
            mainWindow->startDevices();
            QTimer::singleShot(0, mainWindow, &MainWindow::offerFirstRide);
            const auto *account = qApp->property("Account").value<Account *>();
            if (account)
                StravaRelink::showOnceAtStartup(mainWindow, *account);
            UsageStats::start(qApp->property("NetworkManagerWS").value<QNetworkAccessManager *>(), UsageStats::countUrl(),
                              account && !account->intervals_icu_access_token.isEmpty() ? UsageStats::Daily::SignedIn : UsageStats::Daily::Offline);
            loginDlg->deleteLater();
        });
        QObject::connect(loginDlg, &QDialog::rejected, loginDlg, [loginDlg]() {
            loginDlg->deleteLater();
            qApp->quit();
        });
        loginDlg->show();
        // The login dialog is the first window the user sees; some Linux window
        // managers stack a freshly-shown, terminal-launched window behind others.
        // Force it to the front and focused, re-issuing once the event loop has
        // processed the map (raise()/activateWindow() right after show() can be a
        // no-op before the window is mapped). Clear any stale minimized state too.
        loginDlg->setWindowState((loginDlg->windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
        loginDlg->raise();
        loginDlg->activateWindow();
        QTimer::singleShot(0, loginDlg, [loginDlg]() {
            loginDlg->raise();
            loginDlg->activateWindow();
        });
    };
    {
        StartupStep step("main: login dialog shown");
        showLogin(false);
    }
    LOG_INFO("Startup", QStringLiteral("Startup complete: login dialog shown %1 ms after launch")
                            .arg(startupTimer.elapsed()));

    // --startup-check: CI smoke test. Quit once the login dialog has been up
    // for a moment, so every startup step above is exercised for real.
    if (cliArgs.contains(QLatin1String("--startup-check"), Qt::CaseInsensitive)) {
        QTimer::singleShot(1000, &app, []() {
            LOG_INFO("Startup", QStringLiteral("--startup-check: startup succeeded, exiting"));
            QCoreApplication::exit(0);
        });
    }

    return app.exec();
}

