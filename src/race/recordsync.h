#ifndef RECORDSYNC_H
#define RECORDSYNC_H

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QVector>

#include <optional>

class QNetworkAccessManager;

///
/// Keeps the signed-in rider's best times on courses and climbs the same on
/// every computer they use (workers/rider-data/): of two times the better one
/// is kept, here and there. CourseRecords' files stay what the app reads, so
/// offline it works as before and catches up at the next chance.
///
class RecordSync : public QObject
{
    Q_OBJECT
public:
    /// \a token: the rider's Intervals.icu token, which tells the worker who they are.
    RecordSync(QNetworkAccessManager *network, const QUrl &worker, const QString &token, QObject *parent = nullptr);

    /// Soon, and only when there is something the worker does not know.
    void schedule();

    /// A track (metres at each second) as text: about a byte a second.
    static QString packTrack(const QVector<float> &track);
    static std::optional<QVector<float>> unpackTrack(const QString &text);

signals:
    /// Better times from another computer were added to CourseRecords.
    void received();

private:
    void sync();
    void send(const QStringList &wanted);
    void take(const QJsonObject &answer);
    bool ready() const;

    QPointer<QNetworkAccessManager> m_network;
    QUrl m_worker;
    QString m_token;
    QString m_scope;   // whose records: an answer must not reach the next account
    QJsonObject m_known;   // the bests as the worker last had them
    QSet<QString> m_sent;   // with their track, since schedule()
    QTimer m_soon;
    bool m_busy = false;
    bool m_syncedOnce = false;
};

#endif // RECORDSYNC_H
