#include "graphicsbenchmark.h"

#include "powerzones.h"
#include "racebot.h"
#include "racecourse.h"
#include "racesimulation.h"
#include "raceview.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QKeySequence>
#include <QLabel>
#include <QScreen>
#include <QShortcut>

#include <algorithm>

namespace GraphicsBenchmark {

namespace {

// Milan-San Remo's start: the whole field in the town, its crowd and buildings.
constexpr double kRiderKg = 72.0;
constexpr double kWatts = 216.0;
constexpr int kLoadingLimitMs = 30000;
constexpr int kWarmUpMs = 800;

QString levelName(GraphicsQuality::Level level)
{
    switch (level) {
    case GraphicsQuality::Level::Low:
        return QCoreApplication::translate("GraphicsBenchmark", "Low");
    case GraphicsQuality::Level::Medium:
        return QCoreApplication::translate("GraphicsBenchmark", "Medium");
    case GraphicsQuality::Level::High:
        return QCoreApplication::translate("GraphicsBenchmark", "High");
    }
    return {};
}

} // namespace

Result run(QScreen *screen, double secondsEach, const std::function<void(GraphicsQuality::Level)> &starting, bool everyLevel)
{
    Result result;
    result.targetFps = GraphicsQuality::targetFps(screen ? screen->refreshRate() : 60.0);
    const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/milan-sanremo.json"));
    if (!course || !RaceView::gpuWanted())
        return result;
    for (const GraphicsQuality::Level level :
         {GraphicsQuality::Level::High, GraphicsQuality::Level::Medium, GraphicsQuality::Level::Low}) {
        if (starting)
            starting(level);
        GraphicsQuality::setForcedLevel(level);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        for (const RaceBot &bot : RaceBot::field(RaceBot::FieldSettings{}, 42))
            race.addBot(bot);
        RaceView view(&race);
        view.setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        view.setZones(250, PowerZones::boundsPct({}));
        view.setFtpWattsPerKg(250 / kRiderKg);
        if (screen)
            view.setGeometry(screen->geometry());
        auto *note = new QLabel(QCoreApplication::translate("GraphicsBenchmark", "Checking graphics: %1  (Esc to stop)")
                                    .arg(levelName(level)), &view);
        note->setStyleSheet(QStringLiteral("QLabel { background: rgba(0,0,0,160); color: white; padding: 8px 14px;"
                                           " border-radius: 6px; font-size: 15px; }"));
        note->adjustSize();
        bool stopped = false;
        const QShortcut escape(QKeySequence(Qt::Key_Escape), &view);
        QObject::connect(&escape, &QShortcut::activated, &view, [&stopped]() { stopped = true; });
        view.prepareGpu();
        view.show();
        note->move((view.width() - note->width()) / 2, view.height() - note->height() - 40);
        note->raise();
        QElapsedTimer clock;
        clock.start();
        while (!stopped && (view.courseLoading() || view.gpuFrames() == 0) && clock.elapsed() < kLoadingLimitMs)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        // Drawn nonstop: each frame asked for as soon as the last was shown.
        double framesPerSecond = 0.0;
        quint64 firstFrame = 0;
        QElapsedTimer counting;
        QElapsedTimer step;
        step.start();
        clock.restart();
        while (!stopped && clock.elapsed() < kWarmUpMs + static_cast<qint64>(secondsEach * 1000.0)) {
            if (!counting.isValid() && clock.elapsed() >= kWarmUpMs) {
                counting.start();
                firstFrame = view.gpuFrames();
            }
            const double seconds = static_cast<double>(step.restart()) / 1000.0;
            race.setYourPower(kWatts);
            race.step(seconds);
            view.addRideTime(seconds);
            view.nextFrame();
            QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        }
        if (counting.isValid() && counting.elapsed() > 0)
            framesPerSecond = static_cast<double>(view.gpuFrames() - firstFrame) * 1000.0 / static_cast<double>(counting.elapsed());
        GraphicsQuality::setForcedLevel(std::nullopt);
        if (stopped) {
            result.cancelled = true;
            return result;
        }
        result.runs.append({level, framesPerSecond, view.recentPaintMs(), view.gpuRecordMs(), view.gpuDrawMs()});
        if (!everyLevel && GraphicsQuality::holdsFrameRate(framesPerSecond, result.targetFps))
            break;
    }
    QVector<QPair<GraphicsQuality::Level, double>> rates;
    for (const Run &run : std::as_const(result.runs)) {
        rates.append({run.level, run.framesPerSecond});
        qInfo().noquote() << QStringLiteral("Graphics check: %1 %2 fps (cards %3 ms, scene %4 ms on the processor), target %5 fps")
                                 .arg(GraphicsQuality::key(run.level)).arg(run.framesPerSecond, 0, 'f', 1).arg(run.paintMs, 0, 'f', 1)
                                 .arg(run.recordMs, 0, 'f', 1).arg(result.targetFps, 0, 'f', 0);
    }
    result.suggested = GraphicsQuality::suggest(rates, result.targetFps);
    return result;
}

} // namespace GraphicsBenchmark
