#ifndef RIDERSETTINGS_H
#define RIDERSETTINGS_H

#include <QButtonGroup>
#include <QGroupBox>
#include <QPixmap>

#include "ridershape.h"
#include "setting_keys.h"

/// Settings > Courses: the body your rider has on the road, a man's or a
/// woman's, picked from two pictures. Your Intervals.icu profile decides when
/// it says; your height and weight do the rest.
class RiderSettings : public QGroupBox
{
    Q_OBJECT

public:
    explicit RiderSettings(QWidget *parent = nullptr);

    static bool isWoman();
    static RiderShape yourShape();

    /// The rider's head and shoulders, as the button shows it.
    static QPixmap portrait(const RiderShape &look, int sizePx, qreal devicePixelRatio);

private:
    void drawPortraits();
    QWidget *picks(const QString &name, const SettingKey<int> &key, const QStringList &labels, const QVector<QColor> &colours, int current);

    QButtonGroup *m_bodies = nullptr;
};

#endif // RIDERSETTINGS_H
