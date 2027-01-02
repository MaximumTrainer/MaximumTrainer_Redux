#include "raceview.h"

#include "countryflags.h"

#include "ridersettings.h"
#include "rowingphysics.h"

#include "apptheme.h"

#include "courserecords.h"
#include "powerzones.h"
#include "racecolours.h"
#include "racesimulation.h"
#include "setting_keys.h"
#include "workout.h"
#include "workoutprofile.h"
#ifdef MT_COURSE_GPU
#include "coursegpuview.h"
#endif

#include <QDateTime>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QtDebug>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QRandomGenerator>
#include <QLocale>
#include <QRegularExpression>
#include <QTime>
#include <QSettings>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

// emotes.png: the flexed arm, then the waving hand. Pictures, as not every system draws emoji alike.
void paintEmoticon(QPainter &painter, const QRectF &box, RacePose::Gesture gesture)
{
    static const QImage sheet = QImage(QStringLiteral(":/image/icon/emotes")).convertToFormat(QImage::Format_ARGB32_Premultiplied);
    constexpr int kSidePx = 128;
    painter.save();
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(box, sheet, QRectF(gesture == RacePose::Gesture::Wave ? kSidePx : 0, 0, kSidePx, kSidePx));
    painter.restore();
}

using RaceColours::kDraft;
using RaceColours::kGhost;
using RaceColours::kRideGhost;
using RaceColours::kRider;
using RaceColours::kRoad;
using RaceColours::kSprint;
using RaceColours::kYou;
const QColor kProgress = RaceColours::kDraft;
// The controls on the road: dark see-through chips with light glyphs (the
// close, settings and radio buttons); green with dark ink while on or pressed.
const QColor kControlFill(16, 18, 22, 190);
const QColor kControlGlyph(0xf0, 0xf0, 0xf0);
const QColor kControlInk(0x1d, 0x1d, 0x1d);

constexpr double kStandingsWidth = 250.0;
constexpr double kStandingsPlaceLeftPx = 8.0;
constexpr double kRowHeight = 30.0;
constexpr qint64 kMessageFadeMs = 600;
constexpr double kGapRowHeight = 20.0;   // a "..." row standing for riders left out
constexpr double kNowCardWidth = 600.0;
constexpr double kNowCardHeight = 172.0;
// How long a tapped gear or watts-lock button stays lit.
constexpr qint64 kGearFlashMs = 350;
constexpr qint64 kWattsLockFlashMs = 200;
// Time in zone and the gears under it, top right: one width.
constexpr double kProfileHeight = 78.0;
constexpr double kClimbHeadPx = 66.0;
constexpr double kSplitsHeadPx = 15.0;   // the climb table: its titles, a kilometre, and what is under the last
constexpr double kSplitRowPx = 20.0;
constexpr double kSplitsFootPx = 6.0;
constexpr double kProfileMinSegmentM = 100.0;
constexpr double kProfileBands = 80.0;
constexpr double kMetresPerDegreeLat = 110540.0;
constexpr double kMetresPerDegreeLonAtEquator = 111320.0;

// Up and back, the road's lap is out and back: each way is a leg of its own,
// with its own colour on the map, its own stretch of profile and its name.
double legDistanceM(const RaceCourse &course)
{
    return course.isUpAndBack() ? course.lapDistanceM() / 2.0 : course.lapDistanceM();
}

// Where a rider is on a point-to-point road, who may have ridden on past
// its end, round the turn and back down.
double alongRoad(const RaceCourse &course, double distanceM)
{
    return !course.isLoop() && distanceM > course.totalDistanceM() ? course.placeOnRoad(distanceM).alongM : distanceM;
}

// The ridden part of the mini map, a new colour each lap.
QColor lapColour(int lap)
{
    static const std::array<QColor, 5> colours = {QColor(0x4c, 0xc0, 0x8f), QColor(0x4e, 0xa3, 0xff),
                                                  QColor(0xc5, 0x8c, 0xff), QColor(0xff, 0xd3, 0x4d),
                                                  QColor(0xff, 0x7a, 0xa8)};
    return colours.at(static_cast<std::size_t>(std::max(0, lap - 1)) % colours.size());
}

QString raceClock(double seconds)
{
    const int total = static_cast<int>(std::lround(std::abs(seconds)));
    const int hours = total / 3600;
    const int minutes = (total / 60) % 60;
    const int secs = total % 60;
    if (hours > 0)
        return QStringLiteral("%1:%2:%3").arg(hours).arg(minutes, 2, 10, QLatin1Char('0')).arg(secs, 2, 10, QLatin1Char('0'));
    return QStringLiteral("%1:%2").arg(minutes).arg(secs, 2, 10, QLatin1Char('0'));
}

// Under a minute apart in seconds ("+38 s"), with the tenths under 10 s so
// a close finish is never "0 s"; a minute or more as minutes ("+1:06").
QString gapText(double seconds)
{
    const double apart = std::abs(seconds);
    if (apart < 0.05)
        return QStringLiteral("0.0 s");
    const QString sign = seconds < 0 ? QStringLiteral("−") : QStringLiteral("+");
    if (apart < 10.0)
        return sign + QStringLiteral("%1 s").arg(apart, 0, 'f', 1);
    if (std::lround(apart) < 60)
        return sign + QStringLiteral("%1 s").arg(std::lround(apart));
    return sign + raceClock(seconds);
}

QString ordinal(int position)
{
    const int lastTwo = position % 100;
    if (lastTwo >= 11 && lastTwo <= 13)
        return QStringLiteral("%1th").arg(position);
    switch (position % 10) {
    case 1: return QStringLiteral("%1st").arg(position);
    case 2: return QStringLiteral("%1nd").arg(position);
    case 3: return QStringLiteral("%1rd").arg(position);
    default: return QStringLiteral("%1th").arg(position);
    }
}

} // namespace

QString RaceView::clockText(double seconds)
{
    return raceClock(seconds);
}

QString RaceView::gapText(double seconds)
{
    return ::gapText(seconds);
}

void RaceView::showClimbResult(const QString &climbName, double seconds, std::optional<double> previousBest)
{
    m_climbResult = ClimbResult{climbName, seconds, previousBest, QDateTime::currentMSecsSinceEpoch()};
    update();
}

void RaceView::setFinishBest(std::optional<double> previousBest)
{
    m_finishCompared = true;
    m_finishPreviousBest = previousBest;
    update();
}

// The cards and panels over the GPU-drawn road (which is a child widget, so
// it would cover anything RaceView painted itself).
class RaceOverlay : public QWidget
{
public:
    explicit RaceOverlay(RaceView *view) : QWidget(view), m_view(view)
    {
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (m_view->overlayOnGpu())
            m_view->paintOverlayToGpu();   // nothing here: the widget stays clear
        else
            m_view->paintTimed(this);
    }

private:
    RaceView *m_view;
};

RaceView::RaceView(const RaceSimulation *race, QWidget *parent)
    : QWidget(parent), m_race(race)
{
    setObjectName(QStringLiteral("raceView"));
    m_weatherChoice = AppSettings::read(QSettings(), SettingKeys::Courses::Weather);
    const QString forcedCamera = qEnvironmentVariable("MT_PREVIEW_CAMERA");
    m_camera = RaceCamera::fromKey(forcedCamera.isEmpty() ? AppSettings::read(QSettings(), SettingKeys::Courses::Camera) : forcedCamera);
    if (!RaceCamera::offered(m_camera, race->course().onWater()))
        m_camera = RaceCamera::View::Behind;
    m_yourShape = RiderSettings::yourShape();
    if (!qEnvironmentVariableIsSet("MT_RACE_VIDEO_FPS"))   // a video twice over shows the same
        m_trailStart = QRandomGenerator::global()->generateDouble();
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumSize(560, 320);
    setMouseTracking(true);   // the top bar's buttons wake up when the mouse moves
    // One look in either theme: the panels sit on the scenery, not on the window.
    setPalette(AppTheme::darkPalette());
    m_wattsLockRepeat.setSingleShot(true);
    connect(&m_wattsLockRepeat, &QTimer::timeout, this, &RaceView::repeatWattsLockNudge);

    const QVector<RaceCourse::Point> &points = m_race->course().points();
    const double originLat = points.constFirst().latitude;
    const double originLon = points.constFirst().longitude;
    const double lonScale = kMetresPerDegreeLonAtEquator * std::cos(qDegreesToRadians(originLat));
    m_projected.reserve(points.size());
    for (const RaceCourse::Point &point : points) {
        const QPointF projected((point.longitude - originLon) * lonScale,
                                (point.latitude - originLat) * kMetresPerDegreeLat);
        m_projected.append(projected);
        m_projectedBounds = m_projectedBounds.isNull() ? QRectF(projected, QSizeF(0.001, 0.001))
                                                       : m_projectedBounds.united(QRectF(projected, QSizeF(0.001, 0.001)));
    }
    // Nothing grows on the road past the end either.
    QVector<QPointF> onward;
    for (const RaceCourse::Point &point : m_race->course().onward())
        onward.append(QPointF((point.longitude - originLon) * lonScale, (point.latitude - originLat) * kMetresPerDegreeLat));
    if (!onward.isEmpty()) {
        const qsizetype end = m_race->course().isUpAndBack() ? m_projected.size() / 2 + 1 : m_projected.size();
        const QVector<QPointF> back = m_projected.mid(end);
        m_projected = m_projected.first(end) + onward;
        if (!back.isEmpty()) {   // there and back, so no line is drawn across the map
            std::reverse(onward.begin(), onward.end());
            m_projected += onward + back;
        }
    }
    buildProjectTable();
}

bool RaceView::gpuWanted()
{
#ifdef MT_COURSE_GPU
    bool given = false;
    const int asked = qEnvironmentVariableIntValue("MT_COURSE_GPU", &given);
    if (given)
        return asked == 1;
#ifdef Q_OS_WASM
    return false;
#else
    // Headless test runs have no graphics card to draw with.
    const QString platform = QGuiApplication::platformName();
    return platform != QLatin1String("offscreen") && platform != QLatin1String("minimal");
#endif
#else
    return false;
#endif
}

namespace {
bool s_assumeRoadDrawn = false;
} // namespace

void RaceView::assumeRoadDrawnForTesting(bool drawn)
{
    s_assumeRoadDrawn = drawn;
}

bool RaceView::drawsRoad() const
{
    if (s_assumeRoadDrawn)
        return true;
    return gpuWanted() && !m_gpuFailed && m_race->course().surroundings();
}

QString RaceView::roadUnavailableReason() const
{
    if (m_gpuFailed)
        return m_gpuFailReason;
    if (!m_race->course().surroundings())
        return tr("this course has no 3D scenery");
    if (gpuWanted())
        return QString();
#ifndef MT_COURSE_GPU
    return tr("this version cannot draw courses");
#else
    bool given = false;
    if (qEnvironmentVariableIntValue("MT_COURSE_GPU", &given) != 1 && given)
        return tr("the 3D view is turned off (MT_COURSE_GPU=0)");
#ifdef Q_OS_WASM
    return tr("courses are not drawn in the browser");
#else
    return tr("there is no display to draw on");
#endif
#endif
}

RaceView::~RaceView()
{
    // The 3D view may still be building the world from this view's caches on another thread: it waits for that first.
    delete m_gpuView;
}

void RaceView::setCourseLoading(bool loading)
{
    m_sceneLoading = loading;
    m_framesWhenLoaded = gpuFrames();
    showLoading(m_sceneLoading || m_joining);
}

bool RaceView::readyToJoin() const
{
    constexpr quint64 kWarmFrames = 5;
    return !m_sceneLoading && (!m_gpuView || gpuFrames() >= m_framesWhenLoaded + kWarmFrames);
}

void RaceView::setJoining(bool joining)
{
    m_joining = joining;
    showLoading(m_sceneLoading || m_joining);
}

void RaceView::showLoading(bool loading)
{
    if (loading == m_courseLoading)
        return;
    m_courseLoading = loading;
    if (loading) {
        m_loadingClock.start();
        m_loadedPercent = 0;
        m_shownLoadedPercent = 0.0;
        m_firstLoadingLine = QRandomGenerator::global()->bounded(static_cast<int>(loadingLines(m_race->course().onWater()).size()));
        if (!m_loadingTicks) {
            m_loadingTicks = new QTimer(this);
            m_loadingTicks->setInterval(30);
            connect(m_loadingTicks, &QTimer::timeout, this, [this]() {
                constexpr double kGlideShare = 0.2;
                m_shownLoadedPercent += (loadedPercent() - m_shownLoadedPercent) * kGlideShare;
                update();
                if (m_overlay)
                    m_overlay->update();
            });
        }
        m_loadingTicks->start();
    } else if (m_loadingTicks) {
        m_loadingTicks->stop();
    }
    update();
}

void RaceView::noteLoaded(int percent) const
{
    int before = m_loadedPercent.load(std::memory_order_relaxed);
    while (before < percent && !m_loadedPercent.compare_exchange_weak(before, percent, std::memory_order_relaxed)) {
    }
}

QStringList RaceView::loadingLines(bool onWater)
{
    if (onWater)
        return {tr("Smoothing out the water"), tr("Shooing the ducks out of your lane"), tr("Lining up the buoys"),
                tr("Waking up the cox"), tr("Greasing the seat rails"), tr("Asking the wind to sit this one out"),
                tr("Bailing out the boat"), tr("Checking which way is backwards")};
    return {tr("Pumping up the tyres"), tr("Planting the trees"), tr("Chalking the start line"),
            tr("Moving the sheep off the road"), tr("Sweeping the gravel out of the corners"), tr("Filling the bottles"),
            tr("Hiding the headwind"), tr("Handing out the cowbells"), tr("Looking for the other sock"),
            tr("Oiling the chain"), tr("Teaching the birds to fly"), tr("Making the climbs a little steeper"),
            tr("Mowing the verges"), tr("Pinning on your number"), tr("Eating one last banana"),
            tr("Pretending it's a recovery ride")};
}

QString RaceView::loadingLine(bool onWater, int first, qint64 elapsedMs)
{
    constexpr qint64 kLineMs = 2000;
    const QStringList lines = loadingLines(onWater);
    return lines.at((first + elapsedMs / kLineMs) % lines.size());
}

void RaceView::nextFrame()
{
    if (overlayOnGpu()) {
        if (m_overlayOnGpu) {
            paintOverlayToGpu();
        } else {
            m_overlayOnGpu = true;
            m_overlay->update();   // clears the cards it last painted, and hands them to the 3D view
        }
    } else {
        m_overlayOnGpu = false;
        update();
    }
    if (m_gpuView)
        m_gpuView->update();
}

bool RaceView::overlayOnGpu() const
{
#ifdef MT_COURSE_GPU
    if (const auto *gpu = static_cast<const CourseGpuView *>(m_gpuView))
        return m_overlay && !m_courseLoading && gpu->drawsOverlay();
#endif
    return false;
}

void RaceView::paintOverlayToGpu()
{
#ifdef MT_COURSE_GPU
    auto *gpu = static_cast<CourseGpuView *>(m_gpuView);
    if (!gpu)
        return;
    const qreal pixelRatio = devicePixelRatioF();
    const QSize pixels = (QSizeF(size()) * pixelRatio).toSize();
    OverlayImage &overlay = m_overlayImages.at(m_overlayImageNext);
    m_overlayImageNext = 1 - m_overlayImageNext;
    if (overlay.image.size() != pixels) {
        overlay.image = QImage(pixels, QImage::Format_RGBA8888_Premultiplied);
        overlay.image.setDevicePixelRatio(pixelRatio);
        overlay.image.fill(Qt::transparent);
    } else {
        for (const QRect &part : overlay.painted)
            for (int y = part.top(); y <= part.bottom(); ++y)
                std::memset(overlay.image.scanLine(y) + static_cast<qsizetype>(part.left()) * 4, 0, static_cast<std::size_t>(part.width()) * 4);
    }
    paintTimed(&overlay.image);
    overlay.painted = gpu->setOverlay(overlay.image);
    gpu->update();
#endif
}

void RaceView::leaveGpu(const QString &why)
{
    if (!m_gpuView)
        return;
    qWarning().noquote() << QStringLiteral("Course view not drawn: %1").arg(why);
    m_gpuFailed = true;
    m_gpuFailReason = why;
    emit roadUnavailable(why);
    m_gpuView->hide();
    m_gpuView->deleteLater();
    m_gpuView = nullptr;
    m_overlay->hide();
    m_overlay->deleteLater();
    m_overlay = nullptr;
    setCourseLoading(false);
    update();
}

void RaceView::prepareWindowForGpu(QWidget *window)
{
#ifdef MT_COURSE_GPU
    if (!gpuWanted())
        return;
    auto *placeholder = new QRhiWidget(window);
    placeholder->setObjectName(QStringLiteral("gpuWindowPlaceholder"));
    placeholder->setFixedSize(0, 0);
    placeholder->hide();
#else
    Q_UNUSED(window);
#endif
}

void RaceView::prepareGpu()
{
#ifdef MT_COURSE_GPU
    if (m_gpuView || m_gpuFailed || !gpuWanted() || !m_race->course().surroundings())
        return;
    auto *gpuView = new CourseGpuView(this);
    m_gpuView = gpuView;
    m_gpuView->setAttribute(Qt::WA_TransparentForMouseEvents);
    connect(gpuView, &QRhiWidget::renderFailed, this,
            [this]() { leaveGpu(QStringLiteral("the graphics card cannot draw it")); });
    m_overlay = new RaceOverlay(this);
    m_gpuView->setGeometry(mapRect().toAlignedRect());
    m_overlay->setGeometry(rect());
    m_gpuView->show();
    setCourseLoading(true);
    m_overlay->show();
    // The sensor chips stay on top.
    for (QWidget *child : findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
        if (child != m_gpuView && child != m_overlay)
            child->raise();
#endif
}

void RaceView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // A view shown on its own (not prepared in a window before it opened)
    // gets its GPU view now. Never before it is shown: a view rendered
    // without a window (a test, a screenshot) has no road view.
    prepareGpu();
}

void RaceView::rideOn()
{
    m_finishPreviousBest.reset();
    m_climbResult.reset();
    m_climbSplits.clear();
    m_displayOrder.clear();
    // The race's road ended at the line; this one comes back down it.
    buildProjectTable();
    layVergesBackDown();
    setWorkoutMode(true);
}

void RaceView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_gpuView) {
        m_gpuView->setGeometry(mapRect().toAlignedRect());
        m_overlay->setGeometry(rect());
    }
    update();
}

QColor RaceView::gradeColor(double grade) const
{
    return RaceColours::grade(grade);
}

QPointF RaceView::routeAt(double raceDistanceM) const
{
    const RaceCourse &course = m_race->course();
    const RaceCourse::Point &origin = course.points().constFirst();
    const double lonScale = kMetresPerDegreeLonAtEquator * std::cos(qDegreesToRadians(origin.latitude));
    auto onMap = [&](const RaceCourse::Point &point) {
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * kMetresPerDegreeLat);
    };
    // Riders line up behind the start: on a loop that is the end of the lap,
    // otherwise (and up and back, whose lap ends on the same road the other
    // way) the road runs on straight back from the line.
    const bool leadIn = !course.isLoop() || course.isUpAndBack();
    constexpr double kLeadDirectionM = 30.0;
    if (raceDistanceM < 0.0 && leadIn) {
        const QPointF leadDirection = onMap(course.pointAt(kLeadDirectionM));
        const double leadLength = std::hypot(leadDirection.x(), leadDirection.y());
        return leadLength > 0.01 ? leadDirection * (raceDistanceM / leadLength) : QPointF();
    }
    const double lastDistance = course.isLoop() ? std::numeric_limits<double>::max() : course.totalDistanceM();
    if (raceDistanceM > lastDistance && !course.onward().isEmpty())
        return onMap(course.onwardAt(raceDistanceM - lastDistance));
    return onMap(course.pointAt(std::min(raceDistanceM, lastDistance)));
}

// The course is points every 20 m, so a turn is one sharp corner: the road is
// drawn on a line averaged over 28 m, which rounds a square corner into a
// curve like a real junction's. The lead-in is part of the same line, so
// nothing jumps at the start.
constexpr int kSmoothSteps = 7;
constexpr double kSmoothStepM = 2.0;
// project() is read millions of times while the scenery is set out: kept in a
// table every eighth of a metre (a whole number of them a smoothing step, so each
// entry is the exact line), read between entries in a straight line.
constexpr double kProjectStepM = 0.125;
constexpr auto kProjectCellsAStep = static_cast<qsizetype>(kSmoothStepM / kProjectStepM);

QPointF RaceView::projectExact(double raceDistanceM) const
{
    QPointF sum;
    double weights = 0.0;
    for (int step = -kSmoothSteps; step <= kSmoothSteps; ++step) {
        const double weight = kSmoothSteps + 1 - std::abs(step);
        sum += routeAt(raceDistanceM + step * kSmoothStepM) * weight;
        weights += weight;
    }
    return sum / weights;
}

RaceView::StraightOn RaceView::straightOn(double raceDistanceM, double fromM) const
{
    const RaceCourse &course = m_race->course();
    if (course.onward().isEmpty())
        return {project(raceDistanceM), course.elevationAt(raceDistanceM), false};
    const double legM = course.isUpAndBack() ? course.lapDistanceM() / 2.0 : course.totalDistanceM();
    const int leg = course.isUpAndBack() ? static_cast<int>(std::max(0.0, std::floor(fromM / legM))) : 0;
    const double legFromM = leg * legM;
    const double legToM = legFromM + legM;
    const bool backDown = leg % 2 == 1;
    const RaceCourse::Point &origin = course.points().constFirst();
    const double lonScale = kMetresPerDegreeLonAtEquator * std::cos(qDegreesToRadians(origin.latitude));
    // How far past the far end, if it is: ahead on the way there, behind you on the way back.
    auto pastTheEndM = [&](double distanceM) { return backDown ? legFromM - distanceM : distanceM - legToM; };
    auto lineAt = [&](double distanceM) {
        const double pastM = pastTheEndM(distanceM);
        if (pastM > 0.0) {
            const RaceCourse::Point point = course.onwardAt(pastM);
            return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * kMetresPerDegreeLat);
        }
        const double pastStartM = backDown ? distanceM - legToM : legFromM - distanceM;
        return routeAt(leg > 0 && pastStartM > 0.0 ? -pastStartM : distanceM);
    };
    StraightOn on;
    const double pastM = pastTheEndM(raceDistanceM);
    on.onward = pastM > 0.0;
    on.elevationM = on.onward ? course.onwardAt(pastM).elevationM : course.elevationAt(std::clamp(raceDistanceM, leg > 0 ? legFromM : raceDistanceM, legToM));
    // Smoothed as project() is; away from the ends, it is project()'s line.
    constexpr double kReachM = kSmoothSteps * kSmoothStepM;
    if (raceDistanceM > legFromM + kReachM && raceDistanceM < legToM - kReachM) {
        on.ground = project(raceDistanceM);
        return on;
    }
    double weights = 0.0;
    for (int step = -kSmoothSteps; step <= kSmoothSteps; ++step) {
        const double weight = kSmoothSteps + 1 - std::abs(step);
        on.ground += lineAt(raceDistanceM + step * kSmoothStepM) * weight;
        weights += weight;
    }
    on.ground /= weights;
    return on;
}

std::optional<RaceView::TurningRound> RaceView::turningRound(double raceDistanceM, double lateralM) const
{
    const RaceCourse &course = m_race->course();
    constexpr double kFromM = 30.0;     // the line's folding reaches this far from the end, seen 12 m ahead
    constexpr double kUntilM = 70.0;    // past the end: the few metres ridden on are caught up over these
    constexpr double kRadiusM = 2.6;    // from one side of the road to the other
    constexpr double kTurnM = kRadiusM * 3.14159265358979323846;   // from the end itself, so past the finish line
    if (!course.isUpAndBack() || course.onward().isEmpty())
        return std::nullopt;
    const double legM = course.lapDistanceM() / 2.0;
    const double ends = std::round(raceDistanceM / legM);
    const double endM = ends * legM;
    const double fromEndM = raceDistanceM - endM;
    if (ends < 1.0 || fromEndM < -kFromM || fromEndM > kUntilM)
        return std::nullopt;
    // On the road as it comes to the end: how far along it, and how far to its right.
    const double cameFromM = endM - 1.0;
    auto wayAt = [&](double pastM) {
        if (pastM > 0.0 && pastM < kTurnM)
            return QPointF(kRadiusM * std::sin(pastM / kRadiusM), kRadiusM * std::cos(pastM / kRadiusM));
        const double straightM = pastM <= 0.0 ? -pastM : pastM - kTurnM;
        const double share = std::min(1.0, straightM / (kFromM - kTurnM));
        const double ownSideM = kRadiusM + (lateralM - kRadiusM) * share * share * (3.0 - 2.0 * share);
        return pastM <= 0.0 ? QPointF(pastM, ownSideM) : QPointF(-straightM * kUntilM / (kUntilM - kTurnM), -ownSideM);
    };
    auto rightAt = [&](double pastM) {
        const QPointF way = straightOn(endM + pastM + 1.0, cameFromM).ground - straightOn(endM + pastM - 1.0, cameFromM).ground;
        return QPointF(way.y(), -way.x()) / std::max(1e-6, std::hypot(way.x(), way.y()));
    };
    auto groundAt = [&](double pastM) {
        const QPointF place = wayAt(pastM);
        return straightOn(endM + place.x(), cameFromM).ground + rightAt(place.x()) * place.y();
    };
    auto pointingAt = [&](double pastM) {
        const QPointF way = groundAt(pastM + 0.4) - groundAt(pastM - 0.4);
        return way / std::max(1e-6, std::hypot(way.x(), way.y()));
    };
    TurningRound turning;
    const StraightOn middle = straightOn(endM + wayAt(fromEndM).x(), cameFromM);
    turning.middle = middle.ground;
    turning.elevationM = middle.elevationM;
    turning.ground = groundAt(fromEndM);
    turning.along = pointingAt(fromEndM);
    constexpr double kLeansInM = 2.0;   // over this far either side, so the lean comes and goes smoothly
    const QPointF before = pointingAt(fromEndM - kLeansInM);
    const QPointF after = pointingAt(fromEndM + kLeansInM);
    turning.turnLeftPerM = std::atan2(before.x() * after.y() - before.y() * after.x(), QPointF::dotProduct(before, after)) / (2.0 * kLeansInM);
    turning.inTheTurn = fromEndM > -4.0 && fromEndM < kTurnM + 4.0;
    return turning;
}

void RaceView::buildProjectTable()
{
    const RaceCourse &course = m_race->course();
    constexpr double kMarginM = 40.0;
    m_projectFromM = -RaceCourse::kRoadBehindStartM - kMarginM;
    const double toM = (course.isLoop() ? course.lapDistanceM() : course.totalDistanceM()) + kMarginM;
    const auto cells = static_cast<qsizetype>(std::ceil((toM - m_projectFromM) / kProjectStepM)) + 1;
    const qsizetype reach = kSmoothSteps * kProjectCellsAStep;
    QVector<QPointF> route(cells + 2 * reach);
    for (qsizetype cell = 0; cell < route.size(); ++cell)
        route[cell] = routeAt(m_projectFromM + static_cast<double>(cell - reach) * kProjectStepM);
    m_projectTable.resize(cells);
    for (qsizetype cell = 0; cell < cells; ++cell) {
        QPointF sum;
        double weights = 0.0;
        for (int step = -kSmoothSteps; step <= kSmoothSteps; ++step) {
            const double weight = kSmoothSteps + 1 - std::abs(step);
            sum += route.at(cell + reach + step * kProjectCellsAStep) * weight;
            weights += weight;
        }
        m_projectTable[cell] = sum / weights;
    }
}

QPointF RaceView::project(double raceDistanceM) const
{
    const RaceCourse &course = m_race->course();
    double distanceM = raceDistanceM;
    // A loop's line is the same every lap (but an up-and-back's lead-in).
    if (course.isLoop() && !course.isUpAndBack() && distanceM >= course.lapDistanceM())
        distanceM = std::fmod(distanceM, course.lapDistanceM());
    const double cell = (distanceM - m_projectFromM) / kProjectStepM;
    if (cell >= 0.0 && cell < static_cast<double>(m_projectTable.size() - 1)) {
        const auto first = static_cast<qsizetype>(cell);
        const double t = cell - static_cast<double>(first);
        const QPointF &a = m_projectTable.at(first);
        return a + (m_projectTable.at(first + 1) - a) * t;
    }
    return projectExact(distanceM);
}

QPointF RaceView::routePoint(double raceDistanceM, const QRectF &area, const QRectF &bounds, double margin) const
{
    const QPointF projected = project(raceDistanceM);
    const double scale = std::min((area.width() - 2 * margin) / bounds.width(),
                                  (area.height() - 2 * margin) / bounds.height());
    const QPointF centre = area.center();
    const QPointF boundsCentre = bounds.center();
    return {centre.x() + (projected.x() - boundsCentre.x()) * scale,
            centre.y() - (projected.y() - boundsCentre.y()) * scale};
}

void RaceView::paintEvent(QPaintEvent *)
{
    if (m_overlay)
        return;
    paintTimed(this);
}

quint64 RaceView::gpuFrames() const
{
#ifdef MT_COURSE_GPU
    if (const auto *gpu = static_cast<const CourseGpuView *>(m_gpuView))
        return gpu->frames();
#endif
    return 0;
}

double RaceView::gpuSceneMs() const
{
#ifdef MT_COURSE_GPU
    if (const auto *gpu = static_cast<const CourseGpuView *>(m_gpuView))
        return gpu->sceneMs();
#endif
    return 0.0;
}

double RaceView::gpuHandOverMs() const
{
#ifdef MT_COURSE_GPU
    if (const auto *gpu = static_cast<const CourseGpuView *>(m_gpuView))
        return gpu->handOverMs();
#endif
    return 0.0;
}

double RaceView::gpuRecordMs() const
{
#ifdef MT_COURSE_GPU
    if (const auto *gpu = static_cast<const CourseGpuView *>(m_gpuView))
        return gpu->recordMs();
#endif
    return 0.0;
}

double RaceView::gpuDrawMs() const
{
#ifdef MT_COURSE_GPU
    if (const auto *gpu = static_cast<const CourseGpuView *>(m_gpuView))
        return gpu->drawMs();
#endif
    return 0.0;
}

QRectF RaceView::mapRect() const
{
    // The road fills the window; everything else floats over it.
    return rect();
}

void RaceView::paintTimed(QPaintDevice *device)
{
    QElapsedTimer paintTimer;
    paintTimer.start();
    paintScene(device);
    const double paintMs = static_cast<double>(paintTimer.nsecsElapsed()) / 1.0e6;
    m_recentPaintMs = m_paintFrames == 0 && m_recentPaintMs == 0.0 ? paintMs : m_recentPaintMs * 0.95 + paintMs * 0.05;
    ++m_paintFrames;
    m_paintTotalMs += paintMs;
    m_paintWorstMs = std::max(m_paintWorstMs, paintMs);
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (m_paintStatsSinceMs == 0)
        m_paintStatsSinceMs = nowMs;
    if (nowMs - m_paintStatsSinceMs >= 60000) {
        qInfo().noquote() << QStringLiteral("Course view: %1 frames in %2 s, paint %3 ms average, %4 ms worst, %5x%6")
                                 .arg(m_paintFrames).arg((nowMs - m_paintStatsSinceMs) / 1000)
                                 .arg(m_paintTotalMs / m_paintFrames, 0, 'f', 1).arg(m_paintWorstMs, 0, 'f', 1)
                                 .arg(width()).arg(height());
        if (m_gpuView)
            qInfo().noquote() << QStringLiteral("Course view on the GPU: %1 ms to build the scene, %2 ms to hand it over")
                                     .arg(gpuSceneMs(), 0, 'f', 2).arg(gpuHandOverMs(), 0, 'f', 2);
        m_paintStatsSinceMs = nowMs;
        m_paintFrames = 0;
        m_paintTotalMs = 0.0;
        m_paintWorstMs = 0.0;
    }
}

void RaceView::paintScene(QPaintDevice *device)
{
    QPainter painter(device);
    painter.setRenderHint(QPainter::Antialiasing);
    if (m_gpuView) {
        // The road view shows through from the GPU underneath.
        QRegion around(rect());
        around -= mapRect().toAlignedRect();
        for (const QRect &part : around)
            painter.fillRect(part, palette().color(QPalette::Window));
    } else {
        painter.fillRect(rect(), palette().color(QPalette::Window));
    }

    updateDisplayOrder();

    const QRectF map = rect();

    paintRoad(painter, map);   // its course card ends with the progress panel
    paintEmoticons(painter);   // under the cards
    paintSpeeches(painter, map);
    paintShiftCallouts(painter, map);
    easeDashSaving();
    paintNowPanelCached(painter, map);
    if (m_workoutMode && m_workout) {
        paintWorkoutCard(painter, map);
        paintIntervalSummary(painter, map);
        paintCue(painter, map);
    }
    paintTimeWarp(painter, map);
    paintClimbCard(painter, map);
    if (m_topBarShown)
        paintTopBar(painter, map);
    if (m_groupCard.shown)
        paintCardCached(painter, m_standingsCard, standingsRect(map), [&](QPainter &card) { paintGroupCard(card, map); });
    else if (m_race->riders().size() > 1)
        paintCardCached(painter, m_standingsCard, standingsRect(map), [&](QPainter &card) { paintStandings(card, map); });
    if (m_race->youFinished() && !m_workoutMode)
        paintFinish(painter, map);
    else if (!m_message.isEmpty())
        paintMessage(painter, map);
    paintNotice(painter, map);
}

void RaceView::setMessage(const QString &message)
{
    if (message == m_message)
        return;
    m_message = message;
    update();
}

void RaceView::paintMessage(QPainter &painter, const QRectF &area) const
{
    QFont big = font();
    big.setBold(true);
    big.setPointSizeF(font().pointSizeF() * 1.4);
    painter.setFont(big);
    const QFontMetricsF metrics(big);
    const double width = std::min(area.width() - 40, metrics.horizontalAdvance(m_message) + 48);
    // Low on the map, clear of the panels and of you at the start line.
    const QRectF box(area.center().x() - width / 2, area.bottom() - 84, width, 60);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 170));
    painter.drawRoundedRect(box, 10, 10);
    painter.setPen(Qt::white);
    painter.drawText(box, Qt::AlignCenter | Qt::TextWordWrap, m_message);
    painter.setFont(font());
}

void RaceView::paintProgressPanel(QPainter &painter, const QRectF &mapArea) const
{
    // The top of the course card (paintOverview() draws the card and its
    // map): the course and how much of it is done, then the distance.
    const RaceCourse &course = m_race->course();
    const double done = std::clamp(m_race->you().distanceM, 0.0, course.totalDistanceM());
    const double share = done / course.totalDistanceM();
    const QRectF panel = progressPanelRect(mapArea);
    // The card is always dark (it sits on the scenery in either theme).
    const QColor text(0xe8, 0xec, 0xf1);
    const QColor quiet(0x9a, 0xa4, 0xb1);

    QFont nameFont = font();
    nameFont.setBold(true);
    const QRectF nameRow(panel.left() + 12, panel.top() + 8, panel.width() - 24, 20);
    QString right;
    QColor rightColour = text;
    if (m_workoutMode) {
        // An endless road: the lap on a loop, no share of a finish (nothing
        // on a road ridden up and back).
        const int leg = static_cast<int>(done / legDistanceM(course)) + 1;
        if (!course.isUpAndBack())
            right = tr("Lap %1").arg(leg);
        rightColour = lapColour(leg);
    } else {
        right = QStringLiteral("%1 %").arg(qRound(share * 100));
        if (course.isLoop()) {
            const int lap = std::min(course.laps(), static_cast<int>(done / course.lapDistanceM()) + 1);
            right = tr("Lap %1/%2 \u00b7 %3").arg(lap).arg(course.laps()).arg(right);
        }
    }
    painter.setFont(nameFont);
    const double rightWidth = QFontMetricsF(nameFont).horizontalAdvance(right);
    painter.setPen(rightColour);
    painter.drawText(nameRow, Qt::AlignRight | Qt::AlignVCenter, right);
    painter.setPen(text);
    painter.drawText(nameRow, Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(nameFont).elidedText(course.name(), Qt::ElideRight,
                                                       static_cast<int>(nameRow.width() - rightWidth - 10)));

    double rowTop = nameRow.bottom() + 6;
    if (!m_workoutMode) {
        const QRectF bar(panel.left() + 12, rowTop, panel.width() - 24, 7);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(255, 255, 255, 40));
        painter.drawRoundedRect(bar, 3.5, 3.5);
        painter.setBrush(kProgress);
        painter.drawRoundedRect(QRectF(bar.left(), bar.top(), bar.width() * share, bar.height()), 3.5, 3.5);
        rowTop = bar.bottom() + 3;
    }

    painter.setFont(font());
    painter.setPen(quiet);
    const QRectF bottomRow(panel.left() + 12, rowTop, panel.width() - 24, 18);
    painter.drawText(bottomRow, Qt::AlignLeft | Qt::AlignVCenter,
                     m_workoutMode ? tr("%1 km").arg(done / 1000.0, 0, 'f', 1)
                                   : tr("%1 / %2 km").arg(done / 1000.0, 0, 'f', 1).arg(course.totalDistanceM() / 1000.0, 0, 'f', 1));
    if (const std::optional<double> behind = m_race->bestRideGapSec(); behind && m_race->elapsedSec() > 0.0) {
        const QString gap = gapText(*behind);
        QFont gapFont = font();
        gapFont.setBold(true);
        painter.setFont(gapFont);
        painter.setPen(*behind > 0.5 ? kSprint : kDraft);
        painter.drawText(bottomRow, Qt::AlignRight | Qt::AlignVCenter, gap);
        painter.setFont(font());
        painter.setPen(m_race->isTimeTrial() ? kRideGhost : kGhost);
        const double gapWidth = QFontMetricsF(gapFont).horizontalAdvance(gap);
        painter.drawText(bottomRow.adjusted(0, 0, -gapWidth - 6, 0), Qt::AlignRight | Qt::AlignVCenter, tr("Your best"));
    }
}

QRectF RaceView::progressPanelRect(const QRectF &mapArea) const
{
    const double top = mapArea.top() + (m_topBarShown ? 52.0 : 12.0);
    return {mapArea.left() + 12, top, 260, m_workoutMode ? 54.0 : 64.0};
}

void RaceView::updateDisplayOrder()
{
    // Bots in a bunch are centimetres apart and would swap places every frame,
    // so a bot only passes another bot once clearly ahead (kPassMarginM). Your
    // own place is always the real one: the wheel you follow ranks ahead of you.
    constexpr double kPassMarginM = 2.0;
    const QVector<RaceSimulation::Rider> &riders = m_race->riders();
    if (m_displayOrder.size() != riders.size())
        m_displayOrder = m_race->standings();
    auto passes = [&](int behind, int ahead) {
        const RaceSimulation::Rider &b = riders.at(behind);
        const RaceSimulation::Rider &a = riders.at(ahead);
        if (b.finishTimeSec && a.finishTimeSec)
            return *b.finishTimeSec < *a.finishTimeSec;
        if (b.finishTimeSec || a.finishTimeSec)
            return b.finishTimeSec.has_value();
        return b.distanceM > a.distanceM + kPassMarginM;
    };
    m_displayOrder.removeOne(0);
    for (int pass = 0; pass < m_displayOrder.size(); ++pass) {
        bool swapped = false;
        for (int place = 0; place + 1 < m_displayOrder.size(); ++place)
            if (passes(m_displayOrder.at(place + 1), m_displayOrder.at(place))) {
                std::swap(m_displayOrder[place], m_displayOrder[place + 1]);
                swapped = true;
            }
        if (!swapped)
            break;
    }

    const QVector<int> standings = m_race->standings();
    const qsizetype yourPlace = standings.indexOf(0);
    std::stable_partition(m_displayOrder.begin(), m_displayOrder.end(),
                          [&](int bot) { return standings.indexOf(bot) < yourPlace; });
    m_displayOrder.insert(yourPlace, 0);
}

double RaceView::laneStepSec() const
{
    const double now = m_race->elapsedSec();
    const double step = m_laneRaceSec < 0.0 ? 0.0 : std::clamp(now - m_laneRaceSec, 0.0, 1.0);
    m_laneRaceSec = now;
    return step;
}

double RaceView::glideLane(double current, double target, double stepSec)
{
    constexpr double kEaseSec = 0.9;
    constexpr double kMaxLanesPerSec = 0.9;
    const double eased = (target - current) * (1.0 - std::exp(-stepSec / kEaseSec));
    const double limit = kMaxLanesPerSec * stepSec;
    return current + std::clamp(eased, -limit, limit);
}

void RaceView::paintOverview(QPainter &painter, const QRectF &mapArea) const
{
    const RaceCourse &course = m_race->course();
    const QRectF box = overviewRect(mapArea);
    const QVector<RaceCourse::Point> &points = course.points();
    if (box != m_overviewBox) {
        m_overviewPoints.clear();
        m_overviewPoints.reserve(points.size());
        for (const RaceCourse::Point &point : points)
            m_overviewPoints.append(routePoint(point.distanceM, box, m_projectedBounds, 10.0));
    }
    // The points hold one lap: a later lap runs over them again, \a lapStartM on.
    auto routeBetween = [&](double fromM, double toM, double lapStartM = 0.0) {
        QPainterPath path;
        path.moveTo(routePoint(fromM, box, m_projectedBounds, 10.0));
        for (qsizetype index = 0; index < points.size(); ++index) {
            const double at = lapStartM + points.at(index).distanceM;
            if (at >= toM)
                break;
            // Points closer than a pixel add nothing to the line but its cost.
            if (at > fromM && QLineF(path.currentPosition(), m_overviewPoints.at(index)).length() >= 0.75)
                path.lineTo(m_overviewPoints.at(index));
        }
        path.lineTo(routePoint(toM, box, m_projectedBounds, 10.0));
        return path;
    };
    // Up and back, the way back runs over the way out: one leg draws the road.
    const double legM = legDistanceM(course);
    const double done = std::clamp(m_race->you().distanceM, 0.0, course.totalDistanceM());
    const int legs = course.isLoop() ? static_cast<int>(std::lround(course.totalDistanceM() / legM)) : 1;
    const int leg = std::min(legs, static_cast<int>(done / legM) + 1);
    if (box != m_overviewBox || leg != m_overviewLeg || m_overviewBase.isNull()
        || !qFuzzyCompare(m_overviewBase.devicePixelRatio(), devicePixelRatioF())) {
        m_overviewBox = box;
        m_overviewLeg = leg;
        const QRectF framed = box.adjusted(-2, -2, 2, 6);
        const qreal ratio = devicePixelRatioF();
        m_overviewBase = QPixmap((framed.size() * ratio).toSize());
        m_overviewBase.setDevicePixelRatio(ratio);
        m_overviewBase.fill(Qt::transparent);
        QPainter base(&m_overviewBase);
        base.setRenderHint(QPainter::Antialiasing);
        base.translate(-framed.topLeft());
        const QPainterPath road = routeBetween(0.0, legM);
        base.setBrush(Qt::NoBrush);
        base.setPen(QPen(QColor(0, 0, 0, 170), 6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        base.drawPath(road);
        // Laps (or ways) already ridden show under this one in their own colour.
        base.setPen(QPen(leg > 1 ? lapColour(leg - 1) : QColor(0xc9, 0xd1, 0xdb), 3, Qt::SolidLine, Qt::RoundCap,
                         Qt::RoundJoin));
        base.drawPath(road);
        m_overviewRiddenFresh = false;
    }
    // The course card, the progress on top (paintProgressPanel()) and the map
    // under it: always dark and see-through, it sits on the scenery in either theme.
    const QRectF card = progressPanelRect(mapArea).united(box).united(profileRect(mapArea));
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0, 0, 0, 60));
    painter.drawRoundedRect(card.translated(0, 2), 8, 8);
    painter.setPen(QPen(QColor(255, 255, 255, 45), 1));
    painter.setBrush(QColor(0x12, 0x18, 0x22, 220));
    painter.drawRoundedRect(card, 8, 8);
    // The line ridden so far is stroked again only once your dot has moved a
    // pixel on the map: every frame it cost more than the whole scenery's
    // crowd, more and more the further you had ridden.
    const double legStartM = (leg - 1) * legM;
    const QPointF here = routePoint(done, box, m_projectedBounds, 10.0);
    if (!m_overviewRiddenFresh || QLineF(here, m_overviewRiddenEnd).length() >= 1.0) {
        m_overviewRidden = m_overviewBase.copy();
        if (done > legStartM) {
            QPainter ridden(&m_overviewRidden);
            ridden.setRenderHint(QPainter::Antialiasing);
            ridden.translate(-box.adjusted(-2, -2, 2, 6).topLeft());
            ridden.setBrush(Qt::NoBrush);
            ridden.setPen(QPen(lapColour(leg), 3.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const double lapStartM = course.isLoop() ? std::floor(legStartM / course.lapDistanceM() + 1e-9) * course.lapDistanceM()
                                                     : 0.0;
            ridden.drawPath(routeBetween(legStartM, done, lapStartM));
        }
        m_overviewRiddenEnd = here;
        m_overviewRiddenFresh = true;
    }
    painter.drawPixmap(box.topLeft() - QPointF(2, 2), m_overviewRidden);
    const QPointF start = routePoint(0.0, box, m_projectedBounds, 10.0);
    painter.setPen(QPen(Qt::white, 2));
    painter.setBrush(Qt::black);
    painter.drawRect(QRectF(start.x() - 3.5, start.y() - 3.5, 7, 7));

    painter.setPen(QPen(QColor(0x12, 0x18, 0x22), 1));
    for (int index = static_cast<int>(m_race->riders().size()) - 1; index >= 1; --index) {
        if (m_race->riders().at(index).away)
            continue;
        painter.setBrush(kRider);
        painter.drawEllipse(routePoint(alongRoad(course, m_race->riders().at(index).distanceM), box, m_projectedBounds, 10.0), 3.0, 3.0);
    }
    for (const auto &[ghostAt, colour] : {std::pair(m_race->rideGhostDistanceM(), kRideGhost), std::pair(m_race->ghostDistanceM(), kGhost)}) {
        if (!ghostAt)
            continue;
        painter.setPen(QPen(colour, 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(routePoint(*ghostAt, box, m_projectedBounds, 10.0), 4.5, 4.5);
        painter.setPen(Qt::NoPen);
    }
    painter.setPen(QPen(Qt::white, 1.5));
    painter.setBrush(kYou);
    painter.drawEllipse(routePoint(m_race->you().distanceM, box, m_projectedBounds, 10.0), 5.0, 5.0);
    paintProfile(painter, profileRect(mapArea));
}

QRectF RaceView::overviewCardRect(const QRectF &mapArea) const
{
    // The card and its shadow (paintOverview()), with the route's margin.
    return progressPanelRect(mapArea).united(overviewRect(mapArea)).united(profileRect(mapArea)).adjusted(-3, -3, 3, 4);
}

QRectF RaceView::overviewRect(const QRectF &mapArea) const
{
    return {mapArea.left() + 12, progressPanelRect(mapArea).bottom(), 260, 150};
}

QRectF RaceView::profileRect(const QRectF &mapArea) const
{
    return {mapArea.left() + 12, overviewRect(mapArea).bottom(), 260, kProfileHeight};
}

void RaceView::paintClimbCard(QPainter &painter, const QRectF &mapArea) const
{
    // The climb you are on, timed from its foot, against your best up it;
    // then for a while after the top, how that went.
    constexpr qint64 kResultShownMs = 20000;
    const double above = m_workoutMode && m_workout ? workoutCardRect(mapArea).bottom() : profileRect(mapArea).bottom();
    QRectF card(mapArea.left() + 12, above + 10, 260, kClimbHeadPx);
    if (card.bottom() > mapArea.bottom() - 8)
        return;
    const std::optional<RaceSimulation::OnClimb> on = m_race->onClimb();
    const bool showResult = !on && m_climbResult
        && QDateTime::currentMSecsSinceEpoch() - m_climbResult->shownAtMs < kResultShownMs;
    if (!on && !showResult)
        return;

    // On a long climb, every kilometre under it (a workout's card has that room).
    constexpr int kFewestRows = 3;
    const double roomForRows = mapArea.bottom() - 8 - card.bottom() - kSplitsHeadPx - kSplitsFootPx;
    const int rows = m_workoutMode ? 0 : std::min(static_cast<int>(m_climbSplits.splits().size()), static_cast<int>(roomForRows / kSplitRowPx));
    const bool splitsShown = rows >= kFewestRows || (rows > 0 && rows == m_climbSplits.splits().size());
    const QRectF table(card.left(), card.bottom(), card.width(), kSplitsHeadPx + rows * kSplitRowPx + kSplitsFootPx);
    if (splitsShown)
        card.setBottom(table.bottom());
    const std::size_t key = qHashMulti(0, on ? on->climb : -1, m_climbSplits.current(), splitsShown);
    paintCardCached(painter, m_climbCard, card.adjusted(-2, -2, 2, 2), [&](QPainter &face) {
        paintClimbFace(face, card);
        if (splitsShown)
            paintClimbSplits(face, table, rows);
    }, key);
}

void RaceView::paintClimbFace(QPainter &painter, const QRectF &card) const
{
    const QVector<RaceCourse::NamedClimb> &climbs = m_race->course().climbs();
    const std::optional<RaceSimulation::OnClimb> on = m_race->onClimb();
    QColor fill = palette().color(QPalette::Base);
    fill.setAlpha(240);
    painter.setPen(QPen(RaceColours::kSprint, 1.5));
    painter.setBrush(fill);
    painter.drawRoundedRect(card, 8, 8);

    const QRectF titleRow(card.left() + 12, card.top() + 6, card.width() - 24, 18);
    const QRectF timeRow(card.left() + 12, titleRow.bottom() + 2, card.width() - 24, 30);
    QFont title = font();
    title.setBold(true);
    QFont big = font();
    big.setBold(true);
    big.setPointSizeF(font().pointSizeF() * 1.45);
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.92);

    QString name;
    QString right;
    double seconds = 0.0;
    QString verdict;
    QColor verdictColour = palette().color(QPalette::PlaceholderText);
    if (on) {
        const RaceCourse::NamedClimb &climb = climbs.at(on->climb);
        name = climb.name;
        const double done = std::clamp(m_race->you().distanceM - climb.startM, 0.0, climb.lengthM);
        const double leftM = climb.lengthM - done;
        right = leftM >= 1000.0 ? tr("%1 km to the top").arg(leftM / 1000.0, 0, 'f', 1)
                                : tr("%1 m to the top").arg(std::max(10, static_cast<int>(std::ceil(leftM / 10.0)) * 10));
        seconds = m_race->elapsedSec() - on->startedAtSec;
        if (const std::optional<double> behind = m_race->climbGhostGapSec()) {
            verdict = tr("%1 on your best").arg(gapText(*behind));
            verdictColour = *behind > 0.5 ? RaceColours::kSprint : kDraft;
        } else if (const auto best = m_records ? m_records->climbOn(climb.key, climb.lengthM) : std::nullopt) {
            verdict = tr("best %1").arg(clockText(best->seconds));
        }
        const QRectF bar(card.left() + 12, card.top() + kClimbHeadPx - 7, card.width() - 24, 3);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().color(QPalette::Mid));
        painter.drawRect(bar);
        painter.setBrush(RaceColours::kSprint);
        painter.drawRect(QRectF(bar.left(), bar.top(), bar.width() * done / climb.lengthM, bar.height()));
    } else if (m_climbResult) {
        name = m_climbResult->name;
        right = tr("TOP");
        seconds = m_climbResult->seconds;
        if (!m_climbResult->previousBest) {
            verdict = tr("first time up");
        } else if (std::abs(seconds - *m_climbResult->previousBest) < 0.05) {
            verdict = tr("equals your best");
        } else if (seconds < *m_climbResult->previousBest) {
            verdict = tr("new best! %1").arg(gapText(seconds - *m_climbResult->previousBest));
            verdictColour = kDraft;
        } else {
            verdict = tr("%1 on your best").arg(gapText(seconds - *m_climbResult->previousBest));
        }
    }

    painter.setFont(small);
    painter.setPen(palette().color(QPalette::PlaceholderText));
    const double rightWidth = QFontMetricsF(small).horizontalAdvance(right);
    painter.drawText(titleRow, Qt::AlignRight | Qt::AlignVCenter, right);
    painter.setFont(title);
    painter.setPen(palette().color(QPalette::Text));
    painter.drawText(titleRow.adjusted(0, 0, -rightWidth - 8, 0), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(title).elidedText(name, Qt::ElideRight, static_cast<int>(titleRow.width() - rightWidth - 8)));
    painter.setFont(big);
    painter.drawText(timeRow, Qt::AlignLeft | Qt::AlignVCenter, clockText(seconds));
    painter.setFont(verdictColour == palette().color(QPalette::PlaceholderText) ? font() : title);
    painter.setPen(verdictColour);
    painter.drawText(timeRow, Qt::AlignRight | Qt::AlignVCenter, verdict);
}

void RaceView::paintClimbSplits(QPainter &painter, const QRectF &table, int rows) const
{
    const QVector<ClimbSplits::Split> &splits = m_climbSplits.splits();
    const int current = m_climbSplits.current();
    const double runningSec = current >= 0 ? splits.at(current).seconds : 0.0;
    const double share = current >= 0 && m_race->onClimb()
        ? std::clamp((m_race->you().distanceM - m_race->course().climbs().at(m_race->onClimb()->climb).startM - splits.at(current).fromM)
                         / (splits.at(current).toM - splits.at(current).fromM), 0.0, 1.0)
        : 0.0;
    const QString shown = QStringLiteral("%1|%2|%3|%4|%5|%6").arg(splits.constFirst().toM).arg(splits.size()).arg(current)
                              .arg(static_cast<int>(runningSec)).arg(rows).arg(table.width());
    const qreal ratio = devicePixelRatioF();
    if (shown != m_climbSplitsShown || !qFuzzyCompare(m_climbSplitsPicture.devicePixelRatio(), ratio)) {
        m_climbSplitsShown = shown;
        m_climbSplitsPicture = QPixmap((table.size() * ratio).toSize());
        m_climbSplitsPicture.setDevicePixelRatio(ratio);
        m_climbSplitsPicture.fill(Qt::transparent);
        QPainter picture(&m_climbSplitsPicture);
        picture.setRenderHint(QPainter::Antialiasing);
        const QColor text = palette().color(QPalette::Text);
        const QColor quiet = palette().color(QPalette::PlaceholderText);
        QFont small = font();
        small.setPointSizeF(font().pointSizeF() * 0.88);
        QFont strong = small;
        strong.setBold(true);
        QFont tiny = font();
        tiny.setPointSizeF(font().pointSizeF() * 0.72);

        // Left edge and width of each column.
        struct Column {
            double left, width;
        };
        constexpr Column kNumber{8, 18}, kGrade{29, 42}, kTime{73, 40}, kAgainst{115, 40}, kWatts{157, 30}, kWkg{189, 30},
            kPulse{221, 29};
        auto cell = [](const Column &column, double top, double height) { return QRectF(column.left, top, column.width, height); };
        const bool anyBest = std::any_of(splits.cbegin(), splits.cend(), [](const auto &split) { return split.bestSeconds.has_value(); });
        const bool anyPulse = std::any_of(splits.cbegin(), splits.cend(), [](const auto &split) { return split.averageBpm() > 0; });
        picture.setFont(tiny);
        picture.setPen(quiet);
        picture.drawText(cell(kNumber, 0, kSplitsHeadPx), Qt::AlignCenter, tr("KM"));
        picture.drawText(cell(kGrade, 0, kSplitsHeadPx), Qt::AlignCenter, tr("GRADE"));
        picture.drawText(cell(kTime, 0, kSplitsHeadPx), Qt::AlignRight | Qt::AlignVCenter, tr("TIME"));
        if (anyBest)
            picture.drawText(cell(kAgainst, 0, kSplitsHeadPx), Qt::AlignRight | Qt::AlignVCenter, tr("BEST"));
        // Headers wider than their narrow columns run on to the left.
        auto head = [&](const Column &column) { return cell(column, 0, kSplitsHeadPx).adjusted(-12, 0, 0, 0); };
        picture.drawText(head(kWatts), Qt::AlignRight | Qt::AlignVCenter, tr("WATTS"));
        picture.drawText(head(kWkg), Qt::AlignRight | Qt::AlignVCenter, tr("W/KG"));
        if (anyPulse)
            picture.drawText(cell(kPulse, 0, kSplitsHeadPx), Qt::AlignRight | Qt::AlignVCenter, tr("BPM"));

        // Not all of them fit: the one ridden with two behind it, the rest ahead.
        const int count = static_cast<int>(splits.size());
        const int at = current >= 0 ? current : count - 1;
        const int first = std::clamp(at - 2, 0, count - rows);
        for (int row = 0; row < rows; ++row) {
            const int index = first + row;
            const ClimbSplits::Split &split = splits.at(index);
            const double top = kSplitsHeadPx + row * kSplitRowPx;
            const bool riding = index == current;
            if (riding) {
                QColor band = text;
                band.setAlpha(28);
                picture.setPen(Qt::NoPen);
                picture.setBrush(band);
                picture.drawRoundedRect(QRectF(5, top + 0.5, table.width() - 10, kSplitRowPx - 1), 4, 4);
            }
            // Its number; a check in its place once ridden.
            const QRectF number = cell(kNumber, top, kSplitRowPx);
            if (split.done) {
                picture.setPen(Qt::NoPen);
                picture.setBrush(kProgress);
                picture.drawEllipse(number.center(), 7.0, 7.0);
                picture.setBrush(Qt::NoBrush);
                picture.setPen(QPen(QColor(0x12, 0x18, 0x22), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                const QPointF middle = number.center();
                picture.drawPolyline(QPolygonF({middle + QPointF(-3.2, 0.2), middle + QPointF(-0.9, 2.6), middle + QPointF(3.4, -2.4)}));
            } else {
                picture.setFont(riding ? strong : small);
                picture.setPen(riding ? text : quiet);
                picture.drawText(number, Qt::AlignCenter, QString::number(index + 1));
            }
            const QRectF pill = cell(kGrade, top, kSplitRowPx).adjusted(0, 3, 0, -3);
            QColor steep = gradeColor(split.grade);
            if (!split.done && !riding)
                steep.setAlpha(190);
            picture.setPen(Qt::NoPen);
            picture.setBrush(steep);
            picture.drawRoundedRect(pill, 4, 4);
            picture.setFont(strong);
            picture.setPen(QColor(0x12, 0x18, 0x22));
            picture.drawText(pill, Qt::AlignCenter, tr("%1 %").arg(100.0 * split.grade, 0, 'f', 1));

            const bool ridden = split.done || riding;
            if (ridden) {
                picture.setFont(strong);
                picture.setPen(text);
                picture.drawText(cell(kTime, top, kSplitRowPx), Qt::AlignRight | Qt::AlignVCenter, clockText(split.seconds));
                picture.setFont(small);
                picture.drawText(cell(kWatts, top, kSplitRowPx), Qt::AlignRight | Qt::AlignVCenter, QString::number(split.averageWatts()));
                const double riderKg = m_race->you().riderKg;
                if (riderKg > 0.0)
                    picture.drawText(cell(kWkg, top, kSplitRowPx), Qt::AlignRight | Qt::AlignVCenter,
                                     QString::number(split.averageWatts() / riderKg, 'f', 1));
                if (split.averageBpm() > 0)
                    picture.drawText(cell(kPulse, top, kSplitRowPx), Qt::AlignRight | Qt::AlignVCenter, QString::number(split.averageBpm()));
            }
            if (split.bestSeconds) {
                // Ridden: how far off it; still to come: the time to beat.
                const double off = split.seconds - *split.bestSeconds;
                picture.setFont(split.done ? strong : small);
                picture.setPen(!split.done ? quiet : off > 0.5 ? kSprint : kDraft);
                picture.drawText(cell(kAgainst, top, kSplitRowPx), Qt::AlignRight | Qt::AlignVCenter,
                                 split.done ? QStringLiteral("%1%2").arg(off < -0.5 ? QStringLiteral("-") : QStringLiteral("+"), clockText(std::abs(off)))
                                            : clockText(*split.bestSeconds));
            }
        }
    }
    painter.drawPixmap(table.topLeft(), m_climbSplitsPicture);
    if (current >= 0) {
        // How far through the kilometre, under its row.
        const int count = static_cast<int>(splits.size());
        const int row = current - std::clamp(current - 2, 0, count - rows);
        painter.setPen(Qt::NoPen);
        painter.setBrush(kProgress);
        painter.drawRect(QRectF(table.left() + 8, table.top() + kSplitsHeadPx + (row + 1) * kSplitRowPx - 2.0, (table.width() - 16) * share, 2.0));
    }
}

QRectF RaceView::nowCardRect(const QRectF &mapArea) const
{
    // In the sky, between the panels on the left and on the right.
    const double left = progressPanelRect(mapArea).right() + 12;
    const double right = mapArea.right() - kStandingsWidth - 24;
    const double width = std::min(kNowCardWidth, right - left);
    return {left + (right - left - width) / 2, mapArea.top() + 12, width, kNowCardHeight};
}

void RaceView::setFtpWattsPerKg(double wattsPerKg)
{
    m_ftpWattsPerKg = wattsPerKg;
    update();
}

double RaceView::shownGrade(double distanceM) const
{
    const RaceCourse &course = m_race->course();
    double sum = 0.0;
    for (const double offsetM : {-20.0, -10.0, 0.0, 10.0, 20.0})
        sum += course.gradeAt(std::max(0.0, distanceM + offsetM));
    const double grade = sum / 5.0;
    return std::abs(grade) < 0.0005 ? 0.0 : grade;   // never "-0.0 %"
}

bool RaceView::sprinting(int riderIndex) const
{
    const RaceSimulation::Rider &rider = m_race->riders().at(riderIndex);
    constexpr double kSprintShareOfFtp = 1.5;
    const double ftpWattsPerKg = rider.isYou ? m_ftpWattsPerKg : rider.ftpWattsPerKg;
    return !rider.finishTimeSec && ftpWattsPerKg > 0.0
        && rider.powerW / rider.riderKg >= kSprintShareOfFtp * ftpWattsPerKg;
}

RaceView::DraftState RaceView::draftState() const
{
    return !m_race->youFinished() && m_race->you().draftingBehind >= 0 ? DraftState::Drafting : DraftState::None;
}

double RaceView::gapM(int riderIndex) const
{
    return m_race->riders().at(riderIndex).distanceM - m_race->you().distanceM;
}

void RaceView::easeDashSaving() const
{
    // Eased in and out so a wheel changing, or a moment out of the wind, does
    // not flicker the line.
    if (m_race->youFinished() || m_race->course().onWater())
        return;
    const RaceSimulation::Rider &you = m_race->you();
    const double draftSaving = you.draftingBehind >= 0 ? you.powerSaving : 0.0;
    // Past them, or alone: out of the draft at once. Only a wheel still just ahead is eased.
    constexpr double kStillAheadM = 4.0;
    const auto &riders = m_race->riders();
    if (you.draftingBehind < 0 && std::none_of(riders.cbegin() + 1, riders.cend(), [this, &you](const RaceSimulation::Rider &rider) {
            const double gap = m_race->roadGapM(you, rider);
            return !rider.away && !rider.finishTimeSec && gap > 0.0 && gap < kStillAheadM;
        })) {
        m_dashSaving = 0.0;
        return;
    }
    m_dashSaving += (draftSaving - m_dashSaving) * (draftSaving > m_dashSaving ? 0.15 : 0.04);
}

void RaceView::paintNowPanelCached(QPainter &painter, const QRectF &mapArea) const
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool flashing = m_wattsLockHeldDirection != 0 || now - m_wattsLockNudgeAtMs < kWattsLockFlashMs
        || gearButtonLit(1) || gearButtonLit(-1);
    if (flashing || m_race->youFinished()) {
        paintNowPanel(painter, mapArea);
        return;
    }
    // What a tap changes shows at once; the numbers keep the card's pace.
    const std::size_t key = qHashMulti(0, m_gear, m_gearCount, m_gearVisible, m_wattsLockOn, m_wattsLockOffered,
                                       m_wattsLockWatts, m_targetWatts, m_topBarShown, currentZone(), m_workout != nullptr,
                                       m_dashSaving >= 0.02);
    paintCardCached(painter, m_nowCard, nowCardRect(mapArea).adjusted(-2, -2, 2, 2),
                    [&](QPainter &card) { paintNowPanel(card, mapArea); }, key);
}

void RaceView::paintNowPanel(QPainter &painter, const QRectF &mapArea) const
{
    const RaceSimulation::Rider &you = m_race->you();
    if (m_race->youFinished())
        return;

    // What you follow second by second, each value in its own fixed cell so a
    // changing number never pushes the others around.
    const QRectF card = nowCardRect(mapArea);
    m_metricCard = card;
    QColor fill = palette().color(QPalette::Base);
    fill.setAlpha(165);   // see-through: riders under the card stay visible
    painter.setPen(QPen(palette().color(QPalette::Mid), 1));
    painter.setBrush(fill);
    painter.drawRoundedRect(card, 10, 10);

    const double wattsPerKg = you.powerW / you.riderKg;
    struct Cell { QString label; QString value; QString unit; QColor colour; QString sub; QColor subColour; };
    const QColor text = palette().color(QPalette::Text);
    auto orDash = [](int value) { return value > 0 ? QString::number(value) : QStringLiteral("-"); };
    // Not pedalling reads 0; a dash is for no sensor.
    const QString cadence = m_cadenceReadMs > 0 ? QString::number(std::max(0, m_cadenceRpm)) : orDash(m_cadenceRpm);
    // W/kg sits under the power, in the power cell.
    // In a workout the trainer holds the target: it goes under the power.
    // The workout card shows the target when there is one.
    const QString powerSub = m_wattsLockOn ? QString()
        : m_targetWatts > 0 && !m_workout  ? tr("Target %1 W").arg(m_targetWatts)
                                           : tr("%1 W/kg").arg(wattsPerKg, 0, 'f', 1);
    const bool rowing = m_race->course().onWater();
    // On water: the stroke rate and the split, as a rower's monitor shows them.
    const double paceSec = RowingPhysics::paceSecPer500(you.speedMps);
    const QString pace = paceSec > 0.0 && paceSec < 600.0
        ? QStringLiteral("%1:%2").arg(static_cast<int>(paceSec) / 60).arg(static_cast<int>(paceSec) % 60, 2, 10, QLatin1Char('0'))
        : QStringLiteral("-");
    const Cell cells[] = {
        {tr("POWER"), QString::number(qRound(you.powerW)), tr("W"), text,
         powerSub, sprinting(0) ? kSprint : text},
        rowing ? Cell{tr("STROKE RATE"), cadence, tr("spm"), text, QString(), text}
               : Cell{tr("CADENCE"), cadence, tr("rpm"), text, QString(), text},
        {tr("HEART RATE"), orDash(m_heartRateBpm), tr("bpm"), text, QString(), text},
        rowing ? Cell{tr("PACE"), pace, tr("/500m"), text, QString(), text}
               : Cell{tr("SPEED"), QString::number(you.speedMps * 3.6, 'f', 1), tr("km/h"), text, QString(), text},
    };
    QFont labelFont = font();
    labelFont.setPointSizeF(font().pointSizeF() * 0.95);
    labelFont.setLetterSpacing(QFont::PercentageSpacing, 108);
    QFont valueFont = font();
    valueFont.setBold(true);
    valueFont.setPointSizeF(font().pointSizeF() * 2.5);
    QFont unitFont = font();
    unitFont.setPointSizeF(font().pointSizeF() * 1.1);
    QFont subFont = font();
    subFont.setBold(true);
    subFont.setPointSizeF(font().pointSizeF() * 1.4);
    const int cellCount = static_cast<int>(std::size(cells));
    const double cellWidth = (card.width() - 24) / cellCount;
    for (int index = 0; index < cellCount; ++index) {
        const Cell &cell = cells[index];
        const QRectF box(card.left() + 12 + index * cellWidth, card.top() + 10, cellWidth, 112);
        if (index > 0) {
            painter.setPen(QPen(palette().color(QPalette::Mid), 1));
            painter.drawLine(QPointF(box.left(), box.top() + 6), QPointF(box.left(), box.bottom() - 4));
        }
        painter.setFont(labelFont);
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(QRectF(box.left(), box.top(), box.width(), 16), Qt::AlignHCenter | Qt::AlignTop, cell.label);
        // Your power zone, as a coloured pill beside "POWER".
        if (index == 0 && currentZone() >= 0) {
            const int zone = currentZone();
            const double labelWidth = QFontMetricsF(labelFont).horizontalAdvance(cell.label);
            const QRectF pill(box.center().x() + labelWidth / 2 + 6, box.top() - 1, 30, 18);
            QColor colour = PowerZones::color(zone);
            colour.setAlpha(255);
            painter.setPen(Qt::NoPen);
            painter.setBrush(colour);
            painter.drawRoundedRect(pill, 4, 4);
            QFont pillFont = labelFont;
            pillFont.setBold(true);
            painter.setFont(pillFont);
            painter.setPen(QColor(0x1d, 0x1d, 0x1d));
            painter.drawText(pill, Qt::AlignCenter, tr("Z%1").arg(zone + 1));
        }
        const QFontMetricsF valueMetrics(valueFont);
        const QFontMetricsF unitMetrics(unitFont);
        const double valueWidth = valueMetrics.horizontalAdvance(cell.value);
        const double unitWidth = cell.unit.isEmpty() ? 0.0 : unitMetrics.horizontalAdvance(cell.unit) + 4;
        const double start = box.center().x() - (valueWidth + unitWidth) / 2;
        const QRectF valueBox(start, box.top() + 20, valueWidth + 2, 58);
        painter.setFont(valueFont);
        painter.setPen(cell.colour);
        painter.drawText(valueBox, Qt::AlignLeft | Qt::AlignVCenter, cell.value);
        if (!cell.unit.isEmpty()) {
            painter.setFont(unitFont);
            painter.setPen(palette().color(QPalette::PlaceholderText));
            painter.drawText(QRectF(valueBox.right() + 4, valueBox.top() + 8, unitWidth, valueBox.height()),
                             Qt::AlignLeft | Qt::AlignVCenter, cell.unit);
        }
        double subTop = valueBox.bottom();
        if (index == 1 && !rowing)
            paintGearButtons(painter, QPointF(box.center().x(), valueBox.bottom() + 6));
        if (index == 0 && !m_zoneSeconds.isEmpty()) {
            const double barWidth = std::min(120.0, box.width() - 24);
            constexpr double kBarHeight = 12.0;
            paintZoneShareBar(painter, QRectF(box.center().x() - barWidth / 2, valueBox.bottom() - 4, barWidth, kBarHeight));
            subTop += kBarHeight - 1.0;
        }
        if (index == 0 && !rowing)
            paintWattsLock(painter, box, QFontMetricsF(labelFont).horizontalAdvance(cell.label), subTop);
        if (!cell.sub.isEmpty()) {
            painter.setFont(subFont);
            painter.setPen(cell.subColour);
            painter.drawText(QRectF(box.left(), subTop, box.width(), 28), Qt::AlignHCenter | Qt::AlignVCenter, cell.sub);
        }
    }

    if (rowing) {
        paintBoatGapLine(painter, card);
        return;
    }
    const bool inDraft = m_dashSaving >= 0.02;
    QFont draftFont = font();
    draftFont.setPointSizeF(font().pointSizeF() * 1.3);
    draftFont.setBold(inDraft);
    painter.setFont(draftFont);
    const QRectF draftCell(card.left() + 18, card.bottom() - 38, card.width() - 36, 30);
    if (inDraft) {
        painter.setPen(kDraft);
        painter.drawText(draftCell, Qt::AlignHCenter | Qt::AlignVCenter,
                         tr("In the draft \u00b7 saving %1 %").arg(qRound(m_dashSaving * 100)));
    } else {
        constexpr double kShowAheadM = 60.0;
        int nearest = -1;
        for (int index = 1; index < m_race->riders().size(); ++index) {
            const double gap = gapM(index);
            if (gap > 0.0 && gap <= kShowAheadM && !m_race->riders().at(index).away && !m_race->riders().at(index).finishTimeSec
                && (nearest < 0 || gap < gapM(nearest)))
                nearest = index;
        }
        // Sitting on a wheel but slow (a steep climb): the shelter is real but
        // saves little, as the air matters less than the hill.
        const int wheel = you.draftingBehind;
        const bool onWheel = wheel > 0 && wheel < m_race->riders().size() && m_race->riders().at(wheel).shelterToYou >= 0.5;
        // A wheel this close but no shelter: you ride beside it, not behind.
        constexpr double kAlongsideM = 4.0;
        const bool alongside = nearest >= 0 && gapM(nearest) < kAlongsideM;
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(draftCell, Qt::AlignHCenter | Qt::AlignVCenter,
                         m_race->keepsTogether() ? tr("Kept together")
                         : onWheel      ? tr("On %1's wheel \u00b7 little draft at this speed").arg(m_race->riders().at(wheel).name)
                         : nearest < 0  ? tr("No draft")
                         : alongside    ? tr("Beside %1 \u00b7 move in behind to draft").arg(m_race->riders().at(nearest).name)
                                        : tr("Next wheel %1 m ahead \u00b7 close the gap to draft").arg(qRound(gapM(nearest))));
    }
}

// No draft between lanes: the line says how far the boat nearest you is.
void RaceView::paintBoatGapLine(QPainter &painter, const QRectF &card) const
{
    QFont lineFont = font();
    lineFont.setPointSizeF(font().pointSizeF() * 1.3);
    painter.setFont(lineFont);
    painter.setPen(palette().color(QPalette::PlaceholderText));
    const QRectF lineCell(card.left() + 18, card.bottom() - 38, card.width() - 36, 30);
    const double toGoM = std::max(0.0, m_race->finishLineM() - m_race->you().distanceM);
    int ahead = -1;
    int behind = -1;
    for (int index = 1; index < m_race->riders().size(); ++index) {
        if (m_race->riders().at(index).away)
            continue;
        const double gap = gapM(index);
        if (gap >= 0.0 && (ahead < 0 || gap < gapM(ahead)))
            ahead = index;
        else if (gap < 0.0 && (behind < 0 || gap > gapM(behind)))
            behind = index;
    }
    // A workout ends the row, not a finish line.
    const QString toGo = m_workoutMode ? QString() : tr("%1 m to go").arg(qRound(toGoM));
    QString gap;
    if (m_race->keepsTogether())
        gap = tr("Kept together");
    else if (ahead >= 0 && gapM(ahead) < 0.5)
        gap = tr("Level with %1").arg(m_race->riders().at(ahead).name);
    else if (ahead >= 0)
        gap = tr("%1 m behind %2").arg(qRound(gapM(ahead))).arg(m_race->riders().at(ahead).name);
    else if (behind >= 0)
        gap = tr("Leading by %1 m").arg(qRound(-gapM(behind)));
    painter.drawText(lineCell, Qt::AlignHCenter | Qt::AlignVCenter,
                     gap.isEmpty() || toGo.isEmpty() ? gap + toGo : gap + QStringLiteral(" \u00b7 ") + toGo);
}

void RaceView::paintTimeWarp(QPainter &painter, const QRectF &mapArea) const
{
    if (m_timeWarp <= 1)
        return;
    QFont chipFont = font();
    chipFont.setBold(true);
    const QString label = QStringLiteral("\u25b6\u25b6 \u00d7%1").arg(m_timeWarp);
    const double width = QFontMetricsF(chipFont).horizontalAdvance(label) + 24.0;
    const QRectF card = nowCardRect(mapArea);
    const double below = card.bottom() + 8.0;
    const QRectF chip(card.center().x() - width / 2.0, below, width, 26.0);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x12, 0x18, 0x22, 220));
    painter.drawRoundedRect(chip, 13.0, 13.0);
    painter.setFont(chipFont);
    painter.setPen(QColor(0xff, 0xc8, 0x3c));
    painter.drawText(chip, Qt::AlignCenter, label);
    painter.restore();
}

// Beside your hand on the lever, away from your body: the gear it just shifted to.
void RaceView::paintShiftCallouts(QPainter &painter, const QRectF &mapArea) const
{
    if (!m_gearVisible)
        return;
    const qint64 nowMs = messageClockMs();
    const QRectF free(QPointF(progressPanelRect(mapArea).right() + 14.0, nowCardRect(mapArea).bottom() + 10.0),
                      QPointF(standingsRect(mapArea).left() - 14.0, mapArea.bottom() - 10.0));
    const double scale = std::clamp(mapArea.height() / 900.0, 0.8, 2.2);
    const QSizeF size = SpeechBubble::kGearBox * scale;
    for (const GearShifts::Hand hand : {GearShifts::Left, GearShifts::Right}) {
        const auto when = m_shifts.calloutAt(hand, nowMs);
        if (!when)
            continue;
        const double ownSide = hand == GearShifts::Right ? 1.0 : -1.0;
        // The bars out of view: where they are from behind.
        const YourBars bars = m_yourBars.value_or(YourBars{{mapArea.center() + QPointF(-0.03, 0.2) * mapArea.height(),
                                                            mapArea.center() + QPointF(0.03, 0.2) * mapArea.height()},
                                                           mapArea.center() + QPointF(0.0, 0.2) * mapArea.height(), 0.15 * mapArea.height()});
        const QPointF lever = bars.levers.at(hand);
        // Out past that hand (on the left of the picture for the right one, looking back);
        // from the side, where one hides the other, ahead of the bars.
        const double fromOtherPx = lever.x() - bars.levers.at(hand == GearShifts::Right ? GearShifts::Left : GearShifts::Right).x();
        const double fromBodyPx = lever.x() - bars.body.x();
        const double outPx = std::abs(fromOtherPx) > 0.12 * bars.pxPerM ? fromOtherPx : fromBodyPx;
        double side = outPx == 0.0 ? ownSide : outPx > 0.0 ? 1.0 : -1.0;
        const auto placed = [&](double way) {
            constexpr double kElbowsM = 0.36;
            constexpr double kGapPx = 20.0;
            const double clearX = way > 0.0 ? std::max(lever.x(), bars.body.x() + kElbowsM * bars.pxPerM)
                                            : std::min(lever.x(), bars.body.x() - kElbowsM * bars.pxPerM);
            QRectF box(QPointF(0, 0), size);
            box.moveCenter({clearX + way * (size.width() / 2.0 + kGapPx * scale), lever.y() - 0.1 * bars.pxPerM});
            box.moveTop(std::clamp(box.top(), free.top(), std::max(free.top(), free.bottom() - box.height())));
            for (const Speech &speech : std::as_const(m_speeches))
                if (speech.shownAtMs && speech.box.intersects(box))
                    box.moveTop(std::min(speech.box.bottom() + 6.0, free.bottom() - box.height()));
            return box;
        };
        // Near a card: a little closer to the hand, or past the other one when that is not enough.
        const auto intoFree = [&free](const QRectF &box) { return std::max(0.0, free.left() - box.left()) - std::max(0.0, box.right() - free.right()); };
        const double mostCloser = 0.5 * size.width();
        if (std::abs(intoFree(placed(side))) > mostCloser && std::abs(intoFree(placed(-side))) <= mostCloser)
            side = -side;
        const QRectF box = placed(side);
        const bool latest = hand == m_shifts.lastHand();
        SpeechBubble::paintGear(painter, box.center() + QPointF(intoFree(box), 0.0), lever, latest ? QString::number(m_gear) : QString(),
                                hand == GearShifts::Right ? 1 : -1, font(), scale, *when);
    }
}

void RaceView::setGear(int gear, int gearCount, bool visible)
{
    m_gear = gear;
    m_gearCount = gearCount;
    m_gearVisible = visible;
    if (!overlayOnGpu())   // else the next frame shows it
        update();
}

void RaceView::setTopStrip(QWidget *strip)
{
    const bool hidden = strip->isHidden();   // the strip hides itself once all is connected
    auto *overlay = new QVBoxLayout(this);
    const int rightOfProgressPanel = int(progressPanelRect(QRectF()).right()) + 12;
    overlay->setContentsMargins(rightOfProgressPanel, 12, 12, 0);
    overlay->addWidget(strip, 0, Qt::AlignLeft | Qt::AlignTop);
    overlay->addStretch();
    strip->setHidden(hidden);
}

void RaceView::flashTopBarButton(TopBarButton button)
{
    m_topBarFlashAtMs.at(static_cast<std::size_t>(button)) = QDateTime::currentMSecsSinceEpoch();
    update();
}

QString RaceView::cameraName(RaceCamera::View view)
{
    switch (view) {
    case RaceCamera::View::FirstPerson: return tr("First person");
    case RaceCamera::View::Front: return tr("Looking back");
    case RaceCamera::View::Helicopter: return tr("Helicopter");
    case RaceCamera::View::Tv: return tr("TV (changes by itself)");
    case RaceCamera::View::Behind:
    case RaceCamera::View::Side:
    case RaceCamera::View::Roadside: break;
    }
    return tr("Behind you");
}

void RaceView::nextCamera()
{
    m_camera = RaceCamera::next(m_camera, m_race->course().onWater());
    QSettings settings;
    AppSettings::write(settings, SettingKeys::Courses::Camera, RaceCamera::key(m_camera));
    flashTopBarButton(TopBarButton::Camera);
    constexpr int kShownSec = 2;
    showNotice(tr("Camera: %1").arg(cameraName(m_camera)), kShownSec);
}

void RaceView::flashCardButton(CardButton button)
{
    m_cardFlashAtMs.at(static_cast<std::size_t>(button)) = QDateTime::currentMSecsSinceEpoch();
    update();
}

void RaceView::flashWattsLock(int direction)
{
    m_wattsLockFlashDirection = direction;
    m_wattsLockNudgeAtMs = QDateTime::currentMSecsSinceEpoch();
    update();
}

void RaceView::flashShift(int direction)
{
    m_shifts.shift(direction, messageClockMs());
    nextFrame();   // the cards, then the road: hand and number in the same frame, without waiting for the ride's clock
}

void RaceView::setZones(int ftpWatts, const QVector<int> &zoneBoundsPct)
{
    m_ftpWatts = ftpWatts;
    m_zoneBoundsPct = zoneBoundsPct;
    m_zoneSeconds = QVector<double>(zoneBoundsPct.size() + 1, 0.0);
    update();
}

int RaceView::currentZone() const
{
    if (m_ftpWatts <= 0 || m_zoneSeconds.isEmpty())
        return -1;
    return PowerZones::zoneForPct(100.0 * m_race->you().powerW / m_ftpWatts, m_zoneBoundsPct);
}

void RaceView::addRideTime(double seconds)
{
    const int zone = currentZone();
    if (zone >= 0 && zone < m_zoneSeconds.size())
        m_zoneSeconds[zone] += seconds;
    if (!m_workoutMode)
        m_climbSplits.step(*m_race, m_records, m_heartRateBpm);
}

void RaceView::noteCadenceReading()
{
    m_cadenceReadMs = QDateTime::currentMSecsSinceEpoch();
}

void RaceView::setLiveMetrics(int cadenceRpm, int heartRateBpm)
{
    m_cadenceRpm = cadenceRpm;
    m_heartRateBpm = heartRateBpm;
}

void RaceView::mousePressEvent(QMouseEvent *event)
{
    // With the road on the GPU each press arrives twice: act on it once.
    if (event->timestamp() == m_lastPressTimestamp) {
        event->accept();
        return;
    }
    m_lastPressTimestamp = event->timestamp();
    if (m_topBarShown) {
        for (std::size_t index = 0; index < m_topBarRects.size(); ++index) {
            if (m_topBarRects.at(index).contains(event->position())) {
                flashTopBarButton(static_cast<TopBarButton>(index));
                emit topBarClicked(static_cast<TopBarButton>(index));
                return;
            }
        }
    }
    if (m_groupCard.shown && m_groupCodeRect.contains(event->position())) {
        emit groupCodeClicked();
        return;
    }
    for (const bool bye : {false, true})
        if (m_groupCard.shown && m_emoteRects.at(bye ? 1 : 0).contains(event->position())) {
            emit emoteClicked(bye);
            return;
        }
    if (m_workoutMode && m_workout && !m_workoutCardHidden) {
        if (m_workoutCardSkipRect.contains(event->position())) {
            emit workoutSkipClicked();
            return;
        }
        if (m_workoutCardEasierRect.contains(event->position())) {
            emit workoutEasierClicked();
            return;
        }
        if (m_workoutCardHarderRect.contains(event->position())) {
            emit workoutHarderClicked();
            return;
        }
    }
    if (m_workoutMode && m_workout && m_workoutCardToggleRect.contains(event->position()))
        setWorkoutCardHidden(!m_workoutCardHidden);
    else if (m_wattsLockOffered && m_wattsLockRect.contains(event->position()))
        emit wattsLockClicked();
    else if (m_wattsLockOn && (m_wattsLockMinusRect.contains(event->position())
                               || m_wattsLockPlusRect.contains(event->position()))) {
        m_wattsLockHeldDirection = m_wattsLockPlusRect.contains(event->position()) ? 1 : -1;
        m_wattsLockRepeats = 0;
        emit wattsLockNudged(m_wattsLockHeldDirection);
        constexpr int kHoldBeforeRepeatMs = 400;
        m_wattsLockRepeat.start(kHoldBeforeRepeatMs);
    }
    else if (m_gearVisible && m_gearUpRect.contains(event->position()))
        emit gearUpClicked();
    else if (m_gearVisible && m_gearDownRect.contains(event->position()))
        emit gearDownClicked();
    else
        QWidget::mousePressEvent(event);
}

void RaceView::mouseReleaseEvent(QMouseEvent *event)
{
    m_wattsLockRepeat.stop();
    m_wattsLockHeldDirection = 0;
    QWidget::mouseReleaseEvent(event);
}

void RaceView::repeatWattsLockNudge()
{
    if (m_wattsLockHeldDirection == 0 || !m_wattsLockOn) {
        m_wattsLockRepeat.stop();
        return;
    }
    // A watt at a time, quicker and quicker: from 6 a second to 40 a second
    // after about two seconds held.
    constexpr int kSlowestMs = 160;
    constexpr int kFastestMs = 25;
    constexpr int kQuickerEachMs = 8;
    ++m_wattsLockRepeats;
    emit wattsLockNudged(m_wattsLockHeldDirection);
    m_wattsLockRepeat.start(std::max(kFastestMs, kSlowestMs - kQuickerEachMs * m_wattsLockRepeats));
}

void RaceView::setWattsLock(bool offered, bool on, int watts)
{
    m_wattsLockOffered = offered;
    m_wattsLockOn = offered && on;
    m_wattsLockWatts = watts;
    if (!m_wattsLockOn) {
        m_wattsLockRepeat.stop();
        m_wattsLockHeldDirection = 0;
    }
    if (!overlayOnGpu())
        update();
}

void RaceView::paintWattsLock(QPainter &painter, const QRectF &powerBox, double labelWidth, double buttonsTop) const
{
    m_wattsLockRect = QRectF();
    m_wattsLockMinusRect = QRectF();
    m_wattsLockPlusRect = QRectF();
    if (!m_wattsLockOffered)
        return;
    // A padlock left of "POWER", as the zone pill sits right of it: closed
    // and lit when the trainer holds the watts, open when it follows the road.
    constexpr double kLock = 28.0;
    m_wattsLockRect = QRectF(powerBox.center().x() - labelWidth / 2 - 8 - kLock, powerBox.top() - 5, kLock, kLock);
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor ink = m_wattsLockOn ? kControlInk : kControlGlyph;
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_wattsLockOn ? kProgress : kControlFill);
    painter.drawRoundedRect(m_wattsLockRect, 7, 7);
    const QRectF body(m_wattsLockRect.left() + 7, m_wattsLockRect.top() + 13.5, 14, 10);
    painter.setBrush(ink);
    painter.drawRoundedRect(body, 2, 2);
    painter.setPen(QPen(ink, 2.5, Qt::SolidLine, Qt::RoundCap));
    painter.setBrush(Qt::NoBrush);
    const QRectF shackle(body.left() + 2.5, body.top() - 8, body.width() - 5, 14);
    if (m_wattsLockOn) {
        painter.drawArc(shackle, 0, 180 * 16);
    } else {
        // Open: the shackle lifted and swung off its right post.
        painter.drawArc(shackle.translated(0, -1.5), 30 * 16, 150 * 16);
    }
    painter.restore();
    if (!m_wattsLockOn)
        return;

    // - 216 W + where the W/kg was: the trainer's target, a watt a press.
    constexpr double kButton = 24.0;
    QFont targetFont = font();
    targetFont.setBold(true);
    targetFont.setPointSizeF(font().pointSizeF() * 1.3);
    const QString target = tr("%1 W").arg(m_wattsLockWatts);
    const double labelRoom = QFontMetricsF(targetFont).horizontalAdvance(tr("%1 W").arg(8888)) + 8;
    const double left = powerBox.center().x() - (labelRoom + 2 * kButton) / 2;
    const double top = buttonsTop + 3;
    m_wattsLockMinusRect = QRectF(left, top, kButton, kButton);
    const QRectF label(m_wattsLockMinusRect.right(), top, labelRoom, kButton);
    m_wattsLockPlusRect = QRectF(label.right(), top, kButton, kButton);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    auto drawButton = [&](const QRectF &button, int direction) {
        const bool lit = m_wattsLockHeldDirection == direction
            || (direction == m_wattsLockFlashDirection && now - m_wattsLockNudgeAtMs < kWattsLockFlashMs);
        painter.setPen(Qt::NoPen);
        painter.setBrush(lit ? kProgress : kControlFill);
        painter.drawRoundedRect(button, 6, 6);
        painter.setPen(QPen(lit ? kControlInk : kControlGlyph, 2.2, Qt::SolidLine, Qt::RoundCap));
        const QPointF centre = button.center();
        constexpr double kArmPx = 6.0;
        painter.drawLine(centre - QPointF(kArmPx, 0), centre + QPointF(kArmPx, 0));
        if (direction > 0)
            painter.drawLine(centre - QPointF(0, kArmPx), centre + QPointF(0, kArmPx));
    };
    drawButton(m_wattsLockMinusRect, -1);
    drawButton(m_wattsLockPlusRect, 1);
    painter.setFont(targetFont);
    painter.setPen(kProgress);
    painter.drawText(label, Qt::AlignCenter, target);
}

QVector<int> RaceView::standingsPlaces(int riders, int yourPlace, int rowsThatFit)
{
    constexpr int kHidden = -1;
    QVector<int> places;
    if (riders <= rowsThatFit) {
        for (int place = 0; place < riders; ++place)
            places.append(place);
        return places;
    }
    const int head = std::min(kStandingsHead, rowsThatFit / 3);
    const int window = std::max(1, rowsThatFit - head - 2);
    const int from = std::clamp(yourPlace - window / 2, head, riders - window);
    for (int place = 0; place < head; ++place)
        places.append(place);
    if (from > head)
        places.append({kHidden, from - head});
    for (int place = from; place < from + window; ++place)
        places.append(place);
    if (from + window < riders)
        places.append({kHidden, riders - from - window});
    return places;
}

double RaceView::standingsNameOffsetPx(const QFont &rowFont, int riders)
{
    constexpr double kTwoDigitOffsetPx = 32.0;
    constexpr double kSpacePx = 8.0;
    QFont yourFont = rowFont;
    yourFont.setBold(true);   // the widest: your own row
    const QString widestPlace(QString::number(riders).size(), QLatin1Char('0'));
    return std::max(kTwoDigitOffsetPx, kStandingsPlaceLeftPx + QFontMetricsF(yourFont).horizontalAdvance(widestPlace) + kSpacePx);
}

QRectF RaceView::standingsRect(const QRectF &mapArea) const
{
    // Rows floating over the road on the right, under the window buttons.
    const double width = std::min(kStandingsWidth, mapArea.width() * 0.3);
    const double headerTop = mapArea.top() + (m_topBarShown ? 128.0 : 12.0);
    return {mapArea.right() - 12 - width, headerTop, width, mapArea.bottom() - 12 - headerTop};
}

// The cards' numbers change a few times a second; drawn afresh every frame,
// their rows of text and the course card cost the processor more than the 3D
// view's whole scene. Each is painted into a picture at most every
// kCardRefreshMs and the picture drawn in between.
void RaceView::paintCardCached(QPainter &painter, CardCache &cache, const QRectF &area,
                               const std::function<void(QPainter &)> &paint, std::size_t key) const
{
    constexpr qint64 kCardRefreshMs = 100;
    const QRect outer = area.toAlignedRect();
    if (outer.isEmpty())
        return;
    const qreal ratio = painter.device()->devicePixelRatioF();
    const QSize pixels = (QSizeF(outer.size()) * ratio).toSize();
    const bool stale = cache.image.isNull() || cache.outer != outer || cache.image.size() != pixels
        || !cache.age.isValid() || cache.age.elapsed() >= kCardRefreshMs || cache.key != key;
    if (stale) {
        if (cache.image.size() != pixels)
            cache.image = QImage(pixels, QImage::Format_ARGB32_Premultiplied);
        cache.image.setDevicePixelRatio(ratio);
        cache.image.fill(Qt::transparent);
        cache.outer = outer;
        cache.key = key;
        cache.age.start();
        QPainter card(&cache.image);
        card.setRenderHints(painter.renderHints());
        card.setFont(painter.font());
        card.setPen(painter.pen());
        card.setBrush(painter.brush());
        card.translate(-outer.topLeft());
        paint(card);
    }
    painter.drawImage(outer.topLeft(), cache.image);
}

void RaceView::paintStandings(QPainter &painter, const QRectF &mapArea) const
{
    const QRectF area = standingsRect(mapArea);
    const QVector<int> &order = m_displayOrder;
    // The header: only your place.
    const QRectF header(area.left(), area.top(), area.width(), 30);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x12, 0x18, 0x22, 220));
    painter.drawRoundedRect(header, 6, 6);
    painter.setBrush(kYou);
    painter.drawRect(QRectF(header.left(), header.top() + 4, 3, header.height() - 8));
    QFont placeFont = font();
    placeFont.setBold(true);
    placeFont.setPointSizeF(font().pointSizeF() * 1.25);
    painter.setFont(placeFont);
    painter.setPen(Qt::white);
    painter.drawText(header.adjusted(14, 0, -12, 0), Qt::AlignLeft | Qt::AlignVCenter,
                     QStringLiteral("%1 / %2").arg(order.indexOf(0) + 1).arg(order.size()));

    const double top = header.bottom() + 4;
    const int rowsThatFit = std::min(kMostStandingsRows, std::max(1, static_cast<int>((area.bottom() - top) / kRowHeight)));
    const QVector<int> places = standingsPlaces(static_cast<int>(order.size()), static_cast<int>(order.indexOf(0)), rowsThatFit);
    constexpr int kHidden = -1;

    const RaceSimulation::Rider &you = m_race->you();
    double y = top;
    for (qsizetype at = 0; at < places.size(); ++at) {
        const int place = places.at(at);
        if (place == kHidden) {
            const int count = places.at(++at);
            const QRectF gap(area.left(), y, area.width(), kGapRowHeight - 2);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0x12, 0x18, 0x22, 110));
            painter.drawRoundedRect(gap, 5, 5);
            QFont gapFont = font();
            gapFont.setPointSizeF(font().pointSizeF() * 0.9);
            painter.setFont(gapFont);
            painter.setPen(QColor(0xee, 0xf1, 0xf5, 200));
            painter.drawText(gap, Qt::AlignCenter, tr("··· %n more", nullptr, count));
            y += kGapRowHeight;
            continue;
        }
        const int index = order.at(place);
        const RaceSimulation::Rider &rider = m_race->riders().at(index);
        const QRectF row(area.left(), y, area.width(), kRowHeight - 2);
        painter.setPen(Qt::NoPen);
        painter.setBrush(rider.isYou ? QColor(0xe8, 0x7a, 0x1e, 225) : QColor(0x12, 0x18, 0x22, 150));
        painter.drawRoundedRect(row, 5, 5);
        QFont rowFont = font();
        rowFont.setPointSizeF(font().pointSizeF() * 1.15);
        rowFont.setBold(rider.isYou);
        // Always light: the rows sit on the scenery in either theme.
        const QColor text = Qt::white;
        const QColor muted = rider.isYou ? QColor(Qt::white) : QColor(0xee, 0xf1, 0xf5);
        constexpr double kGapWidth = 54.0;
        constexpr double kWkgWidth = 62.0;
        const QRectF gapCell(row.right() - 8 - kGapWidth, row.top(), kGapWidth, row.height());
        const QRectF wkgCell(gapCell.left() - 6 - kWkgWidth, row.top(), kWkgWidth, row.height());
        const double nameLeft = row.left() + standingsNameOffsetPx(rowFont, static_cast<int>(order.size()));
        const QRectF nameCell(nameLeft, row.top(), wkgCell.left() - 16 - nameLeft, row.height());

        painter.setFont(rowFont);
        painter.setPen(text);
        painter.drawText(row.adjusted(kStandingsPlaceLeftPx, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, QString::number(place + 1));
        const QString name = rider.isYou ? tr("You") : rider.name;
        const QString shown = QFontMetrics(rowFont).elidedText(name, Qt::ElideRight, static_cast<int>(nameCell.width()));
        painter.drawText(nameCell, Qt::AlignVCenter | Qt::AlignLeft, shown);
        if (rider.draftingBehind >= 0 && !rider.finishTimeSec) {
            const double nameWidth = QFontMetricsF(rowFont).horizontalAdvance(shown);
            painter.setPen(Qt::NoPen);
            painter.setBrush(kDraft);
            painter.drawEllipse(QPointF(nameCell.left() + nameWidth + 8, row.center().y()), 3.5, 3.5);
        }

        QFont numbers = rowFont;
        numbers.setPointSizeF(font().pointSizeF() * 0.92);
        painter.setFont(numbers);
        if (!rider.finishTimeSec) {
            const double wattsPerKg = rider.powerW / rider.riderKg;
            painter.setPen(sprinting(index) ? kSprint : muted);
            painter.drawText(wkgCell, Qt::AlignVCenter | Qt::AlignRight,
                             QStringLiteral("%1 W/kg").arg(wattsPerKg, 0, 'f', 1));
        }
        painter.setPen(muted);
        QString right;
        if (rider.isYou)
            right = rider.finishTimeSec ? raceClock(*rider.finishTimeSec) : QString();
        else if (rider.finishTimeSec && !you.finishTimeSec)
            right = raceClock(*rider.finishTimeSec);
        else if (const int laps = m_race->lapsToYou(index); laps != 0)
            right = (laps > 0 ? QStringLiteral("+") : QStringLiteral("−"))
                    + (std::abs(laps) == 1 ? tr("1 lap") : tr("%1 laps").arg(std::abs(laps)));
        else
            right = gapText(m_race->gapToYouSec(index));
        painter.drawText(gapCell, Qt::AlignVCenter | Qt::AlignRight, right);
        y += kRowHeight;
    }
}

qint64 RaceView::messageClockMs() const
{
    return m_previewMessageMs.value_or(QDateTime::currentMSecsSinceEpoch());
}

void RaceView::addGroupMessage(const QString &name, const QString &text, RacePose::Gesture gesture)
{
    constexpr int kMostMessages = 3;
    constexpr qint64 kShownMs = 10000;
    const qint64 nowMs = messageClockMs();
    m_groupMessages.append({name, text, nowMs, nowMs + kShownMs, gesture});
    if (m_groupMessages.size() > kMostMessages)
        m_groupMessages.removeFirst();
}

QFont RaceView::speechFont() const
{
    QFont words = font();
    words.setBold(true);
    words.setPointSizeF(font().pointSizeF() * 1.05);
    return words;
}

void RaceView::say(int rider, const QString &text)
{
    if (rider <= 0 || rider >= m_race->riders().size() || text.trimmed().isEmpty())
        return;   // your own words are on the right
    constexpr double kMostWidthPx = 190.0;
    Speech speech;
    speech.rider = rider;
    speech.words = SpeechBubble::wrap(text, speechFont(), kMostWidthPx);
    speech.untilMs = messageClockMs() + SpeechBubble::shownMs(text);
    m_speeches.removeIf([rider](const Speech &before) { return before.rider == rider; });
    m_speeches.prepend(speech);
}

void RaceView::gesture(int rider, RacePose::Gesture gesture)
{
    if (rider >= 0 && rider < m_race->riders().size())
        m_gestures.insert(rider, {gesture, messageClockMs(), {}, 0.0});
}

QRectF RaceView::speechRect(int rider) const
{
    for (const Speech &speech : std::as_const(m_speeches))
        if (speech.rider == rider && speech.shownAtMs && !speech.leavingAtMs)
            return speech.box;
    return {};
}

// Someone beside you would come and go with every half metre: they leave a little later than they come.
void RaceView::placeSpeaker(int rider, const QPointF &headPx, double pxPerM, double aheadM, bool clear) const
{
    constexpr double kFurthestM = 60.0;
    constexpr double kComesAtM = -0.3;
    constexpr double kGoesAtM = -1.2;
    if (const auto gesturing = m_gestures.find(rider); gesturing != m_gestures.end()) {
        gesturing->headPx = headPx;
        gesturing->pxPerM = clear && aheadM < kFurthestM && aheadM > kGoesAtM ? pxPerM : 0.0;
    }
    for (Speech &speech : m_speeches) {
        if (speech.rider != rider)
            continue;
        const bool isUp = speech.shownAtMs && !speech.leavingAtMs;
        speech.inSight = clear && aheadM < kFurthestM && aheadM > (isUp ? kGoesAtM : kComesAtM);
        speech.headPx = headPx;
        speech.pxPerM = pxPerM;
    }
}

void RaceView::paintEmoticons(QPainter &painter) const
{
    const qint64 nowMs = messageClockMs();
    for (int rider = 0; rider < m_race->riders().size(); ++rider) {
        const auto gesturing = m_gestures.find(rider);
        if (gesturing == m_gestures.end())
            continue;
        const double sec = static_cast<double>(nowMs - gesturing->sinceMs) / 1000.0;
        const bool waves = gesturing->gesture == RacePose::Gesture::Wave;
        const double lasts = waves ? RacePose::kWaveSec : RacePose::kFistSec;
        if (sec >= lasts) {
            m_gestures.erase(gesturing);
            continue;
        }
        if (gesturing->pxPerM <= 0.0)
            continue;
        // Pops up a little too big, moves with the arm, floats up as it goes.
        constexpr double kPopSec = 0.28;
        constexpr double kGoSec = 0.45;
        const double in = std::clamp(sec / kPopSec, 0.0, 1.0);
        const double pop = in + 0.45 * std::sin(M_PI * in) * in;
        const double out = std::clamp((sec - lasts + kGoSec) / kGoSec, 0.0, 1.0);
        const RacePose::ArmUp arm = RacePose::armUpAt(gesturing->gesture, sec);
        const double sizePx = std::clamp(0.62 * gesturing->pxPerM, 30.0, 66.0);
        // Over a name; beside you, where it hides nobody ahead.
        const QPointF centre = rider == 0 ? gesturing->headPx + QPointF(0.42 * gesturing->pxPerM + 0.5 * sizePx, -0.1 * sizePx)
                                          : gesturing->headPx - QPointF(0.0, 26.0 + 0.5 * sizePx);
        painter.save();
        painter.translate(centre - QPointF(0.0, 0.5 * sizePx * out));
        painter.scale(pop * (1.0 + 0.16 * arm.pump), pop * (1.0 + 0.16 * arm.pump));
        painter.rotate(20.0 * arm.swing);
        painter.setOpacity(1.0 - out);
        paintEmoticon(painter, QRectF(-0.5 * sizePx, -0.5 * sizePx, sizePx, sizePx), gesturing->gesture);
        painter.restore();
    }
}

void RaceView::paintSpeeches(QPainter &painter, const QRectF &mapArea) const
{
    if (m_speeches.isEmpty())
        return;
    const qint64 nowMs = messageClockMs();
    const QRectF free(QPointF(progressPanelRect(mapArea).right() + 14.0, nowCardRect(mapArea).bottom() + 10.0),
                      QPointF(standingsRect(mapArea).left() - 14.0, mapArea.bottom()));
    constexpr int kMostAtOnce = 2;   // the road stays in view
    // Over the name, on one side of the rider.
    const auto boxOf = [&free](const Speech &speech, int side) {
        constexpr double kOverNamePx = 40.0;
        QRectF box(QPointF(0, 0), speech.words.size);
        box.moveCenter({speech.easedHeadPx.x() + side * box.width() * 0.45, 0.0});
        box.moveBottom(speech.easedHeadPx.y() - kOverNamePx);
        box.moveLeft(std::clamp(box.left(), free.left(), std::max(free.left(), free.right() - box.width())));
        box.moveTop(std::max(box.top(), free.top()));
        return box;
    };
    const auto meet = [](const QRectF &one, const QRectF &other) { return one.adjusted(-6, -6, 6, 6).intersects(other); };
    QVector<QRectF> taken;
    for (Speech &speech : m_speeches) {
        bool stays = speech.inSight && nowMs < speech.untilMs && taken.size() < kMostAtOnce && free.width() > speech.words.size.width();
        if (speech.inSight) {
            constexpr double kEaseMs = 90.0;
            const bool first = !speech.shownAtMs;
            const double share = first ? 1.0 : 1.0 - std::exp(-static_cast<double>(nowMs - speech.easedAtMs) / kEaseMs);
            speech.easedHeadPx += (speech.headPx - speech.easedHeadPx) * share;
            speech.easedAtMs = nowMs;
            if (first) {
                // Off the middle of the road, unless someone's words are there already.
                speech.side = speech.headPx.x() < mapArea.center().x() ? -1 : 1;
                const auto busy = [&](int side) {
                    return std::any_of(m_speeches.cbegin(), m_speeches.cend(), [&](const Speech &other) {
                        return other.rider != speech.rider && other.shownAtMs && !other.leavingAtMs && meet(other.box, boxOf(speech, side));
                    });
                };
                if (busy(speech.side) && !busy(-speech.side))
                    speech.side = -speech.side;
            }
            const QRectF box = boxOf(speech, speech.side);
            double lift = 0.0;
            for (const QRectF &other : std::as_const(taken))
                if (meet(other, box.translated(0.0, -lift)))
                    lift = box.bottom() - other.top() + 10.0;
            stays = stays && box.top() - lift >= free.top();
            if (stays)
                speech.lift += (lift - speech.lift) * share;
            speech.box = box.translated(0.0, -speech.lift);
        }
        if (stays && (!speech.shownAtMs || speech.leavingAtMs)) {
            speech.shownAtMs = nowMs;
            speech.leavingAtMs.reset();
        } else if (!stays && speech.shownAtMs && !speech.leavingAtMs) {
            speech.leavingAtMs = nowMs;
        }
        if (static_cast<double>(nowMs - speech.leavingAtMs.value_or(nowMs)) >= SpeechBubble::kLeaveMs) {
            speech.shownAtMs.reset();   // back in sight in time, it pops up again
            speech.leavingAtMs.reset();
        }
        if (stays)
            taken.append(speech.box);
    }
    // The latest on top: no tail crosses its words.
    std::for_each(m_speeches.crbegin(), m_speeches.crend(), [&](const Speech &speech) {
        if (!speech.shownAtMs)
            return;
        const QPointF mouth = speech.easedHeadPx + QPointF(speech.side * 0.16 * speech.pxPerM, 0.12 * speech.pxPerM);
        SpeechBubble::paint(painter, speech.box, mouth, speech.words, speechFont(), static_cast<double>(nowMs - *speech.shownAtMs),
                            speech.leavingAtMs ? static_cast<double>(nowMs - *speech.leavingAtMs) : -1.0);
    });
    m_speeches.removeIf([nowMs](const Speech &speech) { return nowMs > speech.untilMs + static_cast<qint64>(SpeechBubble::kLeaveMs) + 100; });
}

// The room, everyone's power against their target, then what was just said:
// messages show for a few seconds and leave the road clear again.
void RaceView::paintGroupCard(QPainter &painter, const QRectF &mapArea) const
{
    const QRectF area = standingsRect(mapArea);
    const QColor panel(0x12, 0x18, 0x22);
    auto shade = [&](int alpha) { QColor colour = panel; colour.setAlpha(alpha); return colour; };

    const QRectF header(area.left(), area.top(), area.width(), 48);
    painter.setPen(Qt::NoPen);
    painter.setBrush(shade(220));
    painter.drawRoundedRect(header, 6, 6);
    painter.setBrush(kYou);
    painter.drawRect(QRectF(header.left(), header.top() + 4, 3, header.height() - 8));
    QFont titleFont = font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(font().pointSizeF() * 1.15);
    QFont smallFont = font();
    smallFont.setPointSizeF(font().pointSizeF() * 0.9);
    const QRectF titleCell = header.adjusted(14, 4, -12, -20);
    painter.setFont(titleFont);
    painter.setPen(Qt::white);
    painter.drawText(titleCell, Qt::AlignLeft | Qt::AlignVCenter, m_groupCard.rows.size() == 1 ? tr("1 rider") : tr("%1 riders").arg(m_groupCard.rows.size()));
    painter.drawText(titleCell, Qt::AlignRight | Qt::AlignVCenter, m_groupCard.code);
    m_groupCodeRect = m_groupCard.code.isEmpty() ? QRectF() : header;
    painter.setFont(smallFont);
    painter.setPen(QColor(0xee, 0xf1, 0xf5, 190));
    painter.drawText(header.adjusted(14, 26, -12, -4), Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetrics(smallFont).elidedText(m_groupCard.status, Qt::ElideRight, static_cast<int>(header.width()) - 26));

    // Messages keep their room under the rows, however many ride.
    const qint64 nowMs = messageClockMs();
    constexpr double kMessagePadPx = 8.0;
    const double textWidth = area.width() - 2 * kMessagePadPx;
    struct Bubble { QString text; double height; double opacity; double offRight; double glow; RacePose::Gesture gesture; };
    // In from the right edge, lit up at first: noticed from the corner of an eye.
    constexpr double kSlideMs = 450.0;
    constexpr double kGlowMs = 2500.0;
    QVector<Bubble> bubbles;
    double bubblesHeight = 0.0;
    for (const GroupMessage &message : m_groupMessages) {
        if (message.untilMs <= nowMs)
            continue;
        const bool emote = message.gesture != RacePose::Gesture::None;
        const QString text = message.name.isEmpty() || emote ? message.name + message.text : message.name + QStringLiteral(": ") + message.text;
        const double height = QFontMetricsF(font()).boundingRect(QRectF(0, 0, textWidth, 400), Qt::TextWrapAnywhere | Qt::TextWordWrap, text).height()
            + 2 * kMessagePadPx;
        const auto ageMs = static_cast<double>(nowMs - message.shownMs);
        const double toCome = 1.0 - std::clamp(ageMs / kSlideMs, 0.0, 1.0);
        bubbles.append({text, height, std::clamp(static_cast<double>(message.untilMs - nowMs) / kMessageFadeMs, 0.0, 1.0),
                        toCome * toCome * toCome * (width() - area.left()), 1.0 - std::clamp((ageMs - kSlideMs) / kGlowMs, 0.0, 1.0), message.gesture});
        bubblesHeight += height + 4;
    }

    double y = header.bottom() + 4;
    const int fit = std::max(1, static_cast<int>((area.bottom() - y - bubblesHeight - (m_groupCard.emotes ? kRowHeight + 4 : 0)) / kRowHeight));
    const int riders = static_cast<int>(m_groupCard.rows.size());
    const int shown = riders <= fit ? riders : std::max(1, fit - 1);
    for (int at = 0; at < shown; ++at) {
        const GroupCard::Row &rider = m_groupCard.rows.at(at);
        const QRectF row(area.left(), y, area.width(), kRowHeight - 2);
        painter.setPen(Qt::NoPen);
        painter.setBrush(rider.isYou ? QColor(0xe8, 0x7a, 0x1e, 225) : shade(150));
        painter.drawRoundedRect(row, 5, 5);
        painter.setBrush(rider.colour);
        painter.drawRoundedRect(QRectF(row.left() + 5, row.top() + 6, 4, row.height() - 12), 2, 2);
        QFont rowFont = font();
        rowFont.setPointSizeF(font().pointSizeF() * 1.1);
        rowFont.setBold(rider.isYou);
        QFont numbers = font();
        numbers.setBold(rider.isYou);
        painter.setPen(rider.dimmed ? QColor(0xee, 0xf1, 0xf5, 150) : QColor(Qt::white));
        painter.setFont(numbers);
        QRectF cell = row.adjusted(16, 0, -8, 0);
        painter.drawText(cell, Qt::AlignRight | Qt::AlignVCenter, rider.numbers);
        if (!rider.flag.isEmpty()) {
            constexpr double kFlagHighPx = 13.0;
            constexpr double kFlagWidePx = kFlagHighPx * 4.0 / 3.0;
            CountryFlags::paint(painter, QRectF(cell.left() + 2, row.center().y() - kFlagHighPx / 2.0, kFlagWidePx, kFlagHighPx), rider.flag);
            cell.adjust(kFlagWidePx + 9, 0, 0, 0);
        }
        painter.setFont(rowFont);
        const double nameWidth = cell.width() - QFontMetricsF(numbers).horizontalAdvance(rider.numbers) - 10;
        const double gapWidth = rider.gap.isEmpty() ? 0.0 : QFontMetricsF(smallFont).horizontalAdvance(rider.gap) + 8;
        const QString name = QFontMetrics(rowFont).elidedText(rider.name, Qt::ElideRight, static_cast<int>(nameWidth - gapWidth));
        painter.drawText(cell, Qt::AlignLeft | Qt::AlignVCenter, name);
        if (gapWidth > 0.0) {
            painter.setFont(smallFont);
            painter.setPen(QColor(0xee, 0xf1, 0xf5, 190));
            painter.drawText(cell.adjusted(QFontMetricsF(rowFont).horizontalAdvance(name) + 8, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, rider.gap);
        }
        y += kRowHeight;
    }
    if (shown < riders) {
        const QRectF more(area.left(), y, area.width(), kGapRowHeight - 2);
        painter.setPen(Qt::NoPen);
        painter.setBrush(shade(110));
        painter.drawRoundedRect(more, 5, 5);
        painter.setFont(smallFont);
        painter.setPen(QColor(0xee, 0xf1, 0xf5, 200));
        painter.drawText(more, Qt::AlignCenter, tr("··· %n more", nullptr, riders - shown));
        y += kGapRowHeight;
    }
    m_emoteRects = {};
    if (m_groupCard.emotes) {
        const double half = (area.width() - 4) / 2.0;
        const bool waits = m_groupCard.emoteWaitSec > 0;
        painter.setFont(font());
        for (const bool bye : {false, true}) {
            const QRectF button(area.left() + (bye ? half + 4 : 0.0), y + 2, half, kRowHeight - 2);
            m_emoteRects.at(bye ? 1 : 0) = button;
            painter.setPen(QPen(QColor(0xee, 0xf1, 0xf5, waits ? 40 : 110), 1));
            painter.setBrush(shade(waits ? 110 : 200));
            painter.drawRoundedRect(button, 5, 5);
            painter.setPen(QColor(0xee, 0xf1, 0xf5, waits ? 110 : 240));
            const QString wait = m_groupCard.emoteWaitSec >= 60 ? tr("%1 min").arg((m_groupCard.emoteWaitSec + 59) / 60) : tr("%1 s").arg(m_groupCard.emoteWaitSec);
            painter.drawText(button, Qt::AlignCenter, waits ? wait : QString());
            if (!waits) {
                constexpr double kIconPx = 20.0;
                constexpr double kGapPx = 7.0;
                const QString key = bye ? tr("B") : tr("E");
                const double left = button.center().x() - (kIconPx + kGapPx + QFontMetricsF(font()).horizontalAdvance(key)) / 2.0;
                paintEmoticon(painter, QRectF(left, button.center().y() - kIconPx / 2.0, kIconPx, kIconPx), bye ? RacePose::Gesture::Wave : RacePose::Gesture::Fist);
                painter.drawText(button.adjusted(left + kIconPx + kGapPx - button.left(), 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter, key);
            }
        }
        y += kRowHeight + 4;
    }
    y += 4;
    painter.setFont(font());
    for (const Bubble &bubble : std::as_const(bubbles)) {
        painter.setOpacity(bubble.opacity);
        const QRectF box(area.left() + bubble.offRight, y, area.width(), bubble.height);
        painter.setPen(Qt::NoPen);
        painter.setBrush(shade(215));
        painter.drawRoundedRect(box, 8, 8);
        if (bubble.glow > 0.0) {
            painter.setBrush(QColor(0xe8, 0x7a, 0x1e, static_cast<int>(235 * bubble.glow)));
            painter.drawRoundedRect(box, 8, 8);
        }
        painter.setPen(Qt::white);
        painter.drawText(box.adjusted(kMessagePadPx, kMessagePadPx, -kMessagePadPx, -kMessagePadPx),
                         Qt::AlignLeft | Qt::AlignTop | Qt::TextWrapAnywhere | Qt::TextWordWrap, bubble.text);
        if (bubble.gesture != RacePose::Gesture::None) {
            const double sizePx = bubble.height - 6.0;
            paintEmoticon(painter, QRectF(box.left() + kMessagePadPx + QFontMetricsF(font()).horizontalAdvance(bubble.text) + 7.0, box.center().y() - sizePx / 2.0, sizePx, sizePx), bubble.gesture);
        }
        y += bubble.height + 4;
    }
    painter.setOpacity(1.0);
}

void RaceView::paintProfile(QPainter &painter, const QRectF &area) const
{
    const RaceCourse &course = m_race->course();
    const RaceSimulation::Rider &you = m_race->you();
    const QColor cardColour(0x12, 0x18, 0x22);

    double low = 1e9;
    double high = -1e9;
    for (const RaceCourse::Point &point : course.points()) {
        low = std::min(low, point.elevationM);
        high = std::max(high, point.elevationM);
    }
    // Keep gentle courses looking gentle: at least 60 m of vertical range.
    const double span = std::max(60.0, high - low);
    // The top strip is kept for the grade label, so it never covers the hill.
    const QRectF plot = area.adjusted(12, 30, -12, -10);
    // The whole road; on a loop (many laps would squeeze each into a
    // sliver) or an endless road, the lap (or the way) you are on, the
    // others shown where they are on theirs.
    double from = 0.0;
    double to = course.totalDistanceM();
    const bool oneLeg = m_workoutMode || course.isLoop();
    const double legM = m_workoutMode ? legDistanceM(course) : course.lapDistanceM();
    if (oneLeg) {
        double leg = std::floor(std::max(0.0, you.distanceM) / legM);
        if (!m_workoutMode)
            leg = std::min(leg, static_cast<double>(course.laps() - 1));
        from = leg * legM;
        to = from + legM;
    }
    auto onShownLeg = [&](double distance) { return oneLeg ? from + std::fmod(std::max(0.0, distance), legM) : distance; };
    const double total = to - from;
    auto toX = [&](double distance) { return plot.left() + plot.width() * std::clamp((distance - from) / total, 0.0, 1.0); };
    auto toY = [&](double elevation) { return plot.bottom() - plot.height() * (elevation - low) / span; };

    // Bands scale with the course so a long climb reads as sections, not noise.
    const double segmentM = std::max(kProfileMinSegmentM, course.lapDistanceM() / kProfileBands);
    painter.setPen(Qt::NoPen);
    painter.setRenderHint(QPainter::Antialiasing, false);   // no seams between bands
    const int bands = static_cast<int>(std::ceil(total / segmentM));
    for (int band = 0; band < bands; ++band) {
        const double bandFrom = from + band * segmentM;
        const double bandTo = std::min(to, bandFrom + segmentM);
        const double grade = (course.elevationAt(bandTo) - course.elevationAt(bandFrom)) / (bandTo - bandFrom);
        QPolygonF shape;
        shape << QPointF(toX(bandFrom), plot.bottom()) << QPointF(toX(bandFrom), toY(course.elevationAt(bandFrom)))
              << QPointF(toX(bandTo), toY(course.elevationAt(bandTo))) << QPointF(toX(bandTo), plot.bottom());
        painter.setBrush(gradeColor(grade));
        painter.drawPolygon(shape);
    }
    painter.setRenderHint(QPainter::Antialiasing, true);

    for (int index = static_cast<int>(m_race->riders().size()) - 1; index >= 1; --index) {
        const RaceSimulation::Rider &rider = m_race->riders().at(index);
        const double distance = onShownLeg(alongRoad(course, rider.distanceM));
        if (rider.away || distance < from || distance > to)
            continue;
        painter.setBrush(kRider);
        painter.setPen(QPen(cardColour, 1));
        painter.drawEllipse(QPointF(toX(distance), toY(course.elevationAt(distance)) - 2), 3.0, 3.0);
    }
    // At the finish line itself, the end of the lap (not the start of the next).
    const double yourDistance = oneLeg && you.distanceM >= to ? to : onShownLeg(you.distanceM);
    painter.setPen(QPen(kYou, 2));
    painter.drawLine(QPointF(toX(yourDistance), plot.top()), QPointF(toX(yourDistance), plot.bottom()));
    painter.setBrush(kYou);
    painter.setPen(QPen(cardColour, 1.5));
    painter.drawEllipse(QPointF(toX(yourDistance), toY(course.elevationAt(yourDistance)) - 2), 5.0, 5.0);

    // Grade where you are, riding along your line (on water there is none).
    if (course.onWater())
        return;
    const double grade = shownGrade(yourDistance);
    QFont tagFont = font();
    tagFont.setBold(true);
    const QString tagText = (course.surfaceAt(yourDistance) == RaceCourse::Surface::Cobbles ? tr("Cobbles %1 %") : tr("Grade %1 %"))
                                .arg(grade * 100.0, 0, 'f', 1);
    const QSizeF tagSize(QFontMetricsF(tagFont).horizontalAdvance(tagText) + 14, 20);
    const double lineX = toX(yourDistance);
    // Beside the line, switching sides near the right edge.
    const double tagLeft = lineX + 8 + tagSize.width() <= plot.right() ? lineX + 8 : lineX - 8 - tagSize.width();
    const QRectF tag(QPointF(std::max(plot.left(), tagLeft), area.top() + 4), tagSize);
    painter.setPen(Qt::NoPen);
    painter.setBrush(gradeColor(grade));
    painter.drawRoundedRect(tag, 5, 5);
    painter.setFont(tagFont);
    painter.setPen(QColor(0x1d, 0x1d, 0x1d));
    painter.drawText(tag, Qt::AlignCenter, tagText);
}

void RaceView::paintFinish(QPainter &painter, const QRectF &area) const
{
    const RaceSimulation::Rider &you = m_race->you();
    const double boxHeight = m_finishCompared ? 134 : 110;
    const QRectF box(area.center().x() - 170, area.center().y() - boxHeight / 2, 340, boxHeight);
    painter.setPen(QPen(kYou, 2));
    painter.setBrush(palette().color(QPalette::Base));
    painter.drawRoundedRect(box, 10, 10);

    QFont big = font();
    big.setBold(true);
    big.setPointSizeF(font().pointSizeF() * 1.8);
    painter.setFont(big);
    painter.setPen(palette().color(QPalette::Text));
    painter.drawText(box.adjusted(0, 14, 0, 0), Qt::AlignHCenter | Qt::AlignTop,
                     m_race->joinedLate() ? tr("Finished") : tr("Finished %1").arg(ordinal(m_race->yourPosition())));
    painter.setFont(font());
    painter.setPen(palette().color(QPalette::PlaceholderText));
    const double finish = you.finishTimeSec.value_or(0.0);
    painter.drawText(box.adjusted(0, 0, 0, m_finishCompared ? -42 : -18), Qt::AlignHCenter | Qt::AlignBottom,
                     m_race->joinedLate() ? tr("Joined at %1 km").arg(m_race->joinedAtM() / 1000.0, 0, 'f', 1)
                                          : tr("%1 of %2 riders · %3").arg(ordinal(m_race->yourPosition()))
                         .arg(m_race->fieldSize())
                         .arg(raceClock(finish)));
    if (!m_finishCompared)
        return;
    QString verdict;
    QColor colour = m_race->isTimeTrial() ? kRideGhost : kGhost;
    if (!m_finishPreviousBest) {
        verdict = m_race->isTimeTrial() ? tr("Your first time trial here: next time it is your ghost") : tr("Your first ride here");
    } else if (finish < *m_finishPreviousBest) {
        verdict = tr("New course best! %1").arg(gapText(finish - *m_finishPreviousBest));
        colour = kDraft;
    } else {
        verdict = tr("%1 on your best (%2)").arg(gapText(finish - *m_finishPreviousBest), raceClock(*m_finishPreviousBest));
    }
    QFont bold = font();
    bold.setBold(true);
    painter.setFont(bold);
    painter.setPen(colour);
    painter.drawText(box.adjusted(0, 0, 0, -16), Qt::AlignHCenter | Qt::AlignBottom, verdict);
}

void RaceView::setWorkoutProfile(const Workout &workout)
{
    m_workout = std::make_shared<const Workout>(workout);
    m_workoutProfile = QPixmap();
    m_workoutCardHidden = AppSettings::read(QSettings(), SettingKeys::WorkoutDialog::CourseWorkoutCardHidden);
    update();
}

void RaceView::clearWorkout()
{
    m_workout.reset();
    m_cue.clear();
    m_intervalSummary = {};
    update();
}

void RaceView::setWorkoutCardHidden(bool hidden)
{
    m_workoutCardHidden = hidden;
    QSettings settings;
    AppSettings::write(settings, SettingKeys::WorkoutDialog::CourseWorkoutCardHidden, hidden);
    update();
}

void RaceView::showCue(const QString &message, int seconds)
{
    m_cue = message;
    m_cueUntilMs = QDateTime::currentMSecsSinceEpoch() + 1000LL * std::max(1, seconds);
    update();
}

void RaceView::showIntervalSummary(const IntervalSummary &summary)
{
    m_intervalSummary = summary;
    m_intervalSummaryUntilMs = QDateTime::currentMSecsSinceEpoch() + 1000LL * IntervalSummary::kShownSeconds;
    update();
}

void RaceView::showNotice(const QString &notice, int seconds)
{
    m_notice = notice;
    m_noticeUntilMs = QDateTime::currentMSecsSinceEpoch() + 1000LL * seconds;
    update();
}

namespace {
constexpr double kWorkoutCardHeight = 238.0;
constexpr double kWorkoutPillHeight = 34.0;

QString targetText(const RaceView::WorkoutCard &card)
{
    return card.targetWatts > 0 ? RaceView::tr("%1 W").arg(card.targetWatts) : RaceView::tr("Free");
}

QString workoutPillText(const RaceView::WorkoutCard &card)
{
    return QStringLiteral("\u25b8  ") + RaceView::tr("%1 \u00b7 %2 left").arg(targetText(card), RaceView::clockText(card.secondsLeft));
}
} // namespace

QRectF RaceView::workoutCardRect(const QRectF &mapArea) const
{
    const double top = profileRect(mapArea).bottom() + 10;
    if (!m_workoutCardHidden)
        return {mapArea.left() + 12, top, 260, kWorkoutCardHeight};
    QFont pillFont = font();
    pillFont.setBold(true);
    const double width = QFontMetricsF(pillFont).horizontalAdvance(workoutPillText(m_workoutCard)) + 28;
    return {mapArea.left() + 12, top, std::min(260.0, width), kWorkoutPillHeight};
}

double RaceView::paintWorkoutCard(QPainter &painter, const QRectF &mapArea) const
{
    const QRectF card = workoutCardRect(mapArea);
    QColor fill = palette().color(QPalette::Base);
    fill.setAlpha(235);
    painter.setPen(QPen(palette().color(QPalette::Mid), 1));
    painter.setBrush(fill);
    painter.drawRoundedRect(card, 10, 10);
    const QColor text = palette().color(QPalette::Text);
    const QColor muted = palette().color(QPalette::PlaceholderText);
    const QColor zoneColour = m_workoutCard.zone >= 0 ? PowerZones::color(m_workoutCard.zone) : kProgress;

    if (m_workoutCardHidden) {
        // One line: click it to bring the card back.
        m_workoutCardToggleRect = card;
        QFont pillFont = font();
        pillFont.setBold(true);
        painter.setFont(pillFont);
        painter.setPen(text);
        painter.drawText(card, Qt::AlignCenter, workoutPillText(m_workoutCard));
        painter.setFont(font());
        return card.bottom();
    }

    const QRectF inner = card.adjusted(14, 10, -14, -12);
    // Hide: a word and a chevron in the corner, away from the controls.
    QFont hideFont = font();
    hideFont.setPointSizeF(font().pointSizeF() * 0.85);
    const QString hideText = tr("Hide");
    const double hideWidth = QFontMetricsF(hideFont).horizontalAdvance(hideText) + 25;
    m_workoutCardToggleRect = QRectF(inner.right() - hideWidth + 4, inner.top() - 4, hideWidth, 24);
    painter.setFont(hideFont);
    painter.setPen(muted);
    const QRectF hideLabel = m_workoutCardToggleRect.adjusted(0, 0, -17, 0);
    painter.drawText(hideLabel, Qt::AlignRight | Qt::AlignVCenter, hideText);
    {
        const QPointF tip(m_workoutCardToggleRect.right() - 7, m_workoutCardToggleRect.center().y() - 2);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(muted, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPolyline(QPolygonF({tip + QPointF(-4, 4), tip, tip + QPointF(4, 4)}));
    }

    QFont labelFont = font();
    labelFont.setPointSizeF(font().pointSizeF() * 0.9);
    labelFont.setLetterSpacing(QFont::PercentageSpacing, 106);
    painter.setFont(labelFont);
    QString heading = tr("INTERVAL %1 / %2").arg(m_workoutCard.interval).arg(m_workoutCard.intervalCount);
    if (!m_workoutCard.zoneLabel.isEmpty())
        heading += QStringLiteral(" \u00b7 ") + m_workoutCard.zoneLabel.toUpper();
    const QRectF headingRow(inner.left(), inner.top(), m_workoutCardToggleRect.left() - inner.left() - 6, 20);
    painter.drawText(headingRow, Qt::AlignLeft | Qt::AlignVCenter,
                     QFontMetricsF(labelFont).elidedText(heading, Qt::ElideRight, headingRow.width()));

    QFont big = font();
    big.setBold(true);
    big.setPointSizeF(font().pointSizeF() * 2.3);
    painter.setFont(big);
    painter.setPen(text);
    const QString watts = targetText(m_workoutCard);
    // Two columns: the target over its % FTP, the time left over its label.
    const QRectF bigRow(inner.left(), headingRow.bottom() + 2, inner.width(), 56);
    painter.drawText(bigRow.adjusted(0, -4, 0, -10), Qt::AlignLeft | Qt::AlignVCenter, watts);
    QFont pctFont = font();
    pctFont.setBold(true);
    painter.setFont(pctFont);
    painter.setPen(zoneColour);
    if (m_workoutCard.targetWatts > 0)
        painter.drawText(QRectF(bigRow.left(), bigRow.bottom() - 14, bigRow.width(), 16), Qt::AlignLeft | Qt::AlignVCenter,
                         tr("%1 % FTP").arg(m_workoutCard.targetPctFtp));

    // The interval's time left, large, on the right of the target.
    QFont timerFont = font();
    timerFont.setBold(true);
    timerFont.setPointSizeF(font().pointSizeF() * 2.3);
    painter.setFont(timerFont);
    painter.setPen(QColor(0xff, 0xb0, 0x1f));
    painter.drawText(bigRow.adjusted(0, -4, 0, -10), Qt::AlignRight | Qt::AlignVCenter, clockText(m_workoutCard.secondsLeft));
    painter.setFont(labelFont);
    painter.setPen(muted);
    painter.drawText(QRectF(bigRow.left(), bigRow.bottom() - 14, bigRow.width(), 16), Qt::AlignRight | Qt::AlignVCenter, tr("INTERVAL LEFT"));

    painter.setFont(font());
    const QRectF nextRow(inner.left(), bigRow.bottom() + 4, inner.width(), 18);
    painter.setPen(muted);
    painter.drawText(nextRow, Qt::AlignLeft | Qt::AlignVCenter,
                     m_workoutCard.next.isEmpty() ? tr("Last interval") : m_workoutCard.next);

    // The ride's controls, together along the bottom: easier and harder on
    // the left round how much the workout is changed, the skip on the right.
    constexpr double kButtonM = 28.0;
    const QRectF controlsRow(inner.left(), inner.bottom() - kButtonM, inner.width(), kButtonM);
    const QRectF elapsedRow(inner.left(), controlsRow.top() - 24, inner.width(), 18);
    // A pressed one lights green for a moment, as the top bar's do.
    auto button = [&](const QRectF &rect, CardButton which) {
        if (cardButtonFlashing(which)) {
            QColor glow = kProgress;
            glow.setAlpha(110);
            painter.setPen(QPen(kProgress, 2));
            painter.setBrush(glow);
        } else {
            painter.setPen(QPen(palette().color(QPalette::Mid), 1));
            painter.setBrush(Qt::NoBrush);
        }
        painter.drawRoundedRect(rect, 6, 6);
    };
    m_workoutCardEasierRect = QRectF(controlsRow.left(), controlsRow.top(), 34, kButtonM);
    const QRectF difficultyLabel(m_workoutCardEasierRect.right(), controlsRow.top(), 58, kButtonM);
    m_workoutCardHarderRect = QRectF(difficultyLabel.right(), controlsRow.top(), 34, kButtonM);
    button(m_workoutCardEasierRect, CardButton::Easier);
    button(m_workoutCardHarderRect, CardButton::Harder);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QPen(text, 2.0, Qt::SolidLine, Qt::RoundCap));
    for (const QRectF &rect : {m_workoutCardEasierRect, m_workoutCardHarderRect}) {
        const QPointF c = rect.center();
        painter.drawLine(c + QPointF(-5, 0), c + QPointF(5, 0));
        if (rect == m_workoutCardHarderRect)
            painter.drawLine(c + QPointF(0, -5), c + QPointF(0, 5));
    }
    QFont difficultyFont = font();
    difficultyFont.setBold(true);
    painter.setFont(difficultyFont);
    painter.setPen(m_workoutCard.difficultyPct == 0 ? muted : text);
    painter.drawText(difficultyLabel, Qt::AlignCenter,
                     QStringLiteral("%1%2 %").arg(m_workoutCard.difficultyPct > 0 ? QStringLiteral("+") : QString())
                         .arg(m_workoutCard.difficultyPct));
    m_workoutCardSkipRect = QRectF();
    if (m_workoutCard.canSkip) {
        // Skip to the next interval: the music's "next" glyph and a word.
        QFont skipFont = font();
        const QString skipText = tr("Next");
        const double skipWidth = QFontMetricsF(skipFont).horizontalAdvance(skipText) + 40;
        m_workoutCardSkipRect = QRectF(controlsRow.right() - skipWidth, controlsRow.top(), skipWidth, kButtonM);
        button(m_workoutCardSkipRect, CardButton::Next);
        const QPointF c(m_workoutCardSkipRect.left() + 15, m_workoutCardSkipRect.center().y());
        painter.setPen(Qt::NoPen);
        painter.setBrush(text);
        painter.drawRect(QRectF(c.x() + 3.0, c.y() - 4.5, 2, 9));
        painter.drawPolygon(QPolygonF({c + QPointF(-4.5, -4.5), c + QPointF(2.5, 0), c + QPointF(-4.5, 4.5)}));
        painter.setFont(skipFont);
        painter.setPen(text);
        painter.drawText(m_workoutCardSkipRect.adjusted(26, 0, -8, 0), Qt::AlignLeft | Qt::AlignVCenter, skipText);
    }

    const QRectF profile(inner.left(), nextRow.bottom() + 6, inner.width(), elapsedRow.top() - nextRow.bottom() - 12);
    const qreal ratio = devicePixelRatioF();
    if (m_workoutProfile.isNull() || m_workoutProfile.deviceIndependentSize() != profile.size()) {
        m_workoutProfile = QPixmap((profile.size() * ratio).toSize());
        m_workoutProfile.setDevicePixelRatio(ratio);
        m_workoutProfile.fill(Qt::transparent);
        QPainter profilePainter(&m_workoutProfile);
        WorkoutProfile::paint(&profilePainter, QRectF(QPointF(0, 0), profile.size()), *m_workout, m_zoneBoundsPct);
    }
    painter.drawPixmap(profile.topLeft(), m_workoutProfile);
    // What is done is dimmed; a white line is where you are.
    const double nowX = profile.left() + std::clamp(m_workoutCard.progress, 0.0, 1.0) * profile.width();
    painter.setPen(Qt::NoPen);
    QColor done = fill;
    done.setAlpha(140);
    painter.setBrush(done);
    painter.drawRect(QRectF(profile.left(), profile.top(), nowX - profile.left(), profile.height()));
    painter.setBrush(text);
    painter.drawRect(QRectF(nowX - 1.0, profile.top() - 2, 2.0, profile.height() + 2));

    // How far through the workout: elapsed and share, and what is left.
    painter.setFont(font());
    painter.setPen(text);
    const int sharePct = m_workoutCard.totalSec > 0 ? qRound(100.0 * m_workoutCard.elapsedSec / m_workoutCard.totalSec) : 0;
    painter.drawText(elapsedRow, Qt::AlignLeft | Qt::AlignVCenter,
                     tr("%1 elapsed \u00b7 %2 %").arg(clockText(m_workoutCard.elapsedSec)).arg(sharePct));
    painter.setPen(muted);
    painter.drawText(elapsedRow, Qt::AlignRight | Qt::AlignVCenter,
                     tr("%1 to go").arg(clockText(std::max(0, m_workoutCard.totalSec - m_workoutCard.elapsedSec))));
    return card.bottom();
}

void RaceView::paintIntervalSummary(QPainter &painter, const QRectF &mapArea) const
{
    m_intervalSummaryRect = QRectF();
    const qint64 leftMs = m_intervalSummaryUntilMs - QDateTime::currentMSecsSinceEpoch();
    if (m_intervalSummary.title.isEmpty() || leftMs <= 0)
        return;
    QFont titleFont = font();
    titleFont.setPointSizeF(font().pointSizeF() * 0.9);
    titleFont.setLetterSpacing(QFont::PercentageSpacing, 106);
    QFont powerFont = font();
    powerFont.setBold(true);
    powerFont.setPointSizeF(font().pointSizeF() * 1.5);
    constexpr double kGapPx = 16.0;
    const double powerWidth = QFontMetricsF(powerFont).horizontalAdvance(m_intervalSummary.power);
    const double othersWidth = m_intervalSummary.others.isEmpty()
        ? 0.0 : kGapPx + QFontMetricsF(font()).horizontalAdvance(m_intervalSummary.others);
    const double width = std::max(QFontMetricsF(titleFont).horizontalAdvance(m_intervalSummary.title), powerWidth + othersWidth) + 36;

    // Under the metric card, above the interval messages (paintCue).
    constexpr double kHeightPx = 62.0;
    constexpr double kTimeWarpChipPx = 34.0;
    const QRectF metrics = nowCardRect(mapArea);
    const double top = metrics.bottom() + 10 + (m_timeWarp > 1 ? kTimeWarpChipPx : 0.0);
    const QRectF card(metrics.center().x() - width / 2, top, width, kHeightPx);
    m_intervalSummaryRect = card;

    painter.save();
    painter.setOpacity(std::clamp(static_cast<double>(leftMs) / kMessageFadeMs, 0.0, 1.0));
    QColor fill = palette().color(QPalette::Base);
    fill.setAlpha(235);
    painter.setPen(QPen(m_intervalSummary.colour, 1.5));
    painter.setBrush(fill);
    painter.drawRoundedRect(card, 10, 10);
    painter.setFont(titleFont);
    painter.setPen(palette().color(QPalette::PlaceholderText));
    painter.drawText(QRectF(card.left(), card.top() + 7, card.width(), 18), Qt::AlignCenter, m_intervalSummary.title);
    const QRectF row(card.center().x() - (powerWidth + othersWidth) / 2, card.top() + 27, powerWidth + othersWidth + 1, 28);
    painter.setFont(powerFont);
    painter.setPen(m_intervalSummary.colour);
    painter.drawText(row, Qt::AlignLeft | Qt::AlignVCenter, m_intervalSummary.power);
    painter.setFont(font());
    painter.setPen(palette().color(QPalette::Text));
    painter.drawText(row, Qt::AlignRight | Qt::AlignVCenter, m_intervalSummary.others);
    painter.restore();
}

void RaceView::paintNotice(QPainter &painter, const QRectF &mapArea) const
{
    const qint64 leftMs = m_noticeUntilMs - QDateTime::currentMSecsSinceEpoch();
    if (m_notice.isEmpty() || leftMs <= 0)
        return;
    QFont noticeFont = font();
    noticeFont.setBold(true);
    const double width = QFontMetricsF(noticeFont).horizontalAdvance(m_notice) + 32;
    // Just above where the prompts go (paintMessage).
    const QRectF pill(mapArea.center().x() - width / 2, mapArea.bottom() - 126, width, 32);
    painter.save();
    painter.setOpacity(std::clamp(static_cast<double>(leftMs) / kMessageFadeMs, 0.0, 1.0));
    painter.setPen(QPen(QColor(0xf2, 0xa3, 0x3a), 1));
    painter.setBrush(QColor(20, 20, 24, 225));
    painter.drawRoundedRect(pill, 10, 10);
    painter.setFont(noticeFont);
    painter.setPen(Qt::white);
    painter.drawText(pill, Qt::AlignCenter, m_notice);
    painter.restore();
}

void RaceView::paintCue(QPainter &painter, const QRectF &mapArea) const
{
    const qint64 leftMs = m_cueUntilMs - QDateTime::currentMSecsSinceEpoch();
    if (m_cue.isEmpty() || leftMs <= 0)
        return;
    const double opacity = std::clamp(static_cast<double>(leftMs) / kMessageFadeMs, 0.0, 1.0);
    // Large white type over the road, as in a game: in the middle, just above you.
    const double width = std::min(680.0, mapArea.width() - 2 * kStandingsWidth - 48);
    const QRectF area(mapArea.center().x() - width / 2, mapArea.top() + mapArea.height() * 0.46, width, 90);
    QFont cueFont = font();
    cueFont.setBold(true);
    cueFont.setPointSizeF(font().pointSizeF() * 2.2);
    painter.save();
    painter.setOpacity(opacity);
    painter.setFont(cueFont);
    painter.setPen(QColor(0, 0, 0, 150));
    for (const QPointF offset : {QPointF(0, 2), QPointF(1, 2), QPointF(-1, 2), QPointF(0, 3)})
        painter.drawText(area.translated(offset), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, m_cue);
    painter.setPen(Qt::white);
    painter.drawText(area, Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap, m_cue);
    painter.restore();
}

void RaceView::paintZoneShareBar(QPainter &painter, const QRectF &bar) const
{
    double total = 0.0;
    for (const double seconds : m_zoneSeconds)
        total += seconds;
    if (total <= 0.0)
        return;
    // Only the zones ridden so far, each as long as its share of the time; a
    // zone appears the first time you ride in it.
    constexpr double kGap = 2.0;
    int ridden = 0;
    for (const double seconds : m_zoneSeconds)
        ridden += seconds > 0.0 ? 1 : 0;
    const double width = bar.width() - kGap * (ridden - 1);
    const int now = currentZone();
    double x = bar.left();
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, false);
    for (int zone = 0; zone < m_zoneSeconds.size(); ++zone) {
        const double seconds = m_zoneSeconds.at(zone);
        if (seconds <= 0.0)
            continue;
        const QRectF piece(x, bar.top(), std::max(1.0, width * seconds / total), bar.height());
        QColor colour = PowerZones::color(zone);
        colour.setAlpha(255);
        painter.setPen(Qt::NoPen);
        painter.setBrush(colour);
        painter.drawRect(piece);
        if (zone == now) {
            painter.setPen(QPen(Qt::white, 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(piece.adjusted(0.75, 0.75, -0.75, -0.75));
        }
        x = piece.right() + kGap;
    }
    painter.restore();
}

void RaceView::setTopBarShown(bool shown)
{
    m_topBarShown = shown;
    if (!shown)
        m_topBarRects.fill(QRectF());
    update();
}

void RaceView::setRadioStatus(const QString &status)
{
    QString plain = status;
    plain.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
    plain = plain.trimmed();
    if (plain == m_radioStatus)
        return;
    m_radioStatus = std::move(plain);
    update();
}

namespace {
constexpr qint64 kTopBarAwakeMs = 3000;
} // namespace

void RaceView::mouseMoveEvent(QMouseEvent *event)
{
    m_mouseMovedAtMs = QDateTime::currentMSecsSinceEpoch();
    QWidget::mouseMoveEvent(event);
}

void RaceView::paintTopBar(QPainter &painter, const QRectF &mapArea) const
{
    m_topBarRects.fill(QRectF());
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    constexpr double kRow = 32.0;
    const QColor shadow(0, 0, 0, 150);
    auto textWithShadow = [&](const QRectF &box, int flags, const QString &text, const QColor &colour) {
        painter.setPen(shadow);
        painter.drawText(box.translated(0, 1.5), flags, text);
        painter.setPen(colour);
        painter.drawText(box, flags, text);
    };
    painter.save();

    // Top left: start / pause, then the workout (or the ride time).
    double x = mapArea.left() + 12;
    const double top = mapArea.top() + 12;
    QFont buttonFont = font();
    buttonFont.setBold(true);
    if (m_topBar.start != TopBar::Start::Hidden) {
        const QString text = m_topBar.startText;
        // As wide as its widest label, so Pause / Resume does not resize it.
        const QFontMetricsF buttonMetrics(buttonFont);
        double textWidth = buttonMetrics.horizontalAdvance(text);
        for (const QString &label : {tr("Pause"), tr("Resume")})
            textWidth = std::max(textWidth, buttonMetrics.horizontalAdvance(label));
        const double width = textWidth + 46;
        const QRectF button(x, top, width, kRow);
        painter.setPen(QPen(QColor(0x4f, 0x8f, 0x5e), 1));
        painter.setBrush(QColor(0x2e, 0x52, 0x35, 235));
        painter.drawRoundedRect(button, 7, 7);
        // The icon: pause bars, a play triangle or a stop square.
        const QRectF icon(button.left() + 12, button.center().y() - 6, 12, 12);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0xe6, 0xe6, 0xe6));
        if (m_topBar.start == TopBar::Start::Pause) {
            painter.drawRect(QRectF(icon.left() + 1, icon.top(), 3.5, icon.height()));
            painter.drawRect(QRectF(icon.right() - 4.5, icon.top(), 3.5, icon.height()));
        } else if (m_topBar.start == TopBar::Start::FinishExit) {
            painter.drawRect(icon.adjusted(1, 1, -1, -1));
        } else {
            painter.drawPolygon(QPolygonF({icon.topLeft(), QPointF(icon.right(), icon.center().y()), icon.bottomLeft()}));
        }
        painter.setFont(buttonFont);
        painter.setPen(QColor(0xf2, 0xf2, 0xf2));
        painter.drawText(button.adjusted(30, 0, -10, 0), Qt::AlignLeft | Qt::AlignVCenter, text);
        m_topBarRects[static_cast<std::size_t>(TopBarButton::Start)] = button;
        x = button.right() + 12;
    }
    const double titleRight = nowCardRect(mapArea).left() - 12;
    if (!m_topBar.rideTime.isEmpty() && !showsWorkoutCard()) {
        QFont timeFont = font();
        timeFont.setBold(true);
        timeFont.setPointSizeF(font().pointSizeF() * 1.6);
        painter.setFont(timeFont);
        const double width = QFontMetricsF(timeFont).horizontalAdvance(m_topBar.rideTime) + 4;
        textWithShadow(QRectF(x, top - 2, width, kRow + 4), Qt::AlignLeft | Qt::AlignVCenter, m_topBar.rideTime, QColor(0xff, 0xb0, 0x1f));
        x += width + 10;
    }
    if (!m_topBar.title.isEmpty() && titleRight - x > 40) {
        QFont titleFont = font();
        titleFont.setBold(true);
        titleFont.setPointSizeF(font().pointSizeF() * 1.1);
        painter.setFont(titleFont);
        const QString title = QFontMetricsF(titleFont).elidedText(m_topBar.title, Qt::ElideRight, titleRight - x);
        textWithShadow(QRectF(x, top, titleRight - x, kRow), Qt::AlignLeft | Qt::AlignVCenter, title, Qt::white);
    }

    // Top right: the window, then the music under it; dimmed until the mouse
    // moves, so they stay out of the way of the road.
    const bool awake = now - m_mouseMovedAtMs < kTopBarAwakeMs;
    painter.setOpacity(awake ? 1.0 : 0.4);
    constexpr double kIcon = 30.0;
    constexpr double kGap = 6.0;
    double right = mapArea.right() - 12;
    const QColor &iconFill = kControlFill;
    const QColor &glyph = kControlGlyph;
    auto iconButton = [&](TopBarButton which, double left, double y, bool filled) {
        const QRectF box(left, y, kIcon, kIcon);
        if (filled) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(iconFill);
            painter.drawRoundedRect(box, 7, 7);
        }
        m_topBarRects[static_cast<std::size_t>(which)] = box;
        return box;
    };
    // Close, full screen, settings: drawn, so each sits in the middle of its button.
    QRectF box = iconButton(TopBarButton::Exit, right - kIcon, top, true);
    painter.setPen(QPen(glyph, 1.8, Qt::SolidLine, Qt::RoundCap));
    painter.drawLine(box.center() + QPointF(-5, -5), box.center() + QPointF(5, 5));
    painter.drawLine(box.center() + QPointF(5, -5), box.center() + QPointF(-5, 5));
    right = box.left() - kGap;
    box = iconButton(TopBarButton::Expand, right - kIcon, top, true);
    {
        const QPointF c = box.center();
        painter.setPen(QPen(glyph, 1.6));
        painter.setBrush(Qt::NoBrush);
        for (const QPointF corner : {QPointF(-1, -1), QPointF(1, -1), QPointF(1, 1), QPointF(-1, 1)}) {
            const QPointF tip = c + QPointF(corner.x() * 6, corner.y() * 6);
            painter.drawLine(tip, tip - QPointF(corner.x() * 4, 0));
            painter.drawLine(tip, tip - QPointF(0, corner.y() * 4));
        }
    }
    right = box.left() - kGap;
    box = iconButton(TopBarButton::Config, right - kIcon, top, true);
    {
        const QPointF c = box.center();
        painter.setPen(QPen(glyph, 2.4, Qt::SolidLine, Qt::FlatCap));
        for (int tooth = 0; tooth < 8; ++tooth) {
            const double angle = tooth * M_PI / 4.0;
            painter.drawLine(c + QPointF(std::cos(angle) * 5.0, std::sin(angle) * 5.0),
                             c + QPointF(std::cos(angle) * 7.5, std::sin(angle) * 7.5));
        }
        painter.setPen(QPen(glyph, 2.0));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(c, 4.6, 4.6);
    }
    right = box.left() - kGap;
    box = iconButton(TopBarButton::Camera, right - kIcon, top, true);
    {
        const QPointF c = box.center();
        painter.setPen(Qt::NoPen);
        painter.setBrush(glyph);
        painter.drawRoundedRect(QRectF(c.x() - 8, c.y() - 5, 10.5, 10), 2, 2);
        painter.drawPolygon(QPolygonF({c + QPointF(3.5, -1), c + QPointF(8, -4.5), c + QPointF(8, 4.5), c + QPointF(3.5, 1)}));
    }
    right = box.left() - kGap - 4;
    painter.setFont(buttonFont);
    const QString clock = QLocale().toString(QTime::currentTime(), QLocale::ShortFormat);
    const double clockWidth = QFontMetricsF(buttonFont).horizontalAdvance(clock) + 4;
    textWithShadow(QRectF(right - clockWidth, top, clockWidth, kIcon), Qt::AlignRight | Qt::AlignVCenter, clock, Qt::white);

    // The music: previous, play / pause, next, and the station for a while
    // after it changes.
    const double musicTop = top + kIcon + 8;
    QFont stationFont = font();
    stationFont.setBold(true);
    constexpr double kStationWidth = 150.0;
    const QString station = QFontMetricsF(stationFont).elidedText(m_radioStatus, Qt::ElideRight, kStationWidth);
    const double pillWidth = 3 * kIcon + 2 * 2 + 8;
    const QRectF pill(mapArea.right() - 12 - pillWidth, musicTop, pillWidth, kIcon + 4);
    painter.setPen(Qt::NoPen);
    painter.setBrush(iconFill);
    painter.drawRoundedRect(pill, 9, 9);
    double musicX = pill.left() + 4;
    box = iconButton(TopBarButton::RadioPrevious, musicX, musicTop + 2, false);
    painter.setPen(Qt::NoPen);
    painter.setBrush(glyph);
    {
        const QPointF c = box.center();
        painter.drawRect(QRectF(c.x() - 5.5, c.y() - 5, 2, 10));
        painter.drawPolygon(QPolygonF({c + QPointF(5, -5), c + QPointF(-3, 0), c + QPointF(5, 5)}));
    }
    musicX += kIcon + 2;
    box = iconButton(TopBarButton::RadioPlayPause, musicX, musicTop + 2, false);
    painter.setBrush(QColor(255, 255, 255, 36));
    painter.drawRoundedRect(box, 7, 7);
    painter.setBrush(glyph);
    {
        const QPointF c = box.center();
        if (m_topBar.radioPlaying) {
            painter.drawRect(QRectF(c.x() - 4.5, c.y() - 5.5, 3, 11));
            painter.drawRect(QRectF(c.x() + 1.5, c.y() - 5.5, 3, 11));
        } else {
            painter.drawPolygon(QPolygonF({c + QPointF(-3.5, -6), c + QPointF(5.5, 0), c + QPointF(-3.5, 6)}));
        }
    }
    musicX += kIcon + 2;
    box = iconButton(TopBarButton::RadioNext, musicX, musicTop + 2, false);
    {
        const QPointF c = box.center();
        painter.drawRect(QRectF(c.x() + 3.5, c.y() - 5, 2, 10));
        painter.drawPolygon(QPolygonF({c + QPointF(-5, -5), c + QPointF(3, 0), c + QPointF(-5, 5)}));
    }
    if (!m_radioStatus.isEmpty()) {
        // Under the buttons, so they stay put; dimmed with them.
        painter.setFont(stationFont);
        const QRectF stationRow(pill.right() - kStationWidth, pill.bottom() + 4, kStationWidth, 20);
        textWithShadow(stationRow, Qt::AlignRight | Qt::AlignVCenter, station, Qt::white);
    }
    // A pressed button lights green for a moment, as the gear buttons do,
    // whatever pressed it (mouse, keys or a Zwift Click).
    painter.setOpacity(1.0);
    for (std::size_t index = 0; index < m_topBarRects.size(); ++index) {
        if (index == static_cast<std::size_t>(TopBarButton::Start) || m_topBarRects.at(index).isEmpty()
            || now - m_topBarFlashAtMs.at(index) >= kTopBarFlashMs)
            continue;
        QColor glow = kProgress;
        glow.setAlpha(110);
        painter.setPen(QPen(kProgress, 2));
        painter.setBrush(glow);
        painter.drawRoundedRect(m_topBarRects.at(index).adjusted(1, 1, -1, -1), 7, 7);
    }
    painter.restore();
}

bool RaceView::gearButtonLit(int direction) const
{
    const auto since = m_shifts.sinceMs(direction, messageClockMs());
    return since && *since < kGearFlashMs && m_shifts.lastHand() == GearShifts::handFor(direction);
}

void RaceView::paintGearButtons(QPainter &painter, const QPointF &centre) const
{
    // ▼ Gear 7/24 ▲ under the cadence, level with the zone bar under the power.
    if (!m_gearVisible) {
        m_gearUpRect = QRectF();
        m_gearDownRect = QRectF();
        return;
    }
    constexpr double kButton = 24.0;
    QFont gearFont = font();
    gearFont.setBold(true);
    const QString gearText = tr("Gear %1/%2").arg(m_gear).arg(m_gearCount);
    const double labelWidth = QFontMetricsF(gearFont).horizontalAdvance(tr("Gear %1/%2").arg(88).arg(88)) + 8;
    const double left = centre.x() - (labelWidth + 2 * kButton) / 2;
    m_gearDownRect = QRectF(left, centre.y() - kButton / 2, kButton, kButton);
    const QRectF label(m_gearDownRect.right(), m_gearDownRect.top(), labelWidth, kButton);
    m_gearUpRect = QRectF(label.right(), m_gearDownRect.top(), kButton, kButton);
    auto drawButton = [&](const QRectF &button, int direction) {
        const bool lit = gearButtonLit(direction);
        painter.setPen(Qt::NoPen);
        painter.setBrush(lit ? kProgress : kControlFill);
        painter.drawRoundedRect(button, 6, 6);
        painter.setPen(QPen(lit ? kControlInk : kControlGlyph, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        const QPointF centre = button.center();
        constexpr double kArmPx = 6.0;
        const double tipY = direction > 0 ? -kArmPx / 2 : kArmPx / 2;
        const std::array<QPointF, 3> chevron{centre + QPointF(-kArmPx, -tipY), centre + QPointF(0, tipY), centre + QPointF(kArmPx, -tipY)};
        painter.drawPolyline(chevron.data(), static_cast<int>(chevron.size()));
    };
    drawButton(m_gearDownRect, -1);
    drawButton(m_gearUpRect, 1);
    painter.setFont(gearFont);
    painter.setPen(palette().color(QPalette::Text));
    painter.drawText(label, Qt::AlignCenter, gearText);
}
