#ifndef DEVICE_COUNTER_H
#define DEVICE_COUNTER_H

#include <QtGlobal>

/*
 * Turns a device's running total (a rower's distance or stroke count, which
 * the monitor keeps across workouts) into a total for this workout: only
 * what the device adds while the workout records counts. A reading below the
 * last one (the monitor was reset, or the counter wrapped) starts a new base.
 */
class DeviceCounter
{
public:
    /// Feed the device's raw total; `counting` is whether the workout records now.
    void update(qint64 rawTotal, bool counting)
    {
        if (m_hasLast && rawTotal >= m_lastRaw && counting)
            m_total += rawTotal - m_lastRaw;
        if (counting)
            m_seenWhileCounting = true;
        m_lastRaw = rawTotal;
        m_hasLast = true;
    }

    qint64 total() const { return m_total; }
    /// True once the device reported while the workout recorded, so its total
    /// can stand in for a derived one.
    bool active() const { return m_seenWhileCounting; }

private:
    qint64 m_lastRaw = 0;
    qint64 m_total = 0;
    bool m_hasLast = false;
    bool m_seenWhileCounting = false;
};

#endif // DEVICE_COUNTER_H
