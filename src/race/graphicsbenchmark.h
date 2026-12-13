#pragma once

#include "graphicsquality.h"

#include <QVector>
#include <functional>

class QScreen;

/// Auto detect: the busiest scene drawn nonstop at each level, best first,
/// until one holds the frame rate.
namespace GraphicsBenchmark {

struct Run {
    GraphicsQuality::Level level = GraphicsQuality::Level::High;
    double framesPerSecond = 0.0;
    double paintMs = 0.0;    // the cards over the view, on the CPU
    double recordMs = 0.0;   // the GPU frame recorded, on the CPU
    double sceneMs = 0.0;    // of which the riders, signs and banners built
    double drawMs = 0.0;     // on the GPU (0 when the API cannot tell)
};

struct Result {
    GraphicsQuality::Level suggested = GraphicsQuality::Level::Low;
    QVector<Run> runs;
    double targetFps = 60.0;
    bool cancelled = false;
};

/// Full screen on \a screen, \a secondsEach a level once its scene is loaded.
/// \a starting is told each level as its run begins. Escape cancels.
/// With \a everyLevel, all three are measured (for tuning them).
Result run(QScreen *screen, double secondsEach, const std::function<void(GraphicsQuality::Level)> &starting = {},
           bool everyLevel = false);

} // namespace GraphicsBenchmark
