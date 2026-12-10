#include "concept2_uploader.h"

#include "concept2_client.h"
#include "fitactivitydetailreader.h"
#include "fitactivityreader.h"
#include "logger.h"
#include "setting_keys.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace {
// The duplicate marker for an upload whose Logbook id we never learned (409).
constexpr qint64 kKnownDuplicate = -1;
}

Concept2Uploader::Concept2Uploader(Concept2Client *client, QObject *parent)
    : QObject(parent), m_client(client)
{
}

Concept2ResultExtras Concept2Uploader::defaultExtras(const QString &comments)
{
    Concept2ResultExtras extras;
    extras.comments = comments;
#if QT_CONFIG(timezone)
    extras.timeZone = QTimeZone::systemTimeZone();
#endif
    extras.clientVersion = QCoreApplication::applicationVersion();
    return extras;
}

qint64 Concept2Uploader::uploadedResultId(const QString &activityFilePath)
{
    return AppSettings::read(SettingKeys::Concept2::UploadedResults)
        .value(QFileInfo(activityFilePath).fileName())
        .toLongLong();
}

void Concept2Uploader::rememberUpload(const QString &activityFilePath, qint64 resultId)
{
    QVariantMap uploaded = AppSettings::read(SettingKeys::Concept2::UploadedResults);
    uploaded.insert(QFileInfo(activityFilePath).fileName(), resultId);
    AppSettings::write(SettingKeys::Concept2::UploadedResults, uploaded);
}

QString Concept2Uploader::validationMessage(const QByteArray &body)
{
    const QJsonObject reply = QJsonDocument::fromJson(body).object();
    QStringList problems;
    const QJsonObject errors = reply.value(QStringLiteral("errors")).toObject();
    for (auto it = errors.begin(); it != errors.end(); ++it) {
        for (const QJsonValue problem : it.value().toArray())
            problems << problem.toString();
    }
    if (problems.isEmpty())
        problems << reply.value(QStringLiteral("message")).toString();
    problems.removeAll(QString());
    return problems.join(QLatin1Char(' '));
}

void Concept2Uploader::upload(const QString &activityFilePath, const Concept2ResultExtras &extras)
{
    if (uploadedResultId(activityFilePath) != 0) {
        emit finished(Outcome::AlreadyUploaded, uploadedResultId(activityFilePath),
                      tr("This workout is already in your Concept2 Logbook."));
        return;
    }
    if (!m_client->tokens().isLinked()) {
        emit finished(Outcome::NotConnected, 0, tr("Connect your Concept2 Logbook in Preferences > Accounts."));
        return;
    }

    const WorkoutHistorySummary summary = FitActivityReader::readFile(activityFilePath);
    if (!summary.valid || summary.durationSec <= 0) {
        emit finished(Outcome::Unreadable, 0, tr("Could not read the workout file."));
        return;
    }
    if (!summary.rowing) {
        emit finished(Outcome::NotRowing, 0, tr("Only rowing workouts go to the Concept2 Logbook."));
        return;
    }
    const WorkoutHistoryDetail detail = FitActivityDetailReader::readFile(activityFilePath);
    const QByteArray body = QJsonDocument(Concept2Result::build(summary, detail, extras)).toJson(QJsonDocument::Compact);

    m_client->sendAuthorized(
        QNetworkAccessManager::PostOperation, QStringLiteral("/api/users/me/results"), body,
        [this, activityFilePath](int status, const QByteArray &reply) {
            switch (status) {
            case 200:
            case 201: {
                const qint64 resultId = QJsonDocument::fromJson(reply).object()
                                            .value(QStringLiteral("data")).toObject()
                                            .value(QStringLiteral("id")).toVariant().toLongLong();
                rememberUpload(activityFilePath, resultId > 0 ? resultId : kKnownDuplicate);
                LOG_INFO("Concept2Uploader", QStringLiteral("uploaded as result %1").arg(resultId));
                emit finished(Outcome::Uploaded, resultId, tr("Uploaded to your Concept2 Logbook."));
                return;
            }
            case 409:
                rememberUpload(activityFilePath, kKnownDuplicate);
                emit finished(Outcome::AlreadyUploaded, kKnownDuplicate,
                              tr("This workout is already in your Concept2 Logbook."));
                return;
            case 401:
                emit finished(Outcome::NotConnected, 0,
                              tr("Your Concept2 Logbook link has expired. Reconnect it in Preferences > Accounts."));
                return;
            case 0:
                emit finished(Outcome::NetworkError, 0,
                              tr("Could not reach the Concept2 Logbook. You can retry from History."));
                return;
            default: {
                const QString detailText = validationMessage(reply);
                LOG_WARN("Concept2Uploader", QStringLiteral("upload refused (HTTP %1): %2")
                                                 .arg(status).arg(QString::fromUtf8(reply.left(300))));
                emit finished(Outcome::Rejected, 0,
                              detailText.isEmpty()
                                  ? tr("The Concept2 Logbook refused the workout (HTTP %1).").arg(status)
                                  : tr("The Concept2 Logbook refused the workout: %1").arg(detailText));
                return;
            }
            }
        });
}
