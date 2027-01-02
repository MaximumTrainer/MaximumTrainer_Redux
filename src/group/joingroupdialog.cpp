#include "joingroupdialog.h"
#include "setting_keys.h"

#include "groupworkoutcodec.h"
#include "countryflags.h"
#include "ridersettings.h"
#include "usage_stats.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

using namespace GroupProtocol;

JoinGroupDialog::JoinGroupDialog(const QUrl &relayBaseUrl, const QString &name, bool askName, QWidget *parent)
    : QDialog(parent), m_relayBaseUrl(relayBaseUrl), m_askName(askName)
{
    setWindowTitle(tr("Join friends"));
    setAttribute(Qt::WA_DeleteOnClose);

    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("Enter the room code the host shared with you."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *form = new QFormLayout();
    m_codeEdit = new QLineEdit(this);
    m_codeEdit->setPlaceholderText(QStringLiteral("7KQ2"));
    m_codeEdit->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("[A-Za-z0-9-]{0,8}")), m_codeEdit));
    m_nameEdit = new QLineEdit(name, this);
    m_nameEdit->setMaxLength(24);
    form->addRow(tr("Room code"), m_codeEdit);
    form->addRow(tr("Your name"), m_nameEdit);
    form->setRowVisible(m_nameEdit, askName);
    layout->addLayout(form);

    m_statusLabel = new QLabel(this);
    m_statusLabel->setWordWrap(true);
    layout->addWidget(m_statusLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_joinButton = buttons->addButton(tr("Join"), QDialogButtonBox::AcceptRole);
    m_joinButton->setDefault(true);
    // Joining disables the inputs and focus lands on Cancel; as an auto-default
    // button it would then take the Enter press that started the join.
    buttons->button(QDialogButtonBox::Cancel)->setAutoDefault(false);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_joinButton, &QPushButton::clicked, this, &JoinGroupDialog::join);
    m_codeEdit->setFocus();
}

JoinGroupDialog::~JoinGroupDialog() {
    // Still ours only if the join never completed.
    if (m_session) {
        m_session->leave();
        m_session->deleteLater();
    }
}

void JoinGroupDialog::join() {
    const QString code = normalizeRoomCode(m_codeEdit->text());
    if (code.isEmpty()) {
        showError(tr("That doesn't look like a room code. It has 4 letters or digits, like 7KQ2."));
        return;
    }
    const QString name = m_nameEdit->text().trimmed();
    if (name.isEmpty()) {
        showError(tr("Enter the name the other riders will see."));
        return;
    }
    if (m_askName)
        AppSettings::write(SettingKeys::Courses::GroupName, name);

    if (m_session) m_session->deleteLater();
    m_session = new GroupSession(m_relayBaseUrl, this);
    setBusy(true, tr("Connecting…"));

    connect(m_session, &GroupSession::joined, this, [this] {
        setBusy(true, tr("Joined. Waiting for the host's ride…"));
    });
    connect(m_session, &GroupSession::relayError, this, [this](const QString &errorCode) {
        // A wrong code or a full room is no fault of the server's.
        if (errorCode != QLatin1String("room_not_found") && errorCode != QLatin1String("room_full"))
            UsageStats::note(UsageStats::Each::GroupFailed);
        showError(describeRelayError(errorCode));
    });
    connect(m_session, &GroupSession::workoutReceived, this, [this](const SharedWorkout &sharedWorkout) {
        const std::optional<Workout> workout = GroupWorkoutCodec::decode(sharedWorkout);
        if (!workout && !sharedWorkout.isFreeRide()) {
            showError(tr("The host's workout could not be read."));
            return;
        }
        std::optional<RaceCourse> course;
        if (const QString why = whyNot(sharedWorkout, m_rowing, &course); !why.isEmpty()) {
            showError(why);
            return;
        }
        UsageStats::note(UsageStats::Each::GroupJoin);
        GroupSession *session = m_session;
        session->setParent(nullptr);
        session->disconnect(this);
        m_session = nullptr;
        emit workoutReady(session, workout, *course, sharedWorkout.keepTogether);
        accept();
    });

    m_session->setLook(RiderSettings::yourShape().toWire());
    m_session->setFlag(CountryFlags::yours());
    m_session->joinRoom(code, name);
}

QString JoinGroupDialog::whyNot(const SharedWorkout &shared, bool rowing, std::optional<RaceCourse> *course) {
    if (shared.courseId.isEmpty())
        return tr("The host has an older MaximumTrainer. You all need the latest version to ride together.");
    *course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(shared.courseId));
    if (!*course)
        return tr("This room is on a course your version does not have. Please update MaximumTrainer.");
    if ((*course)->onWater() != rowing)
        return rowing ? tr("This room is for cycling. Turn Rowing mode off to join it.")
                      : tr("This room is for rowing. Turn Rowing mode on to join it.");
    return {};
}

void JoinGroupDialog::showError(const QString &message) {
    if (m_session) {
        m_session->disconnect(this);
        m_session->leave();
        m_session->deleteLater();
        m_session = nullptr;
    }
    setBusy(false, message);
}

void JoinGroupDialog::setBusy(bool busy, const QString &status) {
    m_statusLabel->setText(status);
    m_joinButton->setEnabled(!busy);
    m_codeEdit->setEnabled(!busy);
    m_nameEdit->setEnabled(!busy);
}

QString JoinGroupDialog::describeRelayError(const QString &errorCode) {
    if (errorCode == QLatin1String("room_not_found"))
        return tr("No room with that code. Check the code with the host.");
    if (errorCode == QLatin1String("room_full"))
        return tr("That room is full (%1 riders).").arg(kMaxRiders);
    if (errorCode == QLatin1String("protocol_mismatch"))
        return tr("The group server needs a newer MaximumTrainer. Please update.");
    if (errorCode == QLatin1String("relay_unreachable"))
        return tr("Could not reach the group server. Check your internet connection.");
    return tr("The group server refused to join (%1).").arg(errorCode);
}
