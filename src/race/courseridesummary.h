#ifndef COURSERIDESUMMARY_H
#define COURSERIDESUMMARY_H

#include <QString>
#include <QVector>

#include <optional>

/// One ride on a course, split up: each lap, each climb and the finish, with
/// the best you had before this ride to compare against. Kept next to the
/// ride's FIT file (see pathFor) so History can show it again.
struct CourseRideSummary
{
    struct Climb {
        QString name;
        int lap = 1;
        double seconds = 0.0;
        std::optional<double> previousBestSec;   // none: the first time up
    };

    QString courseId;
    QString courseName;
    int laps = 1;                      // laps in the course (0 on a workout's endless road)
    QVector<double> lapSeconds;        // each lap ridden in full, in order
    QVector<Climb> climbs;             // in the order you rode them
    std::optional<double> finishSec;   // none: the ride stopped before the line
    std::optional<double> previousBestFinishSec;

    bool isEmpty() const { return lapSeconds.isEmpty() && climbs.isEmpty() && !finishSec; }

    /// The summary file for a ride's FIT file ("ride.fit" -> "ride.course.json").
    static QString pathFor(const QString &fitFilePath);
    bool save(const QString &path) const;
    static std::optional<CourseRideSummary> load(const QString &path);
};

#endif // COURSERIDESUMMARY_H
