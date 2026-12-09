#ifndef CRANK_STALL_H
#define CRANK_STALL_H

#include <QtGlobal>

/// Whether the crank has stopped, from a sensor's cumulative crank
/// revolutions (Cycling Power or Speed and Cadence service). A trainer works
/// its cadence and power out from the flywheel, which keeps spinning, so both
/// wind down for seconds after the rider stops; the crank count stops at once.
class CrankStall
{
public:
    /// No new revolution for this long: stopped (slower than 24 rpm).
    static constexpr qint64 kStoppedAfterMs = 2500;

    void update(quint16 revolutions, qint64 nowMs)
    {
        if (!m_seen || revolutions != m_revolutions)
            m_changedMs = nowMs;
        m_seen = true;
        m_revolutions = revolutions;
        m_lastMs = nowMs;
    }
    /// Stopped, as last heard within the last few seconds; false while the
    /// sensor has sent no crank count.
    bool stopped(qint64 nowMs) const
    {
        constexpr qint64 kFreshMs = 5000;
        return m_seen && nowMs - m_lastMs < kFreshMs && nowMs - m_changedMs >= kStoppedAfterMs;
    }
    /// A packet from the same sensor without a crank count: no new revolution.
    void heardWithout(qint64 nowMs)
    {
        if (m_seen)
            m_lastMs = nowMs;
    }
    bool seen() const { return m_seen; }
    void reset() { *this = CrankStall(); }

private:
    bool m_seen = false;
    quint16 m_revolutions = 0;
    qint64 m_changedMs = 0;
    qint64 m_lastMs = 0;
};

#endif // CRANK_STALL_H
