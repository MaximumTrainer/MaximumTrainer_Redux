/*
 * CPU cost of a course frame on its busiest spots (the road, riders, signs
 * and banners built for the graphics card, and the cards painted over it),
 * so a new feature cannot quietly make a ride stutter.
 *
 * A runner's speed varies, so each spot is timed against a fixed painting
 * workload on the same machine: the budget is a ratio, not milliseconds.
 * Budgets are ~1.8x what a desktop measured, room for a runner's noise.
 *
 * Each spot's ratio is printed (and in CI added to the job summary): a new
 * feature that makes a spot heavier on purpose raises its budget here.
 */
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QRandomGenerator>
#include <QTest>
#ifdef MT_COURSE_GPU
#include <QDir>
#include <rhi/qshader.h>
#endif
#include <algorithm>
#include <cmath>
#include <vector>

#include "powerzones.h"
#include "racebot.h"
#include "racecourse.h"
#include "racescenery.h"
#include "racesimulation.h"
#include "raceview.h"

namespace {

constexpr int kWidthPx = 2050;
constexpr int kHeightPx = 969;
constexpr int kTimedFrames = 30;

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values.at(values.size() / 2);
}

// The kind of work a frame does (filled antialiased polygons, gradients, an
// image laid down) at a fixed amount, on one thread.
double referenceWorkMs() {
    QImage target(kWidthPx, kHeightPx, QImage::Format_ARGB32_Premultiplied);
    QImage tile(256, 256, QImage::Format_ARGB32_Premultiplied);
    tile.fill(QColor(90, 140, 70, 200));
    std::vector<double> runsMs;
    for (int run = 0; run < 9; ++run) {
        QRandomGenerator random(7);
        QElapsedTimer timer;
        timer.start();
        target.fill(Qt::white);
        QPainter painter(&target);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        QLinearGradient sky(0, 0, 0, kHeightPx);
        sky.setColorAt(0, QColor(0x9c, 0xc4, 0xe8));
        sky.setColorAt(1, QColor(0xe4, 0xec, 0xf0));
        painter.fillRect(target.rect(), sky);
        for (int shape = 0; shape < 3000; ++shape) {
            const double x = random.bounded(kWidthPx);
            const double y = random.bounded(kHeightPx);
            const double size = 4 + random.bounded(60);
            painter.setBrush(QColor::fromRgb(random.generate() | 0xff000000));
            painter.drawPolygon(QPolygonF({{x, y}, {x + size, y + size * 0.2}, {x + size * 0.9, y + size}, {x - size * 0.1, y + size * 0.8}}));
        }
        for (int blit = 0; blit < 40; ++blit)
            painter.drawImage(QPointF(random.bounded(kWidthPx - 256), random.bounded(kHeightPx - 256)), tile);
        painter.end();
        runsMs.push_back(static_cast<double>(timer.nsecsElapsed()) / 1.0e6);
    }
    return median(runsMs);
}

// Median CPU time of a frame over a few seconds of riding at a spot, like --race-video.
double spotPaintMs(const QString &courseId, double metresBeforeLine, int bots = 20) {
    const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
    if (!course)
        return -1.0;
    constexpr double kRiderKg = 72.0;
    RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
    RaceBot::FieldSettings field;
    field.count = bots;
    for (const RaceBot &bot : RaceBot::field(field, 42))
        race.addBot(bot);
    RaceView view(&race);
    view.setZones(250, PowerZones::boundsPct({}));
    view.setFtpWattsPerKg(250 / kRiderKg);
    view.resize(kWidthPx, kHeightPx);
    const double power = 3.2 * kRiderKg;
    while (race.you().distanceM < course->totalDistanceM() - metresBeforeLine) {
        race.setYourPower(power);
        race.step(0.25);
        view.addRideTime(0.25);
    }
    std::vector<double> framesMs;
    QElapsedTimer timer;
    for (int frame = 0; frame < kTimedFrames + 5; ++frame) {
        race.setYourPower(power);
        race.step(0.08);
        view.addRideTime(0.08);
        timer.start();
        const RaceView::GpuFrame scene = view.gpuFrame(QSizeF(kWidthPx, kHeightPx));
        view.buildGpuScene(QSizeF(kWidthPx, kHeightPx));
        const QPixmap shot = view.grab();
        if (scene.road.isEmpty())
            return -1.0;
        const double ms = static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
        if (frame >= 5)   // the first frames build the terrain and caches
            framesMs.push_back(ms);
    }
    return median(framesMs);
}

} // namespace

class TestRacePerf : public QObject {
    Q_OBJECT

private:
    double m_referenceMs = 0.0;

private slots:
#ifdef MT_COURSE_GPU
    // Every course shader shares frame.glsl's uniform block. One baked from
    // an older frame.glsl still runs on Vulkan, but OpenGL refuses to link
    // it with the other stage and that pipeline draws nothing.
    void shadersShareTheFrameBlock() {
        const QStringList names = QDir(QStringLiteral(":/course/shaders")).entryList({QStringLiteral("*.qsb")});
        QVERIFY(names.size() > 30);
        QByteArray reference;
        QString referenceName;
        for (const QString &name : names) {
            QFile file(QStringLiteral(":/course/shaders/") + name);
            QVERIFY(file.open(QIODevice::ReadOnly));
            const QShader shader = QShader::fromSerialized(file.readAll());
            const QByteArray glsl = shader.shader(QShaderKey(QShader::GlslShader, QShaderVersion(150))).shader();
            QVERIFY2(!glsl.isEmpty(), qPrintable(name));
            const qsizetype start = glsl.indexOf("struct Frame");
            if (start < 0)
                continue;
            const QByteArray block = glsl.mid(start, glsl.indexOf("};", start) - start);
            if (reference.isEmpty()) {
                reference = block;
                referenceName = name;
            }
            QVERIFY2(block == reference, qPrintable(name + QStringLiteral(" has another Frame block than ") + referenceName
                                                    + QStringLiteral(": bake it again")));
        }
    }
#endif
    void initTestCase() {
        Q_INIT_RESOURCE(MyResources);
        m_referenceMs = referenceWorkMs();
        qInfo("reference work %.2f ms", m_referenceMs);
        QVERIFY(m_referenceMs > 0.0);
        if (const QString summary = qEnvironmentVariable("GITHUB_STEP_SUMMARY"); !summary.isEmpty()) {
            QFile file(summary);
            if (file.open(QIODevice::Append | QIODevice::Text))
                file.write(QStringLiteral("### Course frame CPU cost (reference work %1 ms)\n\n"
                                          "| Spot | Frame | x reference | Budget |\n|---|---|---|---|\n")
                               .arg(m_referenceMs, 0, 'f', 1).toUtf8());
        }
    }

    void paintCost_data() {
        QTest::addColumn<QString>("courseId");
        QTest::addColumn<double>("metresBeforeLine");
        QTest::addColumn<double>("budget");
        QTest::addColumn<int>("bots");
        QTest::newRow("milan town") << QStringLiteral("milan-sanremo") << 31000.0 << 0.90 << 20;
        QTest::newRow("milan above sanremo") << QStringLiteral("milan-sanremo") << 3250.0 << 0.85 << 20;
        QTest::newRow("mont-royal avenue du parc") << QStringLiteral("mont-royal") << 1560.0 << 0.55 << 20;
        QTest::newRow("ventoux") << QStringLiteral("mont-ventoux") << 17600.0 << 0.50 << 20;
        QTest::newRow("longchamp") << QStringLiteral("longchamp") << 29620.0 << 0.45 << 20;
        QTest::newRow("milan finish crowd") << QStringLiteral("milan-sanremo") << 250.0 << 0.95 << 20;   // fans have faces
        QTest::newRow("longchamp bunch of 20") << QStringLiteral("longchamp") << 30850.0 << 0.75 << 20;
        QTest::newRow("longchamp bunch of 40") << QStringLiteral("longchamp") << 30850.0 << 1.10 << 40;   // the most the Courses page lets you pick is 50
    }

    void paintCost() {
        QFETCH(QString, courseId);
        QFETCH(double, metresBeforeLine);
        QFETCH(double, budget);
        QFETCH(int, bots);
        // A busy runner can slow one sample: the better of two.
        double ratio = spotPaintMs(courseId, metresBeforeLine, bots) / m_referenceMs;
        QVERIFY2(ratio > 0.0, "course not found");
        if (budget > 0.0 && ratio > budget)
            ratio = std::min(ratio, spotPaintMs(courseId, metresBeforeLine, bots) / m_referenceMs);
        qInfo("%s: %.2f x reference (%.1f ms), budget %.2f", QTest::currentDataTag(), ratio,
              ratio * m_referenceMs, budget);
        if (const QString summary = qEnvironmentVariable("GITHUB_STEP_SUMMARY"); !summary.isEmpty()) {
            QFile file(summary);
            if (file.open(QIODevice::Append | QIODevice::Text))
                file.write(QStringLiteral("| %1 | %2 ms | %3 | %4 |\n")
                               .arg(QString::fromLatin1(QTest::currentDataTag()))
                               .arg(ratio * m_referenceMs, 0, 'f', 1)
                               .arg(ratio, 0, 'f', 2)
                               .arg(budget, 0, 'f', 2)
                               .toUtf8());
        }
        if (budget > 0.0)
            QVERIFY2(ratio <= budget, qPrintable(QStringLiteral("%1 costs %2 x the reference work, budget %3")
                                                     .arg(QString::fromLatin1(QTest::currentDataTag()))
                                                     .arg(ratio, 0, 'f', 2).arg(budget, 0, 'f', 2)));
    }

    // Not a cost, but drawn from the same lists: what stands on the ground
    // stands on it. Nothing is buried under the ground as drawn, and away
    // from the road (where no verge bank is drawn over it) nothing floats.
    void loadCost_data() {
        QTest::addColumn<QString>("courseId");
        QTest::addColumn<double>("budget");
        QTest::newRow("alpe-dhuez") << QStringLiteral("alpe-dhuez") << 20.0;
        QTest::newRow("central-park") << QStringLiteral("central-park") << 12.0;
        QTest::newRow("longchamp") << QStringLiteral("longchamp") << 7.0;
        QTest::newRow("milan-sanremo") << QStringLiteral("milan-sanremo") << 80.0;   // the slowest bounds the start
        QTest::newRow("mont-royal") << QStringLiteral("mont-royal") << 26.0;
        QTest::newRow("mont-ventoux") << QStringLiteral("mont-ventoux") << 25.0;
    }

    // Reading a course (its scenery fitted to the road) holds the main window
    // up at start: the Courses page reads them all, one per core.
    void loadCost() {
        QFETCH(QString, courseId);
        QFETCH(double, budget);
        auto loadMs = [&] {
            QElapsedTimer timer;
            timer.start();
            const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
            return course ? static_cast<double>(timer.nsecsElapsed()) / 1.0e6 : -1.0;
        };
        double ratio = loadMs() / m_referenceMs;
        QVERIFY2(ratio > 0.0, "course not found");
        if (budget > 0.0 && ratio > budget)
            ratio = std::min(ratio, loadMs() / m_referenceMs);
        qInfo("load %s: %.2f x reference (%.1f ms), budget %.2f", QTest::currentDataTag(), ratio, ratio * m_referenceMs, budget);
        if (budget > 0.0)
            QVERIFY2(ratio <= budget, qPrintable(QStringLiteral("reading %1 costs %2 x the reference work, budget %3")
                                                     .arg(courseId).arg(ratio, 0, 'f', 2).arg(budget, 0, 'f', 2)));
    }

    void standsOnTheGround_data() {
        QTest::addColumn<QString>("courseId");
        for (const char *id : {"alpe-dhuez", "mont-ventoux", "mont-royal", "milan-sanremo"})
            QTest::newRow(id) << QString::fromLatin1(id);
    }

    void standsOnTheGround() {
        QFETCH(QString, courseId);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
        if (!course || !course->surroundings())
            QFAIL("no course or no surroundings");
        RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        const RaceScenery::Surroundings *land = course->surroundings();
        const RaceCourse::Point origin = course->points().constFirst();
        const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
        QVector<QPointF> route;
        for (const RaceCourse::Point &point : course->points())
            route.append(QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0));
        // The road drawn on behind the start line has its verge too.
        if (route.size() > 1) {
            const QPointF ahead = route.at(1) - route.at(0);
            const double length = std::hypot(ahead.x(), ahead.y());
            if (length > 0.0)
                route.prepend(route.constFirst() - ahead / length * RaceCourse::kRoadBehindStartM);
        }
        constexpr double kToleranceM = 0.3;
        constexpr double kClearOfVergeM = 20.0;
        QStringList wrong;
        auto check = [&](const char *what, double eastM, double northM, double elevationM) {
            const QPointF at(eastM, northM);
            const double groundM = land->heightAt(at);
            if (elevationM < groundM - kToleranceM)
                wrong.append(QStringLiteral("%1 at (%2, %3) %4 m under").arg(QLatin1String(what)).arg(eastM, 0, 'f', 0).arg(northM, 0, 'f', 0)
                                 .arg(groundM - elevationM, 0, 'f', 1));
            else if (elevationM > groundM + kToleranceM && RaceScenery::distanceToRoute(route, at) > kClearOfVergeM)
                wrong.append(QStringLiteral("%1 at (%2, %3) %4 m over").arg(QLatin1String(what)).arg(eastM, 0, 'f', 0).arg(northM, 0, 'f', 0)
                                 .arg(elevationM - groundM, 0, 'f', 1));
        };
        for (const RaceView::GpuTree &tree : view.gpuTrees())
            check("tree", tree.eastM, tree.northM, tree.elevationM);
        const QVector<RaceView::GpuGrass> &grass = view.gpuGrass();
        for (qsizetype index = 0; index < grass.size(); index += 37)
            check("tuft", grass.at(index).eastM, grass.at(index).northM, grass.at(index).elevationM);
        // Nor any tuft on a face the ground's shading draws as rock: its
        // slope taken as the shading takes it, across a bench cell.
        constexpr double kCellM = RaceScenery::Surroundings::kBenchStepM;
        constexpr double kRockSlope = 0.9;
        for (const RaceView::GpuGrass &tuft : grass) {
            const QPointF at(tuft.eastM, tuft.northM);
            const double east = land->heightAt(at + QPointF(kCellM, 0.0)) - land->heightAt(at - QPointF(kCellM, 0.0));
            const double north = land->heightAt(at + QPointF(0.0, kCellM)) - land->heightAt(at - QPointF(0.0, kCellM));
            if (std::hypot(east, north) / (2.0 * kCellM) > kRockSlope)
                wrong.append(QStringLiteral("tuft on rock at (%1, %2)").arg(at.x(), 0, 'f', 0).arg(at.y(), 0, 'f', 0));
        }
        for (const RaceView::GpuAnimal &animal : view.gpuAnimals())
            check("animal", animal.eastM, animal.northM, animal.elevationM);
        for (qsizetype index = 0; index < std::min<qsizetype>(wrong.size(), 12); ++index)
            qInfo().noquote() << wrong.at(index);
        QVERIFY2(wrong.isEmpty(), qPrintable(QStringLiteral("%1 off the ground").arg(wrong.size())));
    }
};

QTEST_MAIN(TestRacePerf)
#include "tst_race_perf.moc"
