#include "btle_scanner_dialog.h"
#include "ui_btle_scanner_dialog.h"

#include <QBluetoothLocalDevice>
#include <QLabel>

#include "btle_sensor_store.h"
#include "pm5_data.h"

// ─────────────────────────────────────────────────────────────────────────────
BtleScannerDialog::BtleScannerDialog(QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::BtleScannerDialog)
{
    init();
}

BtleScannerDialog::BtleScannerDialog(BtleSensorRole role, QWidget *parent)
    : QDialog(parent)
    , ui(new Ui::BtleScannerDialog)
    , m_role(role)
    , m_hasRoleFilter(true)
{
    init();
}

void BtleScannerDialog::init()
{
    ui->setupUi(this);
    setWindowTitle(tr("Select Bluetooth Device"));

    if (m_hasRoleFilter) {
        ui->label_title->setText(
            m_role == BtleSensorRole::Trainer ? tr("Trainers nearby")
            : m_role == BtleSensorRole::Rower ? tr("Rowers nearby")
                                              : tr("Nearby %1 sensors").arg(BtleSensorStore::roleDisplayName(m_role)));
    } else {
        // No role → nothing to filter by; hide the toggle entirely.
        ui->checkBox_showAll->hide();
    }

    m_model = new QStandardItemModel(this);
    m_model->setHorizontalHeaderLabels({ tr("Device Name"), tr("Address") });
    ui->tableView_devices->setModel(m_model);
    ui->tableView_devices->horizontalHeader()->setStretchLastSection(true);
    ui->tableView_devices->setSelectionBehavior(QAbstractItemView::SelectRows);
    ui->tableView_devices->setSelectionMode(QAbstractItemView::SingleSelection);
    ui->tableView_devices->setEditTriggers(QAbstractItemView::NoEditTriggers);

    m_help = new QLabel(this);
    m_help->setObjectName(QStringLiteral("scanHelp"));
    m_help->setWordWrap(true);
    m_help->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_help->setMargin(16);
    m_help->hide();
    ui->verticalLayout->insertWidget(ui->verticalLayout->indexOf(ui->tableView_devices) + 1, m_help, 1);
    ui->label_status->setWordWrap(true);

    ui->pushButton_connect->setEnabled(false);

    m_discoveryAgent = new QBluetoothDeviceDiscoveryAgent(this);
    m_discoveryAgent->setLowEnergyDiscoveryTimeout(SCAN_TIMEOUT_MS);

    connect(m_discoveryAgent, &QBluetoothDeviceDiscoveryAgent::deviceDiscovered,
            this, &BtleScannerDialog::onDeviceDiscovered);
    connect(m_discoveryAgent, &QBluetoothDeviceDiscoveryAgent::finished,
            this, &BtleScannerDialog::onScanFinished);
    connect(m_discoveryAgent, &QBluetoothDeviceDiscoveryAgent::canceled,
            this, &BtleScannerDialog::onScanFinished);
    connect(m_discoveryAgent, &QBluetoothDeviceDiscoveryAgent::errorOccurred,
            this, &BtleScannerDialog::onScanError);

    connect(ui->pushButton_scan,    &QPushButton::clicked,
            this, &BtleScannerDialog::startScan);
    connect(ui->pushButton_stop,    &QPushButton::clicked,
            this, &BtleScannerDialog::stopScan);
    connect(ui->pushButton_connect, &QPushButton::clicked,
            this, &BtleScannerDialog::onConnectClicked);
    // Double-clicking a device connects to it, like double-clicking a file.
    connect(ui->tableView_devices, &QAbstractItemView::doubleClicked,
            this, &BtleScannerDialog::onConnectClicked);
    connect(ui->tableView_devices->selectionModel(),
            &QItemSelectionModel::selectionChanged,
            this, &BtleScannerDialog::onSelectionChanged);
    connect(ui->checkBox_showAll, &QCheckBox::toggled,
            this, [this]() { rebuildVisibleList(); });

    startScan();
}

BtleScannerDialog::~BtleScannerDialog()
{
    m_discoveryAgent->disconnect(this);
    if (m_discoveryAgent->isActive())
        m_discoveryAgent->stop();
    delete ui;
}

// ─────────────────────────────────────────────────────────────────────────────
void BtleScannerDialog::startScan()
{
    m_model->removeRows(0, m_model->rowCount());
    m_devices.clear();
    m_allDiscovered.clear();
    showHelp({});
    ui->label_status->setText(tr("Scanning..."));
    ui->pushButton_scan->setEnabled(false);
    ui->pushButton_stop->setEnabled(true);

    m_discoveryAgent->start(QBluetoothDeviceDiscoveryAgent::LowEnergyMethod);
}

void BtleScannerDialog::stopScan()
{
    m_discoveryAgent->stop();
}

void BtleScannerDialog::onDeviceDiscovered(const QBluetoothDeviceInfo &device)
{
    // Only show BLE devices
    if (!(device.coreConfigurations() & QBluetoothDeviceInfo::LowEnergyCoreConfiguration))
        return;

    // Track every discovery so the list can be rebuilt when the user toggles
    // the "Show all devices" filter, then add it to the visible list if it
    // matches the current filter.
    for (int i = 0; i < m_allDiscovered.size(); ++i) {
        if (m_allDiscovered[i].address() == device.address()) {
            m_allDiscovered[i] = device;
            if (passesFilter(device))
                addOrUpdateDevice(device);
            return;
        }
    }
    m_allDiscovered.append(device);
    if (passesFilter(device))
        addOrUpdateDevice(device);
}

bool BtleScannerDialog::passesFilter(const QBluetoothDeviceInfo &device) const
{
    if (!m_hasRoleFilter || ui->checkBox_showAll->isChecked())
        return true;

    const QList<QBluetoothUuid> wanted = BtleSensorStore::serviceUuidsForRole(m_role);
    if (wanted.isEmpty())
        return true;

    // Strict match: only devices that advertise the matching GATT service are
    // shown. Real sensors (HR straps, power meters, FTMS trainers) advertise
    // their primary service; unrelated gadgets (phones, TVs) do not, and most
    // advertise no service UUIDs at all. A sensor that doesn't advertise its
    // service is recovered via the "Show all devices" toggle.
    if (m_role == BtleSensorRole::Rower && Pm5::isPm5Name(device.name()))
        return true;
    const QList<QBluetoothUuid> advertised = device.serviceUuids();
    for (const QBluetoothUuid &uuid : advertised) {
        if (wanted.contains(uuid))
            return true;
    }
    return false;
}

void BtleScannerDialog::rebuildVisibleList()
{
    const QString previouslySelected =
        m_selectedDevice.isValid() ? m_selectedDevice.address().toString() : QString();

    m_model->removeRows(0, m_model->rowCount());
    m_devices.clear();
    for (const QBluetoothDeviceInfo &device : m_allDiscovered) {
        if (passesFilter(device))
            addOrUpdateDevice(device);
    }

    if (!m_devices.isEmpty())
        showHelp({});

    // Preserve the user's selection across a filter toggle when still visible.
    if (!previouslySelected.isEmpty()) {
        for (int i = 0; i < m_devices.size(); ++i) {
            if (m_devices[i].address().toString() == previouslySelected) {
                ui->tableView_devices->selectRow(i);
                break;
            }
        }
    }

    if (!m_discoveryAgent->isActive())
        updateStatusComplete();
}

void BtleScannerDialog::addOrUpdateDevice(const QBluetoothDeviceInfo &device)
{
    for (int i = 0; i < m_devices.size(); ++i) {
        if (m_devices[i].address() == device.address()) {
            m_devices[i] = device;
            QString name = device.name().isEmpty() ? tr("(unknown)") : device.name();
            m_model->item(i, 0)->setText(name);
            return;
        }
    }

    m_devices.append(device);
    QString name = device.name().isEmpty() ? tr("(unknown)") : device.name();
    QList<QStandardItem*> row;
    row << new QStandardItem(name)
        << new QStandardItem(device.address().toString());
    m_model->appendRow(row);
}

BtleScannerDialog::System BtleScannerDialog::thisSystem()
{
#if defined(Q_OS_WIN)
    return System::Windows;
#elif defined(Q_OS_MACOS)
    return System::Mac;
#else
    return System::Linux;
#endif
}

QString BtleScannerDialog::errorHelp(QBluetoothDeviceDiscoveryAgent::Error error, System system)
{
    const QString settings = system == System::Windows ? tr("<b>Settings > Bluetooth &amp; devices</b>")
        : system == System::Mac                        ? tr("<b>System Settings > Bluetooth</b>")
                                                       : tr("your computer's <b>Bluetooth settings</b>");
    const QString adapter = tr("a USB Bluetooth adapter (4.0 or later)");
    const auto page = [](const QString &title, const QStringList &steps) {
        return QStringLiteral("<h3>%1</h3><p>%2</p>").arg(title, steps.join(QLatin1String("</p><p>")));
    };
    switch (error) {
    case QBluetoothDeviceDiscoveryAgent::PoweredOffError:
        return page(tr("Bluetooth is off"),
                    {tr("Turn it on in %1, then click <b>Scan</b>.").arg(settings),
                     tr("No Bluetooth there? The computer needs %1.").arg(adapter)});
    case QBluetoothDeviceDiscoveryAgent::InvalidBluetoothAdapterError:
        return page(tr("No Bluetooth found on this computer"),
                    {tr("If it has Bluetooth, turn it on in %1.").arg(settings),
                     tr("If not, plug in %1. Then click <b>Scan</b>.").arg(adapter)});
    case QBluetoothDeviceDiscoveryAgent::MissingPermissionsError:
        return page(tr("MaximumTrainer may not use Bluetooth"),
                    {system == System::Mac
                         ? tr("Turn MaximumTrainer on in <b>System Settings > Privacy &amp; Security > Bluetooth</b>, "
                              "then open the app again.")
                         : tr("Allow it in the computer's privacy settings, then click <b>Scan</b>.")});
    default:
        return page(tr("The scan did not work"),
                    {tr("Turn Bluetooth off and on in %1, then click <b>Scan</b>.").arg(settings)});
    }
}

QString BtleScannerDialog::nothingFoundHelp(BtleSensorRole role)
{
    QString title = tr("Nothing found yet");
    QString wake = tr("Wake the sensor: turn the cranks a few times.");
    if (role == BtleSensorRole::Trainer) {
        title = tr("No trainer found yet");
        wake = tr("Plug the trainer in and pedal for a few seconds.");
    } else if (role == BtleSensorRole::Rower) {
        title = tr("No rower found yet");
        wake = tr("Wake the rower's screen and take a few strokes.");
    } else if (role == BtleSensorRole::HeartRate) {
        wake = tr("Put the strap on, with its pads a little wet.");
    } else if (role == BtleSensorRole::Oxygen) {
        wake = tr("Turn the sensor on.");
    }
    return QStringLiteral("<h3>%1</h3><ul><li>%2</li><li>%3</li><li>%4</li></ul><p>%5</p>")
        .arg(title, wake, tr("Close other apps that use it, such as Zwift, on your phone too."),
             tr("Bring the computer closer."), tr("Then click <b>Scan</b>."));
}

void BtleScannerDialog::showHelp(const QString &help)
{
    m_help->setText(help);
    m_help->setVisible(!help.isEmpty());
    ui->tableView_devices->setVisible(help.isEmpty());
}

void BtleScannerDialog::updateStatusComplete()
{
    showHelp(m_devices.isEmpty() && m_hasRoleFilter ? nothingFoundHelp(m_role) : QString());
    if (m_hasRoleFilter && !ui->checkBox_showAll->isChecked()
        && m_allDiscovered.size() > m_devices.size()) {
        ui->label_status->setText(
            tr("%1 found. %2 other Bluetooth device(s) hidden: tick the box above if yours is missing.")
                .arg(m_devices.size())
                .arg(m_allDiscovered.size() - m_devices.size()));
    } else {
        ui->label_status->setText(
            tr("%1 found.").arg(m_devices.size()));
    }
}

void BtleScannerDialog::onScanFinished()
{
    updateStatusComplete();
    ui->pushButton_scan->setEnabled(true);
    ui->pushButton_stop->setEnabled(false);
}

void BtleScannerDialog::onScanError(QBluetoothDeviceDiscoveryAgent::Error error)
{
    // A computer without Bluetooth is a plain input/output error on Linux.
    const bool noAdapter = error == QBluetoothDeviceDiscoveryAgent::InputOutputError
        && QBluetoothLocalDevice::allDevices().isEmpty();
    showHelp(errorHelp(noAdapter ? QBluetoothDeviceDiscoveryAgent::InvalidBluetoothAdapterError : error, thisSystem()));
    ui->label_status->setText(m_discoveryAgent->errorString());
    ui->pushButton_scan->setEnabled(true);
    ui->pushButton_stop->setEnabled(false);
}

void BtleScannerDialog::onSelectionChanged()
{
    bool hasRow = ui->tableView_devices->selectionModel()->hasSelection();
    ui->pushButton_connect->setEnabled(hasRow);
}

void BtleScannerDialog::onConnectClicked()
{
    QModelIndexList selected = ui->tableView_devices->selectionModel()->selectedRows();
    if (selected.isEmpty())
        return;

    int row = selected.first().row();
    if (row < 0 || row >= m_devices.size())
        return;

    m_selectedDevice = m_devices.at(row);

    if (m_discoveryAgent->isActive())
        m_discoveryAgent->stop();

    accept();
}
