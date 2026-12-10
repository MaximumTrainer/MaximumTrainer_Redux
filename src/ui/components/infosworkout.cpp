#include "infosworkout.h"
#include "ui_infosworkout.h"

#include "myconstants.h"

infosWorkout::infosWorkout(QWidget *parent) :
    QWidget(parent),
    ui(new Ui::infosWorkout)
{
    ui->setupUi(this);

    // Same typography scale as InfoWidget: values readable at a glance,
    // captions small and muted.
    setStyleSheet(QStringLiteral(R"(
        QLabel#label_np, QLabel#label_if, QLabel#label_tss,
        QLabel#label_kcal, QLabel#label_distance, QLabel#label_speed { font: 600 13pt 'Inter'; }
        QLabel#label_4, QLabel#label_44, QLabel#label_2,
        QLabel#label_distanceText, QLabel#label_speedText { font: 600 8pt 'Inter'; color: #8d8d8d; }
    )"));

    inMile = false; //km by default
    isStopped = true;

}

infosWorkout::~infosWorkout()
{
    delete ui;
}


//else if(this->type == InfoWidget::CALORIES) {
//    ui->label_currentValue->setText(QString::number((int)v)); //do not show decimals
//}


void infosWorkout::setStopped(bool b) {

    isStopped = b;
}


void infosWorkout::setDistanceInMile(bool b) {

    inMile = b;
    if (!m_rowing) {
        ui->label_distanceText->setToolTip(b ? tr("Miles") : tr("Km"));
        ui->label_speedText->setToolTip(b ? tr("mph") : tr("km/h"));
    }
}

void infosWorkout::setRowingMode(bool rowing) {

    m_rowing = rowing;
    ui->label_speedText->setText(rowing ? tr("Pace") : tr("Speed"));
    ui->label_speedText->setToolTip(rowing ? tr("Time per 500 m") : inMile ? tr("mph") : tr("km/h"));
    ui->label_distanceText->setToolTip(rowing ? tr("Meters") : inMile ? tr("Miles") : tr("Km"));
}

void infosWorkout::speedChanged(double kmh) {

    if (kmh < 0 || (m_rowing && kmh <= 0.5)) {
        ui->label_speed->setText(QStringLiteral("-"));
        return;
    }
    if (m_rowing) {
        const int paceSec = qRound(1800.0 / kmh);
        ui->label_speed->setText(QStringLiteral("%1:%2").arg(paceSec / 60).arg(paceSec % 60, 2, 10, QLatin1Char('0')));
        return;
    }
    const double value = inMile ? kmh * constants::GLOBAL_CONST_CONVERT_KMH_TO_MILES : kmh;
    ui->label_speed->setText(locale.toString(value, 'f', 1));
}



void infosWorkout::NP_Changed(double val) {


    ui->label_np->setText(QString::number((int)val)); //do not show decimals

}


void infosWorkout::IF_Changed(double val) {

    ui->label_if->setText(locale.toString(val, 'f', 2));

}

void infosWorkout::distanceChanged(double meters) {

    if (m_rowing) {
        // Rowers count meters, as the monitor shows them.
        ui->label_distance->setText(tr("%1 m").arg(locale.toString(qRound64(meters))));
        return;
    }
    if (inMile) {
        ui->label_distance->setText(locale.toString(meters*0.000621371, 'f', 3));
    }
    else {
         ui->label_distance->setText(locale.toString(meters/1000, 'f', 3));
    }

}


void infosWorkout::TSS_Changed(double val) {


    ui->label_tss->setText(QString::number((int)val)); //do not show decimals
}


void infosWorkout::calories_Changed(double val) {

    ui->label_kcal->setText(QString::number((int)val)); //do not show decimals
}
