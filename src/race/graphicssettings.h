#pragma once

#include "graphicsquality.h"

#include <QGroupBox>

class QButtonGroup;
class QLabel;
class QPushButton;

/// Settings > Courses: the course view's graphics level, and Auto detect,
/// which measures each level here and picks the best one that runs smoothly.
class GraphicsSettings : public QGroupBox
{
    Q_OBJECT

public:
    explicit GraphicsSettings(QWidget *parent = nullptr);

    /// What Auto detect found, as shown under the levels (also for tests).
    static QString describe(const QVector<QPair<GraphicsQuality::Level, double>> &framesPerSecond, GraphicsQuality::Level suggested,
                            double targetFps);

private:
    void pick(GraphicsQuality::Level level);
    void detect();

    QButtonGroup *m_levels = nullptr;
    QPushButton *m_detect = nullptr;
    QLabel *m_result = nullptr;
};
