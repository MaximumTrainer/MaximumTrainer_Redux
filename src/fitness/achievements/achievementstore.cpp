#include "achievementstore.h"
#include "account_scope.h"

#include <QSettings>

namespace AchievementStore {

namespace {
// Each account its own: see AccountScope.
QString group()
{
    return AccountScope::settingsPath(QStringLiteral("achievements/")).chopped(1);
}
}

QMap<QString, QDateTime> unlocked()
{
    QMap<QString, QDateTime> earned;
    QSettings settings;
    settings.beginGroup(group());
    for (const QString &key : settings.childKeys())
        earned.insert(key, QDateTime::fromString(settings.value(key).toString(), Qt::ISODate));
    settings.endGroup();
    return earned;
}

bool isUnlocked(const QString &key)
{
    QSettings settings;
    return settings.contains(group() + QLatin1Char('/') + key);
}

bool unlock(const QString &key, const QDateTime &when)
{
    if (isUnlocked(key))
        return false;
    QSettings settings;
    settings.setValue(group() + QLatin1Char('/') + key, when.toString(Qt::ISODate));
    return true;
}

bool addEarlier(const QString &key, const QDateTime &when)
{
    const QDateTime known = unlocked().value(key);
    if (known.isValid() && known.toSecsSinceEpoch() <= when.toSecsSinceEpoch())
        return false;
    QSettings().setValue(group() + QLatin1Char('/') + key, when.toString(Qt::ISODate));
    return true;
}

} // namespace AchievementStore
