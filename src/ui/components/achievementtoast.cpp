#include "achievementtoast.h"

#include <QEasingCurve>
#include <QFontMetricsF>
#include <QLinearGradient>
#include <QPainter>
#include <QPainterPath>

#include <algorithm>
#include <array>
#include <cmath>

namespace {
constexpr int kTopMargin = 48;   // below the workout top bar
constexpr int kMedalMs = 320;
constexpr int kOpenMs = 420;
constexpr int kGlintMs = 700;
constexpr int kCloseMs = 350;
constexpr double kMedalPx = 76.0;
constexpr double kRibbonPx = 72.0;
constexpr double kConfettiRoomPx = 46.0;   // round the ribbon, for the burst
constexpr double kMaxTextPx = 560.0;
const QColor kGold(0xf2, 0xb8, 0x30);

QFont sized(const QFont &base, double points, bool bold)
{
    QFont font = base;
    font.setPointSizeF(points);
    font.setBold(bold);
    return font;
}

double ease(QEasingCurve::Type type, double share)
{
    return QEasingCurve(type).valueForProgress(std::clamp(share, 0.0, 1.0));
}
} // namespace

AchievementToast::AchievementToast(QWidget *parent) : QWidget(parent)
{
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setObjectName(QStringLiteral("achievementToast"));
    const qreal ratio = devicePixelRatioF();
    m_trophy = QPixmap(QStringLiteral(":/image/icon/trophy"))
                   .scaled(QSize(48, 48) * ratio, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m_trophy.setDevicePixelRatio(ratio);
    connect(&m_clock, &QVariantAnimation::valueChanged, this, [this]() { update(); });
    connect(&m_clock, &QAbstractAnimation::finished, this, [this]() {
        hide();
        playNext();
    });
    hide();
}

void AchievementToast::enqueue(const Achievement &achievement)
{
    m_queue.enqueue(achievement);
    if (m_clock.state() != QAbstractAnimation::Running)
        playNext();
}

void AchievementToast::fitToText()
{
    const double name = QFontMetricsF(sized(font(), 16, true)).horizontalAdvance(m_name);
    const double description = QFontMetricsF(sized(font(), 11, false)).horizontalAdvance(m_description);
    const double available = (parentWidget() ? parentWidget()->width() : 900) - 2 * kConfettiRoomPx - kMedalPx - 60.0;
    const double text = std::clamp(std::max(name, description), 220.0, std::max(220.0, std::min(kMaxTextPx, available)));
    const double ribbon = kMedalPx + 16.0 + text + 28.0;
    resize(qCeil(ribbon + 2 * kConfettiRoomPx), qCeil(kMedalPx + 2 * kConfettiRoomPx));
    m_ribbon = QRectF(kConfettiRoomPx, kConfettiRoomPx + (kMedalPx - kRibbonPx) / 2.0, ribbon, kRibbonPx);
}

void AchievementToast::playNext()
{
    if (m_queue.isEmpty())
        return;
    const Achievement achievement = m_queue.dequeue();
    m_name = achievement.getName();
    m_description = achievement.getDescription();
    fitToText();
    const int parentWidth = parentWidget() ? parentWidget()->width() : width();
    const QPoint topMiddle = m_topMiddle ? m_topMiddle() : QPoint(parentWidth / 2, kTopMargin);
    move(topMiddle.x() - width() / 2, topMiddle.y() - qRound(kConfettiRoomPx));
    show();
    raise();
    emit shown(achievement);
    const int total = kMedalMs + kOpenMs + (m_queue.isEmpty() ? kHoldMs : kShortHoldMs) + kCloseMs;
    m_clock.setStartValue(0.0);
    m_clock.setEndValue(static_cast<double>(total));
    m_clock.setDuration(total);
    m_clock.start();
}

void AchievementToast::paintConfetti(QPainter &painter, const QPointF &from, double sinceMs) const
{
    constexpr double kBurstMs = 1300.0;
    if (sinceMs <= 0.0 || sinceMs >= kBurstMs)
        return;
    static const std::array<QColor, 5> kColours{kGold, QColor(0xe5, 0x5a, 0x4e), QColor(0x4e, 0xb3, 0xe5), QColor(0x6f, 0xcf, 0x7a),
                                                QColor(0xff, 0xff, 0xff)};
    constexpr int kPieces = 36;
    const double seconds = sinceMs / 1000.0;
    painter.setPen(Qt::NoPen);
    for (int piece = 0; piece < kPieces; ++piece) {
        // Spread evenly by the golden angle, each at its own speed.
        const double angle = piece * 2.39996;
        const double speed = 90.0 + 37.0 * (piece % 7);
        const QPointF at = from + QPointF(std::cos(angle) * speed * 1.7 * seconds, std::sin(angle) * speed * seconds + 90.0 * seconds * seconds);
        QColor colour = kColours.at(static_cast<std::size_t>(piece) % kColours.size());
        colour.setAlphaF(static_cast<float>(1.0 - ease(QEasingCurve::InQuad, sinceMs / kBurstMs)));
        painter.save();
        painter.translate(at);
        painter.rotate(piece * 47.0 + seconds * 420.0);
        painter.setBrush(colour);
        painter.drawRect(QRectF(-3.5, -2.0, 7.0, 4.0));
        painter.restore();
    }
}

void AchievementToast::paintEvent(QPaintEvent *)
{
    const double now = m_clock.currentValue().toDouble();
    const double left = m_clock.endValue().toDouble() - now;
    // Closing runs the opening backwards, without the confetti.
    const bool closing = left < kCloseMs;
    const double open = closing ? ease(QEasingCurve::InCubic, left / kCloseMs)
                                : ease(QEasingCurve::OutCubic, (now - kMedalMs) / kOpenMs);
    const double medal = closing ? ease(QEasingCurve::InQuad, 3.0 * left / kCloseMs) : ease(QEasingCurve::OutBack, now / kMedalMs);

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    // The medal starts in the middle and slides left as the ribbon opens.
    const double ribbonWidth = kMedalPx + (m_ribbon.width() - kMedalPx) * open;
    const QRectF ribbon(m_ribbon.center().x() - ribbonWidth / 2.0, m_ribbon.top(), ribbonWidth, m_ribbon.height());
    const QPointF medalAt(ribbon.left() + kMedalPx / 2.0, ribbon.center().y());

    if (!closing) {
        // Behind the ribbon, and never up over the metrics.
        painter.save();
        painter.setClipRect(rect().adjusted(0, qFloor(m_ribbon.top()) - 6, 0, 0));
        paintConfetti(painter, m_ribbon.center(), now - kMedalMs * 0.7);
        painter.restore();
    }
    if (open > 0.0) {
        QPainterPath shape;
        shape.addRoundedRect(ribbon, kRibbonPx / 2.0, kRibbonPx / 2.0);
        painter.setPen(QPen(kGold, 2.0));
        painter.setBrush(QColor(0x12, 0x16, 0x1e, 240));
        painter.drawPath(shape);
        painter.save();
        painter.setClipPath(shape);
        const double textLeft = ribbon.left() + kMedalPx + 14.0;
        const double textWidth = m_ribbon.width() - kMedalPx - 14.0 - 24.0;
        auto line = [&](double top, double height, const QFont &font, const QColor &colour, const QString &text) {
            painter.setFont(font);
            painter.setPen(colour);
            painter.drawText(QRectF(textLeft, ribbon.top() + top, textWidth, height), Qt::AlignLeft | Qt::AlignVCenter,
                             QFontMetricsF(font).elidedText(text, Qt::ElideRight, textWidth));
        };
        QFont caption = sized(font(), 8.5, true);
        caption.setLetterSpacing(QFont::PercentageSpacing, 112);
        line(7.0, 14.0, caption, kGold, tr("ACHIEVEMENT UNLOCKED"));
        line(20.0, 27.0, sized(font(), 16, true), Qt::white, m_name);
        line(46.0, 19.0, sized(font(), 11, false), QColor(0xd0, 0xd5, 0xde), m_description);
        const double glint = (now - kMedalMs - kOpenMs) / kGlintMs;
        if (glint > 0.0 && glint < 1.0) {
            const double x = ribbon.left() + glint * (ribbon.width() + 120.0) - 60.0;
            QLinearGradient light(x - 50.0, ribbon.top(), x + 50.0, ribbon.top() + 30.0);
            light.setColorAt(0.0, QColor(255, 255, 255, 0));
            light.setColorAt(0.5, QColor(255, 244, 210, 80));
            light.setColorAt(1.0, QColor(255, 255, 255, 0));
            painter.fillRect(ribbon, light);
        }
        painter.restore();
    }
    painter.save();
    painter.translate(medalAt);
    painter.scale(medal, medal);
    QLinearGradient gold(0.0, -kMedalPx / 2.0, 0.0, kMedalPx / 2.0);
    gold.setColorAt(0.0, QColor(0xff, 0xdd, 0x7a));
    gold.setColorAt(1.0, QColor(0xd9, 0x92, 0x12));
    painter.setPen(QPen(QColor(0xff, 0xee, 0xbc), 2.5));
    painter.setBrush(gold);
    painter.drawEllipse(QPointF(), kMedalPx / 2.0 - 2.0, kMedalPx / 2.0 - 2.0);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x12, 0x16, 0x1e));
    painter.drawEllipse(QPointF(), kMedalPx / 2.0 - 8.0, kMedalPx / 2.0 - 8.0);
    const QSizeF trophy = m_trophy.deviceIndependentSize();
    painter.drawPixmap(QPointF(-trophy.width() / 2.0, -trophy.height() / 2.0), m_trophy);
    painter.restore();
}
