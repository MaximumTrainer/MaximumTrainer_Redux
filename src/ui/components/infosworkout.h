#ifndef INFOSWORKOUT_H
#define INFOSWORKOUT_H

#include <QWidget>
#include <QLocale>

class QLabel;

namespace Ui {
class infosWorkout;
}


class infosWorkout : public QWidget
{
    Q_OBJECT


public:
    explicit infosWorkout(QWidget *parent = nullptr);
    ~infosWorkout() override;

    void setStopped(bool b);
    void setDistanceInMile(bool b);
    /// Rowing (Beta): the speed reads as time per 500 m.
    void setRowingMode(bool rowing);



public slots:
    void NP_Changed(double a);
    void IF_Changed(double a);
    void TSS_Changed(double a);
    void calories_Changed(double a);

    void distanceChanged(double meters);
    /// Virtual speed in km/h; negative = no data.
    void speedChanged(double kmh);
    /// Concept2 PM5 (Rowing mode): drag factor and the last stroke's timing,
    /// on one extra line that stays hidden until the rower sends them.
    void rowerDragFactorChanged(int dragFactor);
    void rowerStrokeTimingChanged(double driveSec, double recoverySec);


private:
    void updateRowerDetails();

    Ui::infosWorkout *ui;
    QLabel *m_rowerDetails = nullptr;
    int m_dragFactor = 0;
    double m_driveSec = 0;
    double m_recoverySec = 0;

    bool inMile;
    bool m_rowing = false;

    bool isStopped;
    QLocale locale;
};

#endif // INFOSWORKOUT_H
