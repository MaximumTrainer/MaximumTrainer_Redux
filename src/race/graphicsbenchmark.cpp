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
#include <array>
#include <optional>

namespace GraphicsBenchmark {

namespace {

// The forest of the Ventoux, the heaviest place of all the courses (its trees):
// what holds there holds everywhere. Milan-San Remo's start, measured before,
// ran twice as fast and suggested a level that crawled here.
constexpr auto kHeaviestPlace = "mont-ventoux@9700";
constexpr double kRiderKg = 72.0;
constexpr double kWatts = 216.0;
constexpr int kLoadingLimitMs = 30000;
constexpr int kWarmUpMs = 800;
constexpr int kRainWarmUpMs = 400;
constexpr double kHour = 13.0;   // the sun's shadows cost: a check done at night must not miss them
constexpr double kRainShare = 2.0 / 3.0;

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
    if (screen)
        qInfo().noquote() << QStringLiteral("Graphics check on a %1x%2 screen (scale %3, %4 Hz)")
                                 .arg(screen->size().width()).arg(screen->size().height())
                                 .arg(screen->devicePixelRatio(), 0, 'f', 2).arg(screen->refreshRate(), 0, 'f', 0);
    // MT_BENCH_COURSE=mont-royal@7800[@low] measures another place (course, metres in), at that level only.
    const QStringList place = qEnvironmentVariable("MT_BENCH_COURSE", QLatin1String(kHeaviestPlace)).split(QLatin1Char('@'));
    const double startM = place.value(1).toDouble();
    const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(place.constFirst()));
    if (!course || !RaceView::gpuWanted())
        return result;
    // Each level measured once, best first, stopping at one that holds the
    // target; when none does, each again, its better run kept: one run is
    // noisy (12 Dec: High 33, Medium 39.7, Low 38.3 on an RTX 2070).
    auto measure = [&](GraphicsQuality::Level level) -> std::optional<Run> {
        if (starting)
            starting(level);
        GraphicsQuality::setForcedLevel(level);
        RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
        for (const RaceBot &bot : RaceBot::field(RaceBot::FieldSettings{}, 42))
            race.addBot(bot);
        while (race.you().distanceM < std::min(startM, course->totalDistanceM() - 500.0)) {
            race.setYourPower(kWatts);
            race.step(0.25);
        }
        RaceView view(&race);
        view.setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
        view.setHour(kHour);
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
        QElapsedTimer step;
        step.start();
        auto framesPerSecondFor = [&](qint64 warmUpMs, double seconds) {
            quint64 firstFrame = 0;
            QElapsedTimer counting;
            clock.restart();
            while (!stopped && clock.elapsed() < warmUpMs + static_cast<qint64>(seconds * 1000.0)) {
                if (!counting.isValid() && clock.elapsed() >= warmUpMs) {
                    counting.start();
                    firstFrame = view.gpuFrames();
                }
                const double stepSec = static_cast<double>(step.restart()) / 1000.0;
                race.setYourPower(kWatts);
                race.step(stepSec);
                view.addRideTime(stepSec);
                view.nextFrame();
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            }
            return counting.isValid() && counting.elapsed() > 0
                ? static_cast<double>(view.gpuFrames() - firstFrame) * 1000.0 / static_cast<double>(counting.elapsed())
                : 0.0;
        };
        view.setWeatherChoice(QStringLiteral("fair"));
        const double fairFps = framesPerSecondFor(kWarmUpMs, secondsEach);
        // Rain costs most on Low (5.8 to 8.6 ms a frame on the GPU on Alpe d'Huez):
        // the same scene again, already loaded, for a shorter run.
        view.setWeatherChoice(QStringLiteral("rain"));
        const double rainFps = stopped ? 0.0 : framesPerSecondFor(kRainWarmUpMs, secondsEach * kRainShare);
        GraphicsQuality::setForcedLevel(std::nullopt);
        if (stopped)
            return std::nullopt;
        Run run{level, std::min(fairFps, rainFps), fairFps, rainFps,
                view.recentPaintMs(), view.gpuRecordMs(), view.gpuSceneMs(), view.gpuDrawMs()};
        return run;
    };
    constexpr std::array kLevels{GraphicsQuality::Level::High, GraphicsQuality::Level::Medium, GraphicsQuality::Level::Low};
    const std::optional<GraphicsQuality::Level> onlyLevel = GraphicsQuality::fromKey(place.value(2));
    for (const GraphicsQuality::Level level : kLevels) {
        if (onlyLevel && level != *onlyLevel)
            continue;
        const std::optional<Run> run = measure(level);
        if (!run) {
            result.cancelled = true;
            return result;
        }
        result.runs.append(*run);
        if (!everyLevel && GraphicsQuality::holdsFrameRate(run->framesPerSecond, result.targetFps))
            break;
    }
    const bool noneHolds = std::none_of(result.runs.cbegin(), result.runs.cend(), [&](const Run &run) {
        return GraphicsQuality::holdsFrameRate(run.framesPerSecond, result.targetFps);
    });
    if (noneHolds) {
        for (Run &kept : result.runs) {
            const std::optional<Run> again = measure(kept.level);
            if (!again) {
                result.cancelled = true;
                return result;
            }
            if (again->framesPerSecond > kept.framesPerSecond)
                kept = *again;
        }
    }
    QVector<QPair<GraphicsQuality::Level, double>> rates;
    for (const Run &run : std::as_const(result.runs)) {
        rates.append({run.level, run.framesPerSecond});
        qInfo().noquote() << QStringLiteral("Graphics check: %1 %2 fps (fair %3, rain %4; cards %5 ms, scene %6 ms on the processor, "
                                            "riders %7 ms of it, %8 ms on the graphics card), target %9 fps")
                                 .arg(GraphicsQuality::key(run.level)).arg(run.framesPerSecond, 0, 'f', 1)
                                 .arg(run.fairFps, 0, 'f', 1).arg(run.rainFps, 0, 'f', 1).arg(run.paintMs, 0, 'f', 1)
                                 .arg(run.recordMs, 0, 'f', 1).arg(run.sceneMs, 0, 'f', 1).arg(run.drawMs, 0, 'f', 1)
                                 .arg(result.targetFps, 0, 'f', 0);
    }
    result.suggested = GraphicsQuality::suggest(rates, result.targetFps);
    return result;
}

} // namespace GraphicsBenchmark
