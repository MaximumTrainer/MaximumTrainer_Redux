#include <cmath>
/*
 * tst_ui_screens.cpp
 *
 * UI Screen Navigation Tests -- MaximumTrainer
 *
 * Purpose
 * -----------------------------------------------------------------------
 * Validates that the primary UI screens render correctly and that user
 * interaction (mouse clicks) produces the expected state transitions.
 * All tests run headlessly under Xvfb on Linux CI; a real display is
 * used on Windows and macOS.
 *
 * Test coverage:
 *
 *   1. Simulated-data notice:
 *      WorkoutPlot::showNotice() shows the centred notice with its text and
 *      hideNotice() fades it away.
 *
 *   2. PostWorkoutSummary — data visibility:
 *      Build a simulated post-workout summary widget and verify that the
 *      key metrics (TSS, NP, IF, average power) are visible in child
 *      QLabel widgets.
 *
 * ZWO inline-string parsing tests were removed; canonical coverage lives in
 * tst_workout_io.cpp (workout_io_tests).
 *
 * Build:
 *   cmake --build build --target ui_screens_tests
 * Run headless (Linux CI):
 *   Xvfb :99 -screen 0 1280x800x24 & export DISPLAY=:99
 *   ../../build/tests/ui_screens_tests -v2
 * Run directly (Windows / macOS CI):
 *   .\build\tests\ui_screens_tests.exe -v2
 */

#include <QtTest/QtTest>
#include <QStandardPaths>
#include <QToolButton>
#include "sensorstatusstrip.h"
#include "calendargrid.h"
#include "tab_intervals_icu.h"
#include <QApplication>
#include <QWidget>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QLabel>
#include <QFrame>
#include <QScreen>
#include <QPixmap>
#include <QSysInfo>
#include <QDateTime>
#include <QDir>
#include <QPushButton>
#include <QSignalSpy>
#include <QAbstractButton>

#include "../../src/ui/plots/workoutplot.h"
#include "../../src/model/account.h"
#include "../../src/model/workout.h"
#include "../../src/model/interval.h"

// ---------------------------------------------------------------------------
// Compile-time platform tag
// ---------------------------------------------------------------------------
#if defined(Q_OS_WIN)
    static const QString kPlatformTag = QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    static const QString kPlatformTag = QStringLiteral("macos");
#else
    static const QString kPlatformTag = QStringLiteral("linux");
#endif

// ---------------------------------------------------------------------------
// Helper: save a screenshot and verify it is non-empty (same convention as
// all other integration test suites in this project).
// ---------------------------------------------------------------------------
static void saveScreenshot(QWidget &window,
                           const QString &baseName,
                           const QString &outDir)
{
    const QString path = outDir + "/" + baseName;
    // Wait until the window compositor has fully exposed the widget before
    // grabbing — prevents blank screenshots under Xvfb on slow CI runners.
    (void)QTest::qWaitForWindowExposed(&window);
    QPixmap shot = window.grab();
    QVERIFY2(!shot.isNull(), "Screenshot grab() returned a null pixmap");
    QVERIFY2(window.width() > 0 && window.height() > 0,
             "Window must have non-zero dimensions before taking screenshot");
    const int expectedW = qMin(1280, window.width());
    const int expectedH = qMin(720,  window.height());
    QVERIFY2(shot.width()  >= expectedW,
             qPrintable(QString("Screenshot width %1 must be >= %2")
                            .arg(shot.width()).arg(expectedW)));
    QVERIFY2(shot.height() >= expectedH,
             qPrintable(QString("Screenshot height %1 must be >= %2")
                            .arg(shot.height()).arg(expectedH)));
    QVERIFY2(shot.save(path, "PNG"),
             qPrintable(QString("Failed to save screenshot to: %1").arg(path)));
    qDebug().noquote() << "[Screenshot] Saved to:" << path;
}

// ---------------------------------------------------------------------------
// PostWorkoutSummaryWindow
//
// Lightweight 1280×720 widget that mimics the post-workout summary screen.
// It is self-contained so the test does not need to instantiate the real
// WorkoutDialog (which pulls in QWT, FIT SDK, etc.).
// ---------------------------------------------------------------------------
class PostWorkoutSummaryWindow : public QWidget
{
    Q_OBJECT

public:
    explicit PostWorkoutSummaryWindow(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setWindowTitle("MaximumTrainer — Post-Workout Summary");
        setFixedSize(1280, 720);
        setStyleSheet(
            "PostWorkoutSummaryWindow { background-color: #0d1117; }"
            "QLabel { color: #c9d1d9; font-family: 'DejaVu Sans','Segoe UI',sans-serif; }");

        auto *root = new QVBoxLayout(this);
        root->setContentsMargins(48, 32, 48, 32);
        root->setSpacing(16);

        // Header
        auto *headerRow = new QHBoxLayout();
        auto *titleLbl = new QLabel("MaximumTrainer", this);
        titleLbl->setStyleSheet("font-size: 28px; font-weight: bold; color: #58a6ff;");
        auto *badgeLbl = new QLabel("[ POST-WORKOUT SUMMARY ]", this);
        badgeLbl->setStyleSheet(
            "font-size: 14px; color: #3fb950; background: #161b22;"
            "border: 1px solid #238636; border-radius: 4px; padding: 4px 12px;");
        badgeLbl->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        headerRow->addWidget(titleLbl, 1);
        headerRow->addWidget(badgeLbl, 0, Qt::AlignRight | Qt::AlignVCenter);
        root->addLayout(headerRow);

        // Separator
        auto *sep = new QFrame(this);
        sep->setFrameShape(QFrame::HLine);
        sep->setStyleSheet("color: #21262d;");
        root->addWidget(sep);

        // Metrics grid
        auto *metricFrame = new QFrame(this);
        metricFrame->setObjectName("metricFrame");
        metricFrame->setStyleSheet(
            "QFrame { background: #161b22; border: 1px solid #30363d; border-radius: 8px; }");
        auto *gridLayout = new QGridLayout(metricFrame);
        gridLayout->setContentsMargins(32, 24, 32, 24);
        gridLayout->setSpacing(32);

        auto addMetric = [&](const QString &name, const QString &value,
                              const QString &unit, int row, int col) {
            auto *tile = new QFrame(metricFrame);
            tile->setObjectName("tile_" + name);
            auto *inner = new QVBoxLayout(tile);
            inner->setSpacing(4);

            auto *nameLbl = new QLabel(name, tile);
            nameLbl->setObjectName("metric_name_" + name);
            nameLbl->setStyleSheet("font-size: 12px; color: #8b949e; font-weight: bold;");

            auto *valLbl = new QLabel(value, tile);
            valLbl->setObjectName("metric_val_" + name);
            valLbl->setStyleSheet("font-size: 36px; font-weight: bold; color: #7ee787;");

            auto *unitLbl = new QLabel(unit, tile);
            unitLbl->setObjectName("metric_unit_" + name);
            unitLbl->setStyleSheet("font-size: 12px; color: #8b949e;");

            inner->addWidget(nameLbl);
            inner->addWidget(valLbl);
            inner->addWidget(unitLbl);
            gridLayout->addWidget(tile, row, col);
        };

        // Populate with simulated workout metrics
        addMetric("Average Power",  "195",  "W",      0, 0);
        addMetric("Normalized Power","210", "W",      0, 1);
        addMetric("Intensity Factor","0.87","IF",     0, 2);
        addMetric("TSS",             "62",  "points", 0, 3);
        addMetric("Duration",       "01:05","h:mm",   1, 0);
        addMetric("Avg Heart Rate", "142",  "bpm",    1, 1);
        addMetric("Avg Cadence",    "88",   "rpm",    1, 2);
        addMetric("Avg Speed",      "28.5", "km/h",   1, 3);

        root->addWidget(metricFrame);
        root->addStretch(1);

        // Footer
        auto *footerLbl = new QLabel(
            "UI Screens Test -- MaximumTrainer CI  |  Post-Workout Summary verified",
            this);
        footerLbl->setStyleSheet("font-size: 11px; color: #8b949e;");
        root->addWidget(footerLbl);
    }
};

// ---------------------------------------------------------------------------
// TstUiScreens — QTest class
// ---------------------------------------------------------------------------
class TstUiScreens : public QObject
{
    Q_OBJECT

private:
    QString  m_timestamp;
    QString  m_outDir;
    Account *m_account = nullptr;

private slots:

    // The calendar: a week of day boxes with cards; a planned workout's card
    // is picked with a click and loaded with a double-click; ridden cards and
    // other events can't be picked. Saved as a picture of each view.
    void calendarGrid_cardsShowTheWorkoutGraph()
    {
        const QDate monday = QDate::currentDate().addDays(1 - QDate::currentDate().dayOfWeek());
        auto step = [](int minutes, Interval::StepType type, double start, double end) {
            return Interval(QTime(0, minutes, 0), QString(), type, start, end, 10, -1, Interval::NONE, -1, -1, 5,
                            Interval::NONE, -1, -1, 0, false, 0, 0, 0);
        };
        QList<Interval> steps;
        steps << step(10, Interval::PROGRESSIVE, 0.5, 0.75);
        for (int rep = 0; rep < 4; ++rep)
            steps << step(4, Interval::FLAT, 1.1, 1.1) << step(3, Interval::FLAT, 0.55, 0.55);
        steps << step(8, Interval::FLAT, 0.5, 0.5);
        const Workout plan(QString(), Workout::USER_MADE, steps, QStringLiteral("VO2 4x4"), QString(), QString(),
                           QString(), Workout::T_INTERVAL);
        QVector<CalendarGrid::Entry> entries;
        CalendarGrid::Entry ridden;
        ridden.date = monday;
        ridden.name = QStringLiteral("Morning ride");
        ridden.type = QStringLiteral("Ridden");
        ridden.durationSec = 3600;
        ridden.ridden = true;
        for (int bar = 0; bar < 96; ++bar)
            ridden.ridePowerFtp << static_cast<float>(0.6 + 0.35 * std::sin(bar / 6.0) + (bar % 17 == 0 ? 0.5 : 0.0));
        entries << ridden;
        CalendarGrid::Entry planned;
        planned.date = monday.addDays(2);
        planned.name = plan.getName();
        planned.type = QStringLiteral("Ride");
        planned.durationSec = 3600;
        planned.eventId = QStringLiteral("42");
        planned.plan = plan;
        entries << planned;
        CalendarGrid::Entry plain = planned;
        plain.date = monday.addDays(3);
        plain.plan.reset();
        plain.eventId = QStringLiteral("43");
        entries << plain;

        CalendarGrid grid;
        grid.resize(1120, 420);
        grid.setRange(monday, 1);
        grid.setEntries(entries);
        grid.show();
        QVERIFY(QTest::qWaitForWindowExposed(&grid));
        const QImage week = grid.grab().toImage();
        if (const QByteArray out = qgetenv("MT_CALENDAR_SHOT"); !out.isEmpty())
            week.save(QString::fromLocal8Bit(out) + QStringLiteral("-week.png"));
        // A card with a graph is taller: below the plain card's foot the day is empty, the graph card is not.
        const int cardFoot = 26 + 24 + 46 + 6;
        auto filled = [&](int day, int y) { return week.pixelColor(day * grid.width() / 7 + 60, y) != week.pixelColor(day * grid.width() / 7 + 60, 400); };
        QVERIFY(filled(2, cardFoot + 20));
        QVERIFY(filled(0, cardFoot + 20));
        QVERIFY(!filled(3, cardFoot + 20));
        // A double-click on the graph opens the planned workout as on its name.
        QSignalSpy opened(&grid, &CalendarGrid::activated);
        QTest::mouseDClick(&grid, Qt::LeftButton, {}, QPoint(2 * grid.width() / 7 + 60, cardFoot + 20));
        QCOMPARE(opened.size(), 1);

        // An easy ride with one sprint still shows its shape in the month view.
        CalendarGrid::Entry easy = ridden;
        easy.date = monday.addDays(1);
        easy.ridePowerFtp.clear();
        for (int bar = 0; bar < 96; ++bar)
            easy.ridePowerFtp << static_cast<float>(bar == 50 ? 1.6 : 0.5 + 0.12 * std::sin(bar / 9.0));
        entries << easy;
        grid.setEntries(entries);
        if (qEnvironmentVariableIsSet("MT_CALENDAR_SHOT")) {
            QPalette night(QColor(0x2b, 0x2b, 0x2b), QColor(0x2b, 0x2b, 0x2b));
            night.setColor(QPalette::WindowText, QColor(0xee, 0xee, 0xee));
            night.setColor(QPalette::Text, QColor(0xee, 0xee, 0xee));
            grid.setPalette(night);
        }
        grid.setRange(monday, 5, monday);
        grid.resize(1120, 640);
        QTest::qWait(50);
        if (const QByteArray out = qgetenv("MT_CALENDAR_SHOT"); !out.isEmpty())
            grid.grab().save(QString::fromLocal8Bit(out) + QStringLiteral("-month.png"));
    }

    void calendar_startsAPlannedWorkout()
    {
        QStandardPaths::setTestModeEnabled(true);
        Interval effort;
        effort.setTime(QTime(0, 20));
        effort.setPowerStepType(Interval::FLAT);
        effort.setTargetFTP_start(0.9);
        effort.setTargetFTP_end(0.9);
        auto planned = [&](const QDate &day, const QString &name, const QString &eventId) {
            CalendarGrid::Entry entry;
            entry.date = day;
            entry.name = name;
            entry.eventId = eventId;
            entry.durationSec = 1200;
            entry.plan = Workout(QString(), Workout::USER_MADE, {effort}, name, QString(), QString(), QString(), Workout::T_INTERVAL);
            return entry;
        };
        const QDate today = QDate::currentDate();
        const QDate other = today.dayOfWeek() == 1 ? today.addDays(1) : today.addDays(-1);   // the same week
        CalendarGrid::Entry unreadable = planned(other, QStringLiteral("No steps"), QStringLiteral("3"));
        unreadable.plan.reset();
        unreadable.dimmed = true;

        TabIntervalsIcu tab;
        tab.resize(1120, 520);
        QSignalSpy started(&tab, &TabIntervalsIcu::startRequested);
        tab.findChild<QPushButton *>(QStringLiteral("pushButton_weekView"))->click();
        tab.showPreview({planned(other, QStringLiteral("Other day"), QStringLiteral("1")),
                         planned(today, QStringLiteral("Over & Under"), QStringLiteral("2")), unreadable});
        tab.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tab));

        // Today's workout is picked already: one click starts it.
        auto *start = tab.findChild<QPushButton *>(QStringLiteral("pushButton_startWorkout"));
        QVERIFY(start && start->isEnabled());
        QCOMPARE(start->text(), QStringLiteral("Start Over && Under"));
        // Where the Courses page comes first, it says so.
        tab.setSelectsForCourse(true);
        QCOMPARE(start->text(), QStringLiteral("Select Over && Under"));
        tab.setSelectsForCourse(false);
        QCOMPARE(start->text(), QStringLiteral("Start Over && Under"));
        QVERIFY(start->geometry().right() > tab.width() - 20);   // the corner it has on the other pages
        start->click();
        QCOMPARE(started.size(), 1);
        QCOMPARE(started.takeFirst().constFirst().value<Workout>().getName(), QStringLiteral("Over & Under"));

        // Any other day: a click picks it for the button, a double-click starts it.
        auto *grid = tab.findChild<CalendarGrid *>();
        const QPoint card((other.dayOfWeek() - 1) * grid->width() / 7 + 40, 26 + 24 + 20);
        QTest::mouseClick(grid, Qt::LeftButton, {}, card);
        QCOMPARE(start->text(), QStringLiteral("Start Other day"));
        QCOMPARE(started.size(), 0);
        QTest::mouseDClick(grid, Qt::LeftButton, {}, card);
        QCOMPARE(started.size(), 1);
        QCOMPARE(started.takeFirst().constFirst().value<Workout>().getName(), QStringLiteral("Other day"));

        // One Intervals.icu could not read has nothing to ride.
        grid->select(QStringLiteral("3"));
        QVERIFY(!start->isEnabled());
    }

    void calendarGrid_weekAndMonthCardsPickAndOpen()
    {
        const QDate monday = QDate::currentDate().addDays(1 - QDate::currentDate().dayOfWeek());
        QVector<CalendarGrid::Entry> entries;
        CalendarGrid::Entry ridden;
        ridden.date = monday;
        ridden.name = QStringLiteral("Camp 1-1 Easy Start");
        ridden.type = QStringLiteral("Ridden");
        ridden.durationSec = 2400;
        ridden.ridden = true;
        entries << ridden;
        CalendarGrid::Entry planned;
        planned.date = monday.addDays(2);
        planned.name = QStringLiteral("Sweet Spot 3x12");
        planned.type = QStringLiteral("Ride");
        planned.durationSec = 3600;
        planned.eventId = QStringLiteral("42");
        entries << planned;
        CalendarGrid::Entry note;
        note.date = monday.addDays(4);
        note.name = QStringLiteral("Rest day");
        note.type = QStringLiteral("Note");
        entries << note;

        CalendarGrid grid;
        grid.resize(1120, 420);
        grid.setRange(monday, 1);
        grid.setEntries(entries);
        grid.show();
        QVERIFY(QTest::qWaitForWindowExposed(&grid));
        QSignalSpy picked(&grid, &CalendarGrid::selectionChanged);
        QSignalSpy opened(&grid, &CalendarGrid::activated);

        // Each day is a seventh of the width; a day's first card sits under its date.
        auto firstCardOf = [&](int day) { return QPoint(day * grid.width() / 7 + 40, 26 + 24 + 20); };
        QTest::mouseClick(&grid, Qt::LeftButton, {}, firstCardOf(0));
        QCOMPARE(grid.selectedEventId(), QString());
        QTest::mouseClick(&grid, Qt::LeftButton, {}, firstCardOf(4));
        QCOMPARE(grid.selectedEventId(), QString());
        QTest::mouseClick(&grid, Qt::LeftButton, {}, firstCardOf(2));
        QCOMPARE(grid.selectedEventId(), QStringLiteral("42"));
        QCOMPARE(picked.count(), 1);
        QTest::mouseDClick(&grid, Qt::LeftButton, {}, firstCardOf(2));
        QCOMPARE(opened.count(), 1);
        QCOMPARE(opened.constFirst().constFirst().toString(), QStringLiteral("42"));
        QVERIFY(!grid.grab().isNull());
        grid.grab().save(m_outDir + QStringLiteral("/calendar_week.png"), "PNG");

        // A month: six weeks; a crowded day shows "+N more" instead of spilling over.
        const QDate first(monday.year(), monday.month(), 1);
        for (int extra = 0; extra < 5; ++extra) {
            CalendarGrid::Entry more = note;
            more.date = monday.addDays(4);
            more.name = QStringLiteral("Event %1").arg(extra);
            entries << more;
        }
        grid.setRange(first.addDays(1 - first.dayOfWeek()), 6, first);
        grid.setEntries(entries);
        QCOMPARE(grid.weeks(), 6);
        QCOMPARE(grid.selectedEventId(), QStringLiteral("42"));
        grid.resize(1120, 640);
        QVERIFY(!grid.grab().isNull());
        grid.grab().save(m_outDir + QStringLiteral("/calendar_month.png"), "PNG");
    }


    void initTestCase()
    {
        m_timestamp = QDateTime::currentDateTimeUtc()
                          .toString("yyyy-MM-ddTHH-mm-ssZ");
        m_outDir = QCoreApplication::applicationDirPath();
        QDir().mkpath(m_outDir);

        // Register a minimal Account so Workout metric calculations don't crash.
        m_account = new Account(this);
        m_account->FTP  = 250;
        m_account->LTHR = 165;
        m_account->email       = QStringLiteral("test@ci.example");
        m_account->email_clean = QStringLiteral("testciexample");
        m_account->isOffline   = true;
        qApp->setProperty("Account", QVariant::fromValue<Account *>(m_account));
    }

    void cleanupTestCase()
    {
        qApp->setProperty("Account", QVariant());
    }

    void testSensorStrip_statesRetryAndAutoHide()
    {
        SensorStatusStrip strip;
        strip.addSensor(1, QStringLiteral("Trainer"), QStringLiteral("KICKR CORE 5A2C"));
        strip.addSensor(2, QStringLiteral("Heart Rate"));
        strip.show();
        QVERIFY(strip.chipText(1).startsWith(QStringLiteral("Trainer: KICKR CORE 5A2C · Searching")));

        QSignalSpy retrySpy(&strip, &SensorStatusStrip::retryRequested);
        auto *trainerChip = strip.findChild<QToolButton *>(QStringLiteral("sensorChip1"));
        QVERIFY(trainerChip != nullptr);
        trainerChip->click();
        QCOMPARE(retrySpy.count(), 0);              // searching: nothing to retry

        strip.setState(1, SensorStatusStrip::State::NotFound);
        trainerChip->click();
        QCOMPARE(retrySpy.count(), 1);
        QCOMPARE(retrySpy.takeFirst().at(0).toInt(), 1);

        strip.setState(1, SensorStatusStrip::State::Connected);
        strip.setState(2, SensorStatusStrip::State::Connected);
        QCOMPARE(strip.chipText(2), QStringLiteral("Heart Rate · Connected"));
        QTRY_VERIFY_WITH_TIMEOUT(!strip.isVisible(), 7000);   // steps aside once all are in

        strip.setState(2, SensorStatusStrip::State::Lost);
        QVERIFY(strip.isVisible());                  // back as soon as one drops
    }

    void testSensorStrip_leavesOnceTheRideStarts()
    {
        SensorStatusStrip strip;
        strip.addSensor(1, QStringLiteral("Trainer"));
        strip.addSensor(2, QStringLiteral("Zwift Click"));
        strip.setState(1, SensorStatusStrip::State::Connected);
        strip.setState(2, SensorStatusStrip::State::Lost);
        strip.show();
        strip.rideStarted();
        QTRY_VERIFY_WITH_TIMEOUT(!strip.isVisible(), 7000);   // a missing sensor no longer holds it up

        strip.setState(1, SensorStatusStrip::State::Lost);
        QVERIFY(strip.isVisible());                  // a drop shows it a moment
        QTRY_VERIFY_WITH_TIMEOUT(!strip.isVisible(), 7000);
        strip.setState(1, SensorStatusStrip::State::Connected);
        strip.setState(1, SensorStatusStrip::State::Lost);
        QVERIFY(!strip.isVisible());                 // not again within the minute
    }

    void testSimulatedDataNotice_showsAndHides()
    {
        Interval interval;
        interval.setTime(QTime(0, 1, 0));
        Workout workout(QString(), Workout::USER_MADE, {interval}, QStringLiteral("Notice test"),
                        QString(), QString(), QString(), Workout::T_OTHERS);
        WorkoutPlot plot;
        plot.setUserData(200.0, 170.0);
        plot.setWorkoutData(workout, true);
        plot.resize(800, 300);
        plot.show();
        (void)QTest::qWaitForWindowExposed(&plot);

        QLabel *notice = plot.findChild<QLabel *>(QStringLiteral("labelNotice"));
        QVERIFY2(notice != nullptr, "WorkoutPlot must own the centred notice label");
        QVERIFY(!notice->isVisible());

        plot.showNotice(QStringLiteral("Using simulated data"));
        QVERIFY(notice->isVisible());
        QCOMPARE(notice->text(), QStringLiteral("Using simulated data"));

        plot.hideNotice();
        QTRY_VERIFY_WITH_TIMEOUT(!notice->isVisible(), 3000);
    }

    // Keyboard-sized difficulty changes must use the same state transition as
    // the on-screen 1% buttons. Otherwise the ERG target changes while the
    // percentage label retains an independent, stale value.
    void testWorkoutDifficulty_keyboardAndButtonStaySynchronized()
    {
        Interval interval;
        interval.setTime(QTime(0, 1, 0));
        interval.setPowerStepType(Interval::FLAT);
        interval.setTargetFTP_start(0.75);
        interval.setTargetFTP_end(0.75);

        Workout workout(QString(), Workout::USER_MADE, {interval},
                        QStringLiteral("Difficulty test"), QString(),
                        QString(), QString(), Workout::T_OTHERS);

        WorkoutPlot plot;
        plot.setUserData(200.0, 170.0);
        plot.setWorkoutData(workout, true);

        QLabel *difficultyLabel =
            plot.findChild<QLabel *>(QStringLiteral("labelDifficulty"));
        QVERIFY2(difficultyLabel != nullptr,
                 "WorkoutPlot must expose its difficulty label for UI verification");

        QSignalSpy changedSpy(&plot, &WorkoutPlot::workoutDifficultyChanged);

        plot.adjustDifficultyBy(5);       // '+' keyboard shortcut
        QCOMPARE(difficultyLabel->text(), QStringLiteral("+5%"));
        QCOMPARE(changedSpy.takeFirst().at(0).toInt(), 5);

        plot.increaseDifficulty();        // on-screen '+' button
        QCOMPARE(difficultyLabel->text(), QStringLiteral("+6%"));
        QCOMPARE(changedSpy.takeFirst().at(0).toInt(), 6);

        plot.adjustDifficultyBy(200);     // keyboard route shares UI bounds
        QCOMPARE(difficultyLabel->text(), QStringLiteral("+100%"));
        QCOMPARE(changedSpy.takeFirst().at(0).toInt(), 100);

        plot.adjustDifficultyBy(-5);      // '-' keyboard shortcut
        QCOMPARE(difficultyLabel->text(), QStringLiteral("+95%"));
        QCOMPARE(changedSpy.takeFirst().at(0).toInt(), 95);

        plot.decreaseDifficulty();        // on-screen '−' button
        QCOMPARE(difficultyLabel->text(), QStringLiteral("+94%"));
        QCOMPARE(changedSpy.takeFirst().at(0).toInt(), 94);

        plot.adjustDifficultyBy(-200);
        QCOMPARE(difficultyLabel->text(), QStringLiteral("-100%"));
        QCOMPARE(changedSpy.takeFirst().at(0).toInt(), -100);
    }

    // -----------------------------------------------------------------------
    // testPostWorkoutSummary_metricsVisible
    //
    // Show the PostWorkoutSummaryWindow and verify that the key metric labels
    // exist and display non-empty text.
    // -----------------------------------------------------------------------
    void testPostWorkoutSummary_metricsVisible()
    {
        PostWorkoutSummaryWindow window;
        window.show();
        (void)QTest::qWaitForWindowExposed(&window);

        // Verify metric labels are present and non-empty
        const QStringList expectedMetrics = {
            "Average Power", "Normalized Power", "Intensity Factor",
            "TSS", "Duration", "Avg Heart Rate", "Avg Cadence", "Avg Speed"
        };

        for (const QString &metricName : expectedMetrics) {
            const QString objName = "metric_name_" + metricName;
            QLabel *nameLbl = window.findChild<QLabel *>(objName);
            QVERIFY2(nameLbl != nullptr,
                     qPrintable(QString("Missing metric label: %1").arg(metricName)));
            QVERIFY2(!nameLbl->text().isEmpty(),
                     qPrintable(QString("Metric label is empty: %1").arg(metricName)));

            const QString valObjName = "metric_val_" + metricName;
            QLabel *valLbl = window.findChild<QLabel *>(valObjName);
            QVERIFY2(valLbl != nullptr,
                     qPrintable(QString("Missing metric value label for: %1").arg(metricName)));
            QVERIFY2(!valLbl->text().isEmpty(),
                     qPrintable(QString("Metric value is empty for: %1").arg(metricName)));
        }

        qDebug().noquote()
            << "[PostWorkout] All" << expectedMetrics.size()
            << "metric labels are visible and non-empty — PASS";

        // Screenshot
        const QString screenshotName =
            QString("ui-screens-post-workout-%1-%2.png")
                .arg(kPlatformTag, m_timestamp);
        saveScreenshot(window, screenshotName, m_outDir);
    }

};

QTEST_MAIN(TstUiScreens)
#include "tst_ui_screens.moc"
