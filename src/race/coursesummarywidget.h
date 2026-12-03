#ifndef COURSESUMMARYWIDGET_H
#define COURSESUMMARYWIDGET_H

#include "courseridesummary.h"

#include <QWidget>

/// A course ride split up: the finish, each lap and each climb, against the
/// best you had before. In the summary after a ride and in History.
class CourseSummaryWidget : public QWidget
{
    Q_OBJECT

public:
    explicit CourseSummaryWidget(const CourseRideSummary &summary, QWidget *parent = nullptr);

    /// "New best! -0:12", "+0:40 on your best" or "First time", and its colour.
    static QString verdict(double seconds, std::optional<double> previousBestSec);
    static QColor verdictColour(double seconds, std::optional<double> previousBestSec);
};

#endif // COURSESUMMARYWIDGET_H
