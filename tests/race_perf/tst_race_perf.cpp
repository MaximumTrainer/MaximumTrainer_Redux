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
#include <algorithm>
#include <vector>

#include "powerzones.h"
#include "racebot.h"
#include "racecourse.h"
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
double spotPaintMs(const QString &courseId, double metresBeforeLine) {
    const auto course = RaceCourse::fromFile(QStringLiteral(":/courses/%1.json").arg(courseId));
    if (!course)
        return -1.0;
    constexpr double kRiderKg = 72.0;
    RaceSimulation race(*course, QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
    for (const RaceBot &bot : RaceBot::defaultField(42))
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
        QTest::newRow("milan town") << QStringLiteral("milan-sanremo") << 31000.0 << 0.90;
        QTest::newRow("milan above sanremo") << QStringLiteral("milan-sanremo") << 3250.0 << 0.85;
        QTest::newRow("mont-royal avenue du parc") << QStringLiteral("mont-royal") << 1560.0 << 0.55;
        QTest::newRow("ventoux") << QStringLiteral("mont-ventoux") << 17600.0 << 0.50;
        QTest::newRow("longchamp") << QStringLiteral("longchamp") << 29620.0 << 0.45;
        QTest::newRow("milan finish crowd") << QStringLiteral("milan-sanremo") << 250.0 << 0.95;   // fans have faces
    }

    void paintCost() {
        QFETCH(QString, courseId);
        QFETCH(double, metresBeforeLine);
        QFETCH(double, budget);
        // A busy runner can slow one sample: the better of two.
        double ratio = spotPaintMs(courseId, metresBeforeLine) / m_referenceMs;
        QVERIFY2(ratio > 0.0, "course not found");
        if (budget > 0.0 && ratio > budget)
            ratio = std::min(ratio, spotPaintMs(courseId, metresBeforeLine) / m_referenceMs);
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
};

QTEST_MAIN(TestRacePerf)
#include "tst_race_perf.moc"
