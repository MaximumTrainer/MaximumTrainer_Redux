#include "concept2_client.h"
#include "account_scope.h"

#include "credential_store.h"
#include "logger.h"
#include "setting_keys.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QUrlQuery>

#ifndef CONCEPT2_CLIENT_ID
#define CONCEPT2_CLIENT_ID ""
#endif

namespace {
const QString kCredentialService = QStringLiteral("concept2");
const QString kDefaultHost = QStringLiteral("log.concept2.com");
const QString kDefaultTokenWorker =
    QStringLiteral("https://mt-concept2-token.intervals-login.workers.dev/concept2/oauth/token");
// Refresh this long before the access token runs out.
constexpr qint64 kExpirySlackSecs = 60;
} // namespace

namespace Concept2 {

QString clientId() { return QStringLiteral(CONCEPT2_CLIENT_ID); }

bool configured() { return !clientId().isEmpty(); }

QString host()
{
    const QString overrideHost = qEnvironmentVariable("MT_CONCEPT2_HOST");
    return overrideHost.isEmpty() ? kDefaultHost : overrideHost;
}

QString redirectUri()
{
    return QStringLiteral("http://localhost:%1%2").arg(kRedirectPort).arg(QLatin1String(kRedirectPath));
}

QUrl authorizeUrl(const QString &clientIdValue, const QString &state)
{
    QUrl url(QStringLiteral("https://%1/oauth/authorize").arg(host()));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("client_id"), clientIdValue);
    query.addQueryItem(QStringLiteral("scope"), QLatin1String(kScopes));
    query.addQueryItem(QStringLiteral("response_type"), QStringLiteral("code"));
    query.addQueryItem(QStringLiteral("redirect_uri"), redirectUri());
    query.addQueryItem(QStringLiteral("state"), state);
    url.setQuery(query);
    return url;
}

QUrl tokenWorkerUrl()
{
    const QString overrideUrl = qEnvironmentVariable("MT_CONCEPT2_TOKEN_URL");
    return QUrl(overrideUrl.isEmpty() ? kDefaultTokenWorker : overrideUrl);
}

std::optional<Concept2Tokens> parseTokenReply(const QByteArray &json, qint64 nowSecs)
{
    const QJsonObject object = QJsonDocument::fromJson(json).object();
    const QString accessToken = object.value(QStringLiteral("access_token")).toString();
    if (accessToken.isEmpty())
        return std::nullopt;
    Concept2Tokens tokens;
    tokens.accessToken = accessToken;
    tokens.refreshToken = object.value(QStringLiteral("refresh_token")).toString();
    const qint64 expiresIn = object.value(QStringLiteral("expires_in")).toVariant().toLongLong();
    tokens.expiresAtSecs = expiresIn > 0 ? nowSecs + expiresIn : 0;
    return tokens;
}

QString parseUserName(const QByteArray &json)
{
    QJsonObject user = QJsonDocument::fromJson(json).object();
    if (user.contains(QStringLiteral("data")))
        user = user.value(QStringLiteral("data")).toObject();
    const QString fullName = QStringLiteral("%1 %2")
                                 .arg(user.value(QStringLiteral("first_name")).toString(),
                                      user.value(QStringLiteral("last_name")).toString())
                                 .trimmed();
    return fullName.isEmpty() ? user.value(QStringLiteral("username")).toString() : fullName;
}

Concept2Callback parseCallback(const QByteArray &httpRequest, const QString &expectedState)
{
    Concept2Callback callback;
    const QString firstLine = QString::fromUtf8(httpRequest).section(QStringLiteral("\r\n"), 0, 0);
    const QString target = firstLine.section(QLatin1Char(' '), 1, 1);
    const QUrl url(QStringLiteral("http://localhost") + target);
    if (url.path() != QLatin1String(kRedirectPath))
        return callback;

    const QUrlQuery query(url);
    const bool hasCode = query.hasQueryItem(QStringLiteral("code"));
    const bool hasError = query.hasQueryItem(QStringLiteral("error"));
    if (!hasCode && !hasError)
        return callback;

    if (query.queryItemValue(QStringLiteral("state")) != expectedState) {
        callback.kind = Concept2Callback::Kind::StateMismatch;
        return callback;
    }
    if (hasError) {
        callback.kind = Concept2Callback::Kind::Denied;
        callback.error = query.queryItemValue(QStringLiteral("error"));
        return callback;
    }
    callback.kind = Concept2Callback::Kind::Code;
    callback.code = query.queryItemValue(QStringLiteral("code"));
    return callback;
}

Concept2Tokens loadTokens()
{
    Concept2Tokens tokens;
    tokens.accessToken = CredentialStore::load(AccountScope::credentialService(kCredentialService), QStringLiteral("access_token"));
    tokens.refreshToken = CredentialStore::load(AccountScope::credentialService(kCredentialService), QStringLiteral("refresh_token"));
    tokens.expiresAtSecs = AppSettings::read(SettingKeys::Concept2::TokenExpiresAt);
    return tokens;
}

void saveTokens(const Concept2Tokens &tokens)
{
    CredentialStore::store(AccountScope::credentialService(kCredentialService), QStringLiteral("access_token"), tokens.accessToken);
    CredentialStore::store(AccountScope::credentialService(kCredentialService), QStringLiteral("refresh_token"), tokens.refreshToken);
    AppSettings::write(SettingKeys::Concept2::TokenExpiresAt, qlonglong(tokens.expiresAtSecs));
}

QString loadUserName() { return AppSettings::read(SettingKeys::Concept2::UserName); }

void saveUserName(const QString &name) { AppSettings::write(SettingKeys::Concept2::UserName, name); }

void clearCredentials()
{
    CredentialStore::remove(AccountScope::credentialService(kCredentialService), QStringLiteral("access_token"));
    CredentialStore::remove(AccountScope::credentialService(kCredentialService), QStringLiteral("refresh_token"));
    AppSettings::remove(SettingKeys::Concept2::TokenExpiresAt);
    AppSettings::remove(SettingKeys::Concept2::UserName);
}

bool uploadAvailable()
{
#ifdef GC_WASM_BUILD
    return false;
#else
    return configured() && loadTokens().isLinked();
#endif
}

} // namespace Concept2

Concept2Client *Concept2Client::fromSavedLink(QNetworkAccessManager *networkManager, QObject *parent)
{
    auto *client = new Concept2Client(networkManager, parent);
    client->setTokens(Concept2::loadTokens());
    connect(client, &Concept2Client::tokensChanged, client, [](const Concept2Tokens &tokens) {
        Concept2::saveTokens(tokens);
    });
    return client;
}

Concept2Client::Concept2Client(QNetworkAccessManager *networkManager, QObject *parent)
    : QObject(parent),
      nowSecs([]() { return QDateTime::currentSecsSinceEpoch(); }),
      m_network(networkManager)
{
}

// The analyzer cannot see Qt ownership: each reply belongs to the network
// manager and deletes itself from its finished handler.
// NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks)
void Concept2Client::requestTokens(const QList<QPair<QString, QString>> &form,
                                   const std::function<void(bool ok)> &done)
{
    QNetworkRequest request(Concept2::tokenWorkerUrl());
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/x-www-form-urlencoded"));
    request.setRawHeader("X-MT-Client", "desktop");
    QUrlQuery body;
    body.setQueryItems(form);
    QNetworkReply *reply = m_network->post(request, body.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray payload = reply->readAll();
        std::optional<Concept2Tokens> tokens;
        if (status == 200)
            tokens = Concept2::parseTokenReply(payload, nowSecs());
        if (!tokens) {
            LOG_WARN("Concept2", QStringLiteral("token request failed (HTTP %1): %2")
                                     .arg(status).arg(QString::fromUtf8(payload.left(200))));
            done(false);
            return;
        }
        if (tokens->refreshToken.isEmpty())
            tokens->refreshToken = m_tokens.refreshToken;
        m_tokens = *tokens;
        emit tokensChanged(m_tokens);
        done(true);
    });
}

void Concept2Client::exchangeCode(const QString &code)
{
    requestTokens({{QStringLiteral("grant_type"), QStringLiteral("authorization_code")},
                   {QStringLiteral("code"), code},
                   {QStringLiteral("redirect_uri"), Concept2::redirectUri()}},
                  [this](bool ok) {
                      if (!ok)
                          emit authFailed(tr("Concept2 did not accept the sign-in. Please try again."));
                  });
}

void Concept2Client::refreshThen(const std::function<void(bool ok)> &next)
{
    if (m_tokens.refreshToken.isEmpty()) {
        emit reconnectNeeded();
        next(false);
        return;
    }
    requestTokens({{QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
                   {QStringLiteral("refresh_token"), m_tokens.refreshToken}},
                  [this, next](bool ok) {
                      if (!ok)
                          emit reconnectNeeded();
                      next(ok);
                  });
}

void Concept2Client::sendNow(QNetworkAccessManager::Operation operation, const QString &path,
                             const QByteArray &jsonBody,
                             const std::function<void(int, const QByteArray &)> &handler)
{
    QNetworkRequest request(QUrl(QStringLiteral("https://%1%2").arg(Concept2::host(), path)));
    request.setRawHeader("Authorization", "Bearer " + m_tokens.accessToken.toUtf8());
    request.setRawHeader("Accept", "application/json");
    QNetworkReply *reply = nullptr;
    if (operation == QNetworkAccessManager::PostOperation) {
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        reply = m_network->post(request, jsonBody);
    } else {
        reply = m_network->get(request);
    }
    connect(reply, &QNetworkReply::finished, this, [reply, handler]() {
        reply->deleteLater();
        handler(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), reply->readAll());
    });
}

// NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

void Concept2Client::sendAuthorized(QNetworkAccessManager::Operation operation, const QString &path,
                                    const QByteArray &jsonBody, ResponseHandler handler)
{
    auto sendWithRetry = [this, operation, path, jsonBody, handler]() {
        sendNow(operation, path, jsonBody, [this, operation, path, jsonBody, handler](int status, const QByteArray &body) {
            if (status != 401) {
                handler(status, body);
                return;
            }
            refreshThen([this, operation, path, jsonBody, handler](bool ok) {
                if (!ok) {
                    handler(401, QByteArray());
                    return;
                }
                sendNow(operation, path, jsonBody, [this, handler](int retryStatus, const QByteArray &retryBody) {
                    if (retryStatus == 401)
                        emit reconnectNeeded();
                    handler(retryStatus, retryBody);
                });
            });
        });
    };

    const bool expired = m_tokens.accessToken.isEmpty()
                         || (m_tokens.expiresAtSecs > 0 && m_tokens.expiresAtSecs - kExpirySlackSecs <= nowSecs());
    if (!expired) {
        sendWithRetry();
        return;
    }
    refreshThen([sendWithRetry, handler](bool ok) {
        if (ok)
            sendWithRetry();
        else
            handler(401, QByteArray());
    });
}

void Concept2Client::fetchUser()
{
    sendAuthorized(QNetworkAccessManager::GetOperation, QStringLiteral("/api/users/me"), QByteArray(),
                   [this](int status, const QByteArray &body) {
                       if (status == 200) {
                           emit userFetched(Concept2::parseUserName(body));
                       } else if (status != 401) {
                           emit authFailed(status == 0 ? tr("Could not reach the Concept2 Logbook.")
                                                       : tr("The Concept2 Logbook answered with an error (HTTP %1).").arg(status));
                       }
                   });
}
