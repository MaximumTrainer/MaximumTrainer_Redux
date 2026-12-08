#ifndef ZONEBLOCK_H
#define ZONEBLOCK_H

#include <QColor>
#include <QList>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QVector>
#include <algorithm>

#include "interval.h"
#include "powerzones.h"
#include "qwt_plot_shapeitem.h"

/// A power target drawn on a QWT graph as zone-coloured shapes. A ramp that
/// crosses zones is cut into solid pieces where it crosses each bound: QWT
/// clips shapes to the area being repainted, so a gradient relative to the
/// shape (QGradient::ObjectMode) would shift with every partial repaint.
namespace ZoneBlock {

enum class Shape {
    Block,      ///< 0 W up to the target, one colour, as in the workout list
    Band,       ///< the target range, target ± range (zoomed mini plots)
    FillUnder,  ///< 0 W up to the band (under a Band, lighter)
};

struct Piece {
    double from;   ///< fraction of the interval
    double to;
    int zone;
};

inline QVector<Piece> pieces(double startPct, double endPct, const QVector<int> &bounds)
{
    QVector<double> cuts {0.0, 1.0};
    const double lowPct = std::min(startPct, endPct);
    const double highPct = std::max(startPct, endPct);
    for (const int bound : bounds) {
        if (bound > lowPct && bound < highPct)
            cuts.append((bound - startPct) / (endPct - startPct));
    }
    std::sort(cuts.begin(), cuts.end());
    QVector<Piece> result;
    for (qsizetype cut = 0; cut + 1 < cuts.size(); ++cut) {
        const double middle = (cuts.at(cut) + cuts.at(cut + 1)) / 2.0;
        result.append({cuts.at(cut), cuts.at(cut + 1),
                       PowerZones::zoneForPct(startPct + (endPct - startPct) * middle, bounds)});
    }
    return result;
}

inline QList<QwtPlotShapeItem *> shapes(double startSec, double durationSec, const Interval &interval, double ftpWatts,
                                        const QVector<int> &bounds, Shape shape, int alpha, double z)
{
    const double startPct = interval.getFTP_start() * 100.0;
    const double endPct = interval.getFTP_end() * 100.0;
    const double range = interval.getFTP_range();
    const auto xAt = [&](double fraction) { return startSec + durationSec * fraction; };
    const auto wattsAt = [&](double fraction) {
        return ftpWatts * (interval.getFTP_start() + (interval.getFTP_end() - interval.getFTP_start()) * fraction);
    };
    QList<QwtPlotShapeItem *> items;
    for (const Piece &piece : pieces(startPct, endPct, bounds)) {
        const double low = shape == Shape::Band ? -range : 0.0;
        const double high = shape == Shape::Band ? range : (shape == Shape::FillUnder ? -range : 0.0);
        const auto bottomAt = [&](double fraction) { return shape == Shape::Band ? wattsAt(fraction) + low : 0.0; };
        QPainterPath path(QPointF(xAt(piece.from), bottomAt(piece.from)));
        path.lineTo(xAt(piece.from), wattsAt(piece.from) + high);
        path.lineTo(xAt(piece.to), wattsAt(piece.to) + high);
        path.lineTo(xAt(piece.to), bottomAt(piece.to));
        path.closeSubpath();
        QColor color = PowerZones::color(piece.zone);
        color.setAlpha(alpha);
        auto *item = new QwtPlotShapeItem(QStringLiteral("ZONE_BLOCK"));
        item->setRenderHint(QwtPlotItem::RenderAntialiased, startPct != endPct);
        item->setShape(path);
        item->setPen(QPen(Qt::NoPen));
        item->setBrush(color);
        item->setZ(z);
        items.append(item);
    }
    return items;
}

/// A bright line on the target, in each piece's zone colour.
inline QList<QwtPlotShapeItem *> targetLines(double startSec, double durationSec, const Interval &interval,
                                             double ftpWatts, const QVector<int> &bounds, double z)
{
    const auto wattsAt = [&](double fraction) {
        return ftpWatts * (interval.getFTP_start() + (interval.getFTP_end() - interval.getFTP_start()) * fraction);
    };
    QList<QwtPlotShapeItem *> items;
    for (const Piece &piece : pieces(interval.getFTP_start() * 100.0, interval.getFTP_end() * 100.0, bounds)) {
        QPainterPath line(QPointF(startSec + durationSec * piece.from, wattsAt(piece.from)));
        line.lineTo(startSec + durationSec * piece.to, wattsAt(piece.to));
        auto *item = new QwtPlotShapeItem(QStringLiteral("ZONE_TARGET_LINE"));
        item->setRenderHint(QwtPlotItem::RenderAntialiased, true);
        item->setShape(line);
        item->setPen(QPen(PowerZones::color(piece.zone).lighter(135), 2.0));
        item->setBrush(Qt::NoBrush);
        item->setZ(z);
        items.append(item);
    }
    return items;
}

/// The middle of a target range (points: bottom-left, top-left, top-right,
/// bottom-right), for cadence and heart-rate targets drawn as a line.
inline QPainterPath midline(const QList<QPointF> &band)
{
    QPainterPath line(QPointF(band.at(0).x(), (band.at(0).y() + band.at(1).y()) / 2.0));
    line.lineTo(band.at(3).x(), (band.at(3).y() + band.at(2).y()) / 2.0);
    return line;
}

} // namespace ZoneBlock

#endif // ZONEBLOCK_H
