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

#endif // FIRSTRIDEDIALOG_H
