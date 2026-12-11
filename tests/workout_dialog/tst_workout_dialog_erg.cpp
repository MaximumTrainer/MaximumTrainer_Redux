/*
 * Drives a real WorkoutDialog with a controllable trainer and checks the
 * commands it sends on pause / resume. Regression guard for v0.0.324, where a resume
 * left the trainer in free ride, so watts climbed with cadence instead of
 * holding the ERG target.
 */
#include <QApplication>
#include <QLabel>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>

#include "account.h"
#include "cadenceeditor.h"
#include "hreditor.h"
#include "interval.h"
#include "managerachievement.h"
#include "powereditor.h"
#include "dataworkout.h"
#include "datapower.h"
#include "util.h"
#include <QDir>
#include <QFileInfo>
#include "infowidget.h"
#include "simulator_hub.h"
#include "radio.h"
#include "radiotablemodel.h"
#include "sensorstatusstrip.h"
#ifndef Q_OS_WASM
#include "device_session.h"
#endif
#include "sensor.h"
#include "settings.h"
#include "soundplayer.h"
#include "trackpoint.h"
#include "workout.h"
#include "workoutdialog.h"
#include "workoutplotzoomer.h"
#include "workoutprofile.h"
#include "zoneblock.h"
#include "idlecursor.h"
#include "delegaterowhover.h"
#include "powerzones.h"

#include <QImage>
#include <QPainter>
#include <QStandardItemModel>
#include <QTableView>

#include <qwt_scale_div.h>
#ifndef Q_OS_WASM
#include "zwift_click_manager.h"
#endif

namespace {
constexpr int kFtpWatts = 250;
constexpr double kTargetShareOfFtp = 0.64;
constexpr int kTargetWatts = 160;   // 0.64 * 250

Workout makeErgWorkout()
{
    Interval steady;
    steady.setTime(QTime(0, 20, 0));
    steady.setPowerStepType(Interval::FLAT);
    steady.setTargetFTP_start(kTargetShareOfFtp);
    steady.setTargetFTP_end(kTargetShareOfFtp);
    steady.setTargetFTP_range(5);
    steady.setRightPowerTarget(-1.0);
    return Workout("erg_test.workout", Workout::USER_MADE, {steady}, "ERG test", "MaximumTrainer",
                   "ERG pause/resume", "Base", Workout::T_ENDURANCE);
}

Interval ergInterval(int seconds)
{
    Interval steady;
    steady.setTime(QTime(0, 0, 0).addSecs(seconds));
    steady.setPowerStepType(Interval::FLAT);
    steady.setTargetFTP_start(kTargetShareOfFtp);
    steady.setTargetFTP_end(kTargetShareOfFtp);
    steady.setTargetFTP_range(5);
    steady.setRightPowerTarget(-1.0);
    return steady;
}

// 1 Dec ride: 202 W, a sprint on the gears, 202 W again.
Workout makeErgSprintErgWorkout()
{
    Interval sprint;
    sprint.setTime(QTime(0, 0, 3));
    sprint.setPowerStepType(Interval::NONE);
    return Workout("erg_sprint.workout", Workout::USER_MADE, {ergInterval(3), sprint, ergInterval(600)},
                   "ERG sprint", "MaximumTrainer", "ERG - gears - ERG", "Base", Workout::T_ENDURANCE);
}

Interval flatAt(double shareOfFtp, int seconds)
{
    Interval interval = ergInterval(seconds);
    interval.setTargetFTP_start(shareOfFtp);
    interval.setTargetFTP_end(shareOfFtp);
    return interval;
}

double lastLoad(const QSignalSpy &spy)
{
    return spy.isEmpty() ? -1.0 : spy.last().at(1).toDouble();
}
}

class TstWorkoutDialogErg : public QObject
{
    Q_OBJECT

private:
    Account *m_account = nullptr;
    WorkoutDialog *m_dialog = nullptr;
    QSignalSpy *m_loads = nullptr;
    QSignalSpy *m_slopes = nullptr;
    QSignalSpy *m_resistances = nullptr;

    void openDialog(bool virtualShifting, int rampSeconds)
    {
        m_account->FTP = kFtpWatts;
        m_account->control_trainer_resistance = true;
        m_account->virtual_shifting = virtualShifting;
        m_account->erg_smoothing_duration_s = rampSeconds;
        m_account->display_video = 0;
        m_account->isOffline = true;

        m_dialog = new WorkoutDialog(makeErgWorkout(), QList<Radio>(), nullptr);
        m_loads = new QSignalSpy(m_dialog, &WorkoutDialog::setLoad);
        m_slopes = new QSignalSpy(m_dialog, &WorkoutDialog::setSlope);
        m_resistances = new QSignalSpy(m_dialog, &WorkoutDialog::setResistance);
        m_dialog->setResistanceLevelSupported(virtualShifting);
        m_dialog->enableTrainerControl();

        m_dialog->start_or_pause_workout();
        QTRY_COMPARE_WITH_TIMEOUT(lastLoad(*m_loads), double(kTargetWatts), rampSeconds * 1000 + 3000);
        clearSpies();
    }

    void clearSpies()
    {
        m_loads->clear();
        m_slopes->clear();
        m_resistances->clear();
    }

    bool sentFreeRide() const { return !m_slopes->isEmpty() || !m_resistances->isEmpty(); }

private slots:
    // A hidden cursor comes back on a key press, not only when the mouse moves.
    void idleCursor_keyPressShowsIt()
    {
        QWidget window;
        window.resize(400, 300);
        window.show();
        window.activateWindow();
        if (!QTest::qWaitForWindowActive(&window))
            QSKIP("No active window on this platform");
        QCursor::setPos(window.frameGeometry().center());
        IdleCursor cursor(&window, 0);
        QTRY_VERIFY_WITH_TIMEOUT(cursor.isHidden(), 2000);
        QCOMPARE(QApplication::overrideCursor()->shape(), Qt::BlankCursor);

        QTest::keyClick(&window, Qt::Key_Escape);
        QVERIFY(!cursor.isHidden());
        QCOMPARE(QApplication::overrideCursor(), nullptr);
    }

    void initTestCase()
    {
        QStandardPaths::setTestModeEnabled(true);
        qRegisterMetaType<Sensor>("Sensor");
        qRegisterMetaType<QList<Sensor>>("QList<Sensor>");
        qRegisterMetaType<QList<int>>("QList<int>");
        qRegisterMetaType<QList<Trackpoint>>("QList<Trackpoint>");

        m_account = new Account(qApp);
        qApp->setProperty("Account", QVariant::fromValue<Account *>(m_account));
        qApp->setProperty("User_Settings", QVariant::fromValue<Settings *>(new Settings(qApp)));
        qApp->setProperty("SoundPlayer", QVariant::fromValue<SoundPlayer *>(new SoundPlayer(qApp)));
        qApp->setProperty("ManagerAchievement",
                          QVariant::fromValue<ManagerAchievement *>(new ManagerAchievement(qApp)));
    }

    void cleanup()
    {
        delete m_loads;
        delete m_slopes;
        delete m_resistances;
        m_loads = m_slopes = m_resistances = nullptr;
        delete m_dialog;
        m_dialog = nullptr;
    }

    // ERG off in Devices: the trainer must never get a target-power command,
    // whether the rider uses virtual gears or a flat road.
    void ergOff_neverSendsErgCommand_data()
    {
        QTest::addColumn<bool>("virtualShifting");
        QTest::newRow("virtual gears") << true;
        QTest::newRow("flat road") << false;
    }

    void ergOff_neverSendsErgCommand()
    {
        QFETCH(bool, virtualShifting);
        m_account->FTP = kFtpWatts;
        m_account->control_trainer_resistance = false;
        m_account->virtual_shifting = virtualShifting;
        m_account->erg_smoothing_duration_s = 3;
        m_account->display_video = 0;
        m_account->isOffline = true;

        m_dialog = new WorkoutDialog(makeErgWorkout(), QList<Radio>(), nullptr);
        m_loads = new QSignalSpy(m_dialog, &WorkoutDialog::setLoad);
        m_slopes = new QSignalSpy(m_dialog, &WorkoutDialog::setSlope);
        m_resistances = new QSignalSpy(m_dialog, &WorkoutDialog::setResistance);
        m_dialog->setResistanceLevelSupported(true);
        m_dialog->enableTrainerControl();

        m_dialog->start_or_pause_workout();   // start
        QTest::qWait(2500);                   // clock ticks re-send the gear
        m_dialog->start_or_pause_workout();   // pause
        m_dialog->start_or_pause_workout();   // resume
        QTest::qWait(1500);
        QVERIFY(sentFreeRide());
        QVERIFY2(m_loads->isEmpty(), "ERG off sent a target-power (ERG) command");
        delete m_dialog;                      // closing must not send one either
        m_dialog = nullptr;
        QVERIFY2(m_loads->isEmpty(), "ERG off sent a target-power (ERG) command on close");
    }

    void ergReturnsAfterAGearIntervalWithTheSameTarget_data()
    {
        QTest::addColumn<int>("rampSeconds");
        QTest::newRow("ERG smoothing") << 2;
        QTest::newRow("no smoothing") << 0;
    }

    void ergReturnsAfterAGearIntervalWithTheSameTarget()
    {
        QFETCH(int, rampSeconds);
        m_account->FTP = kFtpWatts;
        m_account->control_trainer_resistance = true;
        m_account->virtual_shifting = true;
        m_account->erg_smoothing_duration_s = rampSeconds;
        m_account->display_video = 0;
        m_account->isOffline = true;

        m_dialog = new WorkoutDialog(makeErgSprintErgWorkout(), QList<Radio>(), nullptr);
        m_loads = new QSignalSpy(m_dialog, &WorkoutDialog::setLoad);
        m_slopes = new QSignalSpy(m_dialog, &WorkoutDialog::setSlope);
        m_resistances = new QSignalSpy(m_dialog, &WorkoutDialog::setResistance);
        m_dialog->setResistanceLevelSupported(true);
        m_dialog->enableTrainerControl();

        m_dialog->start_or_pause_workout();
        QTRY_COMPARE_WITH_TIMEOUT(lastLoad(*m_loads), double(kTargetWatts), 3000);
        QTRY_VERIFY_WITH_TIMEOUT(!m_resistances->isEmpty(), 6000);   // the sprint is on the gears
        m_loads->clear();
        QTRY_COMPARE_WITH_TIMEOUT(lastLoad(*m_loads), double(kTargetWatts), 6000);
    }

    void pauseAndResumeKeepErg()
    {
        openDialog(false, 0);

        m_dialog->start_or_pause_workout();   // pause
        QVERIFY(!sentFreeRide());
        m_dialog->start_or_pause_workout();   // resume
        QTest::qWait(300);
        QVERIFY(!sentFreeRide());
        for (const QList<QVariant> &load : std::as_const(*m_loads))
            QCOMPARE(load.at(1).toDouble(), double(kTargetWatts));
    }

    // Enter belongs to text fields; Space starts and pauses.
    // A single 0 W packet late in an interval used to stretch the power graph
    // down to 0, leaving the target band as a thin strip at the top.
    void powerGraphKeepsTheTargetBandInViewAfterADropout()
    {
        openDialog(false, 0);
        auto *zoomer = m_dialog->findChild<WorkoutPlotZoomer *>(QStringLiteral("wid_2_workoutPlot_PowerZoom"));
        QVERIFY(zoomer);
        double timeSec = 600.0;
        for (int sample = 0; sample < 20; ++sample, timeSec += 0.5) {
            zoomer->updateCurve(timeSec, kTargetWatts);
            zoomer->updateTextLabelValue(kTargetWatts);
        }
        zoomer->updateCurve(timeSec, 0);
        zoomer->updateTextLabelValue(0);
        zoomer->updateCurve(timeSec + 0.5, kTargetWatts);
        zoomer->updateTextLabelValue(kTargetWatts);
        zoomer->moveIntervalTime((timeSec + 0.5) * 1000.0);

        const QwtScaleDiv axis = zoomer->axisScaleDiv(QwtPlot::yLeft);
        const double share = (kTargetWatts - axis.lowerBound()) / (axis.upperBound() - axis.lowerBound());
        QVERIFY2(axis.lowerBound() > 0.0, qPrintable(QString::number(axis.lowerBound())));
        QVERIFY2(share >= 0.25 && share <= 0.75, qPrintable(QString::number(share)));
    }

    void radioListMovesAStationUpAndDown()
    {
        RadioTableModel model;
        const auto station = [](const QString &name) { return Radio(name, QString(), false, 128, QString(), QString()); };
        model.setRadios({station("A"), station("B"), station("C")});
        const auto names = [&model]() {
            QStringList list;
            for (const Radio &radio : model.getAllRadios())
                list << radio.getName();
            return list.join(',');
        };
        QVERIFY(model.moveRadio(2, -1));
        QCOMPARE(names(), QStringLiteral("A,C,B"));
        QVERIFY(model.moveRadio(0, +1));
        QCOMPARE(names(), QStringLiteral("C,A,B"));
        QVERIFY(!model.moveRadio(0, -1));
        QVERIFY(!model.moveRadio(2, +1));
        QCOMPARE(names(), QStringLiteral("C,A,B"));
    }

#ifndef Q_OS_WASM
    // Simulated sensors keep their per-ride flow: the app-wide session then
    // holds no device, and nothing paired means nothing to connect.
    void deviceSession_holdsNothingOutsideSoloLive()
    {
        m_account->use_zwift_click = false;
        m_account->rowing_mode = false;
        DeviceSession session(m_account);

        m_account->use_simulated_sensors = true;
        session.reconfigure();
        QCOMPARE(session.mode(), DeviceSession::Mode::Simulated);
        QVERIFY(session.items().isEmpty());
        QVERIFY(!session.connector());

        m_account->use_simulated_sensors = false;
        session.reconfigure();
        QCOMPARE(session.mode(), DeviceSession::Mode::NothingPaired);

        session.setPaused(true);
        QCOMPARE(session.mode(), DeviceSession::Mode::Paused);
        session.setPaused(false);
        QCOMPARE(session.mode(), DeviceSession::Mode::NothingPaired);
    }
#endif

    // Rowing mode with a cycling workout that has rpm targets: the dialog says
    // the targets are ignored. The notice used to be shown before the plot had
    // built its label, which crashed the web app.
    void rowingMode_cyclingCadenceTargets_showsNoticeOnThePlot()
    {
        Interval steady = ergInterval(600);
        steady.setCadenceStepType(Interval::FLAT);
        steady.setTargetCadence_start(90);
        steady.setTargetCadence_end(90);
        steady.setTargetCadence_range(5);
        const Workout cycling("rpm_test.workout", Workout::USER_MADE, {steady}, "Rpm test", "MaximumTrainer",
                              "Cadence targets", "Base", Workout::T_ENDURANCE);

        m_account->rowing_mode = true;
        m_account->display_video = 0;
        m_account->isOffline = true;
        m_dialog = new WorkoutDialog(cycling, QList<Radio>(), nullptr);
        m_account->rowing_mode = false;

        auto *notice = m_dialog->findChild<QLabel *>(QStringLiteral("labelNotice"));
        QVERIFY(notice);
        QVERIFY2(notice->text().contains(QStringLiteral("Cadence targets ignored")), qPrintable(notice->text()));
        QVERIFY(!notice->isHidden());
    }

    void sensorStrip_staysVisibleWithoutAutoHide()
    {
        SensorStatusStrip strip;
        strip.setAutoHide(false);
        strip.show();
        strip.addSensor(1, QStringLiteral("Trainer"));
        strip.setState(1, SensorStatusStrip::State::Connected);
        QTest::qWait(5300);
        QVERIFY(strip.isVisible());
        strip.clear();
        QVERIFY(strip.chipText(1).isEmpty());
    }

    // Dual recording: the 2nd power meter's file sits in History/Dual recording,
    // is named after the meter, and never reaches the live graphs.
    void dualRecording_fileIsTaggedAndOffTheGraphs()
    {
        DataWorkout secondary(makeErgWorkout(), kFtpWatts);
        secondary.setFeedsGraphs(false);
        const int graphPointsBefore = DataPower::instance().size();
        const QDateTime started = QDateTime::currentDateTimeUtc();
        secondary.setStartTimeWorkout(started);
        secondary.initFitFile(QStringLiteral("rider"), QStringLiteral("Sweet Spot"), started, false,
                              QStringLiteral("Assioma Duo"), QString::fromLatin1(WorkoutDialog::kDualRecordingFolder));
        for (int second = 1; second <= 5; ++second)
            secondary.updateData(second, 140, 90, 30.0, 230.0, -1, -1, -1);
        secondary.writeEndFile(5.0);
        secondary.closeFitFile();

        const QString file = secondary.getFitFilename();
        QVERIFY2(QFileInfo::exists(file), qPrintable(file));
        QCOMPARE(QFileInfo(file).dir().dirName(), QStringLiteral("Dual recording"));
        QVERIFY2(QFileInfo(file).fileName().endsWith(QStringLiteral("-Sweet Spot [Assioma Duo].fit")), qPrintable(file));
        QCOMPARE(QFileInfo(file).dir().absolutePath(),
                 QDir(Util::getSystemPathHistory() + QStringLiteral("/Dual recording")).absolutePath());
        QCOMPARE(DataPower::instance().size(), graphPointsBefore);
        QFile::remove(file);
    }

    // The 2nd meter shares the power card: an orange line on the same graph and
    // an orange reading under the main value, with its gap (+5 W = 5 W higher).
    void dualRecording_powerCardShowsTheSecondMeterInOrange()
    {
        openDialog(false, 0);
        auto *info = m_dialog->findChild<InfoWidget *>(QStringLiteral("wid_2_infoBoxPower"));
        auto *graph = m_dialog->findChild<WorkoutPlotZoomer *>(QStringLiteral("wid_2_workoutPlot_PowerZoom"));
        QVERIFY(info && graph);
        QVERIFY(info->secondaryReading().isEmpty());
        m_dialog->setDualRecording(QStringLiteral("Victory MaJet"), QStringLiteral("Assioma Duo"));
        QCOMPARE(info->secondaryReading(), QStringLiteral("ASSIOMA DUO"));
        QCOMPARE(graph->secondaryLabel(), QStringLiteral("ASSIOMA DUO"));

        m_dialog->PowerDataReceived(1, 200);
        m_dialog->SecondaryPowerDataReceived(1, 205);
        QCOMPARE(info->secondaryReading(), QStringLiteral("ASSIOMA DUO  205 W  +5 W"));
        QCOMPARE(graph->secondaryLabel(), QStringLiteral("ASSIOMA DUO  205 W  +5 W"));
        QCOMPARE(info->findChild<QLabel *>(QStringLiteral("label_currentValue"))->text(), QStringLiteral("200"));

        m_dialog->PowerDataReceived(1, 210);
        m_dialog->SecondaryPowerDataReceived(1, 205);   // both average 205: no gap
        QCOMPARE(info->secondaryReading(), QStringLiteral("ASSIOMA DUO  205 W"));
    }

    // Simulated rides dual record: the 2nd stream stays a few watts off the main one.
    void simulator_sendsASecondPowerMeterCloseToTheMainOne()
    {
        SimulatorHub hub;
        hub.setSecondaryPowerEnabled(true);
        QSignalSpy main(&hub, &SimulatorHub::signal_power);
        QSignalSpy second(&hub, &SimulatorHub::signal_secondaryPower);
        hub.start();
        QTRY_VERIFY_WITH_TIMEOUT(second.count() >= 3, 10000);
        hub.stop();
        for (int index = 0; index < second.count() && index < main.count(); ++index) {
            const int gap = second.at(index).at(1).toInt() - main.at(index).at(1).toInt();
            QVERIFY2(gap >= -7 && gap <= 8, qPrintable(QString::number(gap)));
        }
    }

    void enterIsNotAHotkey()
    {
        openDialog(false, 0);   // started
        m_dialog->show();
        QSignalSpy pauses(m_dialog, &WorkoutDialog::pauseClock);
        QTest::keyClick(m_dialog, Qt::Key_Return);
        QTest::keyClick(m_dialog, Qt::Key_Enter);
        QCOMPARE(pauses.count(), 0);
        QVERIFY(m_dialog->isVisible());
        QTest::keyClick(m_dialog, Qt::Key_Space);
        QCOMPARE(pauses.count(), 1);
    }

    // Starting a Bluetooth scan spins an event loop on Windows, so a half-built
    // dialog would get clock data (crash of 2026-11-25).
    void constructorStartsNoBluetoothScan()
    {
        m_account->use_zwift_click = true;
        m_dialog = new WorkoutDialog(makeErgWorkout(), QList<Radio>(), nullptr);
        m_account->use_zwift_click = false;
        QVERIFY(m_dialog->findChildren<ZwiftClickManager *>().isEmpty());
    }

    // A progressive step shows "to" between its two values, uncut. The wide font
    // stands in for Windows scaling.
    void progressiveEditorsShowWholeToLabel()
    {
        Interval ramp;
        ramp.setTime(QTime(0, 5, 0));
        ramp.setPowerStepType(Interval::PROGRESSIVE);
        ramp.setCadenceStepType(Interval::PROGRESSIVE);
        ramp.setHrStepType(Interval::PROGRESSIVE);
        ramp.setRightPowerTarget(0.5);

        PowerEditor power;
        CadenceEditor cadence;
        HrEditor heartRate;
        power.setInterval(ramp);
        cadence.setInterval(ramp);
        heartRate.setInterval(ramp);

        QFont wideFont = QApplication::font();
        wideFont.setPointSize(13);
        QList<QPair<QWidget *, QString>> editors = {{&power, "label_toFtpTxt"},
                                                    {&cadence, "label_toCadenceTxt"},
                                                    {&heartRate, "label_toLthrTxt"}};
        for (const auto &[editor, labelName] : editors) {
            editor->setFont(wideFont);
            editor->resize(350, 90);
            editor->show();
            QVERIFY(QTest::qWaitForWindowExposed(editor));
            auto *label = editor->findChild<QLabel *>(labelName);
            QVERIFY2(label && label->isVisible(), qPrintable(labelName));
            QVERIFY2(label->width() >= label->sizeHint().width(), qPrintable(labelName));
        }
    }

    // The list graph: one zone-coloured block per interval, height = % FTP.
    void workoutProfile_drawsZoneBlocksAndMergesSteadySteps()
    {
        const QVector<int> bounds = PowerZones::boundsPct({});
        const Workout steps("p.workout", Workout::USER_MADE, {flatAt(0.5, 600), flatAt(1.0, 600)}, "Steps",
                            "MaximumTrainer", "", "Base", Workout::T_THRESHOLD);
        QImage image(200, 64, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        WorkoutProfile::paint(&painter, QRectF(0, 0, 200, 64), steps, bounds);
        painter.end();
        QCOMPARE(image.pixelColor(50, 60).rgb(), PowerZones::color(0).rgb());     // 50 %: Z1
        QCOMPARE(image.pixelColor(150, 60).rgb(), PowerZones::color(3).rgb());    // 100 %: Z4
        QCOMPARE(image.pixelColor(50, 30).alpha(), 0);                            // the easy block is lower
        QVERIFY(image.pixelColor(150, 30).alpha() > 0);

        // Steps that only change cadence stay one block, with no seam.
        const Workout steady("s.workout", Workout::USER_MADE, {flatAt(0.6, 600), flatAt(0.6, 600)}, "Steady",
                             "MaximumTrainer", "", "Base", Workout::T_ENDURANCE);
        image.fill(Qt::transparent);
        painter.begin(&image);
        WorkoutProfile::paint(&painter, QRectF(0, 0, 200, 64), steady, bounds);
        painter.end();
        for (int x = 95; x <= 105; ++x)
            QCOMPARE(image.pixelColor(x, 60).alpha(), 255);
    }

    // A ramp crossing zones is cut into solid pieces at each bound (a gradient
    // relative to the shape shifted on QWT's partial repaints).
    void zoneBlock_rampIsCutAtTheZoneBounds()
    {
        const QVector<int> bounds = PowerZones::boundsPct({});   // 55/75/90/...
        const QVector<ZoneBlock::Piece> ramp = ZoneBlock::pieces(50.0, 80.0, bounds);
        QCOMPARE(ramp.size(), 3);
        QCOMPARE(ramp.at(0).zone, 0);
        QCOMPARE(ramp.at(1).zone, 1);
        QCOMPARE(ramp.at(2).zone, 2);
        QVERIFY(qFuzzyCompare(ramp.at(0).to, 5.0 / 30.0));
        QVERIFY(qFuzzyCompare(ramp.at(1).to, 25.0 / 30.0));
        QCOMPARE(ramp.at(2).to, 1.0);
        const QVector<ZoneBlock::Piece> steady = ZoneBlock::pieces(55.0, 55.0, bounds);
        QCOMPARE(steady.size(), 1);
        QCOMPARE(steady.at(0).zone, 0);
        const QList<QwtPlotShapeItem *> items = ZoneBlock::shapes(0, 600, flatAt(0.6, 600), 250, bounds,
                                                                  ZoneBlock::Shape::Block, 150, 9);
        QCOMPARE(items.size(), 1);
        QCOMPARE(items.first()->brush().style(), Qt::SolidPattern);
        qDeleteAll(items);
    }

    // Selection fills the whole row in every column (native styles left
    // half-selected rows on Windows).
    void workoutList_selectionFillsEveryCell()
    {
        QStandardItemModel model(1, 3);
        model.setItem(0, 0, new QStandardItem(QStringLiteral("Camp 1-1")));
        model.setItem(0, 1, new QStandardItem(QStringLiteral("Base")));
        model.setItem(0, 2, new QStandardItem(QStringLiteral("0:40")));
        QTableView view;
        view.setModel(&model);
        delegateRowHover delegate;
        const QColor highlight = view.palette().color(QPalette::Active, QPalette::Highlight);
        for (int column = 0; column < 3; ++column) {
            QImage cell(120, 40, QImage::Format_ARGB32);
            cell.fill(Qt::black);
            QPainter painter(&cell);
            QStyleOptionViewItem option;
            option.initFrom(&view);
            option.rect = cell.rect();
            option.state |= QStyle::State_Selected | QStyle::State_HasFocus;
            option.widget = &view;
            delegate.paint(&painter, option, model.index(0, column));
            painter.end();
            QCOMPARE(cell.pixelColor(1, 1).rgb(), highlight.rgb());
            QCOMPARE(cell.pixelColor(118, 38).rgb(), highlight.rgb());
        }
    }

};

QTEST_MAIN(TstWorkoutDialogErg)
#include "tst_workout_dialog_erg.moc"
