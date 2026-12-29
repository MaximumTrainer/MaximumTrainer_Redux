#include "simulator_hub.h"
#include <QtGlobal>    // qrand / QRandomGenerator
#include <QRandomGenerator>
#include <QStringList>

SimulatorHub::SimulatorHub(QObject *parent)
    : QObject(parent)
    , m_timer(new QTimer(this))
{
    m_timer->setInterval(1000);
    connect(m_timer, &QTimer::timeout, this, &SimulatorHub::tick);
}

// Rowing (Beta): simulate a rower instead of a bike — the cadence channel
// becomes stroke rate (~28 spm) and the speed channel the pace-equivalent
// km/h (~14.4 km/h ≈ 2:05 /500 m).
void SimulatorHub::setRowingMode(bool rowing)
{
    m_rowing = rowing;
    if (rowing) {
        m_cadence = 28.0;
        m_speed   = 14.4;
    }
}

void SimulatorHub::start()
{
    m_timer->start();
}

void SimulatorHub::stop()
{
    m_timer->stop();
}

// ──────────────────────────────────────────────────────────────────────────────
// Tick – advance each channel by a small random delta, keep within bounds
// ──────────────────────────────────────────────────────────────────────────────
static double clamp(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void SimulatorHub::tick()
{
    auto &rng = *QRandomGenerator::global();

    // Helper: random delta 0..maxDelta, applied in current direction
    auto drift = [&](double &val, int &dir, double base,
                     double lo, double hi, double maxDelta) {
        Q_UNUSED(base);
        double delta = rng.bounded(maxDelta);
        val += dir * delta;
        val = clamp(val, lo, hi);
        // Flip direction when close to limits or randomly ~10% of the time
        if (val <= lo + 1.0 || val >= hi - 1.0 || rng.bounded(10) == 0)
            dir = -dir;
    };

    drift(m_hr,      m_hrDir,      140.0, 125.0, 165.0, 3.0);
    if (m_rowing) {
        drift(m_cadence, m_cadenceDir, 28.0, 22.0, 34.0, 1.0);   // stroke rate (spm)
        drift(m_speed,   m_speedDir,   14.4, 12.0, 17.0, 0.4);   // ≈ 1:46–2:30 /500 m
    } else {
        drift(m_cadence, m_cadenceDir,  90.0,  80.0, 100.0, 2.0);
        drift(m_speed,   m_speedDir,    28.0,  23.0,  33.0, 1.0);
    }
    if (m_powerTarget > 0)
        drift(m_power, m_powerDir, m_powerTarget, m_powerTarget - 8.0, m_powerTarget + 8.0, 3.0);
    else
        drift(m_power, m_powerDir, 200.0, 170.0, 260.0, 5.0);
    // MT_SIM_WATTS=250 or 250,40,205: a rider holding those watts whatever the trainer asks, as on
    // a free ride (250 W, then 205 W from the 40th second).
    static const QStringList kFixed = qEnvironmentVariable("MT_SIM_WATTS").split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (!kFixed.isEmpty()) {
        ++m_ticks;
        m_power = kFixed.size() == 3 && m_ticks > kFixed.at(1).toInt() ? kFixed.at(2).toDouble() : kFixed.at(0).toDouble();
    }
    drift(m_smo2,    m_smo2Dir,     65.0,  50.0,  80.0, 1.0);
    drift(m_thb,     m_thbDir,      13.0,  11.0,  15.0, 0.2);
    drift(m_balance, m_balanceDir,  48.0,  44.0,  54.0, 1.0);
    if (m_secondaryPower)
        drift(m_secondaryOffset, m_secondaryOffsetDir, 3.0, -6.0, 8.0, 1.0);

    emit signal_hr(m_userID,      static_cast<int>(m_hr));
    emit signal_cadence(m_userID, static_cast<int>(m_cadence));
    emit signal_speed(m_userID,   m_speed);
    emit signal_power(m_userID,   static_cast<int>(m_power));
    if (m_secondaryPower)
        emit signal_secondaryPower(m_userID, static_cast<int>(m_power + m_secondaryOffset));
    emit signal_balance(m_userID, static_cast<int>(m_balance));
    emit signal_oxygen(m_userID,  m_smo2, m_thb);
    if (m_rowing) {
        // One tick is one second of workout time.
        m_rowerMeters  += m_speed / 3.6;
        m_rowerStrokes += m_cadence / 60.0;
        emit signal_rowerDistance(m_userID, static_cast<int>(m_rowerMeters));
        emit signal_rowerStrokeCount(m_userID, static_cast<int>(m_rowerStrokes));
        emit signal_rowerDragFactor(m_userID, 120);
        // A stroke lasts 60/spm s; the drive takes about a third of it.
        const double strokeSec = 60.0 / m_cadence;
        emit signal_rowerStrokeTiming(m_userID, strokeSec / 3.0, strokeSec * 2.0 / 3.0);
    }
}

// ──────────────────────────────────────────────────────────────────────────────
// Slots – accept trainer commands; adjust power target to make simulation react
// ──────────────────────────────────────────────────────────────────────────────
void SimulatorHub::setLoad(int /*deviceId*/, double watts)
{
    // Hold power around the requested load, like a trainer in ERG
    m_powerTarget = clamp(watts, 100.0, 400.0);
    m_power = m_powerTarget;
}

void SimulatorHub::setSlope(int /*deviceId*/, double grade)
{
    // Simulate power increase with positive grade
    double targetPower = 200.0 + grade * 15.0;
    m_powerTarget = -1.0;
    m_power = clamp(targetPower, 100.0, 400.0);
}

void SimulatorHub::stopDecodingMsg()
{
    stop();
}
