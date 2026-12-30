#include "firstridedialog.h"

#include "app_settings.h"
#include "setting_keys.h"
#include "sidebaricons.h"
#include "usage_stats.h"

#include <QCommandLinkButton>
#include <QLabel>
#include <QSettings>
#include <QVBoxLayout>

bool FirstRideDialog::wanted(bool sensorsPaired, bool ridesSaved)
{
    return !sensorsPaired && !ridesSaved && !AppSettings::read(QSettings(), SettingKeys::Account::FirstRideAsked);
}

FirstRideDialog::FirstRideDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("firstRideDialog"));
    setWindowTitle(tr("Welcome to MaximumTrainer"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(28, 24, 28, 24);
    layout->setSpacing(10);
    auto *heading = new QLabel(tr("What would you like to do first?"), this);
    heading->setStyleSheet(QStringLiteral("font-size: 20px; font-weight: bold;"));
    layout->addWidget(heading);
    layout->addSpacing(6);

    auto addChoice = [this, layout](const char *name, const QIcon &icon, const QString &title, const QString &description) {
        auto *choice = new QCommandLinkButton(title, description, this);
        choice->setObjectName(QLatin1String(name));
        choice->setIcon(icon);
        choice->setIconSize(QSize(32, 32));
        choice->setMinimumWidth(460);
        layout->addWidget(choice);
        return choice;
    };
    auto *pair = addChoice("firstRidePair", SidebarIcons::devices(), tr("Pair my trainer"),
                           tr("Turn it on, pedal a little, and find it on the Devices page."));
    auto *tryRide = addChoice("firstRideTry", QIcon(QStringLiteral(":/image/icon/play")), tr("Try it without a trainer"),
                              tr("Sit back: the app pedals for you by a snowy lake in Canada."));
    auto *look = addChoice("firstRideLook", SidebarIcons::workout(), tr("Look around"),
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
