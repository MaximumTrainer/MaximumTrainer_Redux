#ifndef CONCEPT2_CLIENT_H
#define CONCEPT2_CLIENT_H

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>
#include <optional>

/// OAuth2 tokens for the Concept2 Logbook.
struct Concept2Tokens
{
    QString accessToken;
    QString refreshToken;
    qint64 expiresAtSecs = 0; ///< epoch seconds

    bool isLinked() const { return !refreshToken.isEmpty() || !accessToken.isEmpty(); }
};

/// What the browser brought back to the loopback redirect.
struct Concept2Callback
{
    enum class Kind { NotOAuth, Code, Denied, StateMismatch };
    Kind kind = Kind::NotOAuth;
    QString code;
    QString error;
};

namespace Concept2 {

/// Loopback redirect registered with the Concept2 application. Concept2 matches
/// the redirect URI exactly, so the port is fixed.
inline constexpr quint16 kRedirectPort = 47219;
inline constexpr char kRedirectPath[] = "/concept2/callback";
inline constexpr char kScopes[] = "user:read,results:write";

/// The build's Concept2 client id (CONCEPT2_CLIENT_ID); empty hides the feature.
QString clientId();
bool configured();
/// log.concept2.com, or MT_CONCEPT2_HOST (e.g. log-dev.concept2.com) when set.
QString host();
QString redirectUri();
QUrl authorizeUrl(const QString &clientIdValue, const QString &state);
/// Token worker endpoint holding the client secret (workers/concept2-token-proxy).
QUrl tokenWorkerUrl();

std::optional<Concept2Tokens> parseTokenReply(const QByteArray &json, qint64 nowSecs);
/// "First Last", or the username when the name is empty.
QString parseUserName(const QByteArray &json);
/// Read the first line of the browser's HTTP request to the loopback server.
Concept2Callback parseCallback(const QByteArray &httpRequest, const QString &expectedState);

/// Tokens and user name kept between runs (tokens in the credential store).
Concept2Tokens loadTokens();
void saveTokens(const Concept2Tokens &tokens);
QString loadUserName();
void saveUserName(const QString &name);
void clearCredentials();
/// The Logbook link can be used for uploads on this platform and build.
bool uploadAvailable();

} // namespace Concept2

/// Talks to the Concept2 Logbook API and its token worker. Refreshes the access
/// token before it expires and once more after a 401; when the refresh token is
/// refused the link is gone and reconnectNeeded() is emitted.
class Concept2Client : public QObject
{
    Q_OBJECT
public:
    using ResponseHandler = std::function<void(int httpStatus, const QByteArray &body)>;

    explicit Concept2Client(QNetworkAccessManager *networkManager, QObject *parent = nullptr);

    /// A client using the saved link, saving the tokens again when they refresh.
    static Concept2Client *fromSavedLink(QNetworkAccessManager *networkManager, QObject *parent);

    void setTokens(const Concept2Tokens &tokens) { m_tokens = tokens; }
    Concept2Tokens tokens() const { return m_tokens; }

    /// Exchange an authorization code; emits tokensChanged() or authFailed().
    void exchangeCode(const QString &code);
    /// GET /api/users/me; emits userFetched() or authFailed()/reconnectNeeded().
    void fetchUser();

    /// Authorized request to the Logbook API (path starts with /api/). The
    /// handler gets the final status: 0 for a network failure, 401 only when
    /// the refreshed token is refused as well.
    void sendAuthorized(QNetworkAccessManager::Operation operation, const QString &path,
                        const QByteArray &jsonBody, ResponseHandler handler);

    /// Seconds clock, replaceable by tests.
    std::function<qint64()> nowSecs;

signals:
    void tokensChanged(const Concept2Tokens &tokens);
    void userFetched(const QString &displayName);
    void authFailed(const QString &message);
    void reconnectNeeded();

private:
    void requestTokens(const QList<QPair<QString, QString>> &form,
                       const std::function<void(bool ok)> &done);
    void sendNow(QNetworkAccessManager::Operation operation, const QString &path,
                 const QByteArray &jsonBody, const std::function<void(int, const QByteArray &)> &handler);
    void refreshThen(const std::function<void(bool ok)> &next);

    QNetworkAccessManager *m_network = nullptr;
    Concept2Tokens m_tokens;
};

#endif // CONCEPT2_CLIENT_H
