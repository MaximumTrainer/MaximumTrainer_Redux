#ifndef GEARSHIFTS_H
#define GEARSHIFTS_H

#include "racepose.h"

#include <QtGlobal>

#include <algorithm>
#include <array>
#include <optional>

/// Your last gear shifts, for what moves with them: the hand on the lever and
/// the number beside it. The right hand shifts up, the left hand down.
class GearShifts
{
public:
    enum Hand : std::size_t { Left, Right };
    static constexpr qint64 kCalloutMs = 620;       // then it leaves
    static constexpr qint64 kCalloutLeaveMs = 200;

    static constexpr Hand handFor(int direction) { return direction > 0 ? Right : Left; }

    void shift(int direction, qint64 nowMs)
    {
        const Hand hand = handFor(direction);
        One &pressing = m_hands.at(hand);
        One &other = m_hands.at(hand == Right ? Left : Right);
        pressing.fromPush = pushOf(pressing, nowMs);
        if (!pressing.shiftedAtMs || nowMs >= pressing.leavesAtMs)
            pressing.shownAtMs = nowMs;
        pressing.shiftedAtMs = nowMs;
        pressing.leavesAtMs = nowMs + kCalloutMs;
        other.leavesAtMs = std::min(other.leavesAtMs, nowMs);
        m_last = hand;
    }

    Hand lastHand() const { return m_last; }
    /// Since the last shift that way; nothing before the first.
    std::optional<qint64> sinceMs(int direction, qint64 nowMs) const
    {
        const One &one = m_hands.at(handFor(direction));
        return one.shiftedAtMs ? std::optional<qint64>(nowMs - *one.shiftedAtMs) : std::nullopt;
    }
    /// How far each hand has its lever pushed in, 0..1.
    std::array<double, 2> pushesAt(qint64 nowMs) const { return {pushOf(m_hands[Left], nowMs), pushOf(m_hands[Right], nowMs)}; }

    struct Callout {
        double ageMs = 0.0;         // since it popped up
        double sinceShiftMs = 0.0;  // since the last shift it shows
        double leavingMs = -1.0;    // since it started to leave; negative: it stays
    };
    std::optional<Callout> calloutAt(Hand hand, qint64 nowMs) const
    {
        const One &one = m_hands.at(hand);
        if (!one.shiftedAtMs || nowMs < one.shownAtMs || nowMs >= one.leavesAtMs + kCalloutLeaveMs)
            return std::nullopt;
        return Callout{static_cast<double>(nowMs - one.shownAtMs), static_cast<double>(nowMs - *one.shiftedAtMs),
                       nowMs >= one.leavesAtMs ? static_cast<double>(nowMs - one.leavesAtMs) : -1.0};
    }

private:
    struct One {
        std::optional<qint64> shiftedAtMs;
        double fromPush = 0.0;
        qint64 shownAtMs = 0;
        qint64 leavesAtMs = 0;
    };
    static double pushOf(const One &one, qint64 nowMs)
    {
        return one.shiftedAtMs ? RacePose::shiftPushAt(static_cast<double>(nowMs - *one.shiftedAtMs) / 1000.0, one.fromPush) : 0.0;
    }
    std::array<One, 2> m_hands;
    Hand m_last = Right;
};

#endif // GEARSHIFTS_H
