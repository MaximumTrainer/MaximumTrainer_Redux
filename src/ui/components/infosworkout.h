#ifndef INFOSWORKOUT_H
#define INFOSWORKOUT_H

#include <QWidget>
#include <QLocale>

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


private:
    Ui::infosWorkout *ui;

    bool inMile;
    bool m_rowing = false;

    bool isStopped;
    QLocale locale;
};

#endif // INFOSWORKOUT_H
