#include <QSignalSpy>
#include <QStandardPaths>
#include <QtTest/QtTest>
#include <QUrlQuery>

#include "concept2_client.h"
#include "concept2_mock_network.h"

namespace {
constexpr qint64 kNow = 1'800'000'000;
const QByteArray kTokenReply =
    R"({"access_token":"access-1","token_type":"Bearer","expires_in":604800,"refresh_token":"refresh-1"})";
const QByteArray kRefreshedReply =
    R"({"access_token":"access-2","token_type":"Bearer","expires_in":604800,"refresh_token":"refresh-2"})";
const QByteArray kUserReply =
    R"({"data":{"id":1,"username":"rower42","first_name":"Ada","last_name":"Lovelace"}})";

QUrlQuery formOf(const QByteArray &body) { return QUrlQuery(QString::fromUtf8(body)); }
} // namespace

class TestConcept2Auth : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    void authorizeUrl_carriesClientScopesRedirectAndState();
    void callback_codeWithMatchingState();
    void callback_wrongStateIsRejected();
    void callback_deniedLogin();
    void callback_otherRequestsAreIgnored();

    void exchangeCode_postsToWorkerWithoutSecret();
    void exchangeCode_badCodeReportsFailure();
    void fetchUser_readsName();
    void fetchUser_refreshesOn401AndRetries();
    void fetchUser_refreshesExpiredTokenFirst();
    void fetchUser_revokedTokenAsksToReconnect();
    void fetchUser_networkFailureIsReadable();

    void credentials_roundTripAndClear();

private:
    Concept2Client *makeClient(Concept2MockNetwork &network, const Concept2Tokens &tokens = {});
};

void TestConcept2Auth::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    qunsetenv("MT_CONCEPT2_HOST");
    qunsetenv("MT_CONCEPT2_TOKEN_URL");
}

Concept2Client *TestConcept2Auth::makeClient(Concept2MockNetwork &network, const Concept2Tokens &tokens)
{
    auto *client = new Concept2Client(&network, &network);
    client->nowSecs = []() { return kNow; };
    client->setTokens(tokens);
    return client;
}

void TestConcept2Auth::authorizeUrl_carriesClientScopesRedirectAndState()
{
    const QUrl url = Concept2::authorizeUrl(QStringLiteral("mt-client"), QStringLiteral("state-123"));
    QCOMPARE(url.scheme(), QStringLiteral("https"));
    QCOMPARE(url.host(), QStringLiteral("log.concept2.com"));
    QCOMPARE(url.path(), QStringLiteral("/oauth/authorize"));
    const QUrlQuery query(url);
    QCOMPARE(query.queryItemValue(QStringLiteral("client_id")), QStringLiteral("mt-client"));
    QCOMPARE(query.queryItemValue(QStringLiteral("scope"), QUrl::FullyDecoded), QStringLiteral("user:read,results:write"));
    QCOMPARE(query.queryItemValue(QStringLiteral("response_type")), QStringLiteral("code"));
    QCOMPARE(query.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded),
             QStringLiteral("http://localhost:47219/concept2/callback"));
    QCOMPARE(query.queryItemValue(QStringLiteral("state")), QStringLiteral("state-123"));
}

void TestConcept2Auth::callback_codeWithMatchingState()
{
    const Concept2Callback callback = Concept2::parseCallback(
        "GET /concept2/callback?code=abc&state=s1 HTTP/1.1\r\nHost: localhost\r\n\r\n", QStringLiteral("s1"));
    QCOMPARE(callback.kind, Concept2Callback::Kind::Code);
    QCOMPARE(callback.code, QStringLiteral("abc"));
}

void TestConcept2Auth::callback_wrongStateIsRejected()
{
    const Concept2Callback callback = Concept2::parseCallback(
        "GET /concept2/callback?code=abc&state=forged HTTP/1.1\r\n\r\n", QStringLiteral("s1"));
    QCOMPARE(callback.kind, Concept2Callback::Kind::StateMismatch);
    QVERIFY(callback.code.isEmpty());
}

void TestConcept2Auth::callback_deniedLogin()
{
    const Concept2Callback callback = Concept2::parseCallback(
        "GET /concept2/callback?error=access_denied&state=s1 HTTP/1.1\r\n\r\n", QStringLiteral("s1"));
    QCOMPARE(callback.kind, Concept2Callback::Kind::Denied);
    QCOMPARE(callback.error, QStringLiteral("access_denied"));
}

void TestConcept2Auth::callback_otherRequestsAreIgnored()
{
    QCOMPARE(Concept2::parseCallback("GET /favicon.ico HTTP/1.1\r\n\r\n", QStringLiteral("s1")).kind,
             Concept2Callback::Kind::NotOAuth);
    QCOMPARE(Concept2::parseCallback("GET /concept2/callback HTTP/1.1\r\n\r\n", QStringLiteral("s1")).kind,
             Concept2Callback::Kind::NotOAuth);
}

void TestConcept2Auth::exchangeCode_postsToWorkerWithoutSecret()
{
    Concept2MockNetwork network;
    network.respond(200, kTokenReply);
    Concept2Client *client = makeClient(network);
    QSignalSpy tokensChanged(client, &Concept2Client::tokensChanged);

    client->exchangeCode(QStringLiteral("the-code"));
    QVERIFY(tokensChanged.wait());

    QCOMPARE(network.sent.size(), 1);
    const auto &request = network.sent.first();
    QCOMPARE(request.request.url(), Concept2::tokenWorkerUrl());
    QCOMPARE(request.request.rawHeader("X-MT-Client"), QByteArray("desktop"));
    const QUrlQuery form = formOf(request.body);
    QCOMPARE(form.queryItemValue(QStringLiteral("grant_type")), QStringLiteral("authorization_code"));
    QCOMPARE(form.queryItemValue(QStringLiteral("code")), QStringLiteral("the-code"));
    QCOMPARE(form.queryItemValue(QStringLiteral("redirect_uri"), QUrl::FullyDecoded), Concept2::redirectUri());
    QVERIFY(!form.hasQueryItem(QStringLiteral("client_secret")));

    const Concept2Tokens tokens = client->tokens();
    QCOMPARE(tokens.accessToken, QStringLiteral("access-1"));
    QCOMPARE(tokens.refreshToken, QStringLiteral("refresh-1"));
    QCOMPARE(tokens.expiresAtSecs, kNow + 604800);
}

void TestConcept2Auth::exchangeCode_badCodeReportsFailure()
{
    Concept2MockNetwork network;
    network.respond(400, R"({"error":"invalid_request"})");
    Concept2Client *client = makeClient(network);
    QSignalSpy failed(client, &Concept2Client::authFailed);
    QSignalSpy tokensChanged(client, &Concept2Client::tokensChanged);

    client->exchangeCode(QStringLiteral("bad"));
    QVERIFY(failed.wait());
    QCOMPARE(tokensChanged.count(), 0);
    QVERIFY(!failed.first().first().toString().isEmpty());
}

void TestConcept2Auth::fetchUser_readsName()
{
    Concept2MockNetwork network;
    network.respond(200, kUserReply);
    Concept2Client *client = makeClient(network, {QStringLiteral("access-1"), QStringLiteral("refresh-1"), kNow + 3600});
    QSignalSpy user(client, &Concept2Client::userFetched);

    client->fetchUser();
    QVERIFY(user.wait());
    QCOMPARE(user.first().first().toString(), QStringLiteral("Ada Lovelace"));
    const auto &request = network.sent.first().request;
    QCOMPARE(request.url(), QUrl(QStringLiteral("https://log.concept2.com/api/users/me")));
    QCOMPARE(request.rawHeader("Authorization"), QByteArray("Bearer access-1"));
}

void TestConcept2Auth::fetchUser_refreshesOn401AndRetries()
{
    Concept2MockNetwork network;
    network.respond(401);
    network.respond(200, kRefreshedReply);
    network.respond(200, kUserReply);
    Concept2Client *client = makeClient(network, {QStringLiteral("access-1"), QStringLiteral("refresh-1"), kNow + 3600});
    QSignalSpy user(client, &Concept2Client::userFetched);
    QSignalSpy tokensChanged(client, &Concept2Client::tokensChanged);

    client->fetchUser();
    QVERIFY(user.wait());
    QCOMPARE(network.sent.size(), 3);
    const QUrlQuery refreshForm = formOf(network.sent.at(1).body);
    QCOMPARE(refreshForm.queryItemValue(QStringLiteral("grant_type")), QStringLiteral("refresh_token"));
    QCOMPARE(refreshForm.queryItemValue(QStringLiteral("refresh_token")), QStringLiteral("refresh-1"));
    QCOMPARE(network.sent.at(2).request.rawHeader("Authorization"), QByteArray("Bearer access-2"));
    QCOMPARE(tokensChanged.count(), 1);
    QCOMPARE(client->tokens().refreshToken, QStringLiteral("refresh-2"));
}

void TestConcept2Auth::fetchUser_refreshesExpiredTokenFirst()
{
    Concept2MockNetwork network;
    network.respond(200, kRefreshedReply);
    network.respond(200, kUserReply);
    Concept2Client *client = makeClient(network, {QStringLiteral("access-1"), QStringLiteral("refresh-1"), kNow - 10});
    QSignalSpy user(client, &Concept2Client::userFetched);

    client->fetchUser();
    QVERIFY(user.wait());
    QCOMPARE(network.sent.size(), 2);
    QCOMPARE(network.sent.first().request.url(), Concept2::tokenWorkerUrl());
    QCOMPARE(network.sent.at(1).request.rawHeader("Authorization"), QByteArray("Bearer access-2"));
}

void TestConcept2Auth::fetchUser_revokedTokenAsksToReconnect()
{
    Concept2MockNetwork network;
    network.respond(401);
    network.respond(400, R"({"error":"invalid_request"})");
    Concept2Client *client = makeClient(network, {QStringLiteral("access-1"), QStringLiteral("refresh-1"), kNow + 3600});
    QSignalSpy reconnect(client, &Concept2Client::reconnectNeeded);
    QSignalSpy user(client, &Concept2Client::userFetched);

    client->fetchUser();
    QVERIFY(reconnect.wait());
    QCOMPARE(user.count(), 0);
    QCOMPARE(network.sent.size(), 2);
}

void TestConcept2Auth::fetchUser_networkFailureIsReadable()
{
    Concept2MockNetwork network;
    network.respond(0);
    Concept2Client *client = makeClient(network, {QStringLiteral("access-1"), QStringLiteral("refresh-1"), kNow + 3600});
    QSignalSpy failed(client, &Concept2Client::authFailed);

    client->fetchUser();
    QVERIFY(failed.wait());
    QVERIFY(failed.first().first().toString().contains(QStringLiteral("Concept2")));
}

void TestConcept2Auth::credentials_roundTripAndClear()
{
    Concept2::saveTokens({QStringLiteral("a"), QStringLiteral("r"), 1234});
    Concept2::saveUserName(QStringLiteral("Ada Lovelace"));
    const Concept2Tokens loaded = Concept2::loadTokens();
    QCOMPARE(loaded.accessToken, QStringLiteral("a"));
    QCOMPARE(loaded.refreshToken, QStringLiteral("r"));
    QCOMPARE(loaded.expiresAtSecs, qint64(1234));
    QCOMPARE(Concept2::loadUserName(), QStringLiteral("Ada Lovelace"));

    Concept2::clearCredentials();
    QVERIFY(!Concept2::loadTokens().isLinked());
    QVERIFY(Concept2::loadUserName().isEmpty());
}

QTEST_GUILESS_MAIN(TestConcept2Auth)
#include "tst_concept2_auth.moc"
