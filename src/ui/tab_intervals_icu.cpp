#include "tab_intervals_icu.h"

#include <algorithm>
#include <numeric>
#include <utility>
#include "ui_tab_intervals_icu.h"

namespace {
// Age after which the week is fetched again when the tab is shown, or when
// the app comes back to the front (usually after editing the calendar).
constexpr qint64 kShowRefreshSeconds = 300;
constexpr qint64 kActivateRefreshSeconds = 30;
// While the tab stays open.
constexpr qint64 kOpenRefreshSeconds = 300;
} // namespace

#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QRegularExpression>
#include <QButtonGroup>
#include <QSettings>
#include <QMenu>
#include <QDebug>
#include <QApplication>
#include <QLabel>
#include <QPushButton>
#include <QLocale>
#include <QTimer>

#include "account.h"
#include "calendargrid.h"
#include "setting_keys.h"
#include "fitactivityreader.h"
#include "mmpcalculator.h"
#include "powerzones.h"
#include "util.h"
#include "importerworkoutzwo.h"
#include "logger.h"
#include "startbutton.h"

// ─────────────────────────────────────────────────────────────────────────────
// WASM test hooks: allow Playwright to inject credentials and trigger a
// calendar refresh without touching the real UI or QSettings.
//
// mt_setIntervalsCredentials(apiKey, athleteId) — writes the credentials
//   directly into the Account object on qApp and calls refreshCredentials()
//   so the service also picks them up.  This bypasses QSettings/localStorage
//   format concerns and works regardless of browser-storage backend.
//
// mt_intervalsRefresh() — queues an refresh() call on the Qt event
//   loop.  The test must wait for the next event-loop tick (e.g., 5 s) for
//   the request to be dispatched.
// ─────────────────────────────────────────────────────────────────────────────
#ifdef GC_WASM_BUILD
#include <emscripten.h>
#include <QPointer>

static QPointer<TabIntervalsIcu> g_intervalsTab;

extern "C" {

EMSCRIPTEN_KEEPALIVE
void mt_intervals_icu_do_refresh()
{
    if (g_intervalsTab)
        QMetaObject::invokeMethod(g_intervalsTab.data(), "refresh",
                                  Qt::QueuedConnection);
}

// Sets credentials directly on the Account object and propagates them to the
// service layer.  Called from JS via Module._mt_intervals_icu_set_credentials()
// with heap-allocated UTF-8 strings produced by the shim below.
EMSCRIPTEN_KEEPALIVE
void mt_intervals_icu_set_credentials(const char *apiKey, const char *athleteId)
{
    auto *account = qApp->property("Account").value<Account *>();
    if (account) {
        account->intervals_icu_api_key    = QString::fromUtf8(apiKey);
        account->intervals_icu_athlete_id = QString::fromUtf8(athleteId);
    }
    if (g_intervalsTab)
        g_intervalsTab->refreshCredentials();
}

} // extern "C"

EM_JS(void, js_exposeIntervalsTestApi, (), {
    window.mt_intervalsRefresh = function() {
        Module._mt_intervals_icu_do_refresh();
    };
    // Inject credentials directly into the running Account object, bypassing
    // QSettings so Playwright tests don't depend on the localStorage key format.
    //
    // Uses TextEncoder (browser-native) + Module.HEAPU8 / _malloc / _free so
    // this does not depend on any optional Emscripten EXPORTED_RUNTIME_METHODS.
    window.mt_setIntervalsCredentials = function(apiKey, athleteId) {
        var enc    = new TextEncoder();
        var keyBuf = enc.encode(String(apiKey   || "") + '\0');
        var idBuf  = enc.encode(String(athleteId || "") + '\0');
        var keyPtr = _malloc(keyBuf.length);
        var idPtr  = _malloc(idBuf.length);
        HEAPU8.set(keyBuf, keyPtr);
        HEAPU8.set(idBuf,  idPtr);
        Module._mt_intervals_icu_set_credentials(keyPtr, idPtr);
        _free(keyPtr);
        _free(idPtr);
    };
});
#endif

// ─────────────────────────────────────────────────────────────────────────────
TabIntervalsIcu::TabIntervalsIcu(QWidget *parent)
    : QWidget(parent)
    , ui(new Ui::TabIntervalsIcu)
    , m_service(new IntervalsIcuService(this))
    , m_rangeStart(QDate::currentDate())
{
    ui->setupUi(this);

    // Align week start to Monday
    const int dow = m_rangeStart.dayOfWeek(); // 1=Mon … 7=Sun
    m_rangeStart = m_rangeStart.addDays(1 - dow);
    updateWeekLabel();


#ifdef GC_WASM_BUILD
    g_intervalsTab = this;
    js_exposeIntervalsTestApi();
#endif
    m_updatedLabel = new QLabel(this);
    m_updatedLabel->setStyleSheet(QStringLiteral("color: #8d8d8d;"));
    ui->horizontalLayout_nav->addWidget(m_updatedLabel);
    auto *freshnessTimer = new QTimer(this);
    freshnessTimer->setInterval(30000);
    connect(freshnessTimer, &QTimer::timeout, this, [this]() {
        updateFreshnessLabel();
        // Counted from the last try, so an unreachable server is not asked every time.
        if (!m_triedAt.isValid() || m_triedAt.secsTo(QDateTime::currentDateTime()) >= kOpenRefreshSeconds)
            autoRefresh(kOpenRefreshSeconds);
    });
    freshnessTimer->start();
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive)
            autoRefresh(kActivateRefreshSeconds);
    });
    connect(ui->pushButton_prevWeek, &QPushButton::clicked,
            this, &TabIntervalsIcu::onPrevWeekClicked);
    connect(ui->pushButton_nextWeek, &QPushButton::clicked,
            this, &TabIntervalsIcu::onNextWeekClicked);
    m_startWorkout = makeStartButton(tr("Start workout"), this);
    m_startWorkout->setObjectName(QStringLiteral("pushButton_startWorkout"));
    m_startWorkout->setEnabled(false);
    ui->horizontalLayout_actions->addWidget(m_startWorkout, 0, Qt::AlignBottom);
    connect(m_startWorkout, &QPushButton::clicked, this, &TabIntervalsIcu::startPicked);
    m_thisWeekButton = new QPushButton(tr("Today"), this);
    m_thisWeekButton->setToolTip(tr("Back to today"));
    ui->horizontalLayout_nav->insertWidget(ui->horizontalLayout_nav->indexOf(ui->pushButton_nextWeek) + 1,
                                           m_thisWeekButton);
    connect(m_thisWeekButton, &QPushButton::clicked, this, [this] {
        if (m_monthView)
            showMonth(QDate::currentDate());
        else
            showWeek(currentMonday());
    });
    // Week or month: a pair of buttons, as in a desk calendar app.
    m_weekButton = new QPushButton(tr("Week"), this);
    m_monthButton = new QPushButton(tr("Month"), this);
    m_viewGroup = new QButtonGroup(this);
    for (QPushButton *button : {m_weekButton, m_monthButton}) {
        button->setCheckable(true);
        button->setStyleSheet(QStringLiteral("QPushButton:checked { background: #3f86d0; color: white; border: none; }"));
        m_viewGroup->addButton(button);
    }
    m_weekButton->setObjectName(QStringLiteral("pushButton_weekView"));
    m_monthButton->setObjectName(QStringLiteral("pushButton_monthView"));
    ui->horizontalLayout_nav->insertWidget(0, m_monthButton);
    ui->horizontalLayout_nav->insertWidget(0, m_weekButton);
    ui->horizontalLayout_nav->insertSpacing(2, 12);
    ui->pushButton_prevWeek->setText(QStringLiteral("\u25c0"));
    ui->pushButton_nextWeek->setText(QStringLiteral("\u25b6"));
    for (QPushButton *arrow : {ui->pushButton_prevWeek, ui->pushButton_nextWeek})
        arrow->setMaximumWidth(40);

    m_grid = new CalendarGrid(this);
    ui->verticalLayout->replaceWidget(ui->widget_calendarPlace, m_grid);
    delete ui->widget_calendarPlace;
    ui->widget_calendarPlace = nullptr;
    connect(m_grid, &CalendarGrid::activated, this, &TabIntervalsIcu::startPicked);
    connect(m_grid, &CalendarGrid::menuRequested, this, &TabIntervalsIcu::showPickedMenu);
    connect(m_grid, &CalendarGrid::selectionChanged, this, &TabIntervalsIcu::updateStartButton);

    const bool month = AppSettings::read(QSettings(), SettingKeys::Calendar::MonthView);
    (month ? m_monthButton : m_weekButton)->setChecked(true);
    if (month) {
        m_monthView = true;
        m_month = QDate(QDate::currentDate().year(), QDate::currentDate().month(), 1);
        m_rangeStart = m_month.addDays(1 - m_month.dayOfWeek());
    }
    connect(m_weekButton, &QPushButton::clicked, this, [this]() { setMonthView(false); });
    connect(m_monthButton, &QPushButton::clicked, this, [this]() { setMonthView(true); });
    updateWeekLabel();
    fillWeek();
}

// ─────────────────────────────────────────────────────────────────────────────
TabIntervalsIcu::~TabIntervalsIcu()
{
    delete ui;
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::refreshCredentials()
{
    auto *account = qApp->property("Account").value<Account *>();
    if (!account) {
        LOG_WARN("TabIntervalsIcu", QStringLiteral("refreshCredentials: Account property not available"));
        return;
    }

    m_service->setCredentials(account->intervals_icu_api_key,
                               account->intervals_icu_athlete_id);
    m_service->setAccessToken(account->intervals_icu_access_token);

    const bool hasCredentials = !account->intervals_icu_athlete_id.isEmpty() &&
        (!account->intervals_icu_api_key.isEmpty() ||
         !account->intervals_icu_access_token.isEmpty());

    if (!m_networkOnline) {
        setCalendarAvailable(false, tr("Offline: your planned workouts from Intervals.icu show again once you are back online."));
        return;
    }

    if (!hasCredentials) {
        // Clear any stale calendar data so the old content isn't visible.
        m_events.clear();
        m_eventsStart = QDate();
        fillWeek();
        m_grid->setEnabled(true);
        abortCalendarRequests();
        setBusy(false);
        setCalendarAvailable(false, tr("Sign in with Intervals.icu in Settings → Accounts to see your planned workouts here too."));
        return;
    }

    setCalendarAvailable(true);
    setStatus(QString());
    autoRefresh(kShowRefreshSeconds);
}

void TabIntervalsIcu::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    fillWeek();   // a ride saved since
    autoRefresh(kShowRefreshSeconds);
}

void TabIntervalsIcu::autoRefresh(qint64 maxAgeSeconds)
{
    if (!isVisible() || !m_calendarAvailable)
        return;
    if (m_calendarReply || m_downloadReply)
        return;
    if (maxAgeSeconds > 0 && m_loadedStart == m_rangeStart && m_loadedAt.isValid()
        && m_loadedAt.secsTo(QDateTime::currentDateTime()) < maxAgeSeconds)
        return;
    refresh();
}

void TabIntervalsIcu::updateFreshnessLabel()
{
    if (m_calendarReply) {
        m_updatedLabel->setText(tr("Updating..."));
        return;
    }
    if (!m_loadedAt.isValid() || m_loadedStart != m_rangeStart) {
        m_updatedLabel->clear();
        return;
    }
    const qint64 seconds = m_loadedAt.secsTo(QDateTime::currentDateTime());
    if (seconds < 60)
        m_updatedLabel->setText(tr("Updated just now"));
    else if (seconds < 3600)
        m_updatedLabel->setText(tr("Updated %n min ago", "", static_cast<int>(seconds / 60)));
    else
        m_updatedLabel->setText(tr("Updated at %1").arg(QLocale().toString(m_loadedAt.time(), QLocale::ShortFormat)));
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::setOnlineMode(bool isOnline)
{
    m_networkOnline = isOnline;
    if (!isOnline)
        abortCalendarRequests();
    refreshCredentials();
}

void TabIntervalsIcu::abortCalendarRequests()
{
    for (QNetworkReply **reply : {&m_calendarReply, &m_downloadReply}) {
        if (*reply) {
            (*reply)->abort();
            (*reply)->deleteLater();
            *reply = nullptr;
        }
    }
}

void TabIntervalsIcu::setCalendarAvailable(bool available, const QString &banner)
{
    m_calendarAvailable = available;
    ui->label_offline->setText(banner);
    ui->label_offline->setVisible(!available);
    // The week and your rides stay; what needs Intervals.icu goes.
    for (QWidget *control : std::initializer_list<QWidget *>{
             m_startWorkout, ui->label_status, m_updatedLabel})
        if (control)
            control->setVisible(available);
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::refresh()
{
    auto *account = qApp->property("Account").value<Account *>();
    if (!account) {
        setStatus(tr("Sign in with Intervals.icu in Settings → Accounts first."));
        return;
    }

    const bool hasCredentials = !account->intervals_icu_athlete_id.isEmpty() &&
        (!account->intervals_icu_api_key.isEmpty() ||
         !account->intervals_icu_access_token.isEmpty());
    if (!hasCredentials) {
        setStatus(tr("Sign in with Intervals.icu in Settings → Accounts first."));
        return;
    }

    // Drop any request in flight; disconnect first, as abort() emits finished().
    if (QNetworkReply *previous = std::exchange(m_calendarReply, nullptr)) {
        previous->disconnect(this);
        previous->abort();
        previous->deleteLater();
    }

    setBusy(true);
    m_triedAt = QDateTime::currentDateTime();
    m_updatedLabel->setText(tr("Updating..."));

    m_fetchingStart = m_rangeStart;
    const QDate newest = m_rangeStart.addDays(rangeDays() - 1);
    m_calendarReply = m_service->fetchCalendar(m_rangeStart, newest);
    if (!m_calendarReply) {
        setBusy(false);
        setStatus(tr("Network error: could not initiate calendar request."));
        LOG_WARN("TabIntervalsIcu",
                 QStringLiteral("refresh: fetchCalendar returned null reply"));
        return;
    }
    connect(m_calendarReply, &QNetworkReply::finished,
            this, &TabIntervalsIcu::onCalendarFetchFinished);
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::onPrevWeekClicked()
{
    if (m_monthView)
        showMonth(m_month.addMonths(-1));
    else
        showWeek(m_rangeStart.addDays(-7));
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::onNextWeekClicked()
{
    if (m_monthView)
        showMonth(m_month.addMonths(1));
    else
        showWeek(m_rangeStart.addDays(7));
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::startPicked()
{
    const CalendarGrid::Entry *picked = m_grid->selectedEntry();
    if (!picked || m_downloadReply)
        return;
    if (picked->dimmed)
        setStatus(picked->toolTip);
    else if (picked->plan)
        emit startRequested(Workout(*picked->plan));   // a copy: a refresh replaces the entries
    else
        downloadPicked(true);
}

void TabIntervalsIcu::addPickedToLibrary()
{
    if (m_grid->selectedEntry() && !m_downloadReply)
        downloadPicked(false);
}

void TabIntervalsIcu::downloadPicked(bool thenStart)
{
    const CalendarGrid::Entry *picked = m_grid->selectedEntry();
    const QString eventId = picked->eventId;
    m_startDownloaded = thenStart;

    setBusy(true);
    setStatus(tr("Downloading workout file…"));

    // Capture workout name now so a mid-flight selection change can't
    // affect which file name we write.
    m_pendingWorkoutName = picked->name.isEmpty() ? QStringLiteral("intervals_workout") : picked->name;

    // No other pick while it downloads.
    m_grid->setEnabled(false);

    m_downloadReply = m_service->downloadEventZwo(eventId);
    updateStartButton();
    connect(m_downloadReply, &QNetworkReply::finished,
            this, &TabIntervalsIcu::onWorkoutDownloadFinished);
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::onCalendarFetchFinished()
{
    setBusy(false);

    if (!m_calendarReply)
        return;

    if (m_calendarReply->error() != QNetworkReply::NoError) {
        const QString errMsg = m_calendarReply->errorString();
        LOG_WARN("TabIntervalsIcu",
                 QStringLiteral("Calendar fetch failed: ") + errMsg);
        setStatus(tr("Error fetching calendar: %1").arg(errMsg));
        m_calendarReply->deleteLater();
        m_calendarReply = nullptr;
        updateFreshnessLabel();
        return;
    }

    const QByteArray data = m_calendarReply->readAll();
    m_calendarReply->deleteLater();
    m_calendarReply = nullptr;

    const QList<IntervalsIcuService::CalendarEvent> events =
        IntervalsIcuService::parseEvents(data);

    populateTable(events);
    m_loadedStart = m_fetchingStart;
    m_loadedAt = QDateTime::currentDateTime();
    updateFreshnessLabel();

    if (events.isEmpty()) {
        setStatus(m_monthView ? tr("No events found for this month.") : tr("No events found for this week."));
    } else {
        setStatus(QString());
    }
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::onWorkoutDownloadFinished()
{
    setBusy(false);

    if (!m_downloadReply)
        return;

    if (m_downloadReply->error() != QNetworkReply::NoError) {
        const QString errMsg = m_downloadReply->errorString();
        LOG_WARN("TabIntervalsIcu",
                 QStringLiteral("Workout download failed: ") + errMsg);
        setStatus(tr("Error downloading workout: %1").arg(errMsg));
        m_downloadReply->deleteLater();
        m_downloadReply = nullptr;
        m_grid->setEnabled(true);
        updateStartButton();
        return;
    }

    const QByteArray zwoData = m_downloadReply->readAll();
    m_downloadReply->deleteLater();
    m_downloadReply = nullptr;

    m_grid->setEnabled(true);
    updateStartButton();

    // Intervals.icu exports an empty <workout/> when it could not read the
    // steps (e.g. "10min 80%" instead of "10m 80%"): say so instead of saving
    // a file the library then silently rejects.
    const Workout downloaded = ImporterWorkoutZwo::importFromByteArray(zwoData, m_pendingWorkoutName);
    if (downloaded.getLstInterval().isEmpty()) {
        LOG_WARN("TabIntervalsIcu", QStringLiteral("Workout '%1' has no steps in Intervals.icu; not imported")
                                        .arg(m_pendingWorkoutName));
        setStatus(tr("'%1' has no steps in Intervals.icu (its graph there is empty), so there is nothing to ride. "
                     "Write each step as a duration and a target, for example 10m 80%.").arg(m_pendingWorkoutName));
        return;
    }

    if (m_startDownloaded) {
        setStatus(QString());
        emit startRequested(downloaded);
        return;
    }

    // Use the name captured when the download was started
    QString workoutName = m_pendingWorkoutName;

    // Sanitise for filesystem use (strip leading/trailing whitespace, then
    // replace everything except safe characters with underscores)
    workoutName = workoutName.trimmed();
    workoutName.replace(QRegularExpression("[^A-Za-z0-9_\\-.]"), "_");

    if (workoutName.isEmpty())
        workoutName = "intervals_workout";

    const QString dir =
        Util::getSystemPathWorkout() + QDir::separator() + "intervals_icu";
    if (!QDir().mkpath(dir)) {
        setStatus(tr("Could not create workout directory: %1").arg(dir));
        return;
    }

    const QString filePath =
        dir + QDir::separator() + workoutName + ".zwo";

    QFile file(filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        setStatus(tr("Could not save workout file: %1").arg(filePath));
        return;
    }
    file.write(zwoData);
    file.close();

    setStatus(tr("Workout saved: %1").arg(workoutName + ".zwo"));
    emit workoutDownloaded(workoutName);
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::updateWeekLabel()
{
    const QDate today = QDate::currentDate();
    bool showsToday = false;
    if (m_monthView) {
        ui->label_week->setText(QLocale().standaloneMonthName(m_month.month()) + QLatin1Char(' ') + QString::number(m_month.year()));
        showsToday = m_month.month() == today.month() && m_month.year() == today.year();
    } else {
        const QDate weekEnd = m_rangeStart.addDays(6);
        ui->label_week->setText(m_rangeStart.toString("d MMM") + " – " + weekEnd.toString("d MMM yyyy"));
        showsToday = m_rangeStart == currentMonday();
    }
    ui->pushButton_prevWeek->setToolTip(m_monthView ? tr("Previous month") : tr("Previous week"));
    ui->pushButton_nextWeek->setToolTip(m_monthView ? tr("Next month") : tr("Next week"));
    if (m_thisWeekButton)
        m_thisWeekButton->setEnabled(!showsToday && ui->pushButton_prevWeek->isEnabled());
}

QDate TabIntervalsIcu::currentMonday()
{
    const QDate today = QDate::currentDate();
    return today.addDays(1 - today.dayOfWeek());
}

void TabIntervalsIcu::setMonthView(bool month)
{
    QSettings settings;
    AppSettings::write(settings, SettingKeys::Calendar::MonthView, month);
    if (month == m_monthView)
        return;
    // The month holding the week shown, or the week of today in that month
    // (else its first week).
    if (month) {
        const QDate day = m_rangeStart.addDays(3);
        showMonth(day);
    } else {
        const QDate today = QDate::currentDate();
        const bool todayInMonth = today.month() == m_month.month() && today.year() == m_month.year();
        const QDate day = todayInMonth ? today : m_month;
        showWeek(day.addDays(1 - day.dayOfWeek()));
    }
}

void TabIntervalsIcu::showMonth(const QDate &day)
{
    m_monthView = true;
    m_month = QDate(day.year(), day.month(), 1);
    showRange(m_month.addDays(1 - m_month.dayOfWeek()));
}

void TabIntervalsIcu::showWeek(const QDate &monday)
{
    m_monthView = false;
    showRange(monday);
}

void TabIntervalsIcu::showRange(const QDate &firstDay)
{
    m_rangeStart = firstDay;
    updateWeekLabel();
    m_events.clear();
    m_eventsStart = QDate();
    m_loadedStart = QDate();
    fillWeek();
    autoRefresh(0);
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::populateTable(
    const QList<IntervalsIcuService::CalendarEvent> &events)
{
    m_events = events;
    m_eventsStart = m_fetchingStart;
    fillWeek();
}

QVector<float> TabIntervalsIcu::rideGraph(const QString &fitPath, int ftp)
{
    const QDateTime modified = QFileInfo(fitPath).lastModified();
    RideGraph &cached = m_rideGraphs[fitPath];
    if (cached.modified == modified && !cached.powerFtp.isEmpty())
        return cached.powerFtp;
    cached.modified = modified;
    cached.powerFtp.clear();
    const QVector<int> watts = MmpCalculator::readPowerSeries(fitPath);
    if (watts.isEmpty() || ftp <= 0 || std::all_of(watts.cbegin(), watts.cend(), [](int w) { return w <= 0; }))
        return {};
    constexpr qsizetype kBars = 96;
    const qsizetype bars = std::min(kBars, watts.size());
    cached.powerFtp.resize(bars);
    for (qsizetype bar = 0; bar < bars; ++bar) {
        const qsizetype from = bar * watts.size() / bars;
        const qsizetype to = std::max(from + 1, (bar + 1) * watts.size() / bars);
        const double sum = std::accumulate(watts.cbegin() + from, watts.cbegin() + to, 0.0);
        cached.powerFtp[bar] = static_cast<float>(sum / static_cast<double>(to - from) / ftp);
    }
    return cached.powerFtp;
}

void TabIntervalsIcu::fillWeek()
{
    if (!m_grid)
        return;
    const auto *account = qApp->property("Account").value<Account *>();
    const int ftp = account ? account->FTP : 0;
    m_grid->setZoneBounds(PowerZones::boundsPct(account ? account->power_zones_pct : QList<int>{}));
    QVector<CalendarGrid::Entry> entries;
    const QDate lastDay = m_rangeStart.addDays(rangeDays() - 1);
    QVector<QDateTime> startTimes;
    const QDir history(Util::getSystemPathHistory());
    for (const QString &file : history.entryList({QStringLiteral("*.fit")}, QDir::Files)) {
        const QDate day = FitActivityReader::dateFromFileName(file);
        if (!day.isValid() || day < m_rangeStart || day > lastDay)
            continue;
        const WorkoutHistorySummary ride = FitActivityReader::readFile(history.filePath(file));
        if (!ride.valid)
            continue;
        CalendarGrid::Entry entry;
        entry.date = day;
        entry.name = ride.workoutName;
        entry.type = tr("Ridden");
        entry.durationSec = ride.durationSec;
        entry.ridden = true;
        entry.ridePowerFtp = rideGraph(history.filePath(file), ftp);
        entries.append(entry);
        startTimes.append(ride.startTime);
    }
    for (const CalendarGrid::Entry &preview : std::as_const(m_previewEntries))
        if (preview.date >= m_rangeStart && preview.date <= lastDay) {
            entries.append(preview);
            startTimes.append(QDateTime());
        }
    if (m_eventsStart == m_rangeStart)
        for (const IntervalsIcuService::CalendarEvent &ev : std::as_const(m_events)) {
            CalendarGrid::Entry entry;
            entry.date = ev.date;
            entry.name = ev.name;
            entry.type = ev.type;
            entry.durationSec = ev.duration_sec;
            entry.eventId = ev.isDownloadableWorkout() ? ev.id : QString();
            if (!ev.workoutZwo.isEmpty()) {
                const Workout steps = ImporterWorkoutZwo::importFromByteArray(ev.workoutZwo, ev.name);
                if (steps.getNbInterval() > 0)
                    entry.plan = steps;
            }
            // Intervals.icu gives a workout it could not read (no steps) no duration.
            if (ev.isDownloadableWorkout() && ev.duration_sec <= 0) {
                entry.dimmed = true;
                entry.toolTip = tr("No steps in Intervals.icu (its graph there is empty). "
                                   "Write each step as a duration and a target, for example 10m 80%.");
            }
            entries.append(entry);
            startTimes.append(QDateTime());
        }
    // Day by day; on each, what you rode (in order) before what is planned.
    QVector<int> order(entries.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        if (entries.at(a).date != entries.at(b).date)
            return entries.at(a).date < entries.at(b).date;
        if (entries.at(a).ridden != entries.at(b).ridden)
            return entries.at(a).ridden;
        return startTimes.at(a) < startTimes.at(b);
    });
    QVector<CalendarGrid::Entry> sorted;
    sorted.reserve(entries.size());
    for (const int index : std::as_const(order))
        sorted.append(entries.at(index));
    m_grid->setRange(m_rangeStart, rangeDays() / 7, m_monthView ? m_month : QDate());
    m_grid->setEntries(sorted);
    pickToday();
    updateStartButton();
}

void TabIntervalsIcu::pickToday()
{
    if (m_grid->selectedEntry())
        return;
    const QDate today = QDate::currentDate();
    for (const CalendarGrid::Entry &entry : m_grid->entries())
        if (entry.date == today && !entry.eventId.isEmpty() && !entry.dimmed) {
            m_grid->select(entry.eventId);
            return;
        }
}

void TabIntervalsIcu::setSelectsForCourse(bool selects)
{
    m_selectsForCourse = selects;
    m_startWorkout->setIcon(selects ? QIcon() : startIcon());
    updateStartButton();
}

void TabIntervalsIcu::updateStartButton()
{
    const CalendarGrid::Entry *picked = m_grid->selectedEntry();
    m_startWorkout->setEnabled(picked && !picked->dimmed && !m_downloadReply);
    QString name = picked ? picked->name : QString();
    name.replace(QLatin1Char('&'), QLatin1String("&&"));
    if (m_selectsForCourse)
        m_startWorkout->setText(picked ? tr("Select %1").arg(name) : tr("Select workout"));
    else
        m_startWorkout->setText(picked ? tr("Start %1").arg(name) : tr("Start workout"));
    m_startWorkout->setToolTip(picked ? picked->toolTip : tr("Click a planned workout first"));
}

void TabIntervalsIcu::showPickedMenu(const QPoint &globalPos)
{
    auto *menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const bool ready = m_startWorkout->isEnabled();
    menu->addAction(m_selectsForCourse ? tr("Select workout") : tr("Start workout"), this, &TabIntervalsIcu::startPicked)->setEnabled(ready);
    menu->addAction(tr("Add to my workouts"), this, &TabIntervalsIcu::addPickedToLibrary)->setEnabled(ready);
    menu->popup(globalPos);
}

void TabIntervalsIcu::showPreview(const QVector<CalendarGrid::Entry> &entries)
{
    m_previewEntries = entries;
    setCalendarAvailable(true);
    ui->label_status->clear();
    m_loadedStart = m_rangeStart;
    m_loadedAt = QDateTime::currentDateTime();
    updateFreshnessLabel();
    fillWeek();
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::setStatus(const QString &msg)
{
    ui->label_status->setText(msg);
}

// ─────────────────────────────────────────────────────────────────────────────
void TabIntervalsIcu::setBusy(bool busy)
{
    ui->pushButton_prevWeek->setEnabled(!busy);
    ui->pushButton_nextWeek->setEnabled(!busy);
    updateWeekLabel();   // "This week" follows the arrows
}
