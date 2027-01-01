#ifndef FITACTIVITYREADER_H
#define FITACTIVITYREADER_H

#include <QDate>
#include <QString>
#include "workouthistorysummary.h"
#include "fit_device_info_mesg_listener.hpp"
#include "fit_record_mesg_listener.hpp"
#include "fit_session_mesg_listener.hpp"

#include <optional>

class FitActivityReader : public fit::SessionMesgListener, public fit::DeviceInfoMesgListener,
                          public fit::RecordMesgListener
{
public:
    static WorkoutHistorySummary readFile(const QString &filePath);
    /// Workout name from a history file name: yyyy-MM-dd(hh-mm-ss)-MT-username-WorkoutName.fit
    static QString workoutNameFromFileName(const QString &filePath);
    /// The day a ride was saved, from its file name ("2026-12-10(07-17-26)-MT-..."); invalid otherwise.
    static QDate dateFromFileName(const QString &filePath);

private:
    void OnMesg(fit::SessionMesg &mesg) override;
    void OnMesg(fit::DeviceInfoMesg &mesg) override;
    void OnMesg(fit::RecordMesg &mesg) override;

    WorkoutHistorySummary m_summary;
    std::optional<double> m_lastAltitudeM;
};

#endif // FITACTIVITYREADER_H
