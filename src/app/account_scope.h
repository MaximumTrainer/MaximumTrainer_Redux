#ifndef ACCOUNT_SCOPE_H
#define ACCOUNT_SCOPE_H

#include <QString>
#include <QStringView>

#include <array>

///
/// Whose data the app reads and writes: each account on this computer keeps its
/// own settings, achievements, rides and sign-ins. The account that already
/// used the app before there were several keeps everything where it always
/// was (an empty prefix); every other one has its own group and folder.
/// Settings of the computer itself (windows, paired sensors, graphics) are
/// shared by all accounts.
///
/// Header-only so every user of AppSettings scopes its keys without linking
/// anything more; AccountProfiles (account_profiles.h) decides the scope.
///
namespace AccountScope {

struct Scope {
    QString settingsPrefix;   // "" or "accounts/<id>/data/"
    QString credentialSuffix; // "" or "-<id>"
    QString folder;           // "" or "Accounts/<id>": under each data folder
};

inline Scope &current()
{
    static Scope scope;
    return scope;
}

inline void set(const Scope &scope) { current() = scope; }

/// Settings that belong to the rider rather than to the computer.
inline bool isAccountSetting(QStringView path)
{
    static constexpr std::array<const char *, 4> kComputerWide{
        "account/app_theme", "account/forced_dark_default_applied", "courses/graphics",
        "courses/workouts_on_course"};   // a computer may not draw the road
    for (const char *key : kComputerWide)
        if (path == QLatin1String(key))
            return false;
    static constexpr std::array<const char *, 9> kAccountGroups{
        "account/",  "achievements/", "calendar/",     "concept2/", "courses/",
        "displayPrefs/", "Filter/",   "intervalsIcu/", "training/"};
    for (const char *group : kAccountGroups)
        if (path.startsWith(QLatin1String(group)))
            return true;
    return false;
}

/// Where \a path is kept for the current account.
inline QString settingsPath(const QString &path)
{
    const QString &prefix = current().settingsPrefix;
    return prefix.isEmpty() || !isAccountSetting(path) ? path : prefix + path;
}

/// The credential store's service name for the current account's \a service
/// ("intervals_icu", "strava", "concept2").
inline QString credentialService(const QString &service)
{
    return service + current().credentialSuffix;
}

/// \a base (a data folder of the app) for the current account.
inline QString folder(const QString &base)
{
    const QString &sub = current().folder;
    return sub.isEmpty() ? base : base + QLatin1Char('/') + sub;
}

} // namespace AccountScope

#endif // ACCOUNT_SCOPE_H
