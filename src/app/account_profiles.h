#ifndef ACCOUNT_PROFILES_H
#define ACCOUNT_PROFILES_H

#include <QDateTime>
#include <QString>
#include <QVector>

#include <optional>

///
/// The accounts that ride on this computer, each with its own data (see
/// AccountScope). Kept in the settings under "accounts/<id>/": the name to show,
/// the Intervals.icu athlete and when it last rode.
///
/// The first account ever set up (the one already signed in when the app
/// learned about several) owns the data stored before then, where it was.
///
namespace AccountProfiles {

struct Profile {
    QString id;          // "icu_<athlete>" or "offline"
    QString name;        // as shown in the picker
    QString athleteId;   // empty for the offline account
    QDateTime lastUsed;
    bool ownsSharedData = false;

    bool isOffline() const { return athleteId.isEmpty(); }
};

inline const QString kOfflineId = QStringLiteral("offline");

/// The account for an Intervals.icu athlete.
QString idForAthlete(const QString &athleteId);

/// Most recently used first.
QVector<Profile> all();
std::optional<Profile> find(const QString &id);

/// Registers the account if new (the first one owns the existing data) and
/// updates its name when \a name is not empty.
Profile ensure(const QString &id, const QString &athleteId, const QString &name);

/// Reads and writes the account's data from now on.
void activate(const QString &id);
/// The account in use, empty before one is chosen.
QString current();

/// A sign-in whose athlete is not known yet: what it saves goes aside until
/// adoptPending() hands it to the account it turns out to be.
void activatePending();
bool isPending();
/// Moves the pending sign-in's settings and tokens to \a id.
void adoptPending(const QString &id);
/// Drops what a cancelled sign-in saved.
void discardPending();

/// Takes \a id off the list and signs it out. Its data stays, so adding the
/// account again brings everything back.
void forget(const QString &id);

/// After an update: the athlete signed in before there were several accounts
/// becomes the first one. Does nothing once any account exists.
void registerExistingAccount();

} // namespace AccountProfiles

#endif // ACCOUNT_PROFILES_H
