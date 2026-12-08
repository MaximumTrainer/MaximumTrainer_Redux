#ifndef ZONEBLOCKFILL_H
#define ZONEBLOCKFILL_H

#include <QBrush>
#include <QLinearGradient>
#include <QList>
#include <QPointF>

#include "qwt_plot_shapeitem.h"
#include "shapefactory.h"

/// A lighter fill under a power target band (points: bottom-left, top-left,
/// top-right, bottom-right) down to 0 W, so the workout reads as zone-coloured
/// blocks, as in the workout list, while the band still shows the target range.
inline QwtPlotShapeItem *zoneBlockFill(const QList<QPointF> &band, const QBrush &zoneBrush, int alpha, double z)
{
    QBrush fill = zoneBrush;
    if (const QGradient *gradient = zoneBrush.gradient()) {
        QLinearGradient faded(0, 0, 1, 0);
        faded.setCoordinateMode(QGradient::ObjectMode);
        for (QGradientStop stop : gradient->stops()) {
            stop.second.setAlpha(alpha);
            faded.setColorAt(stop.first, stop.second);
        }
        fill = QBrush(faded);
    } else {
        QColor color = zoneBrush.color();
        color.setAlpha(alpha);
        fill.setColor(color);
    }
    auto *item = new QwtPlotShapeItem(QStringLiteral("ZONE_BLOCK_FILL"));
    item->setRenderHint(QwtPlotItem::RenderAntialiased, band.at(1).y() != band.at(2).y());
    item->setShape(ShapeFactory::path({QPointF(band.at(0).x(), 0.0), band.at(0), band.at(3),
                                       QPointF(band.at(3).x(), 0.0)}));
    item->setPen(Qt::NoPen);
    item->setBrush(fill);
    item->setZ(z);
    return item;
}

#endif // ZONEBLOCKFILL_H
