#include "dialoglogin.h"
#include "aboutyoupage.h"
#include "app_settings.h"
#include "config_defaults.h"
#include "account_profiles.h"
#include "account_scope.h"
#include "achievementsync.h"
#include "setting_keys.h"
#include "settingssync.h"
#include "usage_stats.h"
#include "ui_dialoglogin.h"

#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QRegularExpression>
#include <QSettings>
#include <QUrl>
#include <QUuid>

#include "logger.h"

#include "environnement.h"
#include "util.h"
#include "xmlutil.h"
#include "intervalsicudao.h"
#include "extrequest.h"
#include "credential_store.h"
#include "intervals_icu_oauth_flow.h"
#include "asyncdialogs.h"

// ─────────────────────────────────────────────────────────────────────────────
// WASM: Emscripten bridge for the OAuth popup flow.
//
// Two C functions are exported to JavaScript:
//   mt_wasm_oauth_code_received_impl(code, state) — called by the message
//     listener when oauth_callback.html posts the authorization code back.
//   mt_trigger_wasm_oauth_login_impl() — Playwright test hook; triggers the
//     OAuth popup exactly as if the user clicked "Sign in with Intervals.icu".
//
// Two EM_JS functions are compiled into the module:
//   js_openOAuthPopup(authUrl) — opens the authorization popup and registers
//     the message listener that calls mt_wasm_oauth_code_received_impl.
//   js_exposeWasmOAuthBridge() — sets window.mt_wasmOAuthReady and
//     window.mt_triggerOAuthLogin() for Playwright and other test harnesses.
// ─────────────────────────────────────────────────────────────────────────────
#ifdef GC_WASM_BUILD
#include <emscripten.h>
#include <QPointer>

static QPointer<DialogLogin> g_loginDialog;

extern "C" {

EMSCRIPTEN_KEEPALIVE
void mt_wasm_oauth_code_received_impl(const char *code, const char *state)
{
    if (!g_loginDialog) return;
    QMetaObject::invokeMethod(g_loginDialog.data(), "onWasmOAuthCodeReceived",
                              Qt::QueuedConnection,
                              Q_ARG(QString, QString::fromUtf8(code)),
                              Q_ARG(QString, QString::fromUtf8(state)));
}

EMSCRIPTEN_KEEPALIVE
void mt_trigger_wasm_oauth_login_impl()
{
    if (!g_loginDialog) return;
    QMetaObject::invokeMethod(g_loginDialog.data(), "onWasmOAuthLoginClicked",
                              Qt::QueuedConnection);
}

} // extern "C"

// Open the Intervals.icu OAuth authorization URL in a browser popup and
// register a message listener to receive the code from oauth_callback.html.
EM_JS(void, js_openOAuthPopup, (const char *authUrlCStr), {
    var authUrl = UTF8ToString(authUrlCStr);

    // Remove any stale listener from a previous login attempt.
    if (window._mtOAuthMsgListener) {
        window.removeEventListener('message', window._mtOAuthMsgListener);
        window._mtOAuthMsgListener = null;
    }

    // Expected origin of the oauth_callback.html page (same GitHub Pages host).
    var expectedOrigin = 'https://maximumtrainer.github.io';

    window._mtOAuthMsgListener = function onOAuthMessage(event) {
        // Reject messages from unexpected origins.
        if (event.origin !== expectedOrigin && event.origin !== window.location.origin)
            return;
        if (!event.data || typeof event.data !== 'object') return;
        if (!Object.prototype.hasOwnProperty.call(event.data, 'mt_oauth_code')) return;

        window.removeEventListener('message', window._mtOAuthMsgListener);
        window._mtOAuthMsgListener = null;

        var code  = String(event.data.mt_oauth_code  || "");
        var state = String(event.data.mt_oauth_state || "");
        var err   = String(event.data.mt_oauth_error || "");

        if (err) {
            // Forward error to C++ as an empty code so the state-mismatch / empty
            // code paths in onWasmOAuthCodeReceived() invoke onOAuthFailed().
            code = "";
        }

        // Marshal code and state strings into Emscripten heap and call C++.
        var enc      = new TextEncoder();
        var codeBuf  = enc.encode(code  + '\0');
        var stateBuf = enc.encode(state + '\0');
        var codePtr  = _malloc(codeBuf.length);
        var statePtr = _malloc(stateBuf.length);
        HEAPU8.set(codeBuf,  codePtr);
        HEAPU8.set(stateBuf, statePtr);
        Module._mt_wasm_oauth_code_received_impl(codePtr, statePtr);
        _free(codePtr);
        _free(statePtr);
    };
    // Register the listener BEFORE opening the popup so that an immediate
    // redirect (e.g., when the user is already logged in at intervals.icu)
    // does not race with listener registration.
    window.addEventListener('message', window._mtOAuthMsgListener);

    var popup = window.open(authUrl, 'mt_oauth_login',
                            'width=600,height=720,menubar=no,toolbar=no,resizable=yes');
    if (!popup) {
        // Popup was blocked.  Remove the listener and send the real OAuth
        // state with an empty code so that the state check in C++ passes and
        // we reach the "empty authorization code" → onOAuthFailed() branch.
        // Sending empty state would incorrectly trigger the CSRF-warning path.
        window.removeEventListener('message', window._mtOAuthMsgListener);
        window._mtOAuthMsgListener = null;

        var stateParam = "";
        try {
            stateParam = new URL(authUrl).searchParams.get('state') || "";
        } catch (e) {}

        var enc      = new TextEncoder();
        var codeBuf  = enc.encode('\0');
        var stateBuf = enc.encode(stateParam + '\0');
        var codePtr  = _malloc(codeBuf.length);
        var statePtr = _malloc(stateBuf.length);
        HEAPU8.set(codeBuf,  codePtr);
        HEAPU8.set(stateBuf, statePtr);
        Module._mt_wasm_oauth_code_received_impl(codePtr, statePtr);
        _free(codePtr);
        _free(statePtr);
    }
});

// Expose the WASM OAuth bridge to JavaScript for testing.
// window.mt_wasmOAuthReady — boolean, true once the login dialog is set up.
// window.mt_triggerOAuthLogin() — triggers the OAuth login popup (Playwright hook).
EM_JS(void, js_exposeWasmOAuthBridge, (), {
    window.mt_wasmOAuthReady = true;

    window.mt_triggerOAuthLogin = function() {
        Module._mt_trigger_wasm_oauth_login_impl();
    };
});
#endif // GC_WASM_BUILD


void DialogLogin::changeEvent(QEvent *event) {

    if (event->type() == QEvent::LanguageChange)
        ui->label_version->setText(Environnement::getVersion() );

}

DialogLogin::DialogLogin(QWidget *parent, bool testMode, bool pickAccount)
    : QDialog(parent), ui(new Ui::DialogLogin)
{
    ui->setupUi(this);

#ifndef Q_OS_WASM
    // Qt WASM platform plugin does not support setWindowFlags/setParent;
    // omit this call to avoid the "This plugin does not support setParent!" warning.
    this->setWindowFlags(Qt::WindowTitleHint | Qt::WindowCloseButtonHint);
#endif

    replyIntervalsIcuAthlete     = nullptr;
    replyIntervalsIcuSettings    = nullptr;
    m_silentAuthReply            = nullptr;
    m_intervalsIcuTimeout        = nullptr;
    m_silentAuthTimeout          = nullptr;
    m_pendingIntervalsIcuReplies = 0;
    m_silentAuthCancelled        = false;

    this->account  = qApp->property("Account").value<Account*>();
    this->settings = qApp->property("User_Settings").value<Settings*>();

    ui->label_version->setText(Environnement::getVersion());

    m_testMode = testMode;

    // Browser-wait page (page 1) controls — desktop system-browser OAuth flow.
    connect(ui->pushButton_cancelOAuth, &QPushButton::clicked,
            this, &DialogLogin::onOAuthCancelRequested);
    connect(ui->pushButton_reopenBrowser, &QPushButton::clicked, this, [this]() {
        if (m_oauthFlow)
            QDesktopServices::openUrl(QUrl(m_oauthFlow->authorizationUrl()));
    });

    // Primary sign-in button
    connect(ui->pushButton_loginIntervalsIcu, &QPushButton::clicked,
            this, &DialogLogin::onLoginWithIntervalsIcuClicked);

    // Account-switching links
    connect(ui->pushButton_switchAccount, &QPushButton::clicked,
            this, &DialogLogin::onSwitchAccountClicked);
    connect(ui->pushButton_useDifferentAccount, &QPushButton::clicked,
            this, &DialogLogin::onUseDifferentAccountClicked);

    // Several people on this computer: each picks their account before
    // anything connects. With one, it signs in by itself as it always has.
    AccountProfiles::registerExistingAccount();
    const QVector<AccountProfiles::Profile> profiles = AccountProfiles::all();
    const bool choose = !testMode && (profiles.size() > 1 || (pickAccount && !profiles.isEmpty()));
    if (!choose && profiles.size() == 1)
        useAccount(profiles.constFirst().id);

    // Returning-user pill: show when a previous athlete ID is stored
    ui->label_sessionExpired->setVisible(false);
    const std::optional<AccountProfiles::Profile> known = AccountProfiles::find(AccountProfiles::current());
    showReturningUser(known && !known->name.isEmpty() ? known->name : account->intervals_icu_athlete_id);

#ifdef Q_OS_WASM
    // ── WASM: OAuth popup flow ─────────────────────────────────────────────
    // The system-browser loopback flow (IntervalsIcuOAuthFlow) is desktop-only.
    // On WASM the "Sign in with Intervals.icu" button is rewired to open a
    // browser popup to the authorization URL; the popup redirects to
    // oauth_callback.html which posts the code back via window.opener.postMessage.
    // Offline mode is not available on WASM.
    ui->pushButton_startOffline->setVisible(false);
    ui->label_offlineNote->setVisible(false);
    ui->widget_or->setVisible(false);

    // Rewire the Intervals.icu button to the WASM popup handler.
    disconnect(ui->pushButton_loginIntervalsIcu, &QPushButton::clicked,
               this, &DialogLogin::onLoginWithIntervalsIcuClicked);
    connect(ui->pushButton_loginIntervalsIcu, &QPushButton::clicked,
            this, &DialogLogin::onWasmOAuthLoginClicked);

#ifdef GC_WASM_BUILD
    g_loginDialog = this;
    js_exposeWasmOAuthBridge();
#endif
#endif // Q_OS_WASM

    if (testMode) {
        // In test mode skip all network requests.  stackedWidget_main defaults
        // to page 0 (widget_center) from Qt Designer, so widget_center is
        // already "logically visible" and widget_loading is hidden.
        return;
    }

    if (choose) {
        showAccountPicker();
        return;
    }
    startSilentAuth();
}

void DialogLogin::showReturningUser(const QString &name)
{
    const bool returning = !account->intervals_icu_athlete_id.isEmpty();
    ui->label_welcomeHeading->setText(returning ? tr("Welcome back, %1").arg(name) : tr("Welcome"));
    ui->pushButton_switchAccount->setText(tr("← Other accounts"));
    ui->pushButton_switchAccount->setVisible(returning);
    showOfflineChoice(true);
}

void DialogLogin::showOfflineChoice(bool shown)
{
#ifdef Q_OS_WASM
    shown = false;   // no offline mode in the browser
#endif
    ui->widget_or->setVisible(shown);
    ui->pushButton_startOffline->setVisible(shown);
    ui->label_offlineNote->setVisible(shown);
}

void DialogLogin::useAccount(const QString &id)
{
    const QString before = AccountScope::current().settingsPrefix + AccountScope::current().credentialSuffix;
    AccountProfiles::activate(id);
    if (AccountScope::current().settingsPrefix + AccountScope::current().credentialSuffix != before) {
        account->clearIdentity();
        account->load();
    }
}

void DialogLogin::beginSignIn()
{
    if (AccountProfiles::isPending())
        return;
    m_accountBeforeSignIn = AccountProfiles::current();
    AccountProfiles::activatePending();
    account->clearIdentity();
    account->load();
}

void DialogLogin::abandonSignIn()
{
    if (!AccountProfiles::isPending())
        return;
    AccountProfiles::discardPending();
    useAccount(m_accountBeforeSignIn);
}

void DialogLogin::showAccountPicker()
{
    if (!m_pickerPage) {
        m_pickerPage = new QWidget(this);
        m_pickerPage->setObjectName(QStringLiteral("accountPicker"));
        auto *layout = new QVBoxLayout(m_pickerPage);
        layout->setContentsMargins(40, 30, 40, 30);
        layout->setSpacing(10);
        auto *heading = new QLabel(tr("Who's riding?"), m_pickerPage);
        QFont headingFont = heading->font();
        headingFont.setPointSizeF(headingFont.pointSizeF() * 1.6);
        headingFont.setBold(true);
        heading->setFont(headingFont);
        heading->setAlignment(Qt::AlignHCenter);
        layout->addWidget(heading);
        auto *note = new QLabel(tr("Each account keeps its own rides, achievements and settings on this computer. "
                                   "Nothing connects until you choose."),
                                m_pickerPage);
        note->setWordWrap(true);
        note->setAlignment(Qt::AlignHCenter);
        layout->addWidget(note);
        layout->addSpacing(8);
        m_pickerRows = new QWidget(m_pickerPage);
        auto *rows = new QVBoxLayout(m_pickerRows);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(8);
        layout->addWidget(m_pickerRows);
        layout->addSpacing(8);
        auto *add = new QPushButton(tr("Add another account"), m_pickerPage);
        add->setObjectName(QStringLiteral("pushButton_addAccount"));
        connect(add, &QPushButton::clicked, this, &DialogLogin::addAccount);
        layout->addWidget(add, 0, Qt::AlignHCenter);
        layout->addStretch(1);
        ui->stackedWidget_main->addWidget(m_pickerPage);
    }
    QLayout *rows = m_pickerRows->layout();
    while (QLayoutItem *item = rows->takeAt(0)) {
        delete item->widget();
        delete item;
    }
    const QVector<AccountProfiles::Profile> profiles = AccountProfiles::all();
    if (profiles.isEmpty()) {
        showLoginForm(false);
        return;
    }
    for (const AccountProfiles::Profile &profile : profiles) {
        auto *row = new QWidget(m_pickerRows);
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(0, 0, 0, 0);
        const QString label = profile.isOffline()
            ? profile.name + QLatin1Char('\n') + tr("Offline, on this computer only")
            : profile.name;
        auto *choose = new QPushButton(label, row);
        choose->setObjectName(QStringLiteral("accountButton_") + profile.id);
        choose->setMinimumHeight(54);
        choose->setStyleSheet(QStringLiteral("text-align: left; padding: 6px 14px;"));
        connect(choose, &QPushButton::clicked, this, [this, id = profile.id]() { pickAccount(id); });
        line->addWidget(choose, 1);
        auto *remove = new QPushButton(tr("Remove"), row);
        remove->setObjectName(QStringLiteral("accountRemove_") + profile.id);
        remove->setToolTip(tr("Take this account off the list and sign it out. Its rides and settings stay, "
                              "and come back if you add it again."));
        connect(remove, &QPushButton::clicked, this, [this, id = profile.id, name = profile.name]() {
            if (QMessageBox::question(this, tr("Remove account"),
                                      tr("Take %1 off this computer's list and sign it out?").arg(name))
                != QMessageBox::Yes)
                return;
            AccountProfiles::forget(id);
            showAccountPicker();
        });
        line->addWidget(remove);
        rows->addWidget(row);
    }
    ui->stackedWidget_main->setCurrentWidget(m_pickerPage);
}

void DialogLogin::pickAccount(const QString &id)
{
    const std::optional<AccountProfiles::Profile> profile = AccountProfiles::find(id);
    if (!profile)
        return;
    LOG_INFO("DialogLogin", QStringLiteral("Account picked: ") + id);
    useAccount(id);
    if (profile->isOffline()) {
        loginOffline();
        return;
    }
    showReturningUser(profile->name);
    if (account->intervals_icu_access_token.isEmpty() || account->intervals_icu_athlete_id.isEmpty()) {
        showLoginForm(false);
        return;
    }
    startSilentAuth();
}

void DialogLogin::addAccount()
{
    cancelPendingRequests();
    ui->label_welcomeHeading->setText(tr("Add an account"));
    ui->pushButton_switchAccount->setText(tr("← Back to accounts"));
    ui->pushButton_switchAccount->setVisible(true);
    // The list already has the offline account, once there is one.
    showOfflineChoice(!AccountProfiles::find(AccountProfiles::kOfflineId));
    showLoginForm(false);
}

void DialogLogin::startSilentAuth()
{
    // Silent session restore: if stored tokens exist, try to validate them
    // against the API before showing the login form.
    m_silentAuthCancelled = false;
    const QString storedToken    = account->intervals_icu_access_token;
    const QString storedAthleteId = account->intervals_icu_athlete_id;
    if (!storedToken.isEmpty() && !storedAthleteId.isEmpty()) {
        ui->label_process->setText(tr("Reconnecting to Intervals.icu..."));
        ui->stackedWidget_main->setCurrentIndex(2); // loading/reconnecting page
        m_silentAuthReply = IntervalsIcuDAO::getAthleteBearer(storedAthleteId, storedToken);
        if (m_silentAuthReply) {
            connect(m_silentAuthReply, &QNetworkReply::finished,
                    this, &DialogLogin::onSilentAuthFinished);
            m_silentAuthTimeout = new QTimer(this);
            m_silentAuthTimeout->setSingleShot(true);
            connect(m_silentAuthTimeout, &QTimer::timeout,
                    this, &DialogLogin::onSilentAuthTimeout);
            m_silentAuthTimeout->start(5000);
        } else {
            // Could not create request — fall back to the login form silently
            showLoginForm(false);
        }
    }
    // else: no stored session — stay on page 0 (login form)
}


// Offline mode

void DialogLogin::on_pushButton_startOffline_clicked()
{
    loginOffline();
}


void DialogLogin::loginOffline()
{
    AccountProfiles::ensure(AccountProfiles::kOfflineId, QString(), tr("Local User"));
    useAccount(AccountProfiles::kOfflineId);
    account->isOffline        = true;
    account->id               = 0;
    account->email            = QStringLiteral("local@offline");
    account->email_clean      = QStringLiteral("offline_user");
    account->display_name     = tr("Local User");
    account->first_name       = tr("Local");
    account->last_name        = tr("User");
    account->subscription_type_id = 1;

    XmlUtil::parseLocalSaveFile(account);

    LOG_INFO("DialogLogin", QStringLiteral("Offline login accepted – running as LocalUser"));
    const bool untouched = account->FTP == ConfigDefaults::FTP && qFuzzyCompare(account->weight_kg, ConfigDefaults::WeightKg);
    if (untouched && !AppSettings::read(QSettings(), SettingKeys::Account::ProfileAsked)) {
        askAboutYou();
        return;
    }
    this->accept();
}

void DialogLogin::askAboutYou()
{
    if (!m_aboutYouPage) {
        m_aboutYouPage = new AboutYouPage(this);
        ui->stackedWidget_main->addWidget(m_aboutYouPage);
        connect(m_aboutYouPage, &AboutYouPage::done, this, [this]() {
            account->saveProfileFields(m_aboutYouPage->ftpWatts(), account->LTHR, m_aboutYouPage->weightKg());
            AppSettings::write(SettingKeys::Account::ProfileAsked, true);
            accept();
        });
    }
    ui->stackedWidget_main->setCurrentWidget(m_aboutYouPage);
}


// ─────────────────────────────────────────────────────────────────────────────
// Silent session restore
// ─────────────────────────────────────────────────────────────────────────────

void DialogLogin::onSilentAuthTimeout()
{
    LOG_WARN("DialogLogin", QStringLiteral("Silent auth timed out – continuing with the saved session"));
    m_silentAuthCancelled = true;
    if (m_silentAuthReply) {
        auto *r = m_silentAuthReply;
        m_silentAuthReply = nullptr;
        r->abort(); r->deleteLater();
    }
    loginWithIntervalsIcuIdentity();
}

void DialogLogin::onSilentAuthFinished()
{
    if (!m_silentAuthReply) return;
    if (m_silentAuthCancelled) {
        m_silentAuthReply->deleteLater();
        m_silentAuthReply = nullptr;
        return;
    }

    if (m_silentAuthTimeout) m_silentAuthTimeout->stop();

    const QNetworkReply::NetworkError netError = m_silentAuthReply->error();
    const int httpStatus = m_silentAuthReply->attribute(
        QNetworkRequest::HttpStatusCodeAttribute).toInt();

    m_silentAuthReply->deleteLater();
    m_silentAuthReply = nullptr;

    const bool isHttp401 = (httpStatus == 401)
                        || (netError == QNetworkReply::AuthenticationRequiredError);

    if (netError == QNetworkReply::NoError && httpStatus >= 200 && httpStatus < 300) {
        // Token is valid → fetch full profile and log in
        LOG_INFO("DialogLogin", QStringLiteral("Silent auth OK – restoring session"));
        m_loggingInViaIntervalsIcu = true;
        fetchIntervalsIcuDataOAuth();

    } else if (isHttp401) {
        // Token invalidated (revoked, or replaced by a sign-in on another
        // device). Intervals.icu has no refresh tokens, so the only recovery
        // is a fresh browser sign-in.
        LOG_INFO("DialogLogin",
                 QStringLiteral("Silent auth 401 – clearing credentials"));
        clearTokens();
        showLoginForm(true); // show "session expired" notice

    } else {
        // Intervals.icu unreachable or failing: training works locally, so
        // enter with the saved session rather than blocking on the sign-in form.
        LOG_WARN("DialogLogin",
                 QStringLiteral("Silent auth failed (network error %1, HTTP %2) – continuing with the saved session")
                 .arg(netError).arg(httpStatus));
        loginWithIntervalsIcuIdentity();
    }
}


// ─────────────────────────────────────────────────────────────────────────────
// Intervals.icu OAuth2 login
// ─────────────────────────────────────────────────────────────────────────────

/// Opens the Intervals.icu login in the system browser (loopback redirect)
/// and switches to the browser-wait page (page 1).
void DialogLogin::onLoginWithIntervalsIcuClicked()
{
    LOG_INFO("DialogLogin", QStringLiteral("User clicked 'Sign in with Intervals.icu'"));
    beginSignIn();

    resetOAuthFlow();
    m_oauthFlow = new IntervalsIcuOAuthFlow(this);
    m_oauthFlow->setOpenExternalBrowser(!m_testMode);
    connect(m_oauthFlow, &IntervalsIcuOAuthFlow::succeeded,
            this, &DialogLogin::onOAuthSucceeded);
    connect(m_oauthFlow, &IntervalsIcuOAuthFlow::failed,
            this, &DialogLogin::onOAuthFailed);
    connect(m_oauthFlow, &IntervalsIcuOAuthFlow::cancelled,
            this, &DialogLogin::onOAuthCancelRequested);

    if (!m_oauthFlow->start()) {
        m_oauthFlow->deleteLater();
        m_oauthFlow = nullptr;
        AsyncDialogs::warning(
            this,
            tr("Intervals.icu Login Failed"),
            tr("Could not start the local sign-in listener. Please try again."));
        return;
    }

    ui->label_sessionExpired->setVisible(false);
    ui->stackedWidget_main->setCurrentIndex(1); // browser-wait page

    emit intervalsIcuOAuthStarted();
}

void DialogLogin::onOAuthSucceeded()
{
    LOG_INFO("DialogLogin", QStringLiteral("Intervals.icu OAuth2 authorization successful"));
    resetOAuthFlow();
    m_loggingInViaIntervalsIcu = true;
    fetchIntervalsIcuDataOAuth(); // switches stacked widget to page 2 (loading)
}

void DialogLogin::onOAuthFailed()
{
    LOG_WARN("DialogLogin", QStringLiteral("Intervals.icu OAuth2 authorization denied or failed"));
    resetOAuthFlow();
    abandonSignIn();
    showLoginForm(false);
#ifndef Q_OS_WASM
    QMessageBox::warning(
        this,
        tr("Intervals.icu Login Failed"),
        tr("Intervals.icu authorization was denied or did not complete.\n\n"
           "Please click \"Sign in with Intervals.icu\" to try again."));
#else
    ui->pushButton_loginIntervalsIcu->setEnabled(true);
    ui->label_sessionExpired->setText(tr("Authorization failed — please try again."));
    ui->label_sessionExpired->setVisible(true);
#endif
}

void DialogLogin::onOAuthCancelRequested()
{
    resetOAuthFlow();
    abandonSignIn();
    showLoginForm(false);
}

void DialogLogin::resetOAuthFlow()
{
    if (!m_oauthFlow)
        return;
    m_oauthFlow->abort();
    m_oauthFlow->deleteLater();
    m_oauthFlow = nullptr;
}

void DialogLogin::onSwitchAccountClicked()
{
    // Another account: the one signed in stays on the list, still signed in.
    cancelPendingRequests();
    resetOAuthFlow();
    abandonSignIn();
    if (!AccountProfiles::all().isEmpty()) {
        showAccountPicker();
        return;
    }
    clearTokens();
    account->intervals_icu_athlete_id.clear();
    account->saveIntervalsIcuCredentials(); // persist cleared athlete_id and tokens
    settings->lastLoggedUsername.clear();
    settings->saveGeneralSettings();

    showReturningUser(QString());
    showLoginForm(false);
}

void DialogLogin::cancelPendingRequests()
{
    m_silentAuthCancelled = true;
    if (m_silentAuthTimeout) m_silentAuthTimeout->stop();
    if (m_silentAuthReply) {
        auto *r = m_silentAuthReply;
        m_silentAuthReply = nullptr;
        r->abort(); r->deleteLater();
    }

    // Cancel any in-flight profile-fetch started by fetchIntervalsIcuDataOAuth().
    m_loggingInViaIntervalsIcu = false;
    m_pendingIntervalsIcuReplies = 0;
    if (m_intervalsIcuTimeout) m_intervalsIcuTimeout->stop();
    if (replyIntervalsIcuAthlete) {
        auto *r = replyIntervalsIcuAthlete;
        replyIntervalsIcuAthlete = nullptr;
        r->abort(); r->deleteLater();
    }
    if (replyIntervalsIcuSettings) {
        auto *r = replyIntervalsIcuSettings;
        replyIntervalsIcuSettings = nullptr;
        r->abort(); r->deleteLater();
    }
}

void DialogLogin::onUseDifferentAccountClicked()
{
    onSwitchAccountClicked();
}

/// Fetch the athlete profile and training zones using the OAuth2 Bearer token.
/// After success (or timeout), calls loginWithIntervalsIcuIdentity().
void DialogLogin::fetchIntervalsIcuDataOAuth()
{
    const QString bearerToken = account->intervals_icu_access_token;
    if (bearerToken.isEmpty()) {
        LOG_WARN("DialogLogin", QStringLiteral("fetchIntervalsIcuDataOAuth: no bearer token stored"));
        loginWithIntervalsIcuIdentity();
        return;
    }

    LOG_INFO("DialogLogin", QStringLiteral("Fetching Intervals.icu profile via OAuth Bearer token"));
    ui->label_process->setText(tr("Retrieving your Intervals.icu profile..."));
    ui->stackedWidget_main->setCurrentIndex(2); // loading page

    // Use athlete id "0" = current authenticated user.
    const QString athleteId = account->intervals_icu_athlete_id.isEmpty()
                              ? INTERVALS_ICU_CURRENT_USER_ID
                              : account->intervals_icu_athlete_id;

    m_pendingIntervalsIcuReplies = 2;

    replyIntervalsIcuAthlete = IntervalsIcuDAO::getAthleteBearer(athleteId, bearerToken);
    if (replyIntervalsIcuAthlete) {
        connect(replyIntervalsIcuAthlete, &QNetworkReply::finished,
                this, &DialogLogin::slotFinishedIntervalsIcuAthlete);
    } else {
        m_pendingIntervalsIcuReplies--;
    }

    replyIntervalsIcuSettings = IntervalsIcuDAO::getAthleteSettingsBearer(athleteId, bearerToken);
    if (replyIntervalsIcuSettings) {
        connect(replyIntervalsIcuSettings, &QNetworkReply::finished,
                this, &DialogLogin::slotFinishedIntervalsIcuSettings);
    } else {
        m_pendingIntervalsIcuReplies--;
    }

    if (m_pendingIntervalsIcuReplies <= 0) {
        loginWithIntervalsIcuIdentity();
        return;
    }

    // Safety-net timeout.
    if (m_intervalsIcuTimeout) {
        m_intervalsIcuTimeout->stop();
        m_intervalsIcuTimeout->deleteLater();
    }
    m_intervalsIcuTimeout = new QTimer(this);
    m_intervalsIcuTimeout->setSingleShot(true);
    connect(m_intervalsIcuTimeout, &QTimer::timeout,
            this, [this]() {
                if (!m_loggingInViaIntervalsIcu) return;
                LOG_WARN("DialogLogin",
                         QStringLiteral("OAuth profile fetch timed out – proceeding with login"));
                m_pendingIntervalsIcuReplies = 0;
                if (replyIntervalsIcuAthlete) {
                    auto *r = replyIntervalsIcuAthlete;
                    replyIntervalsIcuAthlete = nullptr;
                    r->abort(); r->deleteLater();
                }
                if (replyIntervalsIcuSettings) {
                    auto *r = replyIntervalsIcuSettings;
                    replyIntervalsIcuSettings = nullptr;
                    r->abort(); r->deleteLater();
                }
                loginWithIntervalsIcuIdentity();
            });
    m_intervalsIcuTimeout->start(15000);
}

/// Provision the account using the Intervals.icu OAuth identity and complete login.
void DialogLogin::loginWithIntervalsIcuIdentity()
{
    // Guard against double invocation.
    if (!this->isVisible()) return;

    account->isOffline = false;
    account->id        = 0;

    if (!account->intervals_icu_athlete_id.isEmpty()) {
        QString safeId = account->intervals_icu_athlete_id;
        safeId.remove(QRegularExpression(QStringLiteral("[^a-zA-Z0-9]")));
        account->email_clean = QStringLiteral("icu_") + safeId;
        account->email       = account->intervals_icu_athlete_id + QStringLiteral("@intervals.icu");
    } else {
        account->email_clean = QStringLiteral("icu_user");
        account->email       = QStringLiteral("user@intervals.icu");
    }

    account->subscription_type_id = 2;

    if (account->display_name.isEmpty()) {
        if (!account->first_name.isEmpty())
            account->display_name = account->first_name
                                    + (account->last_name.isEmpty()
                                       ? QString()
                                       : QStringLiteral(" ") + account->last_name);
        else
            account->display_name = tr("Intervals.icu User");
    }

    // Now it is known whose sign-in this is: its account, new or already here.
    const QString profileId = AccountProfiles::idForAthlete(account->intervals_icu_athlete_id);
    AccountProfiles::ensure(profileId, account->intervals_icu_athlete_id, account->display_name);
    if (AccountProfiles::isPending()) {
        const QString athleteId = account->intervals_icu_athlete_id;
        const QString token = account->intervals_icu_access_token;
        account->saveIntervalsIcuCredentials();
        AccountProfiles::adoptPending(profileId);
        AccountProfiles::activate(profileId);
        account->load();
        account->intervals_icu_athlete_id = athleteId;
        account->intervals_icu_access_token = token;
    } else {
        AccountProfiles::activate(profileId);
    }

    XmlUtil::parseLocalSaveFile(account);

    account->saveIntervalsIcuCredentials();

    if (!account->intervals_icu_athlete_id.isEmpty()) {
        settings->lastLoggedUsername = account->intervals_icu_athlete_id;
        settings->saveGeneralSettings();
    }

    LOG_INFO("DialogLogin",
             QStringLiteral("Intervals.icu OAuth login complete for athlete: ")
             + account->intervals_icu_athlete_id);
    completeLogin();
}


// ─────────────────────────────────────────────────────────────────────────────
// Intervals.icu data retrieval slots
// ─────────────────────────────────────────────────────────────────────────────

void DialogLogin::slotFinishedIntervalsIcuAthlete()
{
    if (!replyIntervalsIcuAthlete) return;

    const QNetworkReply::NetworkError netError = replyIntervalsIcuAthlete->error();
    const int httpStatus = replyIntervalsIcuAthlete->attribute(
        QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (netError == QNetworkReply::NoError) {
        const QByteArray data = replyIntervalsIcuAthlete->readAll();
        Util::parseJsonIntervalsIcuAthlete(QString::fromUtf8(data));
        // Keep the synced weight, so it survives a session without a sync.
        account->saveProfileFields(account->FTP, account->LTHR, account->weight_kg);
        LOG_INFO("DialogLogin", QStringLiteral("Intervals.icu athlete profile retrieved successfully (weight %1 kg)")
                                    .arg(account->weight_kg, 0, 'f', 1));
    } else {
        LOG_WARN("DialogLogin",
                 QStringLiteral("Intervals.icu athlete fetch failed (HTTP %1): ").arg(httpStatus)
                 + replyIntervalsIcuAthlete->errorString());
    }

    replyIntervalsIcuAthlete->deleteLater();
    replyIntervalsIcuAthlete = nullptr;

    m_pendingIntervalsIcuReplies--;
    if (m_pendingIntervalsIcuReplies <= 0 && m_loggingInViaIntervalsIcu) {
        if (m_intervalsIcuTimeout) m_intervalsIcuTimeout->stop();
        loginWithIntervalsIcuIdentity();
    }
}


void DialogLogin::slotFinishedIntervalsIcuSettings()
{
    if (!replyIntervalsIcuSettings) return;

    if (replyIntervalsIcuSettings->error() == QNetworkReply::NoError) {
        const QByteArray data = replyIntervalsIcuSettings->readAll();
        if (Util::parseJsonIntervalsIcuSettings(QString::fromUtf8(data))) {
            // FTP/LTHR pulled from the intervals.icu profile: persist them and
            // record the sync so Preferences can show where the values came from.
            account->saveProfileFields(account->FTP, account->LTHR, account->weight_kg);
            AppSettings::write(SettingKeys::Login::IntervalsIcuProfileSyncedAt,
                               QDateTime::currentDateTime().toString(Qt::ISODate));
            LOG_INFO("DialogLogin",
                     QStringLiteral("Profile synced from intervals.icu: FTP %1 W, LTHR %2 bpm")
                         .arg(account->FTP).arg(account->LTHR));
        } else {
            LOG_WARN("DialogLogin",
                     QStringLiteral("Intervals.icu sport settings carried no FTP/LTHR to apply"));
        }
    } else {
        LOG_WARN("DialogLogin",
                 QStringLiteral("Intervals.icu settings fetch failed: ")
                 + replyIntervalsIcuSettings->errorString());
    }

    replyIntervalsIcuSettings->deleteLater();
    replyIntervalsIcuSettings = nullptr;

    m_pendingIntervalsIcuReplies--;
    if (m_pendingIntervalsIcuReplies <= 0 && m_loggingInViaIntervalsIcu) {
        if (m_intervalsIcuTimeout) m_intervalsIcuTimeout->stop();
        loginWithIntervalsIcuIdentity();
    }
}


void DialogLogin::showLoginForm(bool showExpiredMessage)
{
    ui->stackedWidget_main->setCurrentIndex(0);
    ui->label_sessionExpired->setVisible(showExpiredMessage);
}

void DialogLogin::clearTokens()
{
    CredentialStore::remove(AccountScope::credentialService(QStringLiteral("intervals_icu")), "access_token");
    // Older versions stored a (never-usable) refresh token; keep purging it.
    CredentialStore::remove(AccountScope::credentialService(QStringLiteral("intervals_icu")), "refresh_token");
    account->intervals_icu_access_token.clear();
}


void DialogLogin::completeLogin()
{
    if (!this->isVisible()) return;

    // Your preferences from your other computers, before anything reads them;
    // slow or unreachable, the ones here do.
    constexpr int kSettingsMs = 3000;
    auto *sync = new SettingsSync(qApp->property("NetworkManagerWS").value<QNetworkAccessManager *>(), AchievementSync::workerUrl(),
                                  account->intervals_icu_access_token, this);
    connect(sync, &SettingsSync::pulled, this, [this](bool changed) {
        if (changed) {
            account->load();
            UsageStats::note(UsageStats::Each::SettingsReceived);
        }
        LOG_INFO("DialogLogin", QStringLiteral("Login complete – entering application"));
        accept();
    });
    sync->pull(kSettingsMs);
}

// ─────────────────────────────────────────────────────────────────────────────
// WASM OAuth popup login
// ─────────────────────────────────────────────────────────────────────────────
#ifdef Q_OS_WASM

/// Opens the Intervals.icu OAuth authorization page in a browser popup.
/// The popup redirects to oauth_callback.html which posts the authorization
/// code back to this window via window.opener.postMessage, which is then
/// forwarded to onWasmOAuthCodeReceived() via the Emscripten bridge.
void DialogLogin::onWasmOAuthLoginClicked()
{
    LOG_INFO("DialogLogin",
             QStringLiteral("WASM: opening Intervals.icu OAuth popup"));
    beginSignIn();

    // Generate and store a fresh CSRF state token for this login attempt.
    m_wasmOAuthState = QUuid::createUuid().toString(QUuid::Id128).left(16);

    const QString authUrl = Environnement::getURLIntervalsIcuAuthorizeWasm(m_wasmOAuthState);

    ui->label_sessionExpired->setVisible(false);
    ui->pushButton_loginIntervalsIcu->setEnabled(false);

#ifdef GC_WASM_BUILD
    js_openOAuthPopup(authUrl.toUtf8().constData());
#else
    Q_UNUSED(authUrl)
#endif
}

/// Called (via QMetaObject::invokeMethod) when the OAuth popup posts the
/// authorization code back to this window.  Validates the CSRF state, then
/// starts the token exchange.
void DialogLogin::onWasmOAuthCodeReceived(const QString &code, const QString &state)
{
    if (state != m_wasmOAuthState) {
        LOG_WARN("DialogLogin",
                 QStringLiteral("WASM OAuth: state mismatch — possible CSRF attempt (ignored)"));
        ui->pushButton_loginIntervalsIcu->setEnabled(true);
        ui->label_sessionExpired->setText(tr("Authorization failed — please try again."));
        ui->label_sessionExpired->setVisible(true);
        return;
    }
    if (code.isEmpty()) {
        LOG_WARN("DialogLogin", QStringLiteral("WASM OAuth: empty authorization code"));
        onOAuthFailed();
        return;
    }
    LOG_INFO("DialogLogin", QStringLiteral("WASM OAuth: authorization code received, exchanging for tokens"));
    ui->label_process->setText(tr("Signing in with Intervals.icu..."));
    ui->stackedWidget_main->setCurrentIndex(2); // loading page

    const QString redirectUri = Environnement::getWasmOAuthRedirectUri();
    const QString clientId    = Environnement::getIntervalsIcuClientId();
    m_wasmTokenReply = ExtRequest::intervalsIcuOAuthExchange(code, redirectUri, clientId);
    if (!m_wasmTokenReply) {
        LOG_WARN("DialogLogin", QStringLiteral("WASM OAuth: failed to create token exchange request"));
        ui->pushButton_loginIntervalsIcu->setEnabled(true);
        showLoginForm(true);
        return;
    }
    connect(m_wasmTokenReply, &QNetworkReply::finished,
            this, &DialogLogin::onWasmOAuthTokenExchangeFinished);
}

/// Called when the token exchange request finishes.  Parses the Bearer token,
/// stores credentials, and proceeds to fetch the athlete profile.
///
/// On network failure or non-2xx status, the Cloudflare Worker returns a JSON
/// error payload with standard CORS headers (e.g. {"error":"unauthorized_client"}).
/// Util::parseJsonIntervalsIcuOAuthErrorPayload() extracts the error code
/// string for logging.
void DialogLogin::onWasmOAuthTokenExchangeFinished()
{
    if (!m_wasmTokenReply) return;
    auto *reply = m_wasmTokenReply;
    m_wasmTokenReply = nullptr;

    // Read all data before calling deleteLater() to avoid use-after-free.
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QNetworkReply::NetworkError netErr = reply->error();
    const QByteArray body = reply->readAll();
    reply->deleteLater();

    if (netErr != QNetworkReply::NoError || (httpStatus != 0 && httpStatus != 200)) {
        const QString proxyError =
            Util::parseJsonIntervalsIcuOAuthErrorPayload(QString::fromUtf8(body));
        LOG_WARN("DialogLogin",
                 QStringLiteral("WASM OAuth: token exchange failed (HTTP %1, err %2)%3")
                 .arg(httpStatus).arg(netErr)
                 .arg(proxyError.isEmpty()
                          ? QString()
                          : QStringLiteral(" — proxy error: ") + proxyError));
        onOAuthFailed();
        return;
    }

    // parseJsonIntervalsIcuOAuthToken() writes the access token into the
    // Account singleton; check that the token is now populated.
    Util::parseJsonIntervalsIcuOAuthToken(QString::fromUtf8(body));
    if (account->intervals_icu_access_token.isEmpty()) {
        LOG_WARN("DialogLogin",
                 QStringLiteral("WASM OAuth: token parse failed or access_token is empty"));
        onOAuthFailed();
        return;
    }

    account->saveIntervalsIcuCredentials();
    onOAuthSucceeded();
}

#endif // Q_OS_WASM

