#include "hostgroupdialog.h"
#include "setting_keys.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

HostGroupDialog::HostGroupDialog(const QString &workoutName, const QString &courseName, const QString &name, bool askName, QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("hostGroupDialog"));
    setWindowTitle(tr("Ride with friends"));
    setAttribute(Qt::WA_DeleteOnClose);

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout();
    m_name = new QLineEdit(name, this);
    m_name->setObjectName(QStringLiteral("hostGroupName"));
    m_name->setMaxLength(24);
    const bool freeRide = workoutName.isEmpty();
    form->addRow(tr("Workout"), new QLabel(freeRide ? tr("None: free ride") : workoutName, this));
    form->addRow(tr("Course"), new QLabel(courseName, this));
    form->addRow(tr("Your name"), m_name);
    form->setRowVisible(m_name, askName);
    layout->addLayout(form);

    m_keepTogether = new QCheckBox(tr("Keep the group together"), this);
    m_keepTogether->setObjectName(QStringLiteral("hostGroupKeepTogether"));
    m_keepTogether->setChecked(!freeRide);
    m_keepTogether->setVisible(!freeRide);
    layout->addWidget(m_keepTogether);
    auto *note = new QLabel(freeRide
        ? tr("Just you and your friends, no bots. Everyone rides to the finish at their own pace, and you can draft each other. "
             "Everyone needs the latest version.")
        : tr("Just you and your friends, no bots. Everyone rides at their own targets. Together, you stay side by side on the road whatever your watts. "
                               "Off, each rider is where their own distance puts them."), this);
    note->setWordWrap(true);
    layout->addWidget(note);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton *open = buttons->addButton(tr("Open room"), QDialogButtonBox::AcceptRole);
    open->setObjectName(QStringLiteral("hostGroupOpen"));
    open->setDefault(true);
    open->setEnabled(!name.trimmed().isEmpty());
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_name, &QLineEdit::textChanged, open, [open](const QString &typed) { open->setEnabled(!typed.trimmed().isEmpty()); });
    connect(buttons, &QDialogButtonBox::accepted, this, [this, askName]() {
        if (askName)
            AppSettings::write(SettingKeys::Courses::GroupName, m_name->text().trimmed());
        emit roomRequested(m_name->text().trimmed(), m_keepTogether->isChecked());
        accept();
    });
}
