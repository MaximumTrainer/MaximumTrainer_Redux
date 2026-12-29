#ifndef SIMULATOR_HUB_H
#define SIMULATOR_HUB_H

#include <QObject>
#include <QTimer>

/*
 * SimulatorHub
 *
 * Emits the same sensor-data signals as BtleHub at regular intervals using
 * generated values, allowing the full workout data pipeline to be exercised
 * without any physical Bluetooth hardware.
 *
 * Values drift gradually within realistic ranges:
 *   HR      : ~140 bpm  (±15)
 *   Cadence : ~90 rpm   (±10)
 *   Speed   : ~28 km/h  (±5)
 *   Power   : ~200 W    (±30)
 *   SmO2    : ~65 %     (±15)
 *   tHb     : ~13 g/dL  (±2)
 */
class SimulatorHub : public QObject
{
    Q_OBJECT

public:
    explicit SimulatorHub(QObject *parent = nullptr);
    ~SimulatorHub() override = default;

    void start();
    void setRowingMode(bool rowing);
    void setSecondaryPowerEnabled(bool enabled) { m_secondaryPower = enabled; }
    /// Samples per real second follow a sped-up demo clock (Clock::setTimeScale).
    void setTimeScale(double scale) { m_timer->setInterval(qMax(1, qRound(1000.0 / (scale > 0 ? scale : 1.0)))); }
    void stop();

signals:
    // Same signatures as BtleHub / Hub so MainWindow can wire them identically
    void signal_hr(int userID, int hr);
    void signal_cadence(int userID, int cadence);
    void signal_speed(int userID, double speed);   // km/h
    void signal_power(int userID, int power);      // watts
    /// A 2nd power meter reading a few watts off the main one (dual recording).
    void signal_secondaryPower(int userID, int power);
    void signal_balance(int userID, int rightPedalPercentage); // L/R pedal balance, right pedal %
    void signal_oxygen(int userID, double smo2Percent, double thbGdL);
    /// Rowing only: the monitor's running totals, as BtleHub reports them.
    void signal_rowerDistance(int userID, int totalMeters);
    void signal_rowerStrokeCount(int userID, int totalStrokes);
    /// Rowing only: what a Concept2 PM5 adds (drag factor, stroke timing).
    void signal_rowerDragFactor(int userID, int dragFactor);
    void signal_rowerStrokeTiming(int userID, double driveSec, double recoverySec);

public slots:
    // No-op stubs matching BtleHub/Hub slot signatures
    void setLoad(int deviceId, double watts);
    void setSlope(int deviceId, double grade);
    void stopDecodingMsg();

private slots:
    void tick();

private:
    QTimer *m_timer = nullptr;

    // Current simulated values
    double m_hr      = 140.0;
    bool   m_rowing  = false;
    double m_cadence =  90.0;
    double m_speed   =  28.0;
    double m_power   = 200.0;
    double m_powerTarget = -1.0;   ///< last ERG load; < 0 = none, drift in the default band
    int    m_ticks = 0;
    double m_smo2    =  65.0;   // SmO2 % – typical mid-exercise value
    double m_thb     =  13.0;   // tHb g/dL – typical value
    double m_rowerMeters  = 0.0;   ///< the simulated monitor's totals
    double m_rowerStrokes = 0.0;
    double m_balance =  48.0;   // right pedal % (left slightly stronger, typical)
    bool   m_secondaryPower = false;
    double m_secondaryOffset = 3.0;   // 2nd meter minus main, drifts between -6 and +8 W

    // Drift direction per channel (+1 / -1)
    int m_hrDir      = 1;
    int m_cadenceDir = 1;
    int m_speedDir   = 1;
    int m_powerDir   = 1;
    int m_smo2Dir    = 1;
    int m_thbDir     = 1;
    int m_balanceDir = 1;
    int m_secondaryOffsetDir = 1;

    const int m_userID = 1;   ///< the solo rider's id, emitted in every signal
};

#endif // SIMULATOR_HUB_H
