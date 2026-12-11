#include "main_workoutpage.h"

#include <QCheckBox>
#include <algorithm>
#include <array>
#include <QComboBox>
#include <QDate>
#include <QHBoxLayout>
#include <QLabel>
#include <QTimer>
#include "startbutton.h"

#include "managerachievement.h"
#include "weeklysummary.h"
#include "weeklysummarywidget.h"
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QFileDialog>
#include "fitworkoutwriter.h"
#include "setting_keys.h"
#include "asyncdialogs.h"
#include "ui_main_workoutpage.h"

#include <QHeaderView>
#include <QPainter>
#include <QMessageBox>
#include <QScrollBar>

#include "workoutdialog.h"
#include "util.h"
#include "fitactivityreader.h"
#include <QFileSystemWatcher>
#include <QDir>
#include "environnement.h"
#include "workoututil.h"
#include "workout.h"


/// DESTRUCTOR
Main_WorkoutPage::~Main_WorkoutPage() {
    delete ui;


}


/// CONSTRUCTOR
Main_WorkoutPage::Main_WorkoutPage(QWidget *parent) : QWidget(parent), ui(new Ui::Main_WorkoutPage) {

    ui->setupUi(this);

    this->account = qApp->property("Account").value<Account*>();
    this->settings = qApp->property("User_Settings").value<Settings*>();

    loadFilterFields();
    setupWeeklyGoal();
    m_startWorkout = makeStartButton(tr("Start workout"), this);
    m_startWorkout->setObjectName(QStringLiteral("pushButton_startWorkout"));
    m_startWorkout->setToolTip(tr("Start the selected workout (or double-click it)"));
    m_startWorkout->setEnabled(false);
    ui->horizontalLayout->addWidget(m_startWorkout);
    connect(m_startWorkout, &QPushButton::clicked, this, [this] {
        const QModelIndexList rows = ui->tableView_workout->selectionModel()->selectedRows();
        if (rows.size() == 1)
            on_tableView_workout_doubleClicked(rows.constFirst());
    });


    tableModel = new WorkoutTableModel(this);
    xmlUtil = new XmlUtil(this);


    delegateRow = new delegateRowHover(this);
    ui->tableView_workout->setItemDelegate(delegateRow);


    proxyModel = new SortFilterProxyModel(this);
    proxyModel->setSourceModel(tableModel);
    proxyModel->setDynamicSortFilter(true);
    proxyModel->addFilterColumn(0);
    proxyModel->addFilterColumn(1);
    proxyModel->addFilterColumn(2);
    proxyModel->addFilterColumn(3);
    proxyModel->setShowRowingWorkouts(account->rowing_mode);

    ui->tableView_workout->setModel(proxyModel);
    ui->tableView_workout->verticalHeader()->setDefaultSectionSize(60);

    /// Populate the type-filter combobox. Index 0 is "All" (no type filter);
    /// the remaining entries map onto Workout::Type enum values via userData.
    ui->comboBox_filter_type->addItem(tr("All types"), -1);
    ui->comboBox_filter_type->addItem(tr("Endurance"), Workout::T_ENDURANCE);
    ui->comboBox_filter_type->addItem(tr("Interval"),  Workout::T_INTERVAL);
    ui->comboBox_filter_type->addItem(tr("Tempo"),     Workout::T_TEMPO);
    ui->comboBox_filter_type->addItem(tr("Test"),      Workout::T_TEST);
    ui->comboBox_filter_type->addItem(tr("Other"),     Workout::T_OTHERS);
    ui->comboBox_filter_type->addItem(tr("Threshold"), Workout::T_THRESHOLD);

    /// Wire each filter input to the existing filterChanged proxy logic.
    /// QueuedConnection is unnecessary here — proxy invalidation is cheap.
    connect(ui->lineEdit_filter_name, &QLineEdit::textChanged, this,
            [this](const QString& v){ filterChanged("name", v); });
    connect(ui->lineEdit_filter_plan, &QLineEdit::textChanged, this,
            [this](const QString& v){ filterChanged("plan", v); });
    connect(ui->lineEdit_filter_creator, &QLineEdit::textChanged, this,
            [this](const QString& v){ filterChanged("creator", v); });
    connect(ui->comboBox_filter_type,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &Main_WorkoutPage::onFilterTypeIndexChanged);

    // Length and favourites share the row with Show Included Workouts.
    {
        namespace Keys = SettingKeys::WorkoutFilter;
        const QSettings settings;
        m_lengthFilter = new QComboBox(this);
        m_lengthFilter->setObjectName(QStringLiteral("comboBox_filter_length"));
        m_lengthFilter->addItem(tr("Any length"));
        m_lengthFilter->addItem(tr("Under 45 min"));
        m_lengthFilter->addItem(tr("45 min to 1h15"));
        m_lengthFilter->addItem(tr("Over 1h15"));
        m_favouritesOnly = new QCheckBox(tr("Favourites only"), this);
        m_favouritesOnly->setObjectName(QStringLiteral("checkBox_filter_favourites"));
        m_favouritesOnly->setToolTip(tr("Star a workout from its right-click menu"));
        auto *grid = ui->gridLayout_workout_filter;
        grid->removeWidget(ui->checkBox);
        auto *row = new QHBoxLayout();
        row->addWidget(ui->checkBox);
        row->addSpacing(16);
        row->addWidget(m_favouritesOnly);
        row->addSpacing(16);
        row->addWidget(m_lengthFilter);
        row->addStretch(1);
        grid->addLayout(row, 2, 0, 1, 4);
        const QStringList starred = AppSettings::read(settings, Keys::Favourites);
        tableModel->setFavourites(QSet<QString>(starred.cbegin(), starred.cend()));
        m_lengthFilter->setCurrentIndex(std::clamp(AppSettings::read(settings, Keys::Length), 0, m_lengthFilter->count() - 1));
        m_favouritesOnly->setChecked(AppSettings::read(settings, Keys::FavouritesOnly));
        applyLengthFilter(m_lengthFilter->currentIndex());
        proxyModel->setFavouritesOnly(m_favouritesOnly->isChecked());
        // A ride saved shows on its workout at once.
        const QString historyPath = Util::getSystemPathHistory();
        QDir().mkpath(historyPath);
        auto *historyWatcher = new QFileSystemWatcher({historyPath}, this);
        connect(historyWatcher, &QFileSystemWatcher::directoryChanged, this, &Main_WorkoutPage::refreshLastRidden);
        refreshLastRidden();
        connect(m_lengthFilter, &QComboBox::currentIndexChanged, this, [this](int bucket) {
            applyLengthFilter(bucket);
            QSettings settings;
            AppSettings::write(settings, SettingKeys::WorkoutFilter::Length, bucket);
        });
        connect(m_favouritesOnly, &QCheckBox::toggled, this, [this](bool only) {
            proxyModel->setFavouritesOnly(only);
            QSettings settings;
            AppSettings::write(settings, SettingKeys::WorkoutFilter::FavouritesOnly, only);
        });
    }

    /// Apply the persisted filter state loaded from QSettings to the inputs;
    /// the textChanged/currentIndexChanged hooks above will then push those
    /// values into the proxy model.
    applyFiltersToInputs();

    if (!account->show_included_workout) {
        ui->checkBox->setChecked(false);
        filterChangedWorkoutType(false);
    }


    ui->tableView_workout->sortByColumn(0, Qt::AscendingOrder);
    ui->tableView_workout->setColumnWidth(0, 200);
    ui->tableView_workout->setColumnWidth(1, 115);
    ui->tableView_workout->setColumnWidth(2, 115);
    ui->tableView_workout->setColumnWidth(3, 80);
    ui->tableView_workout->setColumnWidth(4, 65);
    ui->tableView_workout->setColumnWidth(5, 55);
    ui->tableView_workout->setColumnWidth(6, 40);
    ui->tableView_workout->setColumnWidth(7, 40);
    ui->tableView_workout->setColumnWidth(8, 40);
    ui->tableView_workout->setColumnWidth(9, 40);
    ui->tableView_workout->setColumnWidth(11, 64);
    // Never narrower than the column title in the current font (the fixed
    // widths clipped "Duration" and "Max FTP"); Creator may stay truncated.
    QHeaderView *workoutHeader = ui->tableView_workout->horizontalHeader();
    const QFontMetrics headerMetrics(workoutHeader->font());
    for (int column = 3; column <= 9; ++column) {
        const QString title = ui->tableView_workout->model()->headerData(column, Qt::Horizontal).toString();
        workoutHeader->resizeSection(column, qMax(workoutHeader->sectionSize(column),
                                                  headerMetrics.horizontalAdvance(title) + 16));
    }
    // The graph leads the row, as the profile does in the Courses list, and
    // takes the width left over: a wide name column left a gap after the names.
    workoutHeader->moveSection(delegateRowHover::kGraphColumn, 0);
    workoutHeader->setSectionResizeMode(delegateRowHover::kGraphColumn, QHeaderView::Fixed);
    workoutHeader->setStretchLastSection(false);
    ui->tableView_workout->viewport()->installEventFilter(this);
    connect(workoutHeader, &QHeaderView::sectionResized, this, [this](int column, int, int newSize) {
        if (m_fittingColumns || column == delegateRowHover::kGraphColumn)
            return;
        if (column == 0)
            m_nameWidth = newSize;
        fitGraphAndNameColumns();
    });
    fitGraphAndNameColumns();
    ui->tableView_workout->setSelectionMode(QAbstractItemView::ExtendedSelection);
    ui->tableView_workout->setSelectionBehavior(QAbstractItemView::SelectRows);


    ui->tableView_workout->setContextMenuPolicy(Qt::CustomContextMenu);
    ui->tableView_workout->verticalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);


    connect(ui->tableView_workout->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &Main_WorkoutPage::tableViewSelectionChanged);
    connect(ui->tableView_workout, &TableViewHover::customContextMenuRequested, this, &Main_WorkoutPage::customMenuRequested);
    connect(ui->tableView_workout->verticalHeader(), &QWidget::customContextMenuRequested, this, &Main_WorkoutPage::customMenuRequested);


    contextMenu = new QMenu(this);
    actionEdit = contextMenu->addAction(QIcon(":/image/icon/edit"), tr("Edit"));
    actionDelete = contextMenu->addAction(QIcon(":/image/icon/delete"), tr("Delete"));
    actionFavourite = contextMenu->addAction(tr("Add to Favourites"));
    actionFavourite->setEnabled(false);
    connect(actionFavourite, &QAction::triggered, this, &Main_WorkoutPage::toggleFavourite);
    contextMenu->addSeparator();
    actionOpenFolder = contextMenu->addAction(QIcon(":/image/icon/folder"), tr("Open in folder"));
    contextMenu->addSeparator();
#ifndef GC_WASM_BUILD
    QAction *actionHostGroup = contextMenu->addAction(tr("Host Group Workout…"));
    connect(actionHostGroup, &QAction::triggered, this, [this] {
        emit hostGroupWorkout(tableModel->getWorkoutAtRow(indexSourceSelected));
    });
    actionExportFit = contextMenu->addAction(tr("Export for Bike Computer (.fit)…"));
    connect(actionExportFit, &QAction::triggered, this, &Main_WorkoutPage::exportForBikeComputer);
#endif
    contextMenu->addSeparator();
    actionRefresh = contextMenu->addAction(QIcon(":/image/icon/refresh"), tr("Refresh"));

    connect(actionEdit, &QAction::triggered, this, qOverload<>(&Main_WorkoutPage::editWorkout));
    connect(actionDelete, &QAction::triggered, this, &Main_WorkoutPage::deleteWorkout);
    connect(actionOpenFolder, &QAction::triggered, this, &Main_WorkoutPage::openFolderWorkout);
    connect(actionRefresh, &QAction::triggered, this, &Main_WorkoutPage::refreshUserWorkout);
    actionEdit->setEnabled(false);
    actionDelete->setEnabled(false);
    actionOpenFolder->setEnabled(false);

}


void Main_WorkoutPage::parseIncludedWorkouts() {

    xmlUtil = new XmlUtil(this);
    QList<Workout> lstWorkout;

    QList<Workout> lstWorkoutBase = WorkoutUtil::getListWorkoutBase();
    QList<Workout> baseCamp = xmlUtil->getLstWorkoutBaseCamp();
    QList<Workout> kickstart = xmlUtil->getLstWorkoutFtpKickstart();
    QList<Workout> polarized = xmlUtil->getLstWorkoutPolarized3x();
    QList<Workout> shockBlock = xmlUtil->getLstWorkoutVo2ShockBlock();
    QList<Workout> lunchCrunch = xmlUtil->getLstWorkoutLunchCrunch();
    QList<Workout> hrBase = xmlUtil->getLstWorkoutHeartRateBase();
    QList<Workout> rowBase = xmlUtil->getLstWorkoutRowBase();

    lstWorkout.append(lstWorkoutBase);
    lstWorkout.append(baseCamp);
    lstWorkout.append(kickstart);
    lstWorkout.append(polarized);
    lstWorkout.append(shockBlock);
    lstWorkout.append(lunchCrunch);
    lstWorkout.append(hrBase);
    lstWorkout.append(rowBase);
    tableModel->addListWorkout(lstWorkout);

}
void Main_WorkoutPage::parseUserWorkouts() {

    xmlUtil = new XmlUtil(this);
    QList<Workout> lstWorkoutUser = xmlUtil->getLstUserWorkout();
    tableModel->addListWorkout(lstWorkoutUser);
}
void Main_WorkoutPage::parseMapWorkout(int userFTP) {

    Workout workout = WorkoutUtil::getWorkoutMap(userFTP);
    tableModel->addWorkout(workout);

}


void Main_WorkoutPage::applyFiltersToInputs() {

    /// Push the persisted nameFilter/planFilter/creatorFilter/typeFilter
    /// values into the native input widgets. The textChanged /
    /// currentIndexChanged signals wired up in the constructor will then
    /// drive the proxy filter through filterChanged().
    ui->lineEdit_filter_name->setText(nameFilter);
    ui->lineEdit_filter_plan->setText(planFilter);
    ui->lineEdit_filter_creator->setText(creatorFilter);

    int comboIndex = ui->comboBox_filter_type->findData(typeFilter);
    if (comboIndex < 0) comboIndex = 0; // "All types"
    ui->comboBox_filter_type->setCurrentIndex(comboIndex);
}


void Main_WorkoutPage::onFilterTypeIndexChanged(int index) {

    const int typeId = ui->comboBox_filter_type->itemData(index).toInt();
    typeFilter = typeId;

    if (typeId < 0) {
        // "All types" — clear the type column filter.
        proxyModel->addFilterFixedString(3, "");
    }
    else {
        // Match what gets shown in column 3 (Workout::getTypeToString()).
        Workout tmp;
        tmp.setType(static_cast<Workout::Type>(typeId));
        proxyModel->addFilterFixedString(3, tmp.getTypeToString());
    }
    proxyModel->invalidate();
}


void Main_WorkoutPage::on_pushButton_filter_clear_clicked() {

    /// Resetting the inputs triggers the textChanged / currentIndexChanged
    /// hooks, which propagate empty filters to the proxy model.
    ui->lineEdit_filter_name->clear();
    ui->lineEdit_filter_plan->clear();
    ui->lineEdit_filter_creator->clear();
    ui->comboBox_filter_type->setCurrentIndex(0);
    m_lengthFilter->setCurrentIndex(0);
    m_favouritesOnly->setChecked(false);
}

void Main_WorkoutPage::applyLengthFilter(int bucket)
{
    // Any, under 45 min, 45 min to 1h15, over 1h15.
    constexpr std::array<std::pair<int, int>, 4> kBuckets{{{0, -1}, {0, 45}, {45, 75}, {75, -1}}};
    const auto &[fromMinutes, belowMinutes] = kBuckets.at(static_cast<std::size_t>(std::clamp(bucket, 0, 3)));
    proxyModel->setLengthRange(fromMinutes, belowMinutes);
}

void Main_WorkoutPage::refreshLastRidden()
{
    QHash<QString, QDate> lastDays;
    const QDir history(Util::getSystemPathHistory());
    for (const QString &file : history.entryList({QStringLiteral("*.fit")}, QDir::Files)) {
        const QDate day = FitActivityReader::dateFromFileName(file);
        if (!day.isValid())
            continue;
        QDate &last = lastDays[FitActivityReader::workoutNameFromFileName(file)];
        if (!last.isValid() || day > last)
            last = day;
    }
    tableModel->setLastRidden(lastDays);
}

void Main_WorkoutPage::toggleFavourite()
{
    QSet<QString> starred = tableModel->favourites();
    const QModelIndexList rows = ui->tableView_workout->selectionModel()->selectedRows();
    if (rows.isEmpty())
        return;
    // As the first picked: all starred, or all unstarred.
    const bool star = !starred.contains(tableModel->getWorkoutAtRow(proxyModel->mapToSource(rows.constFirst())).getName());
    for (const QModelIndex &row : rows) {
        const QString name = tableModel->getWorkoutAtRow(proxyModel->mapToSource(row)).getName();
        if (star)
            starred.insert(name);
        else
            starred.remove(name);
    }
    tableModel->setFavourites(starred);
    QStringList names(starred.cbegin(), starred.cend());
    names.sort();
    QSettings settings;
    AppSettings::write(settings, SettingKeys::WorkoutFilter::Favourites, names);
    proxyModel->invalidate();
}


void Main_WorkoutPage::tableViewSelectionChanged(QItemSelection, QItemSelection) {


    /// default behavior = disabled
    actionEdit->setEnabled(false);
    actionDelete->setEnabled(false);
    actionOpenFolder->setEnabled(false);
    actionFavourite->setEnabled(false);


    QModelIndexList lstIndex = ui->tableView_workout->selectionModel()->selectedRows();
    m_startWorkout->setEnabled(lstIndex.size() == 1);

    if (lstIndex.size() < 1) {
        return;
    }

    QModelIndex index = lstIndex.at(0);
    indexSourceSelected = proxyModel->mapToSource(index);
    Workout workout = tableModel->getWorkoutAtRow(indexSourceSelected);


    actionFavourite->setText(tableModel->favourites().contains(workout.getName()) ? tr("Remove from Favourites")
                                                                                   : tr("Add to Favourites"));
    actionFavourite->setEnabled(true);

    if (workout.getWorkoutNameEnum() != Workout::USER_MADE) {
        // Included workouts live in the bundle, not the user folder, and can't be
        // deleted — hide both actions entirely rather than showing them greyed out.
        actionDelete->setVisible(false);
        actionOpenFolder->setVisible(false);
        actionEdit->setEnabled(true); //let user edit, no copyright on a workout..
    }
    else {
        actionEdit->setEnabled(true);
        actionDelete->setVisible(true);
        actionDelete->setEnabled(true);
        actionOpenFolder->setVisible(true);
        actionOpenFolder->setEnabled(true);
    }


}


void Main_WorkoutPage::customMenuRequested(const QPoint& pos) {


    QModelIndex index = ui->tableView_workout->indexAt(pos);
    if (!index.isValid() )
        return;

    // A free ride has no steps to put on a bike computer.
    if (actionExportFit)
        actionExportFit->setEnabled(tableModel->getWorkoutAtRow(indexSourceSelected).getWorkoutNameEnum()
                                    != Workout::OPEN_RIDE);

    contextMenu->popup(ui->tableView_workout->viewport()->mapToGlobal(pos));

}

void Main_WorkoutPage::addWorkout(const Workout& workout) {


    setFilterPlanName(""); //reset filter


    ui->tableView_workout->setFocus();
    ui->tableView_workout->clearSelection();
    tableModel->addWorkout(workout);


    /// Select workout in listView
    for (int i=tableModel->columnCount(); i>=0; i--)
    {
        QModelIndex index = tableModel->index(tableModel->rowCount()-1, i);
        QModelIndex proxyIndex = proxyModel->mapFromSource(index);
        ui->tableView_workout->selectionModel()->setCurrentIndex(proxyIndex, QItemSelectionModel::Select);
    }


}

void Main_WorkoutPage::overwriteWorkout(const Workout& workout) {


    setFilterPlanName(""); //reset filter

    ui->tableView_workout->clearSelection();

    qInfo() << "Replacing workout:" << workout.getName();
    tableModel->deleteWorkoutWithName(workout.getName());
    tableModel->addWorkout(workout);

    /// Select workout in listView
    for (int i=tableModel->columnCount(); i>=0; i--)
    {
        QModelIndex index = tableModel->index(tableModel->rowCount()-1, i);
        QModelIndex proxyIndex = proxyModel->mapFromSource(index);
        ui->tableView_workout->selectionModel()->setCurrentIndex(proxyIndex, QItemSelectionModel::Select);
    }
}

void Main_WorkoutPage::openFolderWorkout() {

    Workout workout = tableModel->getWorkoutAtRow(indexSourceSelected);

    Util::openWorkoutFolder(workout.getFilePath());
}


void Main_WorkoutPage::editWorkout() {

    Workout workout = tableModel->getWorkoutAtRow(indexSourceSelected);


    emit editWorkout(workout);
}


void Main_WorkoutPage::deleteWorkout() {


    Workout workout = tableModel->getWorkoutAtRow(indexSourceSelected);

    /// Ask confirmation (async — exec() is fatal on WASM)
    const int rowToDelete = indexSourceSelected.row();
    AsyncDialogs::question(this, tr("Delete Workout"),
                           tr("Are you sure you want to delete <b>%1</b>?").arg(workout.getName()),
                           [this, workout, rowToDelete]() {
        /// Delete from model
        tableModel->removeRows(rowToDelete, 1, QModelIndex());

        /// Delete local file xml
        Util::deleteLocalFile(workout.getFilePath());

        tableViewSelectionChanged(QItemSelection(), QItemSelection());
    });


}

void Main_WorkoutPage::on_tableView_workout_doubleClicked(const QModelIndex &index) {


    QModelIndex sourceIndex = proxyModel->mapToSource(index);
    Workout workoutToDo = tableModel->getWorkoutAtRow(sourceIndex);

    emit executeWorkout(workoutToDo);


}


void Main_WorkoutPage::updateTableViewMetrics() {
    tableModel->updateWorkoutsMetrics();
}


void Main_WorkoutPage::setRowingMode(bool rowing) {

    proxyModel->setShowRowingWorkouts(rowing);
}


void Main_WorkoutPage::setFilterPlanName(const QString& plan) {


    /// Replace any active filters with a plan-only filter. Setting the
    /// inputs fires textChanged/currentIndexChanged which propagate the
    /// new values into the proxy model.
    ui->lineEdit_filter_name->clear();
    ui->lineEdit_filter_creator->clear();
    ui->comboBox_filter_type->setCurrentIndex(0);
    ui->lineEdit_filter_plan->setText(plan);

    if (!ui->checkBox->isChecked() && !plan.isEmpty()) {
        ui->checkBox->setChecked(true);
        filterChangedWorkoutType(true);
    }

    ui->tableView_workout->scrollToTop();
}

void Main_WorkoutPage::setFilterWorkoutName(const QString& workoutName) {


    /// Replace any active filters with a name-only filter.
    ui->lineEdit_filter_plan->clear();
    ui->lineEdit_filter_creator->clear();
    ui->comboBox_filter_type->setCurrentIndex(0);
    ui->lineEdit_filter_name->setText(workoutName);

    ui->tableView_workout->scrollToTop();
}


void Main_WorkoutPage::saveFilterFields() {

    namespace Keys = SettingKeys::WorkoutFilter;
    QSettings settings;
    AppSettings::write(settings, Keys::Name,    nameFilter);
    AppSettings::write(settings, Keys::Plan,    planFilter);
    AppSettings::write(settings, Keys::Creator, creatorFilter);
    AppSettings::write(settings, Keys::Type,    typeFilter);
}
void Main_WorkoutPage::loadFilterFields() {

    namespace Keys = SettingKeys::WorkoutFilter;
    const QSettings settings;
    nameFilter    = AppSettings::read(settings, Keys::Name);
    planFilter    = AppSettings::read(settings, Keys::Plan);
    creatorFilter = AppSettings::read(settings, Keys::Creator);
    typeFilter    = AppSettings::read(settings, Keys::Type);


}


void Main_WorkoutPage::filterChanged(const QString& field, const QString& value) {

    proxyModel->setSortCaseSensitivity(Qt::CaseSensitive);


    if (field == "name") {
        proxyModel->addFilterFixedString(0, value);
        nameFilter = value;
    }
    else if (field == "plan") {
        proxyModel->addFilterFixedString(1, value);
        planFilter = value;
    }
    else if (field == "creator") {
        proxyModel->addFilterFixedString(2, value);
        creatorFilter = value;
    }
    else if (field == "workoutType") {
        proxyModel->addFilterFixedString(3, value);
    }
    /// Reset filter
    else {
        for (int i=0; i<4; i++) {
            proxyModel->addFilterFixedString(i, "");
            nameFilter = planFilter = creatorFilter = "";
            typeFilter = -1;
        }
    }

    proxyModel->invalidate();


}


void Main_WorkoutPage::filterChangedWorkoutType(bool includedWorkout) {


    //    USER_MADE, 0
    //    FTP_TEST,1
    //    INCLUDED_WORKOUT,2

    if (includedWorkout)
        proxyModel->addFilterWorkoutType(Workout::INCLUDED_WORKOUT);
    else
        proxyModel->addFilterWorkoutType(Workout::USER_MADE);

    proxyModel->invalidate();


    account->show_included_workout = includedWorkout;
    account->saveDisplayPrefs(); // persist locally so the choice survives a restart
}


void Main_WorkoutPage::on_checkBox_clicked(bool checked)
{

    filterChangedWorkoutType(checked);
}


void Main_WorkoutPage::refreshUserWorkout() {

    //Delete user workout and reparse them
    tableModel->deleteAllUserMadeWorkouts();
    parseUserWorkouts();
}

void Main_WorkoutPage::refreshMapWorkout() {

    tableModel->deleleteMapWorkout();
    parseMapWorkout(account->FTP);
}


void Main_WorkoutPage::paintEvent(QPaintEvent *) {
    QStyleOption opt;
    opt.initFrom(this);
    QPainter p(this);
    style()->drawPrimitive(QStyle::PE_Widget, &opt, &p, this);
}



std::optional<Workout> Main_WorkoutPage::selectedWorkout() const {
    const QModelIndexList selectedRows = ui->tableView_workout->selectionModel()->selectedRows();
    if (selectedRows.isEmpty()) return std::nullopt;
    return tableModel->getWorkoutAtRow(proxyModel->mapToSource(selectedRows.first()));
}

#ifndef GC_WASM_BUILD
// Saves the selected workout as a FIT workout for Garmin / Wahoo / Hammerhead
// bike computers (power as % of FTP, so it follows the device's FTP).
void Main_WorkoutPage::exportForBikeComputer()
{
    const Workout workout = tableModel->getWorkoutAtRow(indexSourceSelected);
    QString fileName = workout.getName();
    fileName.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9 _-]")), QStringLiteral("_"));
    const QString suggested = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)
                              + QLatin1Char('/') + fileName + QStringLiteral(".fit");
    const QString path = QFileDialog::getSaveFileName(this, tr("Export for Bike Computer"), suggested,
                                                      tr("FIT workout (*.fit)"));
    if (path.isEmpty())
        return;
    QString error;
    if (!FitWorkoutWriter::write(workout, account->FTP, account->LTHR, path, &error)) {
        AsyncDialogs::warning(this, tr("Export for Bike Computer"), error);
        return;
    }
    AsyncDialogs::information(this, tr("Export for Bike Computer"),
        tr("Saved %1.\n\nGarmin: copy it to the NewFiles folder of the device (USB), or import it in "
           "Garmin Connect. Wahoo / Hammerhead: import it in the companion app.\n\nPower targets are "
           "% of FTP, so they follow the FTP set on your bike computer.").arg(QFileInfo(path).fileName()));
}
#endif


void Main_WorkoutPage::setupWeeklyGoal() {

    m_weeklyGoalLabel = new QLabel(this);
    m_weeklyGoalLabel->setObjectName(QStringLiteral("labelWeeklyGoal"));
    m_weeklyGoalLabel->setTextFormat(Qt::RichText);
    m_weeklyGoalLabel->setToolTip(tr("Riding time this week against your weekly goal"));
    ui->horizontalLayout->insertWidget(0, m_weeklyGoalLabel);
    connect(m_weeklyGoalLabel, &QLabel::linkActivated, this, [this] {
        WeeklySummaryWidget::showGoalMenu(m_weeklyGoalLabel);
    });
    // The achievement manager is created after this page, and reads the ride
    // history at startup and after each ride.
    QTimer::singleShot(0, this, [this] {
        auto *manager = qApp->property("ManagerAchievement").value<ManagerAchievement*>();
        if (!manager)
            return;
        const auto refresh = [this, manager] {
            const WeeklySummary::GoalProgress goal = WeeklySummary::goalProgress(
                manager->history(), QDate::currentDate(), ManagerAchievement::weeklyGoalHours());
            m_weeklyGoalLabel->setText(QStringLiteral("🎯 ") + (goal.goalHours > 0.0 ? tr("This week: ") : QString())
                                       + WeeklySummaryWidget::goalText(goal));
        };
        connect(manager, &ManagerAchievement::achievementsChanged, this, refresh);
        connect(manager, &ManagerAchievement::weeklyGoalChanged, this, refresh);
        refresh();
    });
}


QList<Workout> Main_WorkoutPage::allWorkouts() const {
    QList<Workout> workouts;
    for (int row = 0; row < tableModel->rowCount(QModelIndex()); ++row)
        workouts.append(tableModel->getWorkoutAtRow(tableModel->index(row, 0)));
    return workouts;
}

bool Main_WorkoutPage::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == ui->tableView_workout->viewport() && event->type() == QEvent::Resize)
        fitGraphAndNameColumns();
    return QWidget::eventFilter(watched, event);
}

void Main_WorkoutPage::fitGraphAndNameColumns()
{
    // The graph never gets narrower than 220 px: in a narrow window the name
    // gives way first.
    constexpr int kShortestName = 160;
    constexpr int kNarrowestGraph = 220;
    QHeaderView *header = ui->tableView_workout->horizontalHeader();
    int othersWidth = 0;
    for (int column = 0; column < header->count(); ++column)
        if (column != delegateRowHover::kGraphColumn && column != 0 && !header->isSectionHidden(column))
            othersWidth += header->sectionSize(column);
    const int freeWidth = ui->tableView_workout->viewport()->width() - othersWidth;
    const int nameWidth = std::clamp(freeWidth - kNarrowestGraph, kShortestName, std::max(kShortestName, m_nameWidth));
    m_fittingColumns = true;
    header->resizeSection(0, nameWidth);
    header->resizeSection(delegateRowHover::kGraphColumn, std::max(kNarrowestGraph, freeWidth - nameWidth));
    m_fittingColumns = false;
}
