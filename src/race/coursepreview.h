#ifndef COURSEPREVIEW_H
#define COURSEPREVIEW_H

#include "racecourse.h"

#include <QHash>
#include <QWidget>

#include <optional>

/// The course picked on the Courses page, before you start: the route on a
/// map and one lap's profile in the gradient colours, each named climb
/// marked with its length, grade and your best time up it.
class CoursePreview : public QWidget
{
    Q_OBJECT

public:
    explicit CoursePreview(QWidget *parent = nullptr);

    /// \a climbBestSec: your best up each climb, by climb key.
    void setCourse(const RaceCourse &course, const QHash<QString, double> &climbBestSec);
    QSize sizeHint() const override { return {900, 210}; }
    /// A course on water in place of its (flat) profile: the water with
    /// its lane buoys, red over the last stretch.
    static void paintWater(QPainter &painter, const QRectF &area);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void paintMap(QPainter &painter, const QRectF &area, const RaceCourse &course) const;
    void paintProfile(QPainter &painter, const QRectF &area, const RaceCourse &course) const;

    std::optional<RaceCourse> m_course;
    QVector<RaceCourse::NamedClimb> m_climbs;   // the first lap's
    QHash<QString, double> m_climbBestSec;
};

#endif // COURSEPREVIEW_H
