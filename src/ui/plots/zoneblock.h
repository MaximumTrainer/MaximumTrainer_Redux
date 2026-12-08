#ifndef ZONEBLOCK_H
#define ZONEBLOCK_H

#include <QBrush>
#include <QLinearGradient>
#include <QList>
#include <QPainterPath>
#include <QPen>
#include <QPointF>

#include "qwt_plot_shapeitem.h"

/// A power target drawn as a zone-coloured block from 0 W up to the target,
/// one colour throughout as in the workout list, with a bright line on the
/// target. \a band is the target range: bottom-left, top-left, top-right,
/// bottom-right.
namespace ZoneBlock {

inline QPointF targetAt(const QPointF &low, const QPointF &high)
{
    return {low.x(), (low.y() + high.y()) / 2.0};
}

inline QPainterPath blockPath(const QList<QPointF> &band)
{
    const QPointF left = targetAt(band.at(0), band.at(1));
    const QPointF right = targetAt(band.at(3), band.at(2));
    QPainterPath path(QPointF(left.x(), 0.0));
    path.lineTo(left);
    path.lineTo(right);
    path.lineTo(right.x(), 0.0);
    path.closeSubpath();
    return path;
}

inline QBrush withAlpha(const QBrush &brush, int alpha)
{
    if (const QGradient *gradient = brush.gradient()) {
        QLinearGradient faded(0, 0, 1, 0);
        faded.setCoordinateMode(QGradient::ObjectMode);
        for (QGradientStop stop : gradient->stops()) {
            stop.second.setAlpha(alpha);
            faded.setColorAt(stop.first, stop.second);
        }
        return {faded};
    }
    QColor color = brush.color();
    color.setAlpha(alpha);
    return {color};
}

inline QwtPlotShapeItem *targetLine(const QList<QPointF> &band, const QColor &zoneColor, double z)
{
    QPainterPath line(targetAt(band.at(0), band.at(1)));
    line.lineTo(targetAt(band.at(3), band.at(2)));
    auto *item = new QwtPlotShapeItem(QStringLiteral("ZONE_TARGET_LINE"));
    item->setRenderHint(QwtPlotItem::RenderAntialiased, true);
    item->setShape(line);
    item->setPen(QPen(zoneColor.lighter(135), 2.0));
    item->setBrush(Qt::NoBrush);
    item->setZ(z);
    return item;
}

/// The zoomed mini plots keep the target band; under it, a lighter fill down
/// to 0 W shows it is the same block.
inline QwtPlotShapeItem *fillUnder(const QList<QPointF> &band, const QBrush &zoneBrush, int alpha, double z)
{
    QPainterPath path(QPointF(band.at(0).x(), 0.0));
    path.lineTo(band.at(0));
    path.lineTo(band.at(3));
    path.lineTo(band.at(3).x(), 0.0);
    path.closeSubpath();
    auto *item = new QwtPlotShapeItem(QStringLiteral("ZONE_BLOCK_FILL"));
    item->setRenderHint(QwtPlotItem::RenderAntialiased, band.at(1).y() != band.at(2).y());
    item->setShape(path);
    item->setPen(QPen(Qt::NoPen));
    item->setBrush(withAlpha(zoneBrush, alpha));
    item->setZ(z);
    return item;
}

} // namespace ZoneBlock

#endif // ZONEBLOCK_H
