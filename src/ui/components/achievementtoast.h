#ifndef ACHIEVEMENTTOAST_H
#define ACHIEVEMENTTOAST_H

#include <QPixmap>
#include <QQueue>
#include <QVariantAnimation>
#include <QWidget>

#include <functional>

#include "achievement.h"

/// In-workout "Achievement unlocked" banner: a trophy medal pops in, its
/// ribbon opens to both sides with a burst of confetti and a glint, holds,
/// then closes again. Several unlocks play one after another, quicker while
/// more wait. Never takes mouse input.
class AchievementToast : public QWidget
{
    Q_OBJECT
public:
    explicit AchievementToast(QWidget *parent);

    void enqueue(const Achievement &achievement);
    /// Where the banner's top middle goes, in the parent (asked at each
    /// unlock); without one, under the workout's top bar.
    void setAnchor(std::function<QPoint()> topMiddle) { m_topMiddle = std::move(topMiddle); }

    static constexpr int kHoldMs = 4000;
    static constexpr int kShortHoldMs = 2000;   // while more unlocks wait

signals:
    /// A banner started showing (the dialog plays the achievement sound).
    void shown(const Achievement &achievement);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void playNext();
    void fitToText();
    void paintConfetti(QPainter &painter, const QPointF &from, double sinceMs) const;

    QQueue<Achievement> m_queue;
    std::function<QPoint()> m_topMiddle;
    QString m_name;
    QString m_description;
    QPixmap m_trophy;
    QVariantAnimation m_clock;   // milliseconds into the banner
    QRectF m_ribbon;             // fully open
};

#endif // ACHIEVEMENTTOAST_H
