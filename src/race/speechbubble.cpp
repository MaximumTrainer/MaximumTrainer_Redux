#include "speechbubble.h"

#include <QColor>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QTextLayout>
#include <QVector>

#include <algorithm>
#include <array>
#include <cmath>

namespace SpeechBubble {
namespace {

const QColor kCloud(0xff, 0xfb, 0xee);
const QColor kShade(0xc9, 0xdd, 0xe6);
const QColor kInk(0x2b, 0x3a, 0x55);
constexpr double kOutlinePx = 2.2;
constexpr double kPadAcrossPx = 17.0;
constexpr double kPadDownPx = 11.0;
const QColor kHarder(0x3f, 0xb8, 0x5a);
const QColor kEasier(0xf5, 0x8a, 0x2b);
constexpr double kNumberAtPx = -13.0;   // from the gear cloud's middle
constexpr double kArrowAtPx = 21.0;

struct Lobe {
    QPointF centre;
    double radius = 0.0;
};

/// Past its size and back: 0 at 0, 1 at 1.
double bounce(double share)
{
    constexpr double kOver = 2.2;
    const double left = share - 1.0;
    return 1.0 + (kOver + 1.0) * left * left * left + kOver * left * left;
}

/// Round lobes along the edge, breathing out of step with each other.
QVector<Lobe> lobesOf(const QRectF &box, double seconds)
{
    const double radius = std::min(15.0, box.height() * 0.3);
    const QRectF inner = box.adjusted(radius, radius, -radius, -radius);
    const int across = std::max(2, static_cast<int>(std::lround(inner.width() / (radius * 1.45))));
    QVector<Lobe> lobes;
    const auto add = [&](double x, double y, double size) {
        const auto index = static_cast<double>(lobes.size());
        lobes.append({QPointF(x, y), radius * size * (1.0 + 0.05 * std::sin(seconds * 2.4 + index * 1.9))});
    };
    for (int at = 0; at <= across; ++at) {
        const double x = inner.left() + inner.width() * at / across;
        add(x, inner.top(), at % 2 == 0 ? 1.0 : 1.22);
        add(x, inner.bottom(), at % 2 == 0 ? 1.12 : 0.95);
    }
    add(inner.left() - radius * 0.25, inner.center().y(), 1.1);
    add(inner.right() + radius * 0.25, inner.center().y(), 1.1);
    return lobes;
}

QPainterPath tailTo(const QRectF &box, const QPointF &mouth)
{
    const double rootX = std::clamp(mouth.x(), box.left() + box.width() * 0.22, box.right() - box.width() * 0.22);
    const double rootY = box.bottom() - 8.0;
    constexpr double kHalfRootPx = 7.5;
    const QPointF bend((rootX * 2.0 + mouth.x()) / 3.0, (rootY + mouth.y() * 2.0) / 3.0);
    QPainterPath tail(QPointF(rootX - kHalfRootPx, rootY));
    tail.quadTo(bend + QPointF(-3.0, 0.0), mouth);
    tail.quadTo(bend + QPointF(4.0, 0.0), QPointF(rootX + kHalfRootPx, rootY));
    tail.closeSubpath();
    return tail;
}

/// A curl of wind, drawn from its open end inwards.
void curl(QPainter &painter, const QPointF &centre, double radius, double startAngle, double turn)
{
    QPainterPath path;
    constexpr int kSteps = 18;
    constexpr double kTurns = 1.35;
    for (int step = 0; step <= kSteps; ++step) {
        const double share = static_cast<double>(step) / kSteps;
        const double angle = startAngle + turn * share * kTurns * 2.0 * M_PI;
        const double out = radius * (1.0 - 0.82 * share);
        const QPointF point = centre + QPointF(std::cos(angle), std::sin(angle)) * out;
        if (step == 0)
            path.moveTo(point);
        else
            path.lineTo(point);
    }
    painter.drawPath(path);
}

/// Little clouds with a curl in them, flying off and shrinking; \a share 0..1.
void paintPuffs(QPainter &painter, const QRectF &box, double share, double reach)
{
    if (share <= 0.0 || share >= 1.0)
        return;
    constexpr std::array<double, 5> kAngles{-2.75, -2.05, -1.35, -0.65, 0.05};
    const double eased = 1.0 - (1.0 - share) * (1.0 - share);
    for (std::size_t at = 0; at < kAngles.size(); ++at) {
        const double angle = kAngles.at(at);
        const QPointF centre = box.center()
            + QPointF(std::cos(angle) * (box.width() * 0.42 + reach * eased), std::sin(angle) * (box.height() * 0.4 + reach * 0.8 * eased));
        const double radius = (at % 2 == 0 ? 8.5 : 6.0) * std::sin(M_PI * std::min(1.0, 0.25 + 0.75 * share));
        if (radius < 1.0)
            continue;
        painter.setPen(QPen(kInk, 1.6));
        painter.setBrush(kCloud);
        painter.drawEllipse(centre, radius, radius);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(kInk, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        curl(painter, centre, radius * 0.6, angle, at % 2 == 0 ? 1.0 : -1.0);
    }
}

/// The cloud and its tail: ink round them, one step of shade below. Leaves the pen for the curls.
void paintCloud(QPainter &painter, const QRectF &cloud, const QVector<Lobe> &lobes, const QPainterPath &tail)
{
    // The outline is the same shapes a little larger underneath.
    painter.setPen(QPen(kInk, 2.0 * kOutlinePx, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(kInk);
    painter.drawPath(tail);
    painter.setPen(Qt::NoPen);
    for (const Lobe &lobe : lobes)
        painter.drawEllipse(lobe.centre, lobe.radius + kOutlinePx, lobe.radius + kOutlinePx);
    // One step of shade below, as the toon light leaves it.
    painter.setBrush(kShade);
    for (const Lobe &lobe : lobes)
        painter.drawEllipse(lobe.centre, lobe.radius, lobe.radius);
    painter.setBrush(kCloud);
    painter.drawPath(tail);
    for (const Lobe &lobe : lobes)
        painter.drawEllipse(lobe.centre + QPointF(-0.6, -2.2), lobe.radius - 1.6, lobe.radius - 1.6);
    painter.drawRoundedRect(cloud.adjusted(9, 9, -9, -9), 10, 10);

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(kShade.darker(108), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
}

/// Two lines of wind from \a from, up (\a way -1) or down (1), curling away to \a side; \a share of them is drawn.
void gust(QPainter &painter, const QPointF &from, double way, double side, double share)
{
    constexpr int kSteps = 28;
    for (const double line : {0.0, 1.0}) {
        const double length = 40.0 - 14.0 * line;
        const double radius = 7.0 - 2.0 * line;
        const QPointF start = from + QPointF(side * 11.0 * line, 0.0);
        QPainterPath path(start);
        const int last = static_cast<int>(std::lround(share * kSteps));
        for (int step = 1; step <= last; ++step) {
            const double at = static_cast<double>(step) / kSteps;
            constexpr double kStraightShare = 0.5;
            if (at <= kStraightShare) {
                path.lineTo(start + QPointF(side * 2.5 * std::sin(at / kStraightShare * M_PI), way * length * at / kStraightShare));
                continue;
            }
            const double curled = (at - kStraightShare) / (1.0 - kStraightShare);
            const double angle = curled * 1.3 * 2.0 * M_PI;
            const double out = radius * (1.0 - 0.6 * curled);
            path.lineTo(start + QPointF(side * (radius - std::cos(angle) * out), way * (length + std::sin(angle) * out)));
        }
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(kInk, 6.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
        painter.setPen(QPen(kCloud, 2.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPath(path);
    }
}

} // namespace

Words wrap(const QString &text, const QFont &font, double mostWidth)
{
    Words words;
    const QString plain = text.simplified();
    const QFontMetricsF metrics(font);
    QTextLayout layout(plain, font);
    QTextOption option;
    option.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(option);
    layout.beginLayout();
    for (QTextLine line = layout.createLine(); line.isValid(); line = layout.createLine()) {
        line.setLineWidth(mostWidth);
        const bool last = words.lines.size() == kMostLines - 1;
        words.lines.append(last ? metrics.elidedText(plain.mid(line.textStart()), Qt::ElideRight, mostWidth)
                                : plain.mid(line.textStart(), line.textLength()).trimmed());
        if (last)
            break;
    }
    layout.endLayout();
    if (!words.lines.isEmpty())
        words.lines.last().replace(QStringLiteral(" …"), QStringLiteral("…"));
    double width = 0.0;
    for (const QString &line : std::as_const(words.lines))
        width = std::max(width, metrics.horizontalAdvance(line));
    constexpr double kLeastWidthPx = 26.0;
    words.size = QSizeF(std::max(width, kLeastWidthPx) + 2.0 * kPadAcrossPx,
                        metrics.height() * static_cast<double>(words.lines.size()) + 2.0 * kPadDownPx);
    return words;
}

qint64 shownMs(const QString &text)
{
    constexpr qint64 kLeastMs = 3500;
    constexpr qint64 kMostMs = 6500;
    constexpr qint64 kMsPerLetter = 55;
    return std::min(kMostMs, kLeastMs + kMsPerLetter * text.size());
}

void paint(QPainter &painter, const QRectF &box, const QPointF &mouth, const Words &words, const QFont &font,
           double ageMs, double leavingMs)
{
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const double pop = std::clamp(ageMs / kPopMs, 0.0, 1.0);
    const bool leaving = leavingMs >= 0.0;
    const double gone = leaving ? std::clamp(leavingMs / kLeaveMs, 0.0, 1.0) : 0.0;
    paintPuffs(painter, box, leaving ? gone : std::clamp((ageMs - 0.35 * kPopMs) / (kPopMs * 1.2), 0.0, 1.0), leaving ? 26.0 : 30.0);

    // It swells for a moment before it bursts into the puffs.
    constexpr double kBurstShare = 0.55;
    const double shrink = gone < kBurstShare ? 1.0 + 0.5 * (gone / kBurstShare) * (0.35 - gone / kBurstShare) * 2.0 : 0.0;
    const double scale = bounce(pop) * std::max(0.0, shrink);
    if (scale > 0.02) {
        const double squash = 0.16 * std::sin(pop * 2.0 * M_PI) * (1.0 - pop);
        painter.translate(mouth);
        painter.scale(scale * (1.0 - squash), scale * (1.0 + squash));
        painter.translate(-mouth);

        const double seconds = ageMs / 1000.0;
        const QRectF cloud = box.translated(0.0, 1.5 * std::sin(seconds * 2.0));
        const QVector<Lobe> lobes = lobesOf(cloud, seconds);
        const QPainterPath tail = tailTo(cloud, mouth);
        paintCloud(painter, cloud, lobes, tail);
        curl(painter, QPointF(cloud.left() + 10.0, cloud.top() + 11.0), 6.5, 2.6, 1.0);
        curl(painter, QPointF(cloud.right() - 10.0, cloud.bottom() - 11.0), 6.5, -0.5, 1.0);

        constexpr double kWordsFrom = 0.45;
        if (pop > kWordsFrom) {
            painter.setFont(font);
            painter.setPen(kInk);
            const double lineHeight = QFontMetricsF(font).height();
            double y = cloud.center().y() - lineHeight * static_cast<double>(words.lines.size()) / 2.0;
            for (const QString &line : words.lines) {
                painter.drawText(QRectF(cloud.left(), y, cloud.width(), lineHeight), Qt::AlignCenter | Qt::TextDontClip, line);
                y += lineHeight;
            }
        }
    }
    painter.restore();
}

void paintGear(QPainter &painter, const QPointF &centre, const QPointF &hand, const QString &gear, int direction, const QFont &font,
               double scale, const GearShifts::Callout &when)
{
    constexpr double kGearPopMs = 170.0;
    constexpr double kBumpMs = 170.0;
    const double pop = std::clamp(when.ageMs / kGearPopMs, 0.0, 1.0);
    const bool leaving = when.leavingMs >= 0.0;
    const double gone = leaving ? std::clamp(when.leavingMs / static_cast<double>(GearShifts::kCalloutLeaveMs), 0.0, 1.0) : 0.0;
    const double bump = std::sin(M_PI * std::clamp(when.sinceShiftMs / kBumpMs, 0.0, 1.0));
    const double way = direction > 0 ? -1.0 : 1.0;   // on screen: up for a harder gear
    const double outwards = centre.x() < hand.x() ? -1.0 : 1.0;

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(centre);
    painter.scale(scale, scale);
    const QRectF box(-kGearBox.width() / 2.0, -kGearBox.height() / 2.0, kGearBox.width(), kGearBox.height());
    if (leaving)
        paintPuffs(painter, box, gone, 12.0);

    // A gust past the cloud the way the gear went, ending in a curl.
    constexpr double kGustMs = 260.0;
    constexpr double kGustGoneMs = 480.0;
    const double blown = std::clamp((when.sinceShiftMs + 40.0) / kGustMs, 0.0, 1.0);
    const double gustLeft = leaving ? 0.0 : std::clamp((kGustGoneMs - when.sinceShiftMs) / (kGustGoneMs - kGustMs), 0.0, 1.0);
    if (gustLeft > 0.0) {
        painter.setOpacity(gustLeft);
        gust(painter, QPointF(outwards * (box.right() + 9.0), way * -20.0), way, outwards, blown);
        painter.setOpacity(1.0);
    }

    constexpr double kBurstShare = 0.45;
    const double leaves = gone < kBurstShare ? 1.0 + 0.12 * gone / kBurstShare : 0.0;
    constexpr double kFirstSize = 0.65;   // there at once, in the first frame drawn
    const double size = leaves * (kFirstSize + (1.0 - kFirstSize) * bounce(pop)) * (pop < 1.0 ? 1.0 : 1.0 + 0.13 * bump);
    if (size > 0.02) {
        // A small tail towards the hand on the lever, which it pops out of.
        const QPointF towards = (hand - centre) / scale;
        const double reach = std::hypot(towards.x(), towards.y());
        constexpr double kLongestTailPx = 62.0;
        const QPointF tip = reach > kLongestTailPx ? towards * (kLongestTailPx / reach) : towards;
        painter.translate(tip);
        painter.scale(size, size);
        painter.translate(-tip);
        const QVector<Lobe> lobes = lobesOf(box, when.ageMs / 1000.0);
        QPainterPath tail(QPointF(-outwards * (box.width() / 2.0 - 14.0), -7.0));
        tail.quadTo(QPointF(tip.x() * 0.75, tip.y() * 0.35 - 3.0), tip);
        tail.quadTo(QPointF(tip.x() * 0.75, tip.y() * 0.35 + 5.0), QPointF(-outwards * (box.width() / 2.0 - 14.0), 8.0));
        tail.closeSubpath();
        paintCloud(painter, box, lobes, tail);
        curl(painter, QPointF(box.left() + 9.0, box.top() + 9.0), 4.6, 2.6, 1.0);
        curl(painter, QPointF(box.right() - 9.0, box.bottom() - 9.0), 4.6, -0.5, 1.0);

        const QPointF hop(0.0, way * 4.5 * bump);
        painter.translate(kArrowAtPx, 0.0);
        QPainterPath arrow;
        arrow.moveTo(0.0, way * 11.0);
        arrow.lineTo(10.5, way * 0.5);
        arrow.lineTo(4.4, way * 0.5);
        arrow.lineTo(4.4, way * -10.0);
        arrow.lineTo(-4.4, way * -10.0);
        arrow.lineTo(-4.4, way * 0.5);
        arrow.lineTo(-10.5, way * 0.5);
        arrow.closeSubpath();
        arrow.translate(hop);
        const QColor colour = direction > 0 ? kHarder : kEasier;
        painter.setPen(QPen(kInk, 5.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(kInk);
        painter.drawPath(arrow);
        painter.setPen(QPen(colour, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(colour);
        painter.drawPath(arrow);
        painter.translate(-kArrowAtPx, 0.0);
        if (!gear.isEmpty()) {
            QFont number = font;
            number.setBold(true);
            number.setPixelSize(27);
            painter.setFont(number);
            painter.setPen(kInk);
            painter.drawText(QRectF(kNumberAtPx - 30.0, box.top(), 60.0, box.height()), Qt::AlignCenter | Qt::TextDontClip, gear);
        }
    }
    painter.restore();
}

} // namespace SpeechBubble
