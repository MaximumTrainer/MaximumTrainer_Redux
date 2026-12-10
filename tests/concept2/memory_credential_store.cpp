// In-memory CredentialStore so the Concept2 token round trip can be tested.
#include "credential_store.h"

#include <QHash>

namespace {
QHash<QString, QString> &values()
{
    static QHash<QString, QString> stored;
    return stored;
}
QString keyFor(const QString &service, const QString &key) { return service + QLatin1Char('/') + key; }
} // namespace

bool CredentialStore::store(const QString &service, const QString &key, const QString &value)
{
    values().insert(keyFor(service, key), value);
    return true;
}

QString CredentialStore::load(const QString &service, const QString &key)
{
    return values().value(keyFor(service, key));
}

void CredentialStore::remove(const QString &service, const QString &key)
{
    values().remove(keyFor(service, key));
}
