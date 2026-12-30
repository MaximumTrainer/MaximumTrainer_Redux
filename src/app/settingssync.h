#ifndef SETTINGSSYNC_H
#define SETTINGSSYNC_H

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

///
/// Keeps the signed-in rider's preferences the same on every computer they use
/// (workers/rider-data/); for each setting the last change wins. What belongs to
/// a computer stays on it: sensors, trainer, graphics level, volumes, windows,
/// folders, sign-ins.
///
/// Others' changes are taken at sign-in only (pull()), before anything has read
/// a setting; yours are sent while the app runs (watch()) and as it closes
/// (flush()). Offline, a change keeps its time and goes at the next chance.
///
class SettingsSync : public QObject
{
    Q_OBJECT
public:
    SettingsSync(QNetworkAccessManager *network, const QUrl &worker, const QString &token, QObject *parent = nullptr);

    /// pulled() follows, at the latest after \a timeoutMs.
    void pull(int timeoutMs);
    void watch();
    /// Waits for the last changes to go, at most \a timeoutMs.
    void flush(int timeoutMs);

signals:
    /// \a changed: some settings here are not what they were.
    void pulled(bool changed);

private:
    QNetworkReply *send(const QJsonObject &settings, int timeoutMs);
    void sendChanges();
    void apply(const QByteArray &answer, const QJsonObject &before);
    bool ready() const;

    QPointer<QNetworkAccessManager> m_network;
    QUrl m_worker;
    QString m_token;
    QString m_scope;   // whose settings: an answer must not reach the next account
    QPointer<QNetworkReply> m_reply;
    QTimer m_look;
};

#endif // SETTINGSSYNC_H
