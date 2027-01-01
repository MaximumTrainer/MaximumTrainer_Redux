// Several accounts on one computer: each keeps its own settings, achievements,
// sign-ins and folders, and the account signed in before there were several
// keeps everything exactly where it was.
#include <QCoreApplication>
#include <QDir>
#include <QHash>
#include <QSettings>
#include <QStandardPaths>
#include <QtTest>

#include "account.h"
#include "account_profiles.h"
#include "account_scope.h"
#include "achievementstore.h"
#include "app_settings.h"
#include "credential_store.h"
#include "setting_keys.h"
#include "util.h"

// The credential store, in memory: what a test stores it can read back.
namespace {
QHash<QString, QString> &vault()
{
    static QHash<QString, QString> stored;
    return stored;
}
QString slot(const QString &service, const QString &key)
{
    return service + QLatin1Char('|') + key;
}
} // namespace

bool CredentialStore::store(const QString &service, const QString &key, const QString &value)
{
    vault().insert(slot(service, key), value);
    return true;
}

QString CredentialStore::load(const QString &service, const QString &key)
{
    return vault().value(slot(service, key));
}

void CredentialStore::remove(const QString &service, const QString &key)
{
    vault().remove(slot(service, key));
}

class TestAccounts : public QObject
{
    Q_OBJECT

    // The app as an Intervals.icu user left it before accounts existed.
    void signedInBeforeAccounts()
    {
        QSettings settings;
        settings.setValue(QStringLiteral("account/intervals_icu_athlete_id"), QStringLiteral("i1001"));
        settings.setValue(QStringLiteral("account/FTP"), 287);
        settings.setValue(QStringLiteral("account/weight_kg"), 71.5);
        settings.setValue(QStringLiteral("displayPrefs/show_grid"), true);
        settings.setValue(QStringLiteral("courses/bots_follow_workout"), true);
        settings.setValue(QStringLiteral("courses/graphics"), QStringLiteral("high"));
        settings.setValue(QStringLiteral("MainWindow/maximized"), true);
        CredentialStore::store(QStringLiteral("intervals_icu"), QStringLiteral("access_token"), QStringLiteral("token-1001"));
        CredentialStore::store(QStringLiteral("strava"), QStringLiteral("access_token"), QStringLiteral("strava-1001"));
        AchievementStore::unlock(QStringLiteral("first_ride"), QDateTime(QDate(2026, 3, 1), QTime(8, 0)));
    }

private slots:
    void init()
    {
        QSettings().clear();
        vault().clear();
        AccountScope::set({});
        AccountProfiles::activate(QString());
    }

    // An update must not change anything for whoever was signed in.
    void theAccountSignedInBeforeKeepsEverything()
    {
        signedInBeforeAccounts();
        const QString historyBefore = Util::getSystemPathHistory();
        const QString workoutsBefore = Util::getSystemPathWorkout();

        AccountProfiles::registerExistingAccount();
        const QVector<AccountProfiles::Profile> profiles = AccountProfiles::all();
        QCOMPARE(profiles.size(), 1);
        QCOMPARE(profiles.constFirst().id, QStringLiteral("icu_i1001"));
        QVERIFY(profiles.constFirst().ownsSharedData);
        AccountProfiles::activate(profiles.constFirst().id);

        QVERIFY(AccountScope::current().settingsPrefix.isEmpty());
        Account account;
        QCOMPARE(account.intervals_icu_athlete_id, QStringLiteral("i1001"));
        QCOMPARE(account.intervals_icu_access_token, QStringLiteral("token-1001"));
        QCOMPARE(account.strava_access_token, QStringLiteral("strava-1001"));
        QCOMPARE(account.FTP, 287);
        QCOMPARE(account.weight_kg, 71.5);
        QCOMPARE(account.show_grid, true);
        QVERIFY(AchievementStore::isUnlocked(QStringLiteral("first_ride")));
        QCOMPARE(Util::getSystemPathHistory(), historyBefore);
        QCOMPARE(Util::getSystemPathWorkout(), workoutsBefore);
        // Nothing was copied or moved: the same keys as before.
        QCOMPARE(QSettings().value(QStringLiteral("account/FTP")).toInt(), 287);
    }

    void anotherAccountStartsClean()
    {
        signedInBeforeAccounts();
        AccountProfiles::registerExistingAccount();
        AccountProfiles::ensure(QStringLiteral("icu_i2002"), QStringLiteral("i2002"), QStringLiteral("Sam"));
        AccountProfiles::activate(QStringLiteral("icu_i2002"));

        Account account;
        QVERIFY(account.intervals_icu_access_token.isEmpty());
        QVERIFY(account.strava_access_token.isEmpty());
        QCOMPARE(account.FTP, SettingKeys::Account::Ftp.defaultValue);
        QCOMPARE(account.show_grid, SettingKeys::DisplayPrefs::ShowGrid.defaultValue);
        QVERIFY(!AchievementStore::isUnlocked(QStringLiteral("first_ride")));
        QVERIFY(AchievementStore::unlocked().isEmpty());
        QVERIFY(Util::getSystemPathHistory().endsWith(QStringLiteral("Accounts/icu_i2002/History")));
        // The computer's own settings are the same for everyone.
        QCOMPARE(AppSettings::read(SettingKeys::Courses::Graphics), QStringLiteral("high"));
        QCOMPARE(AppSettings::read(SettingKeys::MainWindow::Maximized), true);
    }

    void accountsDoNotShareAchievementsOrSettings()
    {
        signedInBeforeAccounts();
        AccountProfiles::registerExistingAccount();
        AccountProfiles::ensure(QStringLiteral("icu_i2002"), QStringLiteral("i2002"), QStringLiteral("Sam"));

        AccountProfiles::activate(QStringLiteral("icu_i2002"));
        {
            Account account;
            account.saveProfileFields(240, 165, 64.0);
            QVERIFY(AchievementStore::unlock(QStringLiteral("hundred_km"), QDateTime::currentDateTime()));
            AppSettings::write(SettingKeys::Courses::BotsFollowWorkout, false);
        }

        AccountProfiles::activate(QStringLiteral("icu_i1001"));
        {
            Account account;
            QCOMPARE(account.FTP, 287);
            QVERIFY(!AchievementStore::isUnlocked(QStringLiteral("hundred_km")));
            QVERIFY(AchievementStore::isUnlocked(QStringLiteral("first_ride")));
            QCOMPARE(AppSettings::read(SettingKeys::Courses::BotsFollowWorkout), true);
        }

        AccountProfiles::activate(QStringLiteral("icu_i2002"));
        {
            Account account;
            QCOMPARE(account.FTP, 240);
            QVERIFY(AchievementStore::isUnlocked(QStringLiteral("hundred_km")));
            QVERIFY(!AchievementStore::isUnlocked(QStringLiteral("first_ride")));
            QCOMPARE(AppSettings::read(SettingKeys::Courses::BotsFollowWorkout), false);
        }
    }

    void reloadingTheAccountSwitchesItsData()
    {
        signedInBeforeAccounts();
        AccountProfiles::registerExistingAccount();
        AccountProfiles::ensure(QStringLiteral("icu_i2002"), QStringLiteral("i2002"), QStringLiteral("Sam"));
        Account account;   // as the app holds it, for its whole run
        QCOMPARE(account.FTP, 287);

        AccountProfiles::activate(QStringLiteral("icu_i2002"));
        account.clearIdentity();
        account.load();
        QCOMPARE(account.FTP, SettingKeys::Account::Ftp.defaultValue);
        QVERIFY(account.intervals_icu_access_token.isEmpty());
        QVERIFY(account.display_name.isEmpty());

        AccountProfiles::activate(QStringLiteral("icu_i1001"));
        account.clearIdentity();
        account.load();
        QCOMPARE(account.FTP, 287);
        QCOMPARE(account.intervals_icu_access_token, QStringLiteral("token-1001"));
    }

    // A new sign-in saves its token and profile before it knows whose they
    // are; they end up with that athlete's account and nowhere else.
    void aNewSignInEndsUpWithItsAccount()
    {
        signedInBeforeAccounts();
        AccountProfiles::registerExistingAccount();
        AccountProfiles::activate(QStringLiteral("icu_i1001"));

        AccountProfiles::activatePending();
        {
            Account account;
            QCOMPARE(account.start_trigger, 4);   // a new rider on this computer gets today's defaults
            QCOMPARE(account.virtual_shifting, true);
            account.intervals_icu_access_token = QStringLiteral("token-2002");
            account.intervals_icu_athlete_id = QStringLiteral("i2002");
            account.saveIntervalsIcuCredentials();
            account.saveProfileFields(255, 170, 80.0);
        }
        // The account already here is untouched while the sign-in runs.
        QCOMPARE(QSettings().value(QStringLiteral("account/FTP")).toInt(), 287);
        QCOMPARE(CredentialStore::load(QStringLiteral("intervals_icu"), QStringLiteral("access_token")),
                 QStringLiteral("token-1001"));

        const QString id = AccountProfiles::idForAthlete(QStringLiteral("i2002"));
        AccountProfiles::ensure(id, QStringLiteral("i2002"), QStringLiteral("Sam"));
        AccountProfiles::adoptPending(id);
        AccountProfiles::activate(id);
        Account account;
        QCOMPARE(account.intervals_icu_access_token, QStringLiteral("token-2002"));
        QCOMPARE(account.intervals_icu_athlete_id, QStringLiteral("i2002"));
        QCOMPARE(account.FTP, 255);
        QCOMPARE(AccountProfiles::all().size(), 2);
        // Nothing left over from the sign-in.
        QSettings settings;
        settings.beginGroup(QStringLiteral("accounts/_pending"));
        QVERIFY(settings.allKeys().isEmpty());
    }

    // Signing in again as someone already here keeps their settings; only what
    // Intervals.icu sends is new.
    void signingInAgainKeepsYourSettings_data()
    {
        QTest::addColumn<QString>("athlete");
        QTest::newRow("the first account") << QStringLiteral("i1001");
        QTest::newRow("a second account") << QStringLiteral("i2002");
    }

    void signingInAgainKeepsYourSettings()
    {
        QFETCH(QString, athlete);
        signedInBeforeAccounts();
        AccountProfiles::registerExistingAccount();
        const QString id = AccountProfiles::idForAthlete(athlete);
        AccountProfiles::ensure(id, athlete, QStringLiteral("Sam"));
        AccountProfiles::activate(id);
        {
            Account account;
            account.start_trigger = 3;
            account.virtual_shifting = true;
            account.show_grid = true;
            account.sound_player_vol = 40;
            account.saveDisplayPrefs();
            account.intervals_icu_auto_upload = !account.intervals_icu_auto_upload;
            account.saveIntervalsIcuCredentials();
            account.saveNbSecShowInterval(5);
        }
        const bool autoUpload = Account().intervals_icu_auto_upload;

        AccountProfiles::activatePending();
        {
            Account account;
            account.start_trigger = 4;
            account.saveDisplayPrefs();
            account.intervals_icu_auto_upload = !autoUpload;
            account.intervals_icu_access_token = QStringLiteral("token-new");
            account.intervals_icu_athlete_id = athlete;
            account.saveIntervalsIcuCredentials();
            account.saveProfileFields(255, 170, 80.0);
        }
        AccountProfiles::adoptPending(id);
        AccountProfiles::activate(id);

        const Account account;
        QCOMPARE(account.start_trigger, 3);
        QCOMPARE(account.virtual_shifting, true);
        QCOMPARE(account.show_grid, true);
        QCOMPARE(account.sound_player_vol, 40);
        QCOMPARE(account.intervals_icu_auto_upload, autoUpload);
        QCOMPARE(account.nb_sec_show_interval, 5);
        QCOMPARE(account.intervals_icu_access_token, QStringLiteral("token-new"));
        QCOMPARE(account.FTP, 255);
    }

    // On a fresh install the first sign-in owns the shared data, as before.
    void theFirstSignInOnAFreshInstallOwnsTheData()
    {
        AccountProfiles::registerExistingAccount();
        QVERIFY(AccountProfiles::all().isEmpty());
        AccountProfiles::activatePending();
        {
            Account account;
            account.intervals_icu_access_token = QStringLiteral("token-3003");
            account.intervals_icu_athlete_id = QStringLiteral("i3003");
            account.saveIntervalsIcuCredentials();
        }
        const QString id = AccountProfiles::idForAthlete(QStringLiteral("i3003"));
        AccountProfiles::ensure(id, QStringLiteral("i3003"), QStringLiteral("Alex"));
        AccountProfiles::adoptPending(id);
        AccountProfiles::activate(id);
        const std::optional<AccountProfiles::Profile> first = AccountProfiles::find(id);
        QVERIFY(first.has_value() && first->ownsSharedData);
        QVERIFY(AccountScope::current().settingsPrefix.isEmpty());
        QCOMPARE(QSettings().value(QStringLiteral("account/intervals_icu_athlete_id")).toString(), QStringLiteral("i3003"));
        QCOMPARE(CredentialStore::load(QStringLiteral("intervals_icu"), QStringLiteral("access_token")),
                 QStringLiteral("token-3003"));
    }

    void aCancelledSignInLeavesNothing()
    {
        signedInBeforeAccounts();
        AccountProfiles::registerExistingAccount();
        AccountProfiles::activatePending();
        CredentialStore::store(AccountScope::credentialService(QStringLiteral("intervals_icu")),
                               QStringLiteral("access_token"), QStringLiteral("half-done"));
        AppSettings::write(SettingKeys::Account::Ftp, 100);
        AccountProfiles::discardPending();
        AccountProfiles::activate(QStringLiteral("icu_i1001"));
        QCOMPARE(AccountProfiles::all().size(), 1);
        QCOMPARE(AppSettings::read(SettingKeys::Account::Ftp), 287);
        QSettings settings;
        settings.beginGroup(QStringLiteral("accounts/_pending"));
        QVERIFY(settings.allKeys().isEmpty());
        QVERIFY(CredentialStore::load(QStringLiteral("intervals_icu-_pending"), QStringLiteral("access_token")).isEmpty());
    }

    void removingAnAccountSignsItOutButKeepsItsData()
    {
        signedInBeforeAccounts();
        AccountProfiles::registerExistingAccount();
        AccountProfiles::ensure(QStringLiteral("icu_i2002"), QStringLiteral("i2002"), QStringLiteral("Sam"));
        AccountProfiles::activate(QStringLiteral("icu_i2002"));
        CredentialStore::store(AccountScope::credentialService(QStringLiteral("intervals_icu")),
                               QStringLiteral("access_token"), QStringLiteral("token-2002"));
        AchievementStore::unlock(QStringLiteral("hundred_km"), QDateTime::currentDateTime());

        AccountProfiles::forget(QStringLiteral("icu_i2002"));
        QCOMPARE(AccountProfiles::all().size(), 1);
        QVERIFY(CredentialStore::load(QStringLiteral("intervals_icu-icu_i2002"), QStringLiteral("access_token")).isEmpty());

        AccountProfiles::ensure(QStringLiteral("icu_i2002"), QStringLiteral("i2002"), QStringLiteral("Sam"));
        AccountProfiles::activate(QStringLiteral("icu_i2002"));
        QVERIFY(AchievementStore::isUnlocked(QStringLiteral("hundred_km")));
    }

    void thePickerListsTheLastUsedFirst()
    {
        AccountProfiles::ensure(QStringLiteral("icu_a"), QStringLiteral("a"), QStringLiteral("Ana"));
        AccountProfiles::ensure(QStringLiteral("icu_b"), QStringLiteral("b"), QStringLiteral("Ben"));
        AccountProfiles::ensure(AccountProfiles::kOfflineId, QString(), QStringLiteral("Local User"));
        AccountProfiles::activate(QStringLiteral("icu_a"));
        QTest::qWait(5);
        AccountProfiles::activate(QStringLiteral("icu_b"));
        const QVector<AccountProfiles::Profile> profiles = AccountProfiles::all();
        QCOMPARE(profiles.size(), 3);
        QCOMPARE(profiles.at(0).name, QStringLiteral("Ben"));
        QCOMPARE(profiles.at(1).name, QStringLiteral("Ana"));
        QVERIFY(profiles.at(2).isOffline());
    }
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QStringLiteral("MaximumTrainerTest"));
    QCoreApplication::setApplicationName(QStringLiteral("AccountsTest"));
    TestAccounts test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_accounts.moc"
