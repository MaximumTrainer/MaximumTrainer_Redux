#ifndef CONCEPT2_UPLOADER_H
#define CONCEPT2_UPLOADER_H

#include <QObject>
#include <QString>

#include "concept2_result.h"

class Concept2Client;

/// Uploads a finished rowing activity (its FIT file) to the Concept2 Logbook,
/// once: the result id is remembered per activity file.
class Concept2Uploader : public QObject
{
    Q_OBJECT
public:
    enum class Outcome {
        Uploaded,        ///< created now; resultId is set
        AlreadyUploaded, ///< sent before (here or on the Logbook); nothing sent
        NotRowing,       ///< cycling activity; never sent
        Unreadable,      ///< the activity file could not be read
        NotConnected,    ///< no Logbook link, or the link was revoked
        Rejected,        ///< the Logbook refused the result (422 etc.)
        NetworkError,
    };
    Q_ENUM(Outcome)

    explicit Concept2Uploader(Concept2Client *client, QObject *parent = nullptr);

    void upload(const QString &activityFilePath, const Concept2ResultExtras &extras);

    /// Extras for an upload from this app: local time zone, app version, comments.
    static Concept2ResultExtras defaultExtras(const QString &comments = QString());

    /// Logbook result id this activity was uploaded as, or 0.
    static qint64 uploadedResultId(const QString &activityFilePath);

signals:
    void finished(Concept2Uploader::Outcome outcome, qint64 resultId, const QString &message);

private:
    void rememberUpload(const QString &activityFilePath, qint64 resultId);
    static QString validationMessage(const QByteArray &body);

    Concept2Client *m_client = nullptr;
};

#endif // CONCEPT2_UPLOADER_H
