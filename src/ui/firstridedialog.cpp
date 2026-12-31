#include "firstridedialog.h"

#include "app_settings.h"
#include "setting_keys.h"
#include "sidebaricons.h"
#include "usage_stats.h"

#include <QCommandLinkButton>
#include <QLabel>
#include <QSettings>
#include <QVBoxLayout>

namespace {
QVBoxLayout *questionLayout(QDialog *dialog, const QString &question)
{
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(10);
    auto *heading = new QLabel(question, dialog);
    heading->setStyleSheet(QStringLiteral("font-size: 20px; font-weight: bold;"));
    layout->addWidget(heading);
    layout->addSpacing(6);
    return layout;
}

QCommandLinkButton *addChoice(QDialog *dialog, const char *name, const QIcon &icon, const QString &title, const QString &description)
{
    auto *choice = new QCommandLinkButton(title, description, dialog);
    choice->setObjectName(QLatin1String(name));
    choice->setIcon(icon);
    choice->setIconSize(QSize(32, 32));
    choice->setMinimumWidth(460);
    dialog->layout()->addWidget(choice);
    return choice;
}
} // namespace

bool FirstRideDialog::wanted(bool sensorsPaired, bool ridesSaved)
{
    return !sensorsPaired && !ridesSaved && !AppSettings::read(QSettings(), SettingKeys::Account::FirstRideAsked);
}

FirstRideDialog::FirstRideDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("firstRideDialog"));
    setWindowTitle(tr("Welcome to MaximumTrainer"));
    questionLayout(this, tr("What would you like to do first?"));
    auto *pair = addChoice(this, "firstRidePair", SidebarIcons::devices(), tr("Pair my trainer"),
                           tr("Turn it on, pedal a little, and find it on the Devices page."));
    auto *tryRide = addChoice(this, "firstRideTry", QIcon(QStringLiteral(":/image/icon/play")), tr("Try it without a trainer"),
                              tr("Sit back: the app pedals for you by a snowy lake in Canada."));
    auto *look = addChoice(this, "firstRideLook", SidebarIcons::workout(), tr("Look around"),
                           tr("See the workouts and courses. Pair your trainer later in Devices."));
    pair->setDefault(true);

    connect(pair, &QPushButton::clicked, this, [this]() {
        UsageStats::note(UsageStats::Each::FirstPair);
        accept();
        emit pairRequested();
    });
    connect(tryRide, &QPushButton::clicked, this, [this]() {
        UsageStats::note(UsageStats::Each::FirstTry);
        accept();
        emit tryRequested();
    });
    connect(look, &QPushButton::clicked, this, &QDialog::reject);
    connect(this, &QDialog::rejected, this, []() { UsageStats::note(UsageStats::Each::FirstLook); });
    connect(this, &QDialog::finished, this, []() { AppSettings::write(SettingKeys::Account::FirstRideAsked, true); });
}

NoSensorsDialog::NoSensorsDialog(bool rowing, QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("noSensorsDialog"));
    setWindowTitle(rowing ? tr("No rower paired") : tr("No trainer paired"));
    questionLayout(this, rowing ? tr("Your rower isn't paired yet") : tr("Your trainer isn't paired yet"));
    auto *pair = addChoice(this, "noSensorsPair", SidebarIcons::devices(), rowing ? tr("Pair my rower") : tr("Pair my trainer"),
                           tr("On the Devices page. You only do it once."));
    auto *tryRide = addChoice(this, "noSensorsTry", QIcon(QStringLiteral(":/image/icon/play")),
                              rowing ? tr("Try it without a rower") : tr("Try it without a trainer"),
                              rowing ? tr("The app rows for you, this time only.") : tr("The app pedals for you, this time only."));
    auto *start = addChoice(this, "noSensorsStart", SidebarIcons::workout(), tr("Start anyway"),
                            tr("Follow the workout without any sensor."));
    pair->setDefault(true);
    connect(pair, &QPushButton::clicked, this, [this]() { done(Pair); });
    connect(tryRide, &QPushButton::clicked, this, [this]() { done(TryWithout); });
    connect(start, &QPushButton::clicked, this, [this]() { done(StartAnyway); });
}

TrialOverDialog::TrialOverDialog(bool rowing, QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("trialOverDialog"));
    setWindowTitle(tr("Leave the ride"));
    questionLayout(this, rowing ? tr("Ready to row it yourself?") : tr("Ready to ride it yourself?"));
    auto *pair = addChoice(this, "trialOverPair", SidebarIcons::devices(), rowing ? tr("Pair my rower") : tr("Pair my trainer"),
                           tr("On the Devices page. You only do it once."));
    auto *keep = addChoice(this, "trialOverKeep", QIcon(QStringLiteral(":/image/icon/play")), tr("Keep watching"), tr("Back to the ride."));
    auto *leave = addChoice(this, "trialOverLeave", SidebarIcons::workout(), tr("Leave"), tr("This ride isn't saved."));
    pair->setDefault(true);
    connect(pair, &QPushButton::clicked, this, [this]() { done(Pair); });
    connect(keep, &QPushButton::clicked, this, [this]() { done(KeepWatching); });
    connect(leave, &QPushButton::clicked, this, [this]() { done(Leave); });
}
