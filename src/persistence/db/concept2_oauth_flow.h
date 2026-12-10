#ifndef CONCEPT2_OAUTH_FLOW_H
#define CONCEPT2_OAUTH_FLOW_H

#include <QObject>
#include <QString>

class QTcpServer;
class Concept2Client;

/// Connects a Concept2 Logbook account: opens the Concept2 sign-in in the
/// system browser, catches the redirect on the fixed loopback port, checks
/// `state`, exchanges the code through the token worker, reads the user name
/// and saves everything. finished() is emitted exactly once.
class Concept2OAuthFlow : public QObject
{
    Q_OBJECT
public:
    explicit Concept2OAuthFlow(Concept2Client *client, QObject *parent = nullptr);
    ~Concept2OAuthFlow() override;

    /// False when the loopback port is taken; finished() is not emitted then.
    bool start();

signals:
    /// On success \a detail is the Concept2 user name, otherwise a readable error.
    void finished(bool linked, const QString &detail);

private:
    void onNewConnection();
    void finish(bool linked, const QString &detail);

    Concept2Client *m_client = nullptr;
    QTcpServer *m_server = nullptr;
    QString m_state;
    bool m_done = false;
};

#endif // CONCEPT2_OAUTH_FLOW_H
