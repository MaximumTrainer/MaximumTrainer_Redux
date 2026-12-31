#include "sensorswidget.h"

#include <QScopeGuard>

#include <QVBoxLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QCheckBox>
#include <QSpinBox>
#include <QApplication>

#include "account.h"

#ifndef GC_WASM_BUILD
#include "btle_sensor_store.h"
#include "btle_scanner_dialog.h"
#endif

SensorsWidget::SensorsWidget(QWidget *parent)
    : QWidget(parent)
{
    m_account = qApp->property("Account").value<Account*>();

    // Paint the page with the palette's Window colour. The light stylesheet only
    // backgrounds a few named widgets and trusts the palette elsewhere, so without
    // this the MainWindow chrome gradient shows through this page in light mode.
    setAutoFillBackground(true);
    buildUi();
    reload();
}

void SensorsWidget::addSimulatedSensorsGroup(QVBoxLayout *layout)
{
    QGroupBox *simulatedGroup = new QGroupBox(tr("Simulated Sensors"), this);
    QVBoxLayout *simulatedLayout = new QVBoxLayout(simulatedGroup);
    simulatedLayout->setSpacing(4);
    m_simulatedSensorsCheck = new QCheckBox(tr("Use simulated sensors (power, heart rate, cadence, and a 2nd power meter)"), simulatedGroup);
    m_simulatedSensorsCheck->setObjectName(QStringLiteral("checkSimulatedSensors"));
    connect(m_simulatedSensorsCheck, &QCheckBox::toggled, this, &SensorsWidget::onSimulatedSensorsToggled);
    simulatedLayout->addWidget(m_simulatedSensorsCheck);
    QLabel *simulatedHint = new QLabel(
        tr("Try the app without hardware: workouts run on generated data and no Bluetooth device is connected."),
        simulatedGroup);
    simulatedHint->setWordWrap(true);
    simulatedHint->setStyleSheet(QStringLiteral("color: #777; font-size: 11px;"));
    simulatedLayout->addWidget(simulatedHint);
    layout->addWidget(simulatedGroup);
}

void SensorsWidget::buildUi()
{
    QVBoxLayout *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(16, 16, 16, 16);
    mainLayout->setSpacing(12);

    QLabel *title = new QLabel(tr("Devices"), this);
    QFont titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 3);
    titleFont.setBold(true);
    title->setFont(titleFont);
    mainLayout->addWidget(title);

#ifdef GC_WASM_BUILD
    QLabel *unavailable = new QLabel(
        tr("Bluetooth sensor pairing is not available in the web version."), this);
    unavailable->setWordWrap(true);
    unavailable->setStyleSheet(QStringLiteral("color: #777;"));
    mainLayout->addWidget(unavailable);
    addSimulatedSensorsGroup(mainLayout);
    mainLayout->addStretch();
    return;
#else
    // The trainer (or rower) is all most riders need: on its own, first.
    m_machineGroup = new QGroupBox(this);
    m_machineGroup->setObjectName(QStringLiteral("machineGroup"));
    auto *machineLayout = new QVBoxLayout(m_machineGroup);
    auto *optionalGroup = new QGroupBox(tr("Optional"), this);
    auto *optionalLayout = new QVBoxLayout(optionalGroup);
    const auto addGrid = [](QVBoxLayout *layout) {
        auto *grid = new QGridLayout();
        grid->setColumnStretch(1, 1);
        // The names share a width, so both groups line up.
        grid->setColumnMinimumWidth(0, 120);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(8);
        layout->addLayout(grid);
        return grid;
    };
    const auto addHint = [this](QVBoxLayout *layout) {
        auto *hint = new QLabel(this);
        hint->setWordWrap(true);
        hint->setStyleSheet(QStringLiteral("color: #777; font-size: 11px;"));
        layout->addWidget(hint);
        return hint;
    };
    QGridLayout *machineGrid = addGrid(machineLayout);
    m_machineHint = addHint(machineLayout);
    m_machineHint->setObjectName(QStringLiteral("machineHint"));
    QGridLayout *optionalGrid = addGrid(optionalLayout);

    int row = 0;
    // Heart rate first: the one most riders add.
    QList<BtleSensorRole> roles = BtleSensorStore::allRoles();
    roles.move(roles.indexOf(BtleSensorRole::HeartRate), roles.indexOf(BtleSensorRole::Rower) + 1);
    for (BtleSensorRole role : std::as_const(roles)) {
        SlotRow slot;
        slot.role = role;
        const bool machine = role == BtleSensorRole::Trainer || role == BtleSensorRole::Rower;
        QGroupBox *group = machine ? m_machineGroup : optionalGroup;
        QGridLayout *grid = machine ? machineGrid : optionalGrid;

        QLabel *roleLabel = new QLabel(BtleSensorStore::roleDisplayName(role), group);
        if (role == BtleSensorRole::SecondaryPower)
            roleLabel->setToolTip(tr("Dual recording: the ride is also saved to a second .fit file with this "
                                     "power meter's power, named after it, next to the main one. Only the main "
                                     "file is uploaded and counted in your stats."));
        slot.roleLabel = roleLabel;

        slot.deviceLabel = new QLabel(group);
        slot.deviceLabel->setObjectName(QStringLiteral("deviceLabel_%1").arg(int(role)));
        slot.deviceLabel->setStyleSheet(QStringLiteral("color: #777;"));

        slot.scanButton  = new QPushButton(tr("Pair…"), group);
        slot.scanButton->setObjectName(QStringLiteral("scanButton_%1").arg(int(role)));
        slot.scanButton->setFixedWidth(machine ? 130 : 90);
        slot.clearButton = new QPushButton(tr("Clear"), group);
        slot.clearButton->setObjectName(QStringLiteral("clearButton_%1").arg(int(role)));
        slot.clearButton->setFixedWidth(70);

        const int rowIndex = m_rows.size();
        connect(slot.scanButton,  &QPushButton::clicked, this,
                [this, rowIndex]() { onScanClicked(rowIndex); });
        connect(slot.clearButton, &QPushButton::clicked, this,
                [this, rowIndex]() { onClearClicked(rowIndex); });

        grid->addWidget(roleLabel,        row, 0);
        grid->addWidget(slot.deviceLabel, row, 1);
        grid->addWidget(slot.scanButton,  row, 2);
        grid->addWidget(slot.clearButton, row, 3);

        m_rows.append(slot);
        ++row;
    }


    mainLayout->addWidget(m_machineGroup);
    mainLayout->addWidget(optionalGroup);

    // Trainer control toggle. Lives here, next to the Trainer slot, rather than
    // in a separate Preferences page. Drives account->control_trainer_resistance,
    // which gates ERG setpoints over BLE FTMS at runtime.
    m_trainerGroup = new QGroupBox(tr("Smart Trainer"), this);
    QGroupBox *trainerGroup = m_trainerGroup;
    QVBoxLayout *trainerLayout = new QVBoxLayout(trainerGroup);
    trainerLayout->setSpacing(4);

    m_controlResistanceCheck =
        new QCheckBox(tr("Control trainer resistance (ERG / FTMS)"), trainerGroup);
    m_controlResistanceCheck->setToolTip(tr("When on, MaximumTrainer sets your smart trainer's target power "
           "during a workout (ERG mode). Turn off to ride a structured workout "
           "while controlling resistance yourself."));
    connect(m_controlResistanceCheck, &QCheckBox::toggled,
            this, &SensorsWidget::onControlResistanceToggled);
    trainerLayout->addWidget(m_controlResistanceCheck);


    // Virtual shifting and the Zwift Click are cycling accessories — the whole
    // block hides in rowing mode (see refreshRowingMode).
    m_cyclingOnlyBox = new QWidget(trainerGroup);
    QVBoxLayout *cyclingOnlyLayout = new QVBoxLayout(m_cyclingOnlyBox);
    cyclingOnlyLayout->setContentsMargins(0, 0, 0, 0);
    cyclingOnlyLayout->setSpacing(4);
    trainerLayout->addWidget(m_cyclingOnlyBox);

    m_virtualShiftingCheck =
        new QCheckBox(tr("Virtual shifting"), m_cyclingOnlyBox);
    m_virtualShiftingCheck->setToolTip(tr("Adds ▲/▼ gear shifting (keyboard or the on-screen arrows) so a "
           "single-cog trainer has usable resistance on free rides and tests. "
           "Turn off if you shift with a real cassette."));
    connect(m_virtualShiftingCheck, &QCheckBox::toggled,
            this, &SensorsWidget::onVirtualShiftingToggled);
    cyclingOnlyLayout->addWidget(m_virtualShiftingCheck);


    m_useZwiftClickCheck =
        new QCheckBox(tr("Use Zwift Click v2 controller (right side only)"), m_cyclingOnlyBox);
    connect(m_useZwiftClickCheck, &QCheckBox::toggled,
            this, &SensorsWidget::onUseZwiftClickToggled);
    cyclingOnlyLayout->addWidget(m_useZwiftClickCheck);

    m_zwiftClickHint = new QLabel(
        tr("Wake BOTH controllers before the workout (press a button on each). The "
           "left/main one only keeps the connection stable; its buttons aren't used. "
           "Right side: Y = gear up, B = gear down, A/Z = radio next/prev, "
           "+ paddle = start/pause."), m_cyclingOnlyBox);
    m_zwiftClickHint->setWordWrap(true);
    m_zwiftClickHint->setStyleSheet(QStringLiteral("color: #777; font-size: 11px;"));
    cyclingOnlyLayout->addWidget(m_zwiftClickHint);
    // The button guide is only useful once the controller is enabled.
    m_zwiftClickHint->setVisible(false);
    connect(m_useZwiftClickCheck, &QCheckBox::toggled, m_zwiftClickHint, &QWidget::setVisible);

    QHBoxLayout *ergRampRow = new QHBoxLayout();
    ergRampRow->addWidget(new QLabel(tr("ERG transition ramp duration:"), trainerGroup));
    m_ergRampSpin = new QSpinBox(trainerGroup);
    m_ergRampSpin->setRange(0, 30);
    m_ergRampSpin->setSuffix(tr(" s"));
    // Native Windows spin buttons crowd a short value/suffix; reserve room.
    m_ergRampSpin->setMinimumWidth(80);
    m_ergRampSpin->setToolTip(tr("Ramps resistance gradually between interval targets, reducing "
                                 "mechanical jolt on the trainer.\n"
                                 "Set to 0 for instant resistance changes."));
    connect(m_ergRampSpin, qOverload<int>(&QSpinBox::valueChanged),
            this, &SensorsWidget::onErgRampChanged);
    ergRampRow->addWidget(m_ergRampSpin);
    ergRampRow->addStretch();
    trainerLayout->addLayout(ergRampRow);


    mainLayout->addWidget(trainerGroup);

    addSimulatedSensorsGroup(mainLayout);
    mainLayout->addStretch();

    // The FTMS slot and control group follow the app mode (Rower vs Trainer).
    // Both pairings stay saved, so switching modes never re-pairs.
    refreshRowingMode();
#endif
}

void SensorsWidget::reload()
{
    if (m_account && m_simulatedSensorsCheck) {
        QSignalBlocker b(m_simulatedSensorsCheck);
        m_simulatedSensorsCheck->setChecked(m_account->use_simulated_sensors);
    }
#ifndef GC_WASM_BUILD
    const QMap<BtleSensorRole, BtleSavedSensor> saved = BtleSensorStore::loadAll();
    for (int i = 0; i < m_rows.size(); ++i) {
        m_rows[i].current = saved.value(m_rows[i].role, BtleSavedSensor{});
        m_rows[i].current.role = m_rows[i].role;
        refreshRow(i);
    }

    if (m_account) {
        if (m_controlResistanceCheck) {
            QSignalBlocker b(m_controlResistanceCheck);
            m_controlResistanceCheck->setChecked(m_account->control_trainer_resistance);
        }
        if (m_virtualShiftingCheck) {
            QSignalBlocker b(m_virtualShiftingCheck);
            m_virtualShiftingCheck->setChecked(m_account->virtual_shifting);
        }
        if (m_useZwiftClickCheck) {
            QSignalBlocker b(m_useZwiftClickCheck);
            m_useZwiftClickCheck->setChecked(m_account->use_zwift_click);
            m_zwiftClickHint->setVisible(m_account->use_zwift_click);
        }
        if (m_ergRampSpin) {
            QSignalBlocker b(m_ergRampSpin);
            m_ergRampSpin->setValue(m_account->erg_smoothing_duration_s);
        }
    }
#endif
}

void SensorsWidget::onControlResistanceToggled(bool checked)
{
    if (!m_account)
        return;
    m_account->control_trainer_resistance = checked;
    m_account->saveDisplayPrefs();
}

void SensorsWidget::onVirtualShiftingToggled(bool checked)
{
    if (!m_account)
        return;
    m_account->virtual_shifting = checked;
    m_account->saveDisplayPrefs();
}

void SensorsWidget::onSimulatedSensorsToggled(bool checked)
{
    if (!m_account)
        return;
    m_account->use_simulated_sensors = checked;
    m_account->saveDisplayPrefs();
    emit devicesChanged();
}

void SensorsWidget::onUseZwiftClickToggled(bool checked)
{
    if (!m_account)
        return;
    m_account->use_zwift_click = checked;
    m_account->saveDisplayPrefs();
    emit devicesChanged();
}

void SensorsWidget::onErgRampChanged(int seconds)
{
    if (!m_account)
        return;
    m_account->saveErgSmoothingDuration(seconds);
}

bool SensorsWidget::rowingMode() const
{
    return m_account && m_account->rowing_mode;
}

bool SensorsWidget::ftmsMachinePaired() const
{
    // Only the FTMS slot of the active mode counts: a saved Rower is ignored
    // while cycling, and a saved Trainer while rowing.
    const BtleSensorRole activeRole = rowingMode() ? BtleSensorRole::Rower : BtleSensorRole::Trainer;
    for (const SlotRow &row : m_rows)
        if (row.role == activeRole && row.current.isValid())
            return true;
    return false;
}

QString SensorsWidget::notPairedText(BtleSensorRole role, bool rowing)
{
    switch (role) {
    case BtleSensorRole::HeartRate:
        return rowing ? tr("A chest strap or armband, if your rower doesn't send your heart rate")
                      : tr("A chest strap or armband, if your trainer doesn't send your heart rate");
    case BtleSensorRole::Power:
        return rowing ? tr("Not paired yet") : tr("A power meter, if you don't have a smart trainer");
    case BtleSensorRole::CadenceSpeed:
        return rowing ? tr("Not paired yet") : tr("A cadence sensor, if you don't have a smart trainer");
    case BtleSensorRole::Oxygen:
        return tr("A muscle oxygen sensor");
    case BtleSensorRole::SecondaryPower:
        return tr("Compares with your trainer: saved in a second file");
    default:
        return tr("Not paired yet");
    }
}

void SensorsWidget::refreshRow(int rowIndex)
{
    SlotRow &slot = m_rows[rowIndex];
    if (!slot.deviceLabel)
        return;

    // A paired FTMS trainer reports power and cadence over one
    // connection, so its dedicated slots are redundant — disable scanning and
    // show why. A previously-saved device stays clearable so it can be removed.
    // (BtleSensorStore is desktop-only; the WASM build never reaches here.)
#ifndef GC_WASM_BUILD
    const bool trainerCoversRole = BtleSensorStore::roleCoveredByTrainer(slot.role);
    // HR is only trainer-covered when the trainer was seen bridging a strap and
    // no dedicated strap is saved (a saved strap takes precedence over it).
    const bool trainerCoversHr   = slot.role == BtleSensorRole::HeartRate
                                   && !slot.current.isValid()
                                   && BtleSensorStore::trainerProvidesHr();
    if (ftmsMachinePaired() && (trainerCoversRole || trainerCoversHr)) {
        // Power/Cadence are always carried by FTMS, so their dedicated slots are
        // redundant — disable scanning. HR can stop (strap removed from the
        // trainer), so leave its slot scannable and just annotate it.
        slot.scanButton->setEnabled(trainerCoversHr);
        slot.clearButton->setEnabled(slot.current.isValid());
        if (rowingMode())
            slot.deviceLabel->setText(slot.current.isValid()
                                      ? tr("%1 (provided by rower)").arg(slot.current.name)
                                      : tr("Provided by rower"));
        else
            slot.deviceLabel->setText(slot.current.isValid()
                                      ? tr("%1 (provided by trainer)").arg(slot.current.name)
                                      : tr("Provided by trainer"));
        slot.deviceLabel->setStyleSheet(QStringLiteral("color: #777;"));
        return;
    }
#endif

    slot.scanButton->setEnabled(true);
    if (slot.role == BtleSensorRole::Trainer || slot.role == BtleSensorRole::Rower) {
        const bool paired = slot.current.isValid();
        slot.scanButton->setText(paired ? tr("Change…") : slot.role == BtleSensorRole::Rower ? tr("Pair my rower") : tr("Pair my trainer"));
        slot.scanButton->setStyleSheet(paired ? QString()
                                              : QStringLiteral("QPushButton { background-color: #e87722; color: white; border-radius: 4px;"
                                                               " padding: 7px 8px; font-weight: bold; }"
                                                               "QPushButton:hover { background-color: #cf5e0c; }"));
    }
    if (slot.current.isValid()) {
        slot.deviceLabel->setText(slot.current.name);
        slot.deviceLabel->setStyleSheet(QString());
        slot.clearButton->setEnabled(true);
    } else {
        slot.deviceLabel->setText(notPairedText(slot.role, rowingMode()));
        slot.deviceLabel->setStyleSheet(QStringLiteral("color: #777;"));
        slot.clearButton->setEnabled(false);
    }
}

void SensorsWidget::onScanClicked(int rowIndex)
{
#ifndef GC_WASM_BUILD
    emit pairingStarted();
    const auto resume = qScopeGuard([this]() { emit pairingFinished(); });
    BtleScannerDialog scanner(m_rows[rowIndex].role, this);
    if (scanner.exec() != QDialog::Accepted || !scanner.hasSelection())
        return;

    m_rows[rowIndex].current =
        BtleSensorStore::fromDeviceInfo(m_rows[rowIndex].role, scanner.selectedDevice());
    BtleSensorStore::saveSensor(m_rows[rowIndex].current);   // persist immediately
    // Refresh every row: pairing the Trainer collapses the Power/Cadence slots.
    for (int i = 0; i < m_rows.size(); ++i)
        refreshRow(i);
    emit devicesChanged();
#else
    Q_UNUSED(rowIndex);
#endif
}

void SensorsWidget::onClearClicked(int rowIndex)
{
#ifndef GC_WASM_BUILD
    BtleSensorStore::clearSensor(m_rows[rowIndex].role);
    m_rows[rowIndex].current = BtleSavedSensor{};
    m_rows[rowIndex].current.role = m_rows[rowIndex].role;
    for (int i = 0; i < m_rows.size(); ++i)
        refreshRow(i);
    emit devicesChanged();
#else
    Q_UNUSED(rowIndex);
#endif
}

void SensorsWidget::refreshRowingMode()
{
    const bool rowing = m_account && m_account->rowing_mode;

    // The control group applies to any FTMS machine; retitle it per mode and
    // hide the cycling-only accessories (virtual shifting, Zwift Click).
    if (m_trainerGroup)
        m_trainerGroup->setTitle(rowing ? tr("Rower settings") : tr("Trainer settings"));
    if (m_machineGroup) {
        m_machineGroup->setTitle(rowing ? tr("Your rower") : tr("Your trainer"));
        m_machineHint->setText(rowing ? tr("This is all you need: it gives your power and stroke rate too. Once paired, it connects by itself when the app starts.")
                                      : tr("This is all you need: it gives your power and cadence too. Once paired, it connects by itself when the app starts."));
    }
    if (m_cyclingOnlyBox)
        m_cyclingOnlyBox->setVisible(!rowing);

    for (const SlotRow &slot : m_rows) {
        bool visible = true;
        if (slot.role == BtleSensorRole::Trainer) visible = !rowing;
        if (slot.role == BtleSensorRole::Rower)   visible = rowing;
        if (slot.roleLabel)   slot.roleLabel->setVisible(visible);
        if (slot.deviceLabel) slot.deviceLabel->setVisible(visible);
        if (slot.scanButton)  slot.scanButton->setVisible(visible);
        if (slot.clearButton) slot.clearButton->setVisible(visible);
    }
    // The covering FTMS machine changes with the mode, so the captions do too.
    for (int i = 0; i < m_rows.size(); ++i)
        refreshRow(i);
}
