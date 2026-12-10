#ifndef CONCEPT2_RESULT_H
#define CONCEPT2_RESULT_H

#include <QJsonObject>
#include <QString>
#include <QTimeZone>

#include "workouthistorydetail.h"
#include "workouthistorysummary.h"

/// What the Logbook wants that a FIT file doesn't hold.
struct Concept2ResultExtras
{
    QTimeZone timeZone; ///< invalid = this computer's local time, without a zone name
    QString comments;
    QString weightClass = QStringLiteral("H"); ///< "H" or "L"
    int dragFactor = 0;                         ///< 0 when unknown
    QString pm5SerialNumber;
    QString pm5FirmwareVersion;
    QString clientVersion;
};

/// Builds the Concept2 Logbook result JSON (POST /api/users/me/results) for a
/// finished rowing activity read back from its FIT file.
namespace Concept2Result {

/// Logbook `date`: the END of the piece in local time, "yyyy-MM-dd hh:mm:ss".
QString logbookDate(const QDateTime &start, int durationSec, const QTimeZone &timeZone);

QJsonObject build(const WorkoutHistorySummary &summary, const WorkoutHistoryDetail &detail,
                  const Concept2ResultExtras &extras);

} // namespace Concept2Result

#endif // CONCEPT2_RESULT_H
