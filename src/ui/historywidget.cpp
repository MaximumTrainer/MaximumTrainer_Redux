#include "historywidget.h"

#include "courseridesummary.h"
#include "weeklysummarywidget.h"
#include "asyncdialogs.h"
#include "workouthistorymodel.h"
#include "historyfilterproxymodel.h"
#include "activitydetaildialog.h"
#include "ridehistory.h"
#include "run_in_background.h"
#include "fitactivitydetailreader.h"
#include "criticalpowerdialog.h"
#include "pmccalculator.h"
#include "pmcdialog.h"
#include "util.h"
#include "account.h"
#include "concept2_client.h"
#include "concept2_uploader.h"
#include "usage_stats.h"

#include <QTableView>
#include <QLabel>
#include <QPushButton>
#include <QLineEdit>
#include <QDateEdit>
#include <QMenu>
#include <QAction>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QFrame>
#include <QStringList>
#include <QApplication>
#include <QWidget>

HistoryWidget::HistoryWidget(QWidget *parent)
    : QWidget(parent)
{
    setupUi();
}

void HistoryWidget::setupUi()
{
    // ── Workout History tab ──────────────────────────────────────────────────
    auto *histTab = new QWidget(this);
    m_model = new WorkoutHistoryModel(this);

    m_proxy = new HistoryFilterProxyModel(this);
    m_proxy->setSourceModel(m_model);
    m_proxy->setSortRole(Qt::UserRole);

    m_tableView = new QTableView(histTab);
    m_tableView->setModel(m_proxy);
    m_tableView->setSortingEnabled(true);
    m_tableView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tableView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tableView->setAlternatingRowColors(true);
    m_tableView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tableView->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    // The workout name takes the spare width, not the last column (Calories).
    m_tableView->horizontalHeader()->setSectionResizeMode(WorkoutHistoryModel::ColWorkout, QHeaderView::Stretch);
    m_tableView->verticalHeader()->hide();
    m_tableView->sortByColumn(0, Qt::DescendingOrder);
    m_tableView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(m_tableView, &QTableView::doubleClicked, this, &HistoryWidget::openDetail);
    connect(m_tableView, &QTableView::customContextMenuRequested,
            this, &HistoryWidget::showHistoryContextMenu);

    m_contextMenu = new QMenu(this);
    QAction *refreshAction = m_contextMenu->addAction(QIcon(QStringLiteral(":/image/icon/refresh")), tr("Refresh"));
    connect(refreshAction, &QAction::triggered, this, &HistoryWidget::loadHistory);
#ifndef GC_WASM_BUILD
    QAction *folderAction = m_contextMenu->addAction(tr("Open rides folder"));
    connect(folderAction, &QAction::triggered, this, &HistoryWidget::openFolderRequested);
#endif
    m_concept2Action = m_contextMenu->addAction(tr("Upload to Concept2 Logbook"));
    connect(m_concept2Action, &QAction::triggered, this, &HistoryWidget::uploadSelectedToConcept2);
    m_contextMenu->addSeparator();
    m_deleteAction = m_contextMenu->addAction(QIcon(QStringLiteral(":/image/icon/delete")), tr("Delete"));
    connect(m_deleteAction, &QAction::triggered, this, &HistoryWidget::deleteSelected);

    m_cpBtn = new QPushButton(tr("Power Curve"), histTab);
    connect(m_cpBtn, &QPushButton::clicked, this, &HistoryWidget::openCriticalPowerDialog);

    m_pmcBtn = new QPushButton(tr("Performance Chart"), histTab);
    m_pmcBtn->setMaximumWidth(160);
    connect(m_pmcBtn, &QPushButton::clicked, this, &HistoryWidget::openPmcDialog);

    m_statusLabel = new QLabel(histTab);

    auto *toolBar = new QHBoxLayout();
    toolBar->addWidget(m_cpBtn);
    toolBar->addWidget(m_pmcBtn);
    toolBar->addStretch();

    // ── Search + date-range filter row ───────────────────────────────────────
    m_searchEdit = new QLineEdit(histTab);
    m_searchEdit->setPlaceholderText(tr("Search by workout name…"));
    m_searchEdit->setClearButtonEnabled(true);
    connect(m_searchEdit, &QLineEdit::textChanged, this, &HistoryWidget::applyFilters);

    // Default range: the last year up to today. clearFilters() restores these.
    m_fromDate = new QDateEdit(histTab);
    m_fromDate->setCalendarPopup(true);
    m_fromDate->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    m_fromDate->setDate(QDate::currentDate().addYears(-1));
    m_toDate = new QDateEdit(histTab);
    m_toDate->setCalendarPopup(true);
    m_toDate->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
    m_toDate->setDate(QDate::currentDate());
    connect(m_fromDate, &QDateEdit::dateChanged, this, &HistoryWidget::applyFilters);
    connect(m_toDate,   &QDateEdit::dateChanged, this, &HistoryWidget::applyFilters);

    auto *clearBtn = new QPushButton(tr("Clear filters"), histTab);
    connect(clearBtn, &QPushButton::clicked, this, &HistoryWidget::clearFilters);

    auto *filterBar = new QHBoxLayout();
    filterBar->addWidget(m_searchEdit, 1);
    filterBar->addWidget(new QLabel(tr("From:"), histTab));
    filterBar->addWidget(m_fromDate);
    filterBar->addWidget(new QLabel(tr("To:"), histTab));
    filterBar->addWidget(m_toDate);
    filterBar->addWidget(clearBtn);

    m_weekly = new WeeklySummaryWidget(histTab);
    auto *histLayout = new QVBoxLayout(histTab);
    histLayout->addWidget(m_weekly);
    histLayout->setContentsMargins(8, 8, 8, 8);
    histLayout->setSpacing(6);
    histLayout->addLayout(toolBar);

    // The stats above, the rides below.
    auto *line = new QFrame(histTab);
    line->setFrameShape(QFrame::HLine);
    line->setFrameShadow(QFrame::Sunken);
    auto *historyTitle = new QLabel(tr("History"), histTab);
    QFont titleFont = historyTitle->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 3);
    titleFont.setBold(true);
    historyTitle->setFont(titleFont);
    auto *historyRow = new QHBoxLayout();
    historyRow->addWidget(historyTitle);
    historyRow->addSpacing(8);
    historyRow->addWidget(m_statusLabel);
    historyRow->addStretch();
    histLayout->addSpacing(4);
    histLayout->addWidget(line);
    histLayout->addLayout(historyRow);
    histLayout->addLayout(filterBar);
    histLayout->addWidget(m_tableView);

    // Push the initial date range into the proxy so the default filter is active
    // before the first load (the date editors' signals only fire on user change).
    applyFilters();

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->addWidget(histTab);
}

void HistoryWidget::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    if (!m_loaded)
        loadHistory();
}

void HistoryWidget::loadHistory()
{
    m_loaded = true;
    const QString historyPath = Util::getSystemPathHistory();
    if (!QDir(historyPath).exists()) {
        m_statusLabel->setText(tr("History folder not found: %1").arg(historyPath));
        return;
    }
    if (m_model->history().isEmpty()) {
        m_statusLabel->setText(tr("Loading…"));
        m_cpBtn->setEnabled(false);
        m_pmcBtn->setEnabled(false);
    }
    const int generation = ++m_loadGeneration;
    runInBackground(this, [historyPath, cache = RideHistory::cacheFilePath()] {
        return RideHistory::read(historyPath, cache);
    }, [this, generation](const QList<WorkoutHistorySummary> &history) {
        if (generation == m_loadGeneration)
            showHistory(history);
    });
}

void HistoryWidget::showHistory(const QList<WorkoutHistorySummary> &history)
{
    QList<WorkoutHistorySummary> summaries = history;
    summaries.removeIf([](const WorkoutHistorySummary &ride) { return !ride.valid && ride.workoutName.isEmpty(); });
    m_cpBtn->setEnabled(true);
    m_pmcBtn->setEnabled(true);
    m_model->setHistory(summaries);
    m_weekly->setHistory(summaries);
    if (!m_dateRangeInitialized) {
        m_dateRangeInitialized = true;
        resetDateRange();
    }

    if (summaries.isEmpty())
        m_statusLabel->setText(tr("No activities found in %1").arg(Util::getSystemPathHistory()));
    else
        updateStatus();
}

void HistoryWidget::updateStatus()
{
    const int total = m_model->history().size();
    if (total == 0)
        return;  // keep the load-time "no activities / folder not found" message
    const int shown = m_proxy->rowCount();
    if (shown == total)
        m_statusLabel->setText(total == 1 ? tr("1 activity") : tr("%1 activities").arg(total));
    else
        m_statusLabel->setText(tr("Showing %1 of %2 activities").arg(shown).arg(total));
}

void HistoryWidget::openCriticalPowerDialog()
{
    const QList<WorkoutHistorySummary> &history = m_model->history();
    // Shown non-modally via open() — exec() is fatal on WASM.
    auto *dlg = new CriticalPowerDialog(history, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->open();
}

void HistoryWidget::openPmcDialog()
{
    const QList<PmcPoint> points = PmcCalculator::compute(m_model->history());
    auto *dlg = new PmcDialog(points, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->open();
}

void HistoryWidget::applyFilters()
{
    if (!m_proxy)
        return;
    m_proxy->setNameFilter(m_searchEdit->text());
    m_proxy->setDateRange(m_fromDate->date(), m_toDate->date());
    updateStatus();
}

void HistoryWidget::clearFilters()
{
    m_searchEdit->clear();
    resetDateRange();
    applyFilters();
}

// Default range covers every activity, so no ride is hidden until the user
// narrows it.
void HistoryWidget::resetDateRange()
{
    QDate earliest = QDate::currentDate();
    for (const WorkoutHistorySummary &summary : m_model->history())
        if (summary.startTime.isValid() && summary.startTime.date() < earliest)
            earliest = summary.startTime.date();
    m_fromDate->setDate(earliest);
    m_toDate->setDate(QDate::currentDate());
}

const WorkoutHistorySummary *HistoryWidget::summaryForProxyRow(const QModelIndex &proxyIndex) const
{
    if (!proxyIndex.isValid())
        return nullptr;
    const QModelIndex src = m_proxy->mapToSource(proxyIndex);
    const int row = src.row();
    const QList<WorkoutHistorySummary> &history = m_model->history();
    if (row < 0 || row >= history.size())
        return nullptr;
    return &history.at(row);
}

void HistoryWidget::openDetail(const QModelIndex &proxyIndex)
{
    const WorkoutHistorySummary *summary = summaryForProxyRow(proxyIndex);
    if (!summary)
        return;

    QApplication::setOverrideCursor(Qt::WaitCursor);
    const WorkoutHistoryDetail detail = FitActivityDetailReader::readFile(summary->filePath);
    QApplication::restoreOverrideCursor();

    if (!detail.valid) {
        AsyncDialogs::information(this, tr("Activity Detail"),
                                  tr("No detailed record data could be read from this activity."));
        return;
    }

    auto *dlg = new ActivityDetailDialog(*summary, detail, this);
    dlg->setWindowModality(Qt::ApplicationModal);
    connect(dlg, &QDialog::finished, dlg, &QObject::deleteLater);
    dlg->show();  // the dialog restores its own last geometry/state
}

void HistoryWidget::showHistoryContextMenu(const QPoint &pos)
{
    const QModelIndex index = m_tableView->indexAt(pos);
    if (index.isValid()) {
        m_tableView->selectRow(index.row());  // operate on the right-clicked row
        m_deleteAction->setEnabled(true);
    } else {
        m_deleteAction->setEnabled(false);     // Refresh still available on empty area
    }
    // Rowing mode only: rowing activities not yet in the Logbook, when it is linked.
    const WorkoutHistorySummary *summary = index.isValid() ? summaryForProxyRow(index) : nullptr;
    const auto *account = qApp->property("Account").value<Account *>();
    m_concept2Action->setVisible(summary && summary->rowing && account && account->rowing_mode
                                 && Concept2::uploadAvailable()
                                 && Concept2Uploader::uploadedResultId(summary->filePath) == 0);
    m_contextMenu->popup(m_tableView->viewport()->mapToGlobal(pos));
}

void HistoryWidget::uploadSelectedToConcept2()
{
    const QModelIndexList selected = m_tableView->selectionModel()->selectedRows();
    auto *network = qApp->property("NetworkManagerWS").value<QNetworkAccessManager *>();
    const WorkoutHistorySummary *summary = selected.isEmpty() ? nullptr : summaryForProxyRow(selected.first());
    if (!summary || !network)
        return;

    Concept2Client *client = Concept2Client::fromSavedLink(network, this);
    auto *uploader = new Concept2Uploader(client, this);
    connect(uploader, &Concept2Uploader::finished, this,
            [this, client, uploader](Concept2Uploader::Outcome outcome, qint64, const QString &message) {
                uploader->deleteLater();
                client->deleteLater();
                if (outcome == Concept2Uploader::Outcome::Uploaded)
                    UsageStats::note(UsageStats::Each::UploadConcept2);
                if (outcome == Concept2Uploader::Outcome::Uploaded
                    || outcome == Concept2Uploader::Outcome::AlreadyUploaded)
                    AsyncDialogs::information(this, tr("Concept2 Logbook"), message);
                else
                    AsyncDialogs::warning(this, tr("Concept2 Logbook"), message);
            });
    uploader->upload(summary->filePath, Concept2Uploader::defaultExtras());
}

void HistoryWidget::deleteSelected()
{
    const QModelIndexList selected = m_tableView->selectionModel()->selectedRows();
    if (selected.isEmpty())
        return;

    const WorkoutHistorySummary *summary = summaryForProxyRow(selected.first());
    if (!summary)
        return;

    const QString filePath = summary->filePath;
    const QString name = summary->workoutName;

    AsyncDialogs::question(
        this, tr("Delete Activity"),
        tr("Permanently delete this activity from disk?\n\n%1\n%2")
            .arg(name, QFileInfo(filePath).fileName()),
        [this, filePath]() {
        if (!QFile::remove(filePath)) {
            AsyncDialogs::warning(this, tr("Delete Activity"),
                                  tr("Could not delete the file:\n%1").arg(filePath));
            return;
        }
        QFile::remove(CourseRideSummary::pathFor(filePath));   // a course ride's splits, if any

        loadHistory();
    });
}
