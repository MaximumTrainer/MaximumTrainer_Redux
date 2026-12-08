#include "workoutprofile.h"

#include "interval.h"
#include "powerzones.h"
#include "util.h"
#include "workout.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmapCache>
#include <algorithm>

namespace WorkoutProfile {

double scaleTopFtp(const Workout &workout)
{
    constexpr double kCommonTopFtp = 1.6;
    double highest = 0.0;
    for (const Interval &interval : workout.getLstInterval()) {
        if (interval.getPowerStepType() != Interval::NONE)
            highest = std::max({highest, interval.getFTP_start(), interval.getFTP_end()});
    }
    return std::max(kCommonTopFtp, highest * 1.05);
}

void paint(QPainter *painter, const QRectF &rect, const Workout &workout, const QVector<int> &zoneBounds,
           double progress)
{
    double totalSec = 0.0;
    for (const Interval &interval : workout.getLstInterval())
        totalSec += Util::convertQTimeToSecD(interval.getDurationQTime());
    if (totalSec <= 0.0 || rect.width() < 2.0 || rect.height() < 2.0)
        return;

    const double topFtp = scaleTopFtp(workout);
    const double pxPerSec = rect.width() / totalSec;
    const auto yFor = [&](double ftp) { return rect.bottom() - std::clamp(ftp / topFtp, 0.0, 1.0) * rect.height(); };
    // A hairline between blocks where the power steps, once they are wide
    // enough to keep it (steps that only change cadence stay one block).
    const double gapPx = 1.0;
    const QList<Interval> &intervals = workout.getLstInterval();

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);
    double startSec = 0.0;
    for (qsizetype position = 0; position < intervals.size(); ++position) {
        const Interval &interval = intervals.at(position);
        const double durationSec = Util::convertQTimeToSecD(interval.getDurationQTime());
        const double left = rect.left() + startSec * pxPerSec;
        const double width = durationSec * pxPerSec;
        startSec += durationSec;
        if (interval.getPowerStepType() == Interval::NONE || width <= 0.0)
            continue;
        const bool carriesOn = position + 1 < intervals.size()
                               && intervals.at(position + 1).getPowerStepType() != Interval::NONE
                               && qFuzzyCompare(intervals.at(position + 1).getFTP_start(), interval.getFTP_end());
        // Blocks that carry on overlap by half a pixel, or antialiasing leaves a seam.
        const double right = carriesOn ? left + width + 0.5 : left + (width > 3.0 * gapPx ? width - gapPx : width);
        QPainterPath block;
        block.moveTo(left, rect.bottom());
        block.lineTo(left, yFor(interval.getFTP_start()));
        block.lineTo(right, yFor(interval.getFTP_end()));
        block.lineTo(right, rect.bottom());
        block.closeSubpath();
        painter->setBrush(PowerZones::brush(interval.getFTP_start() * 100.0, interval.getFTP_end() * 100.0,
                                            zoneBounds, 255));
        painter->drawPath(block);
    }
    if (progress >= 0.0) {
        const double x = rect.left() + std::clamp(progress, 0.0, 1.0) * rect.width();
        painter->setBrush(Qt::white);
        painter->drawRect(QRectF(x - 1.0, rect.top(), 2.0, rect.height()));
    }
    painter->restore();
}

QPixmap pixmap(const Workout &workout, const QVector<int> &zoneBounds, const QSize &size, qreal devicePixelRatio)
{
    QString bounds;
    for (const int bound : zoneBounds)
        bounds += QString::number(bound) + QLatin1Char(',');
    QString shape;
    for (const Interval &interval : workout.getLstInterval())
        shape += QStringLiteral("%1/%2/%3/%4;")
                     .arg(Util::convertQTimeToSecD(interval.getDurationQTime()))
                     .arg(int(interval.getPowerStepType()))
                     .arg(interval.getFTP_start())
                     .arg(interval.getFTP_end());
    const QString key = QStringLiteral("workoutprofile:%1x%2@%3|%4|%5")
                            .arg(size.width()).arg(size.height()).arg(devicePixelRatio).arg(bounds, shape);
    QPixmap cached;
    if (QPixmapCache::find(key, &cached))
        return cached;
    QPixmap drawn(size * devicePixelRatio);
    drawn.setDevicePixelRatio(devicePixelRatio);
    drawn.fill(Qt::transparent);
    QPainter painter(&drawn);
    paint(&painter, QRectF(QPointF(0, 0), QSizeF(size)), workout, zoneBounds);
    painter.end();
    QPixmapCache::insert(key, drawn);
    return drawn;
}

} // namespace WorkoutProfile
