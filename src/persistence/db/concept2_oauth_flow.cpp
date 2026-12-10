#include "concept2_oauth_flow.h"

#include "concept2_client.h"
#include "logger.h"

#include <QDesktopServices>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUuid>

Concept2OAuthFlow::Concept2OAuthFlow(Concept2Client *client, QObject *parent)
    : QObject(parent), m_client(client)
{
}

Concept2OAuthFlow::~Concept2OAuthFlow()
{
    if (m_server)
        m_server->close();
}

bool Concept2OAuthFlow::start()
{
    m_server = new QTcpServer(this);
    if (!m_server->listen(QHostAddress::LocalHost, Concept2::kRedirectPort)) {
        LOG_WARN("Concept2OAuthFlow", QStringLiteral("could not listen on port %1: %2")
                                          .arg(Concept2::kRedirectPort).arg(m_server->errorString()));
        return false;
    }
    connect(m_server, &QTcpServer::newConnection, this, &Concept2OAuthFlow::onNewConnection);

    connect(m_client, &Concept2Client::tokensChanged, this, [this](const Concept2Tokens &tokens) {
        Concept2::saveTokens(tokens);
        m_client->fetchUser();
    });
    connect(m_client, &Concept2Client::userFetched, this, [this](const QString &name) {
        Concept2::saveUserName(name);
        LOG_INFO("Concept2OAuthFlow", QStringLiteral("Concept2 Logbook linked"));
        finish(true, name);
    });
    connect(m_client, &Concept2Client::authFailed, this, [this](const QString &message) { finish(false, message); });
    connect(m_client, &Concept2Client::reconnectNeeded, this, [this]() {
        finish(false, tr("Concept2 did not accept the sign-in. Please try again."));
    });

    m_state = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QDesktopServices::openUrl(Concept2::authorizeUrl(Concept2::clientId(), m_state));
    return true;
}

void Concept2OAuthFlow::onNewConnection()
{
    QTcpSocket *socket = m_server->nextPendingConnection();
    if (!socket)
        return;
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
        const Concept2Callback callback = Concept2::parseCallback(socket->readAll(), m_state);
        if (callback.kind == Concept2Callback::Kind::NotOAuth) {
            socket->write("HTTP/1.1 204 No Content\r\nConnection: close\r\n\r\n");
            socket->disconnectFromHost();
            return;
        }

        const QByteArray html =
            "<html><head><meta charset='utf-8'><title>MaximumTrainer</title></head>"
            "<body style='font-family:sans-serif;text-align:center;padding-top:60px;'>"
            "<h2>You can close this tab and return to MaximumTrainer.</h2></body></html>";
        QByteArray response = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n";
        response += "Content-Length: " + QByteArray::number(html.size()) + "\r\nConnection: close\r\n\r\n";
        response += html;
        socket->write(response);
        socket->flush();
        socket->disconnectFromHost();
        m_server->close();

        switch (callback.kind) {
        case Concept2Callback::Kind::Code:
            m_client->exchangeCode(callback.code);
            break;
        case Concept2Callback::Kind::Denied:
            finish(false, tr("The Concept2 sign-in was cancelled."));
            break;
        case Concept2Callback::Kind::StateMismatch:
            LOG_WARN("Concept2OAuthFlow", QStringLiteral("redirect state did not match; ignored"));
            finish(false, tr("The Concept2 sign-in could not be verified. Please try again."));
            break;
        case Concept2Callback::Kind::NotOAuth:
            break;
        }
    });
}

void Concept2OAuthFlow::finish(bool linked, const QString &detail)
{
    if (m_done)
        return;
    m_done = true;
    if (m_server)
        m_server->close();
    emit finished(linked, detail);
}
