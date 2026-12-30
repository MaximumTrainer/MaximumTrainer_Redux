#ifndef ACHIEVEMENTSYNC_H
#define ACHIEVEMENTSYNC_H

#include <QDateTime>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QUrl>

class QNetworkAccessManager;
class QNetworkReply;

///
/// Keeps the signed-in rider's achievements the same on every computer they use
/// (workers/rider-data/): sends the ones earned here, adds the ones earned
/// elsewhere. Nothing is ever taken away, and AchievementStore stays the one the
/// app reads, so offline it works as before and catches up at the next chance.
///
class AchievementSync : public QObject
{
    Q_OBJECT
public:
    /// \a token: the rider's Intervals.icu token, which tells the worker who they are.
    AchievementSync(QNetworkAccessManager *network, const QUrl &worker, const QString &token, QObject *parent = nullptr);

    /// MT_RIDER_DATA_URL, else the live worker for a released app; empty: nowhere.
    static QUrl workerUrl();

    static bool enabled();
    /// Turning it off also deletes the online copy.
    void setEnabled(bool on);

    /// Soon, and only when there is something the worker does not know.
    void schedule();

signals:
    /// Achievements from another computer were added to AchievementStore.
    void received();

private:
    void sync();
    void forget();
    void add(const QByteArray &answer, const QMap<QString, QDateTime> &sent);
    QNetworkReply *send(const QByteArray &method, const QString &path, const QByteArray &body = {});

    QPointer<QNetworkAccessManager> m_network;
    QUrl m_worker;
    QString m_token;
    QString m_scope;   // whose achievements: an answer must not reach the next account
    QMap<QString, QDateTime> m_known;   // what the worker was told and told us
    QPointer<QNetworkReply> m_reply;
    QTimer m_soon;
    bool m_syncedOnce = false;
};

#endif // ACHIEVEMENTSYNC_H
