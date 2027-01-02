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
#include <cstring>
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

#include "gpushapes.h"
#include "powerzones.h"
#include "racebot.h"
#include "courseterrainmesh.h"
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
    void treeShapes_keepEveryTriangleWithSharedCorners()
    {
        QVector<GpuShapes::Vertex> corners;
        QVector<quint32> indices;
        for (int kind = 0; kind < GpuShapes::kTreeKinds; ++kind) {
            const QVector<GpuShapes::Vertex> shape = GpuShapes::tree(kind, true);
            const qsizetype firstIndex = indices.size();
            const qsizetype cornersBefore = corners.size();
            GpuShapes::appendIndexed(shape, corners, indices);
            QCOMPARE(indices.size() - firstIndex, shape.size());
            QVERIFY(corners.size() - cornersBefore < shape.size());
            for (qsizetype at = 0; at < shape.size(); ++at) {
                const GpuShapes::Vertex &drawn = corners.at(indices.at(firstIndex + at));
                QVERIFY(std::memcmp(&drawn, &shape.at(at), sizeof(drawn)) == 0);
            }
        }
    }

    // Trees change to a simpler shape further off: the same outline, or they
    // seem to grow as you ride up to them.
    void treeShapes_keepTheirOutlineAtEveryDistance()
    {
        constexpr int kSidePx = 300;
        auto outline = [](const QVector<GpuShapes::Vertex> &shape, double yaw) {
            QImage image(kSidePx, kSidePx, QImage::Format_Grayscale8);
            image.fill(0);
            QPainter painter(&image);
            painter.setPen(Qt::NoPen);
            painter.setBrush(Qt::white);
            for (qsizetype at = 0; at + 2 < shape.size(); at += 3) {
                QPolygonF face;
                for (qsizetype corner = at; corner < at + 3; ++corner) {
                    const GpuShapes::Vertex &v = shape.at(corner);
                    face << QPointF(kSidePx * (0.5 + 0.8 * (v.x * std::cos(yaw) + v.z * std::sin(yaw))), kSidePx * (0.97 - 0.85 * v.y));
                }
                painter.drawPolygon(face);
            }
            return image;
        };
        for (int kind = 0; kind < GpuShapes::kTreeKinds; ++kind) {
            const QVector<GpuShapes::Vertex> distant = GpuShapes::distantTree(kind);
            for (const double yaw : {0.0, 1.0, 2.0}) {
                const QImage near = outline(GpuShapes::tree(kind, true), yaw);
                const QImage far = outline(GpuShapes::tree(kind, false), yaw);
                const QImage furthest = distant.isEmpty() ? far : outline(distant, yaw);
                const QImage horizon = distant.isEmpty() ? far : outline(GpuShapes::horizonTree(kind), yaw);
                double both = 0, either = 0, farPx = 0, furthestPx = 0, horizonPx = 0;
                for (int y = 0; y < kSidePx; ++y)
                    for (int x = 0; x < kSidePx; ++x) {
                        const bool inNear = near.constScanLine(y)[x] > 127;
                        const bool inFar = far.constScanLine(y)[x] > 127;
                        both += inNear && inFar;
                        either += inNear || inFar;
                        farPx += inFar;
                        furthestPx += furthest.constScanLine(y)[x] > 127;
                        horizonPx += horizon.constScanLine(y)[x] > 127;
                    }
                QVERIFY2(both / either > 0.95, qPrintable(QStringLiteral("kind %1: %2 the same").arg(kind).arg(both / either)));
                QVERIFY2(std::abs(furthestPx / farPx - 1.0) < 0.15, qPrintable(QStringLiteral("kind %1: %2 of the size").arg(kind).arg(furthestPx / farPx)));
                QVERIFY2(std::abs(horizonPx / farPx - 1.0) < 0.15, qPrintable(QStringLiteral("kind %1: %2 of the size at the horizon").arg(kind).arg(horizonPx / farPx)));
            }
        }
    }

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
        QTest::newRow("central-park") << QStringLiteral("central-park") << 15.0;
        QTest::newRow("longchamp") << QStringLiteral("longchamp") << 8.5;
        QTest::newRow("milan-sanremo") << QStringLiteral("milan-sanremo") << 80.0;   // the slowest bounds the start
        QTest::newRow("mont-royal") << QStringLiteral("mont-royal") << 30.0;
        QTest::newRow("mont-ventoux") << QStringLiteral("mont-ventoux") << 30.0;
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

    // The road's line read from its table is the line worked out, to a few
    // millimetres (where a corner falls between two entries), along every
    // course and its lead-in. The road and all beside it read the same table.
    void projectTableMatchesTheLine_data() { standsOnTheGround_data(); }
    void projectTableMatchesTheLine() {
        QFETCH(QString, courseId);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        const RaceView view(&race);
        const double lengthM = course->isLoop() ? course->lapDistanceM() * 2.0 : course->totalDistanceM();
        double worstM = 0.0;
        for (double distanceM = -RaceCourse::kRoadBehindStartM; distanceM < lengthM; distanceM += 0.37) {
            const QPointF apart = view.project(distanceM) - view.projectExact(distanceM);
            worstM = std::max(worstM, std::hypot(apart.x(), apart.y()));
        }
        QVERIFY2(worstM < 0.005, qPrintable(QStringLiteral("%1 m off the line").arg(worstM)));
    }

    void nothingStandsOnTheRoad_data() {
        QTest::addColumn<QString>("courseId");
        for (const char *id : {"alpe-dhuez", "mont-ventoux", "mont-royal", "milan-sanremo", "longchamp", "central-park", "flanders", "lake-minnewanka", "cap-de-formentor"})
            QTest::newRow(id) << QString::fromLatin1(id);
    }

    // Place signs and landmarks (flags, marquees, chapels) keep off the
    // asphalt as drawn, at bends too, and no sign or flag goes into a house.
    void nothingStandsOnTheRoad() {
        QFETCH(QString, courseId);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
        QVERIFY(course && course->surroundings());
        constexpr double kRoadHalfWidthM = 3.6;
        constexpr double kStepM = 1.0;
        const double endM = course->isLoop() ? course->lapDistanceM() : course->totalDistanceM();
        RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        QVector<QPointF> road;
        for (double distanceM = 0.0; distanceM < endM; distanceM += kStepM)
            road.append(view.drawnRoadAt(distanceM));
        auto fromRoadM = [&](const QPointF &at) {
            double nearestM = 1e18;
            for (const QPointF &middle : std::as_const(road))
                nearestM = std::min(nearestM, QLineF(middle, at).length());
            return nearestM;
        };
        QStringList onTheRoad;
        for (const auto &mark : course->surroundings()->landmarks())
            for (const auto &building : course->surroundings()->buildings())
                for (int step = 0; mark.kind == QLatin1String("flandersflags") && step < 16; ++step) {
                    const QPointF pole = mark.position + QPointF(std::cos(step * M_PI / 8.0), std::sin(step * M_PI / 8.0)) * 3.2;
                    if (QPolygonF(building.footprint).containsPoint(pole, Qt::OddEvenFill)) {
                        onTheRoad.append(QStringLiteral("flags in a house at %1, %2").arg(mark.position.x()).arg(mark.position.y()));
                        break;
                    }
                }
        for (const RaceView::GpuShapeVertex &corner : view.gpuLandmarks()) {
            constexpr float kOverRidersM = 4.0f;
            const QPointF at(corner.eastM, corner.northM);
            if (corner.upM < kOverRidersM && fromRoadM(at) < kRoadHalfWidthM)
                onTheRoad.append(QStringLiteral("a landmark at %1, %2").arg(at.x()).arg(at.y()));
        }
        QSet<QString> signsSeen;
        double nextFrameM = 0.0;
        while (race.you().distanceM < endM) {
            race.setYourPower(400.0);
            race.step(0.5);
            if (race.you().distanceM < nextFrameM)
                continue;
            nextFrameM = race.you().distanceM + 40.0;
            const RaceView::GpuFrame frame = view.gpuFrame(QSizeF(1280, 720));
            view.buildGpuScene(QSizeF(1280, 720));
            for (const RaceView::GpuPanel &panel : view.gpuPanels()) {
                if (!panel.key.startsWith(QLatin1String("place|")) || signsSeen.contains(panel.key))
                    continue;
                signsSeen.insert(panel.key);
                for (int part = 0; part <= 4; ++part) {
                    const QVector3D spot = panel.corners[0] + (panel.corners[1] - panel.corners[0]) * (static_cast<float>(part) / 4.0f);
                    const QPointF at = frame.originMap + QPointF(spot.x(), -spot.z());
                    if (fromRoadM(at) < kRoadHalfWidthM - 0.05)
                        onTheRoad.append(QStringLiteral("%1: %2 m from the middle").arg(panel.key).arg(fromRoadM(at)));
                    if (course->surroundings()->nearBuilding(at, 0.0))
                        onTheRoad.append(panel.key + QStringLiteral(" in a house"));
                }
            }
        }
        const auto &marks = course->surroundings()->landmarks();
        if (std::any_of(marks.cbegin(), marks.cend(), [](const auto &mark) { return mark.kind == QLatin1String("placesign"); }))
            QVERIFY(!signsSeen.isEmpty());
        QVERIFY2(onTheRoad.isEmpty(), qPrintable(QStringLiteral("%1: ").arg(onTheRoad.size()) + onTheRoad.mid(0, 6).join(QStringLiteral("; "))));
    }

    // From your own eyes: up as you stand on a climb, down as you tuck to
    // coast a descent.
    void eyesFollowYourPosture() {
        qputenv("MT_PREVIEW_CAMERA", "first_person");
        auto eyeOverRoadM = [](const char *courseId, double atM, int cadenceRpm, double powerW) {
            const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(QString::fromLatin1(courseId)));
            RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
            RaceView view(&race);
            while (race.you().distanceM < atM) {
                race.setYourPower(250.0);
                race.step(0.25);
            }
            double sumM = 0.0;
            constexpr int kFrames = 90, kCounted = 30;
            for (int frame = 0; frame < kFrames; ++frame) {
                race.setYourPower(powerW);
                race.step(1.0 / 30.0);
                view.setLiveMetrics(cadenceRpm, 140);
                view.noteCadenceReading();
                view.buildGpuScene(QSizeF(1280, 720));
                const RaceView::GpuFrame scene = view.gpuFrame(QSizeF(1280, 720));
                if (frame >= kFrames - kCounted)
                    sumM += static_cast<double>(scene.view.inverted().map(QVector3D()).y());
            }
            return sumM / kCounted;
        };
        const double seatedM = eyeOverRoadM("alpe-dhuez", 2000.0, 88, 250.0);
        const double standingM = eyeOverRoadM("alpe-dhuez", 2000.0, 58, 250.0);
        const double pedallingM = eyeOverRoadM("milan-sanremo", 28400.0, 88, 100.0);
        const double tuckedM = eyeOverRoadM("milan-sanremo", 28400.0, 0, 0.0);
        qunsetenv("MT_PREVIEW_CAMERA");
        QVERIFY2(standingM > seatedM + 0.05, qPrintable(QStringLiteral("%1 m standing, %2 m seated").arg(standingM).arg(seatedM)));
        QVERIFY2(tuckedM < pedallingM - 0.07, qPrintable(QStringLiteral("%1 m tucked, %2 m pedalling").arg(tuckedM).arg(pedallingM)));
    }

    // The road's edge line runs on past a junction with a stretch of the
    // course too far along it to be drawn, and no fence stands on a pavement.
    void roadsideLinesAndFences() {
        struct Beside {
            int line = 0;
            int rails = 0;
        };
        auto beside = [](const char *courseId, double atM, int side) {
            const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(QString::fromLatin1(courseId)));
            Beside found;
            if (!course)
                return found;
            RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
            RaceView view(&race);
            while (race.you().distanceM < atM - 15.0) {
                race.setYourPower(400.0);
                race.step(0.25);
            }
            const RaceView::GpuFrame frame = view.gpuFrame(QSizeF(1280, 720));
            const QPointF middle = view.drawnRoadAt(atM);
            const QLineF ahead(middle, view.drawnRoadAt(atM + 1.0));
            const QPointF right = QPointF(ahead.dy(), -ahead.dx()) / ahead.length();
            constexpr double kEdgeM = 3.6;
            constexpr double kFenceM = 4.2;
            for (const RaceView::GpuVertex &corner : frame.road) {
                const QPointF at(static_cast<double>(corner.x) + frame.originMap.x(), -static_cast<double>(corner.z) + frame.originMap.y());
                const int red = static_cast<int>(corner.rgba & 0xffU), green = static_cast<int>((corner.rgba >> 8U) & 0xffU), kind = static_cast<int>(corner.rgba >> 24U);
                if (kind > 250 && green > red + 40 && QLineF(at, middle + right * (side * kEdgeM)).length() < 2.0)
                    ++found.line;
                if (kind == 128 && QLineF(at, middle + right * (side * kFenceM)).length() < 2.0)
                    ++found.rails;
            }
            return found;
        };
        QVERIFY(beside("flanders", 9750.0, 1).line > 0);
        QVERIFY2(beside("flanders", 9750.0, -1).line > 0, "the edge line stops for a road that is not drawn");
        QVERIFY2(beside("milan-sanremo", 520.0, 1).rails == 0, "a fence in front of the houses' doors");
        QVERIFY2(beside("milan-sanremo", 4420.0, -1).rails > 0, "no fence along the sea");
    }

    void streetsAreClear_data() { nothingStandsOnTheRoad_data(); }

    // Along the whole course as drawn: no house, tree trunk or lamp on the
    // asphalt, and every part of a house has the same eave.
    void streetsAreClear() {
        QFETCH(QString, courseId);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
        QVERIFY(course && course->surroundings());
        RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        constexpr double kRoadHalfWidthM = 3.6;
        constexpr double kCellM = 8.0;
        auto cellOf = [](const QPointF &at) {
            return QPair<int, int>(static_cast<int>(std::floor(at.x() / kCellM)), static_cast<int>(std::floor(at.y() / kCellM)));
        };
        QHash<QPair<int, int>, QVector<QPointF>> road;
        const double endM = course->isLoop() ? course->lapDistanceM() : course->totalDistanceM();
        for (double distanceM = 0.0; distanceM < endM; distanceM += 1.0) {
            const QPointF middle = view.drawnRoadAt(distanceM);
            road[cellOf(middle)].append(middle);
        }
        auto onRoad = [&](const QPointF &at) {
            const auto [x, y] = cellOf(at);
            for (int dx = -1; dx <= 1; ++dx)
                for (int dy = -1; dy <= 1; ++dy)
                    for (const QPointF &middle : road.value({x + dx, y + dy}))
                        if (QLineF(middle, at).length() < kRoadHalfWidthM)
                            return true;
            return false;
        };
        QStringList wrong;
        const auto &buildings = course->surroundings()->buildings();
        for (qsizetype index = 0; index < buildings.size(); ++index) {
            const auto &building = buildings.at(index);
            if (course->surroundings()->replacedByLandmark(building))
                continue;
            const QString where = QStringLiteral("%1, %2").arg(building.centre.x(), 0, 'f', 0).arg(building.centre.y(), 0, 'f', 0);
            bool blocked = false;
            for (qsizetype corner = 0; corner < building.footprint.size() && !blocked; ++corner) {
                const QLineF wall(building.footprint.at(corner), building.footprint.at((corner + 1) % building.footprint.size()));
                const int steps = std::max(1, static_cast<int>(wall.length()));
                for (int step = 0; step < steps && !blocked; ++step)
                    blocked = onRoad(wall.pointAt(static_cast<double>(step) / steps));
            }
            if (blocked)
                wrong.append(QStringLiteral("house on the road at ") + where);
            // A church's tower is meant to stand over its nave.
            const auto &marks = course->surroundings()->landmarks();
            const bool church = std::any_of(marks.cbegin(), marks.cend(), [&](const auto &mark) {
                return mark.kind == QLatin1String("steeple") && QLineF(mark.position, building.centre).length() < 40.0;
            });
            if (index > 0 && !church && buildings.at(index - 1).house == building.house) {
                const auto &part = buildings.at(index - 1);
                if (std::abs(part.baseM - building.baseM) > 0.01 || std::abs(part.heightM - building.heightM) > 0.01)
                    wrong.append(QStringLiteral("uneven house at ") + where);
            }
        }
        QHash<int, double> houseAreaM2;
        for (const auto &building : buildings)
            houseAreaM2[building.house] += building.areaM2();
        // A house grows storeys only for the slope it stands on.
        for (const auto &building : buildings) {
            if (building.heightM <= 8.0 && houseAreaM2.value(building.house) < 30.0)
                wrong.append(QStringLiteral("a shed as tall as a house at %1, %2").arg(building.centre.x()).arg(building.centre.y()));
            double lowM = std::numeric_limits<double>::max();
            double highM = -lowM;
            for (const auto &part : buildings) {
                if (part.house != building.house)
                    continue;
                for (const QPointF &corner : part.footprint) {
                    lowM = std::min(lowM, course->surroundings()->heightAt(corner));
                    highM = std::max(highM, course->surroundings()->heightAt(corner));
                }
            }
            const double slopeM = std::max(highM, building.baseM + building.cellarM) - lowM;
            if (building.cellarM > slopeM + 0.5)
                wrong.append(QStringLiteral("a tower of a house at %1, %2").arg(building.centre.x()).arg(building.centre.y()));
        }
        for (const RaceView::GpuTree &tree : view.gpuTrees())
            if (onRoad(QPointF(tree.eastM, tree.northM)))
                wrong.append(QStringLiteral("tree on the road at %1, %2").arg(tree.eastM).arg(tree.northM));
        for (const auto &lamp : course->surroundings()->lamps())
            if (onRoad(lamp.position))
                wrong.append(QStringLiteral("lamp on the road at %1, %2").arg(lamp.position.x()).arg(lamp.position.y()));
        QVERIFY2(wrong.isEmpty(), qPrintable(QStringLiteral("%1: ").arg(wrong.size()) + wrong.mid(0, 6).join(QStringLiteral("; "))));
    }

    void housesHaveAllTheirWalls_data() {
        QTest::addColumn<QString>("courseId");
        for (const char *id : {"alpe-dhuez", "mont-ventoux", "milan-sanremo", "longchamp", "flanders", "lake-minnewanka", "mont-royal", "central-park", "cap-de-formentor"})
            QTest::newRow(id) << QString::fromLatin1(id);
    }

    // A wall is only left out where a neighbour about as tall touches it: a
    // slit between two houses showed right through them.
    void housesHaveAllTheirWalls() {
        QFETCH(QString, courseId);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
        QVERIFY(course && course->surroundings());
        const auto &buildings = course->surroundings()->buildings();
        auto topOf = [](const auto &building) { return building.baseM * CourseTerrainMesh::kElevationScale + building.heightM; };
        constexpr std::array<double, 4> kProbesM{0.15, 0.05, -0.05, -0.15};
        QStringList open;
        for (qsizetype index = 0; index < buildings.size(); ++index) {
            const auto &building = buildings.at(index);
            const qsizetype corners = building.footprint.size();
            for (qsizetype edge = 0; edge < corners; ++edge) {
                const QPointF from = building.footprint.at(edge);
                const QPointF along = building.footprint.at((edge + 1) % corners) - from;
                const double lengthM = std::hypot(along.x(), along.y());
                const QPointF shown = building.openWalls.value(edge, QPointF(0.0, 1.0));
                if (lengthM < 1.0 || (shown.x() <= 0.0 && shown.y() >= 1.0))
                    continue;
                const QPointF outward = QPointF(along.y(), -along.x()) / lengthM;
                double openM = 0.0;
                for (double atM = 0.25; atM < lengthM; atM += 0.5) {
                    const double share = atM / lengthM;
                    if (share >= shown.x() && share <= shown.y())
                        continue;
                    const QPointF onWall = from + along * share;
                    const bool against = std::any_of(buildings.cbegin(), buildings.cend(), [&](const auto &other) {
                        if (&other == &building || topOf(other) < topOf(building) - 0.6
                            || course->surroundings()->replacedByLandmark(other))
                            return false;
                        const QPolygonF outline(other.footprint);
                        if (!outline.boundingRect().adjusted(-1.0, -1.0, 1.0, 1.0).contains(onWall))
                            return false;
                        // Against it, or on a wall the two share (thin wedges included).
                        return std::any_of(kProbesM.cbegin(), kProbesM.cend(), [&](double outM) {
                            return outline.containsPoint(onWall + outward * outM, Qt::OddEvenFill);
                        });
                    });
                    openM += against ? 0.0 : 0.5;
                }
                if (openM > 0.5)
                    open.append(QStringLiteral("%1 m of a wall at %2, %3").arg(openM).arg(from.x()).arg(from.y()));
            }
        }
        QVERIFY2(open.isEmpty(), qPrintable(QStringLiteral("%1: ").arg(open.size()) + open.mid(0, 5).join(QStringLiteral("; "))));
    }

    // On a climb with a party at the roadside: a race has the crowd and the wild ones on the road, a workout a few fans only.
    void aWorkoutHasFewerFans() {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course && !course->climbParties().isEmpty());
        const double partyM = course->climbParties().constFirst().fromM;
        qsizetype fans[2] = {};
        qsizetype signs[2] = {};
        for (const bool workout : {false, true}) {
            RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
            RaceView view(&race);
            view.setWorkoutMode(workout);
            view.setSceneClockForPreview(10.0);
            while (race.you().distanceM < partyM - 5.0) {
                race.setYourPower(300.0);
                race.step(0.5);
            }
            view.gpuFrame(QSizeF(1280, 720));
            view.buildGpuScene(QSizeF(1280, 720));
            fans[workout ? 1 : 0] = view.fanFeet().size();
            for (const RaceView::GpuPanel &panel : view.gpuPanels())
                signs[workout ? 1 : 0] += panel.key.startsWith(QLatin1String("fansign")) ? 1 : 0;
        }
        qInfo() << "party at" << partyM << "fans" << fans[0] << fans[1] << "signs" << signs[0] << signs[1];
        QVERIFY(fans[1] > 0 && fans[1] * 2 < fans[0]);
        QVERIFY(signs[0] > 0);
        QCOMPARE(signs[1], 0);
    }

    // In a group, whatever each of them rides: the crowd, but nobody on the road.
    void aGroupHasNobodyOnTheRoad() {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/alpe-dhuez.json"));
        QVERIFY(course && !course->climbParties().isEmpty());
        const double partyM = course->climbParties().constFirst().fromM;
        RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        view.setOpenRide();
        RaceView::GroupCard group;
        group.shown = true;
        view.setGroupCard(group);
        view.setSceneClockForPreview(10.0);
        while (race.you().distanceM < partyM - 5.0) {
            race.setYourPower(300.0);
            race.step(0.5);
        }
        view.gpuFrame(QSizeF(1280, 720));
        view.buildGpuScene(QSizeF(1280, 720));
        QVERIFY(!view.fanFeet().isEmpty());
        for (const RaceView::GpuPanel &panel : view.gpuPanels())
            QVERIFY2(!panel.key.startsWith(QLatin1String("fansign")), qPrintable(panel.key));
    }

    // The horse carriages share Central Park's drive: on the road at its right edge, and whoever passes one has moved over.
    void carriagesShareTheDrive() {
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/central-park.json"));
        QVERIFY(course);
        RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        view.setSceneClockForPreview(100.0);
        view.gpuLandmarks();
        QCOMPARE(view.trail().size(), 0);
        const QVector<RaceView::GpuProp> carriages = view.trailPartiesNow();
        QCOMPARE(carriages.size(), 3);
        constexpr double kEdgeM = RaceSimulation::kRoadHalfWidthM;
        for (int carriage = 0; carriage < carriages.size(); ++carriage) {
            const double at = view.carriageAtM(carriage);
            const double besideM = view.pastCarriages(at + course->lapDistanceM(), kEdgeM);   // on any lap
            QVERIFY2(besideM < 1.3, qPrintable(QString::number(besideM)));
            QCOMPARE(view.pastCarriages(at, -kEdgeM), -kEdgeM);
            QVERIFY(view.pastCarriages(at, 0.8) - view.pastCarriages(at, 0.0) > 0.55);   // still side by side
            QCOMPARE(view.pastCarriages(at - 60.0, kEdgeM), kEdgeM);
            QCOMPARE(view.pastCarriages(at + 40.0, kEdgeM), kEdgeM);
        }
    }

    void standsOnTheGround_data() {
        QTest::addColumn<QString>("courseId");
        for (const char *id : {"alpe-dhuez", "mont-ventoux", "mont-royal", "milan-sanremo", "longchamp", "central-park", "flanders", "lake-minnewanka", "cap-de-formentor"})
            QTest::newRow(id) << QString::fromLatin1(id);
    }

    // Everything set along a course stands on what is drawn under it (the
    // road, a verge's bank or the ground): no side of its foot in the air,
    // and not sunk out of sight. What is drawn is taken from the frames
    // themselves, ridden along the whole course: the road and verge
    // triangles near you, over the ground.
    void standsOnTheGround() {
        QFETCH(QString, courseId);
        const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
        if (!course || !course->surroundings())
            QFAIL("no course or no surroundings");
        RaceSimulation race(*course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        RaceView view(&race);
        const RaceScenery::Surroundings *land = course->surroundings();
        constexpr double kElevationScale = 1.5;
        constexpr double kGridM = 0.25;
        constexpr double kNearM = 30.0;
        constexpr double kFrameEveryM = 15.0;
        QHash<qint64, float> roadTop;
        auto key = [](qint64 x, qint64 y) { return (x << 32) ^ (y & 0xffffffff); };
        const double endM = course->isLoop() ? course->lapDistanceM() : course->totalDistanceM();
        auto lay = [&](const std::array<QVector3D, 3> &corner) {
            const QPointF a(corner[0].x(), corner[0].y()), b(corner[1].x(), corner[1].y()), c(corner[2].x(), corner[2].y());
            const double area = (b.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (b.y() - a.y());
            if (std::abs(area) < 1e-4)
                return;
            const auto x0 = static_cast<qint64>(std::floor(std::min({a.x(), b.x(), c.x()}) / kGridM));
            const auto x1 = static_cast<qint64>(std::ceil(std::max({a.x(), b.x(), c.x()}) / kGridM));
            const auto y0 = static_cast<qint64>(std::floor(std::min({a.y(), b.y(), c.y()}) / kGridM));
            const auto y1 = static_cast<qint64>(std::ceil(std::max({a.y(), b.y(), c.y()}) / kGridM));
            for (qint64 x = x0; x <= x1; ++x)
                for (qint64 y = y0; y <= y1; ++y) {
                    const QPointF p(x * kGridM, y * kGridM);
                    const double wb = ((p.x() - a.x()) * (c.y() - a.y()) - (c.x() - a.x()) * (p.y() - a.y())) / area;
                    const double wc = ((b.x() - a.x()) * (p.y() - a.y()) - (p.x() - a.x()) * (b.y() - a.y())) / area;
                    const double wa = 1.0 - wb - wc;
                    if (wa < -1e-6 || wb < -1e-6 || wc < -1e-6)
                        continue;
                    const auto heightM = static_cast<float>(wa * corner[0].z() + wb * corner[1].z() + wc * corner[2].z());
                    auto found = roadTop.find(key(x, y));
                    if (found == roadTop.end())
                        roadTop.insert(key(x, y), heightM);
                    else
                        *found = std::max(*found, heightM);
                }
        };
        double nextFrameM = 0.0;
        while (race.you().distanceM < endM) {
            race.setYourPower(250.0);
            race.step(0.5);
            if (race.you().distanceM < nextFrameM)
                continue;
            nextFrameM = race.you().distanceM + kFrameEveryM;
            const RaceView::GpuFrame frame = view.gpuFrame(QSizeF(1280, 720));
            view.buildGpuScene(QSizeF(1280, 720));   // places the fans along the road ahead
            for (qsizetype index = 0; index + 2 < frame.road.size(); index += 3) {
                std::array<QVector3D, 3> corner;
                for (int c = 0; c < 3; ++c) {
                    const RaceView::GpuVertex &v = frame.road.at(index + c);
                    corner.at(c) = QVector3D(static_cast<float>(v.x + frame.originMap.x()), static_cast<float>(-v.z + frame.originMap.y()),
                                             static_cast<float>(v.y / kElevationScale + frame.originElevationM));
                }
                if (QLineF(QPointF(corner[0].x(), corner[0].y()), frame.originMap).length() <= kNearM)
                    lay(corner);
            }
        }
        view.gpuTrees();   // builds the rock
        // The rock faces beside the road, which bushes and grass grow on.
        const QVector<RockFaces::Vertex> &rock = view.gpuRock().vertices();
        for (qsizetype index = 0; index + 2 < rock.size(); index += 3) {
            std::array<QVector3D, 3> corner;
            for (int c = 0; c < 3; ++c) {
                const RockFaces::Vertex &v = rock.at(index + c);
                corner.at(c) = QVector3D(v.eastM, v.northM, v.baseM + v.upM / static_cast<float>(kElevationScale));
            }
            lay(corner);
        }
        // Only what was drawn near you is judged: further off the road is
        // drawn coarser, and nothing small shows there.
        auto drawnAt = [&](const QPointF &at) {
            const auto found = roadTop.constFind(key(std::llround(at.x() / kGridM), std::llround(at.y() / kGridM)));
            const double groundM = land->heightAt(at);
            return found == roadTop.cend() ? groundM : std::max(groundM, static_cast<double>(*found));
        };
        QMap<QString, int> wrongByWhat;
        QStringList examples;
        const RaceCourse::Point origin = course->points().constFirst();
        const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
        auto alongCourse = [&](const QPointF &at) {
            double bestM = 1e18;
            double alongM = 0.0;
            for (const RaceCourse::Point &point : course->points()) {
                const QPointF map((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
                const double awayM = QLineF(map, at).length();
                if (awayM < bestM) {
                    bestM = awayM;
                    alongM = point.distanceM;
                }
            }
            return alongM;
        };
        auto wrong = [&](const QString &what, const QPointF &at, const QString &how) {
            if (++wrongByWhat[what] <= 3)
                examples.append(QStringLiteral("%1 at (%2, %3) km %5: %4").arg(what).arg(at.x(), 0, 'f', 0).arg(at.y(), 0, 'f', 0).arg(how)
                                    .arg(alongCourse(at) / 1000.0, 0, 'f', 2));
        };
        auto check = [&](const QString &what, const QPointF &at, double elevationM, double footM, double overM, double underM) {
            if (land->coverAt(at) == RaceScenery::Cover::Water)
                return;
            double lowestM = drawnAt(at);
            const double centreM = lowestM;
            if (footM > 0.0)
                for (int step = 0; step < 8; ++step) {
                    const double angle = step * M_PI / 4.0;
                    lowestM = std::min(lowestM, drawnAt(at + QPointF(std::cos(angle), std::sin(angle)) * footM));
                }
            if (elevationM - lowestM > overM)
                wrong(what, at, QStringLiteral("%1 m over").arg(elevationM - lowestM, 0, 'f', 2));
            else if (centreM - elevationM > underM)
                wrong(what, at, QStringLiteral("%1 m under").arg(centreM - elevationM, 0, 'f', 2));
        };
        // A tuft or stone under a bank drawn over it (another leg of a
        // hairpin) is out of sight, not out of place.
        constexpr double kHiddenIsFine = 1e9;
        for (const RaceView::GpuTree &tree : view.gpuTrees())
            check(QStringLiteral("tree"), {tree.eastM, tree.northM}, tree.elevationM, 0.0, 0.3, 1.0);
        const QVector<RaceView::GpuGrass> &grass = view.gpuGrass();
        // Grass by the 2 m slices the verge is drawn in, between which it
        // runs straight: within a tuft's own sink (0.2 m) of it, and a little.
        for (qsizetype index = 0; index < grass.size(); index += 3)
            check(QStringLiteral("tuft"), {grass.at(index).eastM, grass.at(index).northM}, grass.at(index).elevationM, 0.3, 0.25, kHiddenIsFine);
        // A glasshouse stands level on a terrace, its walls reaching 2.6 m down the slope.
        constexpr int kGlasshouse = 38;
        constexpr double kTerraceM = 2.3;
        static constexpr int kFirstAloft = 95;   // balloons and paragliders
        auto offTheGround = [](const RaceView::GpuProp &prop) {
            constexpr int kWindowBox = 27;
            constexpr int kChimneySmoke = 87;
            const int kind = static_cast<int>(prop.kind);
            return kind >= kFirstAloft || kind == kWindowBox || kind == kChimneySmoke;
        };
        for (const RaceView::GpuProp &prop : view.gpuProps())
            if (!offTheGround(prop))
                check(QStringLiteral("prop %1").arg(static_cast<int>(prop.kind)), {prop.eastM, prop.northM}, prop.elevationM, 0.2,
                      static_cast<int>(prop.kind) == kGlasshouse ? kTerraceM : 0.25, kHiddenIsFine);
        // A fan's feet within a shoe's sole of the ground under them.
        // A fan's feet on the ground under them. The road's frames are
        // gathered from many spots, the highest kept, so only a fan sunk
        // deeper than that spread is out of place.
        for (const QVector3D &feet : view.fanFeet())
            check(QStringLiteral("fan"), {feet.x(), feet.y()}, feet.z(), 0.15, 0.25, 0.6);
        for (const RaceView::GpuAnimal &animal : view.gpuAnimals())
            check(QStringLiteral("animal"), {animal.eastM, animal.northM}, animal.elevationM, 0.0, 0.3, 0.5);
        for (const RaceView::GpuGrass &bird : view.gpuGroundBirds())
            check(QStringLiteral("ground bird"), {bird.eastM, bird.northM}, bird.elevationM, 0.1, 0.25, kHiddenIsFine);
        // A wall's foot in the ground all along its bottom edge. Buildings
        // and landmarks are drawn steeper than the map (kElevationScale).
        constexpr double kDrawnSteeper = 1.5;
        auto footInTheGround = [&](const QString &what, const QPointF &a, double aM, const QPointF &b, double bM) {
            constexpr int kSteps = 8;
            for (int step = 0; step <= kSteps; ++step) {
                const double share = static_cast<double>(step) / kSteps;
                const QPointF at = a + (b - a) * share;
                if (land->coverAt(at) == RaceScenery::Cover::Water)
                    continue;
                const double footM = aM + (bM - aM) * share;
                if (footM - drawnAt(at) > 0.1) {
                    wrong(what, at, QStringLiteral("%1 m over").arg(footM - drawnAt(at), 0, 'f', 2));
                    return;
                }
            }
        };
        const QVector<RaceView::GpuBuildingVertex> &walls = view.gpuBuildings();
        for (qsizetype index = 0; index + 2 < walls.size(); index += 3)
            for (int edge = 0; edge < 3; ++edge) {
                const RaceView::GpuBuildingVertex &a = walls.at(index + edge);
                const RaceView::GpuBuildingVertex &b = walls.at(index + (edge + 1) % 3);
                if (a.upM >= 0.0f || b.upM >= 0.0f || a.windows < -0.5f)
                    continue;
                footInTheGround(QStringLiteral("building wall"), {a.eastM, a.northM}, a.baseM + (a.upM - 1.0) / kDrawnSteeper,
                                {b.eastM, b.northM}, b.baseM + (b.upM - 1.0) / kDrawnSteeper);
            }
        const QVector<RaceView::GpuShapeVertex> &shapes = view.gpuLandmarks();
        for (qsizetype index = 0; index + 2 < shapes.size(); index += 3)
            for (int edge = 0; edge < 3; ++edge) {
                const RaceView::GpuShapeVertex &a = shapes.at(index + edge);
                const RaceView::GpuShapeVertex &b = shapes.at(index + (edge + 1) % 3);
                // Only a wall's foot: a terrace stepped down a cliff stands on its walls.
                if (a.upM > 0.05f || b.upM > 0.05f || a.ny > 0.5f)
                    continue;
                footInTheGround(QStringLiteral("landmark"), {a.eastM, a.northM}, a.baseM + a.upM / kDrawnSteeper,
                                {b.eastM, b.northM}, b.baseM + b.upM / kDrawnSteeper);
            }
        // What a village sets out keeps off the road.
        constexpr int kFirstVillageKind = 16;
        constexpr double kHalfRoadM = 4.0;
        QMultiHash<std::pair<int, int>, QPointF> road;   // by squares as wide as the half road
        auto squareOf = [](const QPointF &at) {
            return std::pair(static_cast<int>(std::floor(at.x() / kHalfRoadM)), static_cast<int>(std::floor(at.y() / kHalfRoadM)));
        };
        for (double alongM = 0.0; alongM < course->lapDistanceM(); alongM += 2.0)
            road.insert(squareOf(view.drawnRoadAt(alongM)), view.drawnRoadAt(alongM));
        constexpr int kHorseCarriage = 91;   // rides there
        for (const RaceView::GpuProp &prop : view.gpuProps())
            if (static_cast<int>(prop.kind) >= kFirstVillageKind && static_cast<int>(prop.kind) != kHorseCarriage && !offTheGround(prop))
                for (int square = 0; square < 9; ++square) {
                    const auto [column, row] = squareOf({prop.eastM, prop.northM});
                    for (const QPointF &at : road.values({column + square % 3 - 1, row + square / 3 - 1}))
                        if (QLineF(at, {prop.eastM, prop.northM}).length() < kHalfRoadM)
                            wrong(QStringLiteral("village prop on the road"), {prop.eastM, prop.northM}, QString());
                }
        // Nor any tuft on a face the ground's shading draws as rock: its
        // slope taken as the shading takes it, across a bench cell.
        constexpr double kCellM = RaceScenery::Surroundings::kBenchStepM;
        constexpr double kRockSlope = 0.9;
        for (const RaceView::GpuGrass &tuft : grass) {
            const QPointF at(tuft.eastM, tuft.northM);
            const double east = land->heightAt(at + QPointF(kCellM, 0.0)) - land->heightAt(at - QPointF(kCellM, 0.0));
            const double north = land->heightAt(at + QPointF(0.0, kCellM)) - land->heightAt(at - QPointF(0.0, kCellM));
            if (std::hypot(east, north) / (2.0 * kCellM) > kRockSlope)
                wrong(QStringLiteral("tuft on rock"), at, QString());
        }
        for (auto it = wrongByWhat.cbegin(); it != wrongByWhat.cend(); ++it)
            qInfo().noquote() << it.key() << it.value();
        for (const QString &example : examples)
            qInfo().noquote() << example;
        QVERIFY2(wrongByWhat.isEmpty(), qPrintable(QStringLiteral("%1 kinds off the ground").arg(wrongByWhat.size())));
    }
};

QTEST_MAIN(TestRacePerf)
#include "tst_race_perf.moc"
