#include "coursepreview.h"

#include "racecolours.h"
#include "raceview.h"

#include <QPainter>
#include <QPainterPath>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace {
constexpr double kMetresPerDegreeLat = 111320.0;
constexpr double kMapWidth = 210.0;
} // namespace

CoursePreview::CoursePreview(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("coursePreview"));
    setMinimumHeight(180);
}

void CoursePreview::setCourse(const RaceCourse &course, const QHash<QString, double> &climbBestSec)
{
    m_course = course;
    m_climbBestSec = climbBestSec;
    m_climbs.clear();
    for (const RaceCourse::NamedClimb &climb : course.climbs())
        if (climb.lap == 1)
            m_climbs.append(climb);
    update();
}

void CoursePreview::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    if (!m_course)
        return;
    const QRectF all = QRectF(rect()).adjusted(0, 4, 0, -4);
    const QRectF map(all.left(), all.top(), std::min(kMapWidth, all.height() * 1.25), all.height());
    paintMap(painter, map, *m_course);
    paintProfile(painter, QRectF(map.right() + 14, all.top(), all.right() - map.right() - 14, all.height()), *m_course);
}

void CoursePreview::paintMap(QPainter &painter, const QRectF &area, const RaceCourse &course) const
{
    // Always dark, like the map in the ride, so the route reads in both themes.
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x12, 0x18, 0x22));
    painter.drawRoundedRect(area, 8, 8);

    const QVector<RaceCourse::Point> &points = course.points();
    const double lonScale = kMetresPerDegreeLat * std::cos(qDegreesToRadians(points.constFirst().latitude));
    QVector<QPointF> ground;
    ground.reserve(points.size());
    QRectF bounds;
    for (const RaceCourse::Point &point : points) {
        const QPointF at(point.longitude * lonScale, -point.latitude * kMetresPerDegreeLat);
        ground.append(at);
        bounds = bounds.isNull() ? QRectF(at, QSizeF(0.001, 0.001)) : bounds.united(QRectF(at, QSizeF(0.001, 0.001)));
    }
    const QRectF inner = area.adjusted(14, 14, -14, -14);
    const double scale = std::min(inner.width() / bounds.width(), inner.height() / bounds.height());
    const QPointF offset = inner.center() - bounds.center() * scale;
    auto toScreen = [&](const QPointF &at) { return at * scale + offset; };

    // Coloured by gradient, over a dark casing.
    QPainterPath route;
    route.moveTo(toScreen(ground.constFirst()));
    for (qsizetype index = 1; index < ground.size(); ++index)
        route.lineTo(toScreen(ground.at(index)));
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(QColor(0, 0, 0, 200), 6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.drawPath(route);
    for (qsizetype index = 1; index < points.size(); ++index) {
        const double run = points.at(index).distanceM - points.at(index - 1).distanceM;
        const double grade = run > 0.0 ? (points.at(index).elevationM - points.at(index - 1).elevationM) / run : 0.0;
        painter.setPen(QPen(RaceColours::grade(grade), 3, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(toScreen(ground.at(index - 1)), toScreen(ground.at(index)));
    }
    // The start.
    const QPointF start = toScreen(ground.constFirst());
    painter.setPen(QPen(Qt::white, 2));
    painter.setBrush(RaceColours::kYou);
    painter.drawEllipse(start, 5, 5);
}

void CoursePreview::paintWater(QPainter &painter, const QRectF &area)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x3f, 0x86, 0xd0));
    painter.drawRoundedRect(area, 3, 3);
    // Five lanes' buoy lines, the last eighth in red as on a regatta course.
    constexpr int kLines = 4;
    constexpr double kRedShare = 0.875;
    const double dotM = std::max(1.5, area.height() / 18.0);
    for (int line = 1; line <= kLines; ++line) {
        const double y = area.top() + area.height() * line / (kLines + 1);
        const int dots = static_cast<int>((area.width() - 2.0 * dotM) / (dotM * 3.0));
        for (int dot = 0; dot <= dots; ++dot) {
            const double x = area.left() + dotM + dot * dotM * 3.0;
            const bool red = (x - area.left()) / area.width() > kRedShare;
            painter.setBrush(red ? QColor(0xe0, 0x3a, 0x2c) : QColor(0xf4, 0xf2, 0xea));
            painter.drawEllipse(QPointF(x, y), dotM / 2.0, dotM / 2.0);
        }
    }
    painter.restore();
}

void CoursePreview::paintProfile(QPainter &painter, const QRectF &area, const RaceCourse &course) const
{
    const double lapM = course.lapDistanceM();
    double low = 1e9;
    double high = -1e9;
    for (const RaceCourse::Point &point : course.points()) {
        low = std::min(low, point.elevationM);
        high = std::max(high, point.elevationM);
    }
    const double span = std::max(60.0, high - low);
    // Room on top for the climb labels, at the bottom for the km scale.
    const QRectF plot = area.adjusted(0, 44, 0, -18);
    auto toX = [&](double distance) { return plot.left() + plot.width() * std::clamp(distance / lapM, 0.0, 1.0); };
    auto toY = [&](double elevation) { return plot.bottom() - plot.height() * (elevation - low) / span; };

    if (course.onWater())
        paintWater(painter, QRectF(plot.left(), plot.bottom() - plot.height() * 0.45, plot.width(), plot.height() * 0.45));
    // The climbs, shaded behind the profile.
    for (const RaceCourse::NamedClimb &climb : m_climbs) {
        QColor shade = RaceColours::grade(climb.grade);
        shade.setAlpha(45);
        painter.fillRect(QRectF(QPointF(toX(climb.startM), plot.top() - 4), QPointF(toX(climb.endM()), plot.bottom())), shade);
    }

    constexpr int kBands = 120;
    const double segmentM = std::max(40.0, lapM / kBands);
    painter.setPen(Qt::NoPen);
    painter.setRenderHint(QPainter::Antialiasing, false);
    const int bands = course.onWater() ? 0 : static_cast<int>(std::ceil(lapM / segmentM));
    for (int band = 0; band < bands; ++band) {
        const double from = band * segmentM;
        const double to = std::min(lapM, from + segmentM);
        const double grade = (course.elevationAt(to) - course.elevationAt(from)) / (to - from);
        QPolygonF shape;
        shape << QPointF(toX(from), plot.bottom()) << QPointF(toX(from), toY(course.elevationAt(from)))
              << QPointF(toX(to), toY(course.elevationAt(to))) << QPointF(toX(to), plot.bottom());
        painter.setBrush(RaceColours::grade(grade));
        painter.drawPolygon(shape);
    }
    painter.setRenderHint(QPainter::Antialiasing, true);

    // Kilometres along the bottom.
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.85);
    painter.setFont(small);
    painter.setPen(palette().color(QPalette::PlaceholderText));
    const double stepKm = lapM > 20000.0 ? 5.0 : (lapM > 8000.0 ? 2.0 : 1.0);
    for (int tick = 0; tick * stepKm * 1000.0 <= lapM; ++tick) {
        const double km = tick * stepKm;
        painter.drawText(QRectF(toX(km * 1000.0) - 20, plot.bottom() + 2, 40, 16), Qt::AlignCenter,
                         tr("%1 km").arg(km, 0, 'f', 0));
    }

    // Each climb: its name, then length, grade and your best, above its foot.
    QFont nameFont = font();
    nameFont.setBold(true);
    double nextFreeX = area.left();
    for (const RaceCourse::NamedClimb &climb : m_climbs) {
        const double x = std::max(toX(climb.startM), nextFreeX);
        QString detail = tr("%1 km · %2 %").arg(climb.lengthM / 1000.0, 0, 'f', 1).arg(climb.grade * 100.0, 0, 'f', 1);
        const auto best = m_climbBestSec.constFind(climb.key);
        if (best != m_climbBestSec.cend())
            detail += tr(" · best %1").arg(RaceView::clockText(*best));
        const double width = std::max(QFontMetricsF(nameFont).horizontalAdvance(climb.name),
                                      QFontMetricsF(font()).horizontalAdvance(detail)) + 8;
        const double left = std::min(x, area.right() - width);
        painter.setPen(QPen(RaceColours::grade(climb.grade), 2));
        painter.drawLine(QPointF(toX(climb.startM), area.top() + 38), QPointF(toX(climb.startM), plot.bottom()));
        painter.setFont(nameFont);
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(QRectF(left + 4, area.top(), width, 18), Qt::AlignLeft | Qt::AlignVCenter, climb.name);
        painter.setFont(font());
        painter.setPen(best != m_climbBestSec.cend() ? RaceColours::kGhost.darker(palette().color(QPalette::Window).lightness() > 128 ? 160 : 100)
                                                     : palette().color(QPalette::PlaceholderText));
        painter.drawText(QRectF(left + 4, area.top() + 18, width, 18), Qt::AlignLeft | Qt::AlignVCenter, detail);
        nextFreeX = left + width + 12;
    }
}
