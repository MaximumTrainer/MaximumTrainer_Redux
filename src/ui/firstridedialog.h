#ifndef FIRSTRIDEDIALOG_H
#define FIRSTRIDEDIALOG_H

#include <QDialog>

///
/// First launch, before a sensor was ever paired: pair a trainer, try a ride
/// without one, or look around.
///
class FirstRideDialog : public QDialog
{
    Q_OBJECT

public:
    explicit FirstRideDialog(QWidget *parent = nullptr);

    /// Asked once, of a rider with no sensors and no rides on this computer.
    static bool wanted(bool sensorsPaired, bool ridesSaved);

signals:
    void pairRequested();
    void tryRequested();
};

///
/// A ride started with nothing paired: pair a trainer (or rower), let the app
/// pedal this once, or start all the same. exec() gives an Answer; closing the
/// window starts nothing.
///
class NoSensorsDialog : public QDialog
{
    Q_OBJECT

public:
    enum Answer { Cancelled = QDialog::Rejected, Pair, TryWithout, StartAnyway };
    explicit NoSensorsDialog(bool rowing, QWidget *parent = nullptr);
};

/// Leaving a trial ride (the app pedalled it): the way on to riding it yourself.
class TrialOverDialog : public QDialog
{
    Q_OBJECT

public:
    enum Answer { KeepWatching = QDialog::Rejected, Pair = QDialog::Accepted, Leave };

    explicit TrialOverDialog(bool rowing, QWidget *parent = nullptr);
};

#endif // FIRSTRIDEDIALOG_H
