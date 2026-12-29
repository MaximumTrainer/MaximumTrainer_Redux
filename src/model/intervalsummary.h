#ifndef INTERVALSUMMARY_H
#define INTERVALSUMMARY_H

#include <QColor>
#include <QString>

/// What an interval that just ended came to, as the graph and the course show it.
struct IntervalSummary
{
    static constexpr int kShownSeconds = 6;

    QString title;    ///< "SUMMARY · INTERVAL 2 / 5 · 3:00"
    QString power;    ///< "245 W · 98 % FTP"
    QString others;   ///< "150 bpm · 90 rpm"; empty without those sensors
    QColor colour;    ///< how close the power was to its target
};

#endif // INTERVALSUMMARY_H
