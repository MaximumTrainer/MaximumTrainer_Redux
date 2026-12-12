#ifndef RIDERSETTINGS_H
#define RIDERSETTINGS_H

#include <QGroupBox>
#include <QPixmap>

/// Settings > Courses: the body your rider has on the road, a man's or a
/// woman's, picked from two pictures.
class RiderSettings : public QGroupBox
{
    Q_OBJECT

public:
    explicit RiderSettings(QWidget *parent = nullptr);

    /// The rider's head and shoulders, as the button shows it.
    static QPixmap portrait(bool woman, int sizePx, qreal devicePixelRatio);
};

#endif // RIDERSETTINGS_H
