#include "account_profiles.h"

#include "account_scope.h"
#include "credential_store.h"
#include "setting_keys.h"

#include <QRegularExpression>
#include <QSettings>

#include <algorithm>

namespace AccountProfiles {

namespace {

const QString kGroup = QStringLiteral("accounts");
const QString kOwnerKey = QStringLiteral("accountsSharedDataOwner");
const QString kCurrentKey = QStringLiteral("accountsCurrent");
const QString kPendingId = QStringLiteral("_pending");
const QStringList kServices{QStringLiteral("intervals_icu"), QStringLiteral("strava"), QStringLiteral("concept2")};
const QStringList kTokens{QStringLiteral("access_token"), QStringLiteral("refresh_token")};

QString entry(const QString &id, const char *field)
{
    return kGroup + QLatin1Char('/') + id + QLatin1Char('/') + QLatin1String(field);
}

QString owner()
{
    return QSettings().value(kOwnerKey).toString();
}

AccountScope::Scope scopeFor(const QString &id)
{
    if (id.isEmpty() || id == owner())
        return {};
    return {kGroup + QLatin1Char('/') + id + QStringLiteral("/data/"), QLatin1Char('-') + id,
            QStringLiteral("Accounts/") + id};
}

QString &currentId()
{
    static QString id;
    return id;
}

} // namespace

QString idForAthlete(const QString &athleteId)
{
    QString safe = athleteId;
    safe.remove(QRegularExpression(QStringLiteral("[^a-zA-Z0-9]")));
    return QStringLiteral("icu_") + (safe.isEmpty() ? QStringLiteral("user") : safe);
}

QVector<Profile> all()
{
    QSettings settings;
    settings.beginGroup(kGroup);
    const QStringList ids = settings.childGroups();
    settings.endGroup();
    const QString shared = owner();
    QVector<Profile> profiles;
    for (const QString &id : ids) {
        if (id == kPendingId || !settings.contains(entry(id, "name")))
            continue;
        Profile profile;
        profile.id = id;
        profile.name = settings.value(entry(id, "name")).toString();
        profile.athleteId = settings.value(entry(id, "athleteId")).toString();
        profile.lastUsed = settings.value(entry(id, "lastUsed")).toDateTime();
        profile.ownsSharedData = id == shared;
        profiles.append(profile);
    }
    std::stable_sort(profiles.begin(), profiles.end(),
                     [](const Profile &a, const Profile &b) { return a.lastUsed > b.lastUsed; });
    return profiles;
}

std::optional<Profile> find(const QString &id)
{
    for (const Profile &profile : all())
        if (profile.id == id)
            return profile;
    return std::nullopt;
}

Profile ensure(const QString &id, const QString &athleteId, const QString &name)
{
    QSettings settings;
    if (owner().isEmpty())
        settings.setValue(kOwnerKey, id);
    if (!settings.contains(entry(id, "name")) || !name.isEmpty())
        settings.setValue(entry(id, "name"), name.isEmpty() ? athleteId : name);
    settings.setValue(entry(id, "athleteId"), athleteId);
    settings.sync();
    return find(id).value_or(Profile{id, name, athleteId, {}, id == owner()});
}

void activate(const QString &id)
{
    currentId() = id;
    AccountScope::set(scopeFor(id));
    if (id.isEmpty() || id == kPendingId)
        return;
    QSettings settings;
    settings.setValue(entry(id, "lastUsed"), QDateTime::currentDateTimeUtc());
    settings.setValue(kCurrentKey, id);
}

QString current()
{
    return currentId() == kPendingId ? QString() : currentId();
}

void activatePending()
{
    discardPending();
    currentId() = kPendingId;
    // Never the shared data: pending is nobody's yet.
    AccountScope::set({kGroup + QLatin1Char('/') + kPendingId + QStringLiteral("/data/"), QLatin1Char('-') + kPendingId,
                       QStringLiteral("Accounts/") + kPendingId});
}

bool isPending()
{
    return currentId() == kPendingId;
}

void adoptPending(const QString &id)
{
    const QString from = kGroup + QLatin1Char('/') + kPendingId + QStringLiteral("/data/");
    const AccountScope::Scope target = scopeFor(id);
    QSettings settings;
    settings.beginGroup(from);
    const QStringList keys = settings.allKeys();
    QVector<QPair<QString, QVariant>> values;
    for (const QString &key : keys)
        values.append({key, settings.value(key)});
    settings.endGroup();
    // Signing in again must not put the rider's own choices back to the
    // defaults the pending account started with: only what the sign-in fetched
    // replaces what is there.
    const QStringList fetched{QLatin1String(SettingKeys::Account::IntervalsIcuAthleteId.path),
                              QLatin1String(SettingKeys::Account::Ftp.path), QLatin1String(SettingKeys::Account::Lthr.path),
                              QLatin1String(SettingKeys::Account::WeightKg.path),
                              QLatin1String(SettingKeys::Account::HeightCm.path), QLatin1String(SettingKeys::Account::Sex.path),
                              QLatin1String(SettingKeys::Account::Country.path),
                              QLatin1String(SettingKeys::Login::IntervalsIcuProfileSyncedAt.path)};
    for (const auto &[key, value] : std::as_const(values))
        if (fetched.contains(key) || !settings.contains(target.settingsPrefix + key))
            settings.setValue(target.settingsPrefix + key, value);
    for (const QString &service : kServices)
        for (const QString &token : kTokens) {
            const QString value = CredentialStore::load(service + QLatin1Char('-') + kPendingId, token);
            if (!value.isEmpty())
                CredentialStore::store(service + target.credentialSuffix, token, value);
        }
    discardPending();
}

void discardPending()
{
    QSettings settings;
    settings.remove(kGroup + QLatin1Char('/') + kPendingId);
    for (const QString &service : kServices)
        for (const QString &token : kTokens)
            CredentialStore::remove(service + QLatin1Char('-') + kPendingId, token);
}

void forget(const QString &id)
{
    const AccountScope::Scope scope = scopeFor(id);
    for (const QString &service : kServices)
        for (const QString &token : kTokens)
            CredentialStore::remove(service + scope.credentialSuffix, token);
    QSettings settings;
    for (const char *field : {"name", "athleteId", "lastUsed"})
        settings.remove(entry(id, field));
    if (settings.value(kCurrentKey).toString() == id)
        settings.remove(kCurrentKey);
}

void registerExistingAccount()
{
    QSettings settings;
    if (!owner().isEmpty())
        return;
    const QString athleteId = settings.value(QStringLiteral("account/intervals_icu_athlete_id")).toString();
    if (athleteId.isEmpty())
        return;
    ensure(idForAthlete(athleteId), athleteId, QString());
}

} // namespace AccountProfiles
