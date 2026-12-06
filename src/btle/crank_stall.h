#ifndef CRANK_STALL_H
#define CRANK_STALL_H

#include <QtGlobal>

/// Whether the crank has stopped, from a sensor's cumulative crank
/// revolutions. A trainer works its cadence and power out from the flywheel,
/// which keeps spinning, so both wind down for seconds after the rider stops;
/// the crank count stops at once.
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
    bool seen() const { return m_seen; }
    void reset() { *this = CrankStall(); }

private:
    bool m_seen = false;
    quint16 m_revolutions = 0;
    qint64 m_changedMs = 0;
    qint64 m_lastMs = 0;
};

/// Whether the crank has stopped, for a trainer that sends no crank count:
/// some hold their last cadence for 10-20 s after the rider stops (and their
/// power winds down with the flywheel). Pedalling never repeats the very same
/// reading for long while the power falls away, so that is a stop.
class FrozenCadence
{
public:
    /// The same reading this long, with the power fallen this far: stopped.
    static constexpr qint64 kFrozenAfterMs = 1500;
    static constexpr double kPowerFallen = 0.6;

    /// \a raw: the cadence exactly as the trainer sent it.
    void cadence(int raw, qint64 nowMs)
    {
        if (raw != m_raw || !m_seen) {
            m_raw = raw;
            m_sinceMs = nowMs;
            m_powerWhenSet = m_power;
        }
        m_seen = true;
    }
    void power(int watts) { m_power = watts; }
    bool stopped(qint64 nowMs) const
    {
        if (!m_seen || m_raw <= 0 || nowMs - m_sinceMs < kFrozenAfterMs)
            return false;
        return m_power <= 0 || (m_powerWhenSet > 0 && m_power <= kPowerFallen * m_powerWhenSet);
    }
    void reset() { *this = FrozenCadence(); }

private:
    bool m_seen = false;
    int m_raw = 0;
    qint64 m_sinceMs = 0;
    int m_power = 0;
    int m_powerWhenSet = 0;
};

#endif // CRANK_STALL_H
