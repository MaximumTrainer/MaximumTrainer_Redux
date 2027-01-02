/*
 * Drives a real WorkoutDialog in bot-race mode: the race starts with the ride,
 * follows the rider's live power, steers the trainer by the road grade at 50 %
 * difficulty, and stands still while the ride is paused.
 */
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QRadioButton>
#include "graphicssettings.h"
#include "racecolours.h"
#include "ridersettings.h"
#include "sharedroad.h"
#include <QLineEdit>
#include <QSpinBox>
#include <QToolButton>
#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QMessageBox>
#include <QMouseEvent>
#include <QtMath>
#include <QSettings>
#include <QFileInfo>
#include <QPushButton>
#include <QSplitter>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeWidget>
#include <fstream>
#include <memory>
#include <optional>
#include <vector>
#include <QScopeGuard>

#include "account.h"
#include "fit_decode.hpp"
#include "fit_mesg_broadcaster.hpp"
#include "fitactivitycreator.h"
#include "interval.h"
#include "managerachievement.h"
#include "postworkoutpanel.h"
#include "racecourse.h"
#include "racescenery.h"
#include "racesimulation.h"
#include "raceghost.h"
#include "courserecords.h"
#include "achievementcatalog.h"
#include "coursespage.h"
#include "courseridesummary.h"
#include "coursesummarywidget.h"
#include "fitactivitydetailreader.h"
#include "fitactivityreader.h"
#include "raceview.h"
#include "setting_keys.h"
#include "radio.h"
#include "sensor.h"
#include "settings.h"
#include "soundplayer.h"
#include "trackpoint.h"
#include "workout.h"
#include "workoutdialog.h"
#include "stravarelink.h"
#include "countryflags.h"
#include "groupcourseride.h"
#include "groupridersmodel.h"
#include "groupsession.h"
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QWebSocket>
#include <QWebSocketServer>
#include "hostgroupdialog.h"
#include "joingroupdialog.h"
#include <QAction>

namespace {
constexpr double kRiderKg = 72.0;
constexpr int kThreeWattsPerKg = 216;

// Resident and peak resident memory in MB (Linux), or -1 where /proc is missing.
std::pair<double, double> residentMb()
{
    QFile status(QStringLiteral("/proc/self/status"));
    if (!status.open(QIODevice::ReadOnly))
        return {-1.0, -1.0};
    double residentKb = -1.0;
    double peakKb = -1.0;
    for (const QByteArray &line : status.readAll().split('\n')) {
        if (line.startsWith("VmRSS:"))
            residentKb = line.mid(6).trimmed().split(' ').first().toDouble();
        else if (line.startsWith("VmHWM:"))
            peakKb = line.mid(6).trimmed().split(' ').first().toDouble();
    }
    return {residentKb / 1024.0, peakKb / 1024.0};
}

Workout freeRide()
{
    QList<Interval> intervals;
    intervals.append(Interval());
    return Workout("null", Workout::OPEN_RIDE, intervals, "Race: Alpe d'Huez", "MaximumTrainer",
                   "Bot race", "-", Workout::T_OTHERS);
}

// 20 minutes at 80 % of FTP.
Workout workoutNamed(const QString &name)
{
    const Interval steady(QTime(0, 20, 0), QString(), Interval::FLAT, 0.8, 0.8, 10, 50, Interval::NONE, 0, 0, 0, Interval::NONE, 0, 0, 0, false, 0, 0, 0);
    return Workout(QStringLiteral("null"), Workout::USER_MADE, {steady}, name, QString(), QString(), QString(), Workout::T_OTHERS);
}
}

static GroupProtocol::RosterEntry inRoom(const QString &riderId, const QString &name)
{
    GroupProtocol::RosterEntry entry;
    entry.riderId = riderId;
    entry.name = name;
    entry.isReady = true;
    return entry;
}

static GroupProtocol::RiderTelemetry numbers(const QString &riderId, int watts, double distanceM)
{
    GroupProtocol::RiderTelemetry telemetry;
    telemetry.riderId = riderId;
    telemetry.powerWatts = telemetry.targetPowerWatts = watts;
    telemetry.wattsPerKg = watts / kRiderKg;
    telemetry.distanceM = distanceM;
    return telemetry;
}

// People in today's ride, each in their own app, hearing each other once a second.
struct SharedRide {
    struct App {
        RaceSimulation race;
        RaceView view;
        GroupSession session;
        GroupCourseRide *group;
        double watts;
        App(const RaceCourse &road, bool freeRide, double power, double riderKg)
            : race(road, QStringLiteral("You"), riderKg, RaceSimulation::kBotBikeMassKg, 0.30), view(&race),
              session(QUrl(QStringLiteral("ws://127.0.0.1:1"))), watts(power)
        {
            race.setNeverEnds();
            session.joinDailyRoom(false, QStringLiteral("Me"));
            session.leave();   // no relay here: what is said goes straight to the others
            group = new GroupCourseRide(&session, &race, &view, !freeRide);
        }
    };
    RaceCourse course;
    std::vector<std::unique_ptr<App>> apps;
    QList<GroupProtocol::RosterEntry> roster;
    QHash<int, double> startedAt;   // who is riding
    double clockSec = 0.0;

    explicit SharedRide(const QString &courseId) : course(RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId))->endless(250000.0)) {}
    void add(const QString &name, bool freeRide, double watts, double riderKg = kRiderKg)
    {
        apps.push_back(std::make_unique<App>(course, freeRide, watts, riderKg));
        roster.append(inRoom(QStringLiteral("r%1").arg(roster.size()), name));
    }
    App &at(int who) { return *apps.at(static_cast<std::size_t>(who)); }
    void tellRoster()
    {
        QList<GroupProtocol::RosterEntry> here;
        for (int who = 0; who < roster.size(); ++who)
            if (!gone.contains(who))
                here.append(roster.at(who));
        for (int who = 0; who < roster.size(); ++who)
            at(who).group->setRoster(here, roster.at(who).riderId);
    }
    void enter(int who)
    {
        at(who).group->startAmongOthers();
        at(who).group->setRideStarted();
        startedAt.insert(who, clockSec);
    }
    void leave(int who)
    {
        gone.insert(who);
        startedAt.remove(who);
        tellRoster();
    }
    void ride(double seconds)
    {
        constexpr double kStepSec = 0.1;
        constexpr int kStepsASecond = 10;
        for (int step = 0; step < qRound(seconds / kStepSec); ++step, clockSec += kStepSec) {
            for (auto who = startedAt.cbegin(); who != startedAt.cend(); ++who) {
                at(who.key()).race.setYourPower(at(who.key()).watts);
                at(who.key()).race.step(kStepSec);
            }
            if (step % kStepsASecond != 0)
                continue;
            for (auto who = startedAt.cbegin(); who != startedAt.cend(); ++who) {
                App &from = at(who.key());
                GroupProtocol::RiderTelemetry told = numbers(roster.at(who.key()).riderId, qRound(from.watts), from.race.you().distanceM);
                told.speedMps = from.race.you().speedMps;
                told.lateralM = from.race.you().lateralM;
                told.freeRide = from.group->isFreeRide();
                told.averageWattsPerKg = from.group->averageToSend();
                told.setsPace = from.group->setsPace();
                told.groupOrder = from.group->orderToSend();
                told.accelMps2 = from.race.you().accelMps2;
                told.elapsedWorkoutSeconds = clockSec - who.value();
                told.wattsPerKg = from.watts / from.race.you().riderKg;
                if (told.freeRide)
                    told.targetPowerWatts.reset();
                from.group->setOwnTelemetry(told);
                for (int to = 0; to < roster.size(); ++to)
                    if (to != who.key())
                        at(to).group->setTelemetry(told);
            }
        }
    }
    // How far rider \a other is ahead on \a who's screen.
    double seen(int who, int other)
    {
        const RaceSimulation &race = at(who).race;
        return race.riders().at(other < who ? other + 1 : other).distanceM - race.you().distanceM;
    }
    QStringList listed(int who)
    {
        at(who).group->refresh();
        QStringList names;
        for (const auto &row : at(who).view.groupCard().rows)
            names.append(row.name);
        return names;
    }
    double differ(int one, int other) { return std::abs(SharedRoad::onLap(seen(one, other) + seen(other, one), course.lapDistanceM())); }
    QSet<int> gone;
};

class TstWorkoutDialogRace : public QObject
{
    Q_OBJECT

private:
    Account *m_account = nullptr;

    void ride(WorkoutDialog *dialog, int watts, int milliseconds)
    {
        QElapsedTimer clock;
        clock.start();
        while (clock.elapsed() < milliseconds) {
            dialog->PowerDataReceived(1, watts);
            QTest::qWait(100);
        }
    }

private slots:
    // Switch Account closes the main window and opens a new one: its pages
    // must not reach the old window's achievement manager (it crashed there).
    void achievementManagerIsForgottenWithItsWindow()
    {
        ManagerAchievement *const suiteManager = ManagerAchievement::current();
        const auto restore = qScopeGuard([suiteManager]() { ManagerAchievement::publish(suiteManager); });
        auto *window = new QObject;
        auto *manager = new ManagerAchievement(window);
        ManagerAchievement::publish(manager);
        QCOMPARE(ManagerAchievement::current(), manager);
        delete window;
        QCOMPARE(ManagerAchievement::current(), nullptr);

        ManagerAchievement next;
        ManagerAchievement::publish(&next);
        auto *stale = new ManagerAchievement;
        delete stale;   // never published: the current one stays
        QCOMPARE(ManagerAchievement::current(), &next);
    }

    void workoutOnCourse_descriptionNamesTheCourse();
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

    // Friends of a room come and go on the road and on the card; the ride never minds.
    void groupOnCourse_ridersComePauseAndLeave()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        auto *group = new GroupCourseRide(nullptr, &race, &view, true);
        const auto you = inRoom(QStringLiteral("r1"), QStringLiteral("Me"));
        const auto friendly = inRoom(QStringLiteral("r2"), QStringLiteral("Julie"));
        group->setRoster({you, friendly}, you.riderId);
        QCOMPARE(view.groupCard().rows.size(), 2);
        QCOMPARE(race.riders().size(), 2);

        group->setRideStarted();
        QVERIFY(!race.riders().at(1).away);   // before their first numbers
        group->setTelemetry(numbers(friendly.riderId, 210, 40.0));
        group->refresh();
        QCOMPARE(view.groupCard().rows.at(1).name, QStringLiteral("Julie"));
        QCOMPARE(view.groupCard().rows.at(1).numbers, QStringLiteral("2.9 W/kg"));
        QVERIFY(view.groupCard().rows.at(1).gap.isEmpty());   // together: no gap to show
        QVERIFY(!race.riders().at(1).away);

        GroupProtocol::RiderTelemetry paused = numbers(friendly.riderId, 0, 40.0);
        paused.status = GroupProtocol::RiderStatus::Paused;
        group->setTelemetry(paused);
        group->refresh();
        QVERIFY(race.riders().at(1).away);
        group->setTelemetry(numbers(friendly.riderId, 210, 60.0));
        group->refresh();
        QVERIFY(!race.riders().at(1).away);

        group->setRoster({you}, you.riderId);
        group->refresh();
        QCOMPARE(view.groupCard().rows.size(), 1);
        QVERIFY(race.riders().at(1).away);
        view.resize(1280, 720);
        view.grab();   // nobody else left: nothing to trip over
    }

    void countryFlags_yoursIsYourTimeZonesUntilYouPick()
    {
#ifdef Q_OS_LINUX   // where the time zone can be set for one program
        const QByteArray zone = qgetenv("TZ");
        const auto back = qScopeGuard([zone]() {
            zone.isNull() ? qunsetenv("TZ") : qputenv("TZ", zone);
            AppSettings::write(SettingKeys::Courses::Flag, QString());
        });
        qputenv("TZ", "America/Toronto");
        AppSettings::write(SettingKeys::Courses::Flag, QString());
        QCOMPARE(CountryFlags::yours(), QStringLiteral("ca"));
        {
            RiderSettings settings;
            const auto *list = settings.findChild<QComboBox *>(QStringLiteral("riderFlag"));
            QVERIFY(list && list->count() > 200);
            QCOMPARE(list->currentText(), QStringLiteral("Canada"));
        }
        AppSettings::write(SettingKeys::Courses::Flag, QStringLiteral("fr"));
        QCOMPARE(CountryFlags::yours(), QStringLiteral("fr"));
        AppSettings::write(SettingKeys::Courses::Flag, QString::fromLatin1(CountryFlags::kNone));
        QVERIFY(CountryFlags::yours().isEmpty());
        QCOMPARE(RiderSettings().findChild<QComboBox *>(QStringLiteral("riderFlag"))->currentText(), QStringLiteral("None"));
#endif
        QVERIFY(CountryFlags::known(QStringLiteral("za")) && CountryFlags::known(QStringLiteral("ad")));
        for (const char *none : {"", "xx", "c", "CA", "..", "can"})
            QVERIFY2(!CountryFlags::known(QLatin1String(none)), none);
    }

    // One key: an arm up, nothing written, and the next one a while away.
    void emotes_showOnTheRoadAndAreRare()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        auto *group = new GroupCourseRide(nullptr, &race, &view, true);
        auto you = inRoom(QStringLiteral("r1"), QStringLiteral("Max B."));
        auto friendly = inRoom(QStringLiteral("r2"), QStringLiteral("Julie"));
        you.flag = QStringLiteral("ca");
        group->setRoster({you, friendly}, you.riderId);
        QCOMPARE(view.groupCard().rows.at(0).name, QStringLiteral("Max B."));
        QVERIFY(view.groupCard().rows.at(0).isYou);
        QCOMPARE(view.groupCard().rows.at(0).flag, QStringLiteral("ca"));
        QVERIFY(view.groupCard().rows.at(1).flag.isEmpty());

        const qsizetype messages = view.groupMessages().size();
        group->showEmote({friendly.riderId, friendly.name, GroupProtocol::Emote::Bye});
        QCOMPARE(view.lastGesture(1), RacePose::Gesture::Wave);
        QCOMPARE(view.groupMessages().size(), messages);

        QCOMPARE(group->emoteWaitMs(), 0);
        group->sendEmote(GroupProtocol::Emote::Cheer);
        QVERIFY(group->emoteWaitMs() > GroupProtocol::kMinEmoteIntervalMs - 2000);
        view.resize(1280, 720);
        view.grab();
    }

    // Today's ride: everyone started when they liked, so each row says how long they have been riding.
    void todaysRide_saysHowLongEachHasRidden()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:1")));
        session.joinDailyRoom(false, QStringLiteral("Me"));
        auto *group = new GroupCourseRide(&session, &race, &view, true);
        const auto you = inRoom(QStringLiteral("r1"), QStringLiteral("Me"));
        const auto friendly = inRoom(QStringLiteral("r2"), QStringLiteral("Julie"));
        group->setRoster({you, friendly}, you.riderId);
        group->setRideStarted();
        GroupProtocol::RiderTelemetry yours = numbers(you.riderId, 200, 40.0);
        yours.elapsedWorkoutSeconds = 40.0;
        GroupProtocol::RiderTelemetry theirs = numbers(friendly.riderId, 210, 40.0);
        theirs.elapsedWorkoutSeconds = 24 * 60.0 + 50.0;
        group->setOwnTelemetry(yours);
        group->setTelemetry(theirs);
        group->refresh();
        QVERIFY(view.groupCard().rows.at(0).gap.isEmpty());   // not a minute yet
        QCOMPARE(view.groupCard().rows.at(1).gap, QStringLiteral("24 min"));
        QCOMPARE(view.groupCard().rows.at(1).numbers, QStringLiteral("2.9 W/kg"));
    }

    // Two on workouts and two free riders: every screen has the same gaps, also once the one who moved
    // the workout group has left, and the long way round counts as a lap.
    void todaysRide_freeRidersSeeTheSameGapsAsTheGroup()
    {
        SharedRide all(QStringLiteral("longchamp"));
        all.add(QStringLiteral("Ana"), false, 200.0);
        all.add(QStringLiteral("Ben"), false, 150.0);
        all.add(QStringLiteral("Cleo"), true, 230.0);
        all.add(QStringLiteral("Dan"), true, 190.0);
        all.tellRoster();
        constexpr int kAna = 0, kBen = 1, kCleo = 2, kDan = 3;
        constexpr double kSameM = 14.0;   // one second of riding, and the rows of the group
        all.enter(kAna);
        all.enter(kBen);
        all.ride(60.0);
        QVERIFY(std::abs(all.seen(kAna, kBen)) < 6.0 && std::abs(all.seen(kBen, kAna)) < 6.0);
        all.enter(kCleo);
        QCOMPARE(all.at(kCleo).race.joinedAtM(), 0.0);   // the group is not a kilometre up the road: from the line
        all.ride(60.0);
        QVERIFY(all.seen(kCleo, kAna) > 100.0);
        QVERIFY(all.differ(kAna, kCleo) < kSameM && all.differ(kBen, kCleo) < kSameM);
        QCOMPARE(all.listed(kCleo), QStringList({"Ana", "Ben", "Cleo", "Dan"}));
        for (const int who : {kAna, kBen})
            QCOMPARE(all.listed(who), QStringList({"Ana", "Ben", "Cleo", "Dan"}));
        QVERIFY(all.at(kAna).view.groupCard().rows.at(2).gap.startsWith(QChar(0x2212)));
        QVERIFY(all.at(kCleo).view.groupCard().rows.at(0).gap.startsWith(QLatin1Char('+')));
        QCOMPARE(all.at(kCleo).view.groupCard().rows.at(2).numbers, QStringLiteral("3.2 W/kg"));

        // The group is beyond a kilometre up the road: the next free rider sets off behind the nearest.
        all.ride(240.0);
        all.enter(kDan);
        QVERIFY(all.at(kDan).race.joinedLate());
        all.ride(3.0);
        double nearestM = 1e9;
        for (const int other : {kAna, kCleo})
            if (all.seen(kDan, other) > 0.0)
                nearestM = std::min(nearestM, all.seen(kDan, other));
        QVERIFY2(std::abs(nearestM - SharedRoad::kChaseM) < 60.0, qPrintable(QString::number(nearestM)));
        QVERIFY(all.differ(kCleo, kDan) < kSameM);

        // Ana moved the group and leaves: Ben takes it on from there.
        const double beforeM = all.seen(kCleo, kBen);
        all.leave(kAna);
        all.ride(3.0);
        QVERIFY2(std::abs(all.seen(kCleo, kBen) - beforeM) < 15.0, qPrintable(QStringLiteral("%1 then %2").arg(beforeM).arg(all.seen(kCleo, kBen))));
        QVERIFY(all.at(kBen).group->setsPace());

        // Cleo is the stronger: catches the group and rides on, first in the list from there.
        bool past = false;
        for (int look = 0; look < 500 && !past; ++look) {
            all.ride(3.0);
            past = all.seen(kCleo, kBen) < -12.0 && all.seen(kCleo, kBen) > -100.0;
            QVERIFY2(all.differ(kCleo, kBen) < kSameM, qPrintable(QStringLiteral("%1 %2").arg(all.seen(kCleo, kBen)).arg(all.seen(kBen, kCleo))));
            QVERIFY(std::abs(all.seen(kCleo, kBen)) <= all.course.lapDistanceM() / 2.0 + 20.0);
        }
        QVERIFY(past);
        QVERIFY(all.listed(kCleo).indexOf(QStringLiteral("Cleo")) < all.listed(kCleo).indexOf(QStringLiteral("Ben")));
        QVERIFY(all.listed(kBen).indexOf(QStringLiteral("Cleo")) < all.listed(kBen).indexOf(QStringLiteral("Ben")));
    }

    // Kept together is one place on the road for everyone: the strongest's own ride, with them at the front.
    void keptTogether_followsTheStrongest()
    {
        SharedRide all(QStringLiteral("longchamp"));
        all.add(QStringLiteral("Ana"), false, 200.0);
        all.add(QStringLiteral("Ben"), false, 150.0);
        all.add(QStringLiteral("Eve"), false, 120.0);
        all.tellRoster();
        constexpr int kAna = 0, kBen = 1, kEve = 2;
        const auto setsPace = [&]() {
            QList<int> who;
            for (const int rider : {kAna, kBen, kEve})
                if (all.at(rider).group->setsPace())
                    who.append(rider);
            return who;
        };
        const auto sameOnEveryScreen = [&](const QStringList &order) {
            return all.listed(kAna) == order && all.listed(kBen) == order && all.listed(kEve) == order;
        };
        all.enter(kAna);
        all.enter(kBen);
        all.ride(600.0);
        QCOMPARE(setsPace(), QList<int>({kAna}));
        RaceSimulation alone(all.course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        alone.setYourPower(200.0);
        for (int tick = 0; tick < 6000; ++tick)
            alone.step(0.1);
        constexpr double kFirstSecondsM = 40.0;   // whoever started first set the pace until then
        const double aloneM = alone.you().distanceM - all.at(kAna).race.you().distanceM;
        QVERIFY2(aloneM >= 0.0 && aloneM < kFirstSecondsM, qPrintable(QString::number(aloneM)));
        QVERIFY(std::abs(alone.you().distanceM - all.at(kBen).race.you().distanceM) < kFirstSecondsM + 5.0);

        // Later: with the group at once, and what you did not ride is not yours.
        all.enter(kEve);
        all.ride(1.0);
        QVERIFY2(std::abs(all.seen(kEve, kAna)) < 20.0, qPrintable(QString::number(all.seen(kEve, kAna))));
        all.ride(9.0);
        const double eveM = all.at(kEve).race.you().distanceM;
        QVERIFY(std::abs(eveM - all.at(kAna).race.you().distanceM) < 20.0);
        QVERIFY(eveM - all.at(kEve).race.joinedAtM() < 200.0);
        QVERIFY(sameOnEveryScreen({"Ana", "Ben", "Eve"}));
        QVERIFY2(all.seen(kEve, kAna) > all.seen(kEve, kBen) && all.seen(kEve, kBen) > 0.0,   // Ben beside her
                 qPrintable(QStringLiteral("%1 %2").arg(all.seen(kEve, kAna)).arg(all.seen(kEve, kBen))));
        QVERIFY(all.seen(kAna, kBen) < -1.0);

        // Eve's interval starts: soon at the front on every screen, and the group goes at her pace.
        all.at(kEve).watts = 300.0;
        const double slowMps = all.at(kAna).race.you().speedMps;
        all.ride(40.0);
        QCOMPARE(setsPace(), QList<int>({kEve}));
        QVERIFY(sameOnEveryScreen({"Eve", "Ana", "Ben"}));
        QVERIFY(all.seen(kAna, kEve) > 1.0 && all.seen(kEve, kAna) < -1.0);
        QVERIFY(all.at(kAna).race.you().speedMps > slowMps + 1.0);
        // A little more for a moment changes nothing.
        all.at(kAna).watts = 310.0;
        all.ride(20.0);
        QCOMPARE(setsPace(), QList<int>({kEve}));

        // Everyone eases off but Ben: never two at once for long.
        all.at(kAna).watts = all.at(kEve).watts = 100.0;
        int disagreeSec = 0;
        for (int second = 0; second < 60; ++second) {
            all.ride(1.0);
            disagreeSec += setsPace().size() == 1 ? 0 : 1;
        }
        QVERIFY2(disagreeSec <= 2, qPrintable(QString::number(disagreeSec)));
        QCOMPARE(setsPace(), QList<int>({kBen}));
        QVERIFY(sameOnEveryScreen({"Ben", "Ana", "Eve"}) || sameOnEveryScreen({"Ben", "Eve", "Ana"}));
    }

    // Someone who starts is in their place at once, not riding past everyone at 150 km/h to get there.
    void todaysRide_aNewRiderDoesNotRacePastTheOthers()
    {
        SharedRide all(QStringLiteral("longchamp"));
        all.add(QStringLiteral("Ana"), false, 200.0);
        all.add(QStringLiteral("Cleo"), true, 230.0);
        all.add(QStringLiteral("Eve"), false, 250.0);
        all.tellRoster();
        constexpr int kAna = 0, kCleo = 1, kEve = 2;
        all.enter(kAna);
        all.ride(25.0);
        all.enter(kCleo);
        all.ride(8.0);
        all.enter(kEve);
        double before = 0.0;
        for (int tenth = 0; tenth < 80; ++tenth) {
            all.ride(0.1);
            const RaceSimulation::Rider &eve = all.at(kCleo).race.riders().at(2);
            if (eve.away)
                continue;
            QVERIFY(std::abs(eve.distanceM - all.at(kCleo).race.riders().at(1).distanceM) < 10.0);   // from the first moment
            if (before > 0.0)
                QVERIFY2(eve.distanceM - before < 2.0, qPrintable(QStringLiteral("%1 m in 0.1 s, %2 s after the start, at %3 m, Ana at %4 m, %5 m/s").arg(eve.distanceM - before).arg(tenth / 10.0).arg(before).arg(all.at(kAna).race.you().distanceM).arg(eve.speedMps)));
            before = eve.distanceM;
        }
        QVERIFY(before > all.at(kCleo).race.you().distanceM + 50.0);   // with the group, up the road
        all.at(kCleo).group->refresh();
        const auto &rows = all.at(kCleo).view.groupCard().rows;
        QCOMPARE(std::ranges::count_if(rows, &RaceView::GroupCard::Row::onWorkout), 2);   // not Cleo
    }

    // Starting just after the others, or going on after a pause: in the group, not behind it with a picture of it.
    void keptTogether_youAreWhereYouSeeYourself()
    {
        SharedRide all(QStringLiteral("longchamp"));
        for (const char *name : {"Ana", "Ben"})
            all.add(QString::fromLatin1(name), false, 200.0);
        all.tellRoster();
        constexpr int kAna = 0, kBen = 1;
        const auto apartM = [&]() { return std::abs(all.at(kAna).race.you().distanceM - all.at(kBen).race.you().distanceM); };
        all.enter(kAna);
        all.ride(15.0);
        all.enter(kBen);
        all.ride(3.0);
        QVERIFY2(apartM() < 10.0, qPrintable(QString::number(apartM())));
        for (const double pauseSec : {8.0, 120.0}) {
            const double since = all.startedAt.take(kBen);
            all.ride(pauseSec);
            all.startedAt.insert(kBen, since);
            all.ride(12.0);
            QVERIFY2(apartM() < 10.0, qPrintable(QStringLiteral("%1 m after %2 s").arg(apartM()).arg(pauseSec)));
        }
    }

    // By W/kg: the small one ahead of the big one with more watts.
    void keptTogether_placesAreByWattsPerKilo()
    {
        SharedRide all(QStringLiteral("longchamp"));
        all.add(QStringLiteral("Big"), false, 250.0, 95.0);
        all.add(QStringLiteral("Small"), false, 190.0, 50.0);
        all.tellRoster();
        for (const int who : {0, 1})
            all.enter(who);
        all.ride(60.0);
        for (const int who : {0, 1})
            QCOMPARE(all.listed(who), QStringList({"Small", "Big"}));
        QVERIFY(all.at(1).group->setsPace() && !all.at(0).group->setsPace());
        QVERIFY(all.seen(0, 1) > 1.0);
        QCOMPARE(all.at(0).view.groupCard().pace, QStringLiteral("Kept together \u00b7 following Small, 3.8 W/kg"));
        QCOMPARE(all.at(1).view.groupCard().pace, QStringLiteral("Kept together \u00b7 you set the pace"));
    }

    // Your workout is over: a free rider from where the group is, still there for the others.
    void keptTogether_yourWorkoutEndsAndYouRideOn()
    {
        SharedRide all(QStringLiteral("longchamp"));
        all.add(QStringLiteral("Ana"), false, 180.0);
        all.add(QStringLiteral("Ben"), false, 210.0);
        all.tellRoster();
        constexpr int kAna = 0, kBen = 1;
        all.enter(kAna);
        all.enter(kBen);
        all.ride(300.0);
        const double atM = all.at(kBen).race.you().distanceM;
        all.at(kBen).group->workoutDone();
        QVERIFY(all.at(kBen).group->isFreeRide() && !all.at(kBen).race.keepsTogether());
        QCOMPARE(all.at(kBen).race.you().distanceM, atM);
        all.ride(5.0);
        QVERIFY(all.at(kAna).group->setsPace());
        QVERIFY(std::abs(all.seen(kAna, kBen)) < 15.0);
        // Harder: away from the group, on both screens.
        all.at(kBen).watts = 280.0;
        all.ride(120.0);
        QVERIFY(all.seen(kAna, kBen) > 100.0);
        QVERIFY(all.differ(kAna, kBen) < 14.0);
        QCOMPARE(all.listed(kAna), QStringList({"Ben", "Ana"}));
        QCOMPARE(all.listed(kBen), QStringList({"Ben", "Ana"}));
        // And back to it, by easing off.
        all.at(kBen).watts = 90.0;
        bool back = false;
        for (int second = 0; second < 600 && !back; ++second) {
            all.ride(1.0);
            back = std::abs(all.seen(kBen, kAna)) < 5.0;
        }
        QVERIFY(back);
    }

    // A one-way road, up and back more than once: workouts, free riders, one who joins each on the way.
    void todaysRide_oneWayRoadUpAndBack()
    {
        SharedRide all(QStringLiteral("alpe-dhuez"));
        const double lapM = all.course.lapDistanceM();
        all.add(QStringLiteral("Ana"), false, 250.0);
        all.add(QStringLiteral("Ben"), false, 180.0);
        all.add(QStringLiteral("Cleo"), true, 380.0);
        all.add(QStringLiteral("Dan"), true, 160.0);
        all.add(QStringLiteral("Eve"), false, 200.0);
        all.add(QStringLiteral("Fay"), true, 300.0);
        all.tellRoster();
        constexpr int kAna = 0, kBen = 1, kCleo = 2, kDan = 3, kEve = 4, kFay = 5;
        all.enter(kAna);
        all.enter(kBen);
        all.enter(kDan);
        double worstM = 0.0;
        int passes = 0;
        int meetings = 0;
        QHash<std::pair<int, int>, double> gapWas;
        QHash<std::pair<int, int>, double> crossWas;
        QList<double> eveAt;
        constexpr int kSeconds = 3 * 3600;
        for (int second = 0; second < kSeconds; second += 2) {
            if (second == 600)
                all.enter(kCleo);
            if (second == 2400)
                all.enter(kEve);
            if (second == 4000)
                all.enter(kFay);
            all.ride(2.0);
            const QList<int> riding = all.startedAt.keys();
            for (const int one : riding)
                for (const int other : riding) {
                    if (one >= other)
                        continue;
                    if (all.clockSec - std::max(all.startedAt.value(one), all.startedAt.value(other)) > 10.0)
                        worstM = std::max(worstM, all.differ(one, other));
                    const double oneM = all.at(one).race.you().distanceM;
                    const double otherM = all.at(other).race.you().distanceM;
                    const double gapM = SharedRoad::onLap(otherM - oneM, lapM);
                    const double was = gapWas.value({one, other}, gapM);
                    passes += was * gapM < 0.0 && std::abs(gapM) < 100.0 && std::abs(was) < 100.0 && (one >= kCleo || other >= kCleo) ? 1 : 0;
                    gapWas.insert({one, other}, gapM);
                    // The same spot, one going up and the other down.
                    const double crossM = SharedRoad::onLap(oneM + otherM, lapM);
                    const double crossed = crossWas.value({one, other}, crossM);
                    meetings += crossed * crossM < 0.0 && std::abs(crossM) < 100.0 && std::abs(crossed) < 100.0 && std::abs(gapM) > 500.0 ? 1 : 0;
                    crossWas.insert({one, other}, crossM);
                }
        }
        const double groupM = all.at(kAna).race.you().distanceM;
        qInfo("Group at %.1f km, Cleo %.1f, Dan %.1f, Fay %.1f of a %.1f km lap: screens at most %.1f m apart, %d passes, %d meetings", groupM / 1000.0,
              all.at(kCleo).race.you().distanceM / 1000.0, all.at(kDan).race.you().distanceM / 1000.0, all.at(kFay).race.you().distanceM / 1000.0,
              lapM / 1000.0, worstM, passes, meetings);
        QVERIFY(groupM > 1.1 * lapM && all.at(kCleo).race.you().distanceM > 1.5 * lapM);
        for (const int other : {kBen, kEve})
            QVERIFY(std::abs(SharedRoad::onLap(groupM - all.at(other).race.you().distanceM, lapM)) < 20.0);
        QVERIFY(all.at(kEve).race.joinedAtM() > 1000.0);
        QVERIFY2(worstM < 25.0, qPrintable(QString::number(worstM)));   // one second down the mountain
        QVERIFY(passes > 0 && meetings > 0);
    }

    // The "In the draft" line goes the moment you are past, not a second later.
    void draftLine_goesAsYouPass()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        const int other = race.addRemoteRider(QStringLiteral("Other"), 75.0);
        RaceView view(&race);
        view.resize(800, 500);
        auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
        const auto showWithThemAhead = [&](double gapM) {
            riders[0].distanceM = 500.0;
            riders[other].distanceM = 500.0 + gapM;
            riders[0].lateralM = riders[other].lateralM = 0.0;
            riders[0].speedMps = riders[other].speedMps = 11.0;
            race.step(0.001);
            view.grab();
        };
        for (int frame = 0; frame < 25; ++frame)
            showWithThemAhead(2.0);
        QVERIFY(view.shownDraftSaving() > 0.2);
        showWithThemAhead(-0.2);
        QCOMPARE(view.shownDraftSaving(), 0.0);
    }

    // With friends the workout runs on for everyone; once they have left, pausing is back.
    void groupOnCourse_noPauseWhileOthersRide()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        QWebSocketServer relay(QStringLiteral("relay"), QWebSocketServer::NonSecureMode);
        QVERIFY(relay.listen(QHostAddress::LocalHost));
        QWebSocket *toApp = nullptr;
        const auto say = [&toApp](const QJsonObject &message) {
            toApp->sendTextMessage(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        const auto roster = [&say](const QStringList &ids) {
            QJsonArray riders;
            for (const QString &id : ids)
                riders.append(QJsonObject{{"id", id}, {"name", id}, {"host", id == ids.first()}, {"ready", true}});
            say({{"type", "roster"}, {"hostId", ids.first()}, {"riders", riders}});
        };
        connect(&relay, &QWebSocketServer::newConnection, this, [&]() {
            toApp = relay.nextPendingConnection();
            const auto now = static_cast<double>(QDateTime::currentMSecsSinceEpoch());
            say({{"type", "welcome"}, {"code", "7KQ2"}, {"you", "r1"}, {"token", "t"}, {"host", true}, {"serverMs", now}, {"startAt", now - 1000}});
            roster({QStringLiteral("r1"), QStringLiteral("r2")});
        });
        GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(relay.serverPort())));
        session.hostRoom(QStringLiteral("Me"));
        QTRY_COMPARE(session.roster().size(), 2);

        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        Interval steady;
        steady.setTime(QTime(0, 20, 0));
        steady.setPowerStepType(Interval::FLAT);
        steady.setTargetFTP_start(0.75);
        steady.setTargetFTP_end(0.75);
        steady.setRightPowerTarget(-1.0);
        const std::unique_ptr<WorkoutDialog> ridden(new WorkoutDialog(Workout("steady.workout", Workout::USER_MADE, {steady, steady}, "Steady", "MaximumTrainer", "", "Base",
                                                                      Workout::T_ENDURANCE), QList<Radio>(), nullptr));
        WorkoutDialog *const dialog = ridden.get();
        dialog->setWorkoutCourse(*course, RaceBot::FieldSettings{0, 2.0, 3.0});
        dialog->setGroupSession(&session, true);
        dialog->show();
        auto *view = dialog->findChild<RaceView *>();
        QVERIFY(view);
        const auto rodeOn = [&]() {
            const double beforeM = view->race()->you().distanceM;
            ride(dialog, kThreeWattsPerKg, 1500);
            return view->race()->you().distanceM > beforeM + 0.2;
        };
        QVERIFY(rodeOn());
        QTest::keyClick(dialog, Qt::Key_Space);
        QCOMPARE(view->groupMessages().size(), 1);   // told why
        QTest::keyClick(dialog, Qt::Key_Right);
        QCOMPARE(view->groupMessages().size(), 2);
        dialog->start_or_pause_workout();            // what a lost sensor or stopped pedals call
        QVERIFY(rodeOn());
        // Nor faster than the others, even where the test keys work.
        qputenv("MT_FAST_FORWARD", "1");
        const auto unset = qScopeGuard([]() { qunsetenv("MT_FAST_FORWARD"); });
        dialog->showSimulatedDataNotice();
        for (int press = 0; press < 6; ++press)
            QTest::keyClick(dialog, Qt::Key_BracketRight);
        const double beforeM = view->race()->you().distanceM;
        ride(dialog, kThreeWattsPerKg, 1500);
        const double riddenM = view->race()->you().distanceM - beforeM;
        QVERIFY2(riddenM < 30.0, qPrintable(QString::number(riddenM)));

        roster({QStringLiteral("r1")});
        QTRY_COMPARE(session.roster().size(), 1);
        QTest::keyClick(dialog, Qt::Key_Space);
        QTest::qWait(300);
        QVERIFY(!rodeOn());
    }

    // At your own pace the card says how far up the road each one is.
    void groupOnCourse_ownPaceShowsTheGap()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        auto *group = new GroupCourseRide(nullptr, &race, &view, false);
        group->setRoster({inRoom(QStringLiteral("r1"), QStringLiteral("Me")), inRoom(QStringLiteral("r2"), QStringLiteral("Julie"))},
                         QStringLiteral("r1"));
        group->setRideStarted();
        group->setTelemetry(numbers(QStringLiteral("r2"), 210, race.you().distanceM + 400.0));
        group->refresh();
        QCOMPARE(view.groupCard().rows.at(0).name, QStringLiteral("Julie"));   // in front, so first
        QVERIFY2(view.groupCard().rows.at(0).gap.startsWith(QLatin1Char('+')), qPrintable(view.groupCard().rows.at(0).gap));
        QVERIFY(view.groupCard().rows.at(1).gap.isEmpty());
    }

    // Joining late: the last wheel of the biggest bunch; nobody out there, and you start from the line.
    void joiningLate_goesToTheBiggestBunch()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        auto *group = new GroupCourseRide(nullptr, &race, &view, false);
        QList<GroupProtocol::RosterEntry> room{inRoom(QStringLiteral("me"), QStringLiteral("Me"))};
        for (const QString &id : {QStringLiteral("alone"), QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("done")})
            room.append(inRoom(id, id));
        group->setRoster(room, QStringLiteral("me"));
        const double onTheLineM = race.you().distanceM;
        GroupProtocol::RiderTelemetry done = numbers(QStringLiteral("done"), 100, race.finishLineM() + 50.0);
        done.status = GroupProtocol::RiderStatus::Done;
        group->setTelemetry(done);
        QVERIFY(!group->joinFriends());
        QCOMPARE(race.you().distanceM, onTheLineM);
        QVERIFY(!race.joinedLate());

        const auto at = [group](const char *id, double distanceM) {
            GroupProtocol::RiderTelemetry telemetry = numbers(QLatin1String(id), 250, distanceM);
            telemetry.speedMps = 4.0;
            telemetry.lateralM = 0.5;
            group->setTelemetry(telemetry);
        };
        at("alone", 5000.0);
        at("a", 2010.0);
        at("b", 2000.0);
        at("c", 2004.0);
        QVERIFY(group->joinFriends());
        QVERIFY2(std::abs(race.you().distanceM - 1997.5) < 0.5, qPrintable(QString::number(race.you().distanceM)));
        QCOMPARE(race.you().speedMps, 4.0);
        group->setRideStarted();
        QCOMPARE(view.groupCard().rows.at(1).gap, QStringLiteral("+3.0 km"));
    }

    // A friend over the line rides on, back down towards you, with their time on the card; gone once they leave.
    void freeRide_aFinisherComesBackDownTheRoad()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course && !course->isLoop());
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        auto *group = new GroupCourseRide(nullptr, &race, &view, false);
        const auto you = inRoom(QStringLiteral("r1"), QStringLiteral("Me"));
        const auto friendly = inRoom(QStringLiteral("r2"), QStringLiteral("Julie"));
        group->setRoster({you, friendly}, you.riderId);
        group->setRideStarted();
        const double lineM = race.finishLineM();
        GroupProtocol::RiderTelemetry done = numbers(friendly.riderId, 150, lineM + 500.0);
        done.status = GroupProtocol::RiderStatus::Done;
        done.elapsedWorkoutSeconds = 3125.0;
        group->setTelemetry(done);
        group->refresh();
        QVERIFY(!race.riders().at(1).away);
        QCOMPARE(race.resultSec(1), std::optional<double>(3125.0));
        QCOMPARE(view.groupCard().rows.at(0).gap, RaceView::clockText(3125.0));
        for (int tick = 0; tick < 40; ++tick)
            race.step(0.25);
        const RaceCourse::RoadPlace place = race.course().placeOnRoad(race.riders().at(1).distanceM);
        QVERIFY(place.downward);
        QVERIFY2(place.alongM < lineM - 500.0, qPrintable(QString::number(lineM - place.alongM)));
        QCOMPARE(race.fieldSize(), 2);
        group->setRoster({you}, you.riderId);
        QVERIFY(race.riders().at(1).away);
        QCOMPARE(race.fieldSize(), 2);   // finished, then left: still in the results
    }

    // Crossing together: the place follows the times each one reports, not who seemed ahead here.
    void freeRide_theReportedTimesDecideThePlace()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(course->withLaps(1), QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        const int friendly = race.addRemoteRider(QStringLiteral("Julie"), kRiderKg);
        race.setYourPower(300.0);
        while (!race.youFinished()) {
            race.setRemoteRider(friendly, 300.0, race.you().distanceM - 5.0);
            race.step(0.25);
        }
        QCOMPARE(race.yourPosition(), 1);
        race.setRemoteFinish(friendly, *race.resultSec(0) - 0.2);
        QCOMPARE(race.yourPosition(), 2);
        race.setRemoteFinish(friendly, *race.resultSec(0) + 0.2);
        QCOMPARE(race.yourPosition(), 1);
    }

    // Leaving before the line is no finish.
    void freeRide_whoeverStopsOnTheWayIsOffTheRoad()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        auto *group = new GroupCourseRide(nullptr, &race, &view, false);
        group->setRoster({inRoom(QStringLiteral("r1"), QStringLiteral("Me")), inRoom(QStringLiteral("r2"), QStringLiteral("Julie"))},
                         QStringLiteral("r1"));
        group->setRideStarted();
        GroupProtocol::RiderTelemetry stopped = numbers(QStringLiteral("r2"), 0, 4000.0);
        stopped.status = GroupProtocol::RiderStatus::Done;
        group->setTelemetry(stopped);
        group->refresh();
        QVERIFY(race.riders().at(1).away);
        QVERIFY(!race.resultSec(1));
        QCOMPARE(race.fieldSize(), 1);
        QCOMPARE(race.yourPosition(), 1);
    }

    // On laps, a rider a lap up is shown as that, not as kilometres.
    void freeRide_aLapUpIsShownAsALap()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course && course->laps() > 1);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        auto *group = new GroupCourseRide(nullptr, &race, &view, false);
        group->setRoster({inRoom(QStringLiteral("r1"), QStringLiteral("Me")), inRoom(QStringLiteral("r2"), QStringLiteral("Julie"))},
                         QStringLiteral("r1"));
        group->setRideStarted();
        group->setTelemetry(numbers(QStringLiteral("r2"), 210, race.you().distanceM + course->lapDistanceM() + 50.0));
        group->refresh();
        QCOMPARE(view.groupCard().rows.at(0).gap, QStringLiteral("+1 lap"));
    }

    // The message box is only there while you write.
    void groupOnCourse_messageBoxOpensAndCloses()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        view.resize(1280, 720);
        auto *group = new GroupCourseRide(nullptr, &race, &view, true);
        auto *edit = view.findChild<QLineEdit *>(QStringLiteral("groupChatEdit"));
        QVERIFY(edit);
        QVERIFY(edit->isHidden());
        group->openChat();
        QVERIFY(!edit->isHidden());
        QTest::keyClicks(edit, QStringLiteral("hi"));
        QTest::keyClick(edit, Qt::Key_Escape);
        QVERIFY(edit->isHidden());
        group->openChat();
        QTest::keyClick(edit, Qt::Key_Return);
        QVERIFY(edit->isHidden());
        group->showChat({QStringLiteral("r2"), QStringLiteral("Julie"), QStringLiteral("Hold on!")});
        QCOMPARE(view.groupMessages().size(), 1);
    }

    // A message comes in lit up from the right, then settles down.
    void groupOnCourse_wordsOverWhoeverIsAhead()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        view.resize(1280, 720);
        auto *group = new GroupCourseRide(nullptr, &race, &view, true);
        group->setRoster({inRoom(QStringLiteral("r1"), QStringLiteral("Me")), inRoom(QStringLiteral("r2"), QStringLiteral("Julie"))},
                         QStringLiteral("r1"));
        QCOMPARE(race.riders().size(), 2);
        race.setKeepTogether(false);
        qint64 nowMs = 1000;
        const auto show = [&](double aheadM, qint64 laterMs) {
            race.setRemoteRider(1, 200.0, race.you().distanceM + 500.0);   // so far that the next report moves them at once
            race.setRemoteRider(1, 200.0, race.you().distanceM + aheadM);
            nowMs += laterMs;
            view.setMessageClockForPreview(nowMs);
            view.buildGpuScene(view.size());
            view.grab();
            return view.speechRect(1);
        };
        show(8.0, 0);
        group->showChat({QStringLiteral("r2"), QStringLiteral("Julie"), QStringLiteral("Look at that view!")});
        const QRectF ahead = show(8.0, 500);
        QVERIFY(!ahead.isEmpty());
        QVERIFY(QRectF(view.rect()).contains(ahead));
        QVERIFY2(ahead.width() < 280.0 && ahead.height() < 80.0, "it leaves the road in view");

        // Behind you: only on the right.
        QVERIFY(show(-8.0, 100).isEmpty());
        QCOMPARE(view.groupMessages().size(), 1);
        // Back in front while the words are still fresh.
        show(8.0, 500);
        QVERIFY(!show(8.0, 100).isEmpty());
        // Read by now.
        QVERIFY(show(8.0, 8000).isEmpty());

        // Your own words are never over anyone.
        group->showChat({QStringLiteral("r1"), QStringLiteral("Me"), QStringLiteral("Hold on!")});
        QVERIFY(show(8.0, 100).isEmpty());
        QCOMPARE(view.groupMessages().size(), 2);
    }

    void groupOnCourse_longWordsAreCutShort()
    {
        const QFont font;
        const auto brief = SpeechBubble::wrap(QStringLiteral("Hold on!"), font, 190.0);
        QCOMPARE(brief.lines, QStringList{QStringLiteral("Hold on!")});
        const auto cut = SpeechBubble::wrap(QStringLiteral("word ").repeated(24), font, 190.0);
        QCOMPARE(cut.lines.size(), SpeechBubble::kMostLines);
        QVERIFY(cut.lines.last().endsWith(QChar(0x2026)));
        const auto unbroken = SpeechBubble::wrap(QString(120, QLatin1Char('w')), font, 190.0);
        QCOMPARE(unbroken.lines.size(), SpeechBubble::kMostLines);
        QVERIFY(unbroken.lines.last().endsWith(QChar(0x2026)));
        QVERIFY(unbroken.size.width() < 260.0);
        for (const QString &line : unbroken.lines)
            QVERIFY(QFontMetricsF(font).horizontalAdvance(line) <= 191.0);
    }

    void groupOnCourse_aNewMessageStandsOut()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        view.resize(1280, 720);
        auto *group = new GroupCourseRide(nullptr, &race, &view, true);
        group->setRoster({inRoom(QStringLiteral("r1"), QStringLiteral("Me")), inRoom(QStringLiteral("r2"), QStringLiteral("Julie"))},
                         QStringLiteral("r1"));
        const auto litPixels = [&view]() {
            const QImage shown = view.grab().toImage();
            int lit = 0;
            for (int y = 100; y < 420; ++y)
                for (int x = shown.width() * 3 / 4; x < shown.width(); ++x) {
                    const QColor colour = shown.pixelColor(x, y);
                    lit += colour.red() > 180 && colour.green() > 80 && colour.green() < 150 && colour.blue() < 80;
                }
            return lit;
        };
        const int before = litPixels();
        group->showChat({QStringLiteral("r2"), QStringLiteral("Julie"), QStringLiteral("Hold on!")});
        QTest::qWait(700);   // in place, still lit
        const int lit = litPixels();
        QVERIFY2(lit > before + 3000, qPrintable(QStringLiteral("%1 then %2").arg(before).arg(lit)));
        QTest::qWait(2700);
        QVERIFY(litPixels() < before + 500);
        QCOMPARE(view.groupMessages().size(), 1);
    }

    void coursesPage_offersARoomOnTheChosenCourse()
    {
        CoursesPage page;
        QSignalSpy hosting(&page, &CoursesPage::hostRequested);
        QSignalSpy joining(&page, &CoursesPage::joinRequested);
        QSignalSpy solo(&page, &CoursesPage::rideRequested);
        auto *friends = page.findChild<QPushButton *>(QStringLiteral("coursesFriends"));
        auto *start = page.findChild<QPushButton *>(QStringLiteral("coursesStart"));
        auto *join = page.findChild<QPushButton *>(QStringLiteral("coursesJoinRoom"));
        auto *bots = page.findChild<QPushButton *>(QStringLiteral("coursesBots"));
        auto *robot = page.findChild<QPushButton *>(QStringLiteral("coursesRobot"));
        auto *timeTrial = page.findChild<QPushButton *>(QStringLiteral("coursesTimeTrial"));
        QVERIFY(friends && start && join && bots && robot && timeTrial);
        QVERIFY(join->isHidden() && !bots->isHidden() && !timeTrial->isHidden());

        // Only what goes with a group: the robot, and on a free ride only.
        friends->click();
        QVERIFY(!join->isHidden() && bots->isHidden() && timeTrial->isHidden());
        QVERIFY(!robot->isHidden() && robot->isEnabled());
        page.setWorkouts({workoutNamed(QStringLiteral("Steady 20"))}, {});
        page.selectWorkout(0);
        QVERIFY(!robot->isEnabled());

        start->click();
        join->click();
        QCOMPARE(solo.size(), 0);
        QCOMPARE(hosting.size(), 1);
        QCOMPARE(joining.size(), 1);
        QVERIFY(!hosting.at(0).at(0).value<RaceCourse>().id().isEmpty());
    }

    void coursesPage_todaysRideIsOneCourseForEveryone()
    {
        CoursesPage page;
        page.resize(1180, 700);
        page.setWorkouts({workoutNamed(QStringLiteral("Tempo"))}, {55, 75, 90, 105, 120, 150});
        QSignalSpy looked(&page, &CoursesPage::dailyRoomShown);
        QSignalSpy joining(&page, &CoursesPage::dailyRoomRequested);
        QSignalSpy solo(&page, &CoursesPage::rideRequested);
        auto *daily = page.findChild<QPushButton *>(QStringLiteral("coursesDaily"));
        auto *start = page.findChild<QPushButton *>(QStringLiteral("coursesStart"));
        auto *list = page.findChild<QTreeWidget *>();
        QVERIFY(daily && start && list);
        const QTreeWidgetItem *own = list->currentItem();

        // Where the page opens; signed out or out of reach, you are back on your own courses.
        page.show();
        QVERIFY(daily->isChecked());
        QCOMPARE(looked.size(), 1);
        page.setDailyRoom({}, QStringLiteral("Out of reach"));
        QVERIFY(page.findChild<QPushButton *>(QStringLiteral("coursesSolo"))->isChecked());
        QVERIFY(list->isEnabled() && start->isEnabled());

        daily->click();   // asked for, it says why not
        QCOMPARE(looked.size(), 2);
        QVERIFY(!start->isEnabled() && !list->isEnabled());
        page.setDailyRoom({}, QStringLiteral("Sign in"));
        QVERIFY(!start->isEnabled());

        const QString other = page.courses().constLast().id();
        page.setDailyRoom(other, QStringLiteral("3 riders there now"));
        auto *workouts = page.findChild<QComboBox *>(QStringLiteral("coursesWorkout"));
        // Without a workout it is a free ride.
        QCOMPARE(start->text().trimmed(), QStringLiteral("Join today's ride"));
        QVERIFY(start->isEnabled());
        if (const QByteArray shot = qgetenv("MT_TODAYS_RIDE_PICK_SHOT"); !shot.isEmpty()) {
            QTest::qWait(300);
            page.grab().save(QString::fromLocal8Bit(shot));
        }
        start->click();
        QCOMPARE(joining.size(), 1);
        page.selectWorkout(0);
        QCOMPARE(start->text().trimmed(), QStringLiteral("Join today's ride"));
        QVERIFY(start->isEnabled());
        QVERIFY(list->currentItem() != own);
        int shown = 0;
        for (int row = 0; row < list->topLevelItemCount(); ++row)
            shown += list->topLevelItem(row)->isHidden() ? 0 : 1;
        QCOMPARE(shown, 1);
        QVERIFY(page.findChild<QLineEdit *>(QStringLiteral("coursesSearch"))->isHidden());
        if (const QByteArray shot = qgetenv("MT_TODAYS_RIDE_SHOT"); !shot.isEmpty()) {
            QTest::qWait(300);
            page.grab().save(QString::fromLocal8Bit(shot));
        }
        for (const char *soloOnly : {"coursesBots", "coursesRobot", "coursesTimeTrial", "coursesJoinRoom"})
            QVERIFY(page.findChild<QPushButton *>(QLatin1String(soloOnly))->isHidden());
        start->click();
        QCOMPARE(joining.size(), 2);
        QCOMPARE(solo.size(), 0);

        // Back to yours; an answer that comes late changes nothing.
        page.findChild<QPushButton *>(QStringLiteral("coursesSolo"))->click();
        page.setDailyRoom(other, QStringLiteral("Today"));
        QCOMPARE(list->currentItem(), own);
        QVERIFY(list->isEnabled() && start->isEnabled());
        page.selectWorkout(-1);
        QCOMPARE(workouts->itemText(0), QStringLiteral("None - ride the course"));
        shown = 0;
        for (int row = 0; row < list->topLevelItemCount(); ++row)
            shown += list->topLevelItem(row)->isHidden() ? 0 : 1;
        QVERIFY(shown > 5);
        QVERIFY(list->maximumHeight() > 10000);
        page.hide();
        page.show();
        QVERIFY(!daily->isChecked());   // your pick stays
    }

    // Signed in, the name is the account's; otherwise it is typed once and kept.
    void hostDialog_asksTheNameOnlyWhenNotSignedIn()
    {
        QSettings().remove(SettingKeys::Courses::GroupName.pathString());
        HostGroupDialog signedIn(QString(), QStringLiteral("Longchamp loop"), QStringLiteral("Anna Roy"), false);
        QVERIFY(signedIn.findChild<QLineEdit *>(QStringLiteral("hostGroupName"))->isHidden());
        HostGroupDialog offline(QString(), QStringLiteral("Longchamp loop"), QString(), true);
        auto *name = offline.findChild<QLineEdit *>(QStringLiteral("hostGroupName"));
        auto *open = offline.findChild<QPushButton *>(QStringLiteral("hostGroupOpen"));
        QVERIFY(!name->isHidden() && !open->isEnabled());
        QSignalSpy requested(&offline, &HostGroupDialog::roomRequested);
        name->setText(QStringLiteral(" Sam "));
        QVERIFY(open->isEnabled());
        open->click();
        QCOMPARE(requested.size(), 1);
        QCOMPARE(requested.at(0).at(0).toString(), QStringLiteral("Sam"));
        QCOMPARE(AppSettings::read(SettingKeys::Courses::GroupName), QStringLiteral("Sam"));
        QSettings().remove(SettingKeys::Courses::GroupName.pathString());
    }

    void hostDialog_keepsTheGroupTogetherUnlessTold()
    {
        for (const bool together : {true, false}) {
            HostGroupDialog dialog(QStringLiteral("Tempo"), QStringLiteral("Longchamp loop"), QStringLiteral("Me"), false);
            QSignalSpy requested(&dialog, &HostGroupDialog::roomRequested);
            auto *keep = dialog.findChild<QCheckBox *>();
            QVERIFY(keep && keep->isChecked());
            keep->setChecked(together);
            dialog.accept();
            if (requested.isEmpty())
                for (auto *button : dialog.findChildren<QPushButton *>())
                    if (button->isDefault())
                        button->click();
            QCOMPARE(requested.size(), 1);
            QCOMPARE(requested.at(0).at(0).toString(), QStringLiteral("Me"));
            QCOMPARE(requested.at(0).at(1).toBool(), together);
        }
    }

    // No workout: nothing to keep together.
    void hostDialog_aFreeRideIsAtYourOwnPace()
    {
        HostGroupDialog dialog(QString(), QStringLiteral("Longchamp loop"), QStringLiteral("Me"), false);
        QSignalSpy requested(&dialog, &HostGroupDialog::roomRequested);
        QVERIFY(dialog.findChild<QCheckBox *>()->isHidden());
        dialog.findChild<QPushButton *>(QStringLiteral("hostGroupOpen"))->click();
        QCOMPARE(requested.size(), 1);
        QVERIFY(!requested.at(0).at(1).toBool());
    }

    void joining_saysWhyARoomCannotBeRidden()
    {
        std::optional<RaceCourse> course;
        const auto room = [](const char *courseId) {
            return GroupProtocol::SharedWorkout{QStringLiteral("Tempo"), "<Workout/>", QString::fromLatin1(courseId), true};
        };
        QVERIFY(JoinGroupDialog::whyNot(room("longchamp"), false, &course).isEmpty());
        QVERIFY(course);
        QVERIFY(!JoinGroupDialog::whyNot(room(""), false, &course).isEmpty());
        QVERIFY(!JoinGroupDialog::whyNot(room("not-a-course"), false, &course).isEmpty());
        QVERIFY(!JoinGroupDialog::whyNot(room("longchamp"), true, &course).isEmpty());
        QVERIFY(!JoinGroupDialog::whyNot(room("montreal-olympic-basin"), false, &course).isEmpty());
        QVERIFY(JoinGroupDialog::whyNot(room("montreal-olympic-basin"), true, &course).isEmpty());
    }

    // Riders linked to Strava are asked once, at startup, to link again;
    // the others never see it.
    void stravaRelink_asksLinkedRidersOnce()
    {
        QSettings().remove(QStringLiteral("account/strava_relink_notice_shown"));
        Account notLinked;
        QWidget parent;
        QVERIFY(!StravaRelink::showOnceAtStartup(&parent, notLinked));
        QSettings().remove(QStringLiteral("account/strava_relink_notice_shown"));

        Account linked;
        linked.strava_refresh_token = QStringLiteral("refresh");
        QVERIFY(StravaRelink::showOnceAtStartup(&parent, linked));
        auto *box = parent.findChild<QMessageBox *>();
        QVERIFY(box);
        QVERIFY(box->informativeText().contains(QString::fromLatin1(StravaRelink::kReportIssueUrl)));
        QVERIFY(box->informativeText().contains(QStringLiteral("Unlink")));
        box->close();
        QVERIFY(!StravaRelink::showOnceAtStartup(&parent, linked));   // once
    }

    void bundledCoursesAreInTheApp()
    {
        for (const char *id : {"longchamp", "alpe-dhuez", "mont-ventoux", "mont-royal", "milan-sanremo", "flanders", "lake-minnewanka", "montreal-olympic-basin", "cap-de-formentor"})
            QVERIFY2(RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(QLatin1String(id))).has_value(), id);
    }

    // The ground never rises over the road: on hillsides and hairpins it hid
    // the road and the riders on it (Milan-San Remo, the Cipressa and Poggio).
    void bundledCourses_groundStaysUnderTheRoad()
    {
        constexpr double kMetresPerDegreeLat = 110540.0;
        constexpr double kMetresPerDegreeLonAtEquator = 111320.0;
        for (const char *id : {"longchamp", "central-park", "alpe-dhuez", "mont-ventoux", "mont-royal", "milan-sanremo", "flanders", "lake-minnewanka", "cap-de-formentor"}) {
            const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(QLatin1String(id)));
            QVERIFY2(course && course->surroundings(), id);
            const RaceCourse::Point &origin = course->points().constFirst();
            const double lonScale = kMetresPerDegreeLonAtEquator * std::cos(qDegreesToRadians(origin.latitude));
            double worstM = -1e9;
            double worstAt = 0.0;
            for (double distance = 0.0; distance < course->lapDistanceM(); distance += 5.0) {
                const RaceCourse::Point point = course->pointAt(distance);
                const QPointF map((point.longitude - origin.longitude) * lonScale,
                                  (point.latitude - origin.latitude) * kMetresPerDegreeLat);
                const double over = course->surroundings()->heightAt(map) - point.elevationM;
                if (over > worstM) {
                    worstM = over;
                    worstAt = distance;
                }
            }
            QVERIFY2(worstM < 0.25, qPrintable(QStringLiteral("%1: ground %2 m over the road at %3 m")
                                                   .arg(QLatin1String(id)).arg(worstM, 0, 'f', 2).arg(worstAt, 0, 'f', 0)));
        }
    }

    // A course's FIT file follows the road: each record carries the position,
    // height and road distance, and the session is a virtual ride of the road
    // ridden, so Strava draws the route.
    void courseFit_followsTheRoad()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/mont-royal.json"));
        QVERIFY(course.has_value());
        FitActivityCreator fit;
        fit.setVirtualRoute(true);
        fit.initialize_FIT_File(QStringLiteral("test"), QStringLiteral("course-fit"),
                                QDateTime::currentDateTimeUtc());
        constexpr int kSeconds = 60;
        constexpr double kSpeedMps = 9.0;
        for (int second = 1; second <= kSeconds; ++second) {
            const double distanceM = second * kSpeedMps;
            const RaceCourse::Point point = course->pointAt(distanceM);
            fit.setRoutePoint({point.latitude, point.longitude, point.elevationM, distanceM, kSpeedMps});
            fit.writeRecord(second, 140, 90, 20.0, 250, -1, -1, -1);
        }
        fit.writeLapMesg(0, kSeconds, 0, 20.0, 90, 250, 140, 20.0, 90, 250, 140, 50);
        fit.writeEndFile(kSeconds, 20.0, 90, 250, 140, 20.0, 90, 250, 140, 50, 250, 0.8, 1, 1);
        fit.close_FIT_File();
        const QString path = fit.getFilename();
        auto cleanup = qScopeGuard([&] { QFile::remove(path); });

        struct Reader : fit::RecordMesgListener, fit::SessionMesgListener {
            QVector<fit::RecordMesg> records;
            std::optional<fit::SessionMesg> session;
            void OnMesg(fit::RecordMesg &mesg) override { records.append(mesg); }
            void OnMesg(fit::SessionMesg &mesg) override { session = mesg; }
        } reader;
        std::fstream file(path.toStdString(), std::ios::in | std::ios::binary);
        QVERIFY(file.is_open());
        fit::Decode decoder;
        fit::MesgBroadcaster broadcaster;
        broadcaster.AddListener(static_cast<fit::RecordMesgListener &>(reader));
        broadcaster.AddListener(static_cast<fit::SessionMesgListener &>(reader));
        QVERIFY(decoder.Read(file, broadcaster));

        QCOMPARE(reader.records.size(), kSeconds);
        constexpr double kDegreesPerSemicircle = 180.0 / 2147483648.0;
        for (int index : {0, kSeconds / 2, kSeconds - 1}) {
            const fit::RecordMesg &record = reader.records.at(index);
            const double distanceM = (index + 1) * kSpeedMps;
            const RaceCourse::Point point = course->pointAt(distanceM);
            QVERIFY(record.IsPositionLatValid() == FIT_TRUE);
            QVERIFY(qAbs(record.GetPositionLat() * kDegreesPerSemicircle - point.latitude) < 1e-6);
            QVERIFY(qAbs(record.GetPositionLong() * kDegreesPerSemicircle - point.longitude) < 1e-6);
            QVERIFY(qAbs(record.GetEnhancedAltitude() - point.elevationM) < 0.5);
            QVERIFY(qAbs(record.GetDistance() - distanceM) < 0.1);
        }
        QVERIFY(reader.session.has_value());
        QCOMPARE(int(reader.session->GetSubSport()), int(FIT_SUB_SPORT_VIRTUAL_ACTIVITY));
        QVERIFY(qAbs(reader.session->GetTotalDistance() - kSeconds * kSpeedMps) < 0.5);
    }

    // History counts what the Courses page announces, whole laps included.
    void rideFile_climbsWhatTheCourseClimbs()
    {
        for (const QFileInfo &file : QDir(QStringLiteral(":/courses")).entryInfoList({QStringLiteral("*.json")})) {
            const auto course = RaceCourse::fromFile(file.filePath());
            QVERIFY(course.has_value());
            constexpr double kSpeedMps = 9.0;
            constexpr double kJoinedAtM = 300.0;   // beside a group: the metres up to there are not ridden
            const int seconds = static_cast<int>(course->totalDistanceM() / kSpeedMps);
            FitActivityCreator fit;
            fit.setVirtualRoute(true);
            fit.initialize_FIT_File(QStringLiteral("test"), QStringLiteral("climb"), QDateTime::currentDateTimeUtc());
            double skippedM = 0.0;
            for (double at = 0.0; at < kJoinedAtM; at += 1.0)
                skippedM += std::max(0.0, course->pointAt(at + 1.0).elevationM - course->pointAt(at).elevationM);
            for (int second = 1; second <= seconds; ++second) {
                const double distanceM = second * kSpeedMps;
                if (distanceM < kJoinedAtM)
                    continue;
                const RaceCourse::Point point = course->pointAt(distanceM);
                fit.setRoutePoint({point.latitude, point.longitude, point.elevationM, distanceM, kSpeedMps});
                fit.writeRecord(second, 140, 90, 32.0, 250, -1, -1, -1);
            }
            fit.writeEndFile(seconds, 32.0, 90, 250, 140, 32.0, 90, 250, 140, 50, 250, 0.8, 1, 1);
            fit.close_FIT_File();
            const WorkoutHistorySummary summary = FitActivityReader::readFile(fit.getFilename());
            QFile::remove(fit.getFilename());
            const double announcedM = CoursesPage::climbM(*course) - skippedM;
            qInfo() << file.baseName() << "announced" << qRound(announcedM) << "m, counted" << qRound(summary.climbM) << "m";
            QVERIFY(qAbs(summary.climbM - announcedM) <= 5.0 + 0.03 * announcedM);
        }
    }

    // Closing a ride before the end and saving it ends the ride: the summary
    // opens with its upload buttons, and closing again asks nothing.
    void savingARideCutShort_opensTheSummary()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/mont-royal.json"));
        QVERIFY(course.has_value());
        dialog->setRace(*course, RaceBot::FieldSettings());
        dialog->show();
        dialog->start_or_pause_workout();
        ride(dialog, kThreeWattsPerKg, 2500);
        QSignalSpy finished(dialog, &QDialog::finished);

        dialog->reject();
        auto *question = dialog->findChild<QMessageBox *>();
        QVERIFY(question);
        question->button(QMessageBox::Yes)->click();
        QTRY_VERIFY(dialog->findChild<PostWorkoutPanel *>() != nullptr);
        QVERIFY(dialog->findChild<PostWorkoutPanel *>()->isVisible());
        QVERIFY(dialog->isVisible());
        QCOMPARE(finished.count(), 0);
        QVERIFY(dialog->findChild<RaceView *>()->message().isEmpty());

        QTest::qWait(50);
        dialog->reject();
        QCOMPARE(finished.count(), 1);
        QVERIFY(dialog->findChildren<QMessageBox *>().isEmpty()
                || !dialog->findChild<QMessageBox *>()->isVisible());
        delete dialog;
    }

    // A trial ride on simulated sensors sets no course record, earns nothing
    // and ends on the offer to pair your own trainer.
    void trialRide_earnsNothingAndOffersPairing()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        const QTemporaryDir records;
        CourseRecords::setDirectoryForTesting(records.path());
        const auto restore = qScopeGuard([] { CourseRecords::setDirectoryForTesting(QString()); });
        const QByteArray json = R"({"id": "trial-street", "name": "Trial street", "place": "A -> B", "loop": false,
            "points": [[0, 45.50000, -73.60000, 50], [40, 45.50036, -73.60000, 51], [80, 45.50072, -73.60000, 52]]})";
        const auto course = RaceCourse::fromJson(json);
        QVERIFY(course.has_value());
        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        const auto closed = qScopeGuard([dialog] { delete dialog; });
        dialog->setRace(*course, RaceBot::FieldSettings{1, 1.0, 1.0});
        const QSignalSpy earned(ManagerAchievement::current(), &ManagerAchievement::achievementCompleted);
        const QSignalSpy fitReady(dialog, SIGNAL(fitFileReady(QString,QString,QString)));
        const QSignalSpy pairing(dialog, &WorkoutDialog::pairTrainerRequested);
        const QSignalSpy finished(dialog, &QDialog::finished);
        dialog->show();
        dialog->showSimulatedDataNotice(true);
        dialog->start_or_pause_workout();
        QElapsedTimer clock;
        clock.start();
        while (!dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide")) && clock.elapsed() < 60000) {
            dialog->PowerDataReceived(1, 900);
            QTest::qWait(100);
        }
        auto *save = dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide"));
        QVERIFY(save);
        QVERIFY(!dialog->findChild<QPushButton *>(QStringLiteral("btnPairTrainer")));
        save->click();
        QTRY_COMPARE(fitReady.size(), 1);
        const QString fitPath = fitReady.constFirst().at(0).toString();
        const auto cleanup = qScopeGuard([&] {
            QFile::remove(fitPath);
            QFile::remove(CourseRideSummary::pathFor(fitPath));
        });
        QTRY_VERIFY(dialog->findChild<QPushButton *>(QStringLiteral("btnPairTrainer")) != nullptr);
        QCOMPARE(earned.size(), 0);
        QVERIFY(CourseRecords::load(course->id()).rides().isEmpty());
        dialog->findChild<QPushButton *>(QStringLiteral("btnPairTrainer"))->click();
        QCOMPARE(pairing.size(), 1);
        QCOMPARE(finished.size(), 1);
    }

    // Leaving a trial early asks about pairing, not about saving.
    void trialRide_leftEarlyOffersPairing()
    {
        m_account->isOffline = true;
        m_account->display_video = 0;
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course.has_value());
        for (const char *choice : {"trialOverPair", "trialOverKeep", "trialOverLeave"}) {
            auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
            const auto closed = qScopeGuard([dialog] { delete dialog; });
            dialog->setRace(*course, RaceBot::FieldSettings{1, 1.0, 1.0});
            const QSignalSpy fitReady(dialog, SIGNAL(fitFileReady(QString,QString,QString)));
            const QSignalSpy pairing(dialog, &WorkoutDialog::pairTrainerRequested);
            const QSignalSpy finished(dialog, &QDialog::finished);
            dialog->show();
            dialog->showSimulatedDataNotice(true);
            dialog->start_or_pause_workout();
            ride(dialog, kThreeWattsPerKg, 1500);
            dialog->reject();
            QVERIFY(!dialog->findChild<QMessageBox *>());
            auto *button = dialog->findChild<QPushButton *>(QLatin1String(choice));
            QVERIFY2(button, choice);
            button->click();
            const bool pairs = qstrcmp(choice, "trialOverPair") == 0;
            const bool keeps = qstrcmp(choice, "trialOverKeep") == 0;
            QCOMPARE(pairing.size(), pairs ? 1 : 0);
            QCOMPARE(finished.size(), keeps ? 0 : 1);
            QCOMPARE(fitReady.size(), 0);
        }
    }

    // Closing the window past the finish, before saving, saves the ride (so
    // it uploads) and shows its summary; closing again closes.
    void closingAfterTheFinish_savesTheRide()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        const QByteArray json = R"({"id": "test-street", "name": "Test street", "place": "A -> B", "loop": false,
            "points": [[0, 45.50000, -73.60000, 50], [40, 45.50036, -73.60000, 51], [80, 45.50072, -73.60000, 52]]})";
        const auto course = RaceCourse::fromJson(json);
        QVERIFY(course.has_value());
        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        dialog->setRace(*course, RaceBot::FieldSettings{1, 1.0, 1.0});
        QSignalSpy fitReady(dialog, SIGNAL(fitFileReady(QString,QString,QString)));
        QSignalSpy finished(dialog, &QDialog::finished);
        dialog->show();
        dialog->start_or_pause_workout();
        QElapsedTimer clock;
        clock.start();
        while (!dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide")) && clock.elapsed() < 60000) {
            dialog->PowerDataReceived(1, 900);
            QTest::qWait(100);
        }
        QVERIFY(dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide")));
        QVERIFY(dialog->findChild<QLabel *>(QStringLiteral("lblUploadPending")) || m_account->strava_access_token.isEmpty());

        dialog->reject();
        QTRY_COMPARE(fitReady.size(), 1);
        const QString fitPath = fitReady.first().at(0).toString();
        auto cleanup = qScopeGuard([&] {
            QFile::remove(fitPath);
            QFile::remove(CourseRideSummary::pathFor(fitPath));
        });
        QVERIFY(QFileInfo::exists(fitPath));
        QVERIFY(dialog->isVisible());
        QCOMPARE(finished.count(), 0);
        QTRY_VERIFY(dialog->findChild<QPushButton *>(QStringLiteral("btnCloseRide")) != nullptr);
        QVERIFY(!dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide")) ||
                !dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide"))->isVisible());

        dialog->reject();
        QCOMPARE(finished.count(), 1);
        delete dialog;
    }

    // A workout ridden on a course: it looks like a course ride (bots, the
    // metrics card) with the workout's card under the map, and your power
    // moves you along the road.
    void workoutOnACourse_keepsTheWorkoutAndRidesTheRoad()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        Interval steady;
        steady.setTime(QTime(0, 20, 0));
        steady.setPowerStepType(Interval::FLAT);
        steady.setTargetFTP_start(0.75);
        steady.setTargetFTP_end(0.75);
        steady.setTargetFTP_range(5);
        steady.setRightPowerTarget(-1.0);
        const Workout workout("steady.workout", Workout::USER_MADE, {steady}, "Steady 20", "MaximumTrainer",
                              "Twenty minutes at 75 %", "Base", Workout::T_ENDURANCE);
        auto *dialog = new WorkoutDialog(workout, QList<Radio>(), nullptr);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course.has_value());
        RaceBot::FieldSettings field{5, 2.0, 3.0};
        field.paceRiderWatts = 400;
        dialog->setWorkoutCourse(*course, field);
        // The pace rider rides the workout's first target, not its own watts.
        QVERIFY(dialog->race()->riders().constLast().isPaceRider);
        QCOMPARE(dialog->race()->paceRiderShownWatts(6), qRound(0.75 * m_account->FTP));
        dialog->resize(1350, 800);
        dialog->show();
        QVERIFY(QTest::qWaitForWindowExposed(dialog));

        auto *view = dialog->findChild<RaceView *>();
        QVERIFY(view && view->isVisible());
        // The card under the map stands in for the workout graph, unless the
        // road cannot be drawn (no graphics card here): then the graph stays.
        QCOMPARE(dialog->findChild<QWidget *>(QStringLiteral("widget_workoutPlot"))->isVisible(), !view->drawsRoad());
        QCOMPARE(view->showsWorkoutCard(), view->drawsRoad());
        // The graph's layout keeps its bar; the road draws it over the scenery.
        QCOMPARE(dialog->findChild<QWidget *>(QStringLiteral("widget_topMenu"))->isVisible(), !view->drawsRoad());
        QCOMPARE(view->topBarShown(), view->drawsRoad());
        if (!view->drawsRoad())
            QVERIFY(!view->roadUnavailableReason().isEmpty());
        QVERIFY(!dialog->findChild<QWidget *>(QStringLiteral("widget_allSpeedo"))->isVisible());
        QVERIFY(!view->message().contains(QStringLiteral("course")));
        auto *startButton = dialog->findChild<QPushButton *>(QStringLiteral("pushButton_start"));
        QVERIFY(!startButton->text().contains(QStringLiteral("Course")));

        dialog->start_or_pause_workout();
        ride(dialog, kThreeWattsPerKg, 4000);
        QVERIFY(view->race()->you().distanceM > 1.0);   // from a standstill, 8 % up the Alpe
        QCOMPARE(view->race()->riders().size(), 7);
        QVERIFY(view->race()->course().totalDistanceM() > 100000.0);
        if (const QByteArray shot = qgetenv("MT_WORKOUT_COURSE_SHOT"); !shot.isEmpty())
            dialog->grab().save(QString::fromLocal8Bit(shot));

        // The workout ends (saved early here): you ride on along the road.
        dialog->reject();
        auto *question = dialog->findChild<QMessageBox *>();
        QVERIFY(question);
        question->button(QMessageBox::Yes)->click();
        QTRY_VERIFY(dialog->findChild<PostWorkoutPanel *>() != nullptr);
        QVERIFY(!dialog->findChild<QWidget *>(QStringLiteral("widget_workoutPlot"))->isVisible());
        const double atTheEnd = view->race()->you().distanceM;
        ride(dialog, kThreeWattsPerKg, 1500);
        QVERIFY(view->race()->you().distanceM > atTheEnd + 1.0);
        if (const QByteArray shot = qgetenv("MT_WORKOUT_COURSE_SHOT_AFTER"); !shot.isEmpty())
            dialog->grab().save(QString::fromLocal8Bit(shot));
        delete dialog;
    }

    // A workout on a course: the card under the map follows the workout, the
    // interval's message goes over the road and under the metrics card, and
    // hiding the card is remembered.
    void workoutOnACourse_cardFollowsTheWorkout()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        m_account->FTP = 250;
        m_account->nb_sec_show_interval = 10;
        auto step = [](double share, int seconds, const QString &message) {
            Interval interval;
            interval.setTime(QTime(0, 0, 0).addSecs(seconds));
            interval.setPowerStepType(Interval::FLAT);
            interval.setTargetFTP_start(share);
            interval.setTargetFTP_end(share);
            interval.setTargetFTP_range(5);
            interval.setRightPowerTarget(-1.0);
            interval.setDisplayMsg(message);
            return interval;
        };
        const Workout workout("card.workout", Workout::USER_MADE,
                              {step(0.5, 4, QStringLiteral("Easy spin")), step(0.95, 480, QStringLiteral("Threshold block")),
                               step(0.55, 180, QString())},
                              "Card", "MaximumTrainer", "", "Base", Workout::T_THRESHOLD);
        QSettings().remove(QStringLiteral("WorkoutDialog/courseWorkoutCardHidden"));
        RaceView::assumeRoadDrawnForTesting(true);
        const auto roadBack = qScopeGuard([] { RaceView::assumeRoadDrawnForTesting(false); });
        auto *dialog = new WorkoutDialog(workout, QList<Radio>(), nullptr);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course.has_value());
        dialog->setWorkoutCourse(*course, RaceBot::FieldSettings{2, 2.0, 3.0});
        dialog->resize(1350, 800);
        dialog->show();
        QVERIFY(QTest::qWaitForWindowExposed(dialog));
        auto *view = dialog->findChild<RaceView *>();
        QVERIFY(view->showsWorkoutCard());
        QVERIFY(!view->workoutCardHidden());
        QCOMPARE(view->workoutCard().intervalCount, 3);
        QCOMPARE(view->workoutCard().targetWatts, 125);

        // No black bar: start, the workout and the buttons are on the road.
        QVERIFY(!dialog->findChild<QWidget *>(QStringLiteral("widget_topMenu"))->isVisible());
        QVERIFY(view->topBarShown());
        QCOMPARE(view->topBar().title, QStringLiteral("Card"));
        QCOMPARE(view->topBar().start, RaceView::TopBar::Start::Start);
        view->grab();
        const QRectF startButton = view->topBarButtonRect(RaceView::TopBarButton::Start);
        QVERIFY(!startButton.isEmpty());
        QVERIFY(!view->topBarButtonRect(RaceView::TopBarButton::RadioNext).isEmpty());
        QVERIFY(!view->topBarFlashing(RaceView::TopBarButton::RadioNext));
        dialog->F8next();   // a key or a Zwift Click: the button lights up
        QVERIFY(view->topBarFlashing(RaceView::TopBarButton::RadioNext));
        // The camera, by key or button, kept for the next ride.
        QCOMPARE(view->camera(), RaceCamera::View::Behind);
        QTest::keyClick(dialog, Qt::Key_C);
        QCOMPARE(view->camera(), RaceCamera::View::FirstPerson);
        QTest::mouseClick(view, Qt::LeftButton, {}, view->topBarButtonRect(RaceView::TopBarButton::Camera).center().toPoint());
        QCOMPARE(view->camera(), RaceCamera::View::Front);
        QCOMPARE(AppSettings::read(QSettings(), SettingKeys::Courses::Camera), QStringLiteral("front"));
        QSettings().remove(SettingKeys::Courses::Camera.pathString());
        // How loud the road is, in the ride's own settings, kept at once.
        auto *loudness = dialog->findChild<QSlider *>(QStringLiteral("slider_courseSounds"));
        QVERIFY(loudness);
        QCOMPARE(loudness->value(), SettingKeys::Courses::SoundVolume.defaultValue);
        loudness->setValue(20);
        QCOMPARE(AppSettings::read(QSettings(), SettingKeys::Courses::SoundVolume), 20);
        QSettings().remove(SettingKeys::Courses::SoundVolume.pathString());
        // And which of its sounds to hear.
        auto *nature = dialog->findChild<QCheckBox *>(QStringLiteral("checkBox_soundNature"));
        QVERIFY(nature && nature->isChecked());
        nature->setChecked(false);
        QVERIFY(!AppSettings::read(QSettings(), SettingKeys::Courses::SoundNature));
        QSettings().remove(SettingKeys::Courses::SoundNature.pathString());
        // With the sounds off there is nothing to choose from.
        auto *sounds = dialog->findChild<QCheckBox *>(QStringLiteral("checkBox_sound"));
        QVERIFY(sounds && sounds->isChecked() && nature->isEnabledTo(dialog));
        sounds->setChecked(false);
        QVERIFY(!nature->isEnabledTo(dialog));
        sounds->setChecked(true);
        QTest::mouseClick(view, Qt::LeftButton, {}, startButton.center().toPoint());
        QTRY_COMPARE(view->topBar().start, RaceView::TopBar::Start::Pause);

        QTRY_COMPARE(view->cue(), QStringLiteral("Easy spin"));
        QCOMPARE(view->workoutCard().next, QStringLiteral("Next 8:00 @ 95 %"));

        ride(dialog, kThreeWattsPerKg, 1500);
        QTRY_COMPARE_WITH_TIMEOUT(view->workoutCard().interval, 2, 8000);
        const RaceView::WorkoutCard card = view->workoutCard();
        QCOMPARE(card.targetWatts, 238);
        QCOMPARE(card.targetPctFtp, 95);
        QCOMPARE(card.next, QStringLiteral("Next 3:00 @ 55 %"));
        QVERIFY(card.secondsLeft > 470 && card.secondsLeft <= 480);
        QVERIFY(card.zoneLabel.startsWith(QStringLiteral("Z4")));
        QCOMPARE(card.totalSec, 664);
        QVERIFY(card.elapsedSec >= 4 && card.elapsedSec < 20);
        QTRY_COMPARE(view->cue(), QStringLiteral("Threshold block"));

        // Harder and easier, beside the skip, change the whole workout.
        view->grab();
        QVERIFY(!view->workoutCardHarderRect().isEmpty());
        QVERIFY(!view->cardButtonFlashing(RaceView::CardButton::Harder));
        QTest::mouseClick(view, Qt::LeftButton, {}, view->workoutCardHarderRect().center().toPoint());
        QVERIFY(view->cardButtonFlashing(RaceView::CardButton::Harder));   // lit green, as any press of it
        QTest::mouseClick(view, Qt::LeftButton, {}, view->workoutCardHarderRect().center().toPoint());
        QTest::mouseClick(view, Qt::LeftButton, {}, view->workoutCardEasierRect().center().toPoint());
        QVERIFY(view->cardButtonFlashing(RaceView::CardButton::Easier));
        QTRY_COMPARE(view->workoutCard().difficultyPct, 1);
        QVERIFY(!view->workoutCardHidden());
        QTest::mouseClick(view, Qt::LeftButton, {}, view->workoutCardEasierRect().center().toPoint());
        QTRY_COMPARE(view->workoutCard().difficultyPct, 0);

        // The skip button moves on to the next interval.
        QTRY_VERIFY(view->workoutCard().canSkip);
        view->grab();
        QVERIFY(!view->workoutCardSkipRect().isEmpty());
        QTest::mouseClick(view, Qt::LeftButton, {}, view->workoutCardSkipRect().center().toPoint());
        QVERIFY(view->cardButtonFlashing(RaceView::CardButton::Next));
        QMessageBox *confirm = nullptr;
        QTRY_VERIFY((confirm = dialog->findChild<QMessageBox *>()) != nullptr);
        QCOMPARE(view->workoutCard().interval, 2);
        QVERIFY2(confirm->text().contains(QStringLiteral("(55 % FTP - 138 W)")), qPrintable(confirm->text()));
        const RaceView::WorkoutCard beforeSkip = view->workoutCard();
        confirm->button(QMessageBox::Yes)->click();
        QTRY_COMPARE_WITH_TIMEOUT(view->workoutCard().interval, 3, 3000);
        // What was skipped leaves the workout: less to go, further through.
        QVERIFY(view->workoutCard().totalSec < beforeSkip.totalSec - 400);
        QVERIFY(view->workoutCard().progress > beforeSkip.progress);
        QCOMPARE(view->workoutCard().targetPctFtp, 55);
        QVERIFY(!view->workoutCard().canSkip);
        QTRY_VERIFY(dialog->findChild<QMessageBox *>() == nullptr);

        // One click folds it, even when the press arrives twice (it does with
        // the road on the GPU).
        view->grab();
        const QPointF toggle = view->workoutCardToggleRect().center();
        QVERIFY(!toggle.isNull());
        QMouseEvent press(QEvent::MouseButtonPress, toggle, view->mapToGlobal(toggle), Qt::LeftButton, Qt::LeftButton, {});
        press.setTimestamp(4242);
        QApplication::sendEvent(view, &press);
        QMouseEvent again(QEvent::MouseButtonPress, toggle, view->mapToGlobal(toggle), Qt::LeftButton, Qt::LeftButton, {});
        again.setTimestamp(4242);
        QApplication::sendEvent(view, &again);
        QVERIFY(view->workoutCardHidden());
        view->setWorkoutCardHidden(true);
        QVERIFY(QSettings().value(QStringLiteral("WorkoutDialog/courseWorkoutCardHidden")).toBool());

        // Saved early: you ride on, without the card.
        dialog->reject();
        auto *question = dialog->findChild<QMessageBox *>();
        QVERIFY(question);
        question->button(QMessageBox::Yes)->click();
        QTRY_VERIFY(dialog->findChild<PostWorkoutPanel *>() != nullptr);
        QVERIFY(!view->showsWorkoutCard());
        QVERIFY(view->cue().isEmpty());
        delete dialog;
        QSettings().remove(QStringLiteral("WorkoutDialog/courseWorkoutCardHidden"));
    }

    // The Courses page's Workout box: the clear button goes back to none,
    // and the box still picks a workout afterwards.
    // The weather picked on the Courses page is the one the course is drawn in.
    void coursesPage_weatherPickIsTheWeatherOnTheRoad()
    {
        qunsetenv("MT_RACE_WEATHER");
        QSettings settings;
        settings.remove(QStringLiteral("courses/weather"));
        {
            CoursesPage page;
            auto *random = page.findChild<QToolButton *>(QStringLiteral("coursesWeather_random"));
            auto *sunny = page.findChild<QToolButton *>(QStringLiteral("coursesWeather_fair"));
            QVERIFY(random && sunny);
            QVERIFY(random->isChecked());
            QTest::mouseClick(sunny, Qt::LeftButton);   // kept at once, before any ride
            QVERIFY(sunny->isChecked() && !random->isChecked());
            QCOMPARE(QSettings().value(QStringLiteral("courses/weather")).toString(), QStringLiteral("fair"));
        }
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course.has_value());
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, 8.0, 0.30);
        auto weatherFor = [&](const QString &choice) {
            QSettings().setValue(QStringLiteral("courses/weather"), choice);
            RaceView view(&race);
            view.resize(800, 450);
            return view.gpuFrame(QSizeF(800, 450)).weather;
        };
        const QVector4D rain = weatherFor(QStringLiteral("rain"));
        QCOMPARE(rain.y(), 1.0f);   // rain falling
        QCOMPARE(rain.w(), 1.0f);   // under a grey sky
        const QVector4D grey = weatherFor(QStringLiteral("grey"));
        QCOMPARE(grey.y(), 0.0f);
        QVERIFY(grey.w() > 0.5f);
        const QVector4D fair = weatherFor(QStringLiteral("fair"));
        QCOMPARE(fair.y(), 0.0f);
        QCOMPARE(fair.w(), 0.0f);
        {
            CoursesPage page;   // the last pick comes back, as after a restart
            QVERIFY(page.findChild<QToolButton *>(QStringLiteral("coursesWeather_fair"))->isChecked());
        }
        QSettings().remove(QStringLiteral("courses/weather"));
    }

    // Settings > Courses > Your rider: a man until picked otherwise, kept at once.
    void riderSettings_pickIsKept()
    {
        QSettings().remove(QStringLiteral("courses/avatar"));
        {
            RiderSettings box;
            auto *man = box.findChild<QToolButton *>(QStringLiteral("avatar_man"));
            auto *woman = box.findChild<QToolButton *>(QStringLiteral("avatar_woman"));
            QVERIFY(man && woman);
            QVERIFY(man->isChecked() && !woman->isChecked());
            RiderShape manLook, womanLook;
            womanLook.woman = true;
            QVERIFY(RiderSettings::portrait(manLook, 88, 1.0).toImage() != RiderSettings::portrait(womanLook, 88, 1.0).toImage());
            const QImage before = man->icon().pixmap(88, 88).toImage();
            box.findChild<QToolButton *>(QStringLiteral("skin_5"))->click();
            box.findChild<QToolButton *>(QStringLiteral("glasses_1"))->click();
            const QImage bareheaded = man->icon().pixmap(88, 88).toImage();
            QVERIFY(bareheaded != before);   // the pictures follow the picks
            QVERIFY(!RiderSettings::yourShape().helmet);
            box.findChild<QToolButton *>(QStringLiteral("helmet_1"))->click();
            QVERIFY(man->icon().pixmap(88, 88).toImage() != bareheaded);
            woman->click();
            QVERIFY(!man->isChecked());
            QCOMPARE(QSettings().value(QStringLiteral("courses/avatar")).toString(), QStringLiteral("woman"));
        }
        {
            RiderSettings box;
            QVERIFY(box.findChild<QToolButton *>(QStringLiteral("avatar_woman"))->isChecked());
            QVERIFY(box.findChild<QToolButton *>(QStringLiteral("skin_5"))->isChecked());
            QVERIFY(box.findChild<QToolButton *>(QStringLiteral("hair_2"))->isChecked());   // a ponytail until picked otherwise
            const RiderShape seen = RiderShape::fromWire(RiderSettings::yourShape().toWire());   // by a friend
            QVERIFY(seen.woman && seen.ponytail());
            QCOMPARE(seen.skin, 5);
            QCOMPARE(seen.hairColour, RaceColours::kYourHair);
            QVERIFY(seen.glasses == RiderShape::Glasses::Dark);
            QVERIFY(seen.helmet);
        }
        {
            // What Intervals.icu says goes first, and is changed there.
            AppSettings::write(SettingKeys::Account::Sex, QStringLiteral("M"));
            RiderSettings box;
            QVERIFY(box.findChild<QToolButton *>(QStringLiteral("avatar_man"))->isChecked());
            QVERIFY(box.findChild<QToolButton *>(QStringLiteral("avatar_woman"))->isHidden());
            QVERIFY(box.findChild<QLabel *>(QStringLiteral("label_riderSource")));
            QVERIFY(!RiderSettings::yourShape().woman);
            AppSettings::remove(SettingKeys::Account::Sex);
        }
        for (const char *key : {"courses/avatar", "courses/skin", "courses/glasses", "courses/helmet"})
            QSettings().remove(QLatin1String(key));
    }

    // Settings > Courses > Graphics: a pick is kept at once and shown again.
    void graphicsSettings_pickIsKept()
    {
        QSettings().remove(QStringLiteral("courses/graphics"));
        {
            GraphicsSettings box;
            auto *medium = box.findChild<QRadioButton *>(QStringLiteral("graphics_medium"));
            auto *high = box.findChild<QRadioButton *>(QStringLiteral("graphics_high"));
            auto *result = box.findChild<QLabel *>(QStringLiteral("graphicsResult"));
            QVERIFY(medium && high && result);
            QVERIFY(!medium->isChecked() && !high->isChecked());   // guessed on the first ride
            QVERIFY(!result->text().isEmpty());
            medium->click();
            QCOMPARE(QSettings().value(QStringLiteral("courses/graphics")).toString(), QStringLiteral("medium"));
        }
        {
            GraphicsSettings box;
            QVERIFY(box.findChild<QRadioButton *>(QStringLiteral("graphics_medium"))->isChecked());
            QVERIFY(box.findChild<QLabel *>(QStringLiteral("graphicsResult"))->text().isEmpty());
        }
        QSettings().remove(QStringLiteral("courses/graphics"));
    }

    // Auto detect says in a few plain words what it picked.
    void graphicsSettings_describesTheResult()
    {
        using GraphicsQuality::Level;
        const QString high = GraphicsSettings::describe({{Level::High, 52.4}}, Level::High, 45.0);
        QCOMPARE(high, QStringLiteral("Best for this computer: High. You can still pick another."));
        const QString medium = GraphicsSettings::describe({{Level::High, 38.0}, {Level::Medium, 47.0}}, Level::Medium, 45.0);
        QVERIFY(medium.startsWith(QStringLiteral("Best for this computer: Medium.")));
        const QString none = GraphicsSettings::describe({{Level::High, 12.0}, {Level::Medium, 15.0}, {Level::Low, 20.0}}, Level::Low, 45.0);
        QVERIFY(none.contains(QStringLiteral("Closing other programs")));
        QVERIFY(!none.contains(QStringLiteral("fps")));
    }

    void coursesPage_workoutBoxClearsAndPicksAgain()
    {
        CoursesPage page;
        page.resize(1000, 700);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        page.setWorkouts({workoutNamed(QStringLiteral("Steady 20")), workoutNamed(QStringLiteral("Sweet spot 3x15")),
                          workoutNamed(QStringLiteral("VO2 5x5"))}, {});
        page.selectWorkout(1);
        auto *combo = page.findChild<QComboBox *>(QStringLiteral("coursesWorkout"));
        auto *clear = page.findChild<QToolButton *>(QStringLiteral("coursesClearWorkout"));
        auto *follow = page.findChild<QCheckBox *>(QStringLiteral("coursesBotsFollowWorkout"));
        QVERIFY(combo && clear && follow);
        QCOMPARE(page.selectedWorkout(), 1);
        QVERIFY(clear->isVisible());
        QVERIFY(!follow->isHidden());   // only a workout has targets for the bots to follow

        // The page says it is for the workout, and shows it.
        auto *title = page.findChild<QLabel *>(QStringLiteral("coursesTitle"));
        auto *graph = page.findChild<QLabel *>(QStringLiteral("coursesWorkoutGraph"));
        auto *note = page.findChild<QLabel *>(QStringLiteral("coursesWorkoutNote"));
        QVERIFY(title && graph && note);
        const QString forTheWorkout = title->text();
        QVERIFY(graph->isVisible() && !graph->pixmap().isNull());
        QCOMPARE(note->text(), QStringLiteral("20 min"));

        QTest::mouseClick(clear, Qt::LeftButton);
        QCOMPARE(page.selectedWorkout(), -1);
        QVERIFY(title->text() != forTheWorkout && !graph->isVisible());
        QVERIFY(!clear->isVisible());
        QVERIFY(follow->isHidden());
        QVERIFY(!combo->isEditable());   // a click anywhere on it opens the list

        combo->showPopup();
        QTRY_VERIFY(combo->view()->isVisible());
        combo->view()->setCurrentIndex(combo->model()->index(3, 0));
        QTest::keyClick(combo->view(), Qt::Key_Return);
        QTRY_COMPARE(page.selectedWorkout(), 2);
        QCOMPARE(combo->currentText(), QStringLiteral("VO2 5x5"));
        QVERIFY(clear->isVisible());
    }

    // A whole course ride, on a tiny three-lap loop: each lap line is a lap
    // in the FIT file, riding on past the finish one more, and the splits are
    // saved beside it and shown in the summary.
    void courseRide_splitsLapsIntoTheFitAndTheSummary()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        // 50 m a lap, round a small block of Montreal.
        const QByteArray json = R"({"id": "test-block", "name": "Test block", "place": "Montreal", "loop": true,
            "laps": 3, "points": [[0, 45.50000, -73.60000, 50], [12.5, 45.50011, -73.60000, 50],
            [25, 45.50011, -73.59984, 50], [37.5, 45.50000, -73.59984, 50], [50, 45.50000, -73.60000, 50]]})";
        const auto course = RaceCourse::fromJson(json);
        QVERIFY(course.has_value());
        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        dialog->setRace(*course, RaceBot::FieldSettings{1, 1.0, 1.0});
        QSignalSpy fitReady(dialog, SIGNAL(fitFileReady(QString,QString,QString)));
        dialog->show();
        dialog->start_or_pause_workout();
        QElapsedTimer clock;
        clock.start();
        while (!dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide")) && clock.elapsed() < 60000) {
            dialog->PowerDataReceived(1, 900);
            QTest::qWait(100);
        }
        auto *save = dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide"));
        QVERIFY2(save, "the ride never reached the finish");
        QVERIFY(fitReady.isEmpty());
        // The finish summary is there before the ride is saved.
        QVERIFY(dialog->findChild<CourseSummaryWidget *>() != nullptr);
        // It reads a snapshot of the ride so far: a complete FIT file.
        const QDir temp(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
        const QStringList snapshots = temp.entryList({QStringLiteral("maximumtrainer-finish-*")}, QDir::Files, QDir::Time);
        QVERIFY(!snapshots.isEmpty());
        const QString snapshot = temp.filePath(snapshots.first());
        QCOMPARE(FitActivityDetailReader::readFile(snapshot).laps.size(), 3);
        QVERIFY(FitActivityReader::readFile(snapshot).durationSec > 0);
        if (const QByteArray shot = qgetenv("MT_COURSE_FINISH_SHOT"); !shot.isEmpty())
            dialog->grab().save(QString::fromLocal8Bit(shot));
        clock.restart();
        while (clock.elapsed() < 2500) {
            dialog->PowerDataReceived(1, 900);
            QTest::qWait(100);
        }
        save->click();
        QTRY_VERIFY(!fitReady.isEmpty());
        const QString fitPath = fitReady.first().at(0).toString();
        auto cleanup = qScopeGuard([&] {
            QFile::remove(fitPath);
            QFile::remove(CourseRideSummary::pathFor(fitPath));
        });

        QCOMPARE(FitActivityDetailReader::readFile(fitPath).laps.size(), 4);
        const auto splits = CourseRideSummary::load(CourseRideSummary::pathFor(fitPath));
        QVERIFY(splits.has_value());
        QCOMPARE(splits->courseId, QStringLiteral("test-block"));
        QCOMPARE(splits->lapSeconds.size(), 3);
        QVERIFY(splits->finishSec.has_value());
        double laps = 0.0;
        for (double seconds : splits->lapSeconds)
            laps += seconds;
        QVERIFY(qAbs(laps - *splits->finishSec) < 0.01);
        QTRY_VERIFY(dialog->findChild<CourseSummaryWidget *>() != nullptr);
        if (const QByteArray shot = qgetenv("MT_COURSE_SPLITS_SHOT"); !shot.isEmpty())
            dialog->grab().save(QString::fromLocal8Bit(shot));
        delete dialog;
    }

    // Joining friends half way round: beside them once you pedal, the distance you rode in the file, and your
    // best on the course untouched however soon you reach the line.
    void joiningLate_savesTheRideAndNoCourseBest()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        QTemporaryDir records;
        CourseRecords::setDirectoryForTesting(records.path());
        const auto restore = qScopeGuard([] { CourseRecords::setDirectoryForTesting(QString()); });
        const auto course = RaceCourse::fromJson(R"({"id": "test-block", "name": "Test block", "place": "Montreal", "loop": true,
            "laps": 3, "points": [[0, 45.50000, -73.60000, 50], [12.5, 45.50011, -73.60000, 50],
            [25, 45.50011, -73.59984, 50], [37.5, 45.50000, -73.59984, 50], [50, 45.50000, -73.60000, 50]]})");
        QVERIFY(course.has_value());
        CourseRecords mine = CourseRecords::load(course->id());
        QVERIFY(mine.offerRide({4000.0, QDateTime::currentDateTime(), course->lapDistanceM(), {0.0f}, course->laps()}));
        QVERIFY(mine.save());

        QWebSocketServer relay(QStringLiteral("relay"), QWebSocketServer::NonSecureMode);
        QVERIFY(relay.listen(QHostAddress::LocalHost));
        QWebSocket *toApp = nullptr;
        QList<QJsonObject> sent;
        const auto say = [&toApp](const QJsonObject &message) {
            toApp->sendTextMessage(QString::fromUtf8(QJsonDocument(message).toJson(QJsonDocument::Compact)));
        };
        QTimer julie;
        connect(&julie, &QTimer::timeout, this, [&say]() {
            say({{"type", "tel"}, {"id", "r1"}, {"t", 600}, {"st", "riding"}, {"p", 200}, {"d", 70.0}, {"v", 0.0}, {"x", 0.5},
                 {"at", static_cast<double>(QDateTime::currentMSecsSinceEpoch())}});
        });
        connect(&relay, &QWebSocketServer::newConnection, this, [&]() {
            toApp = relay.nextPendingConnection();
            connect(toApp, &QWebSocket::textMessageReceived, this, [&sent, &say](const QString &text) {
                const QJsonObject message = QJsonDocument::fromJson(text.toUtf8()).object();
                if (message.value(QLatin1String("type")) == QLatin1String("tel"))
                    sent.append(message);
                else if (message.value(QLatin1String("type")) == QLatin1String("ping"))
                    say({{"type", "pong"}, {"t0", message.value(QLatin1String("t0"))}, {"serverMs", static_cast<double>(QDateTime::currentMSecsSinceEpoch())}});
            });
            const auto now = static_cast<double>(QDateTime::currentMSecsSinceEpoch());
            say({{"type", "welcome"}, {"code", "7KQ2"}, {"you", "r2"}, {"token", "t"}, {"host", false}, {"serverMs", now}, {"startAt", now - 600000}});
            say({{"type", "roster"}, {"hostId", "r1"}, {"riders", QJsonArray{QJsonObject{{"id", "r1"}, {"name", "Julie"}, {"host", true}, {"ready", true}},
                                                                             QJsonObject{{"id", "r2"}, {"name", "Me"}, {"ready", true}}}}});
            julie.start(1000);
        });
        GroupSession session(QUrl(QStringLiteral("ws://127.0.0.1:%1").arg(relay.serverPort())));
        session.joinRoom(QStringLiteral("7KQ2"), QStringLiteral("Me"));
        QTRY_COMPARE(session.roster().size(), 2);

        const std::unique_ptr<WorkoutDialog> dialog(new WorkoutDialog(freeRide(), QList<Radio>(), nullptr));
        dialog->setRace(*course, RaceBot::FieldSettings{0, 1.0, 1.0});
        dialog->setGroupSession(&session, false);
        QSignalSpy fitReady(dialog.get(), SIGNAL(fitFileReady(QString,QString,QString)));
        dialog->show();
        ride(dialog.get(), 0, 1000);
        QVERIFY(!dialog->race()->joinedLate());   // everyone's place is still coming in
        auto *view = dialog->findChild<RaceView *>();
        QVERIFY(view && view->courseLoading());   // and the loading card stays, no empty start line
        QTRY_VERIFY_WITH_TIMEOUT(dialog->race()->joinedLate(), 5000);   // without a pedal stroke
        QVERIFY(!view->courseLoading());
        QVERIFY2(std::abs(dialog->race()->joinedAtM() - 67.5) < 0.5, qPrintable(QString::number(dialog->race()->joinedAtM())));
        QElapsedTimer clock;
        clock.start();
        while (!dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide")) && clock.elapsed() < 60000)
            ride(dialog.get(), 900, 100);
        auto *save = dialog->findChild<QPushButton *>(QStringLiteral("btnSaveRide"));
        QVERIFY2(save, "the ride never reached the finish");
        ride(dialog.get(), 900, 1500);

        const CourseRecords after = CourseRecords::load(course->id());
        QCOMPARE(after.rides().size(), 1);
        QCOMPARE(after.rides().cbegin()->seconds, 4000.0);
        QVERIFY(!sent.isEmpty());
        for (const QJsonObject &message : std::as_const(sent))
            QVERIFY(message.value(QLatin1String("late")).toBool());
        // To an app from before this, the time since the room's start: never the first place.
        QCOMPARE(sent.constLast().value(QLatin1String("st")).toString(), QStringLiteral("done"));
        QVERIFY(sent.constLast().value(QLatin1String("t")).toDouble() > 600.0);

        save->click();
        QTRY_VERIFY(!fitReady.isEmpty());
        const QString fitPath = fitReady.first().at(0).toString();
        const auto cleanup = qScopeGuard([&] {
            QFile::remove(fitPath);
            QFile::remove(CourseRideSummary::pathFor(fitPath));
        });
        const double riddenM = FitActivityReader::readFile(fitPath).totalDistanceKm * 1000.0;
        QVERIFY2(riddenM > 60.0 && riddenM < 100.0, qPrintable(QStringLiteral("%1 m in the file").arg(riddenM)));
        const auto splits = CourseRideSummary::load(CourseRideSummary::pathFor(fitPath));
        QVERIFY(!splits || (!splits->finishSec && splits->lapSeconds.isEmpty()));
    }

    // Past the finish of a point-to-point road, "Keep riding" turns you round:
    // you roll back the way you came, still recording, and End ride saves it
    // all.
    void courseFinish_everyoneRidesOnAndTurnsRound()
    {
        m_account->start_trigger = 3;
        m_account->isOffline = true;
        m_account->display_video = 0;
        // 80 m up a street, gently uphill.
        const QByteArray json = R"({"id": "test-street", "name": "Test street", "place": "A -> B", "loop": false,
            "points": [[0, 45.50000, -73.60000, 50], [40, 45.50036, -73.60000, 51], [80, 45.50072, -73.60000, 52]]})";
        const auto course = RaceCourse::fromJson(json);
        QVERIFY(course.has_value());
        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        dialog->setRace(*course, RaceBot::FieldSettings{3, 1.0, 1.0});
        QSignalSpy fitReady(dialog, SIGNAL(fitFileReady(QString,QString,QString)));
        dialog->show();
        dialog->start_or_pause_workout();
        QElapsedTimer clock;
        clock.start();
        while (!dialog->findChild<QPushButton *>(QStringLiteral("btnKeepRiding")) && clock.elapsed() < 60000) {
            dialog->PowerDataReceived(1, 900);
            QTest::qWait(100);
        }
        QVERIFY2(dialog->findChild<QPushButton *>(QStringLiteral("btnKeepRiding")), "the ride never reached the finish");
        QVERIFY(fitReady.isEmpty());
        // Nobody stops at the line: you ride on at once with the bots, your
        // result kept, behind the summary until "Keep riding" folds it away.
        QVERIFY(!dialog->race()->youFinished());
        QCOMPARE(dialog->race()->riders().size(), 4);
        QVERIFY(dialog->race()->resultSec(0).has_value());
        auto *keepRiding = dialog->findChild<QPushButton *>(QStringLiteral("btnKeepRiding"));
        QVERIFY(keepRiding->isVisible());
        keepRiding->click();
        QVERIFY(!keepRiding->isVisible());
        auto *summaryTab = dialog->findChild<QPushButton *>(QStringLiteral("btnSummaryTab"));
        QVERIFY(summaryTab && summaryTab->isVisible());
        const double finishM = dialog->race()->finishLineM();
        clock.restart();
        while (dialog->race()->you().distanceM < finishM + 60.0 && clock.elapsed() < 30000) {
            dialog->PowerDataReceived(1, 900);
            QTest::qWait(100);
        }
        const double rodeOnM = dialog->race()->you().distanceM;
        QVERIFY2(rodeOnM >= finishM + 60.0, qPrintable(QString::number(rodeOnM - finishM)));
        // Straight round onto the way down (past the turn at once): back down
        // the street, south of the line and downhill.
        QVERIFY(dialog->race()->course().pointAt(rodeOnM).latitude < course->points().constLast().latitude - 0.0002);
        QVERIFY(dialog->race()->course().gradeAt(rodeOnM) < 0.0);
        QVERIFY(fitReady.isEmpty());

        // Riding on, the ride time keeps counting and the start button ends the ride.
        auto *elapsed = dialog->findChild<QLabel *>(QStringLiteral("label_timeElapsed"));
        QVERIFY(elapsed);
        const QString elapsedBefore = elapsed->text();
        QTRY_VERIFY_WITH_TIMEOUT(elapsed->text() != elapsedBefore, 3000);
        auto *finishExit = dialog->findChild<QPushButton *>(QStringLiteral("pushButton_start"));
        QVERIFY(finishExit);
        QCOMPARE(finishExit->text(), QStringLiteral("End ride"));
        auto *view = dialog->findChild<RaceView *>();
        QCOMPARE(finishExit->isVisible(), !view->topBarShown());
        if (view->topBarShown()) {
            QCOMPARE(view->topBar().start, RaceView::TopBar::Start::FinishExit);
            view->grab();
            QTest::mouseClick(view, Qt::LeftButton, {}, view->topBarButtonRect(RaceView::TopBarButton::Start).center().toPoint());
        } else {
            finishExit->click();
        }
        // Saved with the ride on in it; the window stays on the summary.
        QTRY_COMPARE(fitReady.size(), 1);
        const QString fitPath = fitReady.first().at(0).toString();
        auto cleanup = qScopeGuard([&] {
            QFile::remove(fitPath);
            QFile::remove(CourseRideSummary::pathFor(fitPath));
        });
        const auto detail = FitActivityDetailReader::readFile(fitPath);
        QCOMPARE(detail.laps.size(), 2);
        QVERIFY(dialog->isVisible());
        QCOMPARE(finishExit->text(), QStringLiteral("Close"));
        auto *close = dialog->findChild<QPushButton *>(QStringLiteral("btnCloseRide"));
        QTRY_VERIFY(close && close->isVisible());
        close->click();
        QTRY_VERIFY(!dialog->isVisible());
        QCOMPARE(dialog->result(), int(QDialog::Accepted));
        delete dialog;
    }

    void courseSplits_sayHowItWentAgainstYourBest()
    {
        QCOMPARE(CourseSummaryWidget::verdict(540.0, std::nullopt), QStringLiteral("First time"));
        QVERIFY(CourseSummaryWidget::verdict(540.0, 553.0).startsWith(QStringLiteral("New best!")));
        QVERIFY(CourseSummaryWidget::verdict(540.0, 553.0).contains(QStringLiteral("13 s")));
        QVERIFY(CourseSummaryWidget::verdict(560.0, 553.0).endsWith(QStringLiteral("on your best")));
        QCOMPARE(CourseSummaryWidget::verdict(553.0, 553.0), QStringLiteral("Equals your best"));
        QCOMPARE(CourseSummaryWidget::verdict(552.6, 553.0), QStringLiteral("New best! \u22120.4 s"));
        QCOMPARE(CourseSummaryWidget::verdict(600.0, 553.0), QStringLiteral("+47 s on your best"));
        QVERIFY(CourseSummaryWidget::verdict(560.0, 553.0).contains(QStringLiteral("+7.0 s")));
    }

    // Picking a course shows its preview: the route and the lap's profile,
    // each named climb with your best up it.
    void coursesPage_previewsThePickedCourse()
    {
        QTemporaryDir records;
        CourseRecords::setDirectoryForTesting(records.path());
        auto restore = qScopeGuard([] { CourseRecords::setDirectoryForTesting(QString()); });
        CourseRecords mine = CourseRecords::load(QStringLiteral("mont-royal"));
        const auto montRoyal = RaceCourse::fromFile(QStringLiteral(":/courses/mont-royal.json"));
        QVERIFY(montRoyal.has_value());
        const RaceCourse::NamedClimb &first = montRoyal->climbs().constFirst();
        QVERIFY(mine.offerClimb(first.key, {553.0, QDateTime::currentDateTime(), first.lengthM, {}}));
        QVERIFY(mine.save());

        CoursesPage page;
        page.resize(1100, 760);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        auto *list = page.findChild<QTreeWidget *>(QStringLiteral("coursesList"));
        auto *preview = page.findChild<QWidget *>(QStringLiteral("coursePreview"));
        QVERIFY(list && preview && preview->isVisible());
        for (int row = 0; row < list->topLevelItemCount(); ++row)
            if (list->topLevelItem(row)->text(1).startsWith(QStringLiteral("Mont-Royal")))
                list->setCurrentItem(list->topLevelItem(row));
        QVERIFY(list->currentItem()->text(1).startsWith(QStringLiteral("Mont-Royal")));
        if (const QByteArray shot = qgetenv("MT_COURSES_PAGE_SHOT"); !shot.isEmpty())
            page.grab().save(QString::fromLocal8Bit(shot));
    }

    // Rowing mode lists only the courses on water, cycling only the roads;
    // each keeps its own field, on water at most a boat a lane.
    void coursesPage_listsTheCoursesOfTheSport()
    {
        CoursesPage page;
        page.resize(1100, 760);
        page.findChild<QPushButton *>(QStringLiteral("coursesSolo"))->click();
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        auto *list = page.findChild<QTreeWidget *>(QStringLiteral("coursesList"));
        auto *boats = page.findChild<QSpinBox *>(QStringLiteral("coursesBotCount"));
        QVERIFY(list && boats);
        auto shown = [list]() {
            QStringList names;
            for (int row = 0; row < list->topLevelItemCount(); ++row)
                if (!list->topLevelItem(row)->isHidden())
                    names << list->topLevelItem(row)->text(1);
            return names;
        };
        QVERIFY(!shown().contains(QStringLiteral("Olympic Basin")));
        QVERIFY(shown().size() >= 6);
        const int cyclingBots = boats->value();
        page.setSport(RaceCourse::Sport::Rowing);
        QCOMPARE(shown(), QStringList{QStringLiteral("Olympic Basin")});
        QCOMPARE(list->currentItem()->text(1), QStringLiteral("Olympic Basin"));
        QCOMPARE(boats->maximum(), RaceSimulation::kMaxLanes - 1);
        QVERIFY(boats->value() <= boats->maximum());
        // The search finds rowing courses only while rowing.
        page.findChild<QLineEdit *>(QStringLiteral("coursesSearch"))->setText(QStringLiteral("Ventoux"));
        QVERIFY(shown().isEmpty());
        page.findChild<QLineEdit *>(QStringLiteral("coursesSearch"))->clear();
        page.setSport(RaceCourse::Sport::Cycling);
        QVERIFY(!shown().contains(QStringLiteral("Olympic Basin")));
        QCOMPARE(boats->value(), cyclingBots);
    }

    // A loop's laps picked in its row: its length follows, the choice is
    // kept, and the ride starts with that many laps.
    void coursesPage_lapsPickedInTheRow()
    {
        CoursesPage page;
        page.resize(1100, 760);
        page.show();
        QVERIFY(QTest::qWaitForWindowExposed(&page));
        auto *list = page.findChild<QTreeWidget *>(QStringLiteral("coursesList"));
        auto *laps = page.findChild<QComboBox *>(QStringLiteral("coursesLaps_central-park"));
        QVERIFY(list && laps);
        QVERIFY(!page.findChild<QComboBox *>(QStringLiteral("coursesLaps_alpe-dhuez")));
        QTreeWidgetItem *park = nullptr;
        for (int row = 0; row < list->topLevelItemCount(); ++row)
            if (list->itemWidget(list->topLevelItem(row), 2) == laps->parentWidget())
                park = list->topLevelItem(row);
        QVERIFY(park);
        const double oneLapKm = park->text(3).toDouble() / laps->currentData().toInt();
        laps->setCurrentIndex(4);
        QVERIFY(std::abs(park->text(3).toDouble() - 5 * oneLapKm) < 0.3);
        std::optional<RaceCourse> asked;
        connect(&page, &CoursesPage::rideRequested, &page, [&asked](const RaceCourse &course, const RaceBot::FieldSettings &) { asked = course; });
        emit list->itemActivated(park, 1);
        QVERIFY(asked.has_value());
        QCOMPARE(asked->laps(), 5);
        CoursesPage again;
        QCOMPARE(again.findChild<QComboBox *>(QStringLiteral("coursesLaps_central-park"))->currentData().toInt(), 5);
    }

    // A sprint: 50 bots, you at 900 W, the view redrawn every 40 ms tick.
    // Each frame (one race step plus one full redraw) must stay well inside
    // the 40 ms budget, or the race would stutter right when it matters.
    void raceView_keepsUpWithASprint()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course.has_value());
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, 8.0, 0.30);
        for (const RaceBot &bot : RaceBot::field({RaceBot::kMaxBots, 2.2, 4.0}, 9))
            race.addBot(bot);
        for (int tick = 0; tick < 4 * 600; ++tick) {   // ten minutes in, the bunch has formed
            race.setYourPower(kThreeWattsPerKg);
            race.step(0.25);
        }
        // Your best ride up the climb a few metres up the road: its glow is drawn each frame too.
        const RaceCourse::NamedClimb &climb = course->climbs().constFirst();
        const std::optional<RaceSimulation::OnClimb> on = race.onClimb();
        QVERIFY(on);
        QVector<float> ghostTrack;
        for (int second = 0; second <= static_cast<int>(race.elapsedSec() - on->startedAtSec) + 60; ++second)
            ghostTrack.append(static_cast<float>(std::min(climb.lengthM, 6.0 + second * 2.5)));
        race.setClimbGhost(climb.key, RaceGhost(ghostTrack, ghostTrack.size() - 1.0, climb.lengthM));
        QVERIFY(race.ghostDistanceM());
        RaceView view(&race);
        view.resize(1350, 640);
        QImage frame(view.size(), QImage::Format_ARGB32_Premultiplied);

        constexpr int kFrames = 150;
        QElapsedTimer clock;
        clock.start();
        for (int index = 0; index < kFrames; ++index) {
            race.setYourPower(900);
            race.step(0.04);
            view.render(&frame);
        }
        const double frameMs = clock.nsecsElapsed() / 1e6 / kFrames;
        qInfo("sprint with %d bots and a ghost: %.2f ms per frame (budget 40 ms)", RaceBot::kMaxBots, frameMs);
        QVERIFY2(frameMs < 20.0, qPrintable(QStringLiteral("%1 ms per frame").arg(frameMs)));
    }

    // The bottom pane (metric widgets) must open at the height it had when
    // the last workout was closed, not grow back to the default.
    // The bottom pane (metric widgets) opens at the height it had when the
    // last workout was closed, even when the window grows after it opens; a
    // course in between (it has no bottom pane) leaves that height alone.
    void bottomPane_keepsItsHeightAcrossWorkouts_data()
    {
        QTest::addColumn<bool>("courseInBetween");
        QTest::newRow("workout then workout") << false;
        QTest::newRow("workout, course, workout") << true;
    }

    void bottomPane_keepsItsHeightAcrossWorkouts()
    {
        QFETCH(bool, courseInBetween);
        m_account->isOffline = true;
        constexpr int kBottomPx = 130;

        auto *first = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        first->show();
        first->resize(1280, 820);
        QTest::qWait(300);
        auto *splitter = first->findChild<QSplitter *>(QStringLiteral("splitter"));
        QList<int> sizes = splitter->sizes();
        const int total = sizes.at(1) + sizes.at(2) + sizes.at(3);
        sizes[3] = kBottomPx;
        sizes[1] = (total - kBottomPx) / 2;
        sizes[2] = total - kBottomPx - sizes[1];
        splitter->setSizes(sizes);
        QTest::qWait(100);
        const int setTo = splitter->sizes().at(3);
        QMetaObject::invokeMethod(first, "closeWindow");
        delete first;

        if (courseInBetween) {
            const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
            auto *ride = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
            ride->setRace(*course, RaceBot::FieldSettings());
            ride->show();
            QTest::qWait(300);
            QVERIFY(!ride->findChild<QWidget *>(QStringLiteral("widget_allSpeedo"))->isVisible());
            QMetaObject::invokeMethod(ride, "closeWindow");
            delete ride;
        }

        auto *next = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        next->show();
        QTest::qWait(300);
        next->resize(1600, 1100);   // the window manager maximises after it opens
        QTest::qWait(300);
        const int reopened = next->findChild<QSplitter *>(QStringLiteral("splitter"))->sizes().at(3);
        qInfo("bottom pane: closed at %d px, reopened at %d px", setTo, reopened);
        QVERIFY2(std::abs(reopened - setTo) <= 4,
                 qPrintable(QStringLiteral("closed at %1 px, reopened at %2 px").arg(setTo).arg(reopened)));
        delete next;
    }

    // Bots a few centimetres apart in a bunch must not swap places in the
    // standings every frame: a pass between bots needs a clear gap.
    // The top five, then five riders either side of you; the rest folded.
    void standings_showTopFiveAndFiveAroundYou()
    {
        const int rows = RaceView::kMostStandingsRows;
        QVector<int> places = RaceView::standingsPlaces(51, 30, rows);
        const QVector<int> expected{0, 1, 2, 3, 4, -1, 20, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, -1, 15};
        QCOMPARE(places, expected);
        // Near the front: one run from the leader, then the rest folded.
        places = RaceView::standingsPlaces(51, 2, rows);
        QCOMPARE(places.size(), 18);
        QCOMPARE(places.at(15), 15);
        QCOMPARE(places.mid(16), (QVector<int>{-1, 35}));
        // Everyone when they fit.
        QCOMPARE(RaceView::standingsPlaces(12, 11, rows).size(), 12);
        QCOMPARE(RaceView::standingsPlaces(12, 11, rows).constLast(), 11);
    }

    void loading_percentFollowsTheWorldBeingBuilt()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, 8.0, 0.30);
        RaceView view(&race);
        view.setCourseLoading(true);
        QCOMPARE(view.loadedPercent(), 0);
        view.noteLoaded(RaceView::kLoadedGroundPercent);
        view.noteLoaded(5);   // a late report from another thread
        QCOMPARE(view.loadedPercent(), RaceView::kLoadedGroundPercent);
        view.gpuTrees();
        QCOMPARE(view.loadedPercent(), RaceView::kLoadedGrassPercent);
        view.setCourseLoading(false);
        view.setCourseLoading(true);
        QCOMPARE(view.loadedPercent(), 0);
    }

    void loading_linesTakeTurns()
    {
        for (const bool onWater : {false, true}) {
            const QStringList lines = RaceView::loadingLines(onWater);
            const int last = static_cast<int>(lines.size()) - 1;
            QCOMPARE(RaceView::loadingLine(onWater, last, 0), lines.constLast());
            QCOMPARE(RaceView::loadingLine(onWater, last, 2500), lines.constFirst());
        }
    }

    void standings_threeDigitPlacesClearTheName()
    {
        QFont rowFont;
        rowFont.setPointSizeF(rowFont.pointSizeF() * 1.15);
        QFont yourFont = rowFont;
        yourFont.setBold(true);
        const double offset = RaceView::standingsNameOffsetPx(rowFont, 152);
        for (const int place : {100, 128, 152})
            QVERIFY(8.0 + QFontMetricsF(yourFont).horizontalAdvance(QString::number(place)) + 4.0 <= offset);
        QVERIFY(RaceView::standingsNameOffsetPx(rowFont, 52) <= offset);
    }

    void standings_dontFlickerInABunch()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/central-park.json"));
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, 8.0, 0.30);
        for (const RaceBot &bot : RaceBot::field({25, 1.0, 4.0}, 6))
            race.addBot(bot);
        RaceView view(&race);
        view.resize(1350, 640);
        QImage frame(view.size(), QImage::Format_ARGB32_Premultiplied);
        QVector<int> previous;
        int reorders = 0;
        for (int tick = 0; tick < 25 * 120; ++tick) {   // two minutes at 25 frames a second
            race.setYourPower(150);
            race.step(0.04);
            view.render(&frame);
            if (!previous.isEmpty() && view.displayOrder() != previous)
                ++reorders;
            previous = view.displayOrder();
        }
        qInfo("standings changed on %d of %d frames", reorders, 25 * 120);
        QVERIFY2(reorders < 150, qPrintable(QString::number(reorders)));
    }

    // Reported 25 Nov: the rider whose wheel you sat on was ranked behind you.
    void standings_rankTheWheelYouFollowAhead()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, 8.0, 0.30);
        for (const RaceBot &bot : RaceBot::field({25, 1.8, 4.0}, 6))
            race.addBot(bot);
        RaceView view(&race);
        view.resize(1350, 640);
        QImage frame(view.size(), QImage::Format_ARGB32_Premultiplied);
        race.setYourPower(2.3 * kRiderKg);
        int framesOnAWheel = 0;
        int yourPlaceChanges = 0;
        qsizetype previousPlace = -1;
        for (int tick = 0; tick < 25 * 300; ++tick) {
            race.step(0.04);
            view.render(&frame);
            const QVector<int> &order = view.displayOrder();
            const qsizetype yourPlace = order.indexOf(0);
            QCOMPARE(yourPlace + 1, race.yourPosition());
            for (int bot = 1; bot < race.riders().size(); ++bot)
                if (race.riders().at(bot).distanceM > race.you().distanceM)
                    QVERIFY(order.indexOf(bot) < yourPlace);
            framesOnAWheel += race.you().draftingBehind >= 0 ? 1 : 0;
            yourPlaceChanges += previousPlace >= 0 && previousPlace != yourPlace ? 1 : 0;
            previousPlace = yourPlace;
        }
        qInfo("%d frames on a wheel, your place changed %d times in 5 min", framesOnAWheel, yourPlaceChanges);
        QVERIFY(framesOnAWheel > 1000);
        QVERIFY2(yourPlaceChanges < 100, qPrintable(QString::number(yourPlaceChanges)));
    }

    void intervalSummary_leavesTheNextMessageReadable_data()
    {
        QTest::addColumn<bool>("onCourse");
        QTest::newRow("graph") << false;
        QTest::newRow("course") << true;
    }

    // An interval's summary and the next one's message come up together: each
    // in its own place. On a course a lost signal and a low battery, which used
    // to go to the hidden graph and metric cards, are said over the road.
    void intervalSummary_leavesTheNextMessageReadable()
    {
        QFETCH(bool, onCourse);
        m_account->FTP = 250;
        m_account->isOffline = true;
        m_account->display_video = 0;
        m_account->start_trigger = 3;
        m_account->interval_summary_enabled = true;
        m_account->sensor_dropout_enabled = true;
        auto step = [](double share, int seconds, const QString &message) {
            Interval interval;
            interval.setTime(QTime(0, 0, 0).addSecs(seconds));
            interval.setPowerStepType(Interval::FLAT);
            interval.setTargetFTP_start(share);
            interval.setTargetFTP_end(share);
            interval.setTargetFTP_range(5);
            interval.setRightPowerTarget(-1.0);
            interval.setDisplayMsg(message);
            return interval;
        };
        const Workout workout("summary.workout", Workout::USER_MADE,
                              {step(0.85, 11, QStringLiteral("Easy spin")), step(0.95, 480, QStringLiteral("Threshold block"))},
                              "Summary", "MaximumTrainer", "", "Base", Workout::T_THRESHOLD);
        RaceView::assumeRoadDrawnForTesting(true);
        const auto roadBack = qScopeGuard([] { RaceView::assumeRoadDrawnForTesting(false); });
        const auto dialog = std::make_unique<WorkoutDialog>(workout, QList<Radio>(), nullptr);
        if (onCourse) {
            const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
            QVERIFY(course.has_value());
            dialog->setWorkoutCourse(*course, RaceBot::FieldSettings{2, 2.0, 3.0});
        }
        dialog->resize(1350, 800);
        dialog->show();
        QVERIFY(QTest::qWaitForWindowExposed(dialog.get()));
        dialog->start_or_pause_workout();
        ride(dialog.get(), kThreeWattsPerKg, 13500);

        if (!onCourse) {
            const auto *summary = dialog->findChild<QLabel *>(QStringLiteral("labelIntervalSummary"));
            const auto *message = dialog->findChild<QLabel *>(QStringLiteral("labelMsgInterval"));
            QVERIFY(summary && message);
            QVERIFY(summary->isVisible() && message->isVisible());
            QVERIFY2(summary->text().contains(QStringLiteral("SUMMARY · INTERVAL 1 / 2")), qPrintable(summary->text()));
            QCOMPARE(message->text(), QStringLiteral("Threshold block"));
            QVERIFY(!summary->geometry().intersects(message->geometry()));
            return;
        }

        auto *view = dialog->findChild<RaceView *>();
        QVERIFY(view->intervalSummary().title.startsWith(QStringLiteral("SUMMARY · INTERVAL 1 / 2")));
        QVERIFY2(view->intervalSummary().power.startsWith(QStringLiteral("216 W")), qPrintable(view->intervalSummary().power));
        QCOMPARE(view->cue(), QStringLiteral("Threshold block"));
        view->grab();
        QVERIFY(!view->intervalSummaryRect().isEmpty());
        QVERIFY(view->intervalSummaryRect().top() > view->metricCardRect().bottom());
        QVERIFY(view->intervalSummaryRect().bottom() < view->height() * 0.46);   // the message's top

        dialog->batteryStatusReceived(QStringLiteral("Power"), 21);
        QVERIFY(view->notice().isEmpty());
        dialog->batteryStatusReceived(QStringLiteral("Power"), 20);
        QCOMPARE(view->notice(), QStringLiteral("Power sensor battery: 20%"));

        QTRY_VERIFY_WITH_TIMEOUT(view->message().startsWith(QStringLiteral("Sensor signal lost")), 8000);
        dialog->setMessagePlot();   // as a change in the settings does
        QVERIFY(view->message().startsWith(QStringLiteral("Sensor signal lost")));
        ride(dialog.get(), kThreeWattsPerKg, 1500);
        QVERIFY2(view->message().startsWith(QStringLiteral("Signal recovered")), qPrintable(view->message()));
        ride(dialog.get(), kThreeWattsPerKg, 3500);
        QVERIFY2(view->message().isEmpty(), qPrintable(view->message()));
    }

    // 28 Nov: a course started on its own at 20 W with no prompt, because the
    // prompt sits on the workout graph a course hides. Every start trigger
    // (Settings) words it its own way.
    void race_mapShowsHowToStartAndResume_data()
    {
        QTest::addColumn<int>("trigger");
        QTest::addColumn<QString>("start");
        QTest::addColumn<QString>("resume");
        QTest::newRow("pedalling") << 4 << QStringLiteral("Start pedalling to begin")
                                   << QStringLiteral("To resume the course, press Space or the resume button");
        QTest::newRow("button") << 3 << QStringLiteral("To start the course, press Space or the start button")
                                << QStringLiteral("To resume the course, press Space or the resume button");
    }

    void race_mapShowsHowToStartAndResume()
    {
        QFETCH(int, trigger);
        QFETCH(QString, start);
        QFETCH(QString, resume);
        m_account->start_trigger = trigger;
        m_account->distance_in_km = true;
        m_account->display_video = 0;
        m_account->isOffline = true;

        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course.has_value());
        dialog->setRace(*course, RaceBot::FieldSettings());
        auto *view = dialog->findChild<RaceView *>();
        QVERIFY(view);
        QCOMPARE(view->message(), start);
        dialog->rideWithoutSensors();   // nobody can see the rider pedal
        QCOMPARE(view->message(), QStringLiteral("To start the course, press Space or the start button"));

        dialog->start_or_pause_workout();   // start
        QVERIFY(view->message().isEmpty());
        dialog->start_or_pause_workout();   // pause
        QCOMPARE(view->message(), resume);
        dialog->start_or_pause_workout();   // resume
        QVERIFY(view->message().isEmpty());

        m_account->start_trigger = 3;
        delete dialog;
    }

    // "I pedal": steady pedalling starts the ride; a stray reading does not,
    // and coasting never pauses it.
    void startsWhenYouPedal_data()
    {
        QTest::addColumn<bool>("byPower");
        QTest::newRow("cadence") << false;
        QTest::newRow("power") << true;   // a trainer that sends no cadence
    }

    void startsWhenYouPedal()
    {
        QFETCH(bool, byPower);
        m_account->start_trigger = Account::StartByPedalling;
        m_account->display_video = 0;
        m_account->isOffline = true;
        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/mont-royal.json"));
        QVERIFY(course.has_value());
        dialog->setRace(*course, RaceBot::FieldSettings());
        auto *view = dialog->findChild<RaceView *>();
        QVERIFY(view);
        auto reading = [&](int value) {
            if (byPower)
                dialog->PowerDataReceived(1, value);
            else
                dialog->CadenceDataReceived(1, value);
        };
        const QString prompt = view->message();
        QVERIFY(!prompt.isEmpty());
        reading(80);
        QTest::qWait(1200);
        reading(0);
        QTest::qWait(1200);
        reading(80);
        QCOMPARE(view->message(), prompt);
        QTest::qWait(2100);
        reading(80);
        QVERIFY(view->message().isEmpty());   // riding
        reading(0);
        QTest::qWait(2100);
        reading(0);
        QVERIFY(view->message().isEmpty());   // coasting

        m_account->start_trigger = Account::StartByButton;
        delete dialog;
    }

    // The robot's watts follow your FTP until you pick your own; who rides along is kept.
    void coursesPage_keepsWhoRidesAlong()
    {
        namespace Keys = SettingKeys::Courses;
        const QStringList touched{Keys::BotsOn.pathString(), Keys::PaceRider.pathString(), Keys::PaceRiderWatts.pathString(),
                                  Keys::TimeTrial.pathString()};
        QSettings settings;
        for (const QString &key : touched)
            settings.remove(key);
        RaceBot::FieldSettings asked;
        {
            CoursesPage page;
            page.setProfile(250, 72.0, 8.0, 0.30);
            connect(&page, &CoursesPage::rideRequested, &page, [&asked](const RaceCourse &, const RaceBot::FieldSettings &bots) { asked = bots; });
            auto *botsOn = page.findChild<QCheckBox *>(QStringLiteral("coursesBotsOn"));
            auto *pace = page.findChild<QCheckBox *>(QStringLiteral("coursesPaceRider"));
            auto *watts = page.findChild<QSpinBox *>(QStringLiteral("coursesPaceWatts"));
            auto *note = page.findChild<QLabel *>(QStringLiteral("coursesPaceNote"));
            auto *bots = page.findChild<QPushButton *>(QStringLiteral("coursesBots"));
            auto *robot = page.findChild<QPushButton *>(QStringLiteral("coursesRobot"));
            auto *timeTrial = page.findChild<QPushButton *>(QStringLiteral("coursesTimeTrial"));
            auto *start = page.findChild<QPushButton *>(QStringLiteral("coursesStart"));
            QVERIFY(botsOn && pace && watts && note && bots && robot && timeTrial && start);
            QVERIFY(botsOn->isChecked() && !pace->isChecked() && !watts->isEnabled() && !timeTrial->isChecked());
            QVERIFY(bots->isChecked() && !robot->isChecked());
            QCOMPARE(watts->value(), 175);
            page.setProfile(300, 72.0, 8.0, 0.30);
            QCOMPARE(watts->value(), 210);
            pace->setChecked(true);
            QVERIFY(watts->isEnabled() && robot->isChecked());
            watts->setValue(180);
            QCOMPARE(note->text(), QStringLiteral("2.5 W/kg"));
            QVERIFY2(robot->text().contains(QStringLiteral("180 W")), qPrintable(robot->text()));
            page.setProfile(250, 72.0, 8.0, 0.30);
            QCOMPARE(watts->value(), 180);
            botsOn->setChecked(false);
            QVERIFY(!bots->isChecked());
            start->click();
            QCOMPARE(asked.count, 0);
            QCOMPARE(asked.paceRiderWatts, 180);
            QVERIFY(!asked.timeTrial);

            // A time trial is ridden alone.
            botsOn->setChecked(true);
            timeTrial->click();
            QVERIFY(!bots->isEnabled() && !robot->isEnabled());
            start->click();
            QVERIFY(asked.timeTrial);
            QCOMPARE(asked.count, 0);
            QCOMPARE(asked.paceRiderWatts, 0);
            // But never in a workout.
            page.setWorkouts({workoutNamed(QStringLiteral("Steady 20"))}, {});
            page.selectWorkout(0);
            QVERIFY(!timeTrial->isEnabled() && bots->isEnabled() && robot->isEnabled());
            QVERIFY(!page.fieldSettings().timeTrial);
            QVERIFY(page.fieldSettings().count > 0);
        }
        CoursesPage later;
        QVERIFY(later.findChild<QCheckBox *>(QStringLiteral("coursesPaceRider"))->isChecked());
        QCOMPARE(later.findChild<QSpinBox *>(QStringLiteral("coursesPaceWatts"))->value(), 180);
        QVERIFY(later.findChild<QPushButton *>(QStringLiteral("coursesTimeTrial"))->isChecked());
        for (const QString &key : touched)
            settings.remove(key);
    }

    void coursesPage_opensOnTheCourseLastStarted()
    {
        QSettings settings;
        const QString key = SettingKeys::Courses::LastCourse.pathString();
        settings.remove(key);
        QString picked;
        {
            CoursesPage page;
            auto *list = page.findChild<QTreeWidget *>(QStringLiteral("coursesList"));
            QTreeWidgetItem *third = list->topLevelItem(2);
            picked = third->text(1);
            QVERIFY(!third->isHidden() && picked != list->currentItem()->text(1));
            list->setCurrentItem(third);
            page.findChild<QPushButton *>(QStringLiteral("coursesStart"))->click();
        }
        const CoursesPage later;
        QCOMPARE(later.findChild<QTreeWidget *>(QStringLiteral("coursesList"))->currentItem()->text(1), picked);
        settings.remove(key);
    }

    // The column of bests shows the time trials while one is picked.
    void coursesPage_showsTheBestsOfTheRidePicked()
    {
        QTemporaryDir directory;
        CourseRecords::setDirectoryForTesting(directory.path());
        QSettings().remove(SettingKeys::Courses::TimeTrial.pathString());
        {
            CoursesPage page;
            const RaceCourse course = page.courses().constFirst();
            CourseRecords records = CourseRecords::load(course.id());
            QVERIFY(records.offerRide({600.0, QDateTime::currentDateTime(), course.lapDistanceM(), {0.0f}, course.laps()}));
            QVERIFY(records.offerTimeTrial({660.0, QDateTime::currentDateTime(), course.lapDistanceM(), {0.0f}, course.laps()}));
            QVERIFY(records.save());
            page.refreshBests();
            const auto found = page.findChild<QTreeWidget *>(QStringLiteral("coursesList"))->findItems(course.name(), Qt::MatchExactly, 1);
            QCOMPARE(found.size(), 1);
            constexpr int kBestColumn = 6;
            QCOMPARE(found.constFirst()->text(kBestColumn), RaceView::clockText(600.0));
            page.findChild<QPushButton *>(QStringLiteral("coursesTimeTrial"))->click();
            QCOMPARE(found.constFirst()->text(kBestColumn), RaceView::clockText(660.0));
            page.findChild<QPushButton *>(QStringLiteral("coursesFriends"))->click();
            QCOMPARE(found.constFirst()->text(kBestColumn), RaceView::clockText(600.0));
        }
        CourseRecords::setDirectoryForTesting(QString());
    }

    // Your best time up a climb comes back as a ghost the next time you ride
    // the course, and your best finish as the gap to beat; a best ridden on
    // an older version of the road does not.
    void bestRide_comesBackAsAGhost()
    {
        m_account->weight_kg = kRiderKg;
        m_account->display_video = 0;
        m_account->isOffline = true;
        QTemporaryDir directory;
        CourseRecords::setDirectoryForTesting(directory.path());
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/mont-royal.json"));
        QVERIFY(course.has_value());
        const QDateTime when(QDate(2026, 12, 1), QTime(9, 0));
        CourseRecords records = CourseRecords::load(course->id());
        const RaceCourse::NamedClimb &houde = course->climbs().constFirst();
        QCOMPARE(houde.name, QStringLiteral("Camillien-Houde"));
        QVERIFY(records.offerRide({4000.0, when, course->lapDistanceM(), {-3.0f, 2.0f, 9.0f, 17.0f}, course->laps()}));
        QVERIFY(records.offerClimb(houde.key, {500.0, when, houde.lengthM, {0.0f, 3.0f, 7.0f}}));
        QVERIFY(records.save());

        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        dialog->setRace(*course, RaceBot::FieldSettings());
        QVERIFY(dialog->race()->bestRide());
        QCOMPARE(dialog->race()->bestRide()->finishSec(), 4000.0);
        QVERIFY(dialog->race()->hasClimbGhost(houde.key));
        QVERIFY(!dialog->race()->hasClimbGhost(QStringLiteral("Côte Pagnuelo")));
        QVERIFY(!dialog->race()->rideGhostDistanceM());
        delete dialog;

        // A time trial is only held against a time trial: none yet, then its ghost rides.
        RaceBot::FieldSettings timeTrial;
        timeTrial.count = 0;
        timeTrial.timeTrial = true;
        dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        dialog->setRace(*course, timeTrial);
        QVERIFY(!dialog->race()->bestRide());
        delete dialog;
        QVERIFY(records.offerTimeTrial({4200.0, when, course->lapDistanceM(), {-3.0f, 2.0f, 8.0f, 15.0f}, course->laps()}));
        QVERIFY(records.save());
        dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        dialog->setRace(*course, timeTrial);
        QVERIFY(dialog->race()->bestRide());
        QCOMPARE(dialog->race()->bestRide()->finishSec(), 4200.0);
        QVERIFY(dialog->race()->rideGhostDistanceM());
        QCOMPARE(dialog->race()->riders().size(), 1);
        delete dialog;

        // Another version of the road: a new first.
        CourseRecords older = CourseRecords::load(course->id());
        older.offerRide({1.0, when, course->lapDistanceM() + 50.0, {0.0f, 5.0f}});
        older.offerClimb(houde.key, {1.0, when, houde.lengthM + 50.0, {0.0f, 5.0f}});
        QVERIFY(older.save());
        dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        dialog->setRace(*course, RaceBot::FieldSettings());
        QVERIFY(!dialog->race()->bestRide());
        QVERIFY(!dialog->race()->hasClimbGhost(houde.key));
        delete dialog;
        CourseRecords::setDirectoryForTesting(QString());
    }

    // Riders drift across the road, they never jump: at most about a lane a
    // second, easing in without overshooting.
    void laneDrift_isGentleAndArrives()
    {
        double lane = 0.0;
        for (int frame = 0; frame < 400; ++frame) {
            const double next = RaceView::glideLane(lane, 5.0, 0.04);
            QVERIFY2(next - lane <= 0.9 * 0.04 + 1e-9, qPrintable(QString::number(next - lane)));
            QVERIFY(next >= lane && next <= 5.0);
            lane = next;
        }
        QVERIFY2(std::abs(lane - 5.0) < 0.01, qPrintable(QString::number(lane)));
        QCOMPARE(RaceView::glideLane(2.0, 3.0, 0.0), 2.0);   // paused: nobody moves
    }

    // The chase camera through every hairpin of the Alpe, over the climb
    // banners and up to the finish arch, without a slow frame.
    void chaseCamera_ridesAWholeMountainCourse()
    {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course.has_value());
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, 8.0, 0.30);
        for (const RaceBot &bot : RaceBot::field({20, 2.2, 4.0}, 7))
            race.addBot(bot);
        RaceView view(&race);
        view.resize(1350, 640);
        QImage frame(view.size(), QImage::Format_ARGB32_Premultiplied);
        qint64 slowestMs = 0;
        QElapsedTimer clock;
        while (!race.youFinished() && race.elapsedSec() < 3 * 3600) {
            race.setYourPower(6.0 * kRiderKg);
            race.step(2.0);
            clock.start();
            view.render(&frame);
            slowestMs = std::max(slowestMs, clock.elapsed());
        }
        QVERIFY(race.youFinished());
        QVERIFY2(slowestMs < 150, qPrintable(QStringLiteral("%1 ms").arg(slowestMs)));
    }

    // A lap of Longchamp among the mapped street trees, close enough to brush
    // the camera. Tree pictures once cached a scaled copy per pixel height,
    // up to screen-filling sizes, and the app was OOM-killed at 58 GB.
    void raceView_memoryStaysBoundedAlongTheTrees()
    {
        if (residentMb().first < 0)
            QSKIP("needs /proc/self/status");
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/longchamp.json"));
        QVERIFY(course.has_value());
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, 8.0, 0.30);
        for (const RaceBot &bot : RaceBot::field({20, 2.2, 4.0}, 7))
            race.addBot(bot);
        RaceView view(&race);
        view.resize(1350, 640);
        QImage frame(view.size(), QImage::Format_ARGB32_Premultiplied);
        for (int warmUp = 0; warmUp < 10; ++warmUp)
            view.render(&frame);
        QFile clearRefs(QStringLiteral("/proc/self/clear_refs"));
        if (clearRefs.open(QIODevice::WriteOnly))
            clearRefs.write("5");   // restart the peak from here, not from earlier tests
        clearRefs.close();
        const double baselineMb = residentMb().first;
        constexpr double kGrowthBudgetMb = 150.0;
        const double lapM = course->lapDistanceM();
        while (race.you().distanceM < lapM && race.elapsedSec() < 3600) {
            race.setYourPower(4.0 * kRiderKg);
            race.step(1.0);
            view.render(&frame);
            // Checked as it goes, so a leak fails here instead of taking the machine down.
            const double grownMb = residentMb().second - baselineMb;
            QVERIFY2(grownMb < kGrowthBudgetMb,
                     qPrintable(QStringLiteral("grew %1 MB by %2 m into the lap")
                                    .arg(qRound(grownMb))
                                    .arg(qRound(race.you().distanceM))));
        }
        QVERIFY(race.you().distanceM >= lapM);
        const auto [residentAfterMb, peakMb] = residentMb();
        qInfo("race view memory: %.0f MB before the lap, %.0f MB after, %.0f MB peak", baselineMb, residentAfterMb,
              peakMb);
    }

    // With MT_FAST_FORWARD set, ] runs a course faster on simulated sensors
    // (to look it over), [ back; on real sensors or without it, nothing.
    void race_fastForwardsOnlySimulatedRides()
    {
        m_account->weight_kg = kRiderKg;
        m_account->display_video = 0;
        m_account->isOffline = true;
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/milan-sanremo.json"));
        QVERIFY(course.has_value());
        auto distanceRidden = [&](bool simulated, int warpKeys) {
            auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
            dialog->setRace(*course, RaceBot::FieldSettings());
            if (simulated)
                dialog->showSimulatedDataNotice();
            dialog->start_or_pause_workout();
            ride(dialog, kThreeWattsPerKg, 3000);   // off the grid and up to speed
            for (int press = 0; press < warpKeys; ++press)
                QTest::keyClick(dialog, Qt::Key_BracketRight);
            const double from = dialog->race()->you().distanceM;
            ride(dialog, kThreeWattsPerKg, 1500);
            const double ridden = dialog->race()->you().distanceM - from;
            delete dialog;
            return ridden;
        };
        const double hidden = distanceRidden(true, 3);
        qputenv("MT_FAST_FORWARD", "1");
        auto unset = qScopeGuard([]() { qunsetenv("MT_FAST_FORWARD"); });
        const double realTime = distanceRidden(true, 0);
        QVERIFY2(hidden < 1.5 * realTime, qPrintable(QStringLiteral("%1 vs %2").arg(hidden).arg(realTime)));
        QVERIFY2(realTime > 5.0, qPrintable(QString::number(realTime)));
        const double timesEight = distanceRidden(true, 3);
        QVERIFY2(timesEight > 5.0 * realTime, qPrintable(QStringLiteral("%1 vs %2").arg(timesEight).arg(realTime)));
        const double realSensors = distanceRidden(false, 3);
        QVERIFY2(realSensors < 1.5 * realTime, qPrintable(QStringLiteral("%1 vs %2").arg(realSensors).arg(realTime)));
    }

    void race_wattsLockHoldsThePowerAndTakesTheShifts()
    {
        m_account->weight_kg = kRiderKg;
        m_account->FTP = 250;
        m_account->control_trainer_resistance = true;
        m_account->virtual_shifting = true;
        m_account->display_video = 0;
        m_account->isOffline = true;
        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        auto cleanup = qScopeGuard([dialog]() { delete dialog; });
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course.has_value());
        dialog->setRace(*course, RaceBot::FieldSettings());
        auto *view = dialog->findChild<RaceView *>();
        QVERIFY(view);
        // No trainer: nothing to lock.
        dialog->toggleWattsLock();
        QVERIFY(!dialog->wattsLockOn());
        dialog->enableTrainerControl();
        dialog->start_or_pause_workout();
        ride(dialog, kThreeWattsPerKg, 1500);
        QVERIFY(view->gearShown());

        QSignalSpy loads(dialog, &WorkoutDialog::setLoad);
        QSignalSpy slopes(dialog, &WorkoutDialog::setSlope);
        QSignalSpy resistances(dialog, &WorkoutDialog::setResistance);
        dialog->toggleWattsLock();
        QVERIFY(dialog->wattsLockOn());
        QVERIFY(view->wattsLockOn());
        QCOMPARE(dialog->wattsLockWatts(), kThreeWattsPerKg);   // at the power you ride
        QVERIFY(!loads.isEmpty());
        QCOMPARE(loads.last().at(1).toInt(), kThreeWattsPerKg);
        QVERIFY(!view->gearShown());   // no gears while the watts are locked

        // The shift controls (Zwift Click, keys, - / +) move the target a watt.
        dialog->shiftGear(1);
        dialog->shiftGear(1);
        dialog->nudgeWattsLock(-1);
        QCOMPARE(dialog->wattsLockWatts(), kThreeWattsPerKg + 1);
        QTRY_COMPARE(loads.last().at(1).toInt(), kThreeWattsPerKg + 1);
        // Riding on: the trainer gets no gradient nor gear on top of it.
        slopes.clear();
        resistances.clear();
        ride(dialog, kThreeWattsPerKg, 2500);
        QVERIFY(slopes.isEmpty());
        QVERIFY(resistances.isEmpty());

        // Clicking the lock's - on the road view.
        view->grab();   // lays the panel out
        QVERIFY(!view->wattsLockMinusRect().isEmpty());
        QTest::mouseClick(view, Qt::LeftButton, {}, view->wattsLockMinusRect().center().toPoint());
        QCOMPARE(dialog->wattsLockWatts(), kThreeWattsPerKg);

        // Unlocked: back to the gears, the gear shown again; the gear's
        // command goes out at once (resistance level, or its ERG fallback).
        loads.clear();
        resistances.clear();
        slopes.clear();
        QTest::mouseClick(view, Qt::LeftButton, {}, view->wattsLockRect().center().toPoint());
        QVERIFY(!dialog->wattsLockOn());
        QVERIFY(view->gearShown());
        QCOMPARE(loads.size() + resistances.size(), 1);
        QVERIFY(slopes.isEmpty());
        ride(dialog, kThreeWattsPerKg, 1500);
        QVERIFY(loads.size() + resistances.size() > 1);   // the gear rides on
    }

    void race_wattsLockOffGoesBackToTheRoad()
    {
        m_account->weight_kg = kRiderKg;
        m_account->control_trainer_resistance = true;
        m_account->virtual_shifting = false;
        m_account->display_video = 0;
        m_account->isOffline = true;
        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        auto cleanup = qScopeGuard([dialog]() { delete dialog; });
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course.has_value());
        dialog->setRace(*course, RaceBot::FieldSettings());
        dialog->enableTrainerControl();
        dialog->start_or_pause_workout();
        ride(dialog, kThreeWattsPerKg, 3500);
        QSignalSpy loads(dialog, &WorkoutDialog::setLoad);
        QSignalSpy slopes(dialog, &WorkoutDialog::setSlope);
        dialog->toggleWattsLock();
        QCOMPARE(loads.size(), 1);
        QCOMPARE(loads.last().at(1).toInt(), kThreeWattsPerKg);
        ride(dialog, kThreeWattsPerKg, 2500);
        QVERIFY(slopes.isEmpty());   // the road does not take the trainer back while locked
        dialog->toggleWattsLock();
        // At once, the road's gradient (half of it, as on any course ride).
        QCOMPARE(slopes.size(), 1);
        const double grade = course->gradeAt(dialog->race()->you().distanceM) * 100.0;
        QVERIFY2(std::abs(slopes.last().at(1).toDouble() - 0.5 * grade) < 0.5,
                 qPrintable(QStringLiteral("sent %1 %, road %2 %").arg(slopes.last().at(1).toDouble()).arg(grade)));
        ride(dialog, kThreeWattsPerKg, 2500);
        QVERIFY(slopes.size() > 1);
        QCOMPARE(loads.size(), 1);   // and no more ERG
        // Closing the ride while locked lets go of the trainer.
        dialog->toggleWattsLock();
        loads.clear();
        cleanup.dismiss();
        delete dialog;
        QCOMPARE(loads.size(), 1);
        QCOMPARE(loads.last().at(1).toInt(), 0);
    }

    void race_followsPowerAndSteersTheTrainer()
    {
        m_account->weight_kg = kRiderKg;
        m_account->bike_weight_kg = 8;
        m_account->control_trainer_resistance = true;
        m_account->virtual_shifting = false;
        m_account->display_video = 0;
        m_account->isOffline = true;

        auto *dialog = new WorkoutDialog(freeRide(), QList<Radio>(), nullptr);
        QSignalSpy slopes(dialog, &WorkoutDialog::setSlope);
        QSignalSpy loads(dialog, &WorkoutDialog::setLoad);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course.has_value());
        dialog->setRace(*course, RaceBot::FieldSettings());
        QVERIFY(dialog->race());
        QCOMPARE(dialog->race()->riders().size(), 21);
        auto *startButton = dialog->findChild<QPushButton *>(QStringLiteral("pushButton_start"));
        QVERIFY(startButton);
        QCOMPARE(startButton->text(), QStringLiteral("Start Course"));
        auto *title = dialog->findChild<QLabel *>(QStringLiteral("label_nameWorkout"));
        QVERIFY(title);
        QCOMPARE(title->text(), course->name());
        // Lined up in rows behind the start line, you at the back of the grid.
        for (const RaceSimulation::Rider &rider : dialog->race()->riders())
            QVERIFY(rider.distanceM < 0.0 && rider.distanceM >= dialog->race()->you().distanceM);
        const double onTheGrid = dialog->race()->you().distanceM;
        dialog->enableTrainerControl();

        // Warming up: your W/kg and the bots' show, but nothing moves.
        ride(dialog, kThreeWattsPerKg, 600);
        QCOMPARE(dialog->race()->you().distanceM, onTheGrid);
        QCOMPARE(dialog->race()->you().powerW, double(kThreeWattsPerKg));
        for (const RaceSimulation::Rider &rider : dialog->race()->riders())
            QVERIFY2(rider.powerW > 0.0, qPrintable(rider.name));

        dialog->start_or_pause_workout();   // start
        ride(dialog, kThreeWattsPerKg, 3500);
        // Held on the wheels of the row in front for the first seconds: no surging past them off the line.
        const double afterRiding = dialog->race()->you().distanceM - onTheGrid;
        QVERIFY2(afterRiding > 3.0, qPrintable(QString::number(afterRiding)));
        QCOMPARE(dialog->race()->you().powerW, double(kThreeWattsPerKg));

        // The trainer gets the grade under you at half difficulty, never ERG.
        QVERIFY(!slopes.isEmpty());
        QVERIFY(loads.isEmpty());
        const double grade = course->gradeAt(dialog->race()->you().distanceM) * 100.0;
        QVERIFY2(std::abs(slopes.last().at(1).toDouble() - 0.5 * grade) < 0.5,
                 qPrintable(QStringLiteral("sent %1 %, road %2 %").arg(slopes.last().at(1).toDouble()).arg(grade)));

        dialog->start_or_pause_workout();   // pause
        const double atPause = dialog->race()->you().distanceM;
        ride(dialog, kThreeWattsPerKg, 1200);
        QCOMPARE(dialog->race()->you().distanceM, atPause);

        dialog->start_or_pause_workout();   // resume
        ride(dialog, kThreeWattsPerKg, 1200);
        QVERIFY(dialog->race()->you().distanceM > atPause);

        // No power for more than 3 s counts as freewheeling.
        QTest::qWait(3800);
        QCOMPARE(dialog->race()->you().powerW, 0.0);
        delete dialog;
    }
};

void TstWorkoutDialogRace::workoutOnCourse_descriptionNamesTheCourse()
{
    QCOMPARE(WorkoutDialog::describeWorkoutOnCourse(QStringLiteral("Week 2, Ride 3 - one hour of aerobic base."),
                                                    QStringLiteral("Mont Ventoux"), QStringLiteral("Provence, France")),
             QStringLiteral("Week 2, Ride 3 - one hour of aerobic base.\n\nRidden on the Mont Ventoux course (Provence, France)."));
    QCOMPARE(WorkoutDialog::describeWorkoutOnCourse(QString(), QStringLiteral("Longchamp loop"), QString()),
             QStringLiteral("Ridden on the Longchamp loop course."));
}

QTEST_MAIN(TstWorkoutDialogRace)
#include "tst_workout_dialog_race.moc"
