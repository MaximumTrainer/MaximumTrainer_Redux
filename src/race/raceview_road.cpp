#include "countryflags.h"
#include "raceview.h"
#include "gpushapes.h"

#include "courseterrainmesh.h"
#include "racecolours.h"
#include "racepose.h"
#include "racescenery.h"
#include "racesimulation.h"
#include "raceweather.h"

#ifndef GC_WASM_BUILD
#include <QtConcurrent/QtConcurrentMap>
#endif
#include <QVarLengthArray>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QPixmap>
#include <QScopeGuard>
#include <QSet>
#include <QLinearGradient>
#include <QMatrix4x4>
#include <QPainter>
#include <QSemaphore>
#include <QThread>
#include <QThreadPool>
#include <QPainterPath>
#include <QRegion>
#include <QRadialGradient>
#include <QTime>
#include <QPolygonF>
#include <QVector3D>

#include <algorithm>
#include <numeric>
#include <array>
#include <atomic>
#include <cmath>
#include <limits>
#include <vector>
#include <functional>
#include <optional>
#include <tuple>

namespace {

// The bottom bracket, on the bike: what a rider's size scales round.
constexpr double kBracketAlongM = -0.05;
constexpr double kBracketUpM = 0.3;

using RaceColours::kDraft;
using RaceColours::kCobbles;
using RaceColours::kRoad;
using RaceColours::kSprint;
using RaceColours::kYou;
const QColor kJersey(0x5f, 0x86, 0xcc);   // darker than the top view's dots, to read on the road
const QColor kSkyTop(0x4a, 0x7f, 0xbf);
const QColor kSkyHorizon(0xb8, 0xd4, 0xec);
const QColor kGrassNear(0x4f, 0x8a, 0x3c);
const QColor kHaze(0x9c, 0xbf, 0x8a);
const QColor kShorts(0x2b, 0x2d, 0x33);
const QColor kTyre(0x1c, 0x1d, 0x20);

constexpr double kRoadHalfWidthM = 3.6;
constexpr double kEdgeLineM = 0.3;   // the painted line along each edge
constexpr double kLaneSpacingM = 1.0;
constexpr int kLanes = 6;
constexpr double kElevationScale = 1.5;   // climbs drawn steeper than they are, so they read as climbs
// A chase camera close behind you, on your line, as in a game.
constexpr double kCameraBackM = 5.0;
constexpr double kCameraUpM = 2.3;
constexpr double kBoatCameraBackM = 10.0;
constexpr double kBoatCameraUpM = 3.6;
constexpr double kLookAheadM = 14.0;
constexpr double kLookAtUpM = 1.0;        // aims a little above the road, so you sit in the lower third
constexpr double kTurnChordM = 12.0;      // the camera faces where the road is 12 m on
constexpr double kCameraSideSec = 0.7;    // how quickly the camera follows you across the road
constexpr double kCameraTurnSec = 0.6;    // how quickly the camera follows a bend
constexpr double kPitchShare = 0.6;       // tilts with 60 % of the slope, so climbs look like ramps
constexpr double kViewDistanceM = 400.0;
constexpr double kNearM = 0.3;
constexpr double kFovDeg = 60.0;
// Wider with speed: as at a crawl up to 25 km/h, 70 degrees from 55 km/h,
// eased over a second and a half so a sprint opens the view rather than jumps it.
constexpr double kFastFovDeg = 70.0;
constexpr double kFovEaseSec = 1.5;
double fovForSpeed(double speedMps)
{
    constexpr double kSlowMps = 25.0 / 3.6;
    constexpr double kFastMps = 55.0 / 3.6;
    const double t = std::clamp((speedMps - kSlowMps) / (kFastMps - kSlowMps), 0.0, 1.0);
    return kFovDeg + (kFastFovDeg - kFovDeg) * t * t * (3.0 - 2.0 * t);
}
constexpr double kNameRangeM = 30.0;
constexpr double kPostSpacingM = 50.0;   // delineators on European roads
constexpr double kTreeSlotM = 13.0;
constexpr double kTreeClearanceM = kRoadHalfWidthM + 2.5;
constexpr double kPostClearanceM = kRoadHalfWidthM + 0.3;
constexpr double kRealVergeWidthM = 14.0;
constexpr double kVergeTableStepM = 2.0;    // the verge's room is worked out this finely along the road   // with real ground around the road, less made-up grass
// The verge banks from the road's edge down (or up) to the ground, then
// lies on the ground itself; what stands on it does the same. The bank runs
// out 4 m for each drawn metre of drop: a short steep one read as a kerb,
// the road standing on a slab over the land.
constexpr double kVergeBankM = 2.0;
constexpr double kTrailHalfWidthM = 1.7;
constexpr float kTrailUpM = 0.04f;   // over the ground, or its triangles would show through
constexpr double kVergeBankMaxM = 8.0;
constexpr double kVergeBankRun = 4.0;
constexpr double kVergeBankProbeM = 6.0;   // where the drawn verge reads the drop
double vergeBankM(double dropDrawnM)
{
    return std::clamp(std::abs(dropDrawnM) * kVergeBankRun, kVergeBankM, kVergeBankMaxM);
}
// Where the ground beside the road is benched (level with it a little way
// out, then its own bank), the verge's bank need only reach that far.
constexpr double kOntoBenchM = 2.0;
// The verge's height \a outFromEdgeM beyond the road's edge, as it is drawn;
// \a groundOut(metres beyond the edge) gives the ground's height there, and
// \a benched whether the ground kOntoBenchM out is benched.
template <typename GroundOut>
double standOnVerge(double roadM, double outFromEdgeM, const GroundOut &groundOut, bool benched)
{
    const double bankM = benched ? kOntoBenchM : vergeBankM((groundOut(kVergeBankProbeM) - roadM) * kElevationScale);
    const double groundM = groundOut(outFromEdgeM);
    if (outFromEdgeM >= bankM)
        return groundM;
    // Both are drawn; where the ground stands over the bank (a cut up the
    // hillside) the ground is what shows.
    return std::max(groundM, roadM + (groundOut(bankM) - roadM) * std::max(0.0, outFromEdgeM / bankM));
}
// The ground's rise a metre east and north at \a map (real metres, not as drawn).
QPointF groundSlope(const RaceScenery::Surroundings &land, const QPointF &map, double probeM = 1.0)
{
    return {(land.heightAt(map + QPointF(probeM, 0.0)) - land.heightAt(map - QPointF(probeM, 0.0))) / (2.0 * probeM),
            (land.heightAt(map + QPointF(0.0, probeM)) - land.heightAt(map - QPointF(0.0, probeM))) / (2.0 * probeM)};
}
// The steepest the ground gets within a bench cell of \a map: a stone on a
// wall's lip or at its foot is as out of place as one on its face.
double steepestNear(const RaceScenery::Surroundings &land, const QPointF &map)
{
    double steepest = 0.0;
    for (const double probeM : {1.0, 3.0, RaceScenery::Surroundings::kBenchStepM}) {
        const QPointF slope = groundSlope(land, map, probeM);
        steepest = std::max(steepest, std::hypot(slope.x(), slope.y()));
    }
    return steepest;
}
// Loose stones and fallen wood lie no steeper than this (real metres a metre;
// about 34 degrees as drawn): steeper is a cut or a crag, and they would slide off it.
constexpr double kSteepestScree = 0.45;
constexpr double kKerbM = 0.13;             // a town pavement stands this far over the road
constexpr double kPavementM = 2.6;          // and reaches this far out from its edge
constexpr double kGrassBucketM = 10.0;       // grass is looked up along the road this finely
constexpr int kGrassTuftsPerMetre = 13;       // each side of the road
constexpr double kGrassReachM = 22.0;        // out from the road's edge
constexpr int kOuterTuftsPerMetre = 4;        // sparser, beyond that
constexpr double kOuterReachM = 60.0;
const QPointF kAround[] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {0.7, 0.7}, {-0.7, 0.7}, {0.7, -0.7}, {-0.7, -0.7}};
constexpr double kEarthRadiusM = 6371000.0;
constexpr double kHairpinSignRangeM = 350.0;
constexpr double kStartGridM = 40.0;  // the furthest back a rider lines up
constexpr double kLeadInM = RaceCourse::kRoadBehindStartM - kStartGridM;   // road drawn behind the start grid
const QColor kGroundHaze(0xa9, 0xc2, 0xd6);

QColor fade(const QColor &near, const QColor &far, double share)
{
    const double t = std::clamp(share, 0.0, 1.0);
    return QColor::fromRgbF(static_cast<float>(near.redF() + (far.redF() - near.redF()) * t),
                            static_cast<float>(near.greenF() + (far.greenF() - near.greenF()) * t),
                            static_cast<float>(near.blueF() + (far.blueF() - near.blueF()) * t));
}

// 0..1, the same for the same slot every lap.
double scatter(qint64 slot, int salt);

// A smooth 0..1 field over the map, cells \a cellM wide: where flowers drift.
double patchField(const QPointF &map, double cellM, int salt)
{
    const double x = map.x() / cellM;
    const double y = map.y() / cellM;
    const auto cellX = static_cast<qint64>(std::floor(x));
    const auto cellY = static_cast<qint64>(std::floor(y));
    auto corner = [&](qint64 dx, qint64 dy) { return scatter((cellX + dx) * 92821 + (cellY + dy) * 68917, salt); };
    const double shareX = x - static_cast<double>(cellX);
    const double shareY = y - static_cast<double>(cellY);
    const double smoothX = shareX * shareX * (3.0 - 2.0 * shareX);
    const double smoothY = shareY * shareY * (3.0 - 2.0 * shareY);
    const double south = corner(0, 0) + (corner(1, 0) - corner(0, 0)) * smoothX;
    const double north = corner(0, 1) + (corner(1, 1) - corner(0, 1)) * smoothX;
    return south + (north - south) * smoothY;
}

double scatter(qint64 slot, int salt)
{
    quint64 x = static_cast<quint64>(slot) * 0x9E3779B97F4A7C15ULL + static_cast<quint64>(salt) * 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 31;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 29;
    return static_cast<double>(x % 10000) / 10000.0;
}

double wrapAngle(double radians)
{
    return std::remainder(radians, 2.0 * M_PI);
}

// Projects points seen by a camera onto the map area.
class Lens
{
public:
    Lens(const QVector3D &eye, const QVector3D &target, const QRectF &area, double fovDeg) : m_area(area)
    {
        m_view.lookAt(eye, target, QVector3D(0, 1, 0));
        m_focalPx = area.height() / 2.0 / std::tan(qDegreesToRadians(fovDeg) / 2.0);
    }

    /// Screen point and depth (m in front of the camera); empty behind it.
    std::optional<std::pair<QPointF, double>> project(const QVector3D &world) const
    {
        const QVector3D seen = m_view.map(world);
        const double depth = -seen.z();
        if (depth < kNearM)
            return std::nullopt;
        return std::make_pair(QPointF(m_area.center().x() + seen.x() * m_focalPx / depth,
                                      m_area.center().y() - seen.y() * m_focalPx / depth),
                              depth);
    }
    /// Metres in front of the camera, negative behind it.
    double depthOf(const QVector3D &world) const { return -m_view.map(world).z(); }
    double pixels(double metres, double depth) const { return metres * m_focalPx / depth; }
    double focalPx() const { return m_focalPx; }
    const QMatrix4x4 &view() const { return m_view; }
    /// Where the level horizon straight ahead sits on screen.
    double horizonY() const
    {
        const QVector3D forward = m_view.inverted().mapVector(QVector3D(0, 0, -1));
        const double level = std::hypot(forward.x(), forward.z());
        const double pitch = std::atan2(forward.y(), level);
        return m_area.center().y() + std::tan(pitch) * m_focalPx;
    }

private:
    QMatrix4x4 m_view;
    QRectF m_area;
    double m_focalPx = 1.0;
};

enum class Pose {
    Seated,
    Climbing,    // out of the saddle at a low cadence, the bike swaying gently
    Sprinting,   // out of the saddle, low over the bars, throwing the bike side to side
};

struct RiderLook {
    QColor jersey;
    int number = 0;            // the place, on the bib: it changes during the race
    int rider = 0;             // which rider, for what never changes (the helmet, the skin)
    int team = 0;              // whose kit: teamOf()
    bool you = false;
    bool robot = false;        // the pace rider
    RiderShape shape;
    double pedalPhase = 0.0;   // radians
    Pose pose = Pose::Seated;
    // How far into the pose the body is, eased so it rises out of the saddle
    // and sits again over a moment rather than snapping (0..1 each, summing to 1 at most).
    double climbShare = 0.0;
    double sprintShare = 0.0;
    bool drafting = false;
    double footDown = 0.0;   // stopped: the left foot on the road, eased in and out (0..1)
    double shelterToYou = 0.0;   // a rider sheltering you: a faint ring under it
    double effort = 0.0;       // RacePose::effortFor()
    double breath = 0.0;       // radians
    double wheelAngle = 0.0;   // radians
    double headTurn = 0.0;     // radians, to the right: into the bend
    RacePose::CobbleJolt jolt;
    double tuckShare = 0.0;    // down for a descent (0..1)
    double dropsShare = 0.0;   // seated with the hands in the drops (0..1)
    RacePose::Drink drink;
    RacePose::ArmUp armUp;
    std::array<double, 2> shiftPush{};   // changing gear, left and right hand: RacePose::shiftPushAt()
    bool ghost = false;   // no shadow, no bib: it is drawn again as a glow
    bool handsOnly = false;   // you, seen from your own eyes: the arms and the bike
    double gripSec = 0.0;     // the scene's clock, for the fingers finding a new grip now and then
};


using RaceScenery::Cover;

// What the local houses add to their walls: shutters on the Riviera and in
// Provence, iron balconies in Paris, wooden ones in the Alps, a cornice in
// New York, stacked balconies on Montreal's plexes.
enum class HouseStyle { Plain, Riviera, Mallorca, Provence, Alpine, Paris, NewYork, Montreal, Flemish };

// Palms, moored boats, scooters and oleanders.
bool isRiviera(HouseStyle style)
{
    return style == HouseStyle::Riviera || style == HouseStyle::Mallorca;
}

// A wall's colour: the map's, nudged towards one of the town's painted
// house colours, each house its own, so a street is never one beige.
QColor paintedWall(const RaceScenery::Surroundings::Building &building, HouseStyle style);

HouseStyle houseStyleNamed(const QString &name)
{
    if (name == QLatin1String("riviera"))
        return HouseStyle::Riviera;
    if (name == QLatin1String("mallorca"))
        return HouseStyle::Mallorca;
    if (name == QLatin1String("provence"))
        return HouseStyle::Provence;
    if (name == QLatin1String("alpine"))
        return HouseStyle::Alpine;
    if (name == QLatin1String("paris"))
        return HouseStyle::Paris;
    if (name == QLatin1String("newyork"))
        return HouseStyle::NewYork;
    if (name == QLatin1String("montreal"))
        return HouseStyle::Montreal;
    if (name == QLatin1String("flemish"))
        return HouseStyle::Flemish;
    return HouseStyle::Plain;
}

// The old houses of Liguria's hill villages, in bare stone (build_scenery.py: FIELDSTONE).
bool inFieldstone(const RaceScenery::Surroundings::Building &building)
{
    return building.wallRgb == 0xa89a82 || building.wallRgb == 0x978a76;
}

constexpr quint32 kSummitWhite = 0xefece6;   // the observatory on the Ventoux (build_scenery.py: SUMMIT_WHITE)

QColor paintedWall(const RaceScenery::Surroundings::Building &building, HouseStyle style)
{
    const QColor mapped = QColor::fromRgb(building.wallRgb);
    static const std::array<QRgb, 7> kMediterranean{0xe8b86a, 0xd98a5e, 0xeac9a0, 0xf0dc9a, 0xe6a89a, 0xc9d6c0, 0xf2e8d8};
    static const std::array<QRgb, 6> kMallorca{0xe6d3ac, 0xd9c08f, 0xf1ebdd, 0xf4efe4, 0xdcc7a0, 0xe9d8b8};   // sandstone and whitewash
    static const std::array<QRgb, 5> kAlpine{0xf4efe4, 0xe9dcc0, 0xf0e4c8, 0xdfe6e2, 0xeed8b8};
    static const std::array<QRgb, 6> kCity{0xc8a890, 0xb88a70, 0xd8c8a8, 0xa89a8c, 0xc0b4a0, 0xe0d4c0};
    double towards = 0.0;
    QRgb paint = mapped.rgb();
    if (inFieldstone(building) || building.wallRgb == kSummitWhite)
        return mapped;
    const QPointF first = building.footprint.isEmpty() ? QPointF() : building.footprint.constFirst();
    const auto pickFrom = static_cast<std::size_t>(qHash(qRound64(first.x() * 7.0) ^ (qRound64(first.y() * 13.0) << 20)));
    switch (style) {
    case HouseStyle::Riviera:
    case HouseStyle::Provence:
        paint = kMediterranean.at(pickFrom % kMediterranean.size());
        towards = 0.65;
        break;
    case HouseStyle::Mallorca:
        paint = kMallorca.at(pickFrom % kMallorca.size());
        towards = 0.75;
        break;
    case HouseStyle::Alpine:
        paint = kAlpine.at(pickFrom % kAlpine.size());
        towards = 0.5;
        break;
    case HouseStyle::Plain:
    case HouseStyle::Paris:
        paint = kCity.at(pickFrom % kCity.size());
        towards = 0.35;
        break;
    case HouseStyle::NewYork:
    case HouseStyle::Montreal:
    case HouseStyle::Flemish:
        break;
    }
    const QColor target = QColor::fromRgb(paint);
    auto blend = [towards](int from, int to) { return static_cast<int>(std::lround(from + (to - from) * towards)); };
    return QColor(blend(mapped.red(), target.red()), blend(mapped.green(), target.green()), blend(mapped.blue(), target.blue()));
}

// Words laid out once as an outline and scaled to fit \a box: whole-pixel
// font sizes made sign text pop in late and grow in steps.
void drawFittedText(QPainter &painter, const QRectF &box, const QString &text, const QFont &baseFont, bool bold,
                    const QColor &colour)
{
    if (box.height() < 2.0 || text.isEmpty())
        return;
    static QHash<QString, QPainterPath> outlines;
    const QString key = (bold ? QStringLiteral("b|") : QStringLiteral("r|")) + text;
    auto outline = outlines.constFind(key);
    if (outline == outlines.cend()) {
        QFont font = baseFont;
        font.setBold(bold);
        font.setPixelSize(100);
        QPainterPath path;
        path.addText(0.0, 0.0, font, text);
        outline = outlines.insert(key, path);
    }
    const QRectF words = outline->boundingRect();
    if (words.isEmpty())
        return;
    const double scale = std::min(box.height() / words.height(), box.width() / words.width());
    QTransform fit;
    fit.translate(box.center().x(), box.center().y());
    fit.scale(scale, scale);
    fit.translate(-words.center().x(), -words.center().y());
    painter.setPen(Qt::NoPen);
    painter.setBrush(colour);
    painter.drawPath(fit.map(*outline));
}


// The sky and the light at an hour of the day.
struct DayLight {
    QColor skyTop;
    QColor skyHorizon;
    QColor tint;               // the whole scene is multiplied by it: warm at dawn and dusk, blue at night
    double sunAzimuthDeg;      // from north, clockwise
    double sunElevationDeg;
};

// Long summer days, so early and late riders see the sun: up at 5:00, down
// at 20:00, the sky's colours keyed to each.
constexpr double kSunriseHour = 5.0;
constexpr double kSunsetHour = 20.0;

DayLight dayLightAt(double hour)
{
    struct Key {
        double hour;
        QColor top;
        QColor horizon;
        QColor tint;
    };
    const QColor night(0x9a, 0xa2, 0xcc);
    constexpr double rise = kSunriseHour;
    constexpr double set = kSunsetHour;
    static const Key keys[] = {
        {0.0, {0x18, 0x22, 0x44}, {0x34, 0x44, 0x6c}, night},
        {rise - 1.2, {0x18, 0x22, 0x44}, {0x34, 0x44, 0x6c}, night},
        {rise, {0x4a, 0x68, 0xa6}, {0xf2, 0xb2, 0x8a}, {0xf6, 0xd0, 0xb4}},
        {rise + 0.8, {0x5d, 0x86, 0xc4}, {0xf0, 0xc8, 0xa0}, {0xff, 0xe2, 0xc6}},
        {rise + 2.2, kSkyTop, {0xd8, 0xd8, 0xe0}, {0xff, 0xf4, 0xea}},
        {rise + 3.3, kSkyTop, kSkyHorizon, Qt::white},
        {set - 3.3, kSkyTop, kSkyHorizon, Qt::white},
        {set - 2.2, kSkyTop, {0xe6, 0xdc, 0xd0}, {0xff, 0xf0, 0xe0}},
        {set - 1.2, {0x46, 0x72, 0xb0}, {0xf2, 0xc0, 0x8c}, {0xff, 0xdc, 0xb8}},
        {set - 0.3, {0x3a, 0x52, 0x8c}, {0xf0, 0x90, 0x64}, {0xf6, 0xc6, 0xa6}},
        {set + 0.5, {0x2c, 0x3a, 0x6c}, {0xa0, 0x6e, 0x80}, {0xc8, 0xb8, 0xcc}},
        {set + 1.2, {0x22, 0x2e, 0x58}, {0x5a, 0x4e, 0x78}, {0xb0, 0xae, 0xd0}},
        {set + 2.2, {0x18, 0x22, 0x44}, {0x34, 0x44, 0x6c}, night},
        {24.0, {0x18, 0x22, 0x44}, {0x34, 0x44, 0x6c}, night},
    };
    hour = std::clamp(hour, 0.0, 24.0);
    const Key *after = std::find_if(std::begin(keys), std::end(keys), [hour](const Key &key) { return key.hour >= hour; });
    if (after == std::end(keys))
        after = std::end(keys) - 1;
    const Key *before = after == std::begin(keys) ? after : after - 1;
    const double share = after->hour > before->hour ? (hour - before->hour) / (after->hour - before->hour) : 0.0;
    return {fade(before->top, after->top, share), fade(before->horizon, after->horizon, share),
            fade(before->tint, after->tint, share), 180.0 + (hour - (kSunriseHour + kSunsetHour) / 2.0) * 15.0,
            55.0 * std::sin(M_PI * (hour - kSunriseHour) / (kSunsetHour - kSunriseHour))};
}

// The hour now, or \a chosen, or MT_RACE_HOUR (0-24) to see another time of day.
double hourOfDay(std::optional<double> chosen)
{
    bool given = false;
    const double forced = qEnvironmentVariable("MT_RACE_HOUR").toDouble(&given);
    if (given)
        return forced;
    if (chosen)
        return *chosen;
    const QTime now = QTime::currentTime();
    return now.hour() + now.minute() / 60.0;
}

// The weather where you are: the day's (see RaceWeather), a shower that
// comes and goes along the ride included. Mountain courses: a climb of 4 km
// at 5 % or more.
RaceWeather::State weatherAt(const RaceCourse &course, const QString &choice, double distanceM)
{
    constexpr double kMountainClimbM = 4000.0;
    constexpr double kMountainGrade = 0.05;
    const bool mountains = std::any_of(course.climbs().cbegin(), course.climbs().cend(), [](const RaceCourse::NamedClimb &climb) {
        return climb.lengthM >= kMountainClimbM && climb.grade >= kMountainGrade;
    });
    const RaceWeather::Kind kind = RaceWeather::kindOn(course.id(), choice);
    RaceWeather::State state = RaceWeather::stateAt(kind, RaceWeather::showerOn(course.id(), choice, course.totalDistanceM(), mountains), distanceM);
    if (course.surroundings() && course.surroundings()->underSnow())
        state.wet = 0.0;   // it falls as snow
    return state;
}

QString weatherNote(const RaceCourse &course, const QString &choice)
{
    const RaceWeather::Kind kind = RaceWeather::kindOn(course.id(), choice);
    const QString name = kind == RaceWeather::Kind::Fair ? QStringLiteral("fair") : kind == RaceWeather::Kind::Grey ? QStringLiteral("grey") : QStringLiteral("rain");
    const bool mountains = std::any_of(course.climbs().cbegin(), course.climbs().cend(), [](const RaceCourse::NamedClimb &climb) {
        return climb.lengthM >= 4000.0 && climb.grade >= 0.05;
    });
    const auto shower = RaceWeather::showerOn(course.id(), choice, course.totalDistanceM(), mountains);
    return shower ? QStringLiteral("%1, a shower from %2 to %3 km").arg(name).arg(shower->startM / 1000.0, 0, 'f', 1).arg(shower->endM / 1000.0, 0, 'f', 1)
                  : name;
}

QVector3D skyDirection(double azimuthDeg, double elevationDeg)
{
    const double azimuth = qDegreesToRadians(azimuthDeg);
    const double elevation = qDegreesToRadians(elevationDeg);
    return {static_cast<float>(std::sin(azimuth) * std::cos(elevation)), static_cast<float>(std::sin(elevation)),
            static_cast<float>(-std::cos(azimuth) * std::cos(elevation))};
}

// Where the toon light comes from: the sun, never lower than 12 degrees
// (faces would all turn dark at once) nor higher than 65 (walls would lose
// their lit side); after sunset a soft moonlight from the north-west.
QVector3D toonSunFor(const DayLight &daylight)
{
    const QVector3D sun = skyDirection(daylight.sunAzimuthDeg, std::clamp(daylight.sunElevationDeg, 12.0, 65.0));
    const QVector3D moon = QVector3D(-0.45f, 0.77f, -0.45f).normalized();
    const double night = std::clamp((2.0 - daylight.sunElevationDeg) / 8.0, 0.0, 1.0);
    return (sun * static_cast<float>(1.0 - night) + moon * static_cast<float>(night)).normalized();
}

// A unit vector's bytes for the graphics card: each axis -1..1 as 0..255.
quint32 packNormal(const QVector3D &normal)
{
    auto byte = [](float value) { return static_cast<quint32>(std::clamp(std::lround((value * 0.5f + 0.5f) * 255.0f), 0L, 255L)); };
    return byte(normal.x()) | (byte(normal.y()) << 8) | (byte(normal.z()) << 16) | 0xff000000U;
}

enum class TreePicture { BroadleafA, BroadleafB, Plane, ConiferA, ConiferB, Olive, StonePine, Cypress, Palm, Birch, Larch, Lime, Willow, Poplar, Lodgepole, BareAspen, Spruce, DeadTrunk, AleppoPine };

// The trees of the region, from two rolls of the dice: olives, umbrella pines
// and cypresses low on the Riviera and in Provence (palms in the Riviera's
// towns), plane trees along the streets of Paris and New York, larches among
// the Alps' firs, lime trees in their villages, and birches among the
// broadleaves everywhere else.
TreePicture localTree(HouseStyle style, bool conifer, bool town, double elevationM, double roll, double second)
{
    const bool mediterranean = (isRiviera(style) || style == HouseStyle::Provence) && elevationM < 600.0;
    if (style == HouseStyle::Mallorca) {
        // Aleppo pines everywhere, wild olives among them; palms and a few cypresses in the towns.
        if (town)
            return roll < 0.3 ? TreePicture::Palm : roll < 0.6 ? TreePicture::AleppoPine : roll < 0.68 ? TreePicture::Cypress : TreePicture::Olive;
        return roll < (conifer ? 0.92 : 0.78) ? TreePicture::AleppoPine : TreePicture::Olive;
    }
    if (conifer) {
        if (mediterranean)
            return roll < 0.36 ? TreePicture::StonePine : roll < 0.74 ? TreePicture::AleppoPine : TreePicture::Cypress;
        // Below the firs the valley sides of the Oisans are leafy woods, a fir here and there.
        constexpr double kLeafyToM = 1250.0;
        constexpr double kFirsFromM = 1750.0;
        if (style == HouseStyle::Alpine && roll > 0.4 + 0.6 * std::clamp((elevationM - kLeafyToM) / (kFirsFromM - kLeafyToM), 0.0, 1.0))
            return roll > 0.9 ? TreePicture::Birch : second > 0.5 ? TreePicture::BroadleafA : TreePicture::BroadleafB;
        if (style == HouseStyle::Alpine && elevationM > 1100.0 && roll < 0.35)
            return TreePicture::Larch;
        return second > 0.5 ? TreePicture::ConiferA : TreePicture::ConiferB;
    }
    const TreePicture broadleaf = second > 0.5 ? TreePicture::BroadleafA : TreePicture::BroadleafB;
    if (mediterranean && isRiviera(style)) {
        if (town)
            return roll < 0.4 ? TreePicture::Palm : roll < 0.55 ? TreePicture::StonePine : roll < 0.65 ? TreePicture::Cypress
                : roll < 0.75 ? TreePicture::Olive : broadleaf;
        return roll < 0.35 ? TreePicture::Olive : roll < 0.55 ? TreePicture::StonePine : roll < 0.68 ? TreePicture::Cypress : broadleaf;
    }
    if (mediterranean)
        return roll < 0.15 ? TreePicture::Olive : roll < 0.27 ? TreePicture::Cypress : roll < 0.35 ? TreePicture::StonePine : broadleaf;
    if ((style == HouseStyle::Paris && roll < 0.45) || (style == HouseStyle::NewYork && roll < 0.35))
        return TreePicture::Plane;
    if (style == HouseStyle::Alpine && town && roll < 0.4)
        return TreePicture::Lime;
    if (style == HouseStyle::Flemish && !town)
        return roll < 0.22 ? TreePicture::Poplar : roll < 0.34 ? TreePicture::Willow : broadleaf;
    constexpr double kBirchShare = 0.25;
    return roll > 1.0 - kBirchShare ? TreePicture::Birch : broadleaf;
}

// How many trees the ground grows beside the road, how far out and how tall.
struct TreeKind {
    int copies = 1;           // tries per slot and side
    double chance = 0.55;
    double reachM = 14.0;     // how far from the verge they stand
    double minHeightM = 5.0;
    double extraHeightM = 5.0;
    double coniferShare = 0.0;
};
// Round a frozen lake the shore lies open, with a stand of firs here and there, so you look out over the ice.
bool onOpenShore(const RaceScenery::Surroundings &land, const QPointF &at)
{
    constexpr double kStandM = 55.0;
    constexpr double kStandShare = 0.15;
    if (!land.underSnow()
        || scatter(static_cast<qint64>(std::floor(at.x() / kStandM)) * 7919 + static_cast<qint64>(std::floor(at.y() / kStandM)), 146) < kStandShare)
        return false;
    for (const double reachM : {30.0, 60.0, 90.0, 120.0})
        for (int way = 0; way < 8; ++way)
            if (land.coverAt(at + QPointF(std::cos(way * M_PI_4), std::sin(way * M_PI_4)) * reachM) == Cover::Water)
                return true;
    return false;
}
TreeKind treesFor(Cover cover, double elevationM)
{
    const double mountain = std::clamp((elevationM - 700.0) / 600.0, 0.0, 1.0);
    switch (cover) {
    case Cover::Forest: return TreeKind{3, 0.8, 36.0, 7.0, 7.0, 0.5 * mountain};
    case Cover::Conifer: return TreeKind{3, 0.85, 36.0, 8.0, 9.0, 1.0};
    // A park drive runs between rows of big trees, its lawns further off.
    case Cover::Park: return TreeKind{3, 0.6, 26.0, 8.0, 9.0, 0.0};
    case Cover::Scrub: return TreeKind{2, 0.5, 30.0, 1.2, 2.0, 0.3};
    case Cover::Meadow: return TreeKind{1, 0.12, 30.0, 5.0, 6.0, mountain};
    case Cover::Farmland:
    case Cover::Vineyard: return TreeKind{1, 0.06, 30.0, 5.0, 5.0, 0.0};
    case Cover::Town: return TreeKind{1, 0.2, 6.0, 6.0, 4.0, 0.0};
    case Cover::Rock:
    case Cover::Limestone:
    case Cover::Snow:
    case Cover::Water: return TreeKind{0, 0.0, 0.0, 0.0, 0.0, 0.0};
    case Cover::Unknown: break;
    }
    return TreeKind{};
}

// How tall a kind of tree stands next to the scatter's height for its ground.
// How far a tree's lowest branches reach from its trunk: a fir's skirt
// sweeps the ground, a broadleaf's crown is up over the road.
double lowBranchesM(TreePicture picture, double heightM)
{
    switch (picture) {
    case TreePicture::ConiferA: return 0.34 * heightM;
    case TreePicture::ConiferB: return 0.29 * heightM;
    case TreePicture::Larch: return 0.25 * heightM;
    case TreePicture::Spruce: return 0.17 * heightM;
    default: return 0.0;
    }
}

double treeHeightShare(TreePicture picture)
{
    switch (picture) {
    case TreePicture::Olive: return 0.6;
    case TreePicture::Cypress: return 1.25;
    case TreePicture::StonePine: return 1.15;
    case TreePicture::Willow: return 0.55;
    case TreePicture::Poplar: return 1.6;
    case TreePicture::Lodgepole: return 1.2;
    case TreePicture::Spruce: return 1.15;
    case TreePicture::DeadTrunk: return 0.9;
    default: return 1.0;
    }
}

} // namespace

RaceView::CameraPose RaceView::moveCamera() const
{
    const RaceCourse &course = m_race->course();
    const double yourDistance = std::max(-kStartGridM, m_race->riders().constFirst().distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const double raceSec = m_race->elapsedSec();
    const double yourLateral = pastCarriages(yourDistance, m_race->riders().constFirst().lateralM);
    const std::optional<TurningRound> turning = turningRound(yourDistance, yourLateral);
    const QPointF origin = turning ? turning->middle : project(yourDistance);
    const double originElevation = turning ? turning->elevationM : course.elevationAt(yourDistance);
    auto height = [&](double distance) {
        return (course.elevationAt(std::clamp(distance, firstDistance, lastDistance)) - originElevation) * kElevationScale;
    };
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(firstDistance, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    // The camera faces where the road will be a little further on and turns
    // towards it smoothly, so it swings round a hairpin instead of snapping.
    // Turning round at the road's end it follows the turn itself, and faster.
    constexpr double kTurnSeenM = 5.0;
    constexpr double kTurnRoundSec = 0.28;
    const std::optional<TurningRound> soon = turning ? turningRound(yourDistance + kTurnSeenM, yourLateral) : std::nullopt;
    const QPointF chord = soon ? soon->ground - turning->ground : project(std::min(yourDistance + kTurnChordM, lastDistance)) - origin;
    const QPointF here = heading(yourDistance);
    const double wantedYaw = std::hypot(chord.x(), chord.y()) > 1.0 ? std::atan2(chord.y(), chord.x())
                                                                    : std::atan2(here.y(), here.x());
    const double wantedPitch = kPitchShare * std::atan2(height(yourDistance + kLookAheadM), kLookAheadM);
    const double cameraStepSec = raceSec - m_cameraRaceSec;
    // The view widens as you go faster, the roadside streaming past the edges:
    // it is how speed feels on a bike, without changing the speed shown.
    const double wantedFovDeg = fovForSpeed(m_race->riders().constFirst().speedMps);
    if (m_cameraRaceSec < 0.0 || cameraStepSec < 0.0 || cameraStepSec > 3.0) {
        m_cameraYaw = wantedYaw;
        m_cameraPitch = wantedPitch;
        m_cameraLateral = yourLateral;
        m_cameraFovDeg = wantedFovDeg;
    } else {
        m_cameraFovDeg += (wantedFovDeg - m_cameraFovDeg) * (1.0 - std::exp(-cameraStepSec / kFovEaseSec));
        const double share = 1.0 - std::exp(-cameraStepSec / (turning && turning->inTheTurn ? kTurnRoundSec : kCameraTurnSec));
        m_cameraYaw = wrapAngle(m_cameraYaw + wrapAngle(wantedYaw - m_cameraYaw) * share);
        m_cameraPitch += (wantedPitch - m_cameraPitch) * share;
        m_cameraLateral += (yourLateral - m_cameraLateral) * (1.0 - std::exp(-cameraStepSec / kCameraSideSec));
    }
    m_cameraRaceSec = raceSec;
    const QVector3D facing(static_cast<float>(std::cos(m_cameraYaw)), 0.0f, static_cast<float>(-std::sin(m_cameraYaw)));
    // Behind you on your line, not on the middle of the road.
    const QPointF along = heading(yourDistance);
    QVector3D onYourLine = QVector3D(static_cast<float>(along.y()), 0.0f, static_cast<float>(along.x()))
        * static_cast<float>(m_cameraLateral);
    if (turning) {
        const QPointF aside = turning->ground - turning->middle;
        onYourLine = QVector3D(static_cast<float>(aside.x()), 0.0f, static_cast<float>(-aside.y()));
        m_cameraLateral = yourLateral;
    }
    // A boat is 8 m long: on water the camera follows from further back and
    // higher, as from a coach's launch, the lanes either side in view.
    const bool water = m_race->course().onWater();
    const double backM = water ? kBoatCameraBackM : kCameraBackM;
    const double upM = water ? kBoatCameraUpM : kCameraUpM;
    const QVector3D eye = onYourLine - facing * static_cast<float>(backM)
        + QVector3D(0.0f, static_cast<float>(std::max(0.0, height(yourDistance - backM)) + upM), 0.0f);
    const QVector3D target = onYourLine + facing * static_cast<float>(kLookAheadM)
        + QVector3D(0.0f, static_cast<float>(kLookAtUpM + std::tan(m_cameraPitch) * kLookAheadM), 0.0f);
    // For checking how riders move (--race-video): a camera at your side, level with you.
    static const bool sideCamera = qEnvironmentVariableIsSet("MT_RACE_VIDEO_SIDE_CAMERA");
    if (sideCamera) {
        const QVector3D toRight = QVector3D::crossProduct(facing, QVector3D(0, 1, 0)).normalized();
        const QVector3D you = toRight * static_cast<float>(m_race->riders().constFirst().lateralM) + QVector3D(0, 1.25f, 0);
        return {origin, originElevation, you + toRight * 3.6f + facing * 0.6f, you, kFovDeg};
    }
    // For checking the scenery (--race-video): "yaw,pitch,metres" orbits you.
    static const QStringList orbit = qEnvironmentVariable("MT_RACE_VIDEO_ORBIT").split(QLatin1Char(','));
    if (orbit.size() == 3) {
        const double yaw = m_cameraYaw + qDegreesToRadians(orbit.at(0).toDouble());
        const double pitch = qDegreesToRadians(orbit.at(1).toDouble());
        const double reachM = orbit.at(2).toDouble();
        const QVector3D you = onYourLine + QVector3D(0.0f, static_cast<float>(std::max(0.0, height(yourDistance))) + 1.2f, 0.0f);
        const QVector3D away(static_cast<float>(-std::cos(yaw) * std::cos(pitch)), static_cast<float>(std::sin(pitch)),
                             static_cast<float>(std::sin(yaw) * std::cos(pitch)));
        return {origin, originElevation, you + away * static_cast<float>(reachM), you, kFovDeg};
    }
    const CameraPose behind{origin, originElevation, eye, target, water ? kFovDeg : m_cameraFovDeg, backM};
    return m_camera == RaceCamera::View::Behind ? behind : cameraFrom(m_camera, behind, raceSec);
}

RaceView::CameraPose RaceView::cameraFrom(RaceCamera::View view, const CameraPose &behind, double raceSec) const
{
    const RaceCourse &course = m_race->course();
    const RaceSimulation::Rider &you = m_race->riders().constFirst();
    const double yourDistance = std::max(-kStartGridM, you.distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const RaceScenery::Surroundings *land = course.surroundings();
    // The road is drawn as far as the finish line: cross it seen from behind, the arch ahead.
    constexpr double kLastMetresM = 9.0;
    if (!course.onWater() && yourDistance > lastDistance - kLastMetresM
        && (view == RaceCamera::View::Front || view == RaceCamera::View::Side))
        return behind;
    // Boats are longer and lie further apart than bikes.
    const bool water = course.onWater();
    const double size = water ? 2.4 : 1.0;
    // A spot by the road, \a lateralM right of its middle and \a upM over what is drawn there.
    auto beside = [&](double distance, double lateralM, double upM) {
        const double at = std::clamp(distance, firstDistance, lastDistance);
        const QPointF way = project(std::min(at + 3.0, lastDistance)) - project(std::max(firstDistance, at - 3.0));
        const double length = std::max(0.01, std::hypot(way.x(), way.y()));
        // Past the road's end (the finish line) straight on.
        QPointF map = project(at) + way / length * (distance - at) + QPointF(way.y(), -way.x()) / length * lateralM;
        double groundM = course.elevationAt(at);
        if (const std::optional<TurningRound> turning = std::abs(lateralM) < kRoadHalfWidthM ? turningRound(at, lateralM) : std::nullopt) {
            map = turning->ground;
            groundM = turning->elevationM;
        }
        if (land && !water && (std::abs(lateralM) > kRoadHalfWidthM || distance > lastDistance))
            groundM = std::max(groundM, land->heightAt(map));
        return QVector3D(static_cast<float>(map.x() - behind.origin.x()),
                         static_cast<float>((groundM - behind.originElevation) * kElevationScale + upM),
                         static_cast<float>(-(map.y() - behind.origin.y())));
    };
    const double lateral = m_cameraLateral;
    const RaceCamera::TvShot shot = RaceCamera::tvShot(raceSec);
    const bool tv = m_camera == RaceCamera::View::Tv;
    m_cameraSide.follow(lateral, raceSec, tv ? shot.number : -2 - static_cast<int>(view), tv);
    const double side = m_cameraSide.cut();
    const double glidingSide = m_cameraSide.eased();
    const QVector3D rider = beside(yourDistance, lateral, 1.0);
    switch (view) {
    case RaceCamera::View::FirstPerson: {
        // On the bike, so the bars stay put, but level however it leans, and
        // looking where the road goes: a little back from the real eyes, for
        // the hands and the bars to be in the picture.
        constexpr double kEyeAlongM = -0.18;
        constexpr double kEyeUpM = 1.43;
        const auto fitted = [size = m_yourShape.size](double eyeM, double bracketM) { return static_cast<float>(bracketM + (eyeM - bracketM) * size); };
        constexpr double kLooksDownRad = 0.17;
        constexpr double kFurthestTurnRad = 0.35;   // from where the bike points
        constexpr double kWiderDeg = 6.0;
        // The bottle at your mouth is nearer than the bars ever are.
        const bool drinking = !m_riderMotions.isEmpty() && m_riderMotions.constFirst().drinkSec >= 0.0;
        const double eyeNearestM = drinking ? 0.12 : 0.35;
        const QVector3D facing = (behind.target - behind.eye) * QVector3D(1, 0, 1);
        const YourBike bike = m_yourBike.value_or(YourBike{facing.normalized(), QVector3D(0, 1, 0), 0.0, lateral});
        const QVector3D across = QVector3D::crossProduct(bike.forward, bike.up).normalized();
        const QVector3D eye = beside(yourDistance, bike.lateralM, bike.overRoadM) + bike.forward * fitted(kEyeAlongM + bike.eyeAheadM, kBracketAlongM)
            + bike.up * fitted(kEyeUpM + bike.eyeUpM, kBracketUpM) + across * static_cast<float>(bike.eyeAcrossM);
        const double pointsYaw = std::atan2(-bike.forward.z(), bike.forward.x());
        const double yaw = pointsYaw + std::clamp(wrapAngle(m_cameraYaw - pointsYaw), -kFurthestTurnRad, kFurthestTurnRad);
        const double pitch = m_cameraPitch / kPitchShare - kLooksDownRad - bike.looksDownRad;
        const QVector3D looks(static_cast<float>(std::cos(yaw) * std::cos(pitch)), static_cast<float>(std::sin(pitch)),
                              static_cast<float>(-std::sin(yaw) * std::cos(pitch)));
        return {behind.origin, behind.originElevation, eye, eye + looks * 10.0f, behind.fovDeg + kWiderDeg, 4.0, false, eyeNearestM, true};
    }
    case RaceCamera::View::Tv: {
        if (shot.view != RaceCamera::View::Roadside)
            return shot.view == RaceCamera::View::Behind ? behind : cameraFrom(shot.view, behind, raceSec);
        if (m_roadsideShot != shot.number) {
            m_roadsideShot = shot.number;
            constexpr double kPassesAfterSec = 5.0;
            constexpr double kSlowestMps = 2.0;
            m_roadsideTooSlow = you.speedMps < kSlowestMps;
            m_roadsideAtM = std::min(yourDistance + std::clamp(you.speedMps * kPassesAfterSec, 14.0, 70.0), lastDistance);
        }
        if (water || m_roadsideTooSlow)
            return cameraFrom(RaceCamera::View::Side, behind, raceSec);
        constexpr double kSpotLateralM = kRoadHalfWidthM - 0.4;
        const QVector3D spot = beside(m_roadsideAtM, side * kSpotLateralM, 1.5);
        // Zoomed in while you are far, as a cameraman follows a rider in.
        const double apartM = (spot - rider).length();
        return {behind.origin, behind.originElevation, spot, rider, std::clamp(700.0 / std::max(apartM, 1.0), 16.0, 52.0), 160.0, false};
    }
    case RaceCamera::View::Side: {
        // Never back among the spectators, also while you ride on its side of the road.
        const double roomM = water ? 1e3 : kRoadHalfWidthM + 0.2;
        const double standsM = std::clamp(lateral + side * 4.2 * size, -roomM, roomM);
        return {behind.origin, behind.originElevation, beside(yourDistance + 0.7 * size, standsM, 1.35 * size),
                beside(yourDistance + 0.5 * size, lateral, 0.95), 48.0, 40.0, false};
    }
    case RaceCamera::View::Front:
        // High and to the side enough to see over your shoulder who is on your wheel.
        return {behind.origin, behind.originElevation, beside(yourDistance + 4.6 * size, lateral + glidingSide * 1.7 * size, 2.0 * size),
                beside(yourDistance - 3.0, lateral - glidingSide * 0.5, 0.95), 54.0, 160.0, false};
    case RaceCamera::View::Helicopter:
        // Over the road rather than beside it: no tree or roof comes between.
        return {behind.origin, behind.originElevation, beside(yourDistance - 12.0 * size, lateral + glidingSide * 3.0, 9.0 * size),
                beside(yourDistance + 5.0 * size, lateral, 0.5), 52.0, 40.0, false};
    case RaceCamera::View::Behind:
    case RaceCamera::View::Roadside:
        break;
    }
    return behind;
}

namespace {
// How golden the light is now (0..1), for what is lit on the CPU each frame;
// set from the frame's daylight.
std::atomic<float> g_goldenHour{0.0f};

// The golden hour (low sun, warm) and night (lights on) from the sun's height.
// The sun's cast shadows strengthen as it climbs off the horizon rather than
// all appearing at once: none under 1 degree up, full from 8.
double sunShadowShareAt(double sunElevationDeg)
{
    const double share = std::clamp((sunElevationDeg - 1.0) / 7.0, 0.0, 1.0);
    return share * share * (3.0 - 2.0 * share);
}

double goldenHourAt(double sunElevationDeg)
{
    return sunElevationDeg < -3.0 ? 0.0 : std::clamp(1.0 - (sunElevationDeg - 3.0) / 22.0, 0.0, 1.0);
}
double nightAt(double sunElevationDeg)
{
    return std::clamp((-sunElevationDeg - 2.0) / 10.0, 0.0, 1.0);
}

// The course's toon light (shaders/toon.glsl): a face in the sun or in a
// cool shade, a narrow soft band between them; warm and cool in the golden
// hour. A colour multiplier.
// Where the toon light comes from this frame (toonSunFor()); riders and fans are lit on the GUI thread.
QVector3D g_toonSun = QVector3D(-0.45f, 0.77f, -0.45f).normalized();

QVector3D toonLight(const QVector3D &normal, double golden)
{
    const double facing = QVector3D::dotProduct(normal, g_toonSun);
    const double t = std::clamp((facing - 0.02) / 0.14, 0.0, 1.0);
    const double sunny = t * t * (3.0 - 2.0 * t);
    const double sky = 0.5 + 0.5 * normal.y();
    const double g = std::clamp((facing - 0.55) / 0.3, 0.0, 1.0);
    const double glint = 0.08 * g * g * (3.0 - 2.0 * g);
    const double cool = 0.7 * golden;
    const QVector3D shade(static_cast<float>(0.6 - 0.1 * cool + 0.1 * sky), static_cast<float>(0.64 - 0.09 * cool + 0.1 * sky),
                          static_cast<float>(0.76 + 0.02 * cool + 0.1 * sky));
    const double sunLevel = 1.0 + 0.06 * sky + glint;
    const QVector3D sun(static_cast<float>(sunLevel * (1.0 + 0.14 * golden)), static_cast<float>(sunLevel),
                        static_cast<float>(sunLevel * (1.0 - 0.2 * golden)));
    return shade + (sun - shade) * static_cast<float>(sunny);
}

// As std::lround() for what is never negative; these run for every corner of every rider.
int rounded(double value)
{
    return static_cast<int>(value + 0.5);   // NOLINT(bugprone-incorrect-roundings)
}

int litChannel(int value, float by)
{
    return std::clamp(rounded(value * static_cast<double>(by)), 0, 255);
}

QVector3D unit(const QVector3D &vector)
{
    const float squared = vector.lengthSquared();
    return squared > 0.0f ? vector / std::sqrt(squared) : QVector3D();
}

// The cosine and sine of each corner of a round of \a sides, the first again at the end.
constexpr int kMostSides = 24;
using RoundCorners = std::array<QPointF, static_cast<std::size_t>(kMostSides) + 1>;
const RoundCorners &roundCorners(int sides)
{
    static const auto tables = [] {
        std::array<RoundCorners, static_cast<std::size_t>(kMostSides) + 1> made;
        for (int count = 1; count <= kMostSides; ++count)
            for (int step = 0; step <= count; ++step) {
                const double angle = 2.0 * M_PI * step / count;
                made.at(static_cast<std::size_t>(count)).at(static_cast<std::size_t>(step)) = {std::cos(angle), std::sin(angle)};
            }
        return made;
    }();
    return tables.at(static_cast<std::size_t>(sides));
}

quint32 packRgba(int red, int green, int blue, int alpha)
{
    return static_cast<quint32>(red) | (static_cast<quint32>(green) << 8) | (static_cast<quint32>(blue) << 16)
        | (static_cast<quint32>(alpha) << 24);
}

quint32 packColour(const QColor &colour)
{
    return static_cast<quint32>(colour.red()) | (static_cast<quint32>(colour.green()) << 8)
        | (static_cast<quint32>(colour.blue()) << 16) | (static_cast<quint32>(colour.alpha()) << 24);
}

// The jersey's cloth between two rows of its mesh and two of its seams: one
// colour, or two that meet along the diagonal so slanted edges stay clean.
// Rows count up the back, seams round it from the middle of the back.
struct Cloth {
    QColor lower, upper;
    bool leansLeft = false;   // the diagonal climbs away to the left
};

// Triangles for the graphics card, each face lit by the sun.
class RiderMesh
{
public:
    /// A \a glow mesh is light added onto what is behind it, in one colour.
    RiderMesh(QVector<RaceView::GpuVertex> &out, double opacity, std::optional<QColor> glow = std::nullopt)
        : m_out(out), m_opacity(opacity), m_glow(glow)
    {
    }
    /// Draws an ink line \a inkM wide round the shapes as seen from \a eye:
    /// each face turned away from the eye again, pushed out and dark, so
    /// only its rim shows past the shape.
    void ink(const QVector3D &eye, float inkM)
    {
        m_eye = eye;
        m_inkM = inkM;
    }
    float inkWidth() const { return m_inkM; }
    /// Keeps the faces that may take an ink line in \a faces instead of
    /// inking them, for inkFaces() to ink from wherever the eye is later.
    void keepInkFaces(QVector<RaceView::FanInkFace> *faces)
    {
        m_inkFaces = faces;
        m_inkM = 1.0f;
    }
    /// Inks \a faces (kept by keepInkFaces()) as seen from the eye.
    void inkFaces(const QVector<RaceView::FanInkFace> &faces)
    {
        if (m_inkM <= 0.0f)
            return;
        for (const RaceView::FanInkFace &face : faces) {
            const QVector3D &a = face.a, &b = face.b, &c = face.c, &inside = face.inside;
            const QVector3D toEye = m_eye - (a + b + c) / 3.0f;
            const float turnedAway = QVector3D::dotProduct(face.normal, toEye);
            if (turnedAway >= 0.0f)
                continue;
            const float width = m_inkM * face.share;
            auto out = [&](const QVector3D &corner) {
                const QVector3D away = corner - inside;
                return corner + (away.lengthSquared() > 1e-10f ? unit(away) : face.normal) * width;
            };
            const QVector3D outA = out(a), outB = out(b), outC = out(c);
            for (const QVector3D *corner : {&outA, &outB, &outC})
                m_out.append({corner->x(), corner->y(), corner->z(), face.dark});
        }
    }
    void setInkWidth(float inkM) { m_inkM = inkM; }

    /// A face of a shape around \a inside, lit on its outer side.
    void triangle(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QVector3D &inside,
                  const QColor &colour)
    {
        QVector3D normal = QVector3D::crossProduct(b - a, c - a);
        if (normal.lengthSquared() < 1e-12f)
            return;
        normal = unit(normal);
        if (QVector3D::dotProduct(normal, (a + b + c) / 3.0f - inside) < 0.0f)
            normal = -normal;
        const int red = colour.red(), green = colour.green(), blue = colour.blue();
        const QVector3D light = toonLight(normal, g_goldenHour.load(std::memory_order_relaxed));
        // As alphaF() of a QColor made from 8-bit channels.
        const float litAlpha = static_cast<float>(colour.alpha() * 0x101) / 65535.0f;
        add(a, b, c, litChannel(red, light.x()), litChannel(green, light.y()), litChannel(blue, light.z()), litAlpha);
        const int darkRed = red * 56 / 255, darkGreen = green * 56 / 255, darkBlue = blue * 64 / 255;
        if (m_inkFaces) {
            if (m_inkM > 0.0f)
                m_inkFaces->append({a, b, c, inside, normal, packRgba(darkRed, darkGreen, darkBlue, 255), m_inkM});
            return;
        }
        // Every face turned away: with only those near the rim, the line stands off a thin shape with a gap between.
        const QVector3D toEye = m_eye - (a + b + c) / 3.0f;
        const float turnedAway = QVector3D::dotProduct(normal, toEye);
        if (m_inkM > 0.0f && turnedAway < 0.0f) {
            // Each corner pushed out from the shape's middle, so neighbouring faces' rims meet.
            auto out = [&](const QVector3D &corner) {
                const QVector3D away = corner - inside;
                return corner + (away.lengthSquared() > 1e-10f ? unit(away) : normal) * m_inkM;
            };
            add(out(a), out(b), out(c), darkRed, darkGreen, darkBlue, 1.0f);
        }
    }
    /// A flat shape on the ground, unlit.
    void flat(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QColor &colour)
    {
        add(a, b, c, colour.red(), colour.green(), colour.blue(), colour.alphaF());
    }
    /// A tube from \a from to \a to, \a sides round, \a radius at each end;
    /// without \a ends where it joins the next piece of a ring.
    void tube(const QVector3D &from, const QVector3D &to, double fromRadius, double toRadius, const QColor &colour, int sides = 6,
              bool ends = true)
    {
        const QVector3D axis = to - from;
        if (axis.lengthSquared() < 1e-8f)
            return;
        const QVector3D along = axis.normalized();
        const QVector3D helper = std::abs(along.y()) < 0.9f ? QVector3D(0, 1, 0) : QVector3D(1, 0, 0);
        const QVector3D first = QVector3D::crossProduct(along, helper).normalized();
        const QVector3D second = QVector3D::crossProduct(along, first);
        QVarLengthArray<QVector3D, 16> fromRim, toRim;
        const RoundCorners &corners = roundCorners(sides);
        for (int step = 0; step <= sides; ++step) {
            const QPointF &corner = corners.at(static_cast<std::size_t>(step));
            const QVector3D out = first * static_cast<float>(corner.x()) + second * static_cast<float>(corner.y());
            fromRim.append(from + out * static_cast<float>(fromRadius));
            toRim.append(to + out * static_cast<float>(toRadius));
        }
        const QVector3D middle = (from + to) / 2.0f;
        for (int step = 0; step < sides; ++step) {
            const QVector3D &a = fromRim[step], &b = fromRim[step + 1];
            const QVector3D &c = toRim[step + 1], &d = toRim[step];
            triangle(a, b, c, middle, colour);
            triangle(a, c, d, middle, colour);
            if (!ends)
                continue;
            triangle(from, b, a, middle, colour);
            triangle(to, d, c, middle, colour);
        }
    }
    /// A tube flattened front to back: \a across sets its width, \a depthShare
    /// how deep it is for that width (a back, a calf).
    void ovalTube(const QVector3D &from, const QVector3D &to, double fromRadius, double toRadius, const QVector3D &across,
                  double depthShare, const QColor &colour, int sides = 10)
    {
        const QVector3D axis = to - from;
        if (axis.lengthSquared() < 1e-8f)
            return;
        const QVector3D along = axis.normalized();
        const QVector3D width = (across - along * QVector3D::dotProduct(across, along)).normalized();
        const QVector3D depth = QVector3D::crossProduct(along, width);
        QVarLengthArray<QVector3D, 16> fromRim, toRim;
        const RoundCorners &corners = roundCorners(sides);
        for (int step = 0; step <= sides; ++step) {
            const QPointF &corner = corners.at(static_cast<std::size_t>(step));
            const QVector3D out = width * static_cast<float>(corner.x()) + depth * static_cast<float>(corner.y() * depthShare);
            fromRim.append(from + out * static_cast<float>(fromRadius));
            toRim.append(to + out * static_cast<float>(toRadius));
        }
        const QVector3D middle = (from + to) / 2.0f;
        for (int step = 0; step < sides; ++step) {
            const QVector3D &a = fromRim[step], &b = fromRim[step + 1];
            const QVector3D &c = toRim[step + 1], &d = toRim[step];
            triangle(a, b, c, middle, colour);
            triangle(a, c, d, middle, colour);
            triangle(from, b, a, middle, colour);
            triangle(to, d, c, middle, colour);
        }
    }
    /// One cross-section of a loft().
    struct LoftRing {
        QVector3D centre;
        double halfWidth;    // along the loft's across
        double halfDepth;    // at right angles to it
        QColor colour;       // from this ring to the next
    };
    /// One smooth skin through \a rings, shaded round without edges: a limb
    /// that bends, a shoe, a back. \a across is the first ring's width; the
    /// others follow it round the bends.
    void loft(std::initializer_list<LoftRing> rings, const QVector3D &across, int sides = 12)
    {
        const LoftRing *ring = rings.begin();
        loft(ring, static_cast<int>(rings.size()), across, sides, [ring](int index, int) { return Cloth{ring[index].colour, ring[index].colour}; });
    }
    /// The same with each patch's colours from \a clothAt(ring, step).
    template <typename ClothAt>
    void loft(const LoftRing *ring, int ringCount, const QVector3D &across, int sides, ClothAt clothAt)
    {
        const int stride = sides + 1;
        QVarLengthArray<QVector3D, 192> points, normals;
        QVarLengthArray<QVector3D, 192> lights;
        QVector3D width = across;
        const RoundCorners &corners = roundCorners(sides);
        for (int index = 0; index < ringCount; ++index) {
            const QVector3D along = unit(ring[std::min(index + 1, ringCount - 1)].centre - ring[std::max(index - 1, 0)].centre);
            width = unit(width - along * QVector3D::dotProduct(width, along));
            const QVector3D depth = QVector3D::crossProduct(along, width);
            for (int step = 0; step <= sides; ++step) {
                const QPointF &corner = corners.at(static_cast<std::size_t>(step));
                points.append(ring[index].centre + width * static_cast<float>(corner.x() * ring[index].halfWidth)
                              + depth * static_cast<float>(corner.y() * ring[index].halfDepth));
            }
        }
        const double golden = g_goldenHour.load();
        for (int index = 0; index < ringCount; ++index)
            for (int step = 0; step <= sides; ++step) {
                const QVector3D &point = points[index * stride + step];
                const QVector3D round = points[index * stride + (step + 1) % sides] - points[index * stride + (step + sides - 1) % sides];
                const QVector3D along = points[std::min(index + 1, ringCount - 1) * stride + step] - points[std::max(index - 1, 0) * stride + step];
                QVector3D normal = unit(QVector3D::crossProduct(round, along));
                const QVector3D out = point - ring[index].centre;
                if (QVector3D::dotProduct(normal, out) < 0.0f)
                    normal = -normal;
                normals.append(normal);
                lights.append(toonLight(normal, golden));
            }
        for (int index = 0; index + 1 < ringCount; ++index)
            for (int step = 0; step < sides; ++step) {
                const int a = index * stride + step, b = a + 1, c = b + stride, d = a + stride;
                const Cloth cloth = clothAt(index, step);
                const std::array<int, 3> lower = cloth.leansLeft ? std::array{a, b, d} : std::array{a, b, c};
                const std::array<int, 3> upper = cloth.leansLeft ? std::array{b, c, d} : std::array{a, c, d};
                smoothFace(lower, points.constData(), normals.constData(), lights.constData(), cloth.lower);
                smoothFace(upper, points.constData(), normals.constData(), lights.constData(), cloth.upper);
            }
    }

    /// A ball, a little squashed along \a up by \a squash.
    // A shallow dome on a surface facing along \a normal: an oval \a acrossR
    // wide along \a across, \a upR tall at right angles to it, \a depth high.
    void lens(const QVector3D &centre, const QVector3D &normal, const QVector3D &across, double acrossR, double upR, double depth,
              const QColor &colour, int segments = 12)
    {
        constexpr int kRings = 2;
        const QVector3D upward = QVector3D::crossProduct(normal, across).normalized();
        QVarLengthArray<QVector3D, 48> grid;
        for (int ring = 0; ring <= kRings; ++ring)
            for (int segment = 0; segment <= segments; ++segment) {
                const double polar = M_PI_2 * ring / kRings;   // 0: the top of the dome, pi/2: its rim
                const double around = 2.0 * M_PI * segment / segments;
                grid.append(centre + normal * static_cast<float>(std::cos(polar) * depth)
                            + across * static_cast<float>(std::cos(around) * std::sin(polar) * acrossR)
                            + upward * static_cast<float>(std::sin(around) * std::sin(polar) * upR));
            }
        auto at = [&](int ring, int segment) -> const QVector3D & { return grid[ring * (segments + 1) + segment]; };
        const QVector3D inside = centre - normal * static_cast<float>(depth);
        for (int ring = 0; ring < kRings; ++ring)
            for (int segment = 0; segment < segments; ++segment) {
                triangle(at(ring, segment), at(ring + 1, segment), at(ring + 1, segment + 1), inside, colour);
                triangle(at(ring, segment), at(ring + 1, segment + 1), at(ring, segment + 1), inside, colour);
            }
    }

    void ball(const QVector3D &centre, double radius, const QColor &colour, const QVector3D &up = {0, 1, 0}, double squash = 1.0,
              bool fine = true, bool smooth = false)
    {
        const int kRings = smooth ? 8 : fine ? 6 : 4;
        const int kSegments = smooth ? 16 : fine ? 10 : 6;
        const QVector3D helper = std::abs(up.y()) < 0.9f ? QVector3D(0, 1, 0) : QVector3D(1, 0, 0);
        const QVector3D first = QVector3D::crossProduct(up, helper).normalized();
        const QVector3D second = QVector3D::crossProduct(up, first);
        QVarLengthArray<QVector3D, 160> grid;
        for (int ring = 0; ring <= kRings; ++ring)
            for (int segment = 0; segment <= kSegments; ++segment) {
                const double polar = M_PI * ring / kRings;
                const double around = 2.0 * M_PI * segment / kSegments;
                grid.append(centre + (up * static_cast<float>(std::cos(polar) * squash)
                                      + (first * static_cast<float>(std::cos(around)) + second * static_cast<float>(std::sin(around)))
                                          * static_cast<float>(std::sin(polar)))
                                * static_cast<float>(radius));
            }
        auto at = [&](int ring, int segment) -> const QVector3D & { return grid[ring * (kSegments + 1) + segment]; };
        for (int ring = 0; ring < kRings; ++ring)
            for (int segment = 0; segment < kSegments; ++segment) {
                triangle(at(ring, segment), at(ring + 1, segment), at(ring + 1, segment + 1), centre, colour);
                triangle(at(ring, segment), at(ring + 1, segment + 1), at(ring, segment + 1), centre, colour);
            }
    }

    /// Hair on a head: the head's own egg (\a radius, \a squash round
    /// \a centre) grown by \a grow, so the two never cut through each other,
    /// down from the crown to a hairline: \a frontDown of the way down over
    /// the brow (towards \a facing), \a sideDown over the ears, \a backDown
    /// to the nape (0 the crown, 1 the chin).
    void hair(const QVector3D &centre, double radius, double squash, double grow, const QVector3D &up, const QVector3D &facing,
              double frontDown, double sideDown, double backDown, const QColor &colour)
    {
        constexpr int kRings = 6;
        constexpr int kSegments = 16;
        const QVector3D side = QVector3D::crossProduct(facing, up).normalized();
        const double shellR = radius * grow;
        QVarLengthArray<QVector3D, static_cast<qsizetype>(kRings + 1) * (kSegments + 1)> grid;
        for (int ring = 0; ring <= kRings; ++ring)
            for (int segment = 0; segment <= kSegments; ++segment) {
                const double around = 2.0 * M_PI * segment / kSegments;
                const double ahead = std::cos(around);
                // Smoothly from the brow round the ears to the nape.
                const double down = ahead >= 0.0 ? sideDown + (frontDown - sideDown) * ahead * ahead
                                                 : sideDown + (backDown - sideDown) * ahead * ahead;
                const double polar = M_PI * down * ring / kRings;
                grid.append(centre + (up * static_cast<float>(std::cos(polar) * squash)
                                      + (facing * static_cast<float>(ahead) + side * static_cast<float>(std::sin(around)))
                                          * static_cast<float>(std::sin(polar)))
                                * static_cast<float>(shellR));
            }
        auto at = [&](int ring, int segment) -> const QVector3D & { return grid[ring * (kSegments + 1) + segment]; };
        // The hair ends at its rim: its ink line runs into the rim instead of
        // standing off it, and goes on round until the head hides it.
        const float inkM = m_inkFaces ? 0.0f : m_inkM;
        const quint32 dark = packed(colour.red() * 56 / 255, colour.green() * 56 / 255, colour.blue() * 64 / 255, 1.0f);
        auto rim = [&](int ring, int segment) {
            const QVector3D &corner = at(ring, segment);
            const QVector3D inked = ring == kRings ? corner : corner + unit(corner - centre) * inkM;
            return RaceView::GpuVertex{inked.x(), inked.y(), inked.z(), dark};
        };
        auto face = [&](const std::array<std::pair<int, int>, 3> &corners) {
            const QVector3D &a = at(corners[0].first, corners[0].second);
            const QVector3D &b = at(corners[1].first, corners[1].second);
            const QVector3D &c = at(corners[2].first, corners[2].second);
            triangle(a, b, c, centre, colour);
            const QVector3D middle = (a + b + c) / 3.0f;
            QVector3D normal = QVector3D::crossProduct(b - a, c - a);
            if (QVector3D::dotProduct(normal, middle - centre) < 0.0f)
                normal = -normal;
            if (inkM > 0.0f && QVector3D::dotProduct(normal, m_eye - middle) < 0.0f)
                append({rim(corners[0].first, corners[0].second), rim(corners[1].first, corners[1].second), rim(corners[2].first, corners[2].second)});
        };
        if (!m_inkFaces)
            m_inkM = 0.0f;
        for (int ring = 0; ring < kRings; ++ring)
            for (int segment = 0; segment < kSegments; ++segment) {
                face({{{ring, segment}, {ring + 1, segment}, {ring + 1, segment + 1}}});
                face({{{ring, segment}, {ring + 1, segment + 1}, {ring, segment + 1}}});
            }
        if (!m_inkFaces)
            m_inkM = inkM;
    }

private:
    void smoothFace(const std::array<int, 3> &face, const QVector3D *points, const QVector3D *normals, const QVector3D *lights,
                    const QColor &colour)
    {
        const int red = colour.red(), green = colour.green(), blue = colour.blue();
        const float alphaF = colour.alphaF();
        std::array<RaceView::GpuVertex, 3> corners;
        auto place = [&](std::size_t at, const QVector3D &point, quint32 rgba) { corners.at(at) = {point.x(), point.y(), point.z(), rgba}; };
        for (std::size_t at = 0; at < corners.size(); ++at) {
            const QVector3D &light = lights[face.at(at)];
            place(at, points[face.at(at)],
                  packed(litChannel(red, light.x()), litChannel(green, light.y()), litChannel(blue, light.z()), alphaF));
        }
        append(corners);
        if (m_inkM <= 0.0f)
            return;
        const QVector3D normal = normals[face[0]] + normals[face[1]] + normals[face[2]];
        if (m_inkFaces) {
            const QVector3D way = unit(normal);
            const QVector3D &first = points[face[0]], &second = points[face[1]], &third = points[face[2]];
            constexpr float kInsideM = 0.1f;
            m_inkFaces->append({first, second, third, (first + second + third) / 3.0f - way * kInsideM, way,
                                packRgba(red * 56 / 255, green * 56 / 255, blue * 64 / 255, 255), m_inkM});
            return;
        }
        const QVector3D toEye = m_eye - (points[face[0]] + points[face[1]] + points[face[2]]) / 3.0f;
        const float turnedAway = QVector3D::dotProduct(normal, toEye);
        if (turnedAway < 0.0f) {
            const quint32 dark = packed(red * 56 / 255, green * 56 / 255, blue * 64 / 255, 1.0f);
            for (std::size_t at = 0; at < corners.size(); ++at)
                place(at, points[face.at(at)] + normals[face.at(at)] * m_inkM, dark);
            append(corners);
        }
    }
    void add(const QVector3D &a, const QVector3D &b, const QVector3D &c, int red, int green, int blue, float alphaF)
    {
        const quint32 rgba = packed(red, green, blue, alphaF);
        const std::array<RaceView::GpuVertex, 3> corners{{{a.x(), a.y(), a.z(), rgba}, {b.x(), b.y(), b.z(), rgba}, {c.x(), c.y(), c.z(), rgba}}};
        append(corners);
    }
    void append(const std::array<RaceView::GpuVertex, 3> &corners)
    {
        const qsizetype at = m_out.size();
        m_out.resizeForOverwrite(at + 3);
        std::copy(corners.cbegin(), corners.cend(), m_out.data() + at);
    }
    quint32 packed(int red, int green, int blue, float alphaF) const
    {
        if (!m_glow && m_opacity >= 1.0 && alphaF >= 1.0f)
            return packRgba(red, green, blue, 255);
        if (m_glow) {
            red = m_glow->red();
            green = m_glow->green();
            blue = m_glow->blue();
            alphaF = m_glow->alphaF();
        }
        const double alpha = alphaF * m_opacity;
        // Premultiplied, as the pipeline blends; a glow covers little and adds its light.
        auto channel = [&](int value) { return std::clamp(rounded(value * alpha), 0, 255); };
        const double cover = m_glow ? 0.3 * alpha : alpha;
        return packRgba(channel(red), channel(green), channel(blue), std::clamp(rounded(255.0 * cover), 0, 255));
    }
    QVector<RaceView::GpuVertex> &m_out;
    double m_opacity;
    std::optional<QColor> m_glow;
    QVector3D m_eye;
    float m_inkM = 0.0f;
    QVector<RaceView::FanInkFace> *m_inkFaces = nullptr;
};

// A light shade on the ground where a body meets it, \a alongR by \a acrossR
// round \a centre: a crisp core and a fainter band round it, as a painted
// shadow. Drawn with the shadows, so overlapping ones darken the ground once.
template <typename Mesh>
void contactShade(Mesh &mesh, const QVector3D &centre, const QVector3D &along, const QVector3D &across, double alongR,
                  double acrossR, int alpha)
{
    constexpr int kSteps = 24;
    constexpr double kCore = 0.72;
    auto at = [&](double scale, int step) {
        const double angle = step * 2.0 * M_PI / kSteps;
        return centre + along * static_cast<float>(alongR * scale * std::cos(angle))
            + across * static_cast<float>(acrossR * scale * std::sin(angle));
    };
    const QColor core(0, 0, 0, alpha);
    const QColor rim(0, 0, 0, alpha / 2);
    for (int step = 0; step < kSteps; ++step) {
        mesh.flat(centre, at(kCore, step), at(kCore, step + 1), core);
        mesh.flat(at(kCore, step), at(1.0, step), at(1.0, step + 1), rim);
        mesh.flat(at(kCore, step), at(1.0, step + 1), at(kCore, step + 1), rim);
    }
}


// Where a solid rider's race number and name tag go.
struct RiderMarks {
    QVector3D backCentre;   // on the jersey, between the hips and the shoulders
    QVector3D backOut;      // out of the back
    QVector3D backUp;       // along the back, to the shoulders
    QVector3D across;       // to the rider's right
    QVector3D headTop;
    std::array<QVector3D, 2> levers;   // the brake hoods, left and right
};

// Skin from light to deep, one per rider for good; yours a warm mid tone.
QColor riderSkin(const RiderLook &look)
{
    if (look.robot)
        return RaceColours::kRobotMetal;
    using RaceColours::kSkins;
    const int picked = look.shape.skin >= 0 ? look.shape.skin : look.you ? RaceColours::kYourSkin
                                                                        : static_cast<int>(scatter(look.rider, 41) * static_cast<double>(kSkins.size()));
    return kSkins.at(static_cast<std::size_t>(picked) % kSkins.size());
}

// A rider's build, seen most from behind: how wide the hips, the waist and
// the shoulders are (the back's half widths), where the arms join, and limbs
// thicker or thinner than a man's.
struct RiderBuild {
    double hipM = 0.155;
    double waistM = 0.15;
    double chestM = 0.19;
    double shoulderM = 0.17;        // from the spine to the arm
    double shoulderBallM = 0.088;
    double limbs = 1.0;
    double depth = 1.0;             // of the trunk, front to back
    double size = 1.0;              // bones, and the bike fitted to them
};

RiderBuild riderBuild(const RiderLook &look)
{
    RiderBuild build = look.shape.woman ? RiderBuild{0.168, 0.126, 0.158, 0.143, 0.074, 0.88} : RiderBuild{};
    // Weight shows at the waist first, the shoulders and the limbs least.
    const double size = look.shape.size;
    auto wider = [&](double share) { return size * (1.0 + (look.shape.girth - 1.0) * share); };
    build.hipM *= wider(1.0);
    build.waistM *= wider(1.35);
    build.chestM *= wider(0.85);
    build.shoulderM *= wider(0.5);
    build.shoulderBallM *= wider(0.6);
    build.limbs *= wider(0.75);
    build.depth = wider(1.2);
    build.size = size;
    return build;
}

// The hair under the helmet: as picked, or one per rider for good.
QColor riderHair(const RiderLook &look)
{
    using RaceColours::kHairs;
    const int picked = look.shape.hairColour >= 0 ? look.shape.hairColour : look.you ? RaceColours::kYourHair
                                                                                    : static_cast<int>(scatter(look.rider, 57) * static_cast<double>(kHairs.size()));
    return kHairs.at(static_cast<std::size_t>(picked) % kHairs.size());
}

// A ponytail out from under a helmet or a cap and lying along the back
// (\a downBack), \a swing across as the body moves: tied close to the head,
// full in the middle, thin at its end, short of the race number.
template <typename Mesh>
void buildPonytail(Mesh &mesh, const QVector3D &head, const QVector3D &back, const QVector3D &up, const QVector3D &downBack,
                   const QVector3D &across, double swing, const QColor &hair, bool near)
{
    const int sides = near ? 8 : 4;
    const QVector3D tie = head + back * 0.145f - up * 0.03f;
    const QVector3D full = tie + (back + downBack).normalized() * 0.06f + across * static_cast<float>(0.3 * swing);
    const QVector3D low = full + downBack * 0.05f + back * 0.012f + across * static_cast<float>(0.6 * swing);
    const QVector3D end = low + downBack * 0.035f + back * 0.008f + across * static_cast<float>(swing);
    mesh.tube(head + back * 0.08f - up * 0.03f, tie, 0.055, 0.032, hair, sides);
    if (near)
        mesh.ball(tie, 0.034, hair.darker(170), up, 1.0, false);   // the hair tie
    mesh.tube(tie, full, 0.03, 0.05, hair, sides);
    mesh.tube(full, low, 0.05, 0.042, hair, sides);
    mesh.tube(low, end, 0.042, 0.008, hair, sides);
}

// How the second colour lies on a jersey.
enum class Pattern { Plain, Hoops, Stripes, Sash, Chevron, Halves, Argyle, Zigzag, Fade, Yoke };

// What a rider wears and rides besides the jersey's own colour, the same for good.
struct RiderKit {
    QColor frame{0x3a, 0x3d, 0x44};
    QColor shorts = kShorts;
    QColor socks = Qt::white;
    QColor helmet{0xf2, 0xf2, 0xee};
    std::optional<QColor> band;
    std::optional<QColor> sleeves;   // sleeves and shoulder caps in the second colour
    Pattern pattern = Pattern::Plain;
    QColor second;
    std::optional<QColor> cuffs;
};

// The bots ride for a handful of made-up teams, each its own kit and bikes, so
// you know a wheel from afar: never your orange or a leader's yellow.
struct Team {
    QColor jersey, second, sleeves, shorts, helmet, socks, frame;
    Pattern pattern;
};
const Team &teamOf(int number)
{
    static const QColor kWhite(0xf2, 0xf0, 0xea), kBlack(0x2a, 0x2b, 0x30), kNavy(0x24, 0x33, 0x66), kSky(0x8c, 0xc4, 0xec),
        kTeal(0x2a, 0x9d, 0x8f), kGreen(0x36, 0x8c, 0x52), kPurple(0x6c, 0x44, 0xa4), kPink(0xec, 0x7a, 0xa4), kGold(0xe2, 0xb4, 0x3c),
        kWine(0x6e, 0x2a, 0x46), kCream(0xf0, 0xe4, 0xc8), kMint(0x9c, 0xe0, 0xc0),
        kSilver(0xb4, 0xba, 0xc4);
    static const std::array<Team, 10> kTeams{{
        {kJersey, kWhite, kWhite, kNavy, kWhite, kWhite, kNavy, Pattern::Yoke},
        {kNavy, kGold, kNavy, kNavy, kGold, kNavy, kGold, Pattern::Chevron},
        {kTeal, kWhite, kTeal, kBlack, kTeal, kWhite, kTeal, Pattern::Sash},
        {kSky, kNavy, kSky, kNavy, kWhite, kNavy, kSky, Pattern::Hoops},
        {kGreen, kWhite, kGreen, kBlack, kWhite, kGreen, kWhite, Pattern::Stripes},
        {kWhite, kPink, kPink, kBlack, kPink, kPink, kWhite, Pattern::Argyle},
        {kBlack, kMint, kMint, kBlack, kBlack, kMint, kMint, Pattern::Halves},
        {kPurple, kSky, kSky, kPurple.darker(150), kPurple, kSky, kPurple, Pattern::Fade},
        {kCream, kWine, kWine, kWine, kCream, kCream, kWine, Pattern::Hoops},
        {kSilver, kBlack, kSilver, kBlack, kSilver, kBlack, kSilver, Pattern::Zigzag},
    }};
    // Stepped through evenly (3 shares no factor with 10), so teammates are spread over the field.
    return kTeams.at(static_cast<std::size_t>(std::abs(number) * 3) % kTeams.size());
}

// Bots are spread over the teams; a friend's follows from their name, so everyone in the room sees the same.
int teamNumber(const RaceSimulation::Rider &rider, int index)
{
    if (!rider.isRemote)
        return index;
    return std::accumulate(rider.name.cbegin(), rider.name.cend(), 0, [](int sum, QChar letter) { return (sum * 31 + letter.unicode()) % 9973; });
}

RiderKit riderKit(const RiderLook &look)
{
    RiderKit kit;
    if (look.robot) {
        kit.frame = kit.shorts = RaceColours::kRobotDark;
        kit.socks = kit.helmet = RaceColours::kRobotShell;
        kit.cuffs = RaceColours::kRobotDark;
        kit.band = RaceColours::kRobotLight;
        return kit;
    }
    if (look.you)
        return kit;
    const Team &team = teamOf(look.team);
    kit.frame = team.frame;
    kit.shorts = team.shorts;
    kit.socks = team.socks;
    kit.helmet = team.helmet;
    kit.sleeves = team.sleeves;
    kit.cuffs = team.second;
    kit.pattern = team.pattern;
    kit.second = team.second;
    kit.band = team.second;
    return kit;
}

// The jersey is a mesh of rows up the back and seams round it.
constexpr int kJerseyRows = 9;
constexpr int kJerseySeams = 16;
Cloth clothAt(const RiderKit &kit, const QColor &jersey, int row, int seam)
{
    const QColor &second = kit.second;
    auto both = [](const QColor &colour) { return Cloth{colour, colour}; };
    auto when = [&](bool on) -> const QColor & { return on ? second : jersey; };
    const bool right = seam >= 0;
    switch (kit.pattern) {
    case Pattern::Plain: break;
    case Pattern::Hoops: return both(when(row % 3 == 1));
    case Pattern::Stripes: return both(when((seam + kJerseySeams) % 4 == 1 || (seam + kJerseySeams) % 4 == 2));
    case Pattern::Halves: return both(when(right));
    case Pattern::Yoke: return both(when(row >= kJerseyRows - 3));
    case Pattern::Sash: {
        // From the left hip over the right shoulder, the chest as the back.
        constexpr int kSide = kJerseySeams / 4;
        const bool chest = seam >= kSide || seam < -kSide;
        const int across = !chest ? seam : right ? 2 * kSide - 1 - seam : -2 * kSide - 1 - seam;
        const int climb = row - across;
        auto on = [](int lines) { return lines >= 2 && lines < 5; };
        return {when(on(climb - 1)), when(on(climb)), chest};
    }
    case Pattern::Chevron: {
        // Points down the spine, the arms climbing round both sides.
        const int across = right ? seam : -seam - 1;
        const int climb = row - across;
        auto on = [](int lines) { return (lines >= 1 && lines < 3) || lines == 4; };
        return {when(on(climb - 1)), when(on(climb)), !right};
    }
    case Pattern::Argyle: {
        // Diamonds two seams wide: the diagonal turns with every square.
        const bool leansLeft = ((row + seam) & 1) != 0;
        const bool lowerOn = leansLeft ? (((row + seam + 1) >> 1) + ((row - seam + 1) >> 1)) & 1 : (((row + seam) >> 1) + ((row - seam - 1) >> 1)) & 1;
        return {when(lowerOn), when(!lowerOn), leansLeft};
    }
    case Pattern::Zigzag: {
        const bool leansLeft = (seam & 1) != 0;
        if (row == 6)   // over the race number
            return {jersey, second, leansLeft};
        if (row == 8)
            return {second, jersey, leansLeft};
        return both(when(row == 7));
    }
    case Pattern::Fade: {
        const double share = std::clamp((row - 1.0) / (kJerseyRows - 3.0), 0.0, 1.0);
        return both(fade(jersey, second, share));
    }
    }
    return both(jersey);
}

// A road helmet: one shell over the head, low over the brow and lower at the
// back where it hugs the skull and ends in a short tail, slotted with vents
// running back from the crown, a dark rim, and straps under the chin.
template <typename Mesh>
void buildHelmet(Mesh &mesh, const QVector3D &head, const QVector3D &forward, const QVector3D &up, const QColor &shell,
                 const QColor &accent)
{
    constexpr int kSegments = 20;
    constexpr int kRings = 6;
    constexpr double kTopM = 0.128;       // the crown over the shell's middle
    constexpr double kMiddleUpM = 0.018;  // the shell's middle over the head's
    const QVector3D level = (forward - up * QVector3D::dotProduct(forward, up)).normalized();
    const QVector3D side = QVector3D::crossProduct(level, up).normalized();
    const QVector3D middle = head + up * static_cast<float>(kMiddleUpM) - level * 0.012f;
    const QColor vent = shell.lightness() > 128 ? QColor(0x2c, 0x2e, 0x34) : QColor(0x5a, 0x5e, 0x66);
    const QColor rim = accent.darker(150);
    // Round the head: 0 ahead, pi behind.
    auto reach = [](double around) {
        const double ahead = std::cos(around);
        const double outM = ahead >= 0.0 ? 0.138 * ahead : 0.165 * -ahead;   // longer behind: the tail
        return std::hypot(outM, 0.127 * std::sin(around));
    };
    auto rimUp = [](double around) {
        const double behind = (1.0 - std::cos(around)) / 2.0;
        return 0.012 - 0.07 * behind * behind;   // over the brow, down over the back of the head
    };
    auto at = [&](int ring, int segment) {
        const double around = 2.0 * M_PI * segment / kSegments;
        const double lowest = std::acos(std::clamp((rimUp(around) - kMiddleUpM) / kTopM, -0.95, 1.0));
        // Rings closer together towards the rim, so the rim is a thin band.
        static constexpr std::array<double, kRings + 1> kShare{0.0, 0.22, 0.43, 0.62, 0.79, 0.92, 1.0};
        const double polar = lowest * kShare.at(static_cast<std::size_t>(ring));
        const double out = reach(around) * std::sin(polar);
        const double tailLift = std::max(0.0, -std::cos(around)) * 0.02 * std::sin(polar);
        return middle + up * static_cast<float>(kTopM * std::cos(polar) + tailLift)
            + (level * static_cast<float>(std::cos(around)) + side * static_cast<float>(std::sin(around))) * static_cast<float>(out);
    };
    for (int ring = 0; ring < kRings; ++ring)
        for (int segment = 0; segment < kSegments; ++segment) {
            const double around = 2.0 * M_PI * (segment + 0.5) / kSegments;
            const bool overEar = std::abs(std::sin(around)) > 0.8;
            const bool slot = segment % 2 == 1 && ring >= 1 && ring <= kRings - 3 && !overEar;
            const QColor colour = ring == kRings - 1 ? rim : slot ? vent : shell;
            mesh.triangle(at(ring, segment), at(ring + 1, segment), at(ring + 1, segment + 1), middle, colour);
            mesh.triangle(at(ring, segment), at(ring + 1, segment + 1), at(ring, segment + 1), middle, colour);
        }
    // Straps from in front of and behind each ear, meeting below it and running under the chin.
    const QColor strap(0x1e, 0x1f, 0x24);
    const QVector3D chin = head - up * 0.115f + level * 0.055f;
    for (const float sideSign : {-1.0f, 1.0f}) {
        const QVector3D ear = head + side * (sideSign * 0.105f) - up * 0.02f;
        const QVector3D below = ear - up * 0.05f + level * 0.02f;
        mesh.tube(ear + level * 0.02f, below, 0.0035, 0.0035, strap, 4);
        mesh.tube(ear - level * 0.03f, below, 0.0035, 0.0035, strap, 4);
        mesh.tube(below, chin + side * (sideSign * 0.03f), 0.0035, 0.0035, strap, 4);
    }
}

// Skull, jaw, ears and nose; most of the skull is under the helmet or cap.
void buildSkull(RiderMesh &mesh, const QVector3D &head, const QVector3D &facing, const QVector3D &up, const QColor &skin)
{
    mesh.ball(head, 0.107, skin, up, 1.0, true, true);
    const QVector3D side = QVector3D::crossProduct(facing, up).normalized();
    mesh.loft({{head + facing * 0.02f - up * 0.03f, 0.088, 0.085, skin}, {head + facing * 0.035f - up * 0.09f, 0.07, 0.064, skin},
               {head + facing * 0.045f - up * 0.123f, 0.04, 0.036, skin}, {head + facing * 0.047f - up * 0.13f, 0.01, 0.01, skin}},
              side, 12);
    mesh.loft({{head + facing * 0.1f + up * 0.012f, 0.009, 0.012, skin}, {head + facing * 0.114f - up * 0.018f, 0.014, 0.017, skin},
               {head + facing * 0.104f - up * 0.034f, 0.011, 0.01, skin}}, side, 6);
    for (const float sideSign : {-1.0f, 1.0f})
        mesh.ball(head + side * (sideSign * 0.106f) - facing * 0.012f - up * 0.022f, 0.022, skin.darker(108), up, 1.25, false);
}

// Short hair: over the back and the sides of the head, and the crown when nothing \a covered it.
void buildHair(RiderMesh &mesh, const QVector3D &head, const QVector3D &facing, const QVector3D &up, const QColor &hair, bool covered)
{
    if (!covered) {
        mesh.hair(head, 0.107, 1.0, 1.13, up, facing, 0.33, 0.47, 0.7, hair);
        // Swept up and across over the brow.
        const QVector3D side = QVector3D::crossProduct(facing, up).normalized();
        mesh.loft({{head + side * 0.075f + facing * 0.06f + up * 0.066f, 0.012, 0.014, hair}, {head + side * 0.045f + facing * 0.082f + up * 0.084f, 0.028, 0.03, hair},
                   {head - side * 0.005f + facing * 0.08f + up * 0.102f, 0.034, 0.036, hair}, {head - side * 0.05f + facing * 0.058f + up * 0.1f, 0.026, 0.03, hair},
                   {head - side * 0.085f + facing * 0.03f + up * 0.08f, 0.01, 0.012, hair}}, facing, 10);
        return;
    }
    mesh.ball(head - facing * 0.018f + up * 0.012f, 0.1085, hair, up, 1.0, true, true);
}

// Sports glasses: one lens before each eye, joined over the nose, the arms back to the ears.
void buildGlasses(RiderMesh &mesh, const QVector3D &head, const QVector3D &facing, const QVector3D &up, RiderShape::Glasses glasses)
{
    if (glasses == RiderShape::Glasses::None)
        return;
    const QColor lens = RaceColours::kGlasses.at(static_cast<std::size_t>(glasses));
    const QColor frame(0x1c, 0x1d, 0x22);
    const QVector3D side = QVector3D::crossProduct(facing, up).normalized();
    const float inkM = mesh.inkWidth();
    mesh.setInkWidth(inkM * 0.6f);
    for (const float eye : {-1.0f, 1.0f}) {
        const QVector3D normal = (facing * 0.1f + side * (eye * 0.056f) - up * 0.026f).normalized();
        const QVector3D across = QVector3D::crossProduct(up, normal).normalized();
        const QVector3D at = head + normal * 0.121f;
        mesh.lens(at, normal, across, 0.037, 0.026, 0.008, lens);
        mesh.setInkWidth(0.0f);
        mesh.lens(at + normal * 0.005f + up * 0.009f - side * (eye * 0.008f), normal, across, 0.012, 0.005, 0.0045, lens.lighter(190), 8);   // a glint
        mesh.tube(head + facing * 0.121f - up * 0.02f, at + up * 0.012f, 0.005, 0.005, frame, 5);
        mesh.tube(at + side * (eye * 0.028f) + up * 0.008f, head + side * (eye * 0.112f) - up * 0.004f, 0.0045, 0.0045, frame, 5);
        mesh.setInkWidth(inkM * 0.6f);
    }
    mesh.setInkWidth(inkM);
}

// A rider's face in the fans' cartoon style: round eyes looking up the road
// from under the helmet, brows, and a mouth that opens with the \a effort (0..1).
void buildFace(RiderMesh &mesh, const QVector3D &head, const QVector3D &facing, const QVector3D &up, const QColor &skin,
               const QColor &brow, double effort)
{
    const QVector3D side = QVector3D::crossProduct(facing, up).normalized();
    const float inkM = mesh.inkWidth();
    for (const float eye : {-1.0f, 1.0f}) {
        const QVector3D normal = (facing * 0.1f + side * (eye * 0.052f) - up * 0.029f).normalized();
        const QVector3D across = QVector3D::crossProduct(up, normal).normalized();
        const QVector3D at = head + normal * 0.107f;
        mesh.setInkWidth(inkM * 0.6f);
        mesh.lens(at, normal, across, 0.026, 0.03, 0.0075, QColor(0xfa, 0xf8, 0xf2));
        mesh.setInkWidth(0.0f);
        const QVector3D pupil = at + normal * 0.004f + side * (eye * 0.002f);
        mesh.lens(pupil, normal, across, 0.0135, 0.018, 0.0085, QColor(0x1e, 0x18, 0x16), 10);
        mesh.lens(pupil + normal * 0.003f + side * 0.005f + up * 0.008f, normal, across, 0.005, 0.006, 0.0085, QColor(0xfa, 0xf8, 0xf2), 6);
        // The lid, lower with the effort: riding, not startled.
        mesh.lens(at + up * static_cast<float>(0.024 - 0.006 * effort) + normal * 0.0015f, normal, across, 0.0275, 0.014, 0.0115, skin.darker(106), 10);
        // Working hard, the brows come down towards the nose.
        const auto frown = static_cast<float>(0.012 * effort);
        const QVector3D over = at + up * 0.03f + normal * 0.01f;
        mesh.tube(over - side * (eye * 0.02f) - up * frown, over + side * (eye * 0.022f) + up * (frown * 0.4f), 0.006, 0.0045, brow, 5);
    }
    const QVector3D mouth = head + facing * 0.11f - up * 0.08f;
    const auto open = static_cast<float>(std::clamp((effort - 0.35) / 0.5, 0.0, 1.0));
    const QColor lips = skin.darker(170);
    if (open > 0.15f)
        mesh.lens(mouth - facing * 0.006f, facing, side, 0.027, 0.005 + 0.01 * static_cast<double>(open), 0.006, fade(skin, QColor(0x2a, 0x14, 0x12), 0.75), 10);
    else
        for (const float end : {-1.0f, 1.0f})
            mesh.tube(mouth, mouth + side * (end * 0.024f) + up * 0.007f - facing * 0.006f, 0.0038, 0.003, lips, 4);
    mesh.setInkWidth(inkM);
}

// The pace rider's head: a rounded shell, a dark visor with two lights for eyes, and an aerial.
void buildRobotHead(RiderMesh &mesh, const QVector3D &head, const QVector3D &facing, const QVector3D &up)
{
    using namespace RaceColours;
    const QVector3D side = QVector3D::crossProduct(facing, up).normalized();
    auto at = [&](double aheadM, double upM, double sideM = 0.0) {
        return head + facing * static_cast<float>(aheadM) + up * static_cast<float>(upM) + side * static_cast<float>(sideM);
    };
    mesh.loft({{at(-0.005, -0.125), 0.05, 0.05, kRobotMetal}, {at(0.0, -0.11), 0.1, 0.1, kRobotShell}, {at(0.0, -0.07), 0.118, 0.12, kRobotShell},
               {at(0.0, 0.05), 0.122, 0.124, kRobotShell}, {at(-0.005, 0.1), 0.104, 0.106, kRobotShell}, {at(-0.01, 0.125), 0.06, 0.062, kRobotShell},
               {at(-0.01, 0.13), 0.01, 0.01, kRobotShell}}, side, 14);
    const float inkM = mesh.inkWidth();
    for (const double ear : {-1.0, 1.0}) {
        mesh.tube(at(0.0, 0.0, ear * 0.112), at(0.0, 0.0, ear * 0.142), 0.042, 0.036, kRobotDark, 12);
        mesh.tube(at(0.0, 0.0, ear * 0.142), at(0.0, 0.0, ear * 0.146), 0.02, 0.02, kRobotLight, 10);
    }
    mesh.lens(at(0.112, 0.005), facing, side, 0.092, 0.05, 0.022, kRobotDark, 16);
    // Seen from behind: a vent, and a light to follow.
    mesh.lens(at(-0.116, 0.0), -facing, side, 0.06, 0.034, 0.014, kRobotDark, 12);
    mesh.setInkWidth(0.0f);
    for (const double eye : {-1.0, 1.0})
        mesh.lens(at(0.132, 0.008, eye * 0.04), (facing + side * static_cast<float>(eye * 0.15)).normalized(), side, 0.019, 0.023, 0.008, kRobotLight, 12);
    mesh.lens(at(-0.128, 0.0), -facing, side, 0.036, 0.011, 0.008, kRobotLight, 10);
    mesh.setInkWidth(inkM);
    mesh.tube(at(-0.02, 0.12), at(-0.035, 0.215), 0.007, 0.005, kRobotMetal, 6);
    mesh.ball(at(-0.037, 0.228), 0.02, kRobotLight, up, 1.0, false);
}

// How far each wheel's hub is from the middle of the bike.
constexpr double kAxleM = 0.5;

// A limb from \a root to \a target, \a upperM then \a lowerM long, bending
// towards \a bendTowards; returns the joint (the knee, the elbow). Out of
// reach, the limb points straight at the target.
QVector3D limbJoint(const QVector3D &root, const QVector3D &target, double upperM, double lowerM, const QVector3D &bendTowards)
{
    const QVector3D toTarget = target - root;
    const double reach = std::clamp(static_cast<double>(toTarget.length()), 1e-4, upperM + lowerM - 1e-4);
    const QVector3D along = toTarget.normalized();
    QVector3D bend = bendTowards - along * QVector3D::dotProduct(bendTowards, along);
    bend = bend.lengthSquared() > 1e-8f ? bend.normalized() : QVector3D(0, 1, 0);
    const double alongM = (upperM * upperM - lowerM * lowerM + reach * reach) / (2.0 * reach);
    const double outM = std::sqrt(std::max(0.0, upperM * upperM - alongM * alongM));
    return root + along * static_cast<float>(alongM) + bend * static_cast<float>(outM);
}

// A drink bottle from its foot along \a along, its nozzle at the end.
template <typename Mesh>
void buildBottle(Mesh &mesh, const QVector3D &foot, const QVector3D &along)
{
    mesh.tube(foot, foot + along * 0.9f, 0.034, 0.034, QColor(0xe8, 0xe6, 0xe0), 12);
    mesh.tube(foot + along * 0.9f, foot + along, 0.018, 0.012, QColor(0x22, 0x23, 0x27), 10);
}

// The rider drawRider paints, as solid shapes for the graphics card: the same
// skeleton, poses and pedalling, seen from any side and lit by the sun. A
// ghost is a glow of light in its colour.
RiderMarks buildRider(QVector<RaceView::GpuVertex> &out, const QVector3D &groundUnderRoad, const QVector3D &forward,
                      const QVector3D &right, const QVector3D &up, const RiderLook &look, double opacity, bool near,
                      QVector<RaceView::GpuVertex> *shadows = nullptr, double sunShare = 0.0,
                      const QVector3D &eye = {}, float inkM = 0.0f, bool far = false)
{
    const RiderBuild build = riderBuild(look);
    // The tyres roll on the road's surface, which lies a few centimetres over the ground.
    constexpr float kRoadSurfaceM = 0.05f;
    const QVector3D ground = groundUnderRoad + QVector3D(0, kRoadSurfaceM, 0);
    RiderMesh mesh(out, opacity, look.ghost ? std::optional<QColor>(look.jersey) : std::nullopt);
    if (!look.ghost && opacity >= 1.0) {
        mesh.ink(eye, inkM);
    }
    const double sprintShare = look.sprintShare;
    const double climbShare = look.climbShare;
    const double seatedShare = std::max(0.0, 1.0 - sprintShare - climbShare);
    const double standingShare = sprintShare + climbShare;
    auto blend = [&](double seated, double climbing, double sprinting) {
        return seatedShare * seated + climbShare * climbing + sprintShare * sprinting;
    };
    // Radians, from race footage: about ten degrees each way in a sprint, a degree or two seated and working hard.
    const double rockAmplitude = blend(0.03 * look.effort, 0.11, 0.19);
    const double drive = -std::cos(look.pedalPhase + RacePose::kBodyLagRad);
    // Out of the saddle the bike leans away from the leg pushing down, once a stroke.
    const double rock = -rockAmplitude * drive;
    auto tilted = [&](double angle) {
        return (up * static_cast<float>(std::cos(angle)) + right * static_cast<float>(std::sin(angle))).normalized();
    };
    // Stopped with a foot down, bike and rider lean onto that foot.
    const double footDown = look.footDown;
    const QVector3D bikeUp = tilted(rock - 0.14 * footDown + look.jolt.bikeRollRad);
    // Standing, the torso stays almost still over the road while the bike swings under it.
    const QVector3D bodyUp = tilted(blend(-0.25, -0.08, -0.08) * rock - 0.08 * footDown);
    auto point = [&](double alongM, double acrossM, double upM, const QVector3D &upAxis) {
        const QVector3D acrossAxis = QVector3D::crossProduct(forward, upAxis).normalized();
        return ground + forward * static_cast<float>(alongM) + acrossAxis * static_cast<float>(acrossM)
            + upAxis * static_cast<float>(upM);
    };
    const QVector3D level(0, 1, 0);
    auto at = [&](double alongM, double acrossM, double upM) {
        const double frontShare = (alongM + kAxleM) / (2.0 * kAxleM);
        const double joltM = look.jolt.backWheelM + (look.jolt.frontWheelM - look.jolt.backWheelM) * frontShare;
        return point(alongM, acrossM, upM + joltM, bikeUp);
    };
    // The bike fits its rider: from the bottom bracket, the saddle, the bars and
    // the body are all nearer or further by the same share. The wheels stay.
    auto fitAlong = [&](double alongM) { return kBracketAlongM + (alongM - kBracketAlongM) * build.size; };
    auto fitUp = [&](double upM) { return kBracketUpM + (upM - kBracketUpM) * build.size; };
    auto body = [&](double alongM, double acrossM, double upM) { return point(fitAlong(alongM), acrossM, fitUp(upM), bodyUp); };
    // A far rider is a few pixels across: three-sided tubes still read round.
    const int sides = near ? 8 : far ? 3 : 4;

    // The shadow and, under you while drafting, the draft ring: flat on the road.
    auto ring = [&](double alongR, double acrossR, double lift, int step) {
        const double angle = step * M_PI / 12.0;
        return point(alongR * std::cos(angle), acrossR * std::sin(angle), lift, level);
    };
    constexpr double kOverRoadM = 0.03;   // over the road's paint
    // Without the sun's shadow (night, a low or hidden sun) a pool of shade
    // grounds the rider; in the sun the shadow map casts the real shadow, and
    // the pool fades out so the two never overlap.
    if (!look.ghost && sunShare < 0.99) {
        QVector<RaceView::GpuVertex> &shade = shadows ? *shadows : out;
        RiderMesh pool(shade, opacity);
        contactShade(pool, ring(0, 0, kOverRoadM, 0), forward, QVector3D::crossProduct(forward, level).normalized(),
                     0.78, 0.31, qRound(105.0 * (1.0 - sunShare)));
    }
    if (look.drafting)
        for (int step = 0; step < 24; ++step) {
            const double lift = kOverRoadM + 0.005;
            const QVector3D a = ring(0.9, 0.46, lift, step), b = ring(0.9, 0.46, lift, step + 1);
            const QVector3D c = ring(1.0, 0.54, lift, step + 1), d = ring(1.0, 0.54, lift, step);
            mesh.flat(a, b, c, kDraft);
            mesh.flat(a, c, d, kDraft);
        }

    // A rider sheltering you: a thin ring, stronger the more shelter it gives.
    // Lifted clear of the road, which rises over a rider's own ground ahead of you.
    if (look.shelterToYou > 0.05) {
        QColor faint = kDraft;
        faint.setAlphaF(static_cast<float>(0.25 + 0.45 * std::min(1.0, look.shelterToYou)));
        for (int step = 0; step < 24; ++step) {
            const double lift = 0.1;
            const QVector3D a = ring(0.95, 0.5, lift, step), b = ring(0.95, 0.5, lift, step + 1);
            const QVector3D c = ring(1.0, 0.54, lift, step + 1), d = ring(1.0, 0.54, lift, step);
            mesh.flat(a, b, c, faint);
            mesh.flat(a, c, d, faint);
        }
    }

    // Wheels: a tyre round each hub, a lighter rim inside it, the hub.
    constexpr double kWheelR = 0.34;
    const int wheelSteps = near ? 28 : far ? 8 : 10;
    const QColor rim(0x6a, 0x6e, 0x76);
    for (const double hub : {-kAxleM, kAxleM}) {
        auto onWheel = [&](double radius, int step) {
            const double angle = 2.0 * M_PI * step / wheelSteps;
            return at(hub + radius * std::cos(angle), 0.0, kWheelR + radius * std::sin(angle));
        };
        const double tyreM = near ? 0.017 : 0.021;
        for (int step = 0; step < wheelSteps; ++step)
            mesh.tube(onWheel(kWheelR - tyreM * 0.7, step), onWheel(kWheelR - tyreM * 0.7, step + 1), tyreM, tyreM, kTyre,
                      near ? 6 : far ? 3 : 4, false);
        if (near) {
            // A deep rim, its flat sides lit as one, and spokes in pairs.
            for (const double side : {-1.0, 1.0}) {
                const QVector3D sideways = (at(hub, side, kWheelR) - at(hub, 0, kWheelR)).normalized();
                for (int step = 0; step < wheelSteps; ++step) {
                    const QVector3D out = sideways * 0.011f;
                    const QVector3D a = onWheel(kWheelR - 0.024, step) + out, b = onWheel(kWheelR - 0.024, step + 1) + out;
                    const QVector3D c = onWheel(kWheelR - 0.068, step + 1) + out * 0.4f, d = onWheel(kWheelR - 0.068, step) + out * 0.4f;
                    const QVector3D inside = (a + c) / 2.0f - sideways;
                    const float ink = mesh.inkWidth();
                    mesh.setInkWidth(0.0f);
                    mesh.triangle(a, b, c, inside, rim);
                    mesh.triangle(a, c, d, inside, rim);
                    mesh.setInkWidth(ink);
                }
            }
            constexpr int kPairs = 5;   // more would seem to turn backwards at speed
            for (int spoke = 0; spoke < 2 * kPairs; ++spoke) {
                const int pair = spoke / 2;
                const double angle = 2.0 * M_PI * pair / kPairs + (spoke % 2 ? 0.13 : -0.13) - look.wheelAngle;
                const double offset = spoke % 2 ? 0.02 : -0.02;
                mesh.tube(at(hub, offset, kWheelR), at(hub + (kWheelR - 0.06) * std::cos(angle), 0.0, kWheelR + (kWheelR - 0.06) * std::sin(angle)),
                          0.0028, 0.0028, QColor(0x9a, 0x9e, 0xa6), 3, false);
            }
            // The brake disc on the left.
            mesh.tube(at(hub, -0.036, kWheelR), at(hub, -0.04, kWheelR), 0.07, 0.07, QColor(0x86, 0x8a, 0x92), 16);
        }
        mesh.tube(at(hub, -0.05, kWheelR), at(hub, 0.05, kWheelR), 0.02, 0.02, kTyre, 4);
    }
    if (near) {
        // The drivetrain, on the right: cassette, chain and derailleur.
        const QColor metal(0x9a, 0x9e, 0xa6);
        const QColor chain(0x4a, 0x4d, 0x54);
        mesh.tube(at(-kAxleM, 0.022, kWheelR), at(-kAxleM, 0.036, kWheelR), 0.056, 0.05, metal, 16);
        mesh.tube(at(-kAxleM, 0.036, kWheelR), at(-kAxleM, 0.052, kWheelR), 0.036, 0.028, metal.darker(125), 14);
        const QVector3D upperJockey = at(-kAxleM + 0.02, 0.044, kWheelR - 0.085);
        const QVector3D lowerJockey = at(-kAxleM + 0.055, 0.044, kWheelR - 0.15);
        mesh.tube(at(-kAxleM, 0.044, kWheelR + 0.042), at(-0.05, 0.07, 0.395), 0.005, 0.005, chain, 4);
        mesh.tube(lowerJockey, at(-0.05, 0.07, 0.205), 0.005, 0.005, chain, 4);
        mesh.tube(at(-kAxleM, 0.05, kWheelR), upperJockey, 0.009, 0.012, QColor(0x22, 0x23, 0x27), 5);
        mesh.tube(upperJockey, lowerJockey, 0.014, 0.014, QColor(0x22, 0x23, 0x27), 6);
    }
    // Frame, fork, seat post and saddle, bars.
    const RiderKit kit = riderKit(look);
    const QColor frame = kit.frame;
    const QColor tape(0x22, 0x23, 0x27);
    const QVector3D bottomBracket = at(-0.05, 0, 0.3);
    const QVector3D seatTop = at(fitAlong(-0.2), 0, fitUp(0.85));
    // A road bike: the bars a little under the saddle, not above it like a town bike's.
    const double barM = fitUp(0.86);
    const double reachM = fitAlong(0.48) - 0.48;   // the bars, further for a tall rider
    const double headM = 0.5 * reachM;             // half in the frame, half in the stem
    const QVector3D headTop = at(0.42 + headM, 0, barM - 0.03);
    // The bottle, on the down tube.
    const QVector3D bottleFoot = at(0.057 + 0.22 * headM, 0, 0.489), bottleTop = at(0.222 + 0.55 * headM, 0, 0.676);
    if (near) {
        const QVector3D acrossBike = (at(0, 1, 0) - at(0, 0, 0)).normalized();
        auto framePiece = [&](const QVector3D &from, const QVector3D &to, double fromM, double toM, const QColor &colour, double deeper = 1.0) {
            mesh.loft({{from, fromM, fromM * deeper, colour}, {(from + to) / 2.0f, (fromM + toM) / 2.1, (fromM + toM) / 2.1 * deeper, colour},
                       {to, toM, toM * deeper, colour}}, acrossBike, 8);
        };
        const QVector3D seatClamp = at(fitAlong(-0.183), 0, fitUp(0.77));
        const QVector3D headLow = at(0.44 + headM, 0, 0.7);
        framePiece(bottomBracket, seatClamp, 0.021, 0.017, frame, 1.3);
        framePiece(seatClamp, at(fitAlong(-0.2), 0, fitUp(0.88) - 0.01), 0.013, 0.013, tape, 1.3);   // the seat post
        framePiece(seatClamp, headTop, 0.015, 0.019, frame);
        framePiece(bottomBracket, headLow, 0.026, 0.024, frame, 1.25);
        framePiece(headLow, headTop, 0.024, 0.022, frame);
        framePiece(headTop, at(0.42 + headM, 0, barM), 0.018, 0.018, tape);
        framePiece(at(0.42 + headM, 0, barM), at(0.48 + reachM, 0, barM), 0.017, 0.017, tape);   // the stem
        mesh.tube(at(-0.05, -0.045, 0.3), at(-0.05, 0.05, 0.3), 0.027, 0.027, frame, 10);
        for (const int side : {-1, 1}) {   // the stays and the fork pass either side of the wheels
            const QVector3D rearHub = at(-kAxleM, side * 0.055, kWheelR);
            framePiece(at(-0.07, side * 0.03, 0.3), rearHub, 0.012, 0.009, frame, 1.3);
            framePiece(at(fitAlong(-0.178), side * 0.014, fitUp(0.71)), rearHub, 0.008, 0.008, frame, 1.2);
            mesh.loft({{at(0.443 + headM, side * 0.014, 0.71), 0.015, 0.02, frame}, {at(0.455 + 0.85 * headM, side * 0.038, 0.66), 0.013, 0.02, frame},
                       {at(0.475 + 0.4 * headM, side * 0.045, 0.5), 0.011, 0.016, frame}, {at(kAxleM, side * 0.05, kWheelR), 0.008, 0.01, frame}},
                      acrossBike, 8);
        }
        // The saddle: broad at the back, a narrow nose.
        const double saddleAlongM = fitAlong(-0.2) + 0.2;
        const double saddleUpM = fitUp(0.88) - 0.88;
        auto saddle = [&](double alongM, double upM) { return at(alongM + saddleAlongM, 0, upM + saddleUpM); };
        mesh.loft({{saddle(-0.335, 0.895), 0.03, 0.006, tape}, {saddle(-0.325, 0.893), 0.066, 0.016, tape}, {saddle(-0.26, 0.885), 0.062, 0.02, tape},
                   {saddle(-0.18, 0.882), 0.03, 0.02, tape}, {saddle(-0.09, 0.882), 0.019, 0.015, tape}, {saddle(-0.075, 0.88), 0.006, 0.005, tape}},
                  acrossBike, 12);
    } else {
        for (const auto &[from, to] : std::initializer_list<std::pair<QVector3D, QVector3D>>{
                 {at(-kAxleM, 0, kWheelR), bottomBracket}, {bottomBracket, seatTop}, {seatTop, headTop},
                 {bottomBracket, headTop}, {headTop, at(kAxleM, 0, kWheelR)}, {at(-kAxleM, 0, kWheelR), seatTop},
                 {headTop, at(0.48 + reachM, 0, barM)}})
            mesh.tube(from, to, 0.02, 0.02, frame, sides);
        mesh.tube(at(fitAlong(-0.32), 0, fitUp(0.88)), at(fitAlong(-0.1), 0, fitUp(0.88)), 0.035, 0.025, tape, 4);   // the saddle
    }
    mesh.tube(at(0.48 + reachM, -0.2, barM), at(0.48 + reachM, 0.2, barM), 0.016, 0.016, tape, sides);
    // A gear lever, swept inwards by the hand on that side; with the bottle in that hand it stays put.
    auto shiftPush = [&](int side) {
        return side > 0 && look.drink.toCage * seatedShare > 0.0 ? 0.0 : look.shiftPush.at(side > 0 ? 1 : 0);
    };
    auto leverAt = [&](int side, double down) {
        return at(0.585 + 0.015 * down + reachM, side * (0.2 + (0.005 - 0.045 * shiftPush(side)) * down), barM + 0.025 - 0.085 * down);
    };
    for (const int side : {-1, 1}) {
        const QVector3D drop[] = {at(0.48 + reachM, side * 0.2, barM), at(0.54 + reachM, side * 0.2, barM + 0.02), at(0.57 + reachM, side * 0.2, barM - 0.05),
                                  at(0.54 + reachM, side * 0.2, barM - 0.12), at(0.47 + reachM, side * 0.2, barM - 0.11)};
        for (int piece = 0; piece + 1 < 5; ++piece)
            mesh.tube(drop[piece], drop[piece + 1], 0.016, 0.016, tape, near ? 7 : 4);
        if (near)   // the brake hood the hand rests on
        {
            const QVector3D acrossBike = (at(0, 1, 0) - at(0, 0, 0)).normalized();
            mesh.loft({{at(0.52 + reachM, side * 0.2, barM + 0.012), 0.016, 0.018, tape}, {at(0.565 + reachM, side * 0.2, barM + 0.025), 0.016, 0.02, tape},
                       {at(0.59 + reachM, side * 0.2, barM + 0.055), 0.013, 0.016, tape}, {at(0.592 + reachM, side * 0.2, barM + 0.07), 0.004, 0.005, tape}},
                      acrossBike, 8);
            mesh.tube(leverAt(side, 0.0), leverAt(side, 1.0), 0.006, 0.005, QColor(0x5a, 0x5e, 0x66), 5);
        }
    }
    if (near) {
        // The chainring on the right of the cranks, and a bottle in its cage on the down tube.
        mesh.tube(at(-0.05, 0.062, 0.3), at(-0.05, 0.078, 0.3), 0.098, 0.098, QColor(0x2a, 0x2c, 0x31), 24);
        mesh.tube(at(-0.05, 0.078, 0.3), at(-0.05, 0.082, 0.3), 0.06, 0.055, QColor(0x5a, 0x5e, 0x66), 16);
        if (!look.drink.holding && !look.robot)
            buildBottle(mesh, bottleFoot, bottleTop - bottleFoot);
    }

    struct Stance {
        double hipAlong, hipUp, shoulderAlong, shoulderUp, headAlong, headUp;
    };
    const Stance stance{blend(-0.2, 0.02, 0.0), blend(0.88, 1.0, 1.06), blend(0.23, 0.35, 0.45),
                        blend(1.11, 1.27, 1.13), blend(0.14, 0.15, 0.2), blend(0.15, 0.13, 0.1)};
    // Hands in the drops the back comes down; tucked for a descent it is nearly flat.
    const double tuck = look.tuckShare * seatedShare;
    // From your own eyes the hands stay on the hoods as you coast: down in the drops they seem to hold the bars from below.
    const double drops = std::max(look.handsOnly ? 0.0 : tuck, look.dropsShare * seatedShare);
    // Standing, the body drops onto each pedal as it goes down: twice a turn.
    const double bob = blend(0.0, 0.022, 0.035) * std::cos(2.0 * (look.pedalPhase + RacePose::kBodyLagRad));
    const double roll = blend(0.1 + 0.15 * look.effort, 0.35, 0.6) * drive * (1.0 - footDown);
    // Seated, the body works with the legs, more the harder the effort, and breathes.
    RacePose::PedalSway sway = RacePose::pedalSway(drive, look.effort);
    for (double *moved : {&sway.hipDropM, &sway.shouldersAcrossM, &sway.headAcrossM, &sway.upperDownM})
        *moved *= seatedShare * (1.0 - footDown);
    // Standing, the weight goes over the pushing leg, shoulders and head together.
    sway.shouldersAcrossM += 0.012 * standingShare * drive;
    sway.headAcrossM += 0.014 * standingShare * drive;
    const double breathIn = std::sin(look.breath) * (0.5 + 0.5 * look.effort);
    // Off the front of the saddle to reach the road.
    const double hipAlong = stance.hipAlong + 0.1 * footDown - 0.04 * tuck;
    const double hipUp = stance.hipUp - bob - 0.04 * footDown + look.jolt.hipsM;
    const double shoulderAlong = stance.shoulderAlong + 0.03 * drops + 0.03 * tuck;
    const double shoulderUp = stance.shoulderUp - 0.06 * drops - 0.07 * tuck - bob * 0.4 - sway.upperDownM + 0.003 * breathIn + look.jolt.shouldersM;

    constexpr double kBackArchM = 0.018;   // the race number lies on it
    // Legs round the cranks, half a turn apart: thigh, calf, shoe, crank.
    constexpr double kCrankM = 0.17;
    const QColor skin = riderSkin(look);
    for (const int side : {-1, 1}) {
        if (look.handsOnly)
            break;
        const double angle = look.pedalPhase + (side > 0 ? M_PI : 0.0);
        const double footAlong = -0.05 + kCrankM * std::cos(angle);
        const double footUp = 0.3 + kCrankM * std::sin(angle);
        const double kneeAlong = (hipAlong + kBracketAlongM + (footAlong - kBracketAlongM) / build.size) / 2.0 + blend(0.2, 0.14, 0.14);
        const double kneeUp = (hipUp + kBracketUpM + (footUp - kBracketUpM) / build.size) / 2.0 + 0.1;
        const QVector3D hip = body(hipAlong, side * 0.1, hipUp - side * sway.hipDropM);
        QVector3D knee = body(kneeAlong, side * 0.12, kneeUp);
        QVector3D foot = at(footAlong, side * 0.12, footUp);
        const QVector3D across = QVector3D::crossProduct(forward, bodyUp).normalized();
        if (side < 0 && footDown > 0.0) {
            const auto share = static_cast<float>(footDown);
            const QVector3D planted = point(0.1, -0.36, 0.0, level);
            const QVector3D plantedKnee = (hip + planted) / 2.0f + forward * 0.07f - across * 0.03f;
            foot += (planted - foot) * share;
            knee += (plantedKnee - knee) * share;
        }
        if (near) {
            // One leg from hip to ankle: shorts to above the knee, the thigh
            // full in front, the calf full behind, a sock and a shoe.
            const double m = build.limbs;
            const double full = build.depth;   // where the leg meets the hips
            const QVector3D thigh = knee - hip;
            const QVector3D shin = foot - knee;
            const QVector3D thighFront = QVector3D::crossProduct(thigh, across).normalized() * (QVector3D::dotProduct(QVector3D::crossProduct(thigh, across), forward) < 0.0f ? -1.0f : 1.0f);
            const QVector3D shinFront = QVector3D::crossProduct(shin, across).normalized() * (QVector3D::dotProduct(QVector3D::crossProduct(shin, across), forward) < 0.0f ? -1.0f : 1.0f);
            const QVector3D kneeFront = (thighFront + shinFront).normalized();
            mesh.loft({{hip - thigh * 0.06f, 0.07 * full, 0.07 * full, kit.shorts},
                       {hip + thigh * 0.12f, 0.083 * full, 0.088 * full, kit.shorts},
                       {hip + thigh * 0.42f + thighFront * 0.012f, 0.076 * m, 0.082 * m, kit.shorts},
                       {hip + thigh * 0.74f + thighFront * 0.008f, 0.062 * m, 0.064 * m, kit.shorts.darker(130)},
                       {hip + thigh * 0.77f + thighFront * 0.008f, 0.061 * m, 0.063 * m, skin},
                       {hip + thigh * 0.93f + thighFront * 0.004f, 0.053 * m, 0.055 * m, skin},
                       {knee + kneeFront * 0.006f, 0.05 * m, 0.054 * m, skin},
                       {knee + shin * 0.09f - shinFront * 0.002f, 0.049 * m, 0.05 * m, skin},
                       {knee + shin * 0.3f - shinFront * 0.014f, 0.053 * m, 0.06 * m, skin},
                       {knee + shin * 0.52f - shinFront * 0.008f, 0.044 * m, 0.048 * m, skin},
                       {knee + shin * 0.7f, 0.035 * m, 0.037 * m, kit.socks},
                       {knee + shin * 0.86f, 0.03, 0.034, kit.socks},
                       {foot - shin.normalized() * 0.02f, 0.031, 0.036, kit.socks}},
                      across);
            const QColor shoe(0x24, 0x25, 0x2a);
            const QColor sole(0x5a, 0x5e, 0x66);
            const QVector3D toe = forward;
            const QVector3D upper = bikeUp;
            mesh.loft({{foot - toe * 0.088f + upper * 0.02f, 0.012, 0.012, shoe},
                       {foot - toe * 0.078f + upper * 0.018f, 0.028, 0.03, shoe},
                       {foot - toe * 0.035f + upper * 0.016f, 0.034, 0.038, shoe},
                       {foot + toe * 0.02f + upper * 0.006f, 0.037, 0.03, shoe},
                       {foot + toe * 0.09f - upper * 0.004f, 0.042, 0.021, shoe},
                       {foot + toe * 0.135f - upper * 0.004f, 0.032, 0.016, shoe},
                       {foot + toe * 0.155f - upper * 0.004f, 0.01, 0.007, shoe}},
                      across, 10);
            if (look.robot) {
                mesh.tube(knee - across * 0.066f, knee + across * 0.066f, 0.05, 0.05, RaceColours::kRobotDark, 12);
                for (const float face : {-1.0f, 1.0f})
                    mesh.tube(knee + across * (face * 0.066f), knee + across * (face * 0.072f), 0.022, 0.022, RaceColours::kRobotLight, 10);
            }
            mesh.tube(foot + toe * 0.05f - upper * 0.032f - across * 0.045f, foot + toe * 0.05f - upper * 0.032f + across * 0.045f, 0.01, 0.01, sole, 5);
        } else {
            mesh.tube(hip, knee, 0.08 * build.depth, 0.055 * build.depth, kit.shorts, sides);
            mesh.tube(knee, foot, 0.05 * build.depth, 0.035, kit.shorts.lighter(130), sides);
            mesh.tube(foot - forward * 0.05f, foot + forward * 0.08f, 0.035, 0.03, Qt::white, 4);
        }
        mesh.tube(at(-0.05, side * 0.08, 0.3), at(footAlong, side * 0.1, footUp), 0.012, 0.012, frame, 4);
    }

    // The back, shoulders, arms to the bars (in the drops for a sprint), the helmet.
    const QColor jersey = look.jersey;
    const QVector3D hipCentre = body(hipAlong + 0.02, 0, hipUp + 0.04);
    const QVector3D shoulderCentre = body(shoulderAlong, sway.shouldersAcrossM, shoulderUp);
    const QVector3D bodyAcross = QVector3D::crossProduct(forward, bodyUp).normalized();
    if (near && !look.handsOnly) {
        // One back from the shorts to the collar: wider than it is deep,
        // narrow at the waist, broad at the shoulders and a little arched.
        const QVector3D spine = shoulderCentre - hipCentre;
        QVector3D out = QVector3D::crossProduct(bodyAcross, spine).normalized();
        if (QVector3D::dotProduct(out, bodyUp) < 0.0f)
            out = -out;
        const QVector3D upTheSpine = spine.normalized();
        auto along = [&](double share) { return hipCentre + spine * static_cast<float>(share) + out * static_cast<float>(kBackArchM * std::sin(M_PI * std::clamp(share, 0.0, 1.0))); };
        const double chest = build.chestM;
        auto widthAt = [&](double share) { return build.waistM + (chest - build.waistM) * std::clamp((share - 0.3) / 0.6, 0.0, 1.0); };
        const QColor collar = kit.cuffs.value_or(jersey.darker(140));
        mesh.loft({{body(hipAlong - 0.05, 0, hipUp - 0.07), 0.05, 0.03, kit.shorts},
                   {body(hipAlong - 0.035, 0, hipUp - 0.035), build.hipM - 0.025, 0.09 * build.depth, kit.shorts},
                   {along(0.0), build.hipM, 0.118 * build.depth, kit.shorts},
                   {along(0.03), build.hipM - 0.002, 0.119 * build.depth, jersey}},
                  bodyAcross, kJerseySeams);
        // The jersey in even rows, so a pattern's slanted edges run straight.
        constexpr double kHemShare = 0.03;
        constexpr double kShoulderShare = 1.02;
        QVarLengthArray<RiderMesh::LoftRing, kJerseyRows + 4> rows;
        for (int row = 0; row <= kJerseyRows; ++row) {
            const double share = kHemShare + (kShoulderShare - kHemShare) * row / kJerseyRows;
            const double fromHem = std::clamp((share - kHemShare) / 0.27, 0.0, 1.0);
            const double toTop = std::clamp((share - 0.9) / 0.12, 0.0, 1.0);
            const double waisted = build.hipM - 0.002 + (build.waistM - build.hipM + 0.002) * fromHem;
            const double width = share < 0.3 ? waisted : widthAt(share) - 0.006 * std::clamp((share - 0.69) / 0.21, 0.0, 1.0) - 0.029 * toTop;
            const double depth = 0.119 - 0.004 * fromHem + 0.01 * std::clamp((share - 0.3) / 0.39, 0.0, 1.0) - 0.017 * toTop;
            rows.append({along(share), width, depth * build.depth, jersey});
        }
        rows.append({along(1.09), 0.105 * build.size, 0.085 * build.size, jersey});
        rows.append({along(1.14), 0.07, 0.066, collar});
        rows.append({along(1.18) + upTheSpine * 0.004f, 0.062, 0.058, collar});
        mesh.loft(rows.constData(), static_cast<int>(rows.size()), bodyAcross, kJerseySeams, [&](int row, int step) {
            if (row > kJerseyRows + 1)
                return Cloth{rows[row].colour, rows[row].colour};
            // Steps go round from the right hand by the belly; the middle of the back is three quarters on.
            constexpr int kBackStep = kJerseySeams * 3 / 4;
            const int seam = (step - kBackStep + kJerseySeams + kJerseySeams / 2) % kJerseySeams - kJerseySeams / 2;
            return clothAt(kit, jersey, std::min(row, kJerseyRows), seam);
        });
    } else if (!near) {
        // Too small for the pattern: its two colours, laid out as roughly as they are seen.
        const double toRadius = build.chestM - 0.02;
        if (kit.pattern == Pattern::Halves) {
            for (const float half : {-1.0f, 1.0f}) {
                const QVector3D aside = bodyAcross * (half * 0.045f);
                mesh.tube(hipCentre + aside, shoulderCentre + aside, build.waistM - 0.045, toRadius - 0.045, half > 0.0f ? kit.second : jersey, 5);
            }
        } else if (kit.pattern == Pattern::Yoke || kit.pattern == Pattern::Fade || kit.pattern == Pattern::Zigzag) {
            const QVector3D split = hipCentre + (shoulderCentre - hipCentre) * 0.62f;
            const double splitRadius = build.waistM + (toRadius - build.waistM) * 0.62;
            mesh.tube(hipCentre, split, build.waistM, splitRadius, jersey, 5);
            mesh.tube(split, shoulderCentre, splitRadius, toRadius, kit.pattern == Pattern::Zigzag ? fade(jersey, kit.second, 0.5) : kit.second, 5);
        } else {
            mesh.tube(hipCentre, shoulderCentre, build.waistM, toRadius, kit.pattern == Pattern::Plain || kit.pattern == Pattern::Chevron ? jersey : fade(jersey, kit.second, 0.35), 5);
        }
    }
    auto shoulderOn = [&](int side) {
        const double pull = side * roll;
        return body(shoulderAlong - 0.03 * pull, sway.shouldersAcrossM + side * build.shoulderM, shoulderUp - 0.01 + 0.03 * pull);
    };
    if (!near)
        mesh.tube(shoulderOn(-1), shoulderOn(1), build.shoulderBallM - 0.008, build.shoulderBallM - 0.008, jersey, sides);
    if (!near)
        for (const int side : {-1, 1})   // round shoulders, not the ends of a bar
            mesh.ball(shoulderOn(side), build.shoulderBallM - 0.006, kit.sleeves.value_or(jersey), bodyUp, 0.92, false);
    // Working hard the head hangs a little lower. It moves with the shoulders,
    // but the neck keeps the cobbles' rattle out of it.
    const QVector3D head = body(shoulderAlong + stance.headAlong + 0.02 * tuck, sway.headAcrossM,
                                shoulderUp - look.jolt.shouldersM + look.jolt.headM + stance.headUp
                                    - 0.02 * look.effort * seatedShare - 0.05 * tuck);
    const QVector3D ahead = forward * static_cast<float>(std::cos(look.headTurn)) + bodyAcross * static_cast<float>(std::sin(look.headTurn));
    // Tipped back to drink.
    const double tipRad = 0.3 * look.drink.tipBack * seatedShare;
    // Square to where the head faces, also on a steep road: at an angle the hair would sink into the head.
    const QVector3D facing = (ahead * static_cast<float>(std::cos(tipRad)) + bodyUp * static_cast<float>(std::sin(tipRad))).normalized();
    const QVector3D tippedUp = bodyUp * static_cast<float>(std::cos(tipRad)) - ahead * static_cast<float>(std::sin(tipRad));
    const QVector3D headUp = (tippedUp - facing * QVector3D::dotProduct(tippedUp, facing)).normalized();
    const auto drinkShare = static_cast<float>(look.drink.toCage * seatedShare * (1.0 - footDown));
    // The hand round the bottle, its nozzle at the lips.
    constexpr float kHandToNozzleM = 0.115f;
    const QVector3D intoMouth = (-facing * 0.9f - headUp * (0.45f * static_cast<float>(look.drink.tipBack)) - bodyAcross * 0.3f).normalized();
    const QVector3D atMouth = head + facing * 0.105f - headUp * 0.05f - intoMouth * kHandToNozzleM;
    for (const int side : {-1, 1}) {
        QVector3D shoulder = shoulderOn(side);
        // On the hoods, in the drops for a sprint.
        QVector3D hand = at(reachM + blend(0.55 - 0.02 * drops, 0.555, 0.53), side * 0.2, blend(barM + 0.02 - 0.12 * drops, barM + 0.03, barM - 0.1));
        const QColor sleeve = kit.sleeves.value_or(jersey).darker(115);
        const double pull = side * roll;
        // Standing, the arm on the pushing leg's side hauls the bar up, elbow flaring out.
        QVector3D seatedElbow = (shoulder + hand) / 2.0f - bodyUp * 0.06f + (shoulder - shoulderCentre).normalized() * 0.03f;
        const QVector3D outward = bodyAcross * static_cast<float>(side);
        const double upperArmM = 0.29 * build.size;
        const double forearmM = 0.27 * build.size;
        if (drops > 0.0) {
            const QVector3D bent = limbJoint(shoulder, hand, upperArmM, forearmM, outward * 0.45f - forward * 0.6f - bodyUp * 0.6f);
            seatedElbow += (bent - seatedElbow) * static_cast<float>(drops);
        }
        // The left arm up, upright whatever the bike does: the right one drinks and shifts up.
        const auto raisedShare = side < 0 ? static_cast<float>(look.armUp.raised) : 0.0f;
        if (raisedShare > 0.0f) {
            const QVector3D upright(0, 1, 0);
            const auto size = static_cast<float>(build.size);
            const auto pump = static_cast<float>(look.armUp.pump);
            const auto swing = static_cast<float>(look.armUp.swing);
            const bool waves = look.armUp.gesture == RacePose::Gesture::Wave;
            QVector3D up = shoulder + (waves ? upright * (0.44f - 0.05f * std::abs(swing)) + outward * (0.17f + 0.15f * swing)
                                             : upright * (0.30f + 0.15f * pump) + outward * 0.17f + forward * 0.06f) * size;
            if (look.handsOnly)   // in front of your eyes, off to the left
                up = at(0.66, 0.0, 1.21) + outward * (0.40f + (waves ? 0.06f * swing : 0.0f)) + upright * (waves ? 0.02f : 0.07f * pump);
            hand += (up - hand) * raisedShare;
        }
        QVector3D bottleAlong;   // with a bottle in this hand
        if (side > 0 && drinkShare > 0.0f) {
            const QVector3D cage = at(0.16 + 0.42 * headM, 0.045, 0.62);
            hand += (cage - hand) * drinkShare;
            // Under your own eyes: up to the mouth, just out of the picture below, the bottle rising in front of you.
            const QVector3D shown = look.handsOnly ? at(0.08, 0.035, 1.272) : atMouth;
            hand += (shown - hand) * static_cast<float>(look.drink.toMouth);
            const QVector3D bent = limbJoint(shoulder, hand, upperArmM, forearmM, outward - bodyUp * 0.5f);
            seatedElbow += (bent - seatedElbow) * drinkShare;
            if (near && look.drink.holding) {
                // Nozzle first out of the cage and into the mouth.
                const auto raised = static_cast<float>(look.drink.toMouth);
                const QVector3D inCage = (bottleTop - bottleFoot).normalized();
                const auto tipped = static_cast<float>(look.drink.tipBack);
                const QVector3D toMouth = look.handsOnly ? -forward * (0.35f + 0.6f * tipped) + bikeUp * (0.75f - 0.87f * tipped) - bodyAcross * (0.1f + 0.3f * tipped) : intoMouth;
                const QVector3D along = (inCage * (1.0f - raised) + (toMouth + bodyUp * (1.2f * raised * (1.0f - raised))) * raised).normalized();
                bottleAlong = along;
                const float bottleInkM = mesh.inkWidth();
                mesh.setInkWidth(look.handsOnly ? bottleInkM * 0.45f : bottleInkM);   // this near, a full line cuts across the nozzle
                buildBottle(mesh, hand - along * (0.24f - kHandToNozzleM), along * 0.24f);
                if (look.drink.splashSec >= 0.0) {   // the last squeeze: a few drops as the bottle leaves the mouth
                    mesh.setInkWidth(0.0f);
                    const QVector3D lips = (look.handsOnly ? shown : atMouth) + toMouth.normalized() * kHandToNozzleM;
                    constexpr int kDrops = 32;
                    for (int drop = 0; drop < kDrops; ++drop) {
                        const auto flown = static_cast<float>(look.drink.splashSec - 0.12 * scatter(drop, 81));
                        const auto lasts = static_cast<float>(0.3 + 0.3 * scatter(drop, 82));
                        if (flown <= 0.0f || flown >= lasts)
                            continue;
                        const QVector3D leaves = forward * static_cast<float>(0.5 + 0.9 * scatter(drop, 83))
                            + bikeUp * static_cast<float>(0.5 + 1.1 * scatter(drop, 84)) + bodyAcross * static_cast<float>(1.5 * (scatter(drop, 85) - 0.5));
                        const QVector3D at = lips + leaves * flown - bikeUp * (4.9f * flown * flown) - forward * (0.8f * flown * flown);
                        mesh.ball(at, (0.0016 + 0.003 * scatter(drop, 86)) * static_cast<double>(1.0f - 0.5f * flown / lasts),
                                  drop % 3 == 0 ? QColor(0xf2, 0xfa, 0xff) : QColor(0xb4, 0xdc, 0xf2), bikeUp, 1.35, true, true);
                    }
                }
                mesh.setInkWidth(bottleInkM);
            }
        }
        const QVector3D climbElbow = body(0.45 - 0.03 * pull, side * (0.25 + 0.03 * pull), 1.07 + 0.02 * pull);
        const QVector3D sprintElbow = body(0.37 - 0.05 * pull, side * (0.3 + 0.08 * pull), 0.91 + 0.04 * pull);
        QVector3D elbow = seatedElbow * static_cast<float>(seatedShare) + climbElbow * static_cast<float>(climbShare)
            + sprintElbow * static_cast<float>(sprintShare);
        if (raisedShare > 0.0f)
            elbow += (limbJoint(shoulder, hand, upperArmM, forearmM, outward - forward * 0.25f - bodyUp * 0.35f) - elbow) * raisedShare;
        // A shift seen from behind, where the body hides the hands: the elbow gives a little with the push.
        const auto push = static_cast<float>(shiftPush(side));
        elbow += (outward * 0.025f + bodyUp * 0.006f) * push;
        if (look.handsOnly) {   // the arms come up from the corners of the picture, not end on out of the lens
            // However far the bike leans they hang straight down: tilted with it, a sleeve ending in no body came into view.
            const QVector3D upright(0, 1, 0);
            const QVector3D levelOut = QVector3D(outward.x(), 0, outward.z()).normalized();
            elbow = hand - forward * 0.2f - upright * 0.2f + levelOut * 0.1f;
            shoulder = elbow - forward * 0.12f - upright * 0.34f;
            // In the drops the forearms come in level from outside, or the bars would hide them.
            const auto inDrops = static_cast<float>(blend(drops, 0.0, 1.0));
            elbow += (hand - forward * 0.27f + upright * 0.03f + levelOut * 0.13f - elbow) * inDrops;
            shoulder += (elbow - forward * 0.3f + levelOut * 0.03f - upright * 0.06f - shoulder) * inDrops;
            const float raised = std::max(0.0f, outward.y()) * inDrops;   // the outside arm of a bend
            elbow -= upright * (0.3f * raised);
            shoulder -= upright * (0.75f * raised);
            if (side > 0 && drinkShare > 0.0f) {   // drinking, the elbow hangs under the hand, the forearm near upright
                const auto raised = static_cast<float>(look.drink.toMouth);
                elbow += (hand - bikeUp * 0.25f + outward * 0.09f - elbow) * raised;
                shoulder += (elbow - forward * 0.26f + bikeUp * 0.06f - shoulder) * raised;
            }
        }
        if (near) {
            // One arm from inside the shoulder to the wrist: a short sleeve,
            // the forearm full below the elbow, then a gloved hand round the bar.
            const double m = build.limbs;
            const QColor sleeveColour = kit.sleeves.value_or(jersey);
            const QColor cuff = kit.cuffs && *kit.cuffs != sleeveColour ? *kit.cuffs : sleeveColour.darker(130);
            const QVector3D upperArm = elbow - shoulder;
            const QVector3D forearm = hand - elbow;
            const QVector3D reach = forearm.normalized();
            QVector3D wrist = hand - reach * 0.045f;
            // Round the hood from above, or round the drop from outside: along it, out of the back of the hand, and the way the fingers go.
            const auto low = static_cast<float>(blend(drops, 0.0, 1.0));
            QVector3D along = ((forward * 0.89f + bikeUp * 0.45f) * (1.0f - low) + (forward * 0.39f + bikeUp * 0.92f) * low).normalized();
            QVector3D handBack = bikeUp * (1.0f - low) + (outward - forward * 0.35f) * low;
            handBack = (handBack - along * QVector3D::dotProduct(handBack, along)).normalized();
            QVector3D wraps = QVector3D::crossProduct(along, handBack).normalized();
            if (QVector3D::dotProduct(wraps, outward * (1.0f - low) + forward * low) < 0.0f)
                wraps = -wraps;
            QVector3D grip = hand + bikeUp * (0.01f * (1.0f - low)) + forward * (0.018f * low);
            if (look.handsOnly && !bottleAlong.isNull()) {
                along = bottleAlong;
                handBack = outward - forward * 0.25f + bikeUp * 0.2f;
                handBack = (handBack - along * QVector3D::dotProduct(handBack, along)).normalized();
                // Forwards round the upright bottle, over the top once it is level.
                wraps = QVector3D::crossProduct(along, handBack).normalized();
                grip = hand;
                wrist = grip + handBack * 0.03f - wraps * 0.066f;
            } else if (look.handsOnly) {
                grip += along * static_cast<float>(0.005 * std::sin(0.31 * look.gripSec + side));
                wrist = grip + handBack * 0.022f - along * 0.03f - reach * 0.032f;
            }
            const double ball = build.shoulderBallM;
            mesh.loft({{shoulder - outward * 0.075f + bodyUp * 0.012f, ball * 0.8, ball * 0.8, sleeveColour},
                       {shoulder - outward * 0.02f + bodyUp * 0.008f, ball * 0.9, ball * 0.92, sleeveColour},
                       {shoulder + upperArm * 0.12f + outward * 0.008f, ball * 0.8, ball * 0.84, sleeveColour},
                       {shoulder + upperArm * 0.34f, 0.055 * m, 0.058 * m, sleeveColour},
                       {shoulder + upperArm * 0.5f, 0.0515 * m, 0.0535 * m, cuff},
                       {shoulder + upperArm * 0.58f, 0.05 * m, 0.052 * m, cuff},
                       {shoulder + upperArm * 0.61f, 0.043 * m, 0.045 * m, skin},
                       {shoulder + upperArm * 0.9f, 0.037 * m, 0.038 * m, skin},
                       {elbow, 0.036 * m, 0.037 * m, skin},
                       {elbow + forearm * 0.12f, 0.038 * m, 0.039 * m, skin},
                       {elbow + forearm * 0.3f, 0.038 * m, 0.04 * m, skin},
                       {elbow + (wrist - elbow) * 0.75f, 0.029 * m, 0.028 * m, skin},
                       {wrist, 0.026 * m, 0.022 * m, skin}},
                      QVector3D::crossProduct(upperArm, forward).normalized());
            const QColor glove(0x26, 0x27, 0x2c);
            if (raisedShare > 0.35f) {
                const QVector3D upright(0, 1, 0);
                const bool open = look.armUp.gesture == RacePose::Gesture::Wave;
                // The hand carries the forearm on, a little straighter up; waving, it flicks over after it.
                const QVector3D fingersUp = (reach + upright * 0.7f + outward * (open ? 0.5f * static_cast<float>(look.armUp.swing) : 0.0f)).normalized();
                const QVector3D wide = (outward - fingersUp * QVector3D::dotProduct(outward, fingersUp)).normalized();
                const QVector3D palm = QVector3D::crossProduct(wide, fingersUp).normalized() * (QVector3D::dotProduct(QVector3D::crossProduct(wide, fingersUp), forward) < 0.0f ? -1.0f : 1.0f);
                const auto along = [&](double upM, double wideM = 0.0, double palmM = 0.0) {
                    return wrist + fingersUp * static_cast<float>(upM) + wide * static_cast<float>(wideM) + palm * static_cast<float>(palmM);
                };
                if (open) {
                    mesh.loft({{along(-0.02), 0.028, 0.024, glove}, {along(0.015), 0.034, 0.02, glove}, {along(0.055), 0.045, 0.019, glove}, {along(0.085), 0.043, 0.014, glove}}, wide, 12);
                    for (int finger = 0; finger < 4; ++finger) {
                        const double wideM = -0.033 + 0.022 * finger;
                        const double longM = finger == 1 || finger == 2 ? 0.088 : 0.074;
                        const QVector3D knuckle = along(0.082, wideM);
                        const QVector3D tip = along(0.082 + longM, 1.75 * wideM);
                        mesh.tube(knuckle, knuckle + (tip - knuckle) * 0.4f, 0.0125, 0.012, glove, 8);
                        mesh.tube(knuckle + (tip - knuckle) * 0.4f, tip, 0.0112, 0.0095, skin, 8);
                        mesh.ball(tip, 0.0097, skin, fingersUp, 1.0, false);
                    }
                    mesh.tube(along(0.03, -0.03), along(0.07, -0.07), 0.015, 0.0125, glove, 8);
                    mesh.tube(along(0.07, -0.07), along(0.105, -0.085), 0.0122, 0.01, skin, 8);
                } else {
                    mesh.loft({{along(-0.02), 0.028, 0.025, glove}, {along(0.015), 0.036, 0.03, glove}, {along(0.05), 0.046, 0.04, glove},
                               {along(0.085), 0.045, 0.039, glove}, {along(0.105), 0.033, 0.028, glove}}, wide, 12);
                    for (int finger = 0; finger < 4; ++finger) {   // folded down over the palm
                        const double wideM = -0.033 + 0.022 * finger;
                        mesh.tube(along(0.092, wideM, 0.03), along(0.05, wideM, 0.046), 0.013, 0.0115, skin, 8);
                    }
                    mesh.tube(along(0.035, -0.04, 0.02), along(0.06, 0.0, 0.056), 0.0135, 0.0115, skin, 8);
                }
                continue;
            }
            if (look.handsOnly && !bottleAlong.isNull()) {
                const float handInkM = mesh.inkWidth();
                mesh.setInkWidth(handInkM * 0.45f);
                // Closed round the bottle: the palm against its outside, the fingers over it and down
                // the far side, the thumb round the other way. Measured round the bottle from the palm.
                auto round = [&](double deg, double outM, double alongM) {
                    const double angle = qDegreesToRadians(deg);
                    return grip + handBack * static_cast<float>(outM * std::cos(angle)) + wraps * static_cast<float>(outM * std::sin(angle))
                        + along * static_cast<float>(alongM);
                };
                mesh.loft({{wrist - reach * 0.035f, 0.032, 0.031, glove}, {wrist, 0.032, 0.029, glove}, {round(-38.0, 0.058, 0.0), 0.038, 0.021, glove},
                           {round(-5.0, 0.052, 0.0), 0.042, 0.016, glove}, {round(28.0, 0.05, 0.0), 0.041, 0.0135, glove}, {round(48.0, 0.047, 0.0), 0.037, 0.009, glove}},
                          along, 14);
                for (int finger = 0; finger < 4; ++finger) {
                    const double place = 0.031 - 0.0205 * finger;
                    const double thick = finger == 3 ? 0.0095 : 0.0108;
                    const double tipDeg = finger == 3 ? 168.0 : 186.0;
                    mesh.loft({{round(30.0, 0.049, place), thick, thick, glove}, {round(58.0, 0.0485, place), thick * 1.08, thick * 1.08, glove},
                               {round(92.0, 0.0475, place), thick * 1.05, thick * 1.05, glove}}, along, 8);
                    mesh.loft({{round(86.0, 0.0475, place), thick * 0.93, thick * 0.93, skin}, {round(115.0, 0.047, place), thick * 0.95, thick * 0.95, skin},
                               {round(145.0, 0.046, place), thick * 0.9, thick * 0.9, skin}, {round(tipDeg - 8.0, 0.045, place), thick * 0.8, thick * 0.8, skin},
                               {round(tipDeg, 0.044, place), thick * 0.35, thick * 0.35, skin}}, along, 8);
                }
                mesh.loft({{round(-20.0, 0.052, 0.022), 0.015, 0.014, glove}, {round(-48.0, 0.05, 0.04), 0.0145, 0.0135, glove}, {round(-72.0, 0.048, 0.046), 0.0135, 0.013, glove}},
                          along, 8);
                mesh.loft({{round(-68.0, 0.048, 0.046), 0.0122, 0.0118, skin}, {round(-95.0, 0.047, 0.047), 0.0118, 0.011, skin},
                           {round(-118.0, 0.046, 0.046), 0.0095, 0.009, skin}, {round(-124.0, 0.045, 0.046), 0.004, 0.004, skin}}, along, 8);
                mesh.setInkWidth(handInkM);
                continue;
            }
            if (look.handsOnly) {
                // Seen from the saddle: the palm over the hood, four fingers round its outside, the thumb round its inside.
                // Every so often a hand opens a little, finger after finger, and takes hold again.
                // In about half of these spells, at any moment of it, each hand on its own.
                constexpr double kSpellSec = 16.0;
                constexpr double kNewGripSec = 1.6;
                const double spells = look.gripSec / kSpellSec + (side > 0 ? 0.0 : 0.5);
                const auto spell = static_cast<qint64>(std::floor(spells)) * 2 + (side > 0 ? 1 : 0);
                const double startsSec = scatter(spell, 71) * (kSpellSec - kNewGripSec);
                const double sinceSec = scatter(spell, 72) < 0.5 ? (spells - std::floor(spells)) * kSpellSec - startsSec : -1.0;
                const double opens = scatter(spell, 73) < 0.33 ? 1.0 : 0.45;   // one time in three a stretch
                auto smoothStep = [](double share) {
                    const double at = std::clamp(share, 0.0, 1.0);
                    return at * at * (3.0 - 2.0 * at);
                };
                auto lifted = [&](int finger) {
                    const double at = sinceSec - 0.09 * finger;
                    return static_cast<float>(opens * (smoothStep(at / 0.3) - smoothStep((at - 0.55) / 0.4)));
                };
                mesh.loft({{wrist - reach * 0.014f, 0.027, 0.022, glove}, {wrist + reach * 0.012f, 0.031, 0.021, glove},
                           {grip + handBack * 0.026f - along * 0.02f + wraps * 0.002f, 0.031, 0.018, glove}, {grip + handBack * 0.026f + along * 0.01f + wraps * 0.003f, 0.031, 0.016, glove},
                           {grip + handBack * 0.021f + along * 0.036f + wraps * 0.007f, 0.025, 0.011, glove}},
                          wraps, 12);
                for (int finger = 0; finger < 4; ++finger) {
                    const auto shareBack = static_cast<float>(finger);
                    const float lift = lifted(finger);
                    const float thick = finger == 3 ? 0.0085f : 0.0098f;
                    const QVector3D middle = grip + along * (0.031f - 0.0185f * shareBack);
                    const QVector3D knuckle = middle + handBack * 0.021f + wraps * 0.028f;
                    QVector3D bend = middle + along * 0.012f + wraps * (0.045f + 0.007f * lift) + handBack * (0.007f + 0.014f * lift);
                    QVector3D tip = middle + along * 0.016f + wraps * (0.02f + 0.028f * lift) + handBack * (-0.024f + 0.03f * lift);
                    if (finger < 2) {   // a shift: these two sweep the lever inwards
                        const QVector3D onLever = leverAt(side, 0.5 + 0.3 * finger) + forward * 0.014f;
                        const QVector3D bendOnHood = onLever + outward * 0.032f + bikeUp * 0.012f;
                        const QVector3D tipOnHood = onLever - outward * 0.012f;
                        const QVector3D bendInDrops = bend + forward * 0.022f - handBack * 0.004f;
                        const QVector3D tipInDrops = tip + forward * 0.04f - outward * 0.045f - handBack * 0.006f;
                        bend += (bendOnHood * (1.0f - low) + bendInDrops * low - bend) * push;
                        tip += (tipOnHood * (1.0f - low) + tipInDrops * low - tip) * push;
                    }
                    mesh.ball(knuckle, thick * 1.12, glove, handBack, 1.0, false);
                    const QVector3D cuffEnd = knuckle + (bend - knuckle) * 0.45f;
                    mesh.tube(knuckle, cuffEnd, thick * 1.1, thick * 1.08, glove, 8);
                    mesh.tube(cuffEnd, bend, thick * 0.96, thick * 0.94, skin, 8);
                    mesh.ball(bend, thick * 0.95, skin, handBack, 1.0, false);
                    mesh.tube(bend, tip, thick * 0.94, thick * 0.8, skin, 8);
                    mesh.ball(tip, thick * 0.82, skin, handBack, 1.0, false);
                }
                const float thumbLift = lifted(2);
                const QVector3D root = grip - along * 0.018f - wraps * 0.026f + handBack * 0.018f;
                const QVector3D joint = grip + along * 0.012f - wraps * (0.034f + 0.006f * thumbLift) + handBack * (0.006f + 0.008f * thumbLift);
                const QVector3D end = grip + along * 0.036f - wraps * (0.026f + 0.01f * thumbLift) - handBack * (0.006f - 0.012f * thumbLift);
                mesh.tube(root, joint, 0.0145, 0.0115, glove, 8);
                mesh.ball(joint, 0.0113, skin, handBack, 1.0, false);
                mesh.tube(joint, end, 0.0112, 0.009, skin, 8);
                mesh.ball(end, 0.0092, skin, handBack, 1.0, false);
                continue;
            }
            // A shift: the hand rolls in and two fingers reach out over the hood and sweep the lever inwards.
            QVector3D gripAcross = (outward - reach * QVector3D::dotProduct(outward, reach)).normalized();
            gripAcross = (gripAcross + QVector3D::crossProduct(reach, gripAcross) * (0.35f * push * static_cast<float>(side))).normalized();
            QVector3D palmDown = QVector3D::crossProduct(reach, gripAcross).normalized();
            if (QVector3D::dotProduct(palmDown, bikeUp) > 0.0f)
                palmDown = -palmDown;
            mesh.loft({{wrist - reach * 0.012f, 0.027, 0.024, glove}, {wrist + reach * 0.012f, 0.032, 0.024, glove},
                       {hand + reach * 0.012f, 0.038, 0.023, glove}, {hand + reach * 0.036f + palmDown * 0.012f, 0.035, 0.02, skin},
                       {hand + reach * 0.046f + palmDown * 0.036f, 0.031, 0.015, skin}, {hand + reach * 0.036f + palmDown * 0.055f, 0.024, 0.01, skin}},
                      gripAcross, 10);
            if (push > 0.0f)
                for (const float finger : {0.0f, 1.0f}) {
                    const QVector3D knuckle = hand + reach * 0.034f + gripAcross * (0.012f - 0.02f * finger) + palmDown * 0.004f;
                    const QVector3D tip = knuckle + forward * (0.03f + 0.03f * push) - outward * (0.05f * push) - bikeUp * (0.012f + 0.012f * finger);
                    mesh.tube(knuckle, (knuckle + tip) / 2.0f + bikeUp * 0.008f, 0.0095, 0.009, glove, 6);
                    mesh.tube((knuckle + tip) / 2.0f + bikeUp * 0.008f, tip, 0.009, 0.0075, skin, 6);
                }
            // The thumb, round the inside of the bar.
            mesh.tube(hand - gripAcross * 0.028f, hand - gripAcross * 0.04f + reach * 0.03f + palmDown * 0.022f, 0.012, 0.009, skin, 6);
        } else {
            mesh.tube(shoulder, elbow, 0.05 * build.depth, 0.04 * build.depth, sleeve, sides);
            mesh.tube(elbow, hand, 0.035, 0.03, sleeve, sides);
        }
    }
    RiderMarks marks;
    marks.levers = {at(0.58 + reachM, -0.2, barM + 0.04), at(0.58 + reachM, 0.2, barM + 0.04)};
    if (look.handsOnly)
        return marks;
    if (near) {
        const QVector3D neckLow = shoulderCentre + (shoulderCentre - hipCentre) * 0.1f;
        mesh.loft({{neckLow, 0.062, 0.062, skin}, {(neckLow + head) / 2.0f, 0.054, 0.056, skin}, {head, 0.056, 0.058, skin}}, bodyAcross, 10);
        if (look.robot) {
            buildRobotHead(mesh, head, facing, headUp);
        } else {
            buildSkull(mesh, head, facing, headUp, skin);
            buildHair(mesh, head, facing, headUp, riderHair(look), look.shape.helmet);
        }
    } else {
        mesh.tube(shoulderCentre, head, 0.05, 0.05, skin, 4);   // the neck
        mesh.ball(head, 0.11, skin, bodyUp, 1.0, false);
    }
    const QColor helmet = kit.helmet;
    if (near && !look.robot) {
        if (look.shape.helmet)
            buildHelmet(mesh, head, facing, headUp, helmet, look.jersey);
        if (QVector3D::dotProduct(facing, (eye - head).normalized()) > -0.35f) {   // seen from behind there is no face
            buildFace(mesh, head, facing, headUp, skin, riderHair(look).darker(130), look.effort);
            buildGlasses(mesh, head, facing, headUp, look.shape.glasses);
        }
    } else if (!near) {
        mesh.ball(head + bodyUp * 0.03f - forward * 0.02f, look.shape.helmet ? 0.135 : 0.118, look.shape.helmet ? helmet : riderHair(look), bodyUp, 0.8, false);
    }
    if (look.shape.ponytail() && !far) {
        // Swaying once a turn of the pedals, more out of the saddle.
        const double swing = (0.006 + 0.016 * standingShare) * std::cos(look.pedalPhase);
        buildPonytail(mesh, head, -facing, headUp, (hipCentre - shoulderCentre).normalized(), bodyAcross, swing, riderHair(look), near);
    }

    const QVector3D backAlong = (shoulderCentre - hipCentre).normalized();
    marks.across = QVector3D::crossProduct(forward, bodyUp).normalized();
    QVector3D backOut = QVector3D::crossProduct(marks.across, backAlong).normalized();
    if (QVector3D::dotProduct(backOut, bodyUp) < 0.0f)
        backOut = -backOut;
    marks.backOut = backOut;
    marks.backUp = backAlong;
    marks.backCentre = (hipCentre + shoulderCentre) / 2.0f + backOut * (near ? 0.119f * static_cast<float>(build.depth) - 0.011f + static_cast<float>(kBackArchM) : 0.12f * static_cast<float>(build.depth));
    marks.headTop = head + bodyUp * (look.robot ? 0.26f : 0.17f);
    return marks;
}

// Where a sculler is in the stroke at \a phase (0..1, the catch at 0): the
// seat along its slide, the back's lean, the oars' sweep and how high the
// blades ride, each eased as a rower moves: legs, then back, then arms on
// the drive; hands, back, then the slide on the way forward.
struct StrokePose {
    double seatShare = 0.0;    // 0 at the catch (the stern end of the slide), 1 at the finish
    double leanRad = 0.0;      // the back from upright, positive towards the stern
    double sweepRad = 0.0;     // the oars from square to the boat, positive with the handles to the stern
    double bladeLiftM = 0.0;   // the blades over the water (0 buried in it)
    double featherShare = 0.0; // 0 square (on the drive), 1 flat (on the way forward)
};

constexpr double kCatchSweepRad = 0.96;    // about 55 degrees
constexpr double kFinishSweepRad = -0.72;  // about 41 degrees the other way

StrokePose strokePose(double phase, double strokeRateSpm)
{
    constexpr double kCatchLeanRad = 0.45;
    constexpr double kFinishLeanRad = -0.33;
    constexpr double kRecoveryLiftM = 0.16;
    auto ease = [](double from, double to, double share) {
        const double t = std::clamp((share - from) / (to - from), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };
    // The drive takes about the same time at any rate: a higher rate is a quicker recovery.
    const double periodSec = 60.0 / std::max(strokeRateSpm, 10.0);
    const double driveShare = std::clamp(0.85 / periodSec, 0.3, 0.5);
    StrokePose pose;
    const double cycle = phase - std::floor(phase);
    if (cycle < driveShare) {
        const double drive = cycle / driveShare;
        pose.seatShare = ease(0.0, 0.6, drive);
        const double swing = ease(0.3, 0.85, drive);
        pose.leanRad = kCatchLeanRad + (kFinishLeanRad - kCatchLeanRad) * swing;
        pose.sweepRad = kCatchSweepRad + (kFinishSweepRad - kCatchSweepRad) * ease(0.0, 1.0, drive);
        // In at the catch, out at the finish.
        pose.bladeLiftM = kRecoveryLiftM * (1.0 - ease(0.0, 0.08, drive) + ease(0.94, 1.0, drive));
        pose.featherShare = 1.0 - ease(-0.06, 0.02, drive) + ease(0.97, 1.06, drive);
    } else {
        const double recovery = (cycle - driveShare) / (1.0 - driveShare);
        pose.seatShare = 1.0 - ease(0.3, 1.0, recovery);
        const double swing = ease(0.05, 0.35, recovery);
        pose.leanRad = kFinishLeanRad + (kCatchLeanRad - kFinishLeanRad) * swing;
        pose.sweepRad = kFinishSweepRad + (kCatchSweepRad - kFinishSweepRad) * ease(0.0, 1.0, recovery);
        pose.bladeLiftM = kRecoveryLiftM * (1.0 - ease(0.9, 1.0, recovery));
        pose.featherShare = 1.0 - ease(0.82, 0.96, recovery);
    }
    return pose;
}

// What a boat looks like besides its rower's kit: the hull's paint and the blades'.
struct BoatLook {
    QColor hull;
    QColor blades;
};

BoatLook boatLook(const RiderLook &look)
{
    static const std::array<QColor, 5> kHulls{QColor(0xf4, 0xf2, 0xea), QColor(0xf0, 0xd0, 0x3a), QColor(0x2c, 0x2e, 0x34),
                                              QColor(0xf4, 0xf2, 0xea), QColor(0x9c, 0xc8, 0xe8)};
    BoatLook boat;
    boat.hull = look.you ? QColor(0xf4, 0xf2, 0xea)
                         : kHulls.at(static_cast<std::size_t>(scatter(look.rider, 61) * static_cast<double>(kHulls.size())) % kHulls.size());
    boat.blades = look.jersey;
    return boat;
}

// A single scull and its rower, for the graphics card: the hull at the
// water's surface (\a water), the riggers and oars, the rower on the
// sliding seat facing the stern, posed by strokePose() at look.pedalPhase
// (radians round the stroke). The puddles the last strokes left, and the
// wake, are flat on the water.
RiderMarks buildBoat(QVector<RaceView::GpuVertex> &out, const QVector3D &water, const QVector3D &forward, const QVector3D &right,
                     const RiderLook &look, double strokeRateSpm, double speedMps, double opacity, bool near,
                     QVector<RaceView::GpuVertex> *shadows, const QVector3D &eye = {}, float inkM = 0.0f)
{
    RiderMesh mesh(out, opacity, look.ghost ? std::optional<QColor>(look.jersey) : std::nullopt);
    if (!look.ghost && opacity >= 1.0)
        mesh.ink(eye, inkM);
    const QVector3D up(0, 1, 0);
    // Boat axes: along the boat to the bow, across to the right, up.
    auto at = [&](double alongM, double acrossM, double upM) {
        return water + forward * static_cast<float>(alongM) + right * static_cast<float>(acrossM) + up * static_cast<float>(upM);
    };
    const int sides = near ? 8 : 4;
    const BoatLook boat = boatLook(look);
    const RiderKit kit = riderKit(look);
    const QColor skin = riderSkin(look);

    // The hull: 8.2 m long, 0.3 m across at most, a needle at both ends;
    // the deck a little over the water, the cockpit open in the middle.
    constexpr double kHalfLengthM = 4.1;
    constexpr double kHalfBeamM = 0.15;
    constexpr double kDeckM = 0.1;
    constexpr double kKeelM = -0.06;   // the water hides the rest
    constexpr double kHullMiddleM = 0.35;   // the widest point, a little towards the bow of the rower
    const int kSections = near ? 14 : 8;
    auto halfBeam = [&](double alongM) {
        const double share = (alongM - kHullMiddleM) / (alongM > kHullMiddleM ? kHalfLengthM - kHullMiddleM : kHalfLengthM + kHullMiddleM);
        return kHalfBeamM * std::pow(std::max(0.0, 1.0 - share * share), 0.6);
    };
    const QColor deck = boat.hull.lighter(104);
    const QColor side = boat.hull.darker(112);
    const QColor cockpit = boat.hull.darker(160);
    const QVector3D hullInside = at(kHullMiddleM, 0.0, 0.0);
    for (int section = 0; section < kSections; ++section) {
        const double fromM = -kHalfLengthM + 2.0 * kHalfLengthM * section / kSections;
        const double toM = -kHalfLengthM + 2.0 * kHalfLengthM * (section + 1) / kSections;
        const double fromHalf = halfBeam(fromM), toHalf = halfBeam(toM);
        // The deck rises a touch to a ridge on the centre line.
        for (const double sideSign : {-1.0, 1.0}) {
            const QVector3D ridgeFrom = at(fromM, 0.0, kDeckM + 0.025), ridgeTo = at(toM, 0.0, kDeckM + 0.025);
            const QVector3D edgeFrom = at(fromM, sideSign * fromHalf, kDeckM), edgeTo = at(toM, sideSign * toHalf, kDeckM);
            const bool open = fromM > -0.75 && toM < 1.25;   // the cockpit, where the slide runs
            const QColor top = open ? cockpit : deck;
            mesh.triangle(ridgeFrom, edgeFrom, edgeTo, hullInside - up * 0.5f, top);
            mesh.triangle(ridgeFrom, edgeTo, ridgeTo, hullInside - up * 0.5f, top);
            const QVector3D keelFrom = at(fromM, sideSign * fromHalf * 0.7, kKeelM), keelTo = at(toM, sideSign * toHalf * 0.7, kKeelM);
            mesh.triangle(edgeFrom, keelFrom, keelTo, hullInside, side);
            mesh.triangle(edgeFrom, keelTo, edgeTo, hullInside, side);
        }
    }
    // The bow ball, white rubber on the tip.
    mesh.ball(at(kHalfLengthM - 0.02, 0.0, kDeckM + 0.01), 0.025, QColor(0xf6, 0xf6, 0xf2), up, 1.0, near);

    const StrokePose pose = strokePose(look.pedalPhase / (2.0 * M_PI), strokeRateSpm);

    // The riggers: a wing over the cockpit carrying the oarlocks out to each side.
    constexpr double kPinAcrossM = 0.8;
    constexpr double kPinUpM = 0.3;
    constexpr double kInboardM = 0.88;
    constexpr double kOutboardM = 2.0;
    const QColor rigger(0x30, 0x32, 0x38);
    const QColor oarShaft = look.you ? QColor(0x26, 0x27, 0x2c) : QColor(0xe8, 0xe6, 0xe0);
    for (const double sideSign : {-1.0, 1.0}) {
        const QVector3D pin = at(0.0, sideSign * kPinAcrossM, kPinUpM);
        mesh.tube(at(0.25, sideSign * 0.13, kDeckM + 0.02), pin, 0.016, 0.014, rigger, near ? 5 : 3);
        mesh.tube(at(-0.3, sideSign * 0.13, kDeckM + 0.02), pin, 0.014, 0.014, rigger, near ? 5 : 3);
        mesh.tube(pin - up * 0.03f, pin + up * 0.06f, 0.02, 0.02, rigger, near ? 5 : 3);
    }

    // The oars: through the oarlock, the handles in the rower's hands, the
    // blades out on the water. Square on the drive, flat on the way forward.
    std::array<QVector3D, 2> handles;
    std::array<QVector3D, 2> bladeTips;
    const double handleUpM = kPinUpM + (kPinUpM + 0.04 - pose.bladeLiftM) * kInboardM / kOutboardM;
    for (int oar = 0; oar < 2; ++oar) {
        const double sideSign = oar == 0 ? -1.0 : 1.0;
        const QVector3D pin = at(0.0, sideSign * kPinAcrossM, kPinUpM);
        const double inward = std::cos(pose.sweepRad);
        const double sternward = std::sin(pose.sweepRad);
        const QVector3D handle = at(-sternward * kInboardM, sideSign * (kPinAcrossM - inward * kInboardM), handleUpM);
        const QVector3D throughPin = (pin - handle).normalized();
        const QVector3D blade = pin + throughPin * static_cast<float>(kOutboardM);
        handles.at(static_cast<std::size_t>(oar)) = handle;
        bladeTips.at(static_cast<std::size_t>(oar)) = blade;
        mesh.tube(handle - throughPin * 0.02f, blade - throughPin * 0.45f, 0.017, 0.014, oarShaft, near ? 6 : 3);
        mesh.tube(handle - throughPin * 0.03f, handle + throughPin * 0.14f, 0.021, 0.021, QColor(0x5a, 0x4a, 0x3a), near ? 6 : 3);
        // The blade: a flat spoon, its face to the stern when square.
        const QVector3D squareFace = QVector3D::crossProduct(throughPin, up).normalized();
        const QVector3D flatAcross = QVector3D::crossProduct(throughPin, squareFace).normalized();
        const auto feather = static_cast<float>(pose.featherShare);
        const QVector3D bladeUp = (up * (1.0f - feather) + squareFace * feather).normalized();
        const QVector3D halfHeight = (bladeUp - throughPin * QVector3D::dotProduct(bladeUp, throughPin)).normalized() * 0.1f;
        const QVector3D neck = blade - throughPin * 0.45f;
        const QVector3D tip = blade;
        const QVector3D a = neck - halfHeight * 0.35f, b = neck + halfHeight * 0.35f;
        const QVector3D c = tip + halfHeight, d = tip - halfHeight * 0.9f;
        const QVector3D inside = (neck + tip) / 2.0f + flatAcross * 0.05f;
        mesh.triangle(a, b, c, inside, boat.blades);
        mesh.triangle(a, c, d, inside, boat.blades);
        const QVector3D otherInside = (neck + tip) / 2.0f - flatAcross * 0.05f;
        mesh.triangle(a, c, b, otherInside, boat.blades.darker(115));
        mesh.triangle(a, d, c, otherInside, boat.blades.darker(115));
    }

    // The rower, facing the stern: the seat runs from over the pins (the
    // catch) towards the bow (the finish), the feet on the stretcher.
    constexpr double kSeatUpM = 0.17;
    const double seatAlongM = 0.12 + 0.6 * pose.seatShare;
    const QVector3D hips = at(seatAlongM, 0.0, kSeatUpM + 0.09);
    const QVector3D backward = -forward;   // the way the rower faces
    const QVector3D trunkUp = (up * static_cast<float>(std::cos(pose.leanRad)) + backward * static_cast<float>(std::sin(pose.leanRad))).normalized();
    const RiderBuild build = riderBuild(look);
    const QVector3D shoulders = hips + trunkUp * (0.52f * static_cast<float>(build.size));
    const QVector3D head = shoulders + trunkUp * 0.2f + backward * 0.03f;
    mesh.tube(at(seatAlongM, 0.0, kSeatUpM - 0.03), at(seatAlongM, 0.0, kSeatUpM + 0.01), 0.14, 0.14, rigger, near ? 8 : 4);
    auto widthAt = [&build](double share) { return build.waistM + (build.chestM - build.waistM) * share; };
    mesh.ovalTube(hips, shoulders, build.waistM, build.chestM, right, 0.62, look.jersey, near ? 10 : 6);
    if (kit.band)
        mesh.ovalTube(hips + trunkUp * 0.2f, hips + trunkUp * 0.3f, widthAt(0.38) - 0.003, widthAt(0.58) - 0.001, right, 0.66, *kit.band, near ? 10 : 6);
    const QVector3D rowerFacing = (backward - trunkUp * QVector3D::dotProduct(backward, trunkUp)).normalized();
    if (near) {
        if (look.robot) {
            buildRobotHead(mesh, head, rowerFacing, trunkUp);
        } else {
            buildSkull(mesh, head, rowerFacing, trunkUp, skin);
            buildHair(mesh, head, rowerFacing, trunkUp, riderHair(look), look.shape.helmet);
        }
    } else
        mesh.ball(head, 0.105, skin, trunkUp, 1.1, false);
    // A cap on the head, not a helmet: in the kit's second colour, or white.
    const QColor cap = kit.band.value_or(kit.helmet);
    if (near && look.shape.helmet && !look.robot) {
        mesh.ball(head + trunkUp * 0.042f, 0.116, cap, trunkUp, 0.78, true, true);
        const QVector3D peak = head + rowerFacing * 0.112f + trunkUp * 0.05f;
        mesh.lens(peak, (trunkUp + rowerFacing * 0.05f).normalized(), right, 0.075, 0.055, 0.012, cap.darker(112));
        mesh.lens(peak, (-trunkUp - rowerFacing * 0.05f).normalized(), right, 0.075, 0.055, 0.004, cap.darker(140));
    } else if (!near) {
        mesh.ball(head + trunkUp * 0.04f, 0.1, look.shape.helmet ? cap : riderHair(look), trunkUp, 0.75, false);
    }
    if (near && !look.robot && QVector3D::dotProduct(rowerFacing, (eye - head).normalized()) > -0.35f) {
        buildFace(mesh, head, rowerFacing, trunkUp, skin, riderHair(look).darker(130), look.effort);
        buildGlasses(mesh, head, rowerFacing, trunkUp, look.shape.glasses);
    }
    if (look.shape.ponytail())
        buildPonytail(mesh, head, forward, trunkUp, -trunkUp, right, 0.012 * std::sin(pose.leanRad * 2.0), riderHair(look), near);
    for (int limb = 0; limb < 2; ++limb) {
        const double sideSign = limb == 0 ? -1.0 : 1.0;
        const QVector3D sideways = right * static_cast<float>(sideSign);
        // Legs: hip to the foot on the stretcher, the knee rising as the seat comes forward.
        const QVector3D hip = hips + sideways * 0.1f - trunkUp * 0.03f;
        const QVector3D foot = at(-0.62, sideSign * 0.1, kDeckM + 0.05);
        const QVector3D knee = limbJoint(hip, foot, 0.45 * build.size, 0.46 * build.size, up + sideways * 0.15f);
        mesh.tube(hip, knee, 0.075 * build.depth, 0.06 * build.depth, kit.shorts, sides);
        mesh.tube(knee, foot, 0.055 * build.depth, 0.04, skin, sides);
        mesh.tube(foot, foot + backward * 0.2f, 0.04, 0.04, kit.socks, sides);
        // Arms: shoulder to the handle, the elbow out and down.
        const QVector3D shoulder = shoulders + sideways * static_cast<float>(build.shoulderM + 0.01) - trunkUp * 0.04f;
        const QVector3D hand = handles.at(static_cast<std::size_t>(limb)) + forward * 0.0f;
        const QVector3D elbow = limbJoint(shoulder, hand, 0.3 * build.size, 0.3 * build.size, sideways * 0.6f - up + forward * 0.3f);
        const QColor sleeve = kit.sleeves.value_or(look.jersey);
        mesh.tube(shoulder, elbow, 0.05 * build.depth, 0.042 * build.depth, sleeve, sides);
        mesh.tube(elbow, hand, 0.04, 0.032, skin, sides);
        mesh.ball(hand, 0.04, skin, up, 1.0, false);
    }

    // On the water: the shade under the hull, the wake opening behind it,
    // and the puddles the blades left, drifting back as the boat runs on.
    if (!look.ghost) {
        QVector<RaceView::GpuVertex> &shade = shadows ? *shadows : out;
        RiderMesh water(shade, opacity);
        constexpr double kOnWaterM = 0.02;
        contactShade(water, at(0.0, 0.0, kOnWaterM), forward, right, kHalfLengthM * 0.9, kHalfBeamM * 1.6, 50);
        const double wake = std::clamp(speedMps / 5.0, 0.0, 1.0);
        if (wake > 0.05) {
            const QColor foam(255, 255, 255, static_cast<int>(70 * wake));
            for (const double sideSign : {-1.0, 1.0})
                for (int piece = 0; piece < 6; ++piece) {
                    const double fromM = kHalfLengthM - 0.3 - piece * 2.5;
                    const double toM = fromM - 2.5;
                    auto spread = [&](double alongM) { return kHalfBeamM + (kHalfLengthM - alongM) * 0.17; };
                    const QColor fading(255, 255, 255, static_cast<int>(foam.alpha() * (1.0 - piece / 6.0)));
                    const QVector3D a = at(fromM, sideSign * spread(fromM), kOnWaterM), b = at(toM, sideSign * spread(toM), kOnWaterM);
                    const QVector3D c = at(toM, sideSign * (spread(toM) + 0.12), kOnWaterM);
                    const QVector3D d = at(fromM, sideSign * (spread(fromM) + 0.08), kOnWaterM);
                    water.flat(a, b, c, fading);
                    water.flat(a, c, d, fading);
                }
        }
        // A puddle where each blade came out, the last three strokes.
        const double periodSec = 60.0 / std::max(strokeRateSpm, 10.0);
        const double driveShare = std::clamp(0.85 / periodSec, 0.3, 0.5);
        const double cycle = look.pedalPhase / (2.0 * M_PI) - std::floor(look.pedalPhase / (2.0 * M_PI));
        const double sinceFinishSec = (cycle >= driveShare ? cycle - driveShare : cycle + 1.0 - driveShare) * periodSec;
        if (strokeRateSpm > 0.0 && speedMps > 0.3)
            for (int stroke = 0; stroke < 3; ++stroke) {
                const double ageSec = sinceFinishSec + stroke * periodSec;
                const double backM = speedMps * ageSec;
                const double fade = 1.0 - ageSec / (3.2 * periodSec);
                if (fade <= 0.0)
                    continue;
                const double finishAlongM = std::sin(kFinishSweepRad) * kOutboardM;
                for (const double sideSign : {-1.0, 1.0}) {
                    const QVector3D centre = at(finishAlongM - backM, sideSign * (kPinAcrossM + std::cos(kFinishSweepRad) * kOutboardM), kOnWaterM);
                    const double radius = 0.22 + 0.12 * (ageSec / periodSec);
                    const QColor swirl(255, 255, 255, static_cast<int>(60 * fade));
                    for (int step = 0; step < 12; ++step) {
                        const double from = step * 2.0 * M_PI / 12.0, to = (step + 1) * 2.0 * M_PI / 12.0;
                        auto ringAt = [&](double angle, double scale) {
                            return centre + forward * static_cast<float>(std::cos(angle) * radius * scale)
                                + right * static_cast<float>(std::sin(angle) * radius * 0.8 * scale);
                        };
                        water.flat(ringAt(from, 0.8), ringAt(from, 1.0), ringAt(to, 1.0), swirl);
                        water.flat(ringAt(from, 0.8), ringAt(to, 1.0), ringAt(to, 0.8), swirl);
                    }
                }
            }
    }

    RiderMarks marks;
    marks.backCentre = (hips + shoulders) / 2.0f;
    marks.backOut = forward;
    marks.backUp = trunkUp;
    marks.across = -right;
    marks.headTop = head + trunkUp * 0.15f;
    return marks;
}
} // namespace

namespace {
// A fan at the roadside, feet at \a feet, facing the road along \a facing,
// drawn as a cartoon townsfolk: a big head with round eyes, a short body in
// one of a few builds (regular, stout, tall and thin, a child, a long dress),
// chunky shoes and mitten hands, a vest, belt or braces, a cap, beanie,
// headscarf or hair. \a cheer, 0 to 1, raises the arms over the head to wave
// (the flag with them) as riders go by.
enum class FanDetail { Near, Middle, Far };
// Body (cached, the head with it), Arms (moving), All (a still fan, cached whole).
enum class FanPart { Body, Arms, All };

// A fan's build: where the legs end and the shoulders are, how wide, how big the head.
enum class FanBuild { Regular, Stout, Thin, Child };
struct FanShape {
    FanBuild build;
    double hipUp, shoulderUp, hipR, chestR, legR, headR, armR;
    double tall;
};
FanShape fanShape(qint64 seed)
{
    const double roll = scatter(seed, 17);
    const double tall = 0.94 + 0.1 * scatter(seed, 4);
    if (roll < 0.4)
        return {FanBuild::Regular, 0.74, 1.3, 0.17, 0.19, 0.068, 0.155, 0.054, tall};
    if (roll < 0.62)
        return {FanBuild::Stout, 0.62, 1.22, 0.23, 0.25, 0.085, 0.17, 0.062, tall};
    if (roll < 0.8)
        return {FanBuild::Thin, 0.88, 1.44, 0.13, 0.15, 0.055, 0.135, 0.046, tall};
    return {FanBuild::Child, 0.38, 0.76, 0.13, 0.14, 0.055, 0.17, 0.045, tall};
}

// A fan following a rider with their head, then their shoulders, the feet staying put.
class FanTurn
{
public:
    /// \a toRider, from the feet; \a noticed, 0 to 1: before that, a glance up the road along \a upRoad.
    FanTurn(qint64 seed, const QVector3D &feet, const QVector3D &facing, const QVector3D &toRider, const QVector3D &upRoad, double noticed)
        : m_feet(feet)
    {
        const FanShape shape = fanShape(seed);
        m_hipUpM = static_cast<float>(shape.tall * shape.hipUp);
        m_neckUpM = static_cast<float>(shape.tall * shape.shoulderUp);
        auto yawTo = [&](const QVector3D &way) {
            return std::atan2(static_cast<double>(facing.x() * way.z() - facing.z() * way.x()),
                              static_cast<double>(facing.x() * way.x() + facing.z() * way.z()));
        };
        constexpr double kGlance = 0.35;   // rad
        constexpr double kShoulders = 0.9;
        constexpr double kNeck = 1.0;
        const double glance = std::clamp(yawTo(upRoad) * (0.2 + 0.4 * scatter(seed, 42)), -kGlance, kGlance);
        const double follow = std::clamp(yawTo(toRider), -kShoulders - kNeck, kShoulders + kNeck);
        const double head = glance + (follow - glance) * noticed;
        const double shoulders = std::clamp(follow * 0.55, -kShoulders, kShoulders) * noticed;
        m_shouldersYaw = static_cast<float>(shoulders);
        m_shoulders = turnOf(shoulders);
        m_head = turnOf(head);
    }

    /// Which way the shoulders face, for the arms.
    QVector3D shoulders(const QVector3D &facing) const { return turned(facing, m_shoulders); }
    /// A point of the body, built facing the road.
    QVector3D at(const QVector3D &point) const
    {
        const QVector3D fromFeet = point - m_feet;
        return m_feet + turned(fromFeet, turnAt(fromFeet.y()));
    }
    RaceView::FanInkFace at(RaceView::FanInkFace face) const
    {
        face.normal = turned(face.normal, turnAt((face.a.y() + face.b.y() + face.c.y()) / 3.0f - m_feet.y()));
        for (QVector3D *corner : {&face.a, &face.b, &face.c, &face.inside})
            *corner = at(*corner);
        return face;
    }

private:
    struct Turn {
        float cosine, sine;
    };
    static Turn turnOf(double yaw) { return {static_cast<float>(std::cos(yaw)), static_cast<float>(std::sin(yaw))}; }
    static QVector3D turned(const QVector3D &way, const Turn &turn)
    {
        return {way.x() * turn.cosine - way.z() * turn.sine, way.y(), way.z() * turn.cosine + way.x() * turn.sine};
    }
    Turn turnAt(float upM) const
    {
        if (upM > m_neckUpM)
            return m_head;
        if (upM >= m_hipUpM)
            return m_shoulders;
        return turnOf(static_cast<double>(m_shouldersYaw * std::max(upM, 0.0f) / m_hipUpM));
    }

    QVector3D m_feet;
    float m_hipUpM = 1.0f;
    float m_neckUpM = 1.0f;
    float m_shouldersYaw = 0.0f;
    Turn m_shoulders{1.0f, 0.0f};
    Turn m_head{1.0f, 0.0f};
};

// The cloth of a big flag on its pole, rippling out along \a out and folding as it goes:
// polka dots, club colours, somebody's own design, now and then a country's.
void buildBigFlag(RiderMesh &mesh, const QVector3D &foot, const QVector3D &pole, const QVector3D &out, double timeSec, qint64 seed,
                  bool fine)
{
    static const QColor kWhite(0xf4, 0xf0, 0xe4), kRed(0xd4, 0x38, 0x30), kBlue(0x2c, 0x52, 0xa6), kYellow(0xf6, 0xc7, 0x2c),
        kGreen(0x2f, 0x93, 0x55), kBlack(0x2a, 0x28, 0x2a), kOrange(0xee, 0x7c, 0x24), kPurple(0x7a, 0x4a, 0xb0), kPink(0xea, 0x6a, 0x9c);
    static const std::array<std::array<QColor, 2>, 7> kPairs{{{kYellow, kBlack}, {kOrange, kWhite}, {kGreen, kWhite}, {kPurple, kYellow},
                                                              {kPink, kWhite}, {kBlue, kYellow}, {kRed, kWhite}}};
    static const std::array<std::array<QColor, 3>, 4> kCountries{{{kBlue, kWhite, kRed}, {kGreen, kWhite, kRed}, {kBlack, kYellow, kRed}, {kYellow, kBlue, kRed}}};
    enum class Design { Dots, Halves, Cross, Checks, Disc, Country };
    static constexpr std::array<Design, 8> kDesigns{Design::Dots, Design::Dots, Design::Halves, Design::Cross, Design::Checks,
                                                    Design::Disc, Design::Disc, Design::Country};
    const auto pick = [&](int salt, std::size_t count) {
        return static_cast<std::size_t>(scatter(seed, salt) * static_cast<double>(count)) % count;
    };
    const Design design = kDesigns.at(pick(51, kDesigns.size()));
    const std::array<QColor, 2> &pair = kPairs.at(pick(52, kPairs.size()));
    const std::array<QColor, 3> &country = kCountries.at(pick(52, kCountries.size()));
    constexpr double kPoleM = 2.3;
    constexpr double kHighM = 1.0;
    constexpr double kLongM = 1.5;
    constexpr int kStrips = 6;
    constexpr int kRows = 4;
    const QVector3D top = foot + pole * static_cast<float>(kPoleM);
    mesh.tube(foot - pole * 0.12f, top, 0.018, 0.014, QColor(0xc9, 0xc2, 0xb4), 5);
    const QVector3D fold = QVector3D::crossProduct(out, pole).normalized();
    const double phase = timeSec * 8.0 + static_cast<double>(seed % 7);
    auto cloth = [&](double share, double down) {
        return top - pole * static_cast<float>(0.04 + down * kHighM) + out * static_cast<float>(share * kLongM * 0.95)
            + fold * static_cast<float>(0.17 * share * std::sin(phase - 5.5 * share)) - QVector3D(0.0f, static_cast<float>(0.2 * share * share), 0.0f);
    };
    auto lit = [&](const QColor &colour, double share) { return colour.darker(qRound(108.0 + 10.0 * std::cos(phase - 5.5 * share))); };
    auto bothSides = [&](const QVector3D &a, const QVector3D &b, const QVector3D &c, const QColor &colour) {
        mesh.flat(a, b, c, colour);
        mesh.flat(a, c, b, colour);
    };
    for (int strip = 0; strip < kStrips; ++strip) {
        const double from = static_cast<double>(strip) / kStrips, to = static_cast<double>(strip + 1) / kStrips;
        for (int row = 0; row < kRows; ++row) {
            QColor colour = pair[0];
            switch (design) {
            case Design::Dots: colour = kWhite; break;
            case Design::Halves: colour = pair.at(row < kRows / 2 ? 0 : 1); break;
            case Design::Cross: colour = pair.at(strip == 2 || row == 1 ? 1 : 0); break;
            case Design::Checks: colour = pair.at(static_cast<std::size_t>((strip + row) % 2)); break;
            case Design::Disc: break;
            case Design::Country: colour = country.at(static_cast<std::size_t>(strip / 2)); break;
            }
            const double high = static_cast<double>(row) / kRows, low = static_cast<double>(row + 1) / kRows;
            const QVector3D a = cloth(from, high), b = cloth(to, high), c = cloth(to, low), d = cloth(from, low);
            bothSides(a, b, c, lit(colour, (from + to) / 2.0));
            bothSides(a, c, d, lit(colour, (from + to) / 2.0));
        }
    }
    // Round marks sewn on both faces, just off the cloth.
    auto disc = [&](double share, double down, double radiusM, const QColor &colour) {
        const int sides = fine ? 10 : 5;
        for (const float face : {-1.0f, 1.0f}) {
            auto rim = [&](int corner) {
                const double angle = 2.0 * M_PI * corner / sides;
                return cloth(share + std::cos(angle) * radiusM / kLongM, down + std::sin(angle) * radiusM / kHighM) + fold * (0.012f * face);
            };
            const QVector3D middle = cloth(share, down) + fold * (0.012f * face);
            for (int corner = 0; corner < sides; ++corner)
                bothSides(middle, rim(corner), rim(corner + 1), lit(colour, share));
        }
    };
    if (design == Design::Dots) {
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < (column % 2 == 0 ? 3 : 2); ++row)
                disc(0.13 + 0.245 * column, (column % 2 == 0 ? 0.19 : 0.345) + 0.31 * row, 0.105, kRed);
    } else if (design == Design::Disc) {
        disc(0.5, 0.5, 0.3, pair[1]);
    }
}

// Something painted at home: a sheet of cardboard or cloth with a few words by hand.
struct HomeMadeSign {
    QString text;
    QColor sheet;
    QColor paint;
};

constexpr double kStanceShare = 0.38;    // of a runner's stride, each foot on the ground
constexpr double kStrideM = 2.1;
constexpr double kYellBeat = 14.0;       // rad/s, a yelling fan's arm

// What a fan on the road does more than one beside it.
struct FanDoes {
    bool smallArms = false;
    bool bigFlag = false;
    bool sign = false;     // held up over the head in both hands
    bool dots = false;     // a polka-dot shirt
    bool yells = false;    // lunging in at a rider, mouth wide open, pumping a bent arm
    double crouch = 0.0;   // 0 upright to 1 low on bent knees, the back bent forward
    QVector3D stepsTo;     // the way they step in
    std::array<double, 2> footM{};       // how far that way each foot is from under the body
    std::array<double, 2> footLiftM{};   // and off the ground
    enum class Cheers { AsEver, Fist, BothFists, Claps, ArmsUp } cheers = Cheers::AsEver;
    double lean = 0.0;     // towards the riders, metres for each metre up
    double runs = 0.0;     // 0 standing to 1 at a full run
    double stride = 0.0;   // pairs of running steps taken
    QVector3D uphill;      // up the road, as long as it climbs in a metre
};

void buildSpectator(RiderMesh &mesh, const QVector3D &feet, const QVector3D &facing, qint64 seed, double cheer,
                    double timeSec, FanDetail detail, FanPart part, bool winter, const FanDoes &does = {})
{
    const bool smallArms = does.smallArms;
    static const std::array<QColor, 10> kShirts{QColor(0xd6, 0x3a, 0x2f), QColor(0xf2, 0xc1, 0x2e), QColor(0x4a, 0x86, 0xe0),
                                                QColor(0xf4, 0xf0, 0xe4), QColor(0x3e, 0x9a, 0x5c), QColor(0xe8, 0x7a, 0x2a),
                                                QColor(0x8a, 0x4f, 0xc0), QColor(0x9c, 0xc8, 0xf0), QColor(0xe9, 0x6f, 0x9b),
                                                QColor(0x2e, 0xa8, 0xa0)};
    static const std::array<QColor, 4> kSkins{QColor(0xf6, 0xd2, 0xb0), QColor(0xe0, 0xae, 0x86), QColor(0xab, 0x74, 0x4e),
                                              QColor(0x70, 0x48, 0x30)};
    static const std::array<QColor, 5> kTrousers{QColor(0x3a, 0x4a, 0x6a), QColor(0x4a, 0x40, 0x3a), QColor(0x7a, 0x62, 0x44),
                                                 QColor(0x5b, 0x6f, 0x8a), QColor(0x6a, 0x5a, 0x4a)};
    static const std::array<QColor, 5> kVests{QColor(0x3a, 0x3c, 0x44), QColor(0x6a, 0x48, 0x2e), QColor(0x2e, 0x4a, 0x7a),
                                              QColor(0x7a, 0x2e, 0x2a), QColor(0x3e, 0x5a, 0x3a)};
    static const std::array<QColor, 5> kHair{QColor(0x2a, 0x1e, 0x16), QColor(0x4a, 0x32, 0x20), QColor(0x8a, 0x56, 0x2a),
                                             QColor(0xd8, 0xa8, 0x52), QColor(0xb0, 0xae, 0xaa)};
    const auto pick = [&](int salt, std::size_t count) {
        return static_cast<std::size_t>(scatter(seed, salt) * static_cast<double>(count)) % count;
    };
    const QColor shirt = does.dots ? QColor(0xf6, 0xf3, 0xea) : kShirts.at(pick(1, kShirts.size()));
    const QColor skin = kSkins.at(pick(2, kSkins.size()));
    const QColor trousers = kTrousers.at(pick(3, kTrousers.size()));
    const QColor hair = kHair.at(pick(16, kHair.size()));
    const QColor ink(0x24, 0x1c, 0x18);
    const QColor shoes(0x4a, 0x34, 0x26);

    const FanShape shape = fanShape(seed);
    const FanBuild build = shape.build;
    const bool child = build == FanBuild::Child;
    const bool dress = !winter && !child && build != FanBuild::Thin && scatter(seed, 18) < 0.3;
    const auto tall = static_cast<float>(shape.tall);
    const QVector3D up(0, 1, 0);
    const QVector3D side = QVector3D::crossProduct(facing, up).normalized();
    const bool near = detail == FanDetail::Near;
    const bool far = detail == FanDetail::Far;
    // Near and middle fans look the same (only rounder limbs near by), so
    // nothing pops in as one comes closer; far off the face goes.
    const bool shown = !far;
    const int sides = near ? 6 : far ? 3 : 4;
    // Down in a crouch, with a little give at every pump of the arm.
    const auto crouchM = static_cast<float>(does.crouch * (0.3 + 0.02 * std::sin(timeSec * kYellBeat)));
    const double bendRad = does.crouch * 0.7;
    // A runner is lowest over the foot on the ground, highest between two steps.
    const auto bobM = static_cast<float>(does.runs * (-0.035 - 0.035 * std::cos(4.0 * M_PI * (does.stride - kStanceShare / 2.0))));
    const auto onSlope = [&](const QVector3D &offset) { return offset + up * QVector3D::dotProduct(offset, does.uphill); };
    auto at = [&](double alongM, double acrossM, double upM) {
        if (bendRad > 0.0 && upM > shape.hipUp) {   // bent at the hips
            const double overHip = upM - shape.hipUp;
            const double ahead = alongM * std::cos(bendRad) + overHip * tall * std::sin(bendRad);
            upM = shape.hipUp + overHip * std::cos(bendRad) - alongM * std::sin(bendRad) / tall;
            alongM = ahead;
        }
        return feet + facing * static_cast<float>(alongM + (0.14 * does.runs + does.lean * tall) * upM) + side * static_cast<float>(acrossM) + up * (tall * static_cast<float>(upM) - crouchM + bobM);
    };
    const double headUp = shape.shoulderUp + shape.headR * 0.95;
    const QVector3D head = at(0.01, 0, headUp);
    const bool body = part == FanPart::Body || part == FanPart::All;
    // The eyes, cartoon style: big and tall, set into the face, dark pupils
    // with a glint.
    auto drawEyes = [&] {
        const auto headR = static_cast<float>(shape.headR);
        const QColor white(0xfa, 0xf8, 0xf2);
        for (const float eye : {-1.0f, 1.0f}) {
            const QVector3D onFace = head + facing * headR + side * (eye * headR * 0.28f) + up * (headR * 0.1f);
            const QVector3D normal = (onFace - head).normalized();
            const QVector3D across = QVector3D::crossProduct(up, normal).normalized();
            const QVector3D at = head + normal * (headR * 0.93f);
            constexpr double kWide = 0.25;
            constexpr double kTall = 0.33;
            mesh.lens(at, normal, across, shape.headR * kWide, shape.headR * kTall, shape.headR * 0.07, white);
            const QVector3D pupil = at + normal * (headR * 0.025f);
            mesh.lens(pupil, normal, across, shape.headR * 0.12, shape.headR * 0.18, shape.headR * 0.07,
                      QColor(0x1e, 0x18, 0x16), 10);
            if (near)
                mesh.lens(pupil + normal * (headR * 0.02f) - across * (headR * 0.05f) + up * (headR * 0.09f),
                          normal, across, shape.headR * 0.05, shape.headR * 0.055, shape.headR * 0.07, white, 6);
        }
    };
    if (body) {
        // Legs and shoes; a dress hides all but the shins.
        if (far) {
            mesh.tube(at(0, 0, 0.02), at(0, 0, shape.hipUp + 0.02), dress ? shape.hipR * 1.6 : shape.legR * 1.9,
                      dress ? shape.hipR * 1.1 : shape.legR * 2.1, dress ? shirt : trousers, sides);
        } else {
            for (const int leg : {-1, 1}) {
                const double across = leg * shape.hipR * 0.5;
                if (does.yells) {
                    const std::size_t foot = leg > 0 ? 1 : 0;
                    const QVector3D hip = at(0, across, shape.hipUp);
                    const QVector3D stepSide = QVector3D::crossProduct(does.stepsTo, up).normalized();
                    const QVector3D ankle = feet + onSlope(does.stepsTo * static_cast<float>(does.footM.at(foot))) + stepSide * static_cast<float>(across * (1.0 + 0.8 * does.crouch))
                        + up * static_cast<float>(0.05 + does.footLiftM.at(foot));
                    const double boneM = tall * shape.hipUp * 0.51;
                    const QVector3D knee = limbJoint(hip, ankle, boneM, boneM, does.stepsTo + up * 0.3f);
                    const QColor &cloth = dress ? skin : trousers;
                    mesh.loft({{hip, shape.legR * 1.25, shape.legR * 1.3, cloth}, {knee, shape.legR, shape.legR, cloth},
                               {ankle, shape.legR * 0.86, shape.legR * 0.86, cloth}}, stepSide, near ? 9 : 5);
                    mesh.tube(ankle - does.stepsTo * 0.03f, ankle + does.stepsTo * 0.11f, shape.legR * 1.4, shape.legR * 1.2, shoes, 5);
                    continue;
                }
                if (does.runs > 0.0) {
                    double phase = does.stride + (leg > 0 ? 0.5 : 0.0);
                    phase -= std::floor(phase);
                    // On the ground the foot stays put as the body passes over it; then the heel
                    // kicks up behind and the knee drives it forward again.
                    constexpr double kReachM = kStanceShare * kStrideM / 2.0;
                    double alongM = 0.0;
                    double liftM = 0.0;
                    double toesDownRad = 0.0;
                    if (phase < kStanceShare) {
                        const double share = phase / kStanceShare;
                        const double rolling = std::max(0.0, (share - 0.6) / 0.4);
                        alongM = kReachM * (1.0 - 2.0 * share);
                        toesDownRad = 0.7 * rolling * rolling;
                        liftM = 0.07 * rolling * rolling;
                    } else {
                        const double share = (phase - kStanceShare) / (1.0 - kStanceShare);
                        const double kick = std::sin(M_PI * std::pow(share, 0.75));
                        alongM = -kReachM * std::cos(M_PI * share) - 0.1 * std::sin(2.0 * M_PI * share);
                        liftM = 0.07 * (1.0 - share) * (1.0 - share) + 0.36 * kick;
                        toesDownRad = 0.7 * (1.0 - share) + 0.5 * kick;
                    }
                    const QVector3D hip = at(0, across, shape.hipUp);
                    const QVector3D ankle = feet + onSlope(facing * static_cast<float>(does.runs * alongM)) + side * static_cast<float>(across * 0.7)
                        + up * static_cast<float>(0.05 + does.runs * liftM);
                    const double boneM = tall * shape.hipUp * 0.51;
                    const QVector3D knee = limbJoint(hip, ankle, boneM, boneM, facing);
                    const QVector3D toes = (onSlope(facing) * static_cast<float>(std::cos(does.runs * toesDownRad)) - up * static_cast<float>(std::sin(does.runs * toesDownRad))).normalized();
                    const QColor &cloth = dress ? skin : trousers;
                    mesh.loft({{hip, shape.legR * 1.25, shape.legR * 1.3, cloth}, {knee, shape.legR, shape.legR, cloth},
                               {ankle, shape.legR * 0.86, shape.legR * 0.86, cloth}}, side, near ? 9 : 5);
                    mesh.tube(ankle - toes * 0.03f, ankle + toes * 0.11f, shape.legR * 1.4, shape.legR * 1.2, shoes, 5);
                    continue;
                }
                const bool shorts = !winter && child && scatter(seed, 19) < 0.6;
                if (shorts) {
                    mesh.tube(at(0, across, 0.04), at(0, across, shape.hipUp * 0.55), shape.legR * 0.85, shape.legR * 0.9, skin, sides);
                    mesh.tube(at(0, across, shape.hipUp * 0.5), at(0, across, shape.hipUp + 0.02), shape.legR * 1.25, shape.legR * 1.3, trousers, sides);
                } else {
                    const QColor &cloth = dress ? skin : trousers;
                    mesh.loft({{at(0, across, 0.04), shape.legR * 0.86, shape.legR * 0.86, cloth},
                               {at(-0.008, across, shape.hipUp * 0.3), shape.legR * 1.02, shape.legR * 1.06, cloth},
                               {at(0.01, across, shape.hipUp * 0.55), shape.legR * 0.98, shape.legR, cloth},
                               {at(0, across, shape.hipUp + 0.02), shape.legR * 1.25, shape.legR * 1.3, cloth}}, side, near ? 9 : 5);
                }
                if (shown)
                    mesh.tube(at(-0.03, across, 0.04), at(0.11, across, 0.04), shape.legR * 1.4, shape.legR * 1.2, shoes, 5);
            }
        }
        // The body: a barrel from hips to chest, round shoulders on top.
        const QColor &coat = shirt;
        if (dress && !far) {
            mesh.loft({{at(0, 0, shape.hipUp * 0.28), shape.hipR * 1.75, shape.hipR * 1.7, coat},
                       {at(0, 0, shape.hipUp * 0.7), shape.hipR * 1.38, shape.hipR * 1.34, coat},
                       {at(0, 0, shape.hipUp + 0.12), shape.hipR * 1.04, shape.hipR * 1.02, coat}}, side, near ? 10 : 7);
        }
        const double belly = build == FanBuild::Stout ? 1.12 : 1.0;
        const double middleUp = (shape.hipUp + shape.shoulderUp) / 2.0;
        if (far) {
            mesh.tube(at(0, 0, shape.hipUp - 0.02), at(0, 0, shape.shoulderUp - 0.05), shape.hipR * belly, shape.chestR, coat, 3);
        } else {
            mesh.loft({{at(0, 0, shape.hipUp - 0.02), shape.hipR, shape.hipR, coat},
                       {at(0, 0, middleUp), shape.chestR * belly, shape.chestR * belly, coat},
                       {at(0, 0, shape.shoulderUp - 0.09), shape.chestR * 1.03, shape.chestR, coat},
                       {at(0, 0, shape.shoulderUp - 0.03), shape.chestR * 0.9, shape.chestR * 0.8, coat},
                       {at(0, 0, shape.shoulderUp + 0.03), shape.chestR * 0.42, shape.chestR * 0.42, coat}}, side, near ? 10 : 7);
        }
        // A vest open over the shirt, or braces, and a belt.
        const double outfit = scatter(seed, 23);
        const bool vest = !far && !dress && !does.dots && outfit < 0.4;
        const bool braces = !far && !dress && !does.dots && !vest && outfit < 0.6;
        if (vest) {
            const QColor vestColour = kVests.at(pick(24, kVests.size()));
            // A shell round the body, open down the front to show the shirt.
            constexpr double kOpenHalf = 0.5;   // rad either side of the front
            constexpr double kThickM = 0.016;
            const std::array<std::pair<double, double>, 4> rows = {{{shape.hipUp + 0.03, shape.hipR + kThickM},
                                                                    {middleUp, shape.chestR * belly + kThickM},
                                                                    {shape.shoulderUp - 0.05, shape.chestR + kThickM},
                                                                    {shape.shoulderUp + 0.025, shape.chestR * 0.5 + kThickM}}};
            const int pieces = near ? 10 : 7;
            auto rim = [&](const std::pair<double, double> &row, int piece) {
                const double angle = kOpenHalf + (2.0 * M_PI - 2.0 * kOpenHalf) * piece / pieces;
                return at(std::cos(angle) * row.second, std::sin(angle) * row.second, row.first);
            };
            for (std::size_t row = 0; row + 1 < rows.size(); ++row) {
                const QVector3D inside = at(0, 0, (rows.at(row).first + rows.at(row + 1).first) / 2.0);
                for (int piece = 0; piece < pieces; ++piece) {
                    const QVector3D a = rim(rows.at(row), piece), b = rim(rows.at(row), piece + 1);
                    const QVector3D c = rim(rows.at(row + 1), piece + 1), d = rim(rows.at(row + 1), piece);
                    mesh.triangle(a, b, c, inside, vestColour);
                    mesh.triangle(a, c, d, inside, vestColour);
                }
            }
        } else if (braces) {
            for (const int half : {-1, 1}) {
                const double reach = shape.chestR * belly + 0.008;
                mesh.tube(at(reach * 0.92, half * shape.chestR * 0.38, shape.hipUp + 0.04),
                          at(shape.chestR * 0.7, half * shape.chestR * 0.42, shape.shoulderUp - 0.02), 0.014, 0.014, ink, 3);
            }
        }
        if (does.dots && !far) {
            const float inkM = mesh.inkWidth();
            mesh.setInkWidth(0.0f);
            const double highM = shape.shoulderUp - 0.14 - (shape.hipUp + 0.1);
            for (int row = 0; row < 3; ++row)
                for (int column = 0; column < 7; ++column) {
                    const double angle = 2.0 * M_PI * (column + 0.5 * (row % 2)) / 7.0;
                    const double dotUp = shape.hipUp + 0.1 + highM * row / 2.0;
                    const double wide = shape.chestR * (row == 1 ? belly : 1.0);
                    const QVector3D normal = facing * static_cast<float>(std::cos(angle)) + side * static_cast<float>(std::sin(angle));
                    mesh.lens(at(0, 0, dotUp) + normal * static_cast<float>(wide - 0.004), normal, QVector3D::crossProduct(up, normal).normalized(),
                              0.042, 0.045, 0.014, QColor(0xd4, 0x38, 0x30), 8);
                }
            mesh.setInkWidth(inkM);
        }
        if (shown && !dress)
            mesh.tube(at(0, 0, shape.hipUp + 0.01), at(0, 0, shape.hipUp + 0.06), shape.hipR + 0.01, shape.hipR + 0.012,
                      QColor(0x3a, 0x2a, 0x1e), sides + 2);
        if (winter && !far)   // a woolly scarf round the neck
            mesh.tube(at(0, 0, shape.shoulderUp - 0.03), at(0, 0, shape.shoulderUp + 0.06), shape.headR * 0.85, shape.headR * 0.7,
                      kShirts.at((pick(1, kShirts.size()) + 4) % kShirts.size()), sides + 2);
    }
    if (body) {
        // The head: big, a touch egg-shaped. The hair or hat is a shell of
        // the same egg just outside it, so nothing of the head shows through.
        constexpr double kHeadSquash = 1.06;
        const float inkM = mesh.inkWidth();
        if (far)
            mesh.tube(head - up * (static_cast<float>(shape.headR) * 0.95f), head + up * (static_cast<float>(shape.headR) * 0.3f),
                      shape.headR * 0.85, shape.headR, skin, 3);
        else
            mesh.ball(head, shape.headR, skin, up, kHeadSquash, true, near);
        mesh.setInkWidth(inkM);
        // Hair, cap, beanie or headscarf at every distance, so a head never changes as it comes closer.
        const double hat = scatter(seed, 5);
        const bool scarf = dress && hat < 0.35;
        const bool cap = !winter && !scarf && hat < 0.28;
        const bool beanie = !scarf && !cap && hat < (winter ? 0.8 : 0.42);
        const bool bald = !scarf && !cap && !beanie && !child && scatter(seed, 15) > 0.88;
        const auto headR = static_cast<float>(shape.headR);
        const QColor crown = cap || beanie || scarf ? kShirts.at(pick(6, kShirts.size())) : hair;
        if (far) {
            if (!bald)
                mesh.tube(head + up * (headR * 0.1f) - facing * (headR * 0.15f), head + up * (headR * 1.08f) - facing * (headR * 0.15f),
                          shape.headR * 1.05, shape.headR * 0.45, crown, 3);
        } else if (cap) {
            mesh.hair(head, shape.headR, kHeadSquash, 1.09, up, facing, 0.36, 0.42, 0.46, crown);
            const QVector3D brim = head + up * (headR * 0.42f) + facing * (headR * 0.95f);
            mesh.ball(brim, shape.headR * 0.62, crown, up, 0.12, false);
        } else if (beanie) {
            mesh.hair(head, shape.headR, kHeadSquash, 1.1, up, facing, 0.33, 0.46, 0.5, crown);
            mesh.ball(head + up * (headR * 1.12f), shape.headR * 0.28, QColor(0xf4, 0xf0, 0xe4), up, 1.0, false);
        } else if (scarf) {
            mesh.hair(head, shape.headR, kHeadSquash, 1.1, up, facing, 0.26, 0.66, 0.78, crown);
            mesh.ball(head - facing * (headR * 1.0f) - up * (headR * 0.35f), shape.headR * 0.3, crown, up, 1.0, false);
        } else if (!bald) {
            const bool longHair = dress && scatter(seed, 26) < 0.5;
            mesh.hair(head, shape.headR, kHeadSquash, 1.08, up, facing, 0.3, longHair ? 0.66 : 0.48, longHair ? 0.86 : 0.7, hair);
            if (dress || (child && scatter(seed, 25) < 0.5)) {   // a bun, outlined only where it stands clear of the hair
                mesh.setInkWidth(inkM * 0.35f);
                mesh.ball(head + up * (headR * 0.95f) - facing * (headR * 0.55f), shape.headR * 0.4, hair, up, 1.0, false);
                mesh.setInkWidth(inkM);
            }
        } else {
            for (const int ear : {-1, 1})   // a fringe of hair over the ears
                mesh.ball(head + side * (static_cast<float>(ear) * headR * 0.82f) - facing * (headR * 0.25f), shape.headR * 0.38, hair,
                          up, 1.0, false);
        }
        // The face, towards the road: big round eyes, brows, a nose, a mouth;
        // too small for an ink line.
        if (!far) {
            mesh.setInkWidth(0.0f);
            const QVector3D front = head + facing * (headR * 0.9f);
            drawEyes();
            const float browUp = cheer > 0.0 ? 0.5f : 0.45f;
            for (const float eye : {-1.0f, 1.0f})
                if (!cap && !beanie)
                    mesh.tube(front + side * (eye * headR * 0.16f) + up * (headR * (browUp + 0.03f)) - facing * (headR * 0.06f),
                              front + side * (eye * headR * 0.5f) + up * (headR * browUp) - facing * (headR * 0.16f),
                              0.011, 0.009, build == FanBuild::Stout ? hair.darker(130) : ink, 3);
            const bool bigNose = !child && scatter(seed, 26) < 0.55;
            mesh.ball(front - up * (headR * 0.12f) + facing * (headR * 0.06f), shape.headR * (bigNose ? 0.22 : 0.13), skin.darker(108),
                          up, 1.0, false);
            if (!child && !dress && scatter(seed, 27) < 0.25)   // a moustache
                mesh.tube(front - up * (headR * 0.3f) - side * (headR * 0.28f), front - up * (headR * 0.3f) + side * (headR * 0.28f),
                          0.02, 0.02, hair.darker(120), 4);
            const float smile = cheer > 0.0 ? headR * 0.1f : headR * 0.03f;
            const QVector3D mouth = front - up * (headR * 0.45f) - facing * (headR * 0.08f);
            if (does.yells && cheer > 0.0) {
                const double wide = 0.75 + 0.25 * std::sin(timeSec * 9.0);
                const QVector3D onChin = head + (facing * 0.86f - up * 0.46f).normalized() * (headR * 0.97f);
                const QVector3D normal = (onChin - head).normalized();
                mesh.lens(onChin, normal, side, shape.headR * 0.2, shape.headR * 0.26 * wide, shape.headR * 0.06, QColor(0x5a, 0x1c, 0x1c));
                mesh.lens(onChin + normal * (headR * 0.03f) - up * (headR * 0.1f), normal, side, shape.headR * 0.12, shape.headR * 0.09 * wide,
                          shape.headR * 0.05, QColor(0xd8, 0x6a, 0x66), 8);
            } else {
                mesh.tube(mouth - side * (headR * 0.18f) + up * smile, mouth, 0.008, 0.009, QColor(0x8a, 0x3a, 0x34), 3);
                mesh.tube(mouth, mouth + side * (headR * 0.18f) + up * smile, 0.009, 0.008, QColor(0x8a, 0x3a, 0x34), 3);
            }
            mesh.setInkWidth(inkM);
        }
    }
    if (part == FanPart::Body)
        return;
    // Waving: arms up and swaying, each fan in their own time; otherwise
    // clapping now and then, or hands on the hips or at the sides.
    const double wave = std::sin(timeSec * (5.0 + 2.0 * scatter(seed, 7)) + 6.0 * scatter(seed, 8));
    const bool clapper = !far && scatter(seed, 9) < 0.4;
    const bool asEver = does.cheers == FanDoes::Cheers::AsEver;
    const bool flag = !does.bigFlag && !does.sign && asEver && scatter(seed, 10) < 0.18;
    // A big flag in both hands, swept from side to side, or held up behind on the run.
    const double sweep = timeSec * (2.2 + 0.6 * scatter(seed, 53)) + 6.0 * scatter(seed, 54);
    const auto standing = static_cast<float>(1.0 - does.runs);
    const QVector3D pole = (up + side * (standing * 0.55f * static_cast<float>(std::sin(sweep))) + facing * (0.12f * standing)).normalized();
    const QVector3D poleFoot = at(shape.chestR + 0.12, 0.04 + 0.16 * does.runs, shape.hipUp + 0.2);
    if (does.bigFlag) {
        const QVector3D trails = side * (-standing * static_cast<float>(std::cos(sweep))) - facing * (0.45f + 0.55f * static_cast<float>(does.runs));
        buildBigFlag(mesh, poleFoot, pole, (trails - pole * QVector3D::dotProduct(trails, pole)).normalized(), timeSec, seed, !smallArms);
    }
    const bool hipsHands = scatter(seed, 28) < 0.3;
    const double shoulderAcross = shape.chestR + shape.armR * 0.6;
    const double raisedUp = headUp + shape.headR + (child ? 0.15 : 0.25);
    for (const int arm : {-1, 1}) {
        const QVector3D shoulder = at(0, arm * shoulderAcross, shape.shoulderUp - 0.06);
        const QVector3D outward = side * static_cast<float>(arm);
        QVector3D hand;
        bool akimbo = false;
        // Which way the fingers point and the thumb; without them the hand is closed.
        std::optional<std::pair<QVector3D, QVector3D>> open;
        const bool holdsFlag = (does.bigFlag && (arm > 0 || does.runs < 0.5)) || (flag && arm > 0);
        std::optional<QVector3D> bentElbow;
        const double keen = scatter(seed, 11);
        if (does.bigFlag) {
            hand = poleFoot + pole * (arm > 0 ? 0.4f : 0.03f);
            if (does.runs > 0.0 && arm < 0) {   // running, the free arm swings against the leg on its side
                const double swing = -std::cos(2.0 * M_PI * does.stride);
                const double raisedRad = 0.35 + 0.55 * swing;
                const auto running = static_cast<float>(does.runs);
                const QVector3D elbow = at(-0.08 + 0.2 * swing, arm * (shoulderAcross + 0.06), shape.shoulderUp - 0.27);
                const QVector3D swung = elbow + facing * static_cast<float>(0.25 * std::cos(raisedRad)) + up * static_cast<float>(0.25 * std::sin(raisedRad)) - outward * 0.05f;
                bentElbow = limbJoint(shoulder, hand, 0.3 * tall, 0.29 * tall, outward * 0.5f - up) * (1.0f - running) + elbow * running;
                hand += (swung - hand) * running;
            }
        } else if (does.sign) {
            hand = at(0.1, arm * 0.3, headUp + shape.headR + 0.1 + 0.03 * wave);
        } else if (does.yells) {
            // The elbow bent and close, the forearm driven up and down: come on, come on!
            const bool strong = (arm > 0) == (scatter(seed, 57) < 0.6);
            const double pump = 0.5 + 0.5 * std::sin(timeSec * kYellBeat + (strong ? 0.0 : M_PI));
            const double raisedDeg = strong ? 5.0 + 95.0 * pump : 30.0 + 12.0 * pump;
            const double along = std::cos(qDegreesToRadians(raisedDeg)), upward = std::sin(qDegreesToRadians(raisedDeg));
            bentElbow = at(0.12, arm * (shoulderAcross + 0.05), shape.shoulderUp - 0.28 + (strong ? 0.1 * pump : -0.02));
            hand = *bentElbow + (facing * static_cast<float>(along) + up * static_cast<float>(upward)) * 0.27f - outward * 0.04f;
        } else if (cheer > 0.0 && !asEver) {
            const QVector3D low = at(0.1, arm * (shoulderAcross + 0.03), shape.hipUp + 0.15);
            const double beat = timeSec * (7.5 + 2.5 * scatter(seed, 55)) + 6.0 * scatter(seed, 56);
            QVector3D high = low;
            switch (does.cheers) {
            case FanDoes::Cheers::Fist:   // one fist driven up and on beside the face: come on!
                if ((arm > 0) == (scatter(seed, 57) < 0.6)) {
                    const double punch = 0.5 + 0.5 * std::sin(beat);
                    high = at(0.3 + 0.08 * punch, arm * (shoulderAcross + 0.1), shape.shoulderUp - 0.1 + 0.5 * punch * punch);
                } else {
                    high = at(0.22, arm * (shoulderAcross - 0.02), shape.hipUp + 0.32 + 0.03 * std::sin(beat));
                }
                break;
            case FanDoes::Cheers::BothFists:   // by turns, in front of the chest
                high = at(0.34 + 0.08 * std::sin(beat + (arm > 0 ? 0.0 : M_PI)), arm * (shoulderAcross + 0.03),
                          shape.shoulderUp - 0.12 + 0.17 * std::sin(beat + (arm > 0 ? 0.0 : M_PI)));
                break;
            case FanDoes::Cheers::Claps: {   // at head height, towards the riders
                const double apart = 0.5 + 0.5 * std::sin(beat * 1.2);
                high = at(0.36, arm * (0.028 + 0.11 * apart), shape.shoulderUp + 0.12);
                open = {up + facing * 0.45f + outward * static_cast<float>(0.35 * apart), facing * -0.7f + up * 0.3f};
                break;
            }
            case FanDoes::Cheers::ArmsUp:
                high = at(0.06, arm * (shoulderAcross + 0.12 + 0.05 * wave), raisedUp);
                open = {up + outward * static_cast<float>(0.2 + 0.3 * wave) + facing * 0.12f, -outward};
                break;
            case FanDoes::Cheers::AsEver:
                break;
            }
            hand = low + (high - low) * static_cast<float>(std::min(1.0, cheer * 1.6));
        } else if (cheer > 0.0 && (keen > 0.6 || (keen > 0.3 && arm > 0))) {
            const QVector3D low = at(0.12, arm * (shoulderAcross + 0.04), shape.hipUp + 0.1);
            const QVector3D high = at(0.05, arm * (shoulderAcross + 0.1 + 0.12 * wave), raisedUp);
            const double raised = std::clamp(cheer * 1.6 - 0.6 * scatter(seed, 14), 0.0, 1.0);
            hand = low + (high - low) * static_cast<float>(raised);
            // Two in three wave an open hand, the others a fist.
            if (!holdsFlag && scatter(seed, 44) < 0.67)
                open = {up + outward * static_cast<float>(0.15 + 0.35 * wave) + facing * 0.12f, -outward};
        } else if (clapper || (cheer > 0.0 && keen > 0.15)) {
            const double clap = 0.5 + 0.5 * std::sin(timeSec * 9.0 + 6.0 * scatter(seed, 12));
            hand = at(shape.chestR + 0.13, arm * (0.028 + 0.085 * clap), (shape.hipUp + shape.shoulderUp) / 2.0 + 0.08);
            if (!holdsFlag)
                open = {facing + up * 0.75f + outward * static_cast<float>(0.3 * clap), up - facing * 0.6f};
        } else if (hipsHands && !(flag && arm > 0)) {
            hand = at(0.02, arm * (shape.hipR + 0.03), shape.hipUp + 0.08);
            akimbo = true;
        } else {
            hand = at(0.04, arm * (shoulderAcross + 0.03), shape.hipUp + 0.02);
            if (!holdsFlag)
                open = {facing * 0.15f - up, facing};
        }
        if (far) {
            mesh.tube(shoulder, hand, shape.armR * 1.1, shape.armR, shirt, sides);
        } else {
            const bool punches = cheer > 0.0 && (does.cheers == FanDoes::Cheers::Fist || does.cheers == FanDoes::Cheers::BothFists);
            const QVector3D elbow = bentElbow ? *bentElbow : punches ? limbJoint(shoulder, hand, 0.3 * tall, 0.29 * tall, outward * 0.5f - up)
                : akimbo ? at(-0.02, arm * (shoulderAcross + 0.16), (shape.hipUp + shape.shoulderUp) / 2.0)
                                           : (shoulder + hand) / 2.0f + outward * 0.05f - up * 0.03f;
            // One smooth arm from inside the shoulder to the wrist, its sleeve long or short.
            const double r = shape.armR;
            const QVector3D upperArm = elbow - shoulder;
            const QVector3D forearm = hand - elbow;
            const bool shortSleeve = !winter && (child || scatter(seed, 45) < 0.45);
            const QColor &below = shortSleeve ? skin : shirt;
            if (smallArms) {   // some way off: the same outline from far fewer faces
                const QColor &hands = skin;
                const QVector3D reach = open ? open->first.normalized() : forearm.normalized();
                const QVector3D wide = open ? open->second : side;
                mesh.loft({{shoulder, r * 1.2, r * 1.2, shirt}, {shoulder + upperArm * 0.6f, r * 1.05, r * 1.05, below},
                           {elbow + forearm * 0.92f, r * 0.68, r * 0.68, below}}, facing, 4);
                mesh.loft({{hand - reach * 0.02f, 0.03, 0.026, hands}, {hand + reach * 0.06f, 0.048, 0.026, hands},
                           {hand + reach * (open ? 0.15f : 0.075f), 0.03, 0.014, hands}}, wide, 4);
            } else {
                mesh.loft({{shoulder - outward * static_cast<float>(r * 1.1), r * 0.95, r * 1.05, shirt},
                           {shoulder + outward * static_cast<float>(r * 0.1) + upperArm * 0.08f, r * 1.22, r * 1.2, shirt},
                           {shoulder + upperArm * 0.5f, r * 1.12, r * 1.12, shirt},
                           {shoulder + upperArm * 0.62f, shortSleeve ? r * 0.86 : r * 1.06, shortSleeve ? r * 0.86 : r * 1.06, below},
                           {elbow, r * 0.9, r * 0.9, below},
                           {elbow + forearm * 0.35f, r * 0.9, r * 0.9, below},
                           {elbow + forearm * 0.92f, r * 0.64, r * 0.64, below}},
                          facing, near ? 8 : 5);
                const QColor &palmSkin = skin;
                const float inkM = mesh.inkWidth();
                mesh.setInkWidth(inkM * 0.45f);   // finer round a hand
                const auto size = static_cast<float>(r / 0.054 * 1.18);   // cartoon hands, a little large
                const QVector3D wrist = elbow + forearm * 0.9f;
                if (open) {
                    const QVector3D reach = open->first.normalized();
                    const QVector3D thumbWay = (open->second - reach * QVector3D::dotProduct(open->second, reach)).normalized();
                    const QVector3D knuckles = hand + reach * (0.07f * size);
                    mesh.loft({{wrist, 0.026 * size, 0.022 * size, palmSkin}, {hand, 0.032 * size, 0.021 * size, palmSkin},
                               {hand + reach * (0.035f * size), 0.041 * size, 0.02 * size, palmSkin}, {knuckles, 0.039 * size, 0.015 * size, palmSkin}},
                              thumbWay, near ? 8 : 5);
                    if (near) {
                        for (int finger = 0; finger < 4; ++finger) {
                            const float place = 1.5f - static_cast<float>(finger);   // the forefinger beside the thumb
                            const float longM = (finger == 3 ? 0.052f : finger == 1 ? 0.074f : 0.067f) * size;
                            const QVector3D root = knuckles + thumbWay * (0.0195f * place * size) - reach * (0.006f * size);
                            const QVector3D way = (reach + thumbWay * (0.13f * place)).normalized();
                            mesh.loft({{root, 0.0112 * size, 0.0115 * size, palmSkin}, {root + way * (longM * 0.85f), 0.0092 * size, 0.0092 * size, palmSkin}, {root + way * longM, 0.004 * size, 0.004 * size, palmSkin}},
                                      thumbWay, 4);
                        }
                    } else {   // too small to tell the fingers apart
                        mesh.loft({{knuckles - reach * (0.004f * size), 0.039 * size, 0.014 * size, palmSkin}, {knuckles + reach * (0.045f * size), 0.041 * size, 0.012 * size, palmSkin},
                                   {knuckles + reach * (0.07f * size), 0.022 * size, 0.007 * size, palmSkin}}, thumbWay, 5);
                    }
                    const QVector3D thumbRoot = hand + reach * (0.018f * size) + thumbWay * (0.026f * size);
                    const QVector3D thumbJoint = thumbRoot + reach * (0.03f * size) + thumbWay * (0.026f * size);
                    const QVector3D thumbTip = thumbJoint + reach * (0.032f * size) + thumbWay * (0.008f * size);
                    mesh.loft({{thumbRoot, 0.0155 * size, 0.0145 * size, palmSkin}, {thumbJoint, 0.0125 * size, 0.012 * size, palmSkin},
                               {thumbTip, 0.006 * size, 0.006 * size, palmSkin}}, reach, near ? 5 : 3);
                } else {
                    // Closed: a fist, its fingers folded over in front, round the pole of a flag.
                    const QVector3D reach = holdsFlag ? up : forearm.normalized();
                    const QVector3D front = (facing - reach * QVector3D::dotProduct(facing, reach)).normalized();
                    const QVector3D across = QVector3D::crossProduct(reach, front).normalized();
                    mesh.loft({{wrist, 0.026 * size, 0.024 * size, palmSkin}, {hand - reach * (0.03f * size), 0.034 * size, 0.032 * size, palmSkin},
                               {hand + reach * (0.012f * size), 0.041 * size, 0.036 * size, palmSkin}, {hand + reach * (0.04f * size), 0.036 * size, 0.031 * size, palmSkin},
                               {hand + reach * (0.052f * size), 0.016 * size, 0.014 * size, palmSkin}},
                              across, near ? 8 : 5);
                    if (near) {
                        for (int finger = 0; finger < 4; ++finger) {
                            // Side by side across the fist, or one over the other round a pole.
                            const float place = 1.5f - static_cast<float>(finger);
                            const QVector3D middle = holdsFlag ? hand + reach * (0.021f * place * size) + front * (0.029f * size)
                                                               : hand + across * (0.0195f * place * size) + front * (0.027f * size) + reach * (0.012f * size);
                            const QVector3D half = (holdsFlag ? across : reach) * (0.024f * size);
                            mesh.loft({{middle - half * 1.25f - front * (0.008f * size), 0.006 * size, 0.006 * size, palmSkin}, {middle - half * 0.7f, 0.0115 * size, 0.0115 * size, palmSkin},
                                       {middle + half * 0.7f, 0.0115 * size, 0.0115 * size, palmSkin}, {middle + half * 1.25f - front * (0.008f * size), 0.006 * size, 0.006 * size, palmSkin}},
                                      front, 4);
                        }
                        const QVector3D thumb = hand - reach * (0.012f * size) + front * (0.042f * size);
                        mesh.loft({{thumb - outward * (0.03f * size) - front * (0.014f * size), 0.013 * size, 0.013 * size, palmSkin}, {thumb, 0.0115 * size, 0.0115 * size, palmSkin},
                                   {thumb + outward * (0.026f * size) - front * (0.004f * size), 0.005 * size, 0.005 * size, palmSkin}}, reach, 4);
                    }
                }
                mesh.setInkWidth(inkM);
            }
        }
        if (flag && arm > 0) {
            const QVector3D top = hand + up * 0.75f;
            mesh.tube(hand, top, 0.03, 0.025, QColor(0x6a, 0x5a, 0x48), far ? 3 : 4);
            const QColor cloth = kShirts.at(pick(13, kShirts.size()));
            const float flutter = static_cast<float>(0.08 * std::sin(timeSec * 7.0 + static_cast<double>(seed)));
            const QVector3D tip = top + side * 0.55f + facing * flutter;
            const QVector3D tipLow = top - up * 0.38f + side * 0.55f + facing * flutter;
            const QVector3D low = top - up * 0.38f;
            for (const auto &[a, b, c] : {std::array<QVector3D, 3>{top, tip, tipLow}, std::array<QVector3D, 3>{top, tipLow, low},
                                          std::array<QVector3D, 3>{top, tipLow, tip}, std::array<QVector3D, 3>{top, low, tipLow}})
                mesh.flat(a, b, c, cloth);
        }
    }
}
} // namespace

double RaceView::drawnVergeReachM(double distanceM, int side) const
{
    // As the road's frames work it out from their 2 m slices near you: each
    // slice reaches no further than 0.9 of the bend's radius on its inside,
    // changing a metre a metre; its verge no further than 0.7 of it,
    // narrowing half a metre a metre, nor beyond its room.
    constexpr double kStepM = 2.0;
    constexpr double kSliceShare = 0.9;
    constexpr double kSliceChangePerM = 1.0;
    constexpr double kVergeShare = 0.7;
    constexpr double kVergeNarrowingPerM = 0.5;
    const RaceCourse &course = m_race->course();
    const double roadM = course.isLoop() ? course.lapDistanceM() : course.totalDistanceM();
    if (m_drawnVergeReach.isEmpty()) {
        const auto samples = static_cast<qsizetype>(roadM / kStepM) + 2;
        auto rightAt = [&](double at) {
            const QPointF ahead = project(std::min(at + 3.0, roadM)) - project(std::max(0.0, at - 3.0));
            const double length = std::max(1e-6, std::hypot(ahead.x(), ahead.y()));
            return QPointF(ahead.y() / length, -ahead.x() / length);
        };
        QVector<double> slice(samples * 2, 1e9);
        QVector<double> verge(samples * 2, 1e9);
        for (qsizetype sample = 0; sample < samples; ++sample) {
            const double at = sample * kStepM;
            const QPointF along = project(std::min(at + kStepM, roadM)) - project(std::max(0.0, at - kStepM));
            const double lengthSquared = along.x() * along.x() + along.y() * along.y();
            if (lengthSquared < 1e-6)
                continue;
            const QPointF turn = rightAt(at + kStepM) - rightAt(at - kStepM);
            const double rightClosingPerM = -(turn.x() * along.x() + turn.y() * along.y()) / lengthSquared;
            for (const int column : {0, 1}) {
                const double closingPerM = column == 1 ? rightClosingPerM : -rightClosingPerM;
                if (closingPerM > 1e-6) {
                    slice[sample * 2 + column] = kSliceShare / closingPerM;
                    verge[sample * 2 + column] = kVergeShare / closingPerM;
                }
            }
        }
        m_drawnVergeReach.resize(samples * 2);
        const auto sliceSpan = static_cast<qsizetype>(kRealVergeWidthM / kSliceChangePerM / kStepM);
        const auto vergeSpan = static_cast<qsizetype>((kRealVergeWidthM - kRoadHalfWidthM) / kVergeNarrowingPerM / kStepM);
        for (qsizetype sample = 0; sample < samples; ++sample)
            for (const int column : {0, 1}) {
                double reachM = vergeRoomM(sample * kStepM, column == 1 ? 1 : -1);
                for (qsizetype other = std::max<qsizetype>(0, sample - vergeSpan); other < std::min(samples, sample + vergeSpan + 1); ++other) {
                    const double apartM = static_cast<double>(std::abs(other - sample)) * kStepM;
                    reachM = std::min(reachM, verge.at(other * 2 + column) + kVergeNarrowingPerM * apartM);
                    if (std::abs(other - sample) <= sliceSpan)
                        reachM = std::min(reachM, slice.at(other * 2 + column) + kSliceChangePerM * apartM);
                }
                m_drawnVergeReach[sample * 2 + column] = reachM < kRoadHalfWidthM + 0.3 ? kRoadHalfWidthM : reachM;
            }
    }
    const double along = course.isLoop() ? std::fmod(std::max(0.0, distanceM), roadM) : std::clamp(distanceM, 0.0, roadM);
    const auto sample = std::min(static_cast<qsizetype>(std::llround(along / kStepM)), m_drawnVergeReach.size() / 2 - 1);
    return m_drawnVergeReach.at(sample * 2 + (side > 0 ? 1 : 0));
}

double RaceView::vergeRoomM(double distanceM, int side) const
{
    return vergeRoomM(distanceM, distanceM, side);
}

double RaceView::vergeRoomM(double fromM, double toM, int side) const
{
    // Built once: every 2 m of the road (finer, a road joining at an angle
    // could slip in between), how wide each verge may be before
    // it would reach over another stretch of the same road (the other leg
    // of a hairpin, a loop passing by).
    constexpr double kStepM = kVergeTableStepM;
    // Another stretch: much further along the road than in a straight line
    // (a hairpin's other leg, a loop passing by); a bend's arc is never more
    // than about a fifth longer than its chord until it turns right back.
    constexpr double kWindingShare = 1.25;
    constexpr double kWindingSlackM = 3.0;
    constexpr double kClearOfItM = kRoadHalfWidthM + 1.0;
    const RaceCourse &course = m_race->course();
    const double roadM = course.isLoop() ? course.lapDistanceM() : course.totalDistanceM();
    if (m_vergeRoom.isEmpty()) {
        const QVector<RaceCourse::Point> &points = course.points();
        QVector<QPointF> onMap;
        onMap.reserve(points.size());
        for (const RaceCourse::Point &point : points)
            onMap.append(project(std::min(point.distanceM, roadM)));
        const auto samples = static_cast<qsizetype>(roadM / kStepM) + 2;
        m_vergeRoom.resize(samples * 2);
        m_edgeOnOtherRoad.fill(kNoOtherRoad, samples * 2);
        QVector<qsizetype> nearby;
        QVector<qsizetype> close;   // every piece within reach, this stretch's own too
        for (qsizetype sample = 0; sample < samples; ++sample) {
            const double at = std::min(sample * kStepM, roadM);
            const QPointF here = project(at);
            const QPointF ahead = project(std::min(at + 3.0, roadM)) - project(std::max(0.0, at - 3.0));
            const double length = std::max(1e-6, std::hypot(ahead.x(), ahead.y()));
            const QPointF right(ahead.y() / length, -ahead.x() / length);
            nearby.clear();
            close.clear();
            for (qsizetype index = 0; index + 1 < onMap.size(); ++index) {
                // How far along the road the whole segment is from here: a
                // long one can run from behind to ahead, through here.
                auto apartBy = [&](double shiftM) {
                    const double fromM = points.at(index).distanceM + shiftM;
                    const double toM = points.at(index + 1).distanceM + shiftM;
                    return std::max({0.0, std::min(fromM, toM) - at, at - std::max(fromM, toM)});
                };
                double apart = apartBy(0.0);
                if (course.isLoop())
                    apart = std::min({apart, apartBy(roadM), apartBy(-roadM)});
                const QPointF from = onMap.at(index);
                const QPointF segment = onMap.at(index + 1) - from;
                const double lengthSq = std::max(1e-9, QPointF::dotProduct(segment, segment));
                const double share = std::clamp(QPointF::dotProduct(here - from, segment) / lengthSq, 0.0, 1.0);
                const QPointF gap = here - (from + segment * share);
                const double straightM = std::hypot(gap.x(), gap.y());
                if (straightM < 60.0 && apart > kWindingShare * straightM + kWindingSlackM)
                    nearby.append(index);
                if (straightM < kRealVergeWidthM + kClearOfItM)
                    close.append(index);
            }
            for (const int sideIndex : {0, 1}) {
                const double sign = sideIndex == 0 ? -1.0 : 1.0;
                // The edge line well inside another stretch's asphalt; one
                // ridden again the other way has its edge right on this one's.
                constexpr double kInsideItM = kRoadHalfWidthM - 0.6;
                const QPointF lineAt = here + right * (sign * (kRoadHalfWidthM - 0.15));
                for (const qsizetype index : nearby) {
                    const QPointF from = onMap.at(index);
                    const QPointF segment = onMap.at(index + 1) - from;
                    const double lengthSq = std::max(1e-9, QPointF::dotProduct(segment, segment));
                    const double share = std::clamp(QPointF::dotProduct(lineAt - from, segment) / lengthSq, 0.0, 1.0);
                    const QPointF gap = lineAt - (from + segment * share);
                    if (gap.x() * gap.x() + gap.y() * gap.y() < kInsideItM * kInsideItM) {
                        m_edgeOnOtherRoad[sample * 2 + sideIndex] = static_cast<float>(points.at(index).distanceM);
                        break;
                    }
                }
                double room = course.inTunnel(static_cast<double>(sample) * kStepM) ? kRoadHalfWidthM : kRealVergeWidthM;
                const int steps = static_cast<int>((kRealVergeWidthM - kRoadHalfWidthM) / 0.5);
                for (int step = 1; step <= steps; ++step) {
                    const double out = kRoadHalfWidthM + 0.5 * step;
                    const QPointF edge = here + right * (sign * out);
                    bool clear = true;
                    for (const qsizetype index : nearby) {
                        const QPointF from = onMap.at(index);
                        const QPointF to = onMap.at(index + 1);
                        const QPointF segment = to - from;
                        const double lengthSq = std::max(1e-9, QPointF::dotProduct(segment, segment));
                        const double share = std::clamp(QPointF::dotProduct(edge - from, segment) / lengthSq, 0.0, 1.0);
                        const QPointF gap = edge - (from + segment * share);
                        if (gap.x() * gap.x() + gap.y() * gap.y() < kClearOfItM * kClearOfItM) {
                            clear = false;
                            break;
                        }
                    }
                    // Nor where the road itself, past a sharp corner, runs
                    // clearly nearer than the stretch the verge belongs to.
                    constexpr double kNearerByM = 0.5;
                    for (qsizetype at = 0; clear && at < close.size(); ++at) {
                        const QPointF from = onMap.at(close.at(at));
                        const QPointF segment = onMap.at(close.at(at) + 1) - from;
                        const double lengthSq = std::max(1e-9, QPointF::dotProduct(segment, segment));
                        const double share = std::clamp(QPointF::dotProduct(edge - from, segment) / lengthSq, 0.0, 1.0);
                        const QPointF gap = edge - (from + segment * share);
                        const double gapM = std::hypot(gap.x(), gap.y());
                        if (gapM < kClearOfItM && gapM < out - kNearerByM)
                            clear = false;
                    }
                    if (!clear) {
                        room = std::max(kRoadHalfWidthM + 0.3, out - 1.0);
                        break;
                    }
                }
                m_vergeRoom[sample * 2 + sideIndex] = static_cast<float>(room);
            }
        }
    }
    // The narrowest sample over the stretch, and the ones either side of it,
    // so a verge never reaches over before a sample says so.
    double room = kRealVergeWidthM;
    forVergeSamples(fromM, toM, side, [&](qsizetype at) { room = std::min(room, static_cast<double>(m_vergeRoom.at(at))); });
    return room;
}

namespace {
// The rate a rower holds at that power.
double strokeRateAt(const RaceSimulation::Rider &rider)
{
    const bool pulling = rider.powerW > 0.0 && rider.speedMps > 0.3 && !rider.finishTimeSec;
    return pulling ? std::clamp(17.0 + 3.0 * rider.powerW / std::max(40.0, rider.riderKg), 18.0, 36.0) : 0.0;
}
} // namespace

CourseSound::Scene RaceView::soundScene() const
{
    const RaceCourse &course = m_race->course();
    const RaceSimulation::Rider &you = m_race->riders().constFirst();
    const double distance = std::max(0.0, you.distanceM);
    CourseSound::Scene scene;
    scene.riding = true;
    scene.onWater = course.onWater();
    scene.speedMps = you.speedMps;
    // Without a cadence sensor the legs turn with the power, as they are drawn.
    constexpr double kUsualRpm = 85.0;
    const bool sensor = m_cadenceRpm > 0 || m_cadenceReadMs > 0;
    scene.cadenceRpm = sensor ? m_cadenceRpm : you.powerW > 0.0 ? kUsualRpm : 0.0;
    if (scene.onWater) {   // in time with the oars as they are drawn
        scene.cadenceRpm = m_cadenceRpm > 0 ? m_cadenceRpm : strokeRateAt(you);
        const double strokes = m_cadenceRpm > 0 ? -m_yourPedalPhase / (2.0 * M_PI) : m_pedalPhases.value(0);
        scene.stroke = strokes - std::floor(strokes);
    }
    scene.cobbles = !scene.onWater && course.surfaceAt(distance) == RaceCourse::Surface::Cobbles ? 1.0 : 0.0;
    const RaceWeather::State weather = weatherAt(course, m_weatherChoice, distance);
    scene.rain = course.surroundings() && course.surroundings()->underSnow() ? 0.0 : weather.rain;   // snow falls without a sound
    scene.wet = weather.wet;
    scene.night = nightAt(dayLightAt(hourOfDay(m_hour)).sunElevationDeg);
    scene.nature = 0.6;
    if (const RaceScenery::Surroundings *land = course.surroundings()) {
        using RaceScenery::Cover;
        const QPointF here = project(distance);
        double green = 0.0;
        constexpr std::array<QPointF, 4> kAround{QPointF(35, 0), QPointF(-35, 0), QPointF(0, 35), QPointF(0, -35)};
        for (const QPointF &offset : kAround) {
            const Cover cover = land->coverAt(here + offset);
            const bool bare = cover == Cover::Rock || cover == Cover::Limestone || cover == Cover::Snow;
            green += bare ? 0.05 : cover == Cover::Town ? 0.4 : 1.0;
        }
        scene.nature = green / static_cast<double>(kAround.size());
    }
    hearAnimals(scene, distance);
    return scene;
}

// The nearest of each kind of animal set out along the road.
void RaceView::hearAnimals(CourseSound::Scene &scene, double distance) const
{
    using CourseSound::Animal;
    constexpr double kEarshotM = 90.0;
    const QPointF here = project(distance);
    const QPointF ahead = project(distance + 1.0) - project(distance - 1.0);
    const double aheadM = std::max(0.01, std::hypot(ahead.x(), ahead.y()));
    auto hear = [&](Animal animal, float eastM, float northM) {
        const QPointF away = QPointF(static_cast<double>(eastM), static_cast<double>(northM)) - here;
        const double awayM = std::hypot(away.x(), away.y());
        if (awayM >= kEarshotM)
            return;
        const double level = std::pow(1.0 - awayM / kEarshotM, 1.5);
        CourseSound::Near &nearest = scene.animals.at(static_cast<std::size_t>(animal));
        if (level <= nearest.level)
            return;
        constexpr double kWidest = 0.85;   // some of it always reaches the other ear
        const double right = (away.x() * ahead.y() - away.y() * ahead.x()) / aheadM;
        nearest = {level, kWidest * right / std::max(4.0, awayM)};
    };
    const RaceScenery::Surroundings *land = m_race->course().surroundings();
    const bool alpine = land && houseStyleNamed(land->houseStyle()) == HouseStyle::Alpine;
    for (const GpuAnimal &animal : std::as_const(m_gpuAnimals)) {
        const int species = static_cast<int>(animal.kind);   // cow, sheep, goat, as set out; the elk keep quiet
        if (species > 2)
            continue;
        hear(species == 0 ? Animal::Cow : species == 1 ? Animal::Sheep : Animal::Goat, animal.eastM, animal.northM);
        if (species > 0 || alpine)
            hear(species == 0 ? Animal::CowBell : Animal::SheepBell, animal.eastM, animal.northM);
    }
    constexpr std::array<int, 3> kDogWalkers{59, 73, 74};
    constexpr int kGeese = 67;
    for (const GpuProp &prop : std::as_const(m_gpuProps)) {
        const int kind = static_cast<int>(prop.kind);
        if (kind == kGeese || std::find(kDogWalkers.cbegin(), kDogWalkers.cend(), kind) != kDogWalkers.cend())
            hear(kind == kGeese ? Animal::Goose : Animal::Dog, prop.eastM, prop.northM);
    }
}

void RaceView::layVergesBackDown()
{
    const RaceCourse &course = m_race->course();
    if (!course.isUpAndBack() || m_vergeRoom.isEmpty())
        return;
    const QVector<float> roomUp = m_vergeRoom;
    const QVector<float> onOtherUp = m_edgeOnOtherRoad;
    const double roadM = course.lapDistanceM();
    const auto samples = static_cast<qsizetype>(roadM / kVergeTableStepM) + 2;
    m_vergeRoom.resize(samples * 2);
    m_edgeOnOtherRoad.resize(samples * 2);
    for (qsizetype sample = 0; sample < samples; ++sample) {
        const double at = std::min(static_cast<double>(sample) * kVergeTableStepM, roadM);
        const bool back = at > roadM / 2.0;
        const auto from = std::min(static_cast<qsizetype>(std::llround((back ? roadM - at : at) / kVergeTableStepM)), roomUp.size() / 2 - 1);
        for (const int column : {0, 1}) {
            const int columnUp = back ? 1 - column : column;   // its left is the way up's right
            m_vergeRoom[sample * 2 + column] = roomUp.at(from * 2 + columnUp);
            m_edgeOnOtherRoad[sample * 2 + column] = onOtherUp.at(from * 2 + columnUp);
        }
    }
}

template<typename Visit>
void RaceView::forVergeSamples(double fromM, double toM, int side, Visit visit) const
{
    const RaceCourse &course = m_race->course();
    const double roadM = course.isLoop() ? course.lapDistanceM() : course.totalDistanceM();
    const qsizetype lastSample = m_vergeRoom.size() / 2 - 1;
    const qsizetype column = side < 0 ? 0 : 1;
    auto sampleOf = [&](double distanceM) {
        double along = distanceM;
        if (course.isLoop())
            along = std::fmod(std::fmod(along, roadM) + roadM, roadM);
        along = std::clamp(along, 0.0, roadM);
        return std::min(static_cast<qsizetype>(along / kVergeTableStepM), lastSample - 1);
    };
    const double spanM = std::max(0.0, toM - fromM);
    const auto steps = static_cast<qsizetype>(std::ceil(spanM / kVergeTableStepM));
    for (qsizetype step = 0; step <= steps; ++step) {
        const qsizetype sample = sampleOf(std::min(toM, fromM + static_cast<double>(step) * kVergeTableStepM));
        visit(sample * 2 + column);
        visit((sample + 1) * 2 + column);
    }
}

bool RaceView::edgeLineOnOtherRoad(double fromM, double toM, int side, double drawnFromM, double drawnToM) const
{
    vergeRoomM(fromM, side);
    const RaceCourse &course = m_race->course();
    const double lapM = course.lapDistanceM();
    auto drawn = [&](double otherM) {
        const double lapStartM = course.isLoop() ? std::floor(drawnFromM / lapM) * lapM : 0.0;
        for (const double atM : {otherM, course.isUpAndBack() ? lapM - otherM : otherM})
            for (const double lapAtM : {lapStartM + atM, lapStartM + lapM + atM})
                if (lapAtM >= drawnFromM && lapAtM <= drawnToM)
                    return true;
        return false;
    };
    bool onOther = false;
    forVergeSamples(fromM, toM, side, [&](qsizetype at) {
        const float otherM = m_edgeOnOtherRoad.at(at);
        onOther = onOther || (otherM >= 0.0f && (drawnFromM < -1e11 || drawn(static_cast<double>(otherM))));
    });
    return onOther;
}

const QVector<RaceView::GpuShapeVertex> &RaceView::gpuLandmarks() const
{
    if (m_gpuLandmarksBuilt)
        return m_gpuLandmarks;
    m_gpuLandmarksBuilt = true;
    const RaceScenery::Surroundings *land = m_race->course().surroundings();
    if (!land)
        return m_gpuLandmarks;
    // The road sampled every 10 m, to find where it passes nearest each landmark.
    const RaceCourse &course = m_race->course();
    const double roadM = course.isLoop() ? course.lapDistanceM() : course.totalDistanceM();
    QVector<QPointF> road;
    const auto samples = static_cast<qsizetype>(roadM / 10.0);
    for (qsizetype sample = 0; sample <= samples; ++sample)
        road.append(project(10.0 * static_cast<double>(sample)));
    m_landmarkRoadAhead.clear();
    m_landmarkRoadAt.clear();
    m_landmarkRoomM.clear();
    m_landmarkFront.clear();
    for (const RaceScenery::Surroundings::Landmark &mark : land->landmarks()) {
        qsizetype nearest = 0;
        double nearestM = std::numeric_limits<double>::max();
        for (qsizetype index = 0; index < road.size(); ++index) {
            const QPointF offset = road.at(index) - mark.position;
            const double squared = QPointF::dotProduct(offset, offset);
            if (squared < nearestM) {
                nearestM = squared;
                nearest = index;
            }
        }
        const QPointF ahead = road.size() > 1 ? road.at(std::min(nearest + 1, road.size() - 1)) - road.at(std::max<qsizetype>(nearest - 1, 0))
                                              : QPointF(0, 1);
        const double length = std::hypot(ahead.x(), ahead.y());
        m_landmarkRoadAhead.append(length > 0.0 ? ahead / length : QPointF(0, 1));
        m_landmarkRoadAt.append(10.0 * static_cast<double>(nearest));
        // A place's name sign fits between the road's edge and the houses beside it.
        double roomM = 0.0;
        if (mark.kind == QLatin1String("placesign")) {
            const QPointF right = QPointF(m_landmarkRoadAhead.constLast().y(), -m_landmarkRoadAhead.constLast().x());
            constexpr double kWidestSignM = 8.0;
            constexpr double kOffTheWallM = 0.2;
            while (roomM < kWidestSignM && !land->nearBuilding(road.at(nearest) + right * (kRoadHalfWidthM + roomM), kOffTheWallM))
                roomM += 0.1;
        }
        m_landmarkRoomM.append(roomM);
        m_landmarkFront.append(QPointF(0, -1));
        const QVector<GpuShapes::Vertex> shape = GpuShapes::landmark(mark.kind, mark.heightM);
        if (shape.isEmpty())
            continue;
        // Its front (+z) turned to the road; across it, the right of someone
        // facing it. One modelled on its real bearing keeps it: +z south.
        const bool keepsBearing = mark.kind == QLatin1String("bowbridge") || mark.kind == QLatin1String("castle");
        QPointF front = road.isEmpty() || keepsBearing ? QPointF(0, -1) : road.at(nearest) - mark.position;
        if (const std::optional<double> bearingDeg = mark.bearingDeg) {
            const double bearing = qDegreesToRadians(*bearingDeg);
            front = QPointF(std::cos(bearing), -std::sin(bearing));
        }
        const double frontLength = std::hypot(front.x(), front.y());
        front = frontLength > 0.5 ? front / frontLength : QPointF(0, -1);
        m_landmarkFront.last() = front;
        const QPointF side(-front.y(), front.x());
        auto onMap = [&](const GpuShapes::Vertex &vertex) { return mark.position + side * vertex.x + front * vertex.z; };
        // Walls that run on below its foot (its footing), and walls that
        // start at its foot (and undersides there), go down into the lowest
        // ground under them, wherever it stands on a slope. What faces up (a
        // terrace stepped down a cliff) keeps its height.
        constexpr float kAtFootM = 0.05f;
        QVector<bool> sinks(shape.size(), false);
        double lowestM = mark.baseM;
        for (qsizetype index = 0; index + 2 < shape.size(); index += 3) {
            for (int corner = 0; corner < 3; ++corner)
                sinks[index + corner] = shape.at(index + corner).ny < 0.5f && shape.at(index + corner).y < kAtFootM;
            for (int corner = 0; corner < 3; ++corner) {
                const qsizetype a = index + corner;
                const qsizetype b = index + (corner + 1) % 3;
                if (!sinks.at(a))
                    continue;
                const QPointF from = onMap(shape.at(a));
                lowestM = std::min(lowestM, land->heightAt(from));
                if (!sinks.at(b))
                    continue;
                const QPointF to = onMap(shape.at(b));
                constexpr double kAlongWallStepM = 0.5;
                const int steps = static_cast<int>(std::ceil(std::hypot(to.x() - from.x(), to.y() - from.y()) / kAlongWallStepM));
                for (int step = 1; step < steps; ++step)
                    lowestM = std::min(lowestM, land->heightAt(from + (to - from) * (static_cast<double>(step) / steps)));
            }
        }
        constexpr double kBelowLowestM = 0.5;
        const auto footingM = static_cast<float>((lowestM - mark.baseM) * kElevationScale - kBelowLowestM);
        for (qsizetype index = 0; index < shape.size(); ++index) {
            const GpuShapes::Vertex &vertex = shape.at(index);
            const QPointF at = onMap(vertex);
            const QPointF normal = side * vertex.nx + front * vertex.nz;
            const float upM = sinks.at(index) ? std::min(vertex.y, footingM) : vertex.y;
            m_gpuLandmarks.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(mark.baseM),
                                   upM, static_cast<float>(normal.x()), vertex.ny, static_cast<float>(-normal.y()),
                                   vertex.rgba});
        }
    }
    if (houseStyleNamed(land->houseStyle()) == HouseStyle::Alpine)
        hangBunting(roadM);
    layTrail();
    return m_gpuLandmarks;
}

// The skiers' trail: a long loop beside the road, back through the wood. Its points are a stride or two apart.
// Horse carriages have none: they share the drive with you.
void RaceView::layTrail() const
{
    m_trail.clear();
    const RaceScenery::Surroundings &land = *m_race->course().surroundings();
    const QVector<RaceScenery::Surroundings::Landmark> &marks = land.landmarks();
    m_carriages = std::any_of(marks.cbegin(), marks.cend(), [](const auto &each) { return each.kind == QLatin1String("carriages"); });
    m_trailPartyKind = m_carriages ? 91 : 88;
    const auto mark = std::find_if(marks.cbegin(), marks.cend(), [](const auto &each) { return each.kind == QLatin1String("skitrail"); });
    if (mark == marks.cend())
        return;
    const auto index = mark - marks.cbegin();
    const double middleM = m_landmarkRoadAt.at(index);
    const QPointF ahead = m_landmarkRoadAhead.at(index);
    const double side = QPointF::dotProduct(mark->position - project(middleM), QPointF(ahead.y(), -ahead.x())) < 0.0 ? -1.0 : 1.0;
    constexpr double kNearM = 14.0;   // from the road's middle to the trail's, past the verge
    constexpr double kBendM = 15.0;
    constexpr double kHalfM = 210.0;
    constexpr double kStepM = 2.5;
    auto place = [&](double alongM, double outM) {
        const double at = middleM + alongM;
        const QPointF way = project(at + 25.0) - project(at - 25.0);   // smoothed: a trail does not take the road's every kink
        const double length = std::max(0.01, std::hypot(way.x(), way.y()));
        m_trail.append(project(at) + QPointF(way.y(), -way.x()) / length * (side * outM));
    };
    const int straights = static_cast<int>(2.0 * kHalfM / kStepM);
    const int bends = static_cast<int>(M_PI * kBendM / kStepM);
    for (int step = 0; step < straights; ++step)
        place(-kHalfM + step * kStepM, kNearM);
    for (int step = 0; step < bends; ++step)
        place(kHalfM + kBendM * std::sin(M_PI * step / bends), kNearM + kBendM * (1.0 - std::cos(M_PI * step / bends)));
    for (int step = 0; step < straights; ++step)
        place(kHalfM - step * kStepM, kNearM + 2.0 * kBendM);
    for (int step = 0; step < bends; ++step)
        place(-kHalfM - kBendM * std::sin(M_PI * step / bends), kNearM + kBendM * (1.0 + std::cos(M_PI * step / bends)));
    m_trailBox = QPolygonF(m_trail).boundingRect();
    // Snow groomed and combed, with a pair of tracks set in it.
    struct Band {
        double fromM, toM;
        QColor paint;
    };
    const QColor combed(0xc6, 0xd3, 0xea), ridge(0xdc, 0xe4, 0xf2), track(0x84, 0x9a, 0xc6);
    QVector<Band> bands;
    constexpr double kGrooveM = 0.13;       // either side of the middle, as far apart as the skis
    constexpr double kGrooveHalfM = 0.06;
    constexpr double kBesideM = 0.5;        // smooth snow by the tracks, then the combed
    bands.append({-kTrailHalfWidthM, -kBesideM, combed});
    bands.append({-kBesideM, -kGrooveM - kGrooveHalfM, ridge});
    bands.append({-kGrooveM - kGrooveHalfM, -kGrooveM + kGrooveHalfM, track});
    bands.append({-kGrooveM + kGrooveHalfM, kGrooveM - kGrooveHalfM, ridge});
    bands.append({kGrooveM - kGrooveHalfM, kGrooveM + kGrooveHalfM, track});
    bands.append({kGrooveM + kGrooveHalfM, kBesideM, ridge});
    bands.append({kBesideM, kTrailHalfWidthM, combed});
    const qsizetype count = m_trail.size();
    auto corner = [&](qsizetype at, double acrossM, const QColor &paint) {
        const QPointF way = m_trail.at((at + 1) % count) - m_trail.at((at + count - 1) % count);
        const double length = std::max(0.01, std::hypot(way.x(), way.y()));
        const QPointF map = m_trail.at(at % count) + QPointF(way.y(), -way.x()) / length * acrossM;
        m_gpuLandmarks.append({static_cast<float>(map.x()), static_cast<float>(map.y()), static_cast<float>(land.heightAt(map)),
                               kTrailUpM, 0.0f, 1.0f, 0.0f, packColour(paint)});
    };
    for (qsizetype at = 0; at < count; ++at)
        for (const Band &band : std::as_const(bands)) {
            corner(at, band.fromM, band.paint);
            corner(at, band.toM, band.paint);
            corner(at + 1, band.toM, band.paint);
            corner(at, band.fromM, band.paint);
            corner(at + 1, band.toM, band.paint);
            corner(at + 1, band.fromM, band.paint);
        }
}

bool RaceView::onTrail(const QPointF &map, double clearM) const
{
    const double reachM = kTrailHalfWidthM + clearM;
    if (m_trail.isEmpty() || !m_trailBox.adjusted(-reachM, -reachM, reachM, reachM).contains(map))
        return false;
    return std::any_of(m_trail.cbegin(), m_trail.cend(), [&](const QPointF &at) { return QLineF(at, map).length() < reachM; });
}

QVector<QPointF> RaceView::trailPartyPath() const
{
    if (!m_carriages)
        return m_trail;
    constexpr double kStepM = 50.0;
    QVector<QPointF> path;
    const int steps = static_cast<int>(m_race->course().lapDistanceM() / kStepM);
    for (int step = 0; step <= steps; ++step)
        path.append(project(step * kStepM));
    return path;
}

namespace {
constexpr double kCarriageMps = 3.2;       // prop.vert turns the wheels to it
constexpr double kCarriageLateralM = 2.65;  // at the road's right edge
constexpr int kCarriages = 3;
}

double RaceView::carriageAtM(int carriage) const
{
    const double lapM = m_race->course().lapDistanceM();
    return std::fmod(lapM * (m_trailStart + static_cast<double>(carriage) / kCarriages) + kCarriageMps * sceneSec(), lapM);
}

// Everyone moves over by their share of the room it takes, so a bunch closes up and nobody rides into anybody.
double RaceView::pastCarriages(double distanceM, double lateralM) const
{
    if (!m_carriages)
        return lateralM;
    constexpr double kLeftM = -RaceSimulation::kRoadHalfWidthM;
    constexpr double kClearOfItM = 1.25;
    const auto smooth = [](double value, double start, double end) {
        const double share = std::clamp((value - start) / (end - start), 0.0, 1.0);
        return share * share * (3.0 - 2.0 * share);
    };
    const double lapM = m_race->course().lapDistanceM();
    double near = 0.0;
    for (int carriage = 0; carriage < kCarriages; ++carriage) {
        const double aheadM = std::remainder(carriageAtM(carriage) - distanceM, lapM);
        near = std::max(near, aheadM >= 0.0 ? 1.0 - smooth(aheadM, 12.0, 45.0) : 1.0 - smooth(-aheadM, 5.0, 25.0));
    }
    const double roomM = (kClearOfItM - kLeftM) / (2.0 * RaceSimulation::kRoadHalfWidthM);
    return lateralM + near * ((lateralM - kLeftM) * roomM + kLeftM - lateralM);
}

// Two parties on the skiers' trail, well apart: some laps you meet them, some they are off in the wood.
// The carriages go round the drive, the way you ride.
QVector<RaceView::GpuProp> RaceView::trailPartiesNow() const
{
    QVector<GpuProp> parties;
    if (m_carriages) {
        const RaceCourse &course = m_race->course();
        constexpr double kHalfM = 2.4;
        for (int carriage = 0; carriage < kCarriages; ++carriage) {
            const double at = carriageAtM(carriage) + course.lapDistanceM();   // never before the start line
            const QPointF way = project(at + 3.0 * kHalfM) - project(at - 3.0 * kHalfM);
            const double length = std::max(0.01, std::hypot(way.x(), way.y()));
            const QPointF map = project(at) + QPointF(way.y(), -way.x()) / length * kCarriageLateralM;
            const double turns = std::atan2(-way.y(), way.x()) / (2.0 * M_PI);
            const double behindM = course.elevationAt(at - kHalfM), aheadM = course.elevationAt(at + kHalfM);
            parties.append({static_cast<float>(map.x()), static_cast<float>(map.y()), static_cast<float>((behindM + aheadM) / 2.0),
                            static_cast<float>(m_trailPartyKind + 0.01 + 0.44 * (turns < 0.0 ? turns + 1.0 : turns)),
                            static_cast<float>((aheadM - behindM) / (2.0 * kHalfM))});
        }
        return parties;
    }
    const RaceScenery::Surroundings *land = m_race->course().surroundings();
    if (m_trail.isEmpty() || !land)
        return parties;
    const qsizetype count = m_trail.size();
    double loopM = 0.0;
    QVector<double> alongM{0.0};
    for (qsizetype at = 0; at < count; ++at) {
        loopM += QLineF(m_trail.at(at), m_trail.at((at + 1) % count)).length();
        alongM.append(loopM);
    }
    auto pointAt = [&](double distanceM) {
        const double wrapped = std::fmod(std::fmod(distanceM, loopM) + loopM, loopM);
        const auto after = std::upper_bound(alongM.cbegin() + 1, alongM.cend() - 1, wrapped);
        const qsizetype from = after - alongM.cbegin() - 1;
        const double share = (wrapped - alongM.at(from)) / std::max(0.01, alongM.at(from + 1) - alongM.at(from));
        return m_trail.at(from) + (m_trail.at((from + 1) % count) - m_trail.at(from)) * share;
    };
    constexpr double partyMps = 3.4;
    constexpr double partyHalfM = 4.7;
    for (const double share : {0.0, 0.34}) {
        const double middleM = loopM * (m_trailStart + share) + partyMps * sceneSec();
        const QPointF ahead = pointAt(middleM + partyHalfM);
        const QPointF behind = pointAt(middleM - partyHalfM);
        const QPointF middle = (ahead + behind + 2.0 * pointAt(middleM)) / 4.0;
        const QPointF way = ahead - behind;
        const double turns = std::atan2(-way.y(), way.x()) / (2.0 * M_PI);
        parties.append({static_cast<float>(middle.x()), static_cast<float>(middle.y()),
                        static_cast<float>((land->heightAt(ahead) + land->heightAt(behind)) / 2.0),
                        static_cast<float>(m_trailPartyKind + 0.01 + 0.44 * (turns < 0.0 ? turns + 1.0 : turns)),
                        static_cast<float>((land->heightAt(ahead) - land->heightAt(behind)) / std::max(1.0, std::hypot(way.x(), way.y())))});
    }
    return parties;
}

// What moves on them, and the rails: the landmarks themselves stand still.
void RaceView::setRacecourseAndMill() const
{
    using Track = RaceScenery::Surroundings;
    gpuLandmarks();   // which way each faces
    const Track &land = *m_race->course().surroundings();
    auto put = [this](const QPointF &at, double groundM, int kind, const QPointF &along) {
        // As prop.vert reads it: the way its own x runs, in the fraction.
        const double turns = std::atan2(-along.y(), along.x()) / (2.0 * M_PI);
        m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(groundM),
                           static_cast<float>(kind + 0.01 + 0.44 * (turns < 0.0 ? turns + 1.0 : turns))});
    };
    for (qsizetype index = 0; index < land.landmarks().size(); ++index) {
        const Track::Landmark &mark = land.landmarks().at(index);
        if (mark.kind == QLatin1String("windmill") && index < m_landmarkFront.size())
            put(mark.position, mark.baseM, 86, {-m_landmarkFront.at(index).y(), m_landmarkFront.at(index).x()});
        const bool formentor = mark.kind == QLatin1String("formentorlight");
        if ((formentor || mark.kind == QLatin1String("lighthouse")) && index < m_landmarkFront.size()) {
            // Its lantern (GpuShapes' formentorLight(), lighthouse()) and the two beams that turn about it.
            const QPointF front = m_landmarkFront.at(index);
            const auto lanternM = static_cast<float>(formentor ? mark.heightM + 1.0 : 6.1 + 0.62 * mark.heightM);
            const QPointF at = mark.position + (formentor ? front * -1.6 : front * 2.6 + QPointF(-front.y(), front.x()) * 3.2);
            for (const float light : {102.0f, 103.0f, 103.5f})
                m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(mark.baseM), light, lanternM});
        }
        if (mark.kind == QLatin1String("lodge") && index < m_landmarkFront.size()) {
            const QPointF front = m_landmarkFront.at(index);
            const QPointF side(-front.y(), front.x());
            constexpr QPointF kLodgeChimney(7.0, -1.6);   // GpuShapes' lodge()
            constexpr float kLodgeChimneyM = 12.8f;
            put(mark.position + side * kLodgeChimney.x() + front * kLodgeChimney.y(), mark.baseM, 87, side);
            m_gpuProps.last().riseM = kLodgeChimneyM;
            put(mark.position, mark.baseM, 90, side);
        }
        if (mark.kind == QLatin1String("avenue") && mark.bearingDeg) {
            const double bearing = qDegreesToRadians(*mark.bearingDeg);
            const QPointF along(std::sin(bearing), std::cos(bearing));
            constexpr double kHalfM = Track::kAvenueHalfLengthM - 5.0;
            const double behindM = land.heightAt(mark.position - along * kHalfM);
            const double aheadM = land.heightAt(mark.position + along * kHalfM);
            put(mark.position, (behindM + aheadM) / 2.0, 92, along);
            m_gpuProps.last().riseM = static_cast<float>((aheadM - behindM) / (2.0 * kHalfM));
        }
        if (mark.kind != QLatin1String("racetrack") || !mark.bearingDeg)
            continue;
        const double bearing = qDegreesToRadians(*mark.bearingDeg);
        const QPointF along(std::sin(bearing), std::cos(bearing));
        const QPointF right(along.y(), -along.x());
        put(mark.position, land.heightAt(mark.position), 82, along);
        constexpr double kRailM = 6.0;
        for (const double railM : {Track::kTrackBendM - Track::kTrackHalfWidthM, Track::kTrackBendM + Track::kTrackHalfWidthM}) {
            constexpr int kStraightLengths = static_cast<int>(2.0 * Track::kTrackHalfStraightM / kRailM);
            for (int length = 0; length < kStraightLengths; ++length)
                for (const double side : {-1.0, 1.0}) {
                    const QPointF at = mark.position + along * ((length + 0.5) * kRailM - Track::kTrackHalfStraightM) + right * (side * railM);
                    put(at, land.heightAt(at), 83, along * side);
                }
            const int lengths = static_cast<int>(std::ceil(M_PI * railM / kRailM));
            for (int length = 0; length < lengths; ++length)
                for (const double end : {-1.0, 1.0}) {
                    const double angle = (length + 0.5) * M_PI / lengths;
                    const QPointF out = (along * std::sin(angle) + right * std::cos(angle)) * end;
                    const QPointF at = mark.position + along * (end * Track::kTrackHalfStraightM) + out * railM;
                    put(at, land.heightAt(at), 83, {-out.y(), out.x()});
                }
        }
    }
}

// Race day in the villages: strings of pennants from house to house over the road.
void RaceView::hangBunting(double roadM) const
{
    const RaceCourse &course = m_race->course();
    const RaceScenery::Surroundings &land = *course.surroundings();
    constexpr double kEveryM = 28.0;
    constexpr double kReachM = 16.0;
    constexpr double kLowestM = 4.6;    // over a rider and the camera behind
    constexpr double kHangsM = 0.9;
    static const std::array<QColor, 4> kPennants{QColor(0xd8, 0x2c, 0x2c), QColor(0xf4, 0xf1, 0xe8), QColor(0xf2, 0xc2, 0x2e),
                                                 QColor(0x2c, 0x5f, 0xa8)};
    // The house at \a point, if it is tall enough to tie a string to, and how high over the road that is.
    auto anchorAt = [&](const QPointF &point, double roadElevationM) -> std::optional<double> {
        for (const RaceScenery::Surroundings::Building &building : land.buildings()) {
            if (std::abs(point.x() - building.centre.x()) > 60.0 || std::abs(point.y() - building.centre.y()) > 60.0
                || !QPolygonF(building.footprint).containsPoint(point, Qt::OddEvenFill))
                continue;
            const double eaveM = (building.baseM - roadElevationM) * kElevationScale + building.heightM;
            constexpr double kUnderEaveM = 0.6;
            constexpr double kHighestM = 7.5;
            const double tiedM = std::min(eaveM - kUnderEaveM, kHighestM);
            return tiedM >= kLowestM + kHangsM ? std::optional(tiedM) : std::nullopt;
        }
        return std::nullopt;
    };
    const int strings = static_cast<int>(roadM / kEveryM);
    for (int string = 1; string < strings; ++string) {
        const double distance = string * kEveryM;
        const QPointF centre = project(distance);
        const QPointF way = project(distance + 2.0) - project(distance - 2.0);
        const double length = std::hypot(way.x(), way.y());
        if (length < 0.01)
            continue;
        const QPointF right(way.y() / length, -way.x() / length);
        const double roadElevationM = course.elevationAt(distance);
        std::array<std::optional<double>, 2> tiedM;
        std::array<double, 2> outM{};
        for (std::size_t end = 0; end < 2; ++end) {
            const double side = end == 0 ? -1.0 : 1.0;
            constexpr double kStepM = 0.25;
            constexpr int kSteps = static_cast<int>((kReachM - kRoadHalfWidthM) / kStepM);
            for (int step = 0; step < kSteps && !tiedM.at(end); ++step) {
                const double out = kRoadHalfWidthM + step * kStepM;
                if (land.nearBuilding(centre + right * (side * out), 0.0)) {
                    tiedM.at(end) = anchorAt(centre + right * (side * (out + 0.1)), roadElevationM);
                    outM.at(end) = side * out;
                    if (!tiedM.at(end))
                        break;
                }
            }
        }
        if (!tiedM.at(0) || !tiedM.at(1))
            continue;
        const double spanM = outM.at(1) - outM.at(0);
        auto stringAt = [&](double share) {
            const double upM = *tiedM.at(0) + (*tiedM.at(1) - *tiedM.at(0)) * share - kHangsM * 4.0 * share * (1.0 - share);
            return std::pair(centre + right * (outM.at(0) + spanM * share), upM);
        };
        const QVector3D normal(static_cast<float>(way.x() / length), 0.0f, static_cast<float>(-way.y() / length));
        auto corner = [&](const QPointF &at, double upM, const QColor &colour) {
            m_gpuLandmarks.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(roadElevationM),
                                   static_cast<float>(upM), normal.x(), normal.y(), normal.z(), packColour(colour)});
        };
        constexpr double kPennantEveryM = 0.62;
        constexpr double kPennantDeepM = 0.52;
        constexpr double kCordM = 0.035;
        const int pennants = static_cast<int>(spanM / kPennantEveryM);
        const auto firstColour = static_cast<int>(scatter(qRound64(distance), 141) * 4.0);
        for (int pennant = 0; pennant < pennants; ++pennant) {
            const auto [from, fromM] = stringAt(static_cast<double>(pennant) / pennants);
            const auto [to, toM] = stringAt(static_cast<double>(pennant + 1) / pennants);
            const QColor cord(0x3a, 0x38, 0x36);
            corner(from, fromM, cord);
            corner(to, toM, cord);
            corner(to, toM + kCordM, cord);
            corner(from, fromM, cord);
            corner(to, toM + kCordM, cord);
            corner(from, fromM + kCordM, cord);
            const QColor &cloth = kPennants.at(static_cast<std::size_t>((pennant + firstColour) % 4));
            const QPointF step = to - from;
            // Each its own tilt, as the wind catches it.
            const double blown = (scatter(qRound64(distance) * 97 + pennant, 142) - 0.5) * 0.3;
            corner(from + step * 0.1, fromM + (toM - fromM) * 0.1, cloth);
            corner(from + step * 0.9, fromM + (toM - fromM) * 0.9, cloth);
            corner(from + step * (0.5 + blown) + way / length * blown, (fromM + toM) / 2.0 - kPennantDeepM, cloth);
        }
    }
}

const QVector<RaceView::GpuBuildingVertex> &RaceView::gpuBuildings() const
{
    if (m_gpuBuildingsBuilt)
        return m_gpuBuildings;
    m_gpuBuildingsBuilt = true;
    const RaceScenery::Surroundings *land = m_race->course().surroundings();
    if (!land)
        return m_gpuBuildings;
    const HouseStyle style = houseStyleNamed(land->houseStyle());
    const bool shuttered = isRiviera(style) || style == HouseStyle::Provence;
    const double houseBelowM = shuttered ? 22.0 : 13.0;
    constexpr double kFloorM = 3.4;
    // The houses you ride past: only these get what is too small to see from afar.
    constexpr double kNearRoadCellM = 30.0;
    auto nearRoadCell = [](const QPointF &at) {
        return QPoint(static_cast<int>(std::floor(at.x() / kNearRoadCellM)), static_cast<int>(std::floor(at.y() / kNearRoadCellM)));
    };
    QSet<QPoint> besideRoad;
    for (const QPointF &at : std::as_const(m_projected))
        for (int east = -2; east <= 2; ++east)
            for (int north = -2; north <= 2; ++north)
                besideRoad.insert(nearRoadCell(at) + QPoint(east, north));
    QHash<int, double> houseAreaM2;
    for (const RaceScenery::Surroundings::Building &building : land->buildings())
        houseAreaM2[building.house] += building.areaM2();
    for (const RaceScenery::Surroundings::Building &building : land->buildings()) {
        const QVector<QPointF> &footprint = building.footprint;
        const qsizetype count = footprint.size();
        if (count < 3 || land->replacedByLandmark(building))
            continue;
        const double heightM = building.heightM;
        const double wallHeightM = heightM + 1.0;
        // On a slope the walls go down into the lowest ground under the building, so none hangs in the air.
        const double belowM = std::min(0.0, (building.footM - building.baseM) * kElevationScale) - 0.3;
        // A works or a warehouse, not a house a hundred metres long.
        constexpr double kHallFromM2 = 1200.0;
        const bool hall = style == HouseStyle::Flemish && heightM - building.cellarM * kElevationScale < houseBelowM
            && houseAreaM2.value(building.house) >= kHallFromM2;
        const bool roadside = besideRoad.contains(nearRoadCell(building.centre));
        const QColor cladding = roadside ? QColor(0x94, 0x58, 0x4a) : building.house % 2 == 0 ? QColor(0xb4, 0xba, 0xbe) : QColor(0xc6, 0xc0, 0xb2);
        const QColor wall = hall ? cladding : paintedWall(building, style);
        const QColor roof = hall ? QColor(0x7c, 0x80, 0x84) : QColor::fromRgb(building.roofRgb);
        const int floors = std::min(120, static_cast<int>((heightM - 0.8) / kFloorM));
        const bool rowHouse = (style == HouseStyle::NewYork || style == HouseStyle::Montreal) && heightM < 30.0;
        const int pick = static_cast<int>((wall.rgb() >> 3) % 3);
        // In the Alps: a timber upper storey over the plaster, painted
        // shutters, geraniums, and eaves that keep the snow off it all.
        const bool chalet = style == HouseStyle::Alpine && !hall && heightM < houseBelowM;
        const bool dressed = chalet && roadside;
        const bool flemishHouse = style == HouseStyle::Flemish && !hall && heightM < houseBelowM;
        const auto houseRoll = [&](int salt) { return scatter(building.house, salt); };
        const bool timbered = chalet && building.pitched && floors >= 2 && houseRoll(121) < 0.6;
        const double timberFromM = timbered ? (floors - 1) * kFloorM + 1.6 : wallHeightM;
        static const std::array<QColor, 4> kTimbers{QColor(0x8a, 0x5c, 0x38), QColor(0x70, 0x48, 0x2c), QColor(0x9c, 0x72, 0x48),
                                                    QColor(0x7c, 0x64, 0x50)};
        const QColor timber = kTimbers.at(static_cast<std::size_t>(houseRoll(122) * 4.0));
        static const std::array<QColor, 5> kChaletShutters{QColor(0xa2, 0x34, 0x2c), QColor(0x3a, 0x66, 0x44), QColor(0x7a, 0x4e, 0x30),
                                                           QColor(0x4a, 0x70, 0x90), QColor(0xc8, 0x8a, 0x3c)};
        const int petals = static_cast<int>(houseRoll(123) * 4.0);
        const bool flowery = (dressed && houseRoll(124) < 0.7) || (flemishHouse && roadside && houseRoll(124) < 0.3);
        // In Flanders the whitewashed houses have shutters, and some of the
        // brick ones; the others at least a painted door.
        const bool whitewashed = flemishHouse && wall.lightnessF() >= 0.72F;
        const bool flemishShutters = flemishHouse && houseRoll(136) < (whitewashed ? 0.75 : 0.22);
        static const std::array<QColor, 6> kFlemishPaints{QColor(0x2e, 0x5c, 0x42), QColor(0x32, 0x50, 0x70), QColor(0x8c, 0x30, 0x2c),
                                                          QColor(0x44, 0x46, 0x48), QColor(0x5c, 0x80, 0x78), QColor(0x6a, 0x48, 0x30)};
        const QColor flemishPaint = kFlemishPaints.at(static_cast<std::size_t>(houseRoll(137) * 6.0));
        QPointF nearestRoad;
        if (flemishHouse && roadside)
            for (qsizetype point = 1; point < m_projected.size(); ++point) {
                const QPointF start = m_projected.at(point - 1);
                const QPointF along = m_projected.at(point) - start;
                const double lengthM2 = std::max(1e-6, QPointF::dotProduct(along, along));
                const QPointF at = start + along * std::clamp(QPointF::dotProduct(building.centre - start, along) / lengthM2, 0.0, 1.0);
                if (point == 1 || QLineF(at, building.centre).length() < QLineF(nearestRoad, building.centre).length())
                    nearestRoad = at;
            }
        const double roofM = std::clamp(0.3 * std::sqrt(building.areaM2()), 1.5, 7.0);   // about a third as high as the building is wide
        // The old gables of Flanders: steps of brick over the front, the roof's ridge running back from behind them.
        constexpr int kGableSteps = 5;
        constexpr double kRidgeSteps = 4.5;   // the ridge's height, under the top step
        QHash<qsizetype, double> gableStepM;  // by wall
        // A house's whole front, square to its sides and with the roof's top behind its middle.
        const auto gabled = [&](qsizetype wallAt, double wallM) {
            if (!building.pitched || wallM < 4.5 || wallM > 11.5 || houseRoll(138) >= 0.45 || wallM < 0.6 * std::sqrt(building.areaM2()))
                return false;
            const QPointF start = footprint.at(wallAt), end = footprint.at((wallAt + 1) % count);
            const QPointF along = (end - start) / wallM;
            const auto square = [&along](const QPointF &side) { return std::abs(QPointF::dotProduct(side, along)) < 0.5 * std::hypot(side.x(), side.y()); };
            const double topAt = QPointF::dotProduct(building.centre - start, along) / wallM;
            return square(start - footprint.at((wallAt + count - 1) % count)) && square(footprint.at((wallAt + 2) % count) - end) && std::abs(topAt - 0.5) < 0.2;
        };
        const QColor shutter = chalet ? kChaletShutters.at(static_cast<std::size_t>(houseRoll(125) * 5.0))
            : style == HouseStyle::Mallorca   // the island's green louvres
            ? std::array<QColor, 3>{QColor(0x2f, 0x5e, 0x40), QColor(0x3a, 0x6b, 0x48), QColor(0x4a, 0x6a, 0x3c)}.at(pick)
            : style == HouseStyle::Riviera
            ? std::array<QColor, 3>{QColor(0x3e, 0x6a, 0x44), QColor(0x3f, 0x66, 0x7e), QColor(0x7a, 0x5a, 0x3a)}.at(pick)
            : std::array<QColor, 3>{QColor(0x6e, 0x8e, 0x9c), QColor(0x86, 0x96, 0x68), QColor(0xb4, 0xa4, 0x86)}.at(pick);
        constexpr quint32 kDoorOnly = 0x60000000u;   // the shader: paint for the door, no shutters
        const quint32 shutterRgba = shuttered || chalet ? packColour(shutter)
            : flemishShutters                           ? packColour(flemishPaint)
            : flemishHouse                              ? (packColour(flemishPaint) & 0x00ffffffu) | kDoorOnly
                                                        : 0u;
        // The cornice slot also says (plus 2) that a shop takes this stretch's ground floor, and (plus 16 each) the storeys over it on a slope.
        int shopBelow = 0;
        bool planks = false;
        double fullHeightM = wallHeightM;   // the shader inks the eaves there
        // Flanders builds in brick, but for the whitewashed houses and the works out of the way.
        const bool brick = (style == HouseStyle::Flemish && (!hall || roadside) && wall.lightnessF() < 0.72F) || inFieldstone(building);
        auto corner = [&](const QPointF &at, quint32 rgba, double alongM, double upM, double wallM, double windows,
                          int wallFloors, double roofSlopeM, quint32 normalRgba) {
            const float cornice = (rowHouse ? 1.0f : 0.0f) + (shopBelow > 0 ? 2.0f + 16.0f * static_cast<float>(shopBelow - 1) : 0.0f) + (brick ? 4.0f : 0.0f)
                + (planks ? 8.0f : 0.0f);
            m_gpuBuildings.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(building.baseM),
                                   rgba, static_cast<float>(alongM), static_cast<float>(upM), static_cast<float>(wallM),
                                   static_cast<float>(windows), static_cast<float>(wallFloors), static_cast<float>(roofSlopeM),
                                   cornice, static_cast<float>(fullHeightM), shutterRgba, normalRgba});
        };
        for (qsizetype index = 0; index < count; ++index) {
            if (building.wallHidden(index))
                continue;
            const QPointF &from = footprint.at(index);
            const QPointF &to = footprint.at((index + 1) % count);
            const QPointF edge = to - from;
            const double wallM = std::hypot(edge.x(), edge.y());
            if (wallM < 0.01)
                continue;
            const QVector3D wallNormal(static_cast<float>(edge.y() / wallM), 0.0f, static_cast<float>(edge.x() / wallM));
            // Lit in the shader, by the sun of the moment.
            const quint32 rgba = packColour(wall);
            quint32 normalRgba = packNormal(wallNormal);
            // Towers get a band of glass along each floor; houses separate windows.
            const int across = !hall && heightM < houseBelowM ? static_cast<int>(wallM / 3.2) : 0;
            const int wallFloors = heightM < houseBelowM && across < 1 ? 0 : floors;
            const double windows = hall ? -1.0 : across;
            int doorColumn = -1;
            double doorTopM = 0.0;   // over the building's base
            if (across >= 1) {
                // The step of the front door, in the shader's window doorCell, goes on the ground there.
                const float doorShare = static_cast<float>(wallM) * 0.1137f + static_cast<float>(wallHeightM) * 0.0731f;
                doorColumn = static_cast<int>((doorShare - std::floor(doorShare)) * static_cast<float>(across));
                const double doorU = (doorColumn + 0.5) / across;
                const QPointF alongWall = edge / wallM;
                const QPointF outOfWall(alongWall.y(), -alongWall.x());
                const QPointF doorstep = from + edge * doorU + outOfWall * 0.4;
                // No door on a bank: only where you could walk up to it.
                constexpr double kSteepestStepM = 0.7;
                constexpr quint32 kNoDoor = 255;   // the shader's sign for it
                double lowestM = land->heightAt(doorstep);
                double highestM = lowestM;
                for (const QPointF &near : {doorstep - alongWall * 0.9, doorstep + alongWall * 0.9, doorstep + outOfWall * 1.4}) {
                    lowestM = std::min(lowestM, land->heightAt(near));
                    highestM = std::max(highestM, land->heightAt(near));
                }
                const bool walkable = (highestM - lowestM) * kElevationScale <= kSteepestStepM;
                const double stepUpM = (land->heightAt(doorstep) - building.baseM) * kElevationScale + 1.0;
                constexpr double kDoorwayM = 2.72;
                doorTopM = stepUpM - 1.0 + kDoorwayM;
                const auto step = static_cast<quint32>(std::lround(std::clamp((stepUpM + 3.0) / 12.0, 0.0, 1.0) * 254.0));
                normalRgba = (normalRgba & 0x00ffffffu) | ((walkable ? step : kNoDoor) << 24);
                if (!walkable) {
                    doorColumn = -1;
                    doorTopM = 0.0;
                }
            }
            // A shopfront takes the place of the ground floor's windows and
            // front door over the whole window cells it covers: the wall is
            // drawn in stretches, those cells marked, the rest as it was.
            // A house stands on its lowest corner: on a slope its shop
            // sits on the street in front of it, not under it.
            const auto shopLiftM = [&](const auto &shop) {
                const double streetM = land->heightAt(from + edge * shop.alongU + QPointF(edge.y(), -edge.x()) * (0.5 / wallM));
                return std::clamp((streetM - building.baseM) * kElevationScale, -0.8, 2.0 * kFloorM);
            };
            constexpr double kAwningTopM = 2.75;
            std::vector<std::tuple<double, double, int>> shopCells;   // from, to, the storeys it takes
            if (across >= 1) {
                const double cellM = wallM / across;
                for (const auto &shop : building.shopfronts) {
                    if (shop.wall != index)
                        continue;
                    const double fromM = std::floor((shop.alongU * wallM - shop.widthM / 2.0) / cellM) * cellM;
                    const double toM = std::ceil((shop.alongU * wallM + shop.widthM / 2.0) / cellM) * cellM;
                    shopCells.emplace_back(std::max(0.0, fromM), std::min(wallM, toM), std::clamp(static_cast<int>(std::ceil((shopLiftM(shop) + kAwningTopM - 0.4) / kFloorM)), 1, 3));
                }
                std::sort(shopCells.begin(), shopCells.end());
            }
            std::vector<std::tuple<double, double, int>> stretches;
            double doneM = 0.0;
            for (const auto &[fromM, toM, storeys] : shopCells) {
                if (toM <= doneM)
                    continue;
                if (fromM > doneM)
                    stretches.emplace_back(doneM, fromM, 0);
                stretches.emplace_back(std::max(fromM, doneM), toM, storeys);
                doneM = toM;
            }
            if (doneM < wallM)
                stretches.emplace_back(doneM, wallM, 0);
            const QPointF open = building.openWalls.value(index, QPointF(0.0, 1.0)) * wallM;
            for (const auto &[stretchFromM, stretchToM, shop] : stretches) {
                const double startM = std::max(stretchFromM, open.x());
                const double endM = std::min(stretchToM, open.y());
                if (startM >= endM)
                    continue;
                shopBelow = shop;
                const QPointF start = from + edge * (startM / wallM);
                const QPointF end = from + edge * (endM / wallM);
                auto panel = [&](quint32 paint, double lowM, double highM) {
                    corner(start, paint, startM, lowM, wallM, windows, wallFloors, 0.0, normalRgba);
                    corner(end, paint, endM, lowM, wallM, windows, wallFloors, 0.0, normalRgba);
                    corner(end, paint, endM, highM, wallM, windows, wallFloors, 0.0, normalRgba);
                    corner(start, paint, startM, lowM, wallM, windows, wallFloors, 0.0, normalRgba);
                    corner(end, paint, endM, highM, wallM, windows, wallFloors, 0.0, normalRgba);
                    corner(start, paint, startM, highM, wallM, windows, wallFloors, 0.0, normalRgba);
                };
                panel(rgba, belowM, timberFromM);
                if (timbered) {
                    planks = true;
                    panel(packColour(timber), timberFromM, wallHeightM);
                    planks = false;
                }
            }
            shopBelow = 0;

            // What stands out from the wall: plain coloured faces, given by
            // (share along the wall, metres above the base, metres out).
            const QPointF outward(edge.y() / wallM, -edge.x() / wallM);
            using Spot = std::tuple<double, double, double>;
            double faceLiftM = 0.0;
            // A railing face (railTopM > 0) is cut into bars by the shader close up.
            enum class Cut : std::int8_t { Iron = -2, Boards = -3 };
            auto face = [&](const QColor &colour, std::initializer_list<Spot> corners, double railTopM = 0.0, Cut cut = Cut::Iron) {
                const quint32 faceRgba = packColour(colour);
                const std::vector<Spot> spots(corners);
                for (const std::size_t at : {std::size_t(0), std::size_t(1), std::size_t(2), std::size_t(0), std::size_t(2),
                                             std::size_t(3)}) {
                    const auto &[u, upM, outM] = spots.at(at);
                    corner(from + edge * u + outward * outM, faceRgba, u * wallM + (cut == Cut::Iron ? 0.0 : outM), upM + faceLiftM + 1.0, railTopM > 0.0 ? railTopM + 1.0 : 0.0,
                           railTopM > 0.0 ? static_cast<double>(cut) : -1.0, 0, 0.0, normalRgba);
                }
            };
            if (hall) {
                const double fromU = open.x() / wallM;
                const double toU = open.y() / wallM;
                constexpr double kProudM = 0.03;
                auto band = [&](const QColor &colour, double bandFromU, double bandToU, double lowM, double highM, double outM) {
                    face(colour, {{bandFromU, lowM, outM}, {bandToU, lowM, outM}, {bandToU, highM, outM}, {bandFromU, highM, outM}});
                };
                const QColor trim = building.house % 3 == 0 ? QColor(0x2f, 0x5d, 0x8a) : building.house % 3 == 1 ? QColor(0x3f, 0x6e, 0x52) : QColor(0x8e, 0x3a, 0x34);
                band(trim, fromU, toU, heightM - 0.7, heightM, kProudM);
                band(QColor(0x86, 0x5c, 0x4c), fromU, toU, belowM - 1.0, 0.3, kProudM);   // a brick foot
                // Each bay: windows high up, in every third one a loading door, and a post between two.
                constexpr double kBayM = 8.0;
                const int bays = std::max(1, static_cast<int>(wallM / kBayM));
                for (int bay = 0; bay < bays; ++bay) {
                    const double bayU = 1.0 / bays;
                    const double leftU = bay * bayU;
                    if (leftU < fromU - 1e-6 || leftU + bayU > toU + 1e-6)
                        continue;
                    if (bay > 0)
                        band(cladding.darker(118), leftU - 0.12 / wallM, leftU + 0.12 / wallM, 0.3, heightM - 0.7, kProudM);
                    band(QColor(0x4a, 0x58, 0x64), leftU + 0.14 * bayU, leftU + 0.86 * bayU, heightM - 2.6, heightM - 1.4, kProudM);
                    if (bay % 3 == 1 && wallM > 20.0) {
                        band(QColor(0x5a, 0x60, 0x66), leftU + 0.22 * bayU, leftU + 0.78 * bayU, -1.0, 3.5, 2.0 * kProudM);
                        band(QColor(0xe4, 0xe6, 0xe6), leftU + 0.25 * bayU, leftU + 0.75 * bayU, -1.0, 3.35, 3.0 * kProudM);
                        for (const double lineM : {0.4, 1.4, 2.4})
                            band(QColor(0xb8, 0xbc, 0xbe), leftU + 0.25 * bayU, leftU + 0.75 * bayU, lineM, lineM + 0.08, 4.0 * kProudM);
                    }
                }
            }
            for (const auto &shop : building.shopfronts) {
                if (shop.wall != index)
                    continue;
                const double half = shop.widthM / 2.0 / wallM;
                static const std::array<QColor, 4> kAny = {QColor(0x2f, 0x6f, 0x8f), QColor(0x8a, 0x3b, 0x3b),
                                                           QColor(0x3e, 0x6b, 0x3a), QColor(0x6b, 0x4a, 0x8a)};
                const QColor awning = shop.kind == 1 ? QColor(0xb0, 0x30, 0x30)
                    : shop.kind == 2                 ? QColor(0x2e, 0x6b, 0x3f)
                    : shop.kind == 3                 ? QColor(0x2e, 0x8b, 0x57)
                    : shop.kind == 4                 ? QColor(0x23, 0x39, 0x5b)
                    : shop.kind == 5                 ? QColor(0xc0, 0x7a, 0x2c)
                    : shop.kind == 6                 ? QColor(0x2c, 0x5f, 0xa8)
                                                     : kAny.at(static_cast<std::size_t>(shop.alongU * 1000) % 4);
                const bool striped = shop.kind == 1 || shop.kind == 5;
                const double glassFrom = shop.alongU - half * 0.85;
                const double doorFrom = shop.alongU + half * 0.3;
                const double doorTo = shop.alongU + half * 0.85;
                const double windowTo = doorFrom - 0.25 / wallM;
                constexpr double kProudM = 0.03;   // just in front of the wall, so the two never fight
                faceLiftM = shopLiftM(shop);
                face(QColor(0x45, 0x55, 0x63), {{glassFrom, -1.0, kProudM}, {windowTo, -1.0, kProudM}, {windowTo, 2.2, kProudM},
                                                {glassFrom, 2.2, kProudM}});
                face(QColor(0x2c, 0x34, 0x3d), {{doorFrom, -1.0, kProudM}, {doorTo, -1.0, kProudM}, {doorTo, 2.1, kProudM},
                                                {doorFrom, 2.1, kProudM}});
                constexpr int kStripes = 6;
                for (int stripe = 0; stripe < kStripes; ++stripe) {
                    const double stripeFrom = shop.alongU - half + 2.0 * half * stripe / kStripes;
                    const double stripeTo = shop.alongU - half + 2.0 * half * (stripe + 1) / kStripes;
                    const QColor colour = striped && stripe % 2 ? QColor(0xf2, 0xee, 0xe6) : awning;
                    face(colour, {{stripeFrom, kAwningTopM, 0.0}, {stripeTo, kAwningTopM, 0.0}, {stripeTo, 2.35, 0.9}, {stripeFrom, 2.35, 0.9}});
                    face(colour.darker(125),
                         {{stripeFrom, 2.35, 0.9}, {stripeTo, 2.35, 0.9}, {stripeTo, 2.15, 0.9}, {stripeFrom, 2.15, 0.9}});
                }
                faceLiftM = 0.0;
            }
            // Planters of geraniums from \a fromU to \a toU, their foot \a lowM up and \a outM from the wall.
            auto flowerBox = [&](double fromU, double toU, double lowM, double outM) {
                constexpr double kLongM = 1.25;   // GpuShapes' window box
                constexpr double kHalfDeepM = 0.13;
                constexpr int kWindowBox = 27;
                const int boxes = std::max(1, static_cast<int>(std::lround((toU - fromU) * wallM / kLongM)));
                const double turns = std::atan2(-edge.y(), edge.x()) / (2.0 * M_PI);
                for (int box = 0; box < boxes; ++box) {
                    const QPointF at = from + edge * (fromU + (toU - fromU) * (box + 0.5) / boxes) + outward * (outM + kHalfDeepM);
                    m_windowBoxes.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(building.baseM + lowM / kElevationScale),
                                          static_cast<float>(kWindowBox + 0.01 + 0.44 * (turns < 0.0 ? turns + 1.0 : turns)), static_cast<float>(petals)});
                }
            };
            // A line of washing under a window, \a lineM up, square with the wall.
            auto washing = [&](double middleU, double lineM, qint64 seed) {
                static const std::array<QColor, 6> kCloth{QColor(0xf6, 0xf3, 0xea), QColor(0x5c, 0x92, 0xc4), QColor(0xe0, 0x6a, 0x54),
                                                          QColor(0xf0, 0xc8, 0x58), QColor(0xf6, 0xf3, 0xea), QColor(0x86, 0xb0, 0x8c)};
                constexpr double kOutM = 0.42;
                constexpr double kHalfM = 0.95;
                const double thinU = 0.015 / wallM;
                const QColor iron(0x2e, 0x30, 0x34);
                for (const double endM : {-kHalfM, kHalfM}) {
                    const double u = middleU + endM / wallM;
                    face(iron, {{u - thinU, lineM, 0.0}, {u + thinU, lineM, 0.0}, {u + thinU, lineM, kOutM + 0.04}, {u - thinU, lineM, kOutM + 0.04}});
                }
                face(iron, {{middleU - kHalfM / wallM, lineM - 0.012, kOutM}, {middleU + kHalfM / wallM, lineM - 0.012, kOutM},
                            {middleU + kHalfM / wallM, lineM + 0.012, kOutM}, {middleU - kHalfM / wallM, lineM + 0.012, kOutM}});
                double atM = -kHalfM + 0.08;
                for (int piece = 0; atM < kHalfM - 0.35; ++piece) {
                    const double wideM = 0.28 + 0.34 * scatter(seed * 8 + piece, 72);
                    const double longM = 0.45 + 0.4 * scatter(seed * 8 + piece, 73);
                    const double toM = std::min(atM + wideM, kHalfM - 0.05);
                    const QColor cloth = kCloth.at(static_cast<std::size_t>(scatter(seed * 8 + piece, 74) * 6.0) % kCloth.size());
                    face(cloth, {{middleU + atM / wallM, lineM - longM, kOutM + 0.03}, {middleU + toM / wallM, lineM - longM, kOutM + 0.03},
                                 {middleU + toM / wallM, lineM, kOutM}, {middleU + atM / wallM, lineM, kOutM}});
                    atM = toM + 0.07;
                }
            };
            // Nothing hangs into a shop's front or its awning.
            const auto behindShop = [&](double middleU, double lowM) {
                constexpr double kHalfM = 1.0;
                return std::any_of(building.shopfronts.cbegin(), building.shopfronts.cend(), [&](const auto &shop) {
                    return shop.wall == index && std::abs(shop.alongU - middleU) * wallM < shop.widthM / 2.0 + kHalfM && lowM < shopLiftM(shop) + kAwningTopM + 0.1;
                });
            };
            // On the Riviera a small iron balcony on a stone slab in front of
            // some of the upper windows, each house its own.
            // In Provence only the flowers and the washing.
            if ((isRiviera(style) || style == HouseStyle::Provence) && across >= 1 && floors >= 2) {
                const QColor slab(0xd8, 0xd2, 0xc4);
                const QColor iron(0x2e, 0x30, 0x34);
                const double halfU = 0.85 / wallM;
                constexpr double kDepthM = 0.6;
                const auto houseKey = static_cast<qint64>(std::floor(from.x() * 7.0 + from.y() * 13.0));
                for (int floor = 1; floor < std::min(floors, 4); ++floor)
                    for (int column = 0; column < across; ++column) {
                        const double middleU = (column + 0.5) / across;
                        const double roll = scatter(houseKey * 131 + static_cast<qint64>(floor) * 17 + column, 71);
                        if (roll > 0.4 || style == HouseStyle::Provence) {
                            // No balcony: flowers on the sill of some, the washing out under others.
                            constexpr double kWashingHangsM = 0.9;
                            const bool shown = roadside && heightM < houseBelowM && !behindShop(middleU, floor * kFloorM - 0.2) && middleU * wallM > open.x() + 0.9 && middleU * wallM < open.y() - 0.9
                                && !(column == doorColumn && floor * kFloorM + 0.5 < doorTopM);
                            if (shown && roll > 0.4 && roll < 0.56)
                                flowerBox(middleU - 0.6 / wallM, middleU + 0.6 / wallM, floor * kFloorM + 0.62, 0.02);
                            else if (shown && roll > 0.4 && roll < 0.68
                                     && !(column == doorColumn && floor * kFloorM + 0.72 - kWashingHangsM < doorTopM + 0.6))
                                washing(middleU, floor * kFloorM + 0.72, static_cast<qint64>(roll * 1e6));
                            continue;
                        }
                        const double floorM = floor * kFloorM + 0.6;
                        if (behindShop(middleU, floorM - 0.15) || (column == doorColumn && floorM - 0.15 < doorTopM))
                            continue;
                        face(slab, {{middleU - halfU, floorM, 0.0}, {middleU + halfU, floorM, 0.0}, {middleU + halfU, floorM, kDepthM},
                                    {middleU - halfU, floorM, kDepthM}});
                        face(slab.darker(115), {{middleU - halfU, floorM - 0.15, kDepthM}, {middleU + halfU, floorM - 0.15, kDepthM},
                                                {middleU + halfU, floorM, kDepthM}, {middleU - halfU, floorM, kDepthM}});
                        face(iron, {{middleU - halfU, floorM, kDepthM}, {middleU + halfU, floorM, kDepthM},
                                    {middleU + halfU, floorM + 0.95, kDepthM}, {middleU - halfU, floorM + 0.95, kDepthM}},
                             floorM + 0.95);
                        // Too short for bars: each side only a top rail back to the wall.
                        for (const double endU : {middleU - halfU, middleU + halfU})
                            face(iron, {{endU, floorM + 0.9, 0.0}, {endU, floorM + 0.9, kDepthM}, {endU, floorM + 0.95, kDepthM},
                                        {endU, floorM + 0.95, 0.0}});
                    }
            }
            // Balconies: wooden ones on an Alpine house, stacked iron ones on
            // a Montreal plex, with its staircase up from the pavement.
            const bool alpine = style == HouseStyle::Alpine;
            if (flemishHouse && roadside && across >= 1) {
                const QPointF wallMiddle = from + edge / 2.0;
                const QPointF toRoad = nearestRoad - wallMiddle;
                const double toRoadM = std::max(0.1, std::hypot(toRoad.x(), toRoad.y()));
                const bool facesRoad = (toRoad.x() * outward.x() + toRoad.y() * outward.y()) / toRoadM > 0.75;
                const bool whole = open.x() < 0.05 && open.y() > wallM - 0.05;
                if (facesRoad && whole && gabled(index, wallM)) {
                    constexpr int kSteps = kGableSteps;
                    constexpr double kFrontM = 0.04;
                    constexpr double kBackM = -0.34;
                    constexpr double kCapM = 0.12;
                    const double stepM = std::min(std::clamp(0.4 * wallM, 2.2, 3.8) / kSteps, roofM / kRidgeSteps);
                    gableStepM.insert(index, stepM);
                    // Laid in the wall's own brick or plaster.
                    fullHeightM = wallHeightM + (kSteps + 1) * stepM;
                    auto masonry = [&](double fromU, double toU, double lowM, double highM, double outM) {
                        const std::array<std::pair<double, double>, 4> spots{{{fromU, lowM}, {toU, lowM}, {toU, highM}, {fromU, highM}}};
                        for (const std::size_t at : {std::size_t(0), std::size_t(1), std::size_t(2), std::size_t(0), std::size_t(2), std::size_t(3)})
                            corner(from + edge * spots.at(at).first + outward * outM, packColour(wall), spots.at(at).first * wallM,
                                   spots.at(at).second + 1.0, wallM, -1.0, 0, 0.0, normalRgba);
                    };
                    for (int step = 0; step < kSteps; ++step) {
                        const double halfU = 0.5 - 0.42 * step / (kSteps - 1);
                        const double leftU = 0.5 - halfU;
                        const double rightU = 0.5 + halfU;
                        const double lowM = heightM + step * stepM;
                        const double topM = lowM + stepM;
                        for (const double outM : {kFrontM, kBackM})
                            masonry(leftU, rightU, lowM, topM, outM);
                        for (const double endU : {leftU, rightU})
                            face(wall.darker(112), {{endU, lowM, kBackM}, {endU, lowM, kFrontM}, {endU, topM, kFrontM}, {endU, topM, kBackM}});
                        const QColor stone(0xe4, 0xdc, 0xca);
                        const double lipU = 0.06 / wallM;
                        // Only the steps are capped, not the wall between them.
                        const double treadU = step + 1 < kSteps ? 0.42 / (kSteps - 1) + 0.5 * lipU : halfU;
                        for (const double outM : {kFrontM + 0.06, kBackM - 0.06})
                            for (const double fromU : {leftU - lipU, rightU - treadU})
                                face(stone, {{fromU, topM - kCapM, outM}, {fromU + treadU + lipU, topM - kCapM, outM},
                                             {fromU + treadU + lipU, topM, outM}, {fromU, topM, outM}});
                        for (const double fromU : {leftU - lipU, rightU - treadU})
                            face(stone.lighter(106), {{fromU, topM, kFrontM + 0.06}, {fromU + treadU + lipU, topM, kFrontM + 0.06},
                                                      {fromU + treadU + lipU, topM, kBackM - 0.06}, {fromU, topM, kBackM - 0.06}});
                    }
                    fullHeightM = wallHeightM;
                    // A small attic window in the middle.
                    const double paneU = 0.42 / wallM;
                    const double sillM = heightM + 0.7 * stepM;
                    face(QColor(0xed, 0xe8, 0xdb), {{0.5 - 1.3 * paneU, sillM - 0.12, 0.06}, {0.5 + 1.3 * paneU, sillM - 0.12, 0.06},
                                                    {0.5 + 1.3 * paneU, sillM + 1.12, 0.06}, {0.5 - 1.3 * paneU, sillM + 1.12, 0.06}});
                    face(QColor(0x4f, 0x5d, 0x6b), {{0.5 - paneU, sillM, 0.08}, {0.5 + paneU, sillM, 0.08}, {0.5 + paneU, sillM + 1.0, 0.08},
                                                    {0.5 - paneU, sillM + 1.0, 0.08}});
                }
                if (flowery && facesRoad)
                    for (int floor = 1; floor < floors; ++floor)
                        for (int column = 0; column < across; ++column) {
                            const double middleU = (column + 0.5) / across;
                            if (middleU * wallM < open.x() + 0.8 || middleU * wallM > open.y() - 0.8
                                || (column == doorColumn && floor * kFloorM + 0.5 < doorTopM))
                                continue;
                            flowerBox(middleU - 0.62 / wallM, middleU + 0.62 / wallM, floor * kFloorM + 0.62, 0.02);
                        }
                // Out for the race: Flanders' yellow flag with its black lion, square to the road.
                if (facesRoad && floors >= 2 && across >= 2 && houseRoll(139) < 0.3 && wallM / across > open.x() && wallM / across < open.y()) {
                    const double poleU = 1.0 / across;
                    const double footM = kFloorM + 0.7;
                    const double thinU = 0.03 / wallM;
                    face(QColor(0xea, 0xe6, 0xdc), {{poleU - thinU, footM, 0.0}, {poleU + thinU, footM, 0.0}, {poleU + thinU, footM + 1.3, 1.5},
                                                    {poleU - thinU, footM + 1.3, 1.5}});
                    const QColor yellow(0xf6, 0xcc, 0x28);
                    const QColor lion(0x22, 0x20, 0x1c);
                    face(yellow, {{poleU, footM - 0.55, 0.45}, {poleU, footM - 0.55, 1.45}, {poleU, footM + 0.42, 1.45}, {poleU, footM + 0.42, 0.45}});
                    face(yellow, {{poleU, footM + 0.42, 0.45}, {poleU, footM + 0.42, 1.45}, {poleU, footM + 1.24, 1.45}, {poleU, footM + 0.42, 0.5}});
                    // Rearing, its claws and tail out: (metres out, metres up) from the pole's foot.
                    using Patch = std::array<QPointF, 4>;
                    static const std::array<Patch, 8> kLion{{
                        {QPointF(0.78, -0.12), QPointF(0.98, -0.2), QPointF(1.12, 0.32), QPointF(0.92, 0.36)},    // body
                        {QPointF(0.92, 0.3), QPointF(1.14, 0.26), QPointF(1.16, 0.56), QPointF(0.94, 0.58)},      // mane
                        {QPointF(1.12, 0.38), QPointF(1.27, 0.4), QPointF(1.25, 0.5), QPointF(1.12, 0.54)},       // muzzle
                        {QPointF(1.04, 0.16), QPointF(1.3, 0.24), QPointF(1.28, 0.32), QPointF(1.06, 0.27)},      // forepaws
                        {QPointF(1.0, 0.02), QPointF(1.24, 0.04), QPointF(1.24, 0.12), QPointF(1.02, 0.13)},
                        {QPointF(0.88, -0.16), QPointF(1.0, -0.42), QPointF(1.18, -0.42), QPointF(0.99, -0.12)},  // hind legs
                        {QPointF(0.76, -0.12), QPointF(0.72, -0.42), QPointF(0.88, -0.42), QPointF(0.88, -0.14)},
                        {QPointF(0.8, -0.1), QPointF(0.6, 0.1), QPointF(0.72, 0.42), QPointF(0.7, 0.12)},         // tail
                    }};
                    for (const double asideM : {-0.02, 0.02})
                        for (const Patch &patch : kLion) {
                            const double u = poleU + asideM / wallM;
                            face(lion, {{u, footM + patch[0].y(), patch[0].x()}, {u, footM + patch[1].y(), patch[1].x()},
                                        {u, footM + patch[2].y(), patch[2].x()}, {u, footM + patch[3].y(), patch[3].x()}});
                        }
                }
            }
            // A longer wall is a school or a hospital, not a plex.
            constexpr double kPlexMaxWallM = 20.0;
            const bool plex = style == HouseStyle::Montreal && heightM < houseBelowM && wallM < kPlexMaxWallM;
            const double fromBalconyU = 0.5 / wallM;
            const double toBalconyU = 1.0 - 0.5 / wallM;
            const qint64 wallKey = static_cast<qint64>(building.house) * 16 + index;
            if ((alpine || plex) && floors >= 2 && toBalconyU > fromBalconyU) {
                const QColor frame = alpine ? timber.darker(125) : QColor(0x34, 0x36, 0x3a);
                const QColor railing = alpine ? timber.lighter(108) : QColor(0x54, 0x56, 0x5a);
                const double depthM = alpine ? 1.2 : 1.4;
                for (int floor = 1; floor < floors && (alpine || floor <= 2); ++floor) {
                    double fromU = fromBalconyU;
                    double toU = toBalconyU;
                    if (chalet) {
                        // Not round every wall: some bare, some along part of it, over whole windows.
                        const double roll = scatter(wallKey * 8 + floor, 126);
                        if (roll > 0.62 || across < 1)
                            continue;
                        // Headroom under it on the uphill side of a slope.
                        constexpr double kHeadroomM = 2.4;
                        const double underM = std::max(land->heightAt(from + outward * depthM), land->heightAt(to + outward * depthM));
                        if (floor * kFloorM + 0.6 - (underM - building.baseM) * kElevationScale < kHeadroomM)
                            continue;
                        if (roll < 0.3 && across >= 4) {
                            const int covered = (across + 1) / 2;
                            const int first = scatter(wallKey, 127) < 0.5 ? 0 : across - covered;
                            fromU = std::max(fromU, static_cast<double>(first) / across);
                            toU = std::min(toU, static_cast<double>(first + covered) / across);
                        }
                    }
                    const double floorM = floor * kFloorM + 0.6;
                    face(frame, {{fromU, floorM, 0.0}, {toU, floorM, 0.0}, {toU, floorM, depthM}, {fromU, floorM, depthM}});
                    face(frame, {{fromU, floorM - 0.2, depthM}, {toU, floorM - 0.2, depthM}, {toU, floorM, depthM},
                                 {fromU, floorM, depthM}});
                    const Cut cut = alpine ? Cut::Boards : Cut::Iron;
                    face(railing, {{fromU, floorM, depthM}, {toU, floorM, depthM}, {toU, floorM + 1.0, depthM},
                                   {fromU, floorM + 1.0, depthM}}, floorM + 1.0, cut);
                    for (const double endU : {fromU, toU})
                        face(railing, {{endU, floorM, 0.0}, {endU, floorM, depthM}, {endU, floorM + 1.0, depthM},
                                       {endU, floorM + 1.0, 0.0}});
                    if (!chalet)
                        continue;
                    // Carved brackets under it, and flowers along its rail.
                    constexpr double kBracketEveryM = 3.2;
                    const double longM = (toU - fromU) * wallM;
                    const int brackets = std::max(2, static_cast<int>(longM / kBracketEveryM) + 1);
                    if (dressed)
                        for (int bracket = 0; bracket < brackets; ++bracket) {
                            const double u = fromU + (toU - fromU) * bracket / (brackets - 1);
                            face(frame, {{u, floorM - 0.85, 0.0}, {u, floorM - 0.65, 0.0}, {u, floorM - 0.1, depthM * 0.9},
                                         {u, floorM - 0.2, depthM * 0.9}});
                            constexpr double kBeamHalfM = 0.07;
                            const double beamU = kBeamHalfM / wallM;
                            face(frame, {{u - beamU, floorM - 0.85, 0.0}, {u + beamU, floorM - 0.85, 0.0},
                                         {u + beamU, floorM - 0.2, depthM * 0.9}, {u - beamU, floorM - 0.2, depthM * 0.9}});
                        }
                    if (flowery) {
                        constexpr double kBoxM = 1.5;
                        const int boxes = static_cast<int>(longM / (kBoxM * 1.35));
                        for (int box = 0; box < boxes; ++box) {
                            const double middleU = fromU + (toU - fromU) * (box + 0.5) / boxes;
                            flowerBox(middleU - 0.5 * kBoxM / wallM, middleU + 0.5 * kBoxM / wallM, floorM + 0.6, depthM);
                        }
                    }
                }
                // Window boxes where no balcony hangs in front.
                if (flowery)
                    for (int floor = 1; floor < floors; ++floor) {
                        if (scatter(wallKey * 8 + floor, 126) <= 0.62)
                            continue;
                        for (int column = 0; column < across; ++column) {
                            const double middleU = (column + 0.5) / across;
                            if (middleU * wallM < open.x() + 0.8 || middleU * wallM > open.y() - 0.8
                                || (column == doorColumn && floor * kFloorM + 0.5 < doorTopM))
                                continue;
                            flowerBox(middleU - 0.62 / wallM, middleU + 0.62 / wallM, floor * kFloorM + 0.62, 0.02);
                        }
                    }
                constexpr double kRunM = 3.6;
                const double stairFromU = toBalconyU - kRunM / wallM;
                if (plex && wallM > 7.0 && stairFromU > fromBalconyU) {
                    const double landingM = kFloorM + 0.6;
                    const double innerM = depthM;
                    const double outerM = depthM + 1.0;
                    const double topU = toBalconyU - 1.0 / wallM;
                    face(frame, {{topU, landingM, innerM}, {toBalconyU, landingM, innerM}, {toBalconyU, landingM, outerM},
                                 {topU, landingM, outerM}});
                    // Open treads between two stringers: the wall shows through.
                    constexpr int kSteps = 14;
                    constexpr double kTreadM = 0.2;
                    constexpr double kTreadThickM = 0.05;
                    for (int step = 1; step < kSteps; ++step) {
                        const double share = static_cast<double>(step) / kSteps;
                        const double u = stairFromU + (topU - stairFromU) * share;
                        const double upM = landingM * share + 0.02;
                        const double backU = u + kTreadM / wallM;
                        face(railing, {{u, upM, innerM}, {backU, upM, innerM}, {backU, upM, outerM}, {u, upM, outerM}});
                        face(railing, {{u, upM - kTreadThickM, innerM}, {u, upM - kTreadThickM, outerM}, {u, upM, outerM}, {u, upM, innerM}});
                    }
                    for (const double sideM : {innerM, outerM}) {
                        face(frame, {{stairFromU, -0.25, sideM}, {topU, landingM - 0.25, sideM}, {topU, landingM, sideM},
                                     {stairFromU, 0.0, sideM}});
                        face(frame, {{stairFromU, 0.9, sideM}, {topU, landingM + 0.9, sideM}, {topU, landingM + 0.98, sideM},
                                     {stairFromU, 0.98, sideM}});
                    }
                    face(frame, {{toBalconyU, landingM + 0.9, outerM}, {topU, landingM + 0.9, outerM},
                                 {topU, landingM + 0.98, outerM}, {toBalconyU, landingM + 0.98, outerM}});
                }
            }
        }
        if (building.pitched && !hall) {
            const QVector3D apex(static_cast<float>(building.centre.x()), static_cast<float>(wallHeightM + roofM),
                                 static_cast<float>(-building.centre.y()));
            // Deep eaves in the Alps: the slopes run on past the walls, boxed in underneath.
            constexpr double kEavesM = 0.8;
            const double beyond = chalet ? std::min(0.25, kEavesM / std::max(1.0, 0.5 * std::sqrt(building.areaM2()))) : 0.0;
            const double eaveUpM = wallHeightM - roofM * beyond;
            for (qsizetype index = 0; index < count; ++index) {
                if (gableStepM.contains(index)) {   // two slopes up to the ridge, from the gable back to the top
                    const QPointF ridge = (footprint.at(index) + footprint.at((index + 1) % count)) / 2.0;
                    const double ridgeUpM = wallHeightM + kRidgeSteps * gableStepM.value(index);
                    auto point = [](const QPointF &at, double upM) { return QVector3D(static_cast<float>(at.x()), static_cast<float>(upM), static_cast<float>(-at.y())); };
                    for (const QPointF &eave : {footprint.at(index), footprint.at((index + 1) % count)}) {
                        QVector3D normal = QVector3D::crossProduct(point(ridge, ridgeUpM) - point(eave, wallHeightM), apex - point(eave, wallHeightM));
                        if (normal.y() < 0.0f)
                            normal = -normal;
                        const quint32 normalRgba = packNormal(normal.normalized());
                        const double ridgeM = QLineF(ridge, building.centre).length();
                        const double slopeM = std::hypot(QLineF(eave, ridge).length(), ridgeUpM - wallHeightM);
                        corner(eave, packColour(roof), 0.0, wallHeightM, -1.0, -1.0, 0, 0.0, normalRgba);
                        corner(ridge, packColour(roof), 0.0, ridgeUpM, -1.0, -1.0, 0, slopeM, normalRgba);
                        corner(building.centre, packColour(roof), ridgeM, wallHeightM + roofM, -1.0, -1.0, 0, slopeM, normalRgba);
                    }
                    continue;
                }
                const QPointF from = footprint.at(index) + (footprint.at(index) - building.centre) * beyond;
                const QPointF to = footprint.at((index + 1) % count) + (footprint.at((index + 1) % count) - building.centre) * beyond;
                const QVector3D a(static_cast<float>(from.x()), static_cast<float>(eaveUpM), static_cast<float>(-from.y()));
                const QVector3D b(static_cast<float>(to.x()), static_cast<float>(eaveUpM), static_cast<float>(-to.y()));
                QVector3D normal = QVector3D::crossProduct(b - a, apex - a);
                const QVector3D middle = (a + b) / 2.0f;
                if (QVector3D::dotProduct(normal, QVector3D(middle.x() - apex.x(), 0.0f, middle.z() - apex.z())) < 0.0f)
                    normal = -normal;
                const quint32 rgba = packColour(roof);
                const quint32 normalRgba = packNormal(normal.normalized());
                // Tiles: metres along the eave and up the slope (in the sun's slot); wall length -1 marks a tiled roof.
                const QPointF eave = to - from;
                const double eaveM = std::hypot(eave.x(), eave.y());
                const QPointF eaveDirection = eaveM > 0.0 ? eave / eaveM : QPointF(1.0, 0.0);
                const QPointF toApex = building.centre - from;
                const double apexAlongM = toApex.x() * eaveDirection.x() + toApex.y() * eaveDirection.y();
                const double slopeM = std::hypot(std::hypot(toApex.x() - eaveDirection.x() * apexAlongM,
                                                            toApex.y() - eaveDirection.y() * apexAlongM), roofM * (1.0 + beyond));
                corner(from, rgba, 0.0, eaveUpM, -1.0, -1.0, 0, 0.0, normalRgba);
                corner(to, rgba, eaveM, eaveUpM, -1.0, -1.0, 0, 0.0, normalRgba);
                corner(building.centre, rgba, apexAlongM, wallHeightM + roofM, -1.0, -1.0, 0, slopeM, normalRgba);
                if (dressed && !building.wallHidden(index)) {
                    constexpr double kBoardM = 0.24;
                    auto flat = [&](const QColor &colour, const std::array<QPointF, 4> &at, const std::array<double, 4> &upM, const QVector3D &faceNormal) {
                        for (const std::size_t spot : {std::size_t(0), std::size_t(1), std::size_t(2), std::size_t(0), std::size_t(2), std::size_t(3)})
                            corner(at.at(spot), packColour(colour), 0.0, upM.at(spot), 0.0, -1.0, 0, 0.0, packNormal(faceNormal));
                    };
                    const QVector3D outwards(static_cast<float>(eaveDirection.y()), 0.0f, static_cast<float>(eaveDirection.x()));
                    flat(timber.darker(130), {from, to, to, from}, {eaveUpM - kBoardM, eaveUpM - kBoardM, eaveUpM, eaveUpM}, outwards);
                    flat(timber, {from, to, footprint.at((index + 1) % count), footprint.at(index)},
                         {eaveUpM - kBoardM, eaveUpM - kBoardM, eaveUpM - kBoardM, eaveUpM - kBoardM}, QVector3D(0.0f, -1.0f, 0.0f));
                }
            }
        } else {
            const quint32 rgba = packColour(roof);
            for (qsizetype index = 1; index + 1 < count; ++index)
                for (const qsizetype at : {qsizetype(0), index, index + 1})
                    corner(footprint.at(at), rgba, 0.0, wallHeightM, 0.0, -1.0, 0, 0.0, packNormal(QVector3D(0.0f, 1.0f, 0.0f)));
        }
    }
    return m_gpuBuildings;
}

const QVector<RaceView::GpuTree> &RaceView::gpuTrees() const
{
    if (m_gpuTreesBuilt)
        return m_gpuTrees;
    m_gpuTreesBuilt = true;
    const RaceCourse &course = m_race->course();
    const RaceScenery::Surroundings *land = course.surroundings();
    if (!land)
        return m_gpuTrees;
    const HouseStyle houseStyle = houseStyleNamed(land->houseStyle());
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const double lapLength = course.lapDistanceM();
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(firstDistance, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    auto mapPoint = [&](double distance, double lateralM) {
        const double clamped = std::clamp(distance, firstDistance, lastDistance);
        const QPointF along = heading(clamped);
        return project(clamped) + QPointF(along.y(), -along.x()) * lateralM;
    };
    auto onFirstLap = [&](double distance, const QPointF &mapMetres) {
        return mapMetres - project(distance) + project(std::fmod(distance, lapLength));
    };
    // The height of what is drawn \a outM beyond the road's edge on \a side,
    // as the road's frames draw it: the verge's bank as far as the verge
    // reaches, the ground beyond.
    auto drawnBeside = [&](double distance, int side, double outM) {
        auto groundOut = [&](double beyondM) { return land->heightAt(mapPoint(distance, side * (kRoadHalfWidthM + beyondM))); };
        if (kRoadHalfWidthM + outM > drawnVergeReachM(distance, side))
            return groundOut(outM);
        return standOnVerge(course.elevationAt(std::clamp(distance, firstDistance, lastDistance)), outM, groundOut,
                            land->benched(mapPoint(distance, side * (kRoadHalfWidthM + kOntoBenchM))));
    };
    // The lowest of what is drawn under a foot \a footM across at \a map,
    // \a lateral from the road's middle at \a distance (on \a side): so
    // nothing set there hangs over a fold in the ground.
    // Near where the verge ends over lower ground, its edge is drawn between
    // slices: there take the ground under it.
    constexpr double kVergeEdgeMarginM = 0.75;
    auto lowestUnderFoot = [&](double distance, int side, const QPointF &map, double footM) {
        const double atM = std::clamp(distance, firstDistance, lastDistance);
        const QPointF along = heading(atM);
        const QPointF right(along.y(), -along.x());
        const QPointF centre = project(atM);
        // Between two of the verge's 2 m slices its edge runs straight from
        // one to the other: where their reach differs, the shorter is what is
        // surely drawn there.
        auto vergeBetweenSlicesM = [&](double reachedM) {
            return std::min(drawnVergeReachM(reachedM - 1.0, side), drawnVergeReachM(reachedM + 1.0, side));
        };
        double lowestM = 1e9;
        for (const QPointF &step : kAround) {
                const QPointF foot = map + step * footM;
                const QPointF offset = foot - centre;
                // The verge as drawn where the foot reaches, not where the
                // middle is: its bank and reach change along the road.
                const double reachedM = std::clamp(atM + QPointF::dotProduct(offset, along), firstDistance, lastDistance);
                const double outM = QPointF::dotProduct(offset, right) * side - kRoadHalfWidthM;
                // The ground right there; over it, the verge's bank where one is drawn.
                double underM = land->heightAt(foot);
                if (outM <= 0.0) {
                    underM = course.elevationAt(reachedM);
                } else if (kRoadHalfWidthM + outM <= vergeBetweenSlicesM(reachedM) - kVergeEdgeMarginM) {
                    const double bankM = drawnBeside(reachedM, side, outM);
                    if (bankM > land->heightAt(mapPoint(reachedM, side * (kRoadHalfWidthM + outM))) + 1e-3)
                        underM = std::max(underM, bankM);
                }
                lowestM = std::min(lowestM, underM);
        }
        return lowestM;
    };
    // The lap's road by 25 m cells, so "is this clear of every road" looks at
    // the few pieces nearby rather than the whole course.
    constexpr double kCellM = 25.0;
    QHash<qint64, QVector<int>> cells;
    auto cellKey = [](qint64 x, qint64 y) { return (x << 32) ^ (y & 0xffffffff); };
    for (qsizetype index = 1; index < m_projected.size(); ++index) {
        const QPointF a = m_projected.at(index - 1);
        const QPointF b = m_projected.at(index);
        const auto x0 = static_cast<qint64>(std::floor(std::min(a.x(), b.x()) / kCellM));
        const auto x1 = static_cast<qint64>(std::floor(std::max(a.x(), b.x()) / kCellM));
        const auto y0 = static_cast<qint64>(std::floor(std::min(a.y(), b.y()) / kCellM));
        const auto y1 = static_cast<qint64>(std::floor(std::max(a.y(), b.y()) / kCellM));
        for (qint64 x = x0; x <= x1; ++x)
            for (qint64 y = y0; y <= y1; ++y)
                cells[cellKey(x, y)].append(static_cast<int>(index));
    }
    auto clearOfRoad = [&](const QPointF &point, double clearanceM) {
        if (land && land->underMountain(point))
            return false;
        const auto x0 = static_cast<qint64>(std::floor((point.x() - clearanceM) / kCellM));
        const auto x1 = static_cast<qint64>(std::floor((point.x() + clearanceM) / kCellM));
        const auto y0 = static_cast<qint64>(std::floor((point.y() - clearanceM) / kCellM));
        const auto y1 = static_cast<qint64>(std::floor((point.y() + clearanceM) / kCellM));
        for (qint64 x = x0; x <= x1; ++x)
            for (qint64 y = y0; y <= y1; ++y) {
                const auto found = cells.constFind(cellKey(x, y));
                if (found == cells.cend())
                    continue;
                for (const int index : *found) {
                    const QPointF a = m_projected.at(index - 1);
                    const QPointF ab = m_projected.at(index) - a;
                    const double lengthSq = ab.x() * ab.x() + ab.y() * ab.y();
                    const double t = lengthSq > 0.0
                        ? std::clamp(((point.x() - a.x()) * ab.x() + (point.y() - a.y()) * ab.y()) / lengthSq, 0.0, 1.0)
                        : 0.0;
                    const QPointF nearest = a + ab * t;
                    if (std::hypot(point.x() - nearest.x(), point.y() - nearest.y()) < clearanceM)
                        return false;
                }
            }
        return true;
    };
    // Where the road is cut into the mountain, its rock face, and the cliffs a tunnel goes through.
    {
        RockFaces::Site site;
        site.lengthM = std::min(lapLength, course.totalDistanceM());
        site.brown = houseStyle == HouseStyle::Alpine;
        site.earth = houseStyle == HouseStyle::Flemish;
        site.mapPoint = mapPoint;
        site.roadLevelM = [&](double distance) { return course.elevationAt(std::clamp(distance, firstDistance, lastDistance)); };
        site.topM = [&](double distance, bool right) { return land->cutTopAt(distance, right); };
        site.clearOfRoad = clearOfRoad;
        site.open = [&](const QPointF &map) { return !land->nearBuilding(map, 4.0); };
        site.groundM = [&](const QPointF &map) { return land->heightAt(map); };
        site.groundColour = [&](const QPointF &map) { return static_cast<QRgb>(land->unlitColourAt(map)); };
        site.mountainM = [&](const QPointF &map) { return land->unbenchedHeightAt(map); };
        for (const RaceScenery::Surroundings::Tunnel &tunnel : land->tunnels()) {
            if (tunnel.line.size() < 3)
                continue;
            for (const bool wayIn : {true, false}) {
                // On the road as drawn, like the arch: its bends are rounded.
                const double mouthM = tunnel.fromM + (wayIn ? 0.0 : 2.0 * static_cast<double>(tunnel.line.size() - 1));
                const QPointF mouth = site.mapPoint(mouthM, 0.0);
                const QPointF inwards = wayIn ? tunnel.line.at(2) - tunnel.line.constFirst() : tunnel.line.at(tunnel.line.size() - 3) - tunnel.line.constLast();
                site.mouths.append({mouth, inwards / std::hypot(inwards.x(), inwards.y()), wayIn ? tunnel.levelM.constFirst() : tunnel.levelM.constLast()});
            }
        }
        m_rock.build(site);
    }
    // The ground there, or the rock over it.
    auto rockOrGround = [&](double distance, int side, double outM, const QPointF &map) {
        const double groundM = land->heightAt(map);
        return std::max(groundM, m_rock.heightAt(std::fmod(std::max(0.0, distance), lapLength), side > 0, kRoadHalfWidthM + outM).value_or(groundM));
    };
    // Another leg of the road (not the stretch either side of \a lapDistance)
    // within \a reachM of \a point and over half a metre above or below \a roadM:
    // inside a hairpin, where one leg's bank falls to the other and neither
    // verge is the ground drawn there.
    auto nearOtherLeg = [&](const QPointF &point, double lapDistance, double reachM, double roadM) {
        constexpr double kSameLegM = 60.0;
        constexpr double kOtherLevelM = 0.5;
        const QVector<RaceCourse::Point> &points = course.points();
        const auto x0 = static_cast<qint64>(std::floor((point.x() - reachM) / kCellM));
        const auto x1 = static_cast<qint64>(std::floor((point.x() + reachM) / kCellM));
        const auto y0 = static_cast<qint64>(std::floor((point.y() - reachM) / kCellM));
        const auto y1 = static_cast<qint64>(std::floor((point.y() + reachM) / kCellM));
        for (qint64 x = x0; x <= x1; ++x)
            for (qint64 y = y0; y <= y1; ++y) {
                const auto found = cells.constFind(cellKey(x, y));
                if (found == cells.cend())
                    continue;
                for (const int index : *found) {
                    const double apartM = std::abs(points.at(index).distanceM - lapDistance);
                    if (std::min(apartM, lapLength - apartM) < kSameLegM
                        || std::abs(points.at(index).elevationM - roadM) < kOtherLevelM)
                        continue;
                    const QPointF a = m_projected.at(index - 1);
                    const QPointF ab = m_projected.at(index) - a;
                    const double lengthSq = ab.x() * ab.x() + ab.y() * ab.y();
                    const double t = lengthSq > 0.0
                        ? std::clamp(((point.x() - a.x()) * ab.x() + (point.y() - a.y()) * ab.y()) / lengthSq, 0.0, 1.0)
                        : 0.0;
                    const QPointF nearest = a + ab * t;
                    if (std::hypot(point.x() - nearest.x(), point.y() - nearest.y()) < reachM)
                        return true;
                }
            }
        return false;
    };
    // Where each road sign's posts stand (as the signs are drawn): grass
    // round them would hide the panel.
    QVector<QPointF> signFeet;
    QVector<QLineF> signViews;
    {
        gpuLandmarks();
        const QVector<RaceScenery::Surroundings::Landmark> &landmarks = land->landmarks();
        for (qsizetype markIndex = 0; markIndex < landmarks.size() && markIndex < m_landmarkRoadAt.size(); ++markIndex) {
            const RaceScenery::Surroundings::Landmark &mark = landmarks.at(markIndex);
            if (mark.kind != QLatin1String("hairpin") && mark.kind != QLatin1String("placesign"))
                continue;
            const QPointF ahead = m_landmarkRoadAhead.at(markIndex);
            const QPointF roadPoint = project(m_landmarkRoadAt.at(markIndex));
            const QPointF roadRight(ahead.y(), -ahead.x());
            const double side = QPointF::dotProduct(mark.position - roadPoint, roadRight) < 0.0 ? -1.0 : 1.0;
            const QPointF foot = roadPoint + roadRight * (side * (kRoadHalfWidthM + 1.0));
            signFeet.append(foot);
            // A place's name reaches out from the road: seen from it as you come.
            constexpr double kReadFromM = 24.0;
            if (mark.kind == QLatin1String("placesign"))
                signViews.append(QLineF(foot + roadRight * (side * 1.6), roadPoint - ahead * kReadFromM));
        }
    }
    constexpr double kClearOfSignM = 2.5;
    auto nearSignPosts = [&](const QPointF &point) {
        return onTrail(point, 1.0) || std::any_of(signFeet.cbegin(), signFeet.cend(), [&](const QPointF &foot) {
            return std::hypot(point.x() - foot.x(), point.y() - foot.y()) < kClearOfSignM;
        }) || std::any_of(signViews.cbegin(), signViews.cend(), [&](const QLineF &view) {
            const QPointF along = view.p2() - view.p1();
            const double share = std::clamp(QPointF::dotProduct(point - view.p1(), along) / QPointF::dotProduct(along, along), 0.0, 1.0);
            return QLineF(view.pointAt(share), point).length() < kClearOfSignM + 0.8;
        });
    };

    // A hairpin's sign stands clear: no tree round it to hide it.
    QVector<QPointF> signs;
    for (const RaceScenery::Surroundings::Landmark &mark : land->landmarks())
        if (mark.kind == QLatin1String("hairpin") || mark.kind == QLatin1String("placesign"))
            signs.append(mark.position);
    // Nor any between the line and the monument just past it.
    QVector<QLineF> views;
    for (const RaceScenery::Surroundings::Landmark &mark : land->landmarks())
        if (mark.kind == QLatin1String("cartier") && !m_projected.isEmpty())
            views.append(QLineF(m_projected.constFirst(), mark.position));
    auto nearSign = [this, &signs, &views](const QPointF &point) {
        constexpr double kLowBoughsM = 2.8;
        if (onTrail(point, kLowBoughsM))
            return true;
        constexpr double kSignClearM = 16.0;
        constexpr double kViewClearM = 14.0;
        for (const QLineF &view : views) {
            const QPointF along = view.p2() - view.p1();
            const double share = std::clamp(QPointF::dotProduct(point - view.p1(), along) / QPointF::dotProduct(along, along), 0.0, 1.0);
            if (QLineF(view.pointAt(share), point).length() < kViewClearM)
                return true;
        }
        return std::any_of(signs.cbegin(), signs.cend(), [&](const QPointF &sign) { return QLineF(sign, point).length() < kSignClearM; });
    };
    // Where each tree stands, by 10 m square, so no two crowns grow through each other.
    constexpr double kCrowdCellM = 10.0;
    QHash<QPair<int, int>, QVector<QPair<QPointF, double>>> crowns;
    auto cellOf = [](const QPointF &point) {
        return qMakePair(static_cast<int>(std::floor(point.x() / kCrowdCellM)), static_cast<int>(std::floor(point.y() / kCrowdCellM)));
    };
    auto crownM = [](TreePicture picture, double heightM) {
        const double skirtM = lowBranchesM(picture, heightM);
        return skirtM > 0.0 ? skirtM : 0.3 * heightM;
    };
    auto crowded = [&](const QPointF &point, double radiusM) {
        const auto [column, row] = cellOf(point);
        for (int across = -2; across <= 2; ++across)
            for (int down = -2; down <= 2; ++down)
                for (const auto &[other, otherRadiusM] : crowns.value(qMakePair(column + across, row + down)))
                    if (QLineF(other, point).length() < 0.7 * (radiusM + otherRadiusM))
                        return true;
        return false;
    };
    auto standing = [&](const QPointF &point, double radiusM) { crowns[cellOf(point)].append({point, radiusM}); };
    const QVector<RaceScenery::Surroundings::MappedTree> &mapped = land->mappedTrees();
    for (qsizetype index = 0; index < mapped.size(); ++index) {
        const RaceScenery::Surroundings::MappedTree &tree = mapped.at(index);
        if (land->nearBuilding(tree.position, 1.5))
            continue;
        const TreePicture picture = tree.plane
            ? TreePicture::Plane
            : localTree(houseStyle, tree.conifer, true, tree.baseM, scatter(index, 24), scatter(index, 23));
        const double heightM = tree.heightM > 0.0 ? tree.heightM : (9.0 + scatter(index, 21) * 8.0) * treeHeightShare(picture);
        if (!clearOfRoad(tree.position, kRoadHalfWidthM + 0.8 + lowBranchesM(picture, heightM)) || nearSign(tree.position))
            continue;
        standing(tree.position, crownM(picture, heightM));
        m_gpuTrees.append({static_cast<float>(tree.position.x()), static_cast<float>(tree.position.y()),
                           static_cast<float>(tree.baseM), static_cast<float>(heightM), static_cast<float>(picture)});
    }
    auto openShore = [land](const QPointF &at) { return onOpenShore(*land, at); };
    // The woods of a winter course: firs, with groves of bare aspens, stands of
    // tall pines and of narrow spruces among them, and a dead trunk now and then.
    auto inSeason = [land](TreePicture picture, const QPointF &at, qint64 key) {
        if (!land->underSnow())
            return picture;
        const double roll = scatter(key, 156);
        const double aspens = patchField(at, 75.0, 157);
        const double stand = patchField(at, 130.0, 158);
        if (roll > 0.975)
            return TreePicture::DeadTrunk;
        if (roll < (aspens > 0.66 ? 0.75 : 0.05))
            return TreePicture::BareAspen;
        if (roll < (stand > 0.56 ? 0.85 : 0.2))
            return TreePicture::Lodgepole;
        if (roll < (stand < 0.36 ? 0.8 : 0.35))
            return TreePicture::Spruce;
        return scatter(key, 159) > 0.5 ? TreePicture::ConiferA : TreePicture::ConiferB;
    };
    // Young trees among the grown ones there.
    auto grownShare = [land](qint64 key) { return land->underSnow() && scatter(key, 160) < 0.2 ? 0.3 + 0.3 * scatter(key, 168) : 1.0; };
    const double fromDistance = course.isLoop() ? 0.0 : firstDistance;
    const double toDistance = course.isLoop() ? lapLength : lastDistance;
    const auto firstSlot = static_cast<qint64>(std::floor(fromDistance / kTreeSlotM));
    const auto lastSlot = static_cast<qint64>(toDistance / kTreeSlotM);
    for (qint64 slot = firstSlot; slot <= lastSlot; ++slot)
        for (const int side : {-1, 1}) {
            const double slotDistance = static_cast<double>(slot) * kTreeSlotM;
            const double lapSlot = slotDistance < 0.0 && !course.isLoop()
                ? 1.0e7 - slotDistance
                : std::fmod(std::fmod(slotDistance, lapLength) + lapLength, lapLength);
            const qint64 slotKey = static_cast<qint64>(lapSlot / kTreeSlotM) * 2 + (side > 0 ? 1 : 0);
            const QPointF beside = mapPoint(slotDistance, side * (kRoadHalfWidthM + 10.0));
            const TreeKind kind = treesFor(land->coverAt(beside), land->heightAt(beside));
            for (int copy = 0; copy < kind.copies; ++copy) {
                const qint64 key = slotKey * 4 + copy;
                if (scatter(key, 1) > kind.chance)
                    continue;
                const double distance = slotDistance + scatter(key, 2) * kTreeSlotM;
                const double lateral = side * (kRoadHalfWidthM + 3.0 + scatter(key, 3) * kind.reachM);
                const QPointF treeMap = mapPoint(distance, lateral);
                if (!clearOfRoad(onFirstLap(distance, treeMap), kTreeClearanceM))
                    continue;
                // Where the road is cut into rock, only on the hill behind its face.
                constexpr double kRockDeepM = 9.0;
                if (std::abs(lateral) < kRoadHalfWidthM + kRockDeepM
                    && land->barrierAt(std::max(0.0, std::fmod(distance, lapLength)), side > 0) == RaceScenery::Surroundings::Barrier::RockCutting)
                    continue;
                if (std::abs(lateral) > kRealVergeWidthM && treesFor(land->coverAt(treeMap), 0.0).copies == 0)
                    continue;
                constexpr double kCrownClearM = 3.5;
                if (land->nearBuilding(treeMap, kCrownClearM) || openShore(treeMap))
                    continue;
                // None on a face too steep to hold soil, or on the lip of one (its trunk would stand out of the hill).
                constexpr double kSteepestTree = 0.6;
                constexpr double kTreeProbeM = 2.5;
                const double treeRiseEast = land->heightAt(treeMap + QPointF(kTreeProbeM, 0.0)) - land->heightAt(treeMap - QPointF(kTreeProbeM, 0.0));
                const double treeRiseNorth = land->heightAt(treeMap + QPointF(0.0, kTreeProbeM)) - land->heightAt(treeMap - QPointF(0.0, kTreeProbeM));
                if (std::hypot(treeRiseEast, treeRiseNorth) / (2.0 * kTreeProbeM) > kSteepestTree)
                    continue;
                // Where the map has every tree (Paris's street-tree survey) the
                // ones grown here step aside for it; where it has a few (some
                // 600 of Central Park's 18,000) they only keep off their crowns.
                constexpr int kSurveyedTrees = 4;
                const bool surveyed = land->mappedTreesNear(treeMap, 40.0, kSurveyedTrees) >= kSurveyedTrees;
                if (land->nearMappedTree(treeMap, surveyed ? 25.0 : 6.0))
                    continue;
                const bool conifer = scatter(key, 6) < kind.coniferShare;
                const TreePicture picture = inSeason(localTree(houseStyle, conifer, land->coverAt(treeMap) == Cover::Town,
                                                               land->heightAt(treeMap), scatter(key, 7), scatter(key, 5)), treeMap, key);
                const double heightM = (kind.minHeightM + scatter(key, 4) * kind.extraHeightM) * treeHeightShare(picture) * grownShare(key);
                if (!clearOfRoad(onFirstLap(distance, treeMap), kRoadHalfWidthM + 0.8 + lowBranchesM(picture, heightM))
                    || nearSign(treeMap) || crowded(treeMap, crownM(picture, heightM)))
                    continue;
                standing(treeMap, crownM(picture, heightM));
                const double elevationM = std::abs(lateral) > kRealVergeWidthM
                    ? land->heightAt(treeMap)
                    : drawnBeside(distance, side, std::abs(lateral) - kRoadHalfWidthM);
                m_gpuTrees.append({static_cast<float>(treeMap.x()), static_cast<float>(treeMap.y()),
                                   static_cast<float>(elevationM), static_cast<float>(heightM),
                                   static_cast<float>(picture)});
            }
        }
    // Flanders' fields: rows of pollard willows along the ditch by the road,
    // and of poplars a field's width back.
    if (houseStyle == HouseStyle::Flemish) {
        constexpr double kRowM = 90.0;
        for (qint64 row = 0; row < static_cast<qint64>(toDistance / kRowM); ++row)
            for (const int side : {-1, 1}) {
                const qint64 rowKey = row * 2 + (side > 0 ? 1 : 0);
                const double roll = scatter(rowKey, 141);
                const bool willows = roll < 0.3;
                if (!willows && roll > 0.5)
                    continue;
                const double outM = willows ? 4.2 : 38.0 + 30.0 * scatter(rowKey, 142);
                const double apartM = willows ? 9.0 : 11.0;
                for (int place = 0; place < static_cast<int>(kRowM / apartM); ++place) {
                    const qint64 key = rowKey * 16 + place;
                    const double distance = (static_cast<double>(row) * kRowM) + (place + 0.3 * scatter(key, 143)) * apartM;
                    const QPointF treeMap = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                    const Cover around = land->coverAt(treeMap);
                    if ((around != Cover::Farmland && around != Cover::Meadow) || land->nearBuilding(treeMap, 5.0) || nearSign(treeMap)
                        || !clearOfRoad(onFirstLap(distance, treeMap), kRoadHalfWidthM + 2.8))
                        continue;
                    const double heightM = willows ? 4.2 + 1.2 * scatter(key, 144) : 15.0 + 5.0 * scatter(key, 144);
                    const double crownRadiusM = (willows ? 0.3 : 0.13) * heightM;
                    if (crowded(treeMap, crownRadiusM))
                        continue;
                    standing(treeMap, crownRadiusM);
                    m_gpuTrees.append({static_cast<float>(treeMap.x()), static_cast<float>(treeMap.y()),
                                       static_cast<float>(outM < kRealVergeWidthM - kRoadHalfWidthM ? drawnBeside(distance, side, outM) : land->heightAt(treeMap)),
                                       static_cast<float>(heightM),
                                       static_cast<float>(willows ? TreePicture::Willow : TreePicture::Poplar)});
                }
            }
    }
    // The woods back from the road: forests and parks filled as densely as
    // the real ones (Central Park has some 18,000 trees), thinning out to
    // the ground's painted canopy far off.
    if (!m_projected.isEmpty()) {
        constexpr double kWoodsCellM = 20.0;
        constexpr double kFullWoodsM = 250.0;
        constexpr double kWoodsEndM = 900.0;
        double minEast = m_projected.constFirst().x(), maxEast = minEast;
        double minNorth = m_projected.constFirst().y(), maxNorth = minNorth;
        for (const QPointF &point : std::as_const(m_projected)) {
            minEast = std::min(minEast, point.x());
            maxEast = std::max(maxEast, point.x());
            minNorth = std::min(minNorth, point.y());
            maxNorth = std::max(maxNorth, point.y());
        }
        minEast -= kWoodsEndM;
        minNorth -= kWoodsEndM;
        const auto columns = static_cast<qsizetype>(std::ceil((maxEast + kWoodsEndM - minEast) / kWoodsCellM));
        const auto rows = static_cast<qsizetype>(std::ceil((maxNorth + kWoodsEndM - minNorth) / kWoodsCellM));
        // How far each cell is from the road: the road's cells, then a chamfer
        // pass each way.
        QVector<float> fromRoadM(columns * rows, std::numeric_limits<float>::max());
        for (qsizetype index = 1; index < m_projected.size(); ++index) {
            const QPointF a = m_projected.at(index - 1);
            const QPointF b = m_projected.at(index);
            const int steps = std::max(1, static_cast<int>(std::ceil(QLineF(a, b).length() / 5.0)));
            for (int step = 0; step <= steps; ++step) {
                const QPointF at = a + (b - a) * (static_cast<double>(step) / steps);
                const auto column = static_cast<qsizetype>((at.x() - minEast) / kWoodsCellM);
                const auto row = static_cast<qsizetype>((at.y() - minNorth) / kWoodsCellM);
                if (column >= 0 && column < columns && row >= 0 && row < rows)
                    fromRoadM[row * columns + column] = 0.0f;
            }
        }
        constexpr auto kSideM = static_cast<float>(kWoodsCellM);
        const auto kCornerM = static_cast<float>(kWoodsCellM * M_SQRT2);
        for (qsizetype row = 0; row < rows; ++row)
            for (qsizetype column = 0; column < columns; ++column) {
                float &here = fromRoadM[row * columns + column];
                if (column > 0)
                    here = std::min(here, fromRoadM.at(row * columns + column - 1) + kSideM);
                if (row > 0) {
                    here = std::min(here, fromRoadM.at((row - 1) * columns + column) + kSideM);
                    if (column > 0)
                        here = std::min(here, fromRoadM.at((row - 1) * columns + column - 1) + kCornerM);
                    if (column + 1 < columns)
                        here = std::min(here, fromRoadM.at((row - 1) * columns + column + 1) + kCornerM);
                }
            }
        for (qsizetype row = rows - 1; row >= 0; --row)
            for (qsizetype column = columns - 1; column >= 0; --column) {
                float &here = fromRoadM[row * columns + column];
                if (column + 1 < columns)
                    here = std::min(here, fromRoadM.at(row * columns + column + 1) + kSideM);
                if (row + 1 < rows) {
                    here = std::min(here, fromRoadM.at((row + 1) * columns + column) + kSideM);
                    if (column + 1 < columns)
                        here = std::min(here, fromRoadM.at((row + 1) * columns + column + 1) + kCornerM);
                    if (column > 0)
                        here = std::min(here, fromRoadM.at((row + 1) * columns + column - 1) + kCornerM);
                }
            }
        // A park's trees stand in groves and lines, its lawns open: a soft
        // noise 60 m across picks where.
        constexpr double kGroveM = 60.0;
        auto groves = [&](const QPointF &point) {
            const double x = point.x() / kGroveM;
            const double y = point.y() / kGroveM;
            const auto x0 = static_cast<qint64>(std::floor(x));
            const auto y0 = static_cast<qint64>(std::floor(y));
            const double fx = x - static_cast<double>(x0);
            const double fy = y - static_cast<double>(y0);
            auto corner = [](qint64 cx, qint64 cy) { return scatter(cx * 92821 + cy * 68917, 120); };
            const double sx = fx * fx * (3.0 - 2.0 * fx);
            const double sy = fy * fy * (3.0 - 2.0 * fy);
            const double south = corner(x0, y0) + (corner(x0 + 1, y0) - corner(x0, y0)) * sx;
            const double north = corner(x0, y0 + 1) + (corner(x0 + 1, y0 + 1) - corner(x0, y0 + 1)) * sx;
            return south + (north - south) * sy;
        };
        // The hills behind the Riviera's towns are covered in olive trees.
        const bool oliveCountry = houseStyle == HouseStyle::Riviera;
        constexpr double kOlivesFromM = 25.0;
        QVector<QPointF> clearings;
        for (const RaceScenery::Surroundings::Landmark &mark : land->landmarks())
            if (mark.kind != QLatin1String("hairpin") && mark.kind != QLatin1String("placesign"))
                clearings.append(mark.position);
        auto inClearing = [&clearings](const QPointF &point) {
            constexpr double kClearingM = 25.0;
            return std::any_of(clearings.cbegin(), clearings.cend(),
                               [&](const QPointF &mark) { return QLineF(mark, point).length() < kClearingM; });
        };
        for (qsizetype row = 0; row < rows; ++row) {
            noteLoaded(kLoadedGroundPercent + static_cast<int>((kLoadedWoodsPercent - kLoadedGroundPercent) * row / rows));
            for (qsizetype column = 0; column < columns; ++column) {
                const double roadM = fromRoadM.at(row * columns + column);
                if (roadM >= kWoodsEndM)
                    continue;
                const QPointF corner(minEast + static_cast<double>(column) * kWoodsCellM, minNorth + static_cast<double>(row) * kWoodsCellM);
                const Cover cover = land->coverAt(corner + QPointF(kWoodsCellM / 2.0, kWoodsCellM / 2.0));
                const bool forest = cover == Cover::Forest || cover == Cover::Conifer;
                const bool olives = oliveCountry && (cover == Cover::Farmland || cover == Cover::Scrub);
                double spacingM = 0.0;
                double keep = 0.0;
                if (forest) {
                    spacingM = 6.5;
                    keep = 0.85;
                } else if (cover == Cover::Park) {
                    spacingM = 8.0;
                } else if (olives) {
                    spacingM = 8.0;
                } else if (cover == Cover::Scrub) {
                    spacingM = 10.0;
                    keep = 0.3;
                } else {
                    continue;
                }
                // Out past the near woods fewer but bigger trees, as a canopy reads from afar.
                const double near = roadM <= kFullWoodsM ? 1.0 : 1.0 - (roadM - kFullWoodsM) / (kWoodsEndM - kFullWoodsM);
                const double grown = 1.0 + 0.5 * (1.0 - near);
                const auto across = static_cast<int>(std::lround(kWoodsCellM / spacingM));
                const double subM = kWoodsCellM / across;
                for (int i = 0; i < across; ++i)
                    for (int j = 0; j < across; ++j) {
                        const qint64 key = ((static_cast<qint64>(column) * 7919 + static_cast<qint64>(row)) * 131 + i) * 131 + j;
                        const QPointF treeMap = corner + QPointF((i + 0.15 + 0.7 * scatter(key, 121)) * subM, (j + 0.15 + 0.7 * scatter(key, 122)) * subM);
                        double chance = keep;
                        if (cover == Cover::Park) {
                            const double grove = groves(treeMap);
                            chance = grove > 0.55 ? 0.85 : grove > 0.42 ? 0.3 : 0.04;
                        } else if (olives) {
                            // Groves with gaps between them, that keep the sea in sight.
                            chance = land->heightAt(treeMap) < kOlivesFromM ? 0.0 : groves(treeMap) > 0.4 ? 0.75 : 0.08;
                        }
                        chance *= near * near * (2.0 - near) / (grown * grown);
                        if (scatter(key, 123) > chance || land->coverAt(treeMap) != cover)
                            continue;
                        if (roadM < 80.0 && !clearOfRoad(treeMap, kTreeClearanceM + 1.0))
                            continue;
                        if (land->nearBuilding(treeMap, 3.5) || openShore(treeMap) || nearSign(treeMap) || inClearing(treeMap) || land->nearMappedTree(treeMap, 5.0))
                            continue;
                        constexpr double kSteepestWoods = 0.9;
                        constexpr double kProbeM = 3.0;
                        const double riseEast = land->heightAt(treeMap + QPointF(kProbeM, 0.0)) - land->heightAt(treeMap - QPointF(kProbeM, 0.0));
                        const double riseNorth = land->heightAt(treeMap + QPointF(0.0, kProbeM)) - land->heightAt(treeMap - QPointF(0.0, kProbeM));
                        if (std::hypot(riseEast, riseNorth) / (2.0 * kProbeM) > kSteepestWoods)
                            continue;
                        const double elevationM = land->heightAt(treeMap);
                        const TreeKind kind = treesFor(cover, elevationM);
                        const bool conifer = scatter(key, 124) < kind.coniferShare;
                        const TreePicture picture = olives && scatter(key, 125) < 0.94
                            ? TreePicture::Olive
                            : inSeason(localTree(houseStyle, conifer, false, elevationM, scatter(key, 125), scatter(key, 126)), treeMap, key);
                        const double heightM = (olives ? 6.0 + 2.5 * scatter(key, 127) : kind.minHeightM + scatter(key, 127) * kind.extraHeightM)
                            * treeHeightShare(picture) * grown * grownShare(key);
                        if (roadM < 80.0) {
                            if (crowded(treeMap, crownM(picture, heightM)))
                                continue;
                            standing(treeMap, crownM(picture, heightM));
                        }
                        m_gpuTrees.append({static_cast<float>(treeMap.x()), static_cast<float>(treeMap.y()), static_cast<float>(elevationM),
                                           static_cast<float>(heightM), static_cast<float>(picture)});
                    }
            }
        }
    }
    // Where the rock was laid over the ground, on the rock.
    for (GpuTree &tree : m_gpuTrees)
        tree.elevationM = std::max(tree.elevationM, static_cast<float>(m_rock.topOver({tree.eastM, tree.northM}).value_or(-1e6)));
    noteLoaded(kLoadedWoodsPercent);
    // The lie of the ground round each tree, for the shade under it to follow.
    for (GpuTree &tree : m_gpuTrees) {
        constexpr double kStepM = 3.0;
        const QPointF foot(tree.eastM, tree.northM);
        auto groundAt = [&](double east, double north) { return land->heightAt(foot + QPointF(east, north)); };
        const double here = groundAt(0.0, 0.0);
        const double riseEast = (groundAt(kStepM, 0.0) - groundAt(-kStepM, 0.0)) / (2.0 * kStepM);
        const double riseNorth = (groundAt(0.0, kStepM) - groundAt(0.0, -kStepM)) / (2.0 * kStepM);
        double furthestM = 0.0;
        for (int around = 0; around < 8; ++around) {
            const double angle = around * M_PI / 4.0;
            for (const double outM : {3.0, 6.0}) {
                const double east = std::cos(angle) * outM;
                const double north = std::sin(angle) * outM;
                furthestM = std::max(furthestM, std::abs(groundAt(east, north) - (here + riseEast * east + riseNorth * north)));
            }
        }
        tree.riseEast = static_cast<float>(riseEast);
        tree.riseNorth = static_cast<float>(riseNorth);
        tree.even = static_cast<float>(1.0 - std::clamp((furthestM - 0.15) / 0.45, 0.0, 1.0));
    }
    // Leaves falling from the broadleaf trees by the road, from inside the crown.
    for (qsizetype index = 0; index < m_gpuTrees.size(); ++index) {
        const GpuTree &tree = m_gpuTrees.at(index);
        const auto picture = static_cast<TreePicture>(static_cast<int>(tree.picture));
        if (picture != TreePicture::BroadleafA && picture != TreePicture::BroadleafB && picture != TreePicture::Plane
            && picture != TreePicture::Olive && picture != TreePicture::Birch && picture != TreePicture::Lime)
            continue;
        const QPointF treeMap(tree.eastM, tree.northM);
        constexpr double kLeavesReachM = 20.0;
        if (clearOfRoad(treeMap, kRoadHalfWidthM + kLeavesReachM))
            continue;
        static const std::array<QColor, 4> kLeaves{QColor(0x7f, 0xae, 0x3a), QColor(0xc8, 0xb4, 0x3a), QColor(0x9c, 0xb8, 0x4a),
                                                   QColor(0xd0, 0x8a, 0x3a)};
        for (int leaf = 0; leaf < 12; ++leaf) {
            const qint64 leafKey = index * 12 + leaf;
            const double angle = 6.2832 * scatter(leafKey, 80);
            const double outM = tree.heightM * 0.22 * std::sqrt(scatter(leafKey, 81));
            const QPointF from = treeMap + QPointF(std::cos(angle), std::sin(angle)) * outM;
            // Where the wind lays it (leaf.vert): its alpha, the ground there over its tree's foot (-4..4 m).
            const QPointF landing = from + QPointF(kWindEast, kWindNorth) * kLeafDriftM;
            const double dropM = std::clamp(land->heightAt(landing) - tree.elevationM, -4.0, 4.0);
            QColor colour = kLeaves.at(static_cast<std::size_t>(scatter(leafKey, 83) * 3.999));
            colour.setAlphaF(static_cast<float>(dropM / 8.0 + 0.5));
            m_gpuLeaves.append({static_cast<float>(from.x()), static_cast<float>(from.y()), tree.elevationM,
                                static_cast<float>(tree.heightM * (0.45 + 0.2 * scatter(leafKey, 82))), packColour(colour)});
        }
    }
    // Delineator posts every 50 m along open roads, as in the Alps and
    // Provence; none on closed park loops, in towns or beside a barrier.
    // Where snow lies all winter (the Ventoux above Chalet Reynard), a tall
    // yellow and black snow pole on the valley side instead, as many
    // metres out, and none on the side the slope rises from.
    const auto firstPost = static_cast<qint64>(std::ceil(fromDistance / kPostSpacingM));
    const auto lastPost = course.isLoop() ? firstPost - 1 : static_cast<qint64>(toDistance / kPostSpacingM);
    const auto [snowPolesFromM, snowPolesToM] = land->snowPolesM();
    for (qint64 post = firstPost; post <= lastPost; ++post)
        for (const int side : {-1, 1}) {
            const double distance = static_cast<double>(post) * kPostSpacingM;
            const bool snowPole = distance >= snowPolesFromM && distance <= snowPolesToM;
            // In front of a wall or rail (0.7 m out), else a little beyond the verge.
            const bool barrierHere = land->barrierAt(std::max(0.0, distance), side > 0) != RaceScenery::Surroundings::Barrier::None;
            const double outM = !snowPole ? 0.6 : barrierHere ? 0.45 : 1.1;
            const QPointF postMap = mapPoint(distance, side * (kRoadHalfWidthM + outM));
            if (!clearOfRoad(onFirstLap(distance, postMap), kPostClearanceM))
                continue;
            if (snowPole) {
                // Far enough out to be past the bench the road is cut into.
                constexpr double kValleyLookM = 30.0;
                const double here = land->heightAt(mapPoint(distance, side * (kRoadHalfWidthM + kValleyLookM)));
                const double across = land->heightAt(mapPoint(distance, -side * (kRoadHalfWidthM + kValleyLookM)));
                if (here > across)
                    continue;
                constexpr double kPoleFootM = 0.2;
                m_gpuProps.append({static_cast<float>(postMap.x()), static_cast<float>(postMap.y()),
                                   static_cast<float>(lowestUnderFoot(distance, side, postMap, kPoleFootM)),
                                   15.0f});
                continue;
            }
            const Cover around = land->coverAt(mapPoint(distance, side * (kRoadHalfWidthM + 8.0)));
            if (around == Cover::Town || around == Cover::Park || barrierHere)
                continue;
            m_gpuProps.append({static_cast<float>(postMap.x()), static_cast<float>(postMap.y()),
                               static_cast<float>(drawnBeside(distance, side, 0.6)), 0.0f});
        }
    // A prop that faces a way carries it in its kind's fraction (prop.vert).
    auto facing = [](int kind, double yaw) {
        const double turns = std::fmod(std::fmod(yaw / (2.0 * M_PI), 1.0) + 1.0, 1.0);
        return static_cast<float>(kind + 0.01 + 0.44 * turns);
    };
    auto alongRoad = [&](double distance) {
        const QPointF ahead = mapPoint(distance + 1.0, 0.0) - mapPoint(distance - 1.0, 0.0);
        return std::atan2(-ahead.y(), ahead.x());
    };
    // Runs of wooden fence along pastures and fields, a little back from the road.
    constexpr double kFenceSlotM = 45.0;
    constexpr double kFenceRailM = 3.0;
    const auto firstFence = static_cast<qint64>(std::ceil(fromDistance / kFenceSlotM));
    const auto lastFence = static_cast<qint64>(toDistance / kFenceSlotM);
    for (qint64 slot = firstFence; slot <= lastFence; ++slot)
        for (const int side : {-1, 1}) {
            const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
            const double start = static_cast<double>(slot) * kFenceSlotM;
            const Cover around = land->coverAt(mapPoint(start, side * (kRoadHalfWidthM + 10.0)));
            if ((around != Cover::Meadow && around != Cover::Farmland && around != Cover::Scrub) || scatter(key, 61) > 0.3
                || land->barrierAt(std::max(0.0, start), side > 0) != RaceScenery::Surroundings::Barrier::None)
                continue;
            const int rails = 3 + static_cast<int>(scatter(key, 62) * 7.0);
            // In the Alps some pastures keep their old dry stone walls.
            constexpr double kStoneWallShare = 0.4;
            // Flanders parts its fields with clipped hedges as often.
            constexpr double kHedgeShare = 0.6;
            const HouseStyle country = houseStyleNamed(land->houseStyle());
            // Liguria's hillsides stand on them.
            constexpr double kTerraceWallShare = 0.8;
            const int runKind = (country == HouseStyle::Alpine && scatter(key, 63) < kStoneWallShare)
                    || (country == HouseStyle::Riviera && scatter(key, 63) < kTerraceWallShare) ? 23
                : country == HouseStyle::Flemish && scatter(key, 63) < kHedgeShare                 ? 24
                                                                                                  : 2;
            for (int rail = 0; rail < rails; ++rail) {
                const double distance = start + (rail + 0.5) * kFenceRailM;
                if (distance > toDistance)
                    break;
                const QPointF railMap = mapPoint(distance, side * (kRoadHalfWidthM + 2.4));
                if (land->whiteFenceAt(distance) || !clearOfRoad(onFirstLap(distance, railMap), kRoadHalfWidthM + 1.6) || land->nearBuilding(railMap, 2.0)
                    || pavementWidthBeside(distance, side) > 0.0)
                    continue;
                // Each end on the ground (or the verge) under it, the rails sloping between.
                auto groundAt = [&](double along) {
                    return drawnBeside(along, side, 2.4);
                };
                const double startM = groundAt(distance - kFenceRailM / 2.0);
                const double endM = groundAt(distance + kFenceRailM / 2.0);
                // Over a dip, down into it, so its middle is not in the air.
                m_gpuProps.append({static_cast<float>(railMap.x()), static_cast<float>(railMap.y()),
                                   static_cast<float>(std::min((startM + endM) / 2.0, groundAt(distance))), facing(runKind, alongRoad(distance)),
                                   static_cast<float>((endM - startM) / kFenceRailM)});
            }
        }
    // The white fence of the paddocks up the Paterberg, behind the people who line it.
    for (qint64 rail = 0; rail < static_cast<qint64>(std::min(toDistance, lapLength) / kFenceRailM); ++rail) {
        const double distance = (static_cast<double>(rail) + 0.5) * kFenceRailM;
        if (!land->whiteFenceAt(distance))
            continue;
        constexpr double kPaddockOutM = 3.3;
        for (const int side : {-1, 1}) {
            const QPointF railMap = mapPoint(distance, side * (kRoadHalfWidthM + kPaddockOutM));
            if (!clearOfRoad(railMap, kRoadHalfWidthM + kPaddockOutM - 0.8) || land->nearBuilding(railMap, 2.0) || pavementWidthBeside(distance, side) > 0.0)
                continue;
            const double startM = drawnBeside(distance - kFenceRailM / 2.0, side, kPaddockOutM);
            const double endM = drawnBeside(distance + kFenceRailM / 2.0, side, kPaddockOutM);
            m_gpuProps.append({static_cast<float>(railMap.x()), static_cast<float>(railMap.y()),
                               static_cast<float>(std::min((startM + endM) / 2.0, drawnBeside(distance, side, kPaddockOutM))), facing(104, alongRoad(distance)),
                               static_cast<float>((endM - startM) / kFenceRailM)});
        }
    }
    // Vines in rows beside the road where the map has a vineyard (the plain
    // below the Ventoux): rows along the road, a lane between them, from a
    // few metres off the verge to where a row is too small to tell from the
    // vineyard's colour on the ground.
    constexpr double kVineSegmentM = 4.0;
    constexpr double kVineRowGapM = 2.4;
    constexpr int kVineRows = 12;
    constexpr double kFirstVineRowM = 5.0;
    const auto firstVine = static_cast<qint64>(std::ceil(fromDistance / kVineSegmentM));
    const auto lastVine = static_cast<qint64>(toDistance / kVineSegmentM);
    for (qint64 slot = firstVine; slot <= lastVine; ++slot) {
        const double distance = static_cast<double>(slot) * kVineSegmentM;
        const double yaw = alongRoad(distance);
        for (const int side : {-1, 1}) {
            // Most of a stretch is or is not vineyard: probe the middle of the rows first.
            if (land->coverAt(mapPoint(distance, side * (kRoadHalfWidthM + kFirstVineRowM + kVineRows * kVineRowGapM / 2.0)))
                    != Cover::Vineyard
                && land->coverAt(mapPoint(distance, side * (kRoadHalfWidthM + kFirstVineRowM))) != Cover::Vineyard)
                continue;
            for (int row = 0; row < kVineRows; ++row) {
                const double outM = kRoadHalfWidthM + kFirstVineRowM + row * kVineRowGapM;
                const QPointF vineMap = mapPoint(distance, side * outM);
                if (land->coverAt(vineMap) != Cover::Vineyard || land->nearBuilding(vineMap, 4.0)
                    || !clearOfRoad(onFirstLap(distance, vineMap), kRoadHalfWidthM + 3.5))
                    continue;
                // Plants of every sort along a row, either way round; far from the road a plainer sort.
                const qint64 key = slot * 64 + static_cast<qint64>(row) * 2 + (side > 0 ? 1 : 0);
                const double sort = scatter(key, 176);
                const int plants = row > 3 ? 77 : sort < 0.45 ? 11 : sort < 0.7 ? 75 : 76;
                const bool turned = scatter(key, 177) < 0.5;
                const double startM = land->heightAt(mapPoint(distance - kVineSegmentM / 2.0, side * outM));
                const double endM = land->heightAt(mapPoint(distance + kVineSegmentM / 2.0, side * outM));
                m_gpuProps.append({static_cast<float>(vineMap.x()), static_cast<float>(vineMap.y()),
                                   static_cast<float>(std::min((startM + endM) / 2.0, land->heightAt(vineMap))), facing(plants, turned ? yaw + M_PI : yaw),
                                   static_cast<float>((turned ? startM - endM : endM - startM) / kVineSegmentM)});
            }
        }
    }
    // Lavender in rows on Provence's lower fields, a field here and there.
    const HouseStyle country = houseStyleNamed(land->houseStyle());
    // Squares of the map under lavender or vines, for nothing else to stand in.
    QSet<std::pair<int, int>> planted;
    auto plantedSquare = [](const QPointF &at) {
        constexpr double kSquareM = 3.0;
        return std::pair(static_cast<int>(std::floor(at.x() / kSquareM)), static_cast<int>(std::floor(at.y() / kSquareM)));
    };
    auto inTheRows = [&](const QPointF &at) {
        const auto [column, row] = plantedSquare(at);
        for (int across = -1; across <= 1; ++across)
            for (int down = -1; down <= 1; ++down)
                if (planted.contains({column + across, row + down}))
                    return true;
        return false;
    };
    for (const GpuProp &prop : std::as_const(m_gpuProps))
        if (const int kind = static_cast<int>(prop.kind); kind == 11 || kind > 74)
            planted.insert(plantedSquare({prop.eastM, prop.northM}));
    if (country == HouseStyle::Provence) {
        auto field = [&](const QPointF &at) {
            const Cover under = land->coverAt(at);
            return under == Cover::Farmland || under == Cover::Meadow || under == Cover::Scrub;
        };
        QSet<std::pair<int, int>> vines;
        vines.swap(planted);
        constexpr double kRowM = 3.0;
        constexpr double kRowGapM = 1.7;
        constexpr double kFirstRowM = 5.5;
        constexpr int kFieldSegments = 26;
        constexpr double kHighestM = 750.0;   // the real plateaus stop about there
        const auto firstSegment = static_cast<qint64>(std::ceil(fromDistance / kRowM));
        const auto lastSegment = static_cast<qint64>(toDistance / kRowM);
        for (qint64 slot = firstSegment; slot <= lastSegment; ++slot) {
            const double distance = static_cast<double>(slot) * kRowM;
            if (course.elevationAt(std::clamp(distance, firstDistance, lastDistance)) > kHighestM)
                continue;
            for (const int side : {-1, 1}) {
                const qint64 patch = slot / kFieldSegments * 2 + (side > 0 ? 1 : 0);
                if (scatter(patch, 171) > 0.5 || slot % kFieldSegments < 2)
                    continue;
                const int rows = 8 + static_cast<int>(scatter(patch, 172) * 9.0);
                for (int row = 0; row < rows; ++row) {
                    const double outM = kRoadHalfWidthM + kFirstRowM + row * kRowGapM;
                    const QPointF at = mapPoint(distance, side * outM);
                    // Whole rows, not a bush alone at a field's edge.
                    constexpr double kEdgeM = 9.0;
                    if (!field(at) || !field(mapPoint(distance - kEdgeM, side * outM)) || !field(mapPoint(distance + kEdgeM, side * outM))
                        || vines.contains(plantedSquare(at)) || land->nearBuilding(at, 6.0)
                        || !clearOfRoad(onFirstLap(distance, at), kRoadHalfWidthM + 4.0) || crowded(at, 1.6))
                        continue;
                    const double startM = land->heightAt(mapPoint(distance - kRowM / 2.0, side * outM));
                    const double endM = land->heightAt(mapPoint(distance + kRowM / 2.0, side * outM));
                    m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()),
                                       static_cast<float>(std::min((startM + endM) / 2.0, land->heightAt(at))), facing(41, alongRoad(distance)),
                                       static_cast<float>((endM - startM) / kRowM)});
                    planted.insert(plantedSquare(at));
                }
            }
        }
        planted.unite(vines);
    }
    // Camper vans come up days ahead for a place on the great climbs, their
    // awnings out; hives and cairns where nobody parks.
    if (country == HouseStyle::Provence || country == HouseStyle::Alpine) {
        constexpr double kVanSlotM = 95.0;
        constexpr double kVanHalfM = 2.9;
        constexpr double kVanOutM = 6.2;
        const auto lastVan = static_cast<qint64>(std::min(toDistance, lapLength) / kVanSlotM);
        for (qint64 slot = 0; slot <= lastVan; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                const double distance = (static_cast<double>(slot) + 0.1 + 0.8 * scatter(key, 173)) * kVanSlotM;
                const double lateral = side * (kRoadHalfWidthM + kVanOutM);
                const QPointF at = mapPoint(distance, lateral);
                const Cover under = land->coverAt(at);
                const bool bare = under == Cover::Limestone || under == Cover::Rock;
                const double grade = (course.elevationAt(std::min(distance + 60.0, lastDistance)) - course.elevationAt(std::max(distance - 60.0, 0.0))) / 120.0;
                const double roll = scatter(key, 174);
                int kind = -1;
                if (grade > 0.055 && roll < 0.12)
                    kind = scatter(key, 175) < 0.5 ? 42 : 43;
                else if (bare && roll > 0.8)
                    kind = 45;
                else if (country == HouseStyle::Provence && (under == Cover::Farmland || under == Cover::Meadow || under == Cover::Scrub) && roll > 0.8)
                    kind = 46;
                if (kind < 0 || under == Cover::Water || pavementWidthBeside(distance, side) > 0.0
                    || land->barrierAt(distance, side > 0) != RaceScenery::Surroundings::Barrier::None
                    || !clearOfRoad(at, kRoadHalfWidthM + kVanOutM - 0.8) || land->nearBuilding(at, 5.0) || crowded(at, 3.0) || nearSignPosts(at)
                    || inTheRows(at) || inTheRows(mapPoint(distance - 2.5, lateral)) || inTheRows(mapPoint(distance + 2.5, lateral)))
                    continue;
                const double startM = land->heightAt(mapPoint(distance - kVanHalfM, lateral));
                const double endM = land->heightAt(mapPoint(distance + kVanHalfM, lateral));
                // As drawn: the verge runs level from the road, the ground beyond is the land's.
                auto drawnOut = [&](double outM) {
                    return outM < kRealVergeWidthM - kRoadHalfWidthM ? drawnBeside(distance, side, outM)
                                                                     : land->heightAt(mapPoint(distance, side * (kRoadHalfWidthM + outM)));
                };
                const double middleM = drawnOut(kVanOutM);
                const double nearM = drawnOut(kVanOutM - 2.5);
                const double farM = drawnOut(kVanOutM + 1.4);
                constexpr double kLevelAcrossM = 0.4;
                if (std::abs(nearM - farM) > kLevelAcrossM)
                    continue;
                m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(middleM),
                                   facing(kind, alongRoad(distance) + (side > 0 ? 0.0 : M_PI)),
                                   static_cast<float>(side * (endM - startM) / (2.0 * kVanHalfM))});
                for (const double alongM : {-3.0, 0.0, 3.0})
                    planted.insert(plantedSquare(mapPoint(distance + alongM, lateral)));
                if (kind > 43)
                    continue;
                // Its people out in front, or off for a walk.
                constexpr double kPeopleOutM = kVanOutM - 1.7;
                for (const int who : {-1, 1}) {
                    const qint64 person = key * 4 + who;
                    if (scatter(person, 176) > 0.5)
                        continue;
                    // Either side of the table under the awning.
                    const double alongM = distance + side * (who < 0 ? -2.1 : 0.3 + 0.4 * scatter(person, 177));
                    const QPointF spot = mapPoint(alongM, side * (kRoadHalfWidthM + kPeopleOutM));
                    m_gpuProps.append({static_cast<float>(spot.x()), static_cast<float>(spot.y()),
                                       static_cast<float>(drawnBeside(alongM, side, kPeopleOutM)),
                                       facing(30 + (static_cast<int>(scatter(key, 178) * 3.0) + who + 1) % 3,
                                              alongRoad(distance) + (side > 0 ? 0.0 : M_PI) + (scatter(person, 179) - 0.5) * 1.4)});
                }
            }
    }
    // Boulders on bare rock and scree beside the road, fallen from the
    // slopes above: white limestone in Provence, grey rock elsewhere.
    constexpr double kBoulderSlotM = 25.0;
    const bool limestoneCountry = houseStyleNamed(land->houseStyle()) == HouseStyle::Provence;
    const auto firstBoulder = static_cast<qint64>(std::ceil(fromDistance / kBoulderSlotM));
    const auto lastBoulder = static_cast<qint64>(toDistance / kBoulderSlotM);
    for (qint64 slot = firstBoulder; slot <= lastBoulder; ++slot)
        for (const int side : {-1, 1}) {
            const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
            const double distance = static_cast<double>(slot) * kBoulderSlotM + scatter(key, 81) * kBoulderSlotM;
            const double lateral = side * (kRoadHalfWidthM + 5.0 + 40.0 * std::pow(scatter(key, 82), 1.5));
            const QPointF stoneMap = mapPoint(distance, lateral);
            const Cover under = land->coverAt(stoneMap);
            if ((under != Cover::Rock && under != Cover::Limestone) || scatter(key, 83) > 0.55 || inTheRows(stoneMap))
                continue;
            if (!clearOfRoad(onFirstLap(distance, stoneMap), kRoadHalfWidthM + 3.0) || land->nearBuilding(stoneMap, 4.0))
                continue;
            const float kind = limestoneCountry || under == Cover::Limestone ? 7.0f : 8.0f;
            const bool onVerge = std::abs(lateral) < kRealVergeWidthM;
            const double groundM = onVerge ? drawnBeside(distance, side, std::abs(lateral) - kRoadHalfWidthM)
                                           : land->heightAt(stoneMap);
            const QPointF slope = groundSlope(*land, stoneMap);
            const double steepness = std::hypot(slope.x(), slope.y());
            // Nor where the verge's bank and the ground part (a road on a wall over a drop).
            constexpr double kVergeOffGroundM = 0.4;
            // Nor over a fold, where the ground falls away under it more than its slope.
            constexpr double kStoneFootM = 0.4;
            constexpr double kFoldM = 0.12;
            if (steepestNear(*land, stoneMap) > kSteepestScree || std::abs(groundM - land->heightAt(stoneMap)) > kVergeOffGroundM
                || groundM - std::min(lowestUnderFoot(distance, side, stoneMap, kStoneFootM / 2.0),
                                      lowestUnderFoot(distance, side, stoneMap, kStoneFootM)) - steepness * kStoneFootM > kFoldM
                || nearSignPosts(onFirstLap(distance, stoneMap))
                || (onVerge && nearOtherLeg(onFirstLap(distance, stoneMap), std::fmod(distance, lapLength), kRoadHalfWidthM + kVergeBankMaxM,
                                            course.elevationAt(std::clamp(distance, firstDistance, lastDistance)))))
                continue;
            // Laid along the slope (sheared up it), so no side hangs in the air.
            m_gpuProps.append({static_cast<float>(stoneMap.x()), static_cast<float>(stoneMap.y()), static_cast<float>(groundM),
                               steepness < 0.03 ? kind : facing(static_cast<int>(kind), std::atan2(-slope.y(), slope.x())),
                               static_cast<float>(steepness)});
        }
    // Small stones in the grass beside the road, the odd few on the verge:
    // limestone in Provence, grey elsewhere; none on a city's paving or in a mown park.
    constexpr double kStoneSlotM = 6.0;
    const auto firstStone = static_cast<qint64>(std::ceil(fromDistance / kStoneSlotM));
    const auto lastStone = static_cast<qint64>(toDistance / kStoneSlotM);
    for (qint64 slot = firstStone; slot <= lastStone; ++slot)
        for (const int side : {-1, 1}) {
            const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
            const double distance = (static_cast<double>(slot) + scatter(key, 101)) * kStoneSlotM;
            const double lateral = side * (kRoadHalfWidthM + 1.0 + 9.0 * std::pow(scatter(key, 102), 1.4));
            const QPointF stoneMap = mapPoint(distance, lateral);
            const Cover under = land->coverAt(stoneMap);
            double chance = 0.0;
            switch (under) {
            case Cover::Meadow: case Cover::Unknown: case Cover::Scrub: case Cover::Farmland: case Cover::Vineyard: chance = 0.4; break;
            case Cover::Forest: case Cover::Conifer: chance = 0.5; break;
            case Cover::Rock: case Cover::Limestone: chance = 0.7; break;
            default: break;
            }
            if (scatter(key, 103) >= chance || inTheRows(stoneMap) || !clearOfRoad(onFirstLap(distance, stoneMap), kRoadHalfWidthM + 0.6)
                || land->nearBuilding(stoneMap, 2.0))
                continue;
            const float kind = limestoneCountry || under == Cover::Limestone ? 13.0f : 12.0f;
            const bool onVerge = std::abs(lateral) < kRealVergeWidthM;
            const double groundM = onVerge ? drawnBeside(distance, side, std::abs(lateral) - kRoadHalfWidthM)
                                           : land->heightAt(stoneMap);
            const QPointF slope = groundSlope(*land, stoneMap);
            const double steepness = std::hypot(slope.x(), slope.y());
            // Nor where the verge's bank and the ground part (a road on a wall over a drop).
            constexpr double kVergeOffGroundM = 0.4;
            // Nor over a fold, where the ground falls away under it more than its slope.
            constexpr double kStoneFootM = 0.4;
            constexpr double kFoldM = 0.12;
            if (steepestNear(*land, stoneMap) > kSteepestScree || std::abs(groundM - land->heightAt(stoneMap)) > kVergeOffGroundM
                || groundM - std::min(lowestUnderFoot(distance, side, stoneMap, kStoneFootM / 2.0),
                                      lowestUnderFoot(distance, side, stoneMap, kStoneFootM)) - steepness * kStoneFootM > kFoldM
                || nearSignPosts(onFirstLap(distance, stoneMap))
                || (onVerge && nearOtherLeg(onFirstLap(distance, stoneMap), std::fmod(distance, lapLength), kRoadHalfWidthM + kVergeBankMaxM,
                                            course.elevationAt(std::clamp(distance, firstDistance, lastDistance)))))
                continue;
            // Laid along the slope (sheared up it), so no side hangs in the air.
            m_gpuProps.append({static_cast<float>(stoneMap.x()), static_cast<float>(stoneMap.y()), static_cast<float>(groundM),
                               steepness < 0.03 ? kind : facing(static_cast<int>(kind), std::atan2(-slope.y(), slope.x())),
                               static_cast<float>(steepness)});
        }
    // Now and then a fallen trunk by its stump on the forest floor, back from the road.
    constexpr double kLogSlotM = 35.0;
    const auto firstLog = static_cast<qint64>(std::ceil(fromDistance / kLogSlotM));
    const auto lastLog = static_cast<qint64>(toDistance / kLogSlotM);
    for (qint64 slot = firstLog; slot <= lastLog; ++slot)
        for (const int side : {-1, 1}) {
            const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
            const double distance = (static_cast<double>(slot) + scatter(key, 111)) * kLogSlotM;
            const double lateral = side * (kRoadHalfWidthM + 4.0 + 18.0 * scatter(key, 112));
            const QPointF logMap = mapPoint(distance, lateral);
            const Cover under = land->coverAt(logMap);
            if ((under != Cover::Forest && under != Cover::Conifer) || scatter(key, 113) > 0.35
                || !clearOfRoad(onFirstLap(distance, logMap), kRoadHalfWidthM + 3.5) || land->nearBuilding(logMap, 5.0))
                continue;
            // It lies along the slope's level, both ends on the ground.
            constexpr double kHalfLogM = 1.6;
            const double yaw = scatter(key, 114) * 2.0 * M_PI;
            const QPointF along(std::cos(yaw) * kHalfLogM, -std::sin(yaw) * kHalfLogM);
            const double startM = land->heightAt(logMap - along);
            const double endM = land->heightAt(logMap + along);
            // Nor across a dip, its middle in the air.
            constexpr double kLogBridgeM = 0.15;
            if (std::abs(endM - startM) > 1.2 || steepestNear(*land, logMap) > kSteepestScree
                || (startM + endM) / 2.0 - land->heightAt(logMap) > kLogBridgeM)
                continue;
            m_gpuProps.append({static_cast<float>(logMap.x()), static_cast<float>(logMap.y()),
                               static_cast<float>((startM + endM) / 2.0), facing(14, yaw),
                               static_cast<float>((endM - startM) / (2.0 * kHalfLogM))});
        }
    // Outcrops further up and down the bare slopes, so the scree breaks up
    // when seen from across a valley; each on the lowest ground under it.
    constexpr double kOutcropSlotM = 40.0;
    const auto firstOutcrop = static_cast<qint64>(std::ceil(fromDistance / kOutcropSlotM));
    const auto lastOutcrop = static_cast<qint64>(toDistance / kOutcropSlotM);
    for (qint64 slot = firstOutcrop; slot <= lastOutcrop; ++slot)
        for (const int side : {-1, 1}) {
            const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
            const double distance = static_cast<double>(slot) * kOutcropSlotM + scatter(key, 91) * kOutcropSlotM;
            const double lateral = side * (kRoadHalfWidthM + 25.0 + 125.0 * scatter(key, 92));
            const QPointF rockMap = mapPoint(distance, lateral);
            const Cover under = land->coverAt(rockMap);
            if ((under != Cover::Rock && under != Cover::Limestone) || scatter(key, 93) > 0.8)
                continue;
            if (!clearOfRoad(onFirstLap(distance, rockMap), kRoadHalfWidthM + 8.0) || land->nearBuilding(rockMap, 10.0))
                continue;
            // Not on a crag's face, where it would stand out like a shelf;
            // laid along the slope, a little sunk.
            constexpr double kSteepestOutcrop = 0.6;
            const QPointF slope = groundSlope(*land, rockMap);
            const double steepness = std::hypot(slope.x(), slope.y());
            if (steepestNear(*land, rockMap) > kSteepestOutcrop)
                continue;
            const float kind = limestoneCountry || under == Cover::Limestone ? 9.0f : 10.0f;
            m_gpuProps.append({static_cast<float>(rockMap.x()), static_cast<float>(rockMap.y()), static_cast<float>(land->heightAt(rockMap) - 0.3),
                               steepness < 0.03 ? kind : facing(static_cast<int>(kind), std::atan2(-slope.y(), slope.x())),
                               static_cast<float>(steepness)});
        }
    // Round bales of hay left in farm fields, by twos and threes, below the
    // high pastures and away from houses (a city park's meadow is mown, not baled).
    constexpr double kBaleSlotM = 70.0;
    const auto firstBale = static_cast<qint64>(std::ceil(fromDistance / kBaleSlotM));
    const auto lastBale = static_cast<qint64>(toDistance / kBaleSlotM);
    for (qint64 slot = firstBale; slot <= lastBale; ++slot)
        for (const int side : {-1, 1}) {
            const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
            const double start = static_cast<double>(slot) * kBaleSlotM;
            const QPointF field = mapPoint(start, side * (kRoadHalfWidthM + 15.0));
            const Cover around = land->coverAt(field);
            const double chance = around == Cover::Farmland ? 0.4 : 0.0;
            constexpr double kHighestHayM = 1400.0;
            constexpr double kAwayFromHousesM = 60.0;
            if (scatter(key, 63) > chance || land->heightAt(field) > kHighestHayM
                || land->nearBuilding(field, kAwayFromHousesM))
                continue;
            const int bales = 1 + static_cast<int>(scatter(key, 64) * 3.5);
            const double lateral = side * (kRoadHalfWidthM + 6.0 + scatter(key, 65) * 16.0);
            for (int bale = 0; bale < bales; ++bale) {
                const double distance = start + scatter(key * 4 + bale, 66) * 14.0;
                const QPointF baleMap = mapPoint(distance, lateral + side * scatter(key * 4 + bale, 67) * 5.0);
                if (!clearOfRoad(onFirstLap(distance, baleMap), kTreeClearanceM) || land->nearBuilding(baleMap, 3.0)
                    || land->coverAt(baleMap) != around)
                    continue;
                // A round bale is left only where it would not roll: near-flat ground.
                constexpr double kProbeM = 3.0;
                constexpr double kSteepestBaleGrade = 0.08;
                const double eastRise = land->heightAt(baleMap + QPointF(kProbeM, 0)) - land->heightAt(baleMap - QPointF(kProbeM, 0));
                const double northRise = land->heightAt(baleMap + QPointF(0, kProbeM)) - land->heightAt(baleMap - QPointF(0, kProbeM));
                if (std::hypot(eastRise, northRise) / (2.0 * kProbeM) > kSteepestBaleGrade)
                    continue;
                const bool onVerge = std::abs(lateral) < kRealVergeWidthM;
                m_gpuProps.append({static_cast<float>(baleMap.x()), static_cast<float>(baleMap.y()),
                                   static_cast<float>(onVerge ? drawnBeside(distance, side, std::abs(lateral) - kRoadHalfWidthM)
                                                              : land->heightAt(baleMap)), 3.0f});
            }
        }
    // Café and restaurant terraces: tables under parasols in front of them.
    // None where you turn round at the road's end: the camera swings out over the pavement there.
    constexpr double kTurningPlaceM = 13.0;
    const std::optional<QPointF> turningPlace = course.onward().isEmpty() ? std::nullopt
        : std::optional<QPointF>(projectExact(course.isUpAndBack() ? course.lapDistanceM() / 2.0 : course.totalDistanceM()));
    const QVector<RaceScenery::Surroundings::Building> &buildings = land->buildings();
    for (qsizetype index = 0; index < buildings.size(); ++index) {
        const RaceScenery::Surroundings::Building &building = buildings.at(index);
        for (const auto &shop : building.shopfronts) {
            if (shop.kind != 1 && shop.kind != 2)
                continue;
            const qsizetype corners = building.footprint.size();
            const QPointF from = building.footprint.at(shop.wall % corners);
            const QPointF to = building.footprint.at((shop.wall + 1) % corners);
            const QPointF wall = to - from;
            const double wallM = std::hypot(wall.x(), wall.y());
            if (wallM < 1.0)
                continue;
            const QPointF along = wall / wallM;
            const QPointF out(along.y(), -along.x());   // anticlockwise footprint: outwards
            const QPointF middle = from + wall * shop.alongU;
            const int tables = std::clamp(static_cast<int>(shop.widthM / 2.6), 1, 3);
            const int kind = scatter(index, 68) < 0.5 ? 4 : 5;
            for (int table = 0; table < tables; ++table) {
                const double offsetM = (table - (tables - 1) / 2.0) * 2.6;
                const QPointF tableMap = middle + along * offsetM + out * 1.9;
                if (!clearOfRoad(tableMap, kRoadHalfWidthM + 1.2) || (turningPlace && QLineF(tableMap, *turningPlace).length() < kTurningPlaceM))
                    continue;
                // Not in a dip under the street: only the parasol's top would show, lying on the pavement.
                constexpr double kDipM = 1.0;
                if (land->heightAt(tableMap + out * 4.0) - land->heightAt(tableMap) > kDipM)
                    continue;
                m_gpuProps.append({static_cast<float>(tableMap.x()), static_cast<float>(tableMap.y()),
                                   static_cast<float>(land->heightAt(tableMap)), facing(kind, std::atan2(-along.y(), along.x()))});
            }
        }
    }
    const bool flanders = houseStyleNamed(land->houseStyle()) == HouseStyle::Flemish;
    const bool riviera = isRiviera(houseStyleNamed(land->houseStyle()));
    const bool provence = country == HouseStyle::Provence;
    if (flanders || riviera || provence || country == HouseStyle::Alpine) {
        // What a village sets out by the pavement: benches, tubs of geraniums
        // and parked bikes. In the mountains also a trough of spring water,
        // firewood stacked against the houses, a few market stalls where
        // there is room; in Flanders a post box, beers on a barrel, a chip stand;
        // on the Riviera scooters, lemon trees in pots, an ice cream cart; in
        // Provence a game of pétanque.
        auto levelUnder = [&](const QPointF &at, const QPointF &along, double halfM) {
            constexpr double kLevelM = 0.12;
            const double middleM = land->heightAt(at);
            return std::abs(land->heightAt(at + along * halfM) - middleM) < kLevelM
                && std::abs(land->heightAt(at - along * halfM) - middleM) < kLevelM;
        };
        auto put = [&](const QPointF &at, int kind, double yaw) {
            m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(land->heightAt(at)),
                               facing(kind, yaw)});
        };
        QVector<std::pair<QPointF, double>> placed;   // where, and how far each reaches: the route may pass here twice
        auto apart = [&](const QPointF &at, double reachM) {
            return std::none_of(placed.cbegin(), placed.cend(), [&](const auto &other) { return QLineF(other.first, at).length() < other.second + reachM; });
        };
        QVector<QPointF> shopDoors;
        for (const RaceScenery::Surroundings::Building &building : buildings)
            for (const auto &shop : building.shopfronts) {
                const QPointF from = building.footprint.at(shop.wall % building.footprint.size());
                shopDoors.append(from + (building.footprint.at((shop.wall + 1) % building.footprint.size()) - from) * shop.alongU);
            }
        auto beforeShop = [&](const QPointF &at, double clearM) {
            return std::any_of(shopDoors.cbegin(), shopDoors.cend(), [&](const QPointF &door) { return QLineF(door, at).length() < clearM; });
        };
        // Now and then in a village, never two in sight of each other: in Flanders a chip stand, beers by a café.
        constexpr double kChipStandEveryM = 2500.0;
        constexpr double kBeersEveryM = 700.0;
        double nextChipStandM = 0.0;
        auto today = [this](qint64 who, int salt) { return scatter(who + m_marketDay * 1000003, salt); };
        double nextBeersM = 0.0;
        // Up a pass a market is a morning's event; along the Riviera an ice cream cart is a treat.
        constexpr double kMarketEveryM = 2500.0;
        constexpr double kIceCreamEveryM = 6000.0;
        double nextMarketM = 0.0;
        double nextIceCreamM = 1500.0;
        constexpr double kPetanqueEveryM = 1200.0;
        double nextPetanqueM = 0.0;
        constexpr double kStreetSlotM = 11.0;
        constexpr double kBehindFansM = 2.9;   // past the pavement and the two rows of fans on it
        const auto lastStreet = static_cast<qint64>(std::min(toDistance, lapLength) / kStreetSlotM);
        for (qint64 slot = 0; slot <= lastStreet; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                const double distance = (static_cast<double>(slot) + 0.3 + 0.4 * scatter(key, 131)) * kStreetSlotM;
                const double pavementM = pavementWidthBeside(distance, side);
                if (pavementM <= 0.0 || land->barrierAt(distance, side > 0) != RaceScenery::Surroundings::Barrier::None)
                    continue;
                const double yaw = alongRoad(distance) + (side > 0 ? 0.0 : M_PI);
                const QPointF along = mapPoint(distance + 0.5, 0.0) - mapPoint(distance - 0.5, 0.0);
                auto fits = [&](const QPointF &at, double clearM, double halfM) {
                    return clearOfRoad(at, kRoadHalfWidthM + 2.0) && !land->nearBuilding(at, clearM) && !nearSignPosts(at)
                        && !crowded(at, halfM / 2.0) && !beforeShop(at, 4.0 + halfM) && levelUnder(at, along, halfM);
                };
                const double lateral = side * (kRoadHalfWidthM + std::max(pavementM, kBehindFansM) + 0.65);
                const QPointF spot = mapPoint(distance, lateral);
                const QPointF roomySpot = mapPoint(distance, lateral + side * (provence ? 1.5 : 0.8));   // its people on the grass, not in the kerb
                if (flanders && distance >= nextChipStandM) {
                    constexpr double kStandBackM = 1.3;
                    const QPointF at = mapPoint(distance, lateral + side * kStandBackM);
                    if (fits(at, 1.9, 1.8) && apart(at, 2.2)) {
                        put(at, 25, yaw);
                        constexpr double kWaitingBackM = 0.1;
                        const int waiting = static_cast<int>(today(slot, 141) * 4.0);   // from nobody to three, side by side
                        const int first = static_cast<int>(today(slot, 142) * 3.0);
                        for (int customer = 0; customer < waiting; ++customer) {
                            const qint64 who = slot * 4 + customer;
                            const double besideM = (customer - (waiting - 1) / 2.0) * 0.85 + (today(who, 143) - 0.5) * 0.25;
                            put(mapPoint(distance + besideM, lateral + side * (kWaitingBackM - 0.25 * today(who, 144))), 30 + (first + customer) % 3,
                                yaw + M_PI + (today(who, 145) - 0.5) * 0.6);
                        }
                        placed.append({at, 2.2});
                        nextChipStandM = distance + kChipStandEveryM;
                        continue;
                    }
                }
                // Few enough to be an event, on one side of the street.
                constexpr qint64 kVillageMarketEvery = 18;
                if (!flanders && !riviera && slot % kVillageMarketEvery == 4 && distance >= nextMarketM
                    && ((scatter(slot, 134) < 0.5) == (side > 0) || pavementWidthBeside(distance, -side) <= 0.0)) {
                    constexpr double kStallBackM = 1.6;
                    constexpr double kStallEveryM = 3.5;
                    constexpr double kClearOfShopM = 11.0;
                    constexpr double kShopperBackM = 0.62;
                    const double busy = today(slot, 135);   // some markets are quiet, some full
                    if (!apart(mapPoint(distance, lateral + side * kStallBackM), kStallEveryM + 1.5))
                        continue;
                    for (const int stall : {-1, 0, 1}) {
                        const double stallAlong = distance + stall * kStallEveryM;
                        const QPointF at = mapPoint(stallAlong, lateral + side * kStallBackM);
                        if ((stall != 0 && scatter(slot * 4 + stall, 136) < 0.3) || !fits(at, 1.7, 1.2) || beforeShop(at, kClearOfShopM))
                            continue;
                        put(at, 20 + static_cast<int>(scatter(key * 4 + stall, 132) * 2.0), yaw);
                        nextMarketM = distance + kMarketEveryM;
                        placed.append({at, 1.5});
                        for (const int shopper : {-1, 0, 1}) {
                            const qint64 who = (slot * 4 + stall) * 4 + shopper;
                            if (today(who, 137) > 0.1 + 0.9 * busy)
                                continue;
                            put(mapPoint(stallAlong + shopper * 0.85 + (today(who, 138) - 0.5) * 0.3, lateral + side * kShopperBackM),
                                30 + (static_cast<int>(today(slot * 4 + stall, 139) * 3.0) + shopper + 1) % 3, yaw + M_PI + (today(who, 140) - 0.5) * 0.9);
                        }
                    }
                    continue;
                }
                const double roll = scatter(key, 133);
                constexpr double kByCafeM = 25.0;
                const bool beers = flanders && distance >= nextBeersM && beforeShop(spot, kByCafeM);
                const int kind = beers ? 26
                    : flanders    ? (roll < 0.08 ? 16 : roll < 0.24 ? 17 : roll < 0.27 ? 28 : roll < 0.36 ? 22 : -1)
                    : provence    ? (roll < 0.2 ? 16 : roll < 0.46 ? 17 : roll < 0.52 && distance >= nextPetanqueM ? 44 : roll < 0.58 ? 18 : roll < 0.66 ? 22 : -1)
                    : riviera     ? (distance >= nextIceCreamM && side > 0 ? 35 : roll < 0.07 ? 33 : roll < 0.2 ? 34 : roll < 0.25 ? 16 : roll < 0.28 ? 22 : -1)
                                          : (roll < 0.11 ? 16 : roll < 0.36 ? 17 : roll < 0.41 ? 18 : roll < 0.47 ? 22 : -1);
                constexpr double kBenchAndTubM = 2.2;
                const double reachM = kind == 16 || kind == 44 ? kBenchAndTubM : 1.1;
                const bool roomy = kind == 35 || kind == 44;   // with people round it
                const QPointF &stand = roomy ? roomySpot : spot;
                if (kind < 0 || !(roomy ? fits(stand, 1.9, 1.5) : fits(stand, 0.7, 1.0)) || !apart(stand, reachM))
                    continue;
                if (beers) {
                    put(spot, scatter(key, 149) < 0.5 ? 26 : 29, yaw + (scatter(key, 148) - 0.5) * 2.0);
                    nextBeersM = distance + kBeersEveryM;
                } else {
                    put(stand, kind, yaw);
                    if (kind == 35)
                        nextIceCreamM = distance + kIceCreamEveryM;
                    if (kind == 44)
                        nextPetanqueM = distance + kPetanqueEveryM;
                }
                placed.append({stand, reachM});
                if (kind == 16)   // a tub at one end of the bench
                    put(mapPoint(distance + 1.75, lateral), riviera ? 34 : 17, yaw);
            }
        for (const RaceScenery::Surroundings::Building &building : buildings) {
            constexpr double kLogsNearM = 40.0;
            if (flanders || building.heightM > 13.0 || clearOfRoad(building.centre, kLogsNearM))
                continue;
            for (qsizetype wall = 0; wall < building.footprint.size(); ++wall) {
                const qint64 key = static_cast<qint64>(building.house) * 16 + wall;
                const QPointF from = building.footprint.at(wall);
                const QPointF edge = building.footprint.at((wall + 1) % building.footprint.size()) - from;
                const double wallM = std::hypot(edge.x(), edge.y());
                if (wallM < (riviera || provence ? 6.5 : 5.0) || building.wallHidden(wall) || scatter(key, 134) > 0.3
                    || std::any_of(building.shopfronts.cbegin(), building.shopfronts.cend(), [&](const auto &shop) { return shop.wall == wall; }))
                    continue;
                const QPointF along = edge / wallM;
                const QPointF out(along.y(), -along.x());
                // Between two windows' columns, off the middle of either.
                const int across = std::max(1, static_cast<int>(wallM / 3.2));
                const double alongM = across < 2 ? wallM / 2.0 : wallM / across * (1 + static_cast<int>(scatter(key, 135) * (across - 1)));
                const double kLogsOutM = riviera || provence ? 0.12 : 0.42;
                const QPointF at = from + along * alongM + out * kLogsOutM;
                if (clearOfRoad(at, kRoadHalfWidthM + 2.6) && !land->nearBuilding(at + out * 0.6, 0.3) && levelUnder(at, along, 1.0)
                    && apart(at, 0.8))
                    put(at, riviera || provence ? 37 : 19, std::atan2(-along.y(), along.x()) + M_PI);   // its cut ends, or its flowers, out
            }
        }
    }
    // A city's park on a fine day, set back from the road: benches, picnics,
    // squirrels; on Mont-Royal the Sunday drummers, a dock of bikes, a food truck;
    // hot dogs, music and chess in New York; a painter, bills and crêpes in Paris.
    if (!course.onWater() && (country == HouseStyle::Montreal || country == HouseStyle::NewYork || country == HouseStyle::Paris)) {
        // The town's own: how many a lap, spread along it.
        struct Special {
            int kind;
            double reachM;
            int aLap;
        };
        constexpr int kWalkers = 73;
        const std::vector<Special> specials = country == HouseStyle::Montreal ? std::vector<Special>{{52, 1.9, 1}, {51, 2.7, 3}, {53, 3.0, 2}, {kWalkers, 1.4, 6}}
            : country == HouseStyle::NewYork                                  ? std::vector<Special>{{57, 1.2, 2}, {55, 1.6, 3}, {58, 1.4, 2}, {kWalkers, 1.4, 6}}
                                                                              : std::vector<Special>{{60, 1.1, 1}, {56, 1.6, 2}, {61, 0.9, 2}, {62, 0.8, 2}, {kWalkers, 1.4, 4}};
        std::vector<int> placedOf(specials.size(), 0);
        constexpr double kParkSlotM = 19.0;
        const auto lastPark = static_cast<qint64>(std::min(toDistance, lapLength) / kParkSlotM);
        QVector<std::pair<QPointF, double>> set;
        // What already stands there, by squares of the map: posts, lamps and fences.
        constexpr double kSquareM = 4.0;
        QMultiHash<std::pair<int, int>, QPointF> standingBy;
        auto squareOf = [](const QPointF &at) {
            return std::pair(static_cast<int>(std::floor(at.x() / kSquareM)), static_cast<int>(std::floor(at.y() / kSquareM)));
        };
        for (const GpuProp &prop : std::as_const(m_gpuProps))
            if (static_cast<int>(prop.kind) < 3)
                standingBy.insert(squareOf({prop.eastM, prop.northM}), {prop.eastM, prop.northM});
        auto taken = [&](const QPointF &at, double reachM) {
            const auto [column, row] = squareOf(at);
            for (int across = -1; across <= 1; ++across)
                for (int down = -1; down <= 1; ++down)
                    for (const QPointF &other : standingBy.values({column + across, row + down}))
                        if (QLineF(other, at).length() < reachM + 0.6)
                            return true;
            return false;
        };
        for (qint64 slot = 0; slot <= lastPark; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                const double roll = scatter(key, 181);
                // Runs of lively lawn, quiet woods between.
                const bool lively = scatter(slot / 8 * 2 + (side > 0 ? 1 : 0), 182) < 0.45;
                const double distance = (static_cast<double>(slot) + 0.2 + 0.6 * scatter(key, 184)) * kParkSlotM;
                // The first of the town's own that is due by here; it waits for a place that suits it.
                std::size_t due = 0;
                auto dueAtM = [&](std::size_t index) {
                    const double share = (placedOf.at(index) + 0.1 + 0.6 * scatter(static_cast<qint64>(index), 187)) / specials.at(index).aLap;
                    return placedOf.at(index) < specials.at(index).aLap ? share * lapLength : std::numeric_limits<double>::infinity();
                };
                while (due < specials.size() && dueAtM(due) > distance)
                    ++due;
                const bool special = due < specials.size();
                const bool walkers = special && specials.at(due).kind == kWalkers;
                constexpr int kBench = 70;
                const double company = scatter(key, 188);
                const int kind = walkers           ? (company < 0.35 ? 72 : company < 0.75 ? 73 : company < 0.93 ? 74 : 59)
                    : special                      ? specials.at(due).kind
                    : roll < (lively ? 0.09 : 0.03) ? kBench
                    : lively && roll < 0.115       ? 49
                    : lively && roll < 0.14        ? 50
                    : roll > 0.86                  ? 54
                                                   : -1;
                if (kind < 0)
                    continue;
                const double reachM = special ? specials.at(due).reachM : kind == 54 ? 0.3 : kind == kBench ? 1.1 : 1.6;
                const double outM = kind == 54 ? 2.4 + 4.0 * scatter(key, 183) : kind == 49 || kind == 50 ? 7.0 + 9.0 * scatter(key, 183) : 5.4 + 0.6 * reachM;
                const QPointF at = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                const Cover under = land->coverAt(at);
                const bool wooded = under == Cover::Forest || under == Cover::Conifer;
                // As drawn: the verge runs level from the road, the ground beyond is the land's.
                auto drawnAt = [&](double alongM, double fromRoadM) {
                    return fromRoadM < kRealVergeWidthM - kRoadHalfWidthM ? drawnBeside(distance + alongM, side, fromRoadM)
                                                                          : land->heightAt(mapPoint(distance + alongM, side * (kRoadHalfWidthM + fromRoadM)));
                };
                const double middleM = drawnAt(0.0, outM);
                const double behindM = drawnAt(-reachM, outM);
                const double aheadM = drawnAt(reachM, outM);
                const double rise = (aheadM - behindM) / (2.0 * reachM);
                const bool turned = kind == 49 || kind == 50 || kind == 54;
                // It leans with the road's slope, but not across it.
                constexpr double kLevelM = 0.12;
                constexpr double kSteepestLean = 0.08;
                const bool level = std::abs((aheadM + behindM) / 2.0 - middleM) < kLevelM && std::abs(drawnAt(0.0, outM - 0.6 * reachM) - middleM) < kLevelM
                    && std::abs(drawnAt(0.0, outM + 0.6 * reachM) - middleM) < kLevelM
                    && std::abs(rise) < (turned ? kLevelM / reachM : kSteepestLean);
                // Nothing big behind a fence.
                const bool fenced = special && (taken(mapPoint(distance, side * (kRoadHalfWidthM + 1.5)), 1.5) || taken(mapPoint(distance, side * (kRoadHalfWidthM + 4.0)), 1.5));
                if ((under != Cover::Park && under != Cover::Meadow && !(wooded && (kind == 54 || kind == kBench || walkers))) || !level || fenced || taken(at, reachM)
                    || land->barrierAt(distance, side > 0) != RaceScenery::Surroundings::Barrier::None
                    || pavementWidthBeside(distance, side) > 0.0 || !clearOfRoad(at, kRoadHalfWidthM + outM - 0.8) || land->nearBuilding(at, reachM + 1.5)
                    || crowded(at, reachM) || nearSignPosts(at) || onTrail(at, reachM + 0.6) || inTheRows(at)
                    || std::any_of(set.cbegin(), set.cend(), [&](const auto &other) { return QLineF(other.first, at).length() < other.second + reachM; }))
                    continue;
                // A walk needs its whole length straight, even and free.
                constexpr double kWalkM = 8.0;   // prop.vert's, either way
                if (walkers) {
                    const QPointF ahead = mapPoint(distance + 0.5, side * (kRoadHalfWidthM + outM)) - mapPoint(distance - 0.5, side * (kRoadHalfWidthM + outM));
                    const QPointF along = ahead / std::max(0.01, std::hypot(ahead.x(), ahead.y()));
                    bool free = true;
                    constexpr int kReachM = 9;
                    for (int stepM = -kReachM; free && stepM <= kReachM; ++stepM) {
                        const QPointF there = at + along * stepM;
                        const QPointF beside = mapPoint(distance + stepM, side * (kRoadHalfWidthM + outM));
                        free = QLineF(there, beside).length() < 0.6 && std::abs(drawnAt(stepM, outM) - middleM - stepM * rise) < kLevelM && !crowded(there, 0.8)
                            && !taken(there, 0.6) && !land->nearBuilding(there, 1.5) && land->coverAt(there) != Cover::Water
                            && std::none_of(set.cbegin(), set.cend(), [&](const auto &other) { return QLineF(other.first, there).length() < other.second + 0.9; });
                    }
                    if (!free)
                        continue;
                    for (const double stepM : {-kWalkM, -kWalkM / 2.0, kWalkM / 2.0, kWalkM})
                        set.append({at + along * stepM, reachM});
                }
                if (special)
                    ++placedOf.at(due);
                set.append({at, reachM});
                const double turn = kind == 54 ? scatter(key, 185) * 2.0 * M_PI : kind == 49 || kind == 50 ? (scatter(key, 185) - 0.5) * 2.0 : 0.0;
                m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()),
                                   static_cast<float>(middleM), facing(kind, alongRoad(distance) + (side > 0 ? 0.0 : M_PI) + turn),
                                   turned ? 0.0f : static_cast<float>(side * rise)});
                // Most benches are free.
                if (kind == kBench && scatter(key, 186) < 0.35) {
                    const std::array<int, 3> sitters{47, 48, 71};
                    GpuProp who = m_gpuProps.constLast();
                    who.kind += static_cast<float>(sitters.at(static_cast<std::size_t>(scatter(key, 189) * 2.999)) - kBench);
                    m_gpuProps.append(who);
                }
            }
        // No stone in anybody's way.
        QMultiHash<std::pair<int, int>, std::pair<QPointF, double>> kept;
        for (const auto &spot : std::as_const(set))
            kept.insert(squareOf(spot.first), spot);
        m_gpuProps.removeIf([&](const GpuProp &prop) {
            const int kind = static_cast<int>(prop.kind);
            if (kind != 12 && kind != 13)
                return false;
            const QPointF at(prop.eastM, prop.northM);
            const auto [column, row] = squareOf(at);
            for (int across = -1; across <= 1; ++across)
                for (int down = -1; down <= 1; ++down)
                    for (const auto &[middle, reachM] : kept.values({column + across, row + down}))
                        if (QLineF(middle, at).length() < reachM + 0.3)
                            return true;
            return false;
        });
    }
    setRacecourseAndMill();
    m_gpuProps += trailPartiesNow();
    gpuBuildings();   // and the flowers at their windows
    m_gpuProps += m_windowBoxes;
    if (!course.onWater()) {
        // Barriers in front of the crowd, at the start and up to the finish.
        constexpr double kBarrierM = 2.4;
        constexpr double kHomeStraightM = 130.0;
        constexpr double kAfterStartM = 36.0;
        constexpr double kArchM = 1.5;   // room for the arch's legs
        constexpr double kKerbHighM = kKerbM / kElevationScale;
        const double outM = land->underSnow() ? 1.95 : 0.42;   // behind the ploughed bank
        const double lineM = course.isLoop() ? lapLength : course.totalDistanceM();
        auto barriers = [&](double fromM, double untilM) {
            const auto count = static_cast<int>((untilM - fromM) / kBarrierM);
            for (int index = 0; index < count; ++index)
                for (const int side : {-1, 1}) {
                    const double distance = fromM + (index + 0.5) * kBarrierM;
                    const QPointF at = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                    if (std::abs(distance) < kArchM || std::abs(distance - lineM) < kArchM || vergeRoomM(distance, side) < kRoadHalfWidthM + outM + 0.4
                        || land->barrierAt(std::clamp(distance, 0.0, lineM), side > 0) != RaceScenery::Surroundings::Barrier::None
                        || land->nearBuilding(at, 0.4) || land->coverAt(at) == Cover::Water || !clearOfRoad(at, kRoadHalfWidthM - 1.2))   // another leg's road; this one is drawn smoother than it was mapped
                        continue;
                    const bool onPavement = outM < pavementWidthBeside(distance, side);
                    auto footM = [&](double alongM) {
                        return onPavement ? course.elevationAt(std::clamp(distance + alongM, firstDistance, lastDistance)) + kKerbHighM
                                          : drawnBeside(distance + alongM, side, outM);
                    };
                    const double behindM = footM(-kBarrierM / 2.0);
                    const double aheadM = footM(kBarrierM / 2.0);
                    if (std::abs(aheadM - behindM) > 0.4 * kBarrierM)
                        continue;
                    m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(std::min((behindM + aheadM) / 2.0, footM(0.0))),
                                       facing(index / 4 % 2 == 0 ? 94 : 93, alongRoad(distance)), static_cast<float>((aheadM - behindM) / kBarrierM)});
                }
        };
        barriers(course.isLoop() ? 0.0 : std::max(firstDistance, -16.0), kAfterStartM);
        barriers(lineM - kHomeStraightM, course.isLoop() ? lineM : std::min(lastDistance, lineM + 12.0));
    }
    // Something in the sky up the road, on a fine day: hot-air balloons, or paragliders off the great climbs.
    if (country != HouseStyle::NewYork) {
        constexpr int kParagliders = 97;
        const bool offTheMountain = !course.isLoop() && (country == HouseStyle::Alpine || country == HouseStyle::Provence);
        constexpr std::array<double, 2> kFromShares{0.12, 0.6};
        const double aheadM = offTheMountain ? 260.0 : 400.0;
        constexpr double kStepM = 30.0;
        // One pair of paragliders on a whole climb, so they stay a treat.
        const std::size_t sights = offTheMountain ? 1 : kFromShares.size();
        for (std::size_t which = 0; which < sights; ++which) {
            const double roadM = std::min(toDistance, lapLength);
            constexpr double kOverShare = 0.38;
            for (int place = 0; place < static_cast<int>(kOverShare * roadM / kStepM); ++place) {
                const double distance = kFromShares.at(which) * roadM + place * kStepM;
                const QPointF from = mapPoint(distance, 0.0);
                const QPointF toward = mapPoint(std::min(lastDistance, distance + 160.0), 0.0) - from;
                const double length = std::hypot(toward.x(), toward.y());
                if (length < 120.0)   // on a bend, where it would soon be behind you
                    continue;
                const QPointF ahead = toward / length;
                const QPointF at = from + ahead * aheadM + QPointF(ahead.y(), -ahead.x()) * (which == 0 ? -0.2 : 0.21) * aheadM;
                const double upM = course.elevationAt(distance) + (offTheMountain ? 34.0 : 32.0);
                // Clear of the ground it hangs over, and seen from the road.
                bool clear = true;
                constexpr double kOpenM = 200.0;
                for (int near = 1; clear && near <= 10; ++near) {
                    const Cover under = land->coverAt(from + (at - from) * (kOpenM * near / (10.0 * aheadM)));
                    clear = under != Cover::Forest && under != Cover::Conifer && under != Cover::Town;
                }
                constexpr int kSteps = 12;
                for (int step = 1; clear && step <= kSteps; ++step) {
                    const double share = static_cast<double>(step) / kSteps;
                    clear = land->heightAt(from + (at - from) * share) < course.elevationAt(distance) + (upM - course.elevationAt(distance)) * share + 2.0;
                }
                for (int way = 0; clear && way < 8; ++way) {
                    const double angle = way * M_PI / 4.0;
                    clear = land->heightAt(at + QPointF(std::cos(angle), std::sin(angle)) * 50.0) < upM - 8.0;
                }
                if (!clear)
                    continue;
                m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(upM),
                                   facing(offTheMountain ? kParagliders : which == 0 ? 95 : 96, 2.0 * M_PI * scatter(static_cast<qint64>(which), 241))});
                break;
            }
        }
    }
    if (!course.onWater() && (country == HouseStyle::NewYork || country == HouseStyle::Paris)) {
        // Hired boats and swans on the lakes beside the road.
        constexpr double kLakeSlotM = 90.0;
        constexpr double kOpenM = 8.0;
        constexpr double kOffLandmarksM = 24.0;
        constexpr double kApartM = 110.0;
        QVector<QPointF> afloat;
        const auto lastLake = static_cast<qint64>(std::min(toDistance, lapLength) / kLakeSlotM);
        for (qint64 slot = 0; slot <= lastLake; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                const double distance = (static_cast<double>(slot) + scatter(key, 231)) * kLakeSlotM;
                constexpr int kSteps = 13;
                for (int step = 0; step < kSteps; ++step) {
                    const double outM = 10.0 + 12.0 * scatter(key, 232) + 6.0 * step;
                    const QPointF at = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                    bool open = clearOfRoad(at, kRoadHalfWidthM + kOpenM) && !land->nearBuilding(at, kOpenM);
                    for (int way = 0; open && way < 8; ++way) {
                        const double angle = way * M_PI / 4.0;
                        open = land->coverAt(at + QPointF(std::cos(angle), std::sin(angle)) * kOpenM) == Cover::Water;
                    }
                    if (!open || land->coverAt(at) != Cover::Water
                        || std::any_of(afloat.cbegin(), afloat.cend(), [&](const QPointF &other) { return QLineF(other, at).length() < kApartM; })
                        || std::any_of(land->landmarks().cbegin(), land->landmarks().cend(),
                                       [&](const auto &mark) { return QLineF(mark.position, at).length() < kOffLandmarksM; }))
                        continue;
                    afloat.append(at);
                    m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(land->heightAt(at)),
                                       facing(scatter(key, 233) < 0.55 ? 84 : 85, scatter(key, 234) * 2.0 * M_PI)});
                    break;
                }
            }
    }
    // On the banks of a rowing course: shells on their racks, small stands towards the finish, coaches.
    if (course.onWater()) {
        constexpr double kBankSlotM = 12.0;
        const auto lastBank = static_cast<qint64>(std::min(toDistance, lapLength) / kBankSlotM);
        for (qint64 slot = 0; slot <= lastBank; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                const double roll = scatter(key, 191);
                const double distance = (static_cast<double>(slot) + 0.5) * kBankSlotM;
                const bool finish = distance > lapLength - 260.0;
                const std::array<int, 3> stands{64, 68, 69};
                const int kind = finish ? (roll < 0.5 ? -1 : stands.at(static_cast<std::size_t>(slot + (side > 0 ? 1 : 0)) % stands.size())) : roll < 0.04 ? 63 : roll < 0.05 ? 65 : roll < 0.1 ? 70 : roll < 0.115 ? 47 : roll < 0.135 ? 50 : -1;
                if (kind < 0)
                    continue;
                const double reachM = finish ? 3.4 : kind == 63 ? 4.0 : 1.4;
                constexpr int kBankSteps = 100;
                for (int step = 0; step < kBankSteps; ++step) {
                    const double outM = 10.0 + 1.5 * step;
                    if (land->coverAt(mapPoint(distance, side * outM)) == Cover::Water)
                        continue;
                    const double fromM = outM + 2.5 + 0.5 * reachM;
                    const QPointF at = mapPoint(distance, side * fromM);
                    const QPointF along = mapPoint(distance + 0.5, 0.0) - mapPoint(distance - 0.5, 0.0);
                    const double middleM = land->heightAt(at);
                    const bool level = std::abs(land->heightAt(at + along * reachM) - middleM) < 0.3
                        && std::abs(land->heightAt(at - along * reachM) - middleM) < 0.3;
                    if (level && land->coverAt(at + along * reachM) != Cover::Water && land->coverAt(at - along * reachM) != Cover::Water
                        && land->coverAt(at) != Cover::Water && !land->nearBuilding(at, reachM + 1.0) && !crowded(at, reachM))
                        for (const int part : {kind, kind == 47 ? 70 : -1})   // who sits there, and their bench
                            if (part >= 0)
                                m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(middleM),
                                                   facing(part, alongRoad(distance) + (side > 0 ? 0.0 : M_PI))});
                    break;
                }
            }
        // On the water outside the lanes: geese, and now and then a coach's launch going along.
        constexpr double kAfloatSlotM = 70.0;
        double lanesEndM[2] = {0.0, 0.0};
        for (int lane = 0; lane < RaceSimulation::kMaxLanes; ++lane) {
            const double lateral = RaceSimulation::laneLateralM(lane);
            lanesEndM[lateral > 0.0 ? 1 : 0] = std::max(lanesEndM[lateral > 0.0 ? 1 : 0], std::abs(lateral) + RaceSimulation::kLaneWidthM / 2.0);
        }
        const auto lastAfloat = static_cast<qint64>(std::min(toDistance, lapLength) / kAfloatSlotM);
        for (qint64 slot = 0; slot <= lastAfloat; ++slot) {
            const int side = slot % 2 == 0 ? 1 : -1;
            const bool launch = slot % 14 == 1;
            if (!launch && scatter(slot, 193) > 0.25)
                continue;
            const double distance = (static_cast<double>(slot) + 0.2 + 0.6 * scatter(slot, 192)) * kAfloatSlotM;
            // Between the outer lane and the bank, where there is room.
            const double roomM = launch ? 3.5 : 2.5;
            const double outM = lanesEndM[side > 0 ? 1 : 0] + roomM + 3.0 * scatter(slot, 194);
            const QPointF at = mapPoint(distance, side * outM);
            if (std::all_of(std::cbegin(kAround), std::cend(kAround), [&](const QPointF &step) { return land->coverAt(at + step * roomM) == Cover::Water; }))
                m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(course.elevationAt(std::min(distance, lastDistance))),
                                   facing(launch ? 66 : 67, alongRoad(distance) + (launch ? 0.0 : (scatter(slot, 195) - 0.5) * 2.0))});
        }
    }
    if (land->underSnow()) {
        // Round the frozen lake: people skating, a fishing hut out on the
        // ice; others warming up at a fire and log cabins by the road.
        constexpr double kSlotM = 30.0;
        constexpr double kLookM = 150.0;
        auto allCover = [&](const QPointF &at, double reachM, bool water) {
            return (land->coverAt(at) == Cover::Water) == water
                && std::all_of(std::cbegin(kAround), std::cend(kAround), [&](const QPointF &step) { return (land->coverAt(at + step * reachM) == Cover::Water) == water; });
        };
        auto levelAround = [&](const QPointF &at, double reachM, double withinM) {
            const double middleM = land->heightAt(at);
            return std::all_of(std::cbegin(kAround), std::cend(kAround), [&](const QPointF &step) { return std::abs(land->heightAt(at + step * reachM) - middleM) < withinM; });
        };
        auto put = [&](const QPointF &at, int kind, double yaw) {
            m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(land->heightAt(at)), facing(kind, yaw)});
        };
        // In sight as you ride up to it: not behind a rise, down a bank or behind trees.
        auto inSight = [&](double distance, double lateral) {
            constexpr double kEyeUpM = 2.2;
            constexpr double kTopUpM = 1.0;
            constexpr int kLooks = 16;
            const QPointF at = mapPoint(distance, lateral);
            for (const double back : {1.0, 1.6}) {   // well inside the camera's view, and earlier
                const double eyeAtM = std::max(0.0, distance - back * std::abs(lateral) - 10.0);
                const QPointF eye = mapPoint(eyeAtM, 0.0);
                const double eyeM = course.elevationAt(eyeAtM) + kEyeUpM;
                const double topM = land->heightAt(at) + kTopUpM;
                for (int look = 1; look < kLooks; ++look) {
                    const double share = static_cast<double>(look) / kLooks;
                    const QPointF under = eye + (at - eye) * share;
                    if (land->heightAt(under) > eyeM + (topM - eyeM) * share || crowded(under, 0.5))
                        return false;
                }
            }
            return true;
        };
        double nextSkatersM = 0.0;
        double nextHutM = 0.0;
        constexpr double kPloughFromM = 1200.0;
        bool ploughSet = false;   // one a lap
        // Three fires a lap, one in each third of it.
        constexpr int kFires = 3;
        int fires = 0;
        double nextFireM = 500.0;
        double nextCabinM = 400.0;
        const auto lastSlotHere = static_cast<qint64>(std::min(toDistance, lapLength) / kSlotM);
        for (qint64 slot = 0; slot <= lastSlotHere; ++slot)
            for (const int side : {-1, 1}) {
                const double distance = (static_cast<double>(slot) + 0.5) * kSlotM;
                const double yaw = alongRoad(distance) + (side > 0 ? 0.0 : M_PI);
                double shoreM = 0.0;
                for (int look = 0; look < static_cast<int>(kLookM / 4.0) && shoreM <= 0.0; ++look) {
                    const double outM = kRoadHalfWidthM + 6.0 + 4.0 * look;
                    if (land->coverAt(mapPoint(distance, side * outM)) == Cover::Water)
                        shoreM = outM;
                }
                if (shoreM > 0.0) {
                    // Out on the ice, and back on the shore, where it can be seen from the road.
                    auto firstSpot = [&](std::initializer_list<double> outs, double reachM, bool onIce) {
                        for (const double outM : outs) {
                            const double lateral = side * (shoreM + outM);
                            const QPointF at = mapPoint(distance, lateral);
                            if (allCover(at, reachM, onIce) && inSight(distance, lateral)
                                && (onIce || (clearOfRoad(at, kRoadHalfWidthM + 5.0) && levelAround(at, 2.0, 0.6) && !crowded(at, 2.5))))
                                return std::optional(at);
                        }
                        return std::optional<QPointF>();
                    };
                    if (const auto rink = distance >= nextSkatersM ? firstSpot({12.0, 20.0, 30.0, 42.0}, 8.0, true) : std::nullopt) {
                        put(*rink, 79, yaw);
                        nextSkatersM = distance + 800.0 + 700.0 * scatter(slot, 149);
                    } else if (const auto hut = distance >= nextHutM ? firstSpot({14.0, 24.0, 36.0}, 5.0, true) : std::nullopt) {
                        put(*hut, 81, yaw + (scatter(slot, 150) - 0.5) * 1.6);
                        nextHutM = distance + 600.0 + 700.0 * scatter(slot, 151);
                    }
                }
                // A fire in a clearing by the road, close enough to see who is round it.
                for (const double outM : {9.0, 11.0, 14.0}) {
                    const double lateral = side * (kRoadHalfWidthM + outM);
                    const QPointF fire = mapPoint(distance, lateral);
                    if (fires == kFires || distance < nextFireM || !allCover(fire, 3.0, false) || !clearOfRoad(fire, kRoadHalfWidthM + 6.0) || !levelAround(fire, 2.0, 0.6)
                        || land->nearBuilding(fire, 12.0) || crowded(fire, 3.0) || !inSight(distance, lateral))
                        continue;
                    put(fire, 78, yaw);
                    standing(fire, 3.0);
                    ++fires;
                    nextFireM = lapLength * (fires + 0.5 * scatter(slot, 153)) / kFires;
                }
                // The snowplough, drawn up off the road.
                constexpr double kPloughOutM = 4.6;
                if (const double lateral = side * (kRoadHalfWidthM + kPloughOutM); side > 0 && !ploughSet && distance >= kPloughFromM) {
                    const QPointF plough = mapPoint(distance, lateral);
                    bool clear = clearOfRoad(plough, kRoadHalfWidthM + 3.0) && levelAround(plough, 3.0, 0.4) && !land->nearBuilding(plough, 6.0) && !crowded(plough, 3.0)
                        && allCover(plough, 4.0, false) && land->barrierAt(distance, true) == RaceScenery::Surroundings::Barrier::None;
                    for (const double stepM : {-4.0, 4.0})
                        clear = clear && !crowded(mapPoint(distance + stepM, lateral), 2.0) && clearOfRoad(mapPoint(distance + stepM, lateral), kRoadHalfWidthM + 3.0);
                    if (clear) {
                        put(plough, 89, yaw);
                        standing(plough, 4.0);
                        ploughSet = true;
                    }
                }
                constexpr double kCabinReachM = 5.0;
                for (const double outM : {15.0, 19.0, 24.0}) {
                    const QPointF cabin = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                    if (distance < nextCabinM || !allCover(cabin, kCabinReachM, false) || !clearOfRoad(cabin, kRoadHalfWidthM + 9.0)
                        || !levelAround(cabin, 4.0, 0.9) || land->nearBuilding(cabin, 12.0) || crowded(cabin, kCabinReachM))
                        continue;
                    put(cabin, 80, yaw);
                    // Somebody is in: smoke from its chimney (GpuShapes' frozenLake()).
                    const QPointF across(std::cos(yaw), -std::sin(yaw));
                    const QPointF back(-std::sin(yaw), -std::cos(yaw));
                    put(cabin + across * 1.7 + back * 0.7, 87, yaw);
                    m_gpuProps.last().elevationM = static_cast<float>(land->heightAt(cabin));
                    m_gpuProps.last().riseM = 5.0f;
                    standing(cabin, kCabinReachM);
                    nextCabinM = distance + 900.0 + 900.0 * scatter(slot, 152);
                }
            }
    }
    // Bushes and dry grass rooted in the rock's ledges.
    {
        constexpr double kLedgeSlotM = 2.6;
        const auto lastLedge = static_cast<qint64>(std::min(toDistance, lapLength) / kLedgeSlotM);
        for (qint64 slot = 0; slot <= lastLedge; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                if (scatter(key, 221) > 0.55)
                    continue;
                const double distance = (static_cast<double>(slot) + scatter(key, 222)) * kLedgeSlotM;
                const double outM = 2.4 + 4.5 * scatter(key, 223);
                const std::optional<double> rockM = m_rock.heightAt(distance, side > 0, kRoadHalfWidthM + outM);
                if (!rockM || *rockM < course.elevationAt(std::min(distance, lastDistance)) + 0.7)
                    continue;
                const QPointF at = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(*rockM - 0.12),
                                   facing(country == HouseStyle::Mallorca && scatter(key, 224) < 0.6 ? 98 : 99, scatter(key, 225) * 2.0 * M_PI)});
            }
    }
    // More of the same rock out of the hill above it, and bushes among it, so face and hill are one.
    {
        constexpr double kSlotM = 6.0;
        constexpr double kSteepestM = 0.75;
        const bool white = country == HouseStyle::Mallorca || country == HouseStyle::Provence || country == HouseStyle::Riviera;
        const auto lastSlot = static_cast<qint64>(std::min(toDistance, lapLength) / kSlotM);
        for (qint64 slot = 0; slot <= lastSlot; ++slot)
            for (const int side : {-1, 1})
                for (int row = 0; row < 3; ++row) {
                    const qint64 key = (slot * 2 + (side > 0 ? 1 : 0)) * 3 + row;
                    const double distance = (static_cast<double>(slot) + scatter(key, 211)) * kSlotM;
                    if (country == HouseStyle::Flemish || scatter(key, 212) > 0.62 || distance > lapLength
                        || land->barrierAt(distance, side > 0) != RaceScenery::Surroundings::Barrier::RockCutting)
                        continue;
                    const double outM = 10.5 + 9.0 * row + 8.0 * scatter(key, 213);
                    const QPointF at = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                    if (!clearOfRoad(onFirstLap(distance, at), kRoadHalfWidthM + 8.0) || land->nearBuilding(at, 6.0) || land->coverAt(at) == Cover::Water || crowded(at, 1.5))
                        continue;
                    const QPointF slope = groundSlope(*land, at);
                    const double steepness = std::hypot(slope.x(), slope.y());
                    if (steepestNear(*land, at) > kSteepestM)
                        continue;
                    const bool boulder = scatter(key, 214) < 0.4;
                    const int kind = (boulder ? 7 : 9) + (white ? 0 : 1);
                    m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(rockOrGround(distance, side, outM, at) - (boulder ? 0.05 : 0.25)),
                                       steepness < 0.03 ? static_cast<float>(kind) : facing(kind, std::atan2(-slope.y(), slope.x())), static_cast<float>(steepness)});
                }
    }
    // Càrritx and mastic over Mallorca's open rock and scrub, thickest by the road;
    // the Riviera's maquis and the garrigue at Mont Ventoux's foot are bushes, and fewer.
    // On Alpe d'Huez's steep pastures too, with rock showing through.
    const bool mallorcan = country == HouseStyle::Mallorca;
    const bool alpe = country == HouseStyle::Alpine && !land->underSnow();
    if (mallorcan || riviera || provence || alpe) {
        constexpr double kGarrigueToM = 900.0;
        constexpr double kClumpSlotM = 2.4;
        constexpr int kRowsOut = 3;
        const auto lastClump = static_cast<qint64>(std::min(toDistance, lapLength) / kClumpSlotM);
        for (qint64 slot = 0; slot <= lastClump; ++slot)
            for (const int side : {-1, 1})
                for (int row = 0; row < kRowsOut; ++row) {
                    const qint64 key = (slot * 2 + (side > 0 ? 1 : 0)) * kRowsOut + row;
                    // In drifts, with bare rock between them.
                    const double drift = scatter((slot / 7 * 2 + (side > 0 ? 1 : 0)) * kRowsOut + row, 171);
                    if (scatter(key, 172) > (mallorcan ? 0.18 + 0.6 * drift : alpe ? 0.1 + 0.75 * drift * drift : 0.04 + 0.3 * drift * drift))
                        continue;
                    const double distance = (static_cast<double>(slot) + scatter(key, 173)) * kClumpSlotM;
                    const double outM = row == 0 ? 1.6 + 5.0 * scatter(key, 174) : row == 1 ? 7.0 + 12.0 * scatter(key, 174) : 19.0 + 26.0 * scatter(key, 174);
                    const QPointF at = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                    const Cover under = land->coverAt(at);
                    const double steepestM = steepestNear(*land, at);
                    constexpr double kSteepPasture = 0.22;
                    if ((alpe && (steepestM < kSteepPasture || (under != Cover::Meadow && under != Cover::Scrub)))
                        || (!alpe && under != Cover::Scrub && (!mallorcan || (under != Cover::Rock && under != Cover::Limestone && under != Cover::Meadow)))
                        || (!mallorcan && !alpe && land->heightAt(at) > kGarrigueToM)
                        || pavementWidthBeside(distance, side) > 0.0 || !clearOfRoad(onFirstLap(distance, at), kRoadHalfWidthM + 1.2)
                        || land->nearBuilding(at, 1.5) || crowded(at, 0.6) || nearSignPosts(at))
                        continue;
                    if (outM < 2.4 && land->barrierAt(distance, side > 0) != RaceScenery::Surroundings::Barrier::None)
                        continue;
                    constexpr double kSteepestBush = 0.8;
                    if (steepestM > (alpe ? kSteepestBush : kSteepestScree))
                        continue;
                    const bool onVerge = outM < kRealVergeWidthM - kRoadHalfWidthM;
                    const double groundM = onVerge ? drawnBeside(distance, side, outM) : rockOrGround(distance, side, outM, at);
                    if (onVerge && std::abs(groundM - land->heightAt(at)) > 0.4)
                        continue;
                    if (alpe && !onVerge && scatter(key, 177) < 0.3) {
                        const QPointF slope = groundSlope(*land, at);
                        m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(groundM - 0.3),
                                           facing(10, std::atan2(-slope.y(), slope.x())), static_cast<float>(std::hypot(slope.x(), slope.y()))});
                        continue;
                    }
                    const int kind = scatter(key, 175) < (mallorcan ? 0.66 : riviera ? 0.2 : 0.0) ? 98 : 99;
                    m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(groundM - 0.04),
                                       facing(kind, scatter(key, 176) * 2.0 * M_PI)});
                }
    }
    // Oleanders and agaves along the Riviera's open road, in runs.
    if (riviera) {
        constexpr double kBushSlotM = 7.0;
        // Squares of the map with a length of fence or a bush in them.
        constexpr double kSquareM = 2.5;
        QSet<std::pair<int, int>> taken;
        auto squareOf = [](const QPointF &at) {
            return std::pair(static_cast<int>(std::floor(at.x() / kSquareM)), static_cast<int>(std::floor(at.y() / kSquareM)));
        };
        auto beside = [&](const QPointF &at) {
            const auto [column, row] = squareOf(at);
            for (int across = -1; across <= 1; ++across)
                for (int down = -1; down <= 1; ++down)
                    if (taken.contains({column + across, row + down}))
                        return true;
            return false;
        };
        for (const GpuProp &prop : std::as_const(m_gpuProps))
            if (static_cast<int>(prop.kind) == 2)
                taken.insert(squareOf({prop.eastM, prop.northM}));
        const auto lastBush = static_cast<qint64>(std::min(toDistance, lapLength) / kBushSlotM);
        for (qint64 slot = 0; slot <= lastBush; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                const double run = scatter(slot / 9 * 2 + (side > 0 ? 1 : 0), 161);
                if (scatter(key, 162) > (run < 0.4 ? 0.75 : 0.12))
                    continue;
                const double distance = (static_cast<double>(slot) + scatter(key, 163)) * kBushSlotM;
                const double outM = 3.2 + 3.6 * scatter(key, 164);
                const QPointF at = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                const Cover under = land->coverAt(at);
                if (under == Cover::Water || under == Cover::Rock || (country == HouseStyle::Mallorca && land->heightAt(at) > 15.0) || pavementWidthBeside(distance, side) > 0.0
                    || land->barrierAt(distance, side > 0) != RaceScenery::Surroundings::Barrier::None
                    || !clearOfRoad(at, kRoadHalfWidthM + outM - 0.8) || land->nearBuilding(at, 2.0) || crowded(at, 1.0) || nearSignPosts(at) || beside(at))
                    continue;
                taken.insert(squareOf(at));
                const bool onVerge = outM < kRealVergeWidthM - kRoadHalfWidthM;
                const int kind = scatter(key, 165) < 0.22 ? 36 : scatter(key, 167) < 0.7 ? 39 : 40;
                m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()),
                                   static_cast<float>(onVerge ? drawnBeside(distance, side, outM) : land->heightAt(at)),
                                   facing(kind, scatter(key, 166) * 2.0 * M_PI)});
            }
    }
    // The glasshouses that grow the Riviera's flowers, on terraces up its climbs.
    if (houseStyle == HouseStyle::Riviera) {
        constexpr double kGlassSlotM = 34.0;
        constexpr double kHalfLongM = 6.0;
        constexpr double kHalfDeepM = 3.2;
        constexpr double kTerraceM = 2.2;   // how far its walls reach down a slope
        const auto lastGlass = static_cast<qint64>(std::min(toDistance, lapLength) / kGlassSlotM);
        for (qint64 slot = 0; slot <= lastGlass; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                const double distance = (static_cast<double>(slot) + 0.5) * kGlassSlotM;
                const bool climbing = std::any_of(course.climbs().cbegin(), course.climbs().cend(), [&](const RaceCourse::NamedClimb &climb) {
                    return distance > climb.startM && distance < climb.endM();
                });
                if (!climbing || scatter(key, 151) > 0.26)
                    continue;
                const double outM = 12.0 + 26.0 * scatter(key, 152);
                const int rows = 1 + static_cast<int>(scatter(key, 153) * 1.99);
                for (int row = 0; row < rows; ++row) {
                    const double rowM = outM + row * 2.0 * (kHalfDeepM + 0.7);
                    const QPointF at = mapPoint(distance, side * (kRoadHalfWidthM + rowM));
                    const QPointF along = mapPoint(distance + 0.5, 0.0) - mapPoint(distance - 0.5, 0.0);
                    const QPointF out(along.y(), -along.x());
                    double lowM = land->heightAt(at);
                    double highM = lowM;
                    for (const QPointF &corner : {along * kHalfLongM + out * kHalfDeepM, along * kHalfLongM - out * kHalfDeepM,
                                                  along * -kHalfLongM + out * kHalfDeepM, along * -kHalfLongM - out * kHalfDeepM}) {
                        const double groundM = land->heightAt(at + corner);
                        lowM = std::min(lowM, groundM);
                        highM = std::max(highM, groundM);
                    }
                    const Cover under = land->coverAt(at);
                    const bool open = under == Cover::Farmland || under == Cover::Meadow || under == Cover::Scrub;
                    if (!open || highM - lowM > kTerraceM || !clearOfRoad(at, kRoadHalfWidthM + 9.0) || land->nearBuilding(at, 8.5)
                        || crowded(at, kHalfLongM))
                        break;
                    m_gpuProps.append({static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(highM),
                                       facing(38, alongRoad(distance) + (side > 0 ? 0.0 : M_PI))});
                }
            }
    }
    // Sailing boats at their moorings off the Riviera's shore, by ones,
    // twos and threes, on the sea (not a pond or a pool inland).
    if (isRiviera(houseStyle)) {
        constexpr double kBoatSlotM = 35.0;
        constexpr double kSeaLevelM = 2.0;
        static const std::array<QPointF, 5> kAround{QPointF(0, 0), QPointF(1, 0), QPointF(-1, 0), QPointF(0, 1), QPointF(0, -1)};
        const auto firstBoat = static_cast<qint64>(std::ceil(fromDistance / kBoatSlotM));
        const auto lastBoat = static_cast<qint64>(toDistance / kBoatSlotM);
        for (qint64 slot = firstBoat; slot <= lastBoat; ++slot)
            for (const int side : {-1, 1}) {
                const qint64 key = slot * 2 + (side > 0 ? 1 : 0);
                if (scatter(key, 70) > 0.55)
                    continue;
                const double start = static_cast<double>(slot) * kBoatSlotM;
                double shoreM = 0.0;
                for (int step = 0; step < 48; ++step) {
                    const double outM = 15.0 + 8.0 * step;
                    const QPointF probe = mapPoint(start, side * (kRoadHalfWidthM + outM));
                    if (land->coverAt(probe) == Cover::Water && land->heightAt(probe) < kSeaLevelM) {
                        shoreM = outM;
                        break;
                    }
                }
                if (shoreM <= 0.0)
                    continue;
                const int boats = 1 + static_cast<int>(scatter(key, 74) * 2.99);
                for (int boat = 0; boat < boats; ++boat) {
                    const double distance = start + scatter(key * 4 + boat, 71) * kBoatSlotM;
                    const double outM = shoreM + 70.0 + scatter(key * 4 + boat, 72) * 80.0;
                    const QPointF boatMap = mapPoint(distance, side * (kRoadHalfWidthM + outM));
                    // Open water all round: by the shore the land's coarse mesh rises over the sea.
                    constexpr double kOpenWaterM = 60.0;
                    const bool open = std::all_of(kAround.cbegin(), kAround.cend(), [&](const QPointF &way) {
                        const QPointF probe = boatMap + way * kOpenWaterM;
                        return land->coverAt(probe) == Cover::Water && land->heightAt(probe) < kSeaLevelM;
                    });
                    if (!open || land->coverAt(boatMap) != Cover::Water)
                        continue;
                    m_gpuProps.append({static_cast<float>(boatMap.x()), static_cast<float>(boatMap.y()),
                                       0.0f,
                                       facing(houseStyle == HouseStyle::Mallorca && scatter(key * 4 + boat, 75) < 0.7 ? 100 : 6, scatter(key * 4 + boat, 73) * 2.0 * M_PI)});
                }
            }
    }
    for (const RaceScenery::Surroundings::Lamp &lamp : land->lamps())
        m_gpuProps.append({static_cast<float>(lamp.position.x()), static_cast<float>(lamp.position.y()),
                           static_cast<float>(lamp.baseM), 1.0f});
    // As the tunnel's lamps are set (buildGpuScene()): one every 8 m, 2 m a sample.
    for (const RaceScenery::Surroundings::Tunnel &tunnel : land->tunnels())
        for (qsizetype index = 2; index < tunnel.line.size(); index += 4)
            m_gpuProps.append({static_cast<float>(tunnel.line.at(index).x()), static_cast<float>(tunnel.line.at(index).y()),
                               static_cast<float>(tunnel.levelM.at(index)), 101.0f,
                               static_cast<float>(RaceScenery::Surroundings::kTunnelWallM + RaceScenery::Surroundings::kTunnelHalfWidthM - 0.35)});

    // Tufts of grass along the road, thicker close to it, on open ground:
    // none on a city's paving, on water, rock or snow. On the verge they stand at the
    // road's height, beyond it on the real ground.
    m_grassFromM = fromDistance;
    // Herds only out in the country (not in a city's park); by the
    // Mediterranean sheep and goats rather than cows.
    const HouseStyle herdStyle = houseStyleNamed(land->houseStyle());
    const bool herdsHere = herdStyle != HouseStyle::Paris && herdStyle != HouseStyle::NewYork && herdStyle != HouseStyle::Montreal;
    const bool mediterranean = isRiviera(herdStyle) || herdStyle == HouseStyle::Provence;
    // A village's town ground is its gardens and verges (bakeColours()): grass there too, shorter.
    const bool villageGardens = mediterranean || herdStyle == HouseStyle::Alpine || herdStyle == HouseStyle::Flemish
        || herdStyle == HouseStyle::Montreal;
    const auto grassMetres = static_cast<qint64>(std::ceil(toDistance - fromDistance));
    m_grassBuckets.reserve(grassMetres / static_cast<qint64>(kGrassBucketM) + 2);
    // Set out a stretch at a time on every core, each into its own lists,
    // then joined in order: the same tufts in the same order as one by one.
    // What the set-out reads that fills itself on first use is filled first.
    struct GrassOut {
        QVector<GpuGrass> grass, leaves, butterflies, groundBirds;
        QVector<GpuAnimal> animals;
        QVector<quint32> buckets;   // the first tuft of each bucket, within this stretch's own list
    };
    drawnVergeReachM(0.0, 1);
    vergeRoomM(0.0, 1);
    if (villageGardens) {
        constexpr double kStretchM = 20.0;
        for (auto stretch = static_cast<qint64>(std::floor(fromDistance / kStretchM)) - 3;
             stretch <= static_cast<qint64>(std::ceil(toDistance / kStretchM)) + 3; ++stretch)
            for (const int side : {-1, 1})
                townStretchRoomM(stretch, side);
    }
    auto growMetre = [&](qint64 metre, GrassOut &into) {
        std::array<double, 2> pavementHereM{-1.0, -1.0};   // per side, found once a metre
        if (metre % static_cast<qint64>(kGrassBucketM) == 0)
            into.buckets.append(static_cast<quint32>(into.grass.size()));
        const double along = fromDistance + static_cast<double>(metre);
        // Now and then a few birds roaming the open land beside the road (never on it).
        for (const int side : {-1, 1}) {
            const qint64 spotKey = metre * 2 + (side > 0 ? 1 : 0);
            if (scatter(spotKey, 72) >= 0.05)
                continue;
            const QPointF home = mapPoint(along, side * (kRoadHalfWidthM + 6.0 + 6.0 * scatter(spotKey, 75)));
            const Cover cover = land->coverAt(home);
            if (cover != Cover::Meadow && cover != Cover::Park && cover != Cover::Farmland && cover != Cover::Unknown
                && cover != Cover::Scrub && cover != Cover::Vineyard)
                continue;
            // Not on the lip of a fold in the ground (a bench's edge), where it would hang over the drop.
            constexpr double kFootReachM = 0.3;
            constexpr double kFoldM = 0.15;
            const double homeM = land->heightAt(home);
            if (std::any_of(std::cbegin(kAround), std::cend(kAround),
                            [&](const QPointF &step) { return homeM - land->heightAt(home + step * kFootReachM) > kFoldM; }))
                continue;
            const int flock = 1 + static_cast<int>(scatter(spotKey, 73) * 2.999);
            // The ground's rise a metre east and north (-1..1 as 0..255): it hops along the slope.
            constexpr double kSlopeStepM = 3.0;
            auto riseByte = [](double rise) { return static_cast<quint32>(std::lround((std::clamp(rise, -1.0, 1.0) * 0.5 + 0.5) * 255.0)); };
            const double riseEast = (land->heightAt(home + QPointF(kSlopeStepM, 0)) - land->heightAt(home - QPointF(kSlopeStepM, 0))) / (2.0 * kSlopeStepM);
            const double riseNorth = (land->heightAt(home + QPointF(0, kSlopeStepM)) - land->heightAt(home - QPointF(0, kSlopeStepM))) / (2.0 * kSlopeStepM);
            const quint32 slope = riseByte(riseEast) | (riseByte(riseNorth) << 8);
            for (int bird = 0; bird < flock; ++bird)
                into.groundBirds.append({static_cast<float>(home.x()), static_cast<float>(home.y()),
                                         static_cast<float>(land->heightAt(home)),
                                         static_cast<float>(scatter(spotKey * 7 + bird, 76) * 100.0), slope});
        }
        // Now and then a herd grazing out in the fields: cows on farmland and
        // low meadows, sheep on high meadows and scrub, goats on bare rock.
        for (const int side : {-1, 1}) {
            const qint64 herdKey = metre * 2 + (side > 0 ? 1 : 0) + (qint64{1} << 41);
            if (!herdsHere || scatter(herdKey, 90) >= 0.002)
                continue;
            const QPointF middle = mapPoint(along, side * (kRoadHalfWidthM + 15.0 + 30.0 * scatter(herdKey, 91)));
            constexpr double kHerdReachM = 8.0;
            if (std::any_of(std::cbegin(kAround), std::cend(kAround), [&](const QPointF &step) { return inTheRows(middle + step * kHerdReachM); }))
                continue;
            const Cover herdCover = land->coverAt(middle);
            const double herdHighM = land->heightAt(middle);
            int species = -1;
            if (herdCover == Cover::Farmland || ((herdCover == Cover::Meadow || herdCover == Cover::Unknown) && herdHighM < 700.0))
                species = 0;
            else if (herdCover == Cover::Meadow || herdCover == Cover::Unknown || herdCover == Cover::Scrub)
                species = 1;
            else if (herdCover == Cover::Rock || herdCover == Cover::Limestone)
                species = 2;
            if (species == 0 && mediterranean)
                species = scatter(herdKey, 98) < 0.6 ? 1 : 2;
            if (land->underSnow())   // elk, down by the frozen lake
                species = herdCover == Cover::Conifer && onOpenShore(*land, middle) ? 3 : -1;
            if (species < 0)
                continue;
            static const std::array<QColor, 4> kCowCoats{QColor(0xf2, 0xee, 0xe6), QColor(0x8a, 0x56, 0x34), QColor(0xe6, 0xd2, 0xae),
                                                         QColor(0xf2, 0xee, 0xe6)};
            static const std::array<QColor, 3> kGoatCoats{QColor(0x7a, 0x56, 0x3a), QColor(0xee, 0xea, 0xe2), QColor(0x4a, 0x3a, 0x30)};
            const int herd = 3 + static_cast<int>(scatter(herdKey, 92) * 5.999);
            for (int animal = 0; animal < herd; ++animal) {
                const qint64 animalKey = herdKey * 11 + animal;
                const double angle = 6.2832 * scatter(animalKey, 93);
                const double outM = 2.0 + 9.0 * std::sqrt(scatter(animalKey, 94));
                const QPointF spot = middle + QPointF(std::cos(angle), std::sin(angle)) * outM;
                const Cover here = land->coverAt(spot);
                if (here == Cover::Water || here == Cover::Town || here == Cover::Forest || (here == Cover::Conifer && (species != 3 || !onOpenShore(*land, spot))) || here == Cover::Snow
                    || land->nearBuilding(spot, 4.0) || !clearOfRoad(onFirstLap(along, spot), kRoadHalfWidthM + 6.0))
                    continue;
                QColor coat = species == 0 ? kCowCoats.at(static_cast<std::size_t>(scatter(animalKey, 95) * 3.999))
                    : species == 1         ? QColor(0xee, 0xe6, 0xd4)
                    : species == 3         ? QColor(0xa0, 0x7a, 0x52)
                                           : kGoatCoats.at(static_cast<std::size_t>(scatter(animalKey, 95) * 2.999));
                if (species == 0 && coat.red() > 0xf0 && scatter(animalKey, 96) < 0.7)
                    coat.setAlpha(120);   // black and white
                // Grazing where it can stand: never up a bank or a crag.
                constexpr double kProbeM = 1.5;
                const double slopeEast = (land->heightAt(spot + QPointF(kProbeM, 0.0)) - land->heightAt(spot - QPointF(kProbeM, 0.0))) / (2.0 * kProbeM);
                const double slopeNorth = (land->heightAt(spot + QPointF(0.0, kProbeM)) - land->heightAt(spot - QPointF(0.0, kProbeM))) / (2.0 * kProbeM);
                constexpr double kSteepestGrazing = 0.45;
                if (std::hypot(slopeEast, slopeNorth) > kSteepestGrazing)
                    continue;
                into.animals.append({static_cast<float>(spot.x()), static_cast<float>(spot.y()), static_cast<float>(land->heightAt(spot)),
                                     static_cast<float>(species + 0.01 + 0.98 * scatter(animalKey, 97)), packColour(coat),
                                     static_cast<float>(slopeEast), static_cast<float>(slopeNorth)});
            }
        }
        for (const int side : {-1, 1})
            for (int tuft = 0; tuft < kGrassTuftsPerMetre + kOuterTuftsPerMetre; ++tuft) {
                const bool outer = tuft >= kGrassTuftsPerMetre;
                constexpr qint64 kOuterKeys = qint64{1} << 40;
                const qint64 key = outer ? kOuterKeys + (metre * 2 + (side > 0 ? 1 : 0)) * kOuterTuftsPerMetre + tuft - kGrassTuftsPerMetre
                                         : (metre * 2 + (side > 0 ? 1 : 0)) * kGrassTuftsPerMetre + tuft;
                const double distance = along + scatter(key, 61);
                const double out = outer ? kGrassReachM + (kOuterReachM - kGrassReachM) * scatter(key, 62)
                                         : kGrassReachM * std::pow(scatter(key, 62), 1.8);
                const double lateral = side * (kRoadHalfWidthM + 0.5 + out);
                const QPointF tuftMap = mapPoint(distance, lateral);
                const Cover cover = land->coverAt(tuftMap);
                if (land->underSnow())
                    continue;
                double tallM = 0.0;
                double thin = 1.0;
                switch (cover) {
                case Cover::Meadow: case Cover::Unknown: tallM = 0.45; break;
                case Cover::Farmland: tallM = 0.6; break;
                case Cover::Scrub: case Cover::Vineyard: tallM = 0.5; thin = 0.6; break;
                case Cover::Park: tallM = 0.25; break;
                case Cover::Forest: case Cover::Conifer: tallM = 0.35; thin = 0.4; break;
                case Cover::Limestone: tallM = 0.3; thin = 0.3; break;
                case Cover::Town:
                    if (villageGardens) {
                        double &pavementM = pavementHereM.at(side > 0 ? 1 : 0);
                        if (pavementM < 0.0)
                            pavementM = pavementWidthBeside(distance, side);
                        if (out <= pavementM + 0.3)
                            break;
                        tallM = 0.3;
                        thin = 0.45;
                    }
                    break;
                case Cover::Rock: case Cover::Water: case Cover::Snow: break;
                }
                if (tallM <= 0.0 || scatter(key, 63) > thin)
                    continue;
                // Not on a shore: the ground's colour blends into the water a few metres out.
                constexpr double kShoreM = 6.0;
                if (std::any_of(std::begin(kAround), std::end(kAround), [&](const QPointF &step) {
                        return land->coverAt(tuftMap + step * kShoreM) == Cover::Water;
                    }))
                    continue;
                const QColor groundThere = QColor::fromRgb(land->smoothColourAt(tuftMap));
                if (groundThere.blue() > std::max(groundThere.red(), groundThere.green()) - 12)
                    continue;
                if (!clearOfRoad(onFirstLap(distance, tuftMap), kRoadHalfWidthM + 0.4) || land->underMountain(tuftMap) || land->nearBuilding(tuftMap, 0.8))
                    continue;
                // None up a face too steep to hold soil (a wall, a cut): the
                // slope across a bench cell, and right where it stands, so
                // none at the foot of a wall either.
                // Real metres a metre: a fill's bank (0.5) holds grass, a cut's face (0.6) does not.
                constexpr double kSteepestTuft = 0.55;
                auto tooSteep = [&](double probeM) {
                    const double riseEast = land->heightAt(tuftMap + QPointF(probeM, 0.0)) - land->heightAt(tuftMap - QPointF(probeM, 0.0));
                    const double riseNorth = land->heightAt(tuftMap + QPointF(0.0, probeM)) - land->heightAt(tuftMap - QPointF(0.0, probeM));
                    return std::hypot(riseEast, riseNorth) / (2.0 * probeM) > kSteepestTuft;
                };
                // Nor on the lip of a wall: the drop just beyond it counts too.
                if (tooSteep(RaceScenery::Surroundings::kBenchStepM) || tooSteep(1.0) || tooSteep(3.0))
                    continue;
                // On the verge's bank near the road, else on the ground itself.
                const double groundM = land->heightAt(tuftMap);
                const double roadM = course.elevationAt(std::clamp(distance, firstDistance, lastDistance));
                const bool onVerge = std::abs(lateral) <= kRealVergeWidthM;
                auto vergeAt = [&](double outM) { return drawnBeside(distance, side, outM); };
                const double elevationM = onVerge ? vergeAt(std::abs(lateral) - kRoadHalfWidthM) : groundM;
                if (nearSignPosts(onFirstLap(distance, tuftMap))
                    || (onVerge && nearOtherLeg(onFirstLap(distance, tuftMap), std::fmod(distance, lapLength), kRoadHalfWidthM + kVergeBankMaxM, roadM)))
                    continue;
                // Nor up the verge's own bank where it is drawn too steep to hold soil.
                double bankSlope = 0.0;
                if (onVerge) {
                    constexpr double kBankProbeM = 0.5;
                    const double outM = std::abs(lateral) - kRoadHalfWidthM;
                    bankSlope = std::abs(vergeAt(outM + kBankProbeM) - vergeAt(std::max(0.0, outM - kBankProbeM)))
                        / (outM + kBankProbeM - std::max(0.0, outM - kBankProbeM));
                    if (bankSlope > kSteepestTuft)
                        continue;
                }
                // A verge lies between the road and the ground; one over both
                // is the bank's slope run up a cut's wall behind it, where the
                // wall is drawn instead.
                constexpr double kOverVergeM = 0.3;
                if (elevationM > std::max(roadM, groundM) + kOverVergeM)
                    continue;
                // Wildflowers in a meadow, mostly in drifts of one colour, now and
                // then a stray one; white ones under trees. The colour's alpha
                // picks which (255 plain grass).
                QColor colour = QColor::fromRgb(land->smoothColourAt(tuftMap));
                const bool woods = cover == Cover::Forest || cover == Cover::Conifer;
                if (woods || cover == Cover::Meadow || cover == Cover::Park || cover == Cover::Unknown || cover == Cover::Farmland) {
                    const double drift = std::clamp((patchField(tuftMap, 11.0, 67) - 0.5) / 0.2, 0.0, 1.0) * (woods ? 0.5 : 1.0);
                    const double driftKind = woods ? 0.0
                        : scatter(static_cast<qint64>(std::floor(tuftMap.x() / 18.0)) * 92821
                                      + static_cast<qint64>(std::floor(tuftMap.y() / 18.0)) * 68917, 68);
                    const bool flowering = scatter(key, 65) < 0.06 + 0.55 * drift;
                    if (flowering)
                        colour.setAlpha(static_cast<int>((drift > 0.0 || woods ? driftKind : scatter(key, 66)) * 2.999) * 60 + 20);
                    // Petals a gust lifts off a drift.
                    if (!woods && !outer && flowering && drift > 0.0 && scatter(key, 84) < 0.03) {
                        static const std::array<QColor, 3> kPetals{QColor(0xf4, 0xf2, 0xe8), QColor(0xf6, 0xd8, 0x3c), QColor(0xb4, 0x9c, 0xf0)};
                        into.leaves.append({static_cast<float>(tuftMap.x()), static_cast<float>(tuftMap.y()),
                                            static_cast<float>(land->heightAt(tuftMap)), -1.0f,
                                            packColour(kPetals.at(static_cast<std::size_t>(driftKind * 2.999)))});
                    }
                    // Now and then a butterfly makes its home by a flower.
                    if (!woods && !outer && flowering && scatter(key, 69) < 0.06) {
                        static const std::array<QColor, 5> kWings{QColor(0xf4, 0xf2, 0xe8), QColor(0xf6, 0xd8, 0x3c), QColor(0xf0, 0x8a, 0x2a),
                                                                  QColor(0x5a, 0x9c, 0xf0), QColor(0xf4, 0xf2, 0xe8)};
                        const QColor wing = kWings.at(static_cast<std::size_t>(scatter(key, 70) * 4.999));
                        into.butterflies.append({static_cast<float>(tuftMap.x()), static_cast<float>(tuftMap.y()),
                                                 static_cast<float>(land->heightAt(tuftMap)),
                                                 static_cast<float>(scatter(key, 71) * 100.0), packColour(wing)});
                    }
                }
                // Its foot is flat: sunk to the lowest ground drawn under it,
                // so no side of it hangs in the air, wherever the ground folds
                // (a hairpin's inside, a bank's lip); where that is too far
                // down for its blades to cover, none.
                constexpr double kTuftFootM = 0.3;    // the foot itself
                constexpr double kTuftReachM = 0.6;   // the blades' reach, widened with distance
                constexpr double kDeepestSinkM = 0.2;
                const double lowestM = std::min(elevationM, lowestUnderFoot(distance, side, tuftMap, kTuftFootM));
                // Down an even slope the blades lie along it; only where the
                // ground falls away more than that is it a fold they hang over.
                const QPointF slope = groundSlope(*land, tuftMap);
                const double evenDropM = std::max(bankSlope, std::hypot(slope.x(), slope.y())) * kTuftReachM;
                if (elevationM - lowestM > kDeepestSinkM
                    || elevationM - lowestUnderFoot(distance, side, tuftMap, kTuftReachM) - evenDropM > kDeepestSinkM)
                    continue;
                into.grass.append({static_cast<float>(tuftMap.x()), static_cast<float>(tuftMap.y()),
                                   static_cast<float>(lowestM),
                                   static_cast<float>(tallM * (0.65 + 0.7 * scatter(key, 64))), packColour(colour)});
            }
    };
    constexpr qint64 kMetresAStretch = 50 * static_cast<qint64>(kGrassBucketM);
    QVector<qint64> stretchStarts;
    for (qint64 start = 0; start < grassMetres; start += kMetresAStretch)
        stretchStarts.append(start);
    std::atomic<qsizetype> stretchesGrown = 0;
    noteLoaded(kLoadedPropsPercent);
    auto growStretch = [&](qint64 start) {
        GrassOut out;
        for (qint64 metre = start; metre < std::min(grassMetres, start + kMetresAStretch); ++metre)
            growMetre(metre, out);
        noteLoaded(kLoadedPropsPercent + static_cast<int>((kLoadedGrassPercent - kLoadedPropsPercent) * ++stretchesGrown / stretchStarts.size()));
        return out;
    };
#ifndef GC_WASM_BUILD
    const QVector<GrassOut> grown = QtConcurrent::blockingMapped(stretchStarts, growStretch);
#else
    QVector<GrassOut> grown;
    for (const qint64 start : std::as_const(stretchStarts))
        grown.append(growStretch(start));
#endif
    for (const GrassOut &out : grown) {
        const auto offset = static_cast<quint32>(m_gpuGrass.size());
        for (const quint32 first : out.buckets)
            m_grassBuckets.append(offset + first);
        m_gpuGrass += out.grass;
        m_gpuLeaves += out.leaves;
        m_gpuButterflies += out.butterflies;
        m_gpuGroundBirds += out.groundBirds;
        m_gpuAnimals += out.animals;
    }
    m_grassBuckets.append(static_cast<quint32>(m_gpuGrass.size()));
    // On a rowing course the course is the water: nothing set along a road stands in it.
    if (course.onWater())
        m_gpuProps.removeIf([land](const GpuProp &prop) {
            const bool afloat = static_cast<int>(prop.kind) == 66 || static_cast<int>(prop.kind) == 67;   // a launch, geese
            return !afloat && land->coverAt(QPointF(prop.eastM, prop.northM)) == Cover::Water;
        });
    return m_gpuTrees;
}

double RaceView::yourDistanceM() const
{
    return m_race->riders().constFirst().distanceM;
}

const QVector<RaceView::GpuGrass> &RaceView::gpuGrass() const
{
    gpuTrees();
    return m_gpuGrass;
}

const QVector<RaceView::GpuGrass> &RaceView::gpuButterflies() const
{
    gpuTrees();
    return m_gpuButterflies;
}

const QVector<RaceView::GpuGrass> &RaceView::gpuGroundBirds() const
{
    gpuTrees();
    return m_gpuGroundBirds;
}

const QVector<RaceView::GpuGrass> &RaceView::gpuLeaves() const
{
    gpuTrees();
    return m_gpuLeaves;
}

const QVector<RaceView::GpuAnimal> &RaceView::gpuAnimals() const
{
    gpuTrees();
    return m_gpuAnimals;
}

QVector<QPair<quint32, quint32>> RaceView::gpuGrassRuns(double fromM, double toM) const
{
    QVector<QPair<quint32, quint32>> runs;
    if (m_grassBuckets.size() < 2 || toM <= fromM)
        return runs;
    const auto buckets = static_cast<qint64>(m_grassBuckets.size() - 1);
    auto run = [&](double from, double to) {
        const qint64 first = std::clamp(static_cast<qint64>(std::floor((from - m_grassFromM) / kGrassBucketM)), qint64(0), buckets);
        const qint64 last = std::clamp(static_cast<qint64>(std::ceil((to - m_grassFromM) / kGrassBucketM)), qint64(0), buckets);
        const quint32 start = m_grassBuckets.at(first);
        const quint32 end = m_grassBuckets.at(last);
        if (end > start)
            runs.append({start, end - start});
    };
    const RaceCourse &course = m_race->course();
    if (!course.isLoop()) {
        run(fromM, toM);
        return runs;
    }
    const double lap = course.lapDistanceM();
    const double from = std::fmod(std::fmod(fromM, lap) + lap, lap);
    const double to = from + (toM - fromM);
    run(from, std::min(to, lap));
    if (to > lap)
        run(0.0, to - lap);
    else if (from < 0.0)
        run(lap + from, lap);
    return runs;
}

bool RaceView::pavementBeside(double distance, int side) const
{
    constexpr double kStretchM = 20.0;
    const auto stretch = static_cast<qint64>(std::floor(distance / kStretchM));
    // Only along a run of three stretches or more: a lone one stood out in
    // the fields as a slab where the town ends.
    auto paved = [&](qint64 at) { return townStretchBeside(at, side); };
    return paved(stretch)
        && ((paved(stretch - 1) && (paved(stretch - 2) || paved(stretch + 1))) || (paved(stretch + 1) && paved(stretch + 2)));
}

double RaceView::pavementWidthBeside(double distance, int side) const
{
    if (!pavementBeside(distance, side))
        return 0.0;
    constexpr double kStretchM = 20.0;
    return townStretchRoomM(static_cast<qint64>(std::floor(distance / kStretchM)), side);
}

bool RaceView::townStretchBeside(qint64 stretch, int side) const
{
    return townStretchRoomM(stretch, side) >= 0.0;
}

double RaceView::townStretchRoomM(qint64 stretch, int side) const
{
    const RaceCourse &course = m_race->course();
    const RaceScenery::Surroundings *land = course.surroundings();
    if (!land)
        return -1.0;
    const double firstDistance = -kStartGridM - kLeadInM;
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    constexpr double kStretchM = 20.0;
    const qint64 key = stretch * 2 + (side > 0 ? 1 : 0);
    if (const auto known = m_pavementStretches.constFind(key); known != m_pavementStretches.constEnd())
        return *known;
    const double start = static_cast<double>(stretch) * kStretchM;
    auto beside = [&](double at, double lateral) {
        const double clamped = std::clamp(at, firstDistance, lastDistance);
        const QPointF ahead = project(std::min(clamped + 3.0, lastDistance));
        const QPointF behind = project(std::max(firstDistance, clamped - 3.0));
        const QPointF way = ahead - behind;
        const double length = std::hypot(way.x(), way.y());
        const QPointF along = length > 0.01 ? way / length : QPointF(0, 1);
        return project(clamped) + QPointF(along.y(), -along.x()) * (side * lateral);
    };
    constexpr double kHouseReachM = 9.0;
    const bool pavement = land->coverAt(beside(start + kStretchM / 2, kRoadHalfWidthM + 6.0)) == Cover::Town
        && (land->nearBuilding(beside(start + 5.0, kRoadHalfWidthM + 9.0), kHouseReachM)
            || land->nearBuilding(beside(start + 15.0, kRoadHalfWidthM + 9.0), kHouseReachM));
    double roomM = -1.0;
    if (pavement) {
        // Map houses stand where they stand: on a tight bend the pavement
        // narrows to the wall rather than run into it.
        roomM = 0.0;
        for (const double widthM : {kPavementM, 2.0, 1.4, 0.9}) {
            bool clear = true;
            for (int step = 0; clear && step <= 8; ++step)
                clear = !land->nearBuilding(beside(start + step * kStretchM / 8.0, kRoadHalfWidthM + widthM), 0.2);
            if (clear) {
                roomM = widthM;
                break;
            }
        }
    }
    if (m_pavementStretches.size() > 20000)
        m_pavementStretches.clear();
    m_pavementStretches.insert(key, roomM);
    return roomM;
}

const RockFaces &RaceView::gpuRock() const
{
    gpuTrees();
    return m_rock;
}

const QVector<RaceView::GpuProp> &RaceView::gpuProps() const
{
    gpuTrees();
    return m_gpuProps;
}

RaceView::GpuFrame RaceView::gpuFrame(const QSizeF &areaPx) const
{
    const RaceCourse &course = m_race->course();
    const double yourDistance = std::max(-kStartGridM, m_race->riders().constFirst().distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const CameraPose pose = moveCamera();
    const Lens lens(pose.eye, pose.target, QRectF(QPointF(0, 0), areaPx), pose.fovDeg);
    const DayLight daylight = dayLightAt(hourOfDay(m_hour));

    GpuFrame frame;
    frame.view = lens.view();
    frame.originMap = pose.origin;
    frame.eyeMap = pose.origin + QPointF(pose.eye.x(), -pose.eye.z());
    frame.originElevationM = pose.originElevation;
    frame.fovDeg = pose.fovDeg;
    frame.nearestM = pose.nearestM;
    frame.firstPerson = pose.firstPerson;
    frame.horizonShare = areaPx.height() > 0.0 ? std::clamp(lens.horizonY() / areaPx.height(), 0.0, 1.0) : 0.5;
    frame.skyTop = daylight.skyTop;
    frame.skyHorizon = daylight.skyHorizon;
    frame.tint = daylight.tint;
    // Each region's own light, faintly: Provence and the Riviera warm, the Alps cool and clear.
    if (const RaceScenery::Surroundings *looks = course.surroundings()) {
        const QString &style = looks->houseStyle();
        const QColor look = style == QLatin1String("provence") ? QColor(0xff, 0xf8, 0xec)
            : style == QLatin1String("riviera") || style == QLatin1String("mallorca") ? QColor(0xff, 0xfb, 0xf1)
            : style == QLatin1String("alpine")                 ? QColor(0xf6, 0xfa, 0xff)
                                                               : QColor(Qt::white);
        frame.tint = QColor::fromRgbF(frame.tint.redF() * look.redF(), frame.tint.greenF() * look.greenF(),
                                      frame.tint.blueF() * look.blueF());
    }
    frame.sunUp = daylight.sunElevationDeg >= -3.0;
    frame.sunShadowShare = sunShadowShareAt(daylight.sunElevationDeg);
    frame.toSun = skyDirection(daylight.sunAzimuthDeg, daylight.sunElevationDeg);
    frame.toonSun = toonSunFor(daylight);
    frame.golden = goldenHourAt(daylight.sunElevationDeg);
    frame.night = nightAt(daylight.sunElevationDeg);
    const double low = std::clamp(1.0 - daylight.sunElevationDeg / 20.0, 0.0, 1.0);   // redder near the horizon
    frame.sunColour = fade(QColor(0xff, 0xfb, 0xe8), QColor(0xff, 0xb0, 0x60), low);
    // The clouds paintClouds draws, drifting with the world's clock.
    frame.cloudTop = fade(Qt::white, daylight.skyHorizon, 0.25);
    frame.cloudUnder = fade(QColor(0xd4, 0xda, 0xe2), daylight.skyTop, 0.35);
    // A grey day: a pale grey sky, soft shadows, a dimmer sun; in the rain
    // darker still, the road wet. Early in the morning a mist lies over the
    // land, lifting by half past nine.
    const RaceWeather::State weather = weatherAt(course, m_weatherChoice, yourDistance);
    if (m_weatherLoggedFor != course.id()) {
        m_weatherLoggedFor = course.id();
        qInfo().noquote() << QStringLiteral("Course weather on %1: %2").arg(course.id(), weatherNote(course, m_weatherChoice));
    }
    const double grey = weather.grey;
    const double rain = weather.rain;
    const double hour = hourOfDay(m_hour);
    const double mist = std::clamp((9.5 - hour) / 2.0, 0.0, 1.0) * std::clamp(hour - 3.0, 0.0, 1.0);
    if (grey > 0.0) {
        auto greyed = [&](const QColor &colour, double lighter) {
            const int level = std::clamp(static_cast<int>(qGray(colour.rgb()) * lighter), 0, 255);
            return fade(colour, QColor(level, level, std::min(255, level + 6)), 0.85 * grey);
        };
        frame.skyTop = greyed(frame.skyTop, 1.15);
        frame.skyHorizon = greyed(frame.skyHorizon, 1.02);
        // A soft grey cloud cover, darker under rain, not fair-weather cumulus.
        frame.cloudTop = greyed(frame.cloudTop, 0.8 - 0.22 * rain);
        frame.cloudUnder = greyed(frame.cloudUnder, 0.66 - 0.2 * rain);
        frame.sunColour = fade(frame.sunColour, QColor(0xc8, 0xcc, 0xd2), 0.6 * grey);
        // Under cloud the light is flat: hardly a shadow, no golden hour
        // (the shaders flatten the sun and shade sides with frame.weather.w).
        frame.sunShadowShare *= 1.0 - 0.9 * grey;
        frame.golden *= 1.0 - 0.8 * grey;
        frame.tint = fade(frame.tint, QColor(0xd6, 0xda, 0xe0), 0.25 * grey + 0.3 * rain);
    }
    m_weatherGrey = grey;
    // After dark the clouds are only a little lighter than the sky, not lit white.
    frame.cloudTop = fade(frame.cloudTop, frame.skyHorizon.lighter(125), 0.85 * frame.night);
    frame.cloudUnder = fade(frame.cloudUnder, frame.skyTop.lighter(115), 0.85 * frame.night);
    frame.weather = QVector4D(static_cast<float>(weather.wet), static_cast<float>(course.inTunnel(m_race->riders().constFirst().distanceM) ? 0.0 : rain), static_cast<float>(mist), static_cast<float>(grey));
    const double sceneSec = this->sceneSec();
    for (std::size_t cloud = 0; cloud < GpuFrame::kClouds; ++cloud) {
        const int seed = static_cast<int>(cloud);
        const double azimuth = std::fmod(scatter(seed, 31) * 360.0 + sceneSec * 0.05, 360.0);
        const double elevation = 2.0 + scatter(seed, 32) * 12.0;
        const double width = (5.0 + scatter(seed, 33) * 11.0) * (1.0 - elevation / 40.0);
        const double height = width * 0.22;
        auto box = [](double x, double y, double rx, double ry) {
            return QVector4D(static_cast<float>(x), static_cast<float>(y), static_cast<float>(rx), static_cast<float>(ry));
        };
        frame.clouds.at(cloud) = box(azimuth, elevation, width * 0.9, width * 0.6);
        frame.puffs.at(cloud * 6) = box(0.0, -height * 0.25, width * 0.5, height * 0.45);
        // Heaped up in the middle like a cumulus: bigger, higher puffs there.
        for (int part = 0; part < 5; ++part) {
            const double along = (scatter(seed * 7 + part, 34) - 0.5) * width * 0.7;
            const double middle = 1.0 - std::abs(along) / (width * 0.35);
            const double size = (0.18 + scatter(seed * 7 + part, 35) * 0.16) * width * (0.85 + 0.45 * middle);
            frame.puffs.at(cloud * 6 + 1 + static_cast<std::size_t>(part)) = box(along, size * 0.25 + height * 0.9 * middle, size, size * 0.66);
        }
    }

    // On water the course is the lake itself: no road, verges or barriers;
    // a rowing basin lies sheltered, a breeze barely ruffling it.
    if (course.onWater()) {
        constexpr double kShelteredWind = 0.2;
        frame.windStrength = kShelteredWind;
        return frame;
    }
    const RaceScenery::Surroundings *land = course.surroundings();
    auto heading = [&](double distance) {
        const bool goesOn = !course.onward().isEmpty();
        const QPointF ahead = goesOn ? straightOn(distance + 3.0, yourDistance).ground : project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = goesOn ? straightOn(distance - 3.0, yourDistance).ground
                                      : project(std::max(firstDistance, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    struct Station {
        double distance;
        QPointF ground;
        QPointF right;
        double height;
        bool onward = false;   // past the ridden road
        // How far out each side may reach before folding back over the road
        // round a bend tighter than the road is wide (a GPS hairpin's apex).
        double reachLeftM = 1e9;
        double reachRightM = 1e9;
    };
    QVector<Station> stations;
    // A point-to-point road goes on past its end, and back past its start.
    const bool goesOn = !course.onward().isEmpty();
    const double legM = course.isUpAndBack() ? course.lapDistanceM() / 2.0 : lastDistance;
    const int leg = goesOn && course.isUpAndBack() ? static_cast<int>(std::max(0.0, std::floor(yourDistance / legM))) : 0;
    const double pastAheadM = leg % 2 == 0 ? course.onwardM() : kStartGridM + kLeadInM;
    const double pastBehindM = leg % 2 == 1 ? course.onwardM() : kStartGridM + kLeadInM;
    const double roadEnd = std::min(yourDistance + kViewDistanceM, goesOn ? (leg + 1) * legM + pastAheadM : lastDistance);
    // A little behind the camera, which follows you round every bend. The
    // slices lie at fixed points on the road (multiples of their length,
    // longer by powers of two further off), so their edges stay put as you
    // ride rather than sliding over the land. Far enough back that round a
    // hairpin the camera, looking across it, sees the road you came up.
    const bool turningBack = turningRound(yourDistance, 0.0).has_value();   // the whole of it swings into view
    const double roadBehindM = turningBack ? 250.0 : std::max(80.0, 2.0 * pose.seesBehindM);
    auto sliceAt = [yourDistance](double distance) {
        const double wanted = 2.0 + std::abs(distance - yourDistance) / 25.0;
        double slice = 2.0;
        while (slice * 2.0 <= wanted)
            slice *= 2.0;
        return slice;
    };
    double station = std::max(goesOn ? leg * legM - pastBehindM : firstDistance, yourDistance - roadBehindM);
    while (true) {
        const double clamped = std::clamp(station, firstDistance, goesOn ? roadEnd : lastDistance);
        const QPointF along = heading(clamped);
        const StraightOn on = goesOn ? straightOn(clamped, yourDistance) : StraightOn{project(clamped), course.elevationAt(clamped), false};
        stations.append({station, on.ground, QPointF(along.y(), -along.x()), (on.elevationM - pose.originElevation) * kElevationScale, on.onward});
        if (station >= roadEnd)
            break;
        // The last slice ends right at the road's end (the finish line).
        const double slice = sliceAt(station);
        station = std::min(roadEnd, (std::floor(station / slice + 1e-9) + 1.0) * slice);
    }
    for (qsizetype index = 0; index < stations.size(); ++index) {
        const Station &before = stations.at(std::max<qsizetype>(0, index - 1));
        const Station &after = stations.at(std::min(stations.size() - 1, index + 1));
        const QPointF along = after.ground - before.ground;
        const double lengthSquared = along.x() * along.x() + along.y() * along.y();
        if (lengthSquared < 1e-6)
            continue;
        const QPointF turn = after.right - before.right;
        // Along the road, how fast the right-hand side closes in (1 / the bend's radius).
        const double rightClosingPerM = -(turn.x() * along.x() + turn.y() * along.y()) / lengthSquared;
        constexpr double kShareOfRadius = 0.9;
        if (rightClosingPerM > 1e-6)
            stations[index].reachRightM = kShareOfRadius / rightClosingPerM;
        else if (rightClosingPerM < -1e-6)
            stations[index].reachLeftM = kShareOfRadius / -rightClosingPerM;
    }
    // A bend's measure jumps from station to station; the reach changes no
    // faster than a metre a metre, or the road's edge comes out in teeth.
    {
        constexpr double kChangePerM = 1.0;
        const QVector<Station> measured = stations;
        for (qsizetype index = 0; index < stations.size(); ++index)
            for (qsizetype other = 0; other < measured.size(); ++other) {
                const double apartM = std::abs(measured.at(other).distance - stations.at(index).distance);
                if (apartM > kRealVergeWidthM / kChangePerM)
                    continue;
                stations[index].reachLeftM = std::min(stations.at(index).reachLeftM, measured.at(other).reachLeftM + kChangePerM * apartM);
                stations[index].reachRightM = std::min(stations.at(index).reachRightM, measured.at(other).reachRightM + kChangePerM * apartM);
            }
    }
    auto toWorld = [&](const Station &station, double lateralM, double upM) {
        lateralM = std::clamp(lateralM, -station.reachLeftM, station.reachRightM);
        const QPointF ground = station.ground + station.right * lateralM;
        return QVector3D(static_cast<float>(ground.x() - pose.origin.x()), static_cast<float>(station.height + upM),
                         static_cast<float>(-(ground.y() - pose.origin.y())));
    };
    auto quad = [&](const Station &near, const Station &far, double fromLateralM, double toLateralM, double upM,
                    const QColor &colour) {
        const quint32 rgba = packColour(colour);
        const QVector3D corners[4] = {toWorld(near, fromLateralM, upM), toWorld(near, toLateralM, upM),
                                      toWorld(far, toLateralM, upM), toWorld(far, fromLateralM, upM)};
        for (const int corner : {0, 1, 2, 0, 2, 3})
            frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
    };
    // The verge: at the road's edge, a short bank down (or up) to the
    // ground, then on the ground itself, so it never stands out from the
    // land as a shelf or drops off it as a ledge.
    auto vergeQuad = [&](const Station &near, const Station &far, double fromLateralM, double toNearM, double toFarM,
                         const QColor &colour, double shoulderFromM, double shoulderToM) {
        constexpr double kOverM = 0.02;
        auto groundUp = [&](const Station &station, double lateralM) {
            if (!land)
                return kOverM;
            const QPointF map = station.ground + station.right * std::clamp(lateralM, -station.reachLeftM, station.reachRightM);
            return (land->heightAt(map) - pose.originElevation) * kElevationScale - station.height + kOverM;
        };
        const quint32 rgba = packColour(colour);
        // From the inner to the outer edge, each given at the near and far ends.
        auto strip = [&](double innerNearM, double outerNearM, double innerFarM, double outerFarM, bool innerOnRoad,
                         bool outerOnRoad = false) {
            const QVector3D corners[4] = {
                toWorld(near, innerNearM, innerOnRoad ? kOverM : groundUp(near, innerNearM)),
                toWorld(near, outerNearM, outerOnRoad ? kOverM : groundUp(near, outerNearM)),
                toWorld(far, outerFarM, outerOnRoad ? kOverM : groundUp(far, outerFarM)),
                toWorld(far, innerFarM, innerOnRoad ? kOverM : groundUp(far, innerFarM))};
            for (const int corner : {0, 1, 2, 0, 2, 3})
                frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
        };
        const double side = toNearM + toFarM < 2.0 * fromLateralM ? -1.0 : 1.0;
        double fromNearM = fromLateralM;
        double fromFarM = fromLateralM;
        // A guard rail or wall stands on a level shoulder at the road's height.
        if (shoulderFromM > 0.0 || shoulderToM > 0.0) {
            const double shoulderNearM = fromLateralM + side * std::min(shoulderFromM, std::abs(toNearM - fromLateralM));
            const double shoulderFarM = fromLateralM + side * std::min(shoulderToM, std::abs(toFarM - fromLateralM));
            strip(fromLateralM, shoulderNearM, fromLateralM, shoulderFarM, true, true);
            fromNearM = shoulderNearM;
            fromFarM = shoulderFarM;
            if (std::abs(toNearM - fromNearM) < 1e-3 && std::abs(toFarM - fromFarM) < 1e-3)
                return;
        }
        const double widthM = std::max(std::abs(toNearM - fromNearM), std::abs(toFarM - fromFarM));
        auto benchedAt = [&](const Station &station, double lateralM) {
            return land && land->benched(station.ground + station.right * std::clamp(lateralM, -station.reachLeftM, station.reachRightM));
        };
        // The bench's fine ground keeps level with the road a little way out,
        // then makes its own bank: the verge need only reach it. (A long bank
        // of its own, round a hairpin's inside, would cross the other leg's.)
        const bool benched = benchedAt(near, fromNearM + side * kOntoBenchM) && benchedAt(far, fromFarM + side * kOntoBenchM);
        const double bankM = benched ? std::min(kOntoBenchM, widthM)
                                     : std::max(vergeBankM(groundUp(near, fromNearM + side * kVergeBankProbeM) - kOverM),
                                                vergeBankM(groundUp(far, fromFarM + side * kVergeBankProbeM) - kOverM));
        if (widthM <= bankM) {
            strip(fromNearM, toNearM, fromFarM, toFarM, true);
            return;
        }
        auto toward = [&](double fromM, double toM, double outM) { return fromM + side * std::min(outM, std::abs(toM - fromM)); };
        const double bankNearM = toward(fromNearM, toNearM, bankM);
        const double bankFarM = toward(fromFarM, toFarM, bankM);
        strip(fromNearM, bankNearM, fromFarM, bankFarM, true);
        // Beyond it the bench's ground is the verge: strips laid over it
        // would cut above it where it bends.
        if (benched && benchedAt(near, toNearM) && benchedAt(far, toFarM))
            return;
        // Out on the ground in steps, so it follows the land's bumps.
        constexpr double kGroundStepM = 4.0;
        const int steps = std::max(1, static_cast<int>(std::ceil((widthM - bankM) / kGroundStepM)));
        auto at = [&](double bankEndM, double toM, int step) { return bankEndM + (toM - bankEndM) * step / steps; };
        for (int step = 0; step < steps; ++step)
            strip(at(bankNearM, toNearM, step), at(bankNearM, toNearM, step + 1), at(bankFarM, toFarM, step),
                  at(bankFarM, toFarM, step + 1), false);
    };
    // What the plough left along the road: a low edge of snow, steeper on
    // the road's side, running out where the verge is too narrow for it.
    const bool ploughed = land && land->underSnow();
    auto snowBank = [&](const Station &near, const Station &far, int side, double reachNearM, double reachFarM) {
        // Out from the road's edge, and the share of its height there.
        constexpr std::array<std::pair<double, double>, 5> kProfile{{{0.12, 0.0}, {0.42, 0.72}, {0.78, 1.0}, {1.25, 0.62}, {2.1, 0.0}}};
        // Bluer up its cut face, white on top.
        static const std::array<quint32, 4> kFaces{packColour(QColor(0xc2, 0xd2, 0xee, 128)), packColour(QColor(0xe2, 0xea, 0xf9, 128)),
                                                   packColour(QColor(0xf3, 0xf6, 0xfd, 128)), packColour(QColor(0xe6, 0xed, 0xfa, 128))};
        auto point = [&](const Station &station, double reachM, std::size_t at) {
            const double lapM = course.lapDistanceM();
            const double alongM = course.isLoop() ? std::fmod(station.distance + lapM, lapM) : station.distance;
            const QPointF lumps(alongM, side * 400.0 + 9.0 * static_cast<double>(at));
            // About level with the road, piled up only here and there.
            const double piled = std::clamp((patchField(QPointF(alongM, side * 400.0), 70.0, 148) - 0.72) / 0.15, 0.0, 1.0);
            const double highM = (0.05 + 0.07 * patchField(lumps, 3.4, 147) + piled * (0.15 + 0.4 * patchField(lumps, 3.4, 147)))
                * std::clamp((reachM - kRoadHalfWidthM - 1.0) / 1.5, 0.0, 1.0);
            const auto [outM, share] = kProfile.at(at);
            const double lateralM = side * (kRoadHalfWidthM + outM);
            const QPointF map = station.ground + station.right * std::clamp(lateralM, -station.reachLeftM, station.reachRightM);
            const double groundUpM = (land->heightAt(map) - pose.originElevation) * kElevationScale - station.height;
            // From the road's height out to the ground's, as the verge under it.
            const double baseM = std::max(groundUpM, groundUpM * outM / kProfile.back().first);
            return toWorld(station, lateralM, share > 0.0 ? baseM + highM * share : std::min(baseM, groundUpM) - 0.05);
        };
        for (std::size_t at = 0; at + 1 < kProfile.size(); ++at) {
            const QVector3D corners[4] = {point(near, reachNearM, at), point(near, reachNearM, at + 1), point(far, reachFarM, at + 1), point(far, reachFarM, at)};
            for (const int corner : {0, 1, 2, 0, 2, 3})
                frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), kFaces.at(at)});
        }
    };
    // How far each verge reaches at each station, shared by the slices either
    // side of it so their edges meet. On a bend's inside it stops short of
    // the bend's middle; where the bend is tighter than that, there is none
    // (it would fold back over the road).
    QVector<double> vergeReach(stations.size() * 2);
    for (qsizetype index = 0; index < stations.size(); ++index) {
        const Station &before = stations.at(std::max<qsizetype>(0, index - 1));
        const Station &after = stations.at(std::min(stations.size() - 1, index + 1));
        const QPointF along = after.ground - before.ground;
        const double lengthM = std::hypot(along.x(), along.y());
        const QPointF turn = after.right - before.right;
        for (const int side : {-1, 1}) {
            constexpr double kOnwardVergeM = 9.0;
            double reachM = stations.at(index).onward ? kOnwardVergeM : vergeRoomM(stations.at(index).distance, side);
            if (lengthM > 1e-6) {
                const double closingPerM = -side * (turn.x() * along.x() + turn.y() * along.y()) / (lengthM * lengthM);
                if (closingPerM > 1e-6)
                    reachM = std::min(reachM, 0.7 / closingPerM);
            }
            vergeReach[index * 2 + (side > 0 ? 1 : 0)] = reachM < kRoadHalfWidthM + 0.3 ? kRoadHalfWidthM : reachM;
        }
    }
    // Narrowing gradually towards a tight bend, not from one station to the
    // next (the quad between would fan out over the bend's inside).
    constexpr double kNarrowingPerM = 0.5;
    const QVector<double> bendReach = vergeReach;
    for (qsizetype index = 0; index < stations.size(); ++index)
        for (qsizetype other = 0; other < stations.size(); ++other) {
            const double apartM = std::abs(stations.at(other).distance - stations.at(index).distance);
            if (apartM > (kRealVergeWidthM - kRoadHalfWidthM) / kNarrowingPerM)
                continue;
            for (const int column : {0, 1})
                vergeReach[index * 2 + column] = std::min(vergeReach.at(index * 2 + column),
                                                          std::max(kRoadHalfWidthM, bendReach.at(other * 2 + column) + kNarrowingPerM * apartM));
        }
    auto pavementAt = [&](double distance, int side) { return pavementWidthBeside(distance, side); };
    // Where the centre line stops for a word painted across it (sorted along the road).
    QVector<QPair<double, double>> centreGaps;
    for (const RoadWord &word : roadWords(yourDistance - pose.seesBehindM - 10.0, yourDistance + 230.0))
        if (std::abs(word.lateralM) < word.widthM / 2.0 + 0.2)
            centreGaps.append({word.distanceM - 0.6, word.distanceM + word.lengthM + 0.6});
    // The edge lines' colour: the grade over about 50 m, blended across each
    // colour step (gradeBlended()), so it runs smoothly along the road and
    // never flickers where a climb hovers round a step.
    auto edgeGrade = [&course](double distanceM) {
        double sum = 0.0;
        for (const double offsetM : {-20.0, -10.0, 0.0, 10.0, 20.0})
            sum += course.gradeAt(distanceM + offsetM);
        return sum / 5.0;
    };
    QVector<double> surfaceChanges;   // race distances in view, in order
    if (!stations.isEmpty() && !course.surfaces().isEmpty()) {
        const double lapM = course.lapDistanceM();
        const auto lapAt = [&](double distanceM) { return course.isLoop() ? std::max(0, static_cast<int>(distanceM / lapM)) : 0; };
        for (int lap = lapAt(stations.constFirst().distance); lap <= lapAt(stations.constLast().distance); ++lap)
            for (const RaceCourse::SurfaceStretch &stretch : course.surfaces())
                surfaceChanges << lap * lapM + stretch.fromM << lap * lapM + stretch.toM;
    }
    // The rows of cobbles lie across the road: which way it runs, in a few
    // steps and over fixed stretches of it, so the stones never shift.
    constexpr double kCobbleStretchM = 6.0;
    constexpr int kCobbleWays = 32;   // to half a turn, as kCobbleWay in road.frag
    auto cobbleWay = [&](double distance) {
        const double fromM = std::floor(distance / kCobbleStretchM) * kCobbleStretchM;
        const QPointF ahead = project(fromM + kCobbleStretchM) - project(fromM);
        const int way = qRound(std::atan2(ahead.y(), ahead.x()) / M_PI * kCobbleWays);
        return ((way % kCobbleWays) + kCobbleWays) % kCobbleWays;
    };
    if (!stations.isEmpty() && !course.surfaces().isEmpty())
        for (int stretch = qCeil(std::max(0.0, stations.constFirst().distance) / kCobbleStretchM);
             stretch * kCobbleStretchM < stations.constLast().distance; ++stretch) {
            const double atM = stretch * kCobbleStretchM;
            if (course.surfaceAt(atM) == RaceCourse::Surface::Cobbles && cobbleWay(atM - kCobbleStretchM / 2.0) != cobbleWay(atM + kCobbleStretchM / 2.0))
                surfaceChanges << atM;
        }
    // What the asphalt's sections and repairs in view look like (their joints
    // in surfaceChanges too, so each starts at the same spot every frame).
    auto sectionColour = [](const RaceCourse::RoadSection &section, double times = 1.0) {
        const double shade = section.shade * times;
        // Fresh bitumen is a cooler black; with the years the pale stones show through.
        const double cool = section.wear == RaceCourse::Wear::New ? 1.04 : section.wear == RaceCourse::Wear::Old ? 0.98 : 1.0;
        return QColor(std::min(255, qRound(kRoad.red() * shade)), std::min(255, qRound(kRoad.green() * shade)),
                      std::min(255, qRound(kRoad.blue() * shade * cool)));
    };
    // A joint or a repair: a quad laid on the road, faded into it between two
    // distances, before it gets too small to draw without flickering.
    struct RoadCut {
        double fromM, toM, leftM, rightM;
        QColor road, colour;
        double fullM, goneM;
    };
    constexpr double kCutsFullM = 60.0;
    constexpr double kCutsGoneM = 140.0;
    QVector<RoadCut> roadCuts;
    if (!stations.isEmpty()) {
        const double lapM = course.lapDistanceM();
        const double nearestM = stations.constFirst().distance;
        const double furthestM = stations.constLast().distance;
        const auto lapAt = [&](double distanceM) { return course.isLoop() ? static_cast<int>(std::floor(distanceM / lapM)) : 0; };
        const auto inReach = [&](double fromM, double toM) { return toM > nearestM && fromM < yourDistance + kCutsGoneM; };
        const QVector<RaceCourse::RoadSection> &sections = course.roadSections();
        for (int lap = lapAt(nearestM); lap <= lapAt(furthestM); ++lap) {
            for (qsizetype index = 1; index < sections.size(); ++index) {
                const RaceCourse::RoadSection &before = sections.at(index - 1);
                const double atM = lap * lapM + sections.at(index).fromM;
                if (atM < nearestM || atM > furthestM || sections.at(index).sameAs(before))
                    continue;
                surfaceChanges << atM;
                if (!inReach(atM, atM) || course.surfaceAt(atM) == RaceCourse::Surface::Cobbles)
                    continue;
                // Sealed with tar: far off, where it is thinner than a pixel,
                // drawn a pixel long and paler instead.
                constexpr double kJointM = 0.07;
                constexpr double kPixelPerM2 = 1.0 / 2600.0;   // a pixel's length up the road grows with the distance squared
                constexpr double kClearOfDashM = 0.08;
                const double awayM = std::abs(atM - yourDistance) + kCameraBackM;
                const double longM = std::max(kJointM, awayM * awayM * kPixelPerM2);
                const QColor road = sectionColour(before);
                const QColor tar = fade(road, sectionColour(before, 0.62), kJointM / longM);
                roadCuts.append({atM - longM, atM, -(kRoadHalfWidthM - kEdgeLineM), -kClearOfDashM, road, tar, kCutsFullM, kCutsGoneM});
                roadCuts.append({atM - longM, atM, kClearOfDashM, kRoadHalfWidthM - kEdgeLineM, road, tar, kCutsFullM, kCutsGoneM});
            }
            for (const RaceCourse::RoadRepair &repair : course.roadRepairs()) {
                const double fromM = lap * lapM + repair.fromM;
                const double toM = lap * lapM + repair.toM;
                if (!inReach(fromM, toM))
                    continue;
                const RaceCourse::RoadSection &section = course.roadSectionAt((fromM + toM) / 2.0);
                const QColor road = sectionColour(section);
                const QColor filled = sectionColour(section, 0.84);
                const QColor sealed = sectionColour(section, 0.66);
                constexpr double kSealM = 0.04;
                constexpr double kSealFullM = 8.0;
                constexpr double kSealGoneM = 32.0;
                const double innerFromM = fromM + kSealM;
                const double innerToM = toM - kSealM;
                const double innerLeftM = repair.leftM + kSealM;
                const double innerRightM = repair.rightM - kSealM;
                roadCuts.append({innerFromM, innerToM, innerLeftM, innerRightM, road, filled, kCutsFullM, kCutsGoneM});
                // Its sealed edge fades into the filling, close by already.
                const auto seal = [&](double sealFromM, double sealToM, double leftM, double rightM) {
                    roadCuts.append({sealFromM, sealToM, leftM, rightM, filled, sealed, kSealFullM, kSealGoneM});
                };
                seal(fromM, innerFromM, repair.leftM, repair.rightM);
                seal(innerToM, toM, repair.leftM, repair.rightM);
                seal(innerFromM, innerToM, repair.leftM, innerLeftM);
                seal(innerFromM, innerToM, innerRightM, repair.rightM);
            }
        }
        std::sort(surfaceChanges.begin(), surfaceChanges.end());
    }
    for (qsizetype index = 1; index < stations.size(); ++index) {
        const Station &near = stations.at(index - 1);
        const Station &far = stations.at(index);
        const double haze = std::abs(far.distance - yourDistance) / kViewDistanceM;
        for (const int side : {-1, 1}) {
            QColor verge = kGrassNear;
            // The verge takes the ground's own cover and light in the shader
            // (alpha under 253), read at fixed map spots like the terrain's,
            // so it neither seams with the land nor swims as the slices move;
            // water beside the road too, with its surf line at the shore.
            if (land)
                verge.setAlpha(1);
            const double vergeNearM = vergeReach.at((index - 1) * 2 + (side > 0 ? 1 : 0));
            const double vergeFarM = vergeReach.at(index * 2 + (side > 0 ? 1 : 0));
            // At a junction no edge line across the other stretch's asphalt.
            const bool merged = !far.onward && !near.onward
                && edgeLineOnOtherRoad(near.distance, far.distance, side, stations.constFirst().distance, stations.constLast().distance);
            auto barrierBeside = [&](double distance) {
                const double lapPosition = course.isLoop() ? std::fmod(std::max(0.0, distance), course.lapDistanceM()) : std::max(0.0, distance);
                return land && land->barrierAt(lapPosition, side > 0) != RaceScenery::Surroundings::Barrier::None;
            };
            // Level under the whole of a barrier, then narrowing over one slice:
            // ending between two, it left a gap to see through on a steep bank.
            constexpr double kBarrierShoulderM = 1.2;
            auto shoulderAt = [&](qsizetype station) {
                const qsizetype last = std::min(stations.size() - 1, station + 1);
                for (qsizetype beside = std::max<qsizetype>(0, station - 1); beside <= last; ++beside)
                    if (barrierBeside(stations.at(beside).distance))
                        return kBarrierShoulderM;
                return 0.0;
            };
            const double shoulderNearM = merged ? 0.0 : shoulderAt(index - 1);
            const double shoulderFarM = merged ? 0.0 : shoulderAt(index);
            vergeQuad(near, far, side * kRoadHalfWidthM, side * vergeNearM, side * vergeFarM, verge, shoulderNearM, shoulderFarM);
            if (ploughed && !merged && !barrierBeside(near.distance) && !barrierBeside(far.distance))
                snowBank(near, far, side, std::abs(vergeNearM), std::abs(vergeFarM));
            if (!merged)
                quad(near, far, side * kRoadHalfWidthM, side * (kRoadHalfWidthM - kEdgeLineM), 0.05,
                     fade(RaceColours::gradeBlended(edgeGrade(near.distance)), kHaze, haze * 0.6));
        }
        const double sliceM = far.distance - near.distance;
        auto between = [&](double distance) {
            const double share = sliceM > 0.0 ? std::clamp((distance - near.distance) / sliceM, 0.0, 1.0) : 0.0;
            return Station{distance, near.ground + (far.ground - near.ground) * share,
                           near.right + (far.right - near.right) * share, near.height + (far.height - near.height) * share, near.onward || far.onward,
                           near.reachLeftM + (far.reachLeftM - near.reachLeftM) * share,
                           near.reachRightM + (far.reachRightM - near.reachRightM) * share};
        };
        auto cobbled = [&](double distance) {
            return course.surfaceAt(std::max(0.0, distance)) == RaceCourse::Surface::Cobbles;
        };
        auto roadColour = [&](double distance) {
            const RaceCourse::RoadSection &section = course.roadSectionAt(distance);
            const bool stones = cobbled(distance);
            QColor colour = fade(stones ? kCobbles : sectionColour(section), kHaze, haze * 0.6);
            // Stones, cracks or only grain in the shader.
            if (stones)
                colour.setBlue(cobbleWay(distance));
            colour.setAlpha(stones ? 252 : section.wear == RaceCourse::Wear::Old ? 251 : 254);
            return colour;
        };
        // In strips: round a bend on a climb a slice twists, and across the
        // whole road one quad's diagonal stood centimetres off it, through
        // the edge lines in teeth and over the riders' wheels. Under each
        // edge line a strip laid as the line is, so the two never cross.
        constexpr std::array<double, 7> kStripsM{-kRoadHalfWidthM + kEdgeLineM, -2.2, -1.1, 0.0, 1.1, 2.2, kRoadHalfWidthM - kEdgeLineM};
        auto lay = [&](const Station &from, const Station &to) {
            const QColor colour = roadColour((from.distance + to.distance) / 2.0);
            quad(from, to, -kRoadHalfWidthM, -(kRoadHalfWidthM - kEdgeLineM), 0.04, colour);
            for (std::size_t strip = 0; strip + 1 < kStripsM.size(); ++strip)
                quad(from, to, kStripsM.at(strip), kStripsM.at(strip + 1), 0.04, colour);
            quad(from, to, kRoadHalfWidthM, kRoadHalfWidthM - kEdgeLineM, 0.04, colour);
        };
        // Cut where the surface changes, so the cobbles start at the same spot every frame.
        double laidTo = near.distance;
        for (const double change : std::as_const(surfaceChanges))
            if (change > laidTo + 1e-6 && change < far.distance - 1e-6) {
                lay(between(laidTo), between(change));
                laidTo = change;
            }
        lay(laidTo > near.distance ? between(laidTo) : near, far);
        // Where a corner is too sharp for the road's inside edge (held in
        // short so it does not fold), the corner's inside is paved: a disc
        // of the road's width round the line, sloping with it, a little
        // under the road so it shows only where the road leaves a gap.
        if (std::min(far.reachLeftM, far.reachRightM) < kRoadHalfWidthM && far.distance > near.distance) {
            const double rise = (far.height - near.height) / (far.distance - near.distance);
            const QPointF forward(-far.right.y(), far.right.x());
            const quint32 rgba = packColour(roadColour(far.distance));
            constexpr int kRim = 20;
            constexpr double kUnderM = -0.06;
            auto rimAt = [&](int step) {
                const double angle = 2.0 * M_PI * step / kRim;
                const QPointF offset = (far.right * std::cos(angle) + forward * std::sin(angle)) * kRoadHalfWidthM;
                const QPointF ground = far.ground + offset;
                const double up = far.height + kUnderM + rise * QPointF::dotProduct(offset, forward);
                return QVector3D(static_cast<float>(ground.x() - pose.origin.x()), static_cast<float>(up),
                                 static_cast<float>(-(ground.y() - pose.origin.y())));
            };
            const QVector3D middle(static_cast<float>(far.ground.x() - pose.origin.x()), static_cast<float>(far.height + kUnderM),
                                   static_cast<float>(-(far.ground.y() - pose.origin.y())));
            for (int step = 0; step < kRim; ++step)
                for (const QVector3D &corner : {middle, rimAt(step), rimAt(step + 1)})
                    frame.road.append({corner.x(), corner.y(), corner.z(), rgba});
        }
        // Centre dashes, 6 m on, 6 m off, cut where they start and end so
        // they slide past smoothly rather than a slice at a time.
        constexpr double kDashM = 6.0;
        if (sliceM <= 0.0)
            continue;
        // The slice cut where fixed \a stepM stretches of the road begin, so
        // things that start and stop along it (pavements, barriers) do so at
        // the same spot every frame, not at whichever slice edge is nearest.
        auto inStretches = [&](double stepM, const auto &draw) {
            double from = near.distance;
            while (from < far.distance - 1e-6) {
                const double to = std::min(far.distance, (std::floor(from / stepM + 1e-9) + 1.0) * stepM);
                draw(between(from), between(to), (from + to) / 2.0);
                from = to;
            }
        };
        // In town a pavement runs along the road, behind a kerb: in 20 m
        // stretches with houses beside them, so it never comes and goes in scraps.
        constexpr double kPavementStretchM = 20.0;
        inStretches(kPavementStretchM, [&](const Station &from, const Station &to, double middle) {
            for (const int side : {-1, 1}) {
                const double pavementM = from.onward ? 0.0 : pavementAt(middle, side);
                if (pavementM <= 0.0)
                    continue;
                QColor paving = fade(QColor(0xc4, 0xbd, 0xae), kHaze, haze * 0.6);
                paving.setAlpha(253);
                quad(from, to, side * (kRoadHalfWidthM + 0.15), side * (kRoadHalfWidthM + pavementM), kKerbM, paving);
                const QColor kerbColour = fade(QColor(0xd8, 0xd3, 0xc8), kHaze, haze * 0.6);
                quad(from, to, side * kRoadHalfWidthM, side * (kRoadHalfWidthM + 0.15), kKerbM + 0.005, kerbColour);
                const double edge = side * kRoadHalfWidthM;
                const quint32 rgba = packColour(fade(kerbColour, QColor(0x55, 0x55, 0x55), 0.35));
                auto upright = [&](const QVector3D &low, const QVector3D &lowBeyond, const QVector3D &highBeyond, const QVector3D &high) {
                    const QVector3D corners[4] = {low, lowBeyond, highBeyond, high};
                    for (const int corner : {0, 1, 2, 0, 2, 3})
                        frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
                };
                upright(toWorld(from, edge, 0.04), toWorld(to, edge, 0.04), toWorld(to, edge, kKerbM), toWorld(from, edge, kKerbM));
                if (!land)
                    continue;
                // Where the ground beside the road lies lower it stands on a wall, not on air.
                const double outer = side * (kRoadHalfWidthM + pavementM);
                auto footUp = [&](const Station &station) {
                    constexpr double kIntoGroundM = 0.15;
                    const QPointF map = station.ground + station.right * std::clamp(outer, -station.reachLeftM, station.reachRightM);
                    return std::min(0.0, (land->heightAt(map) - pose.originElevation) * kElevationScale - station.height) - kIntoGroundM;
                };
                upright(toWorld(from, outer, footUp(from)), toWorld(to, outer, footUp(to)), toWorld(to, outer, kKerbM), toWorld(from, outer, kKerbM));
                for (const auto &[end, beyondM] : {std::pair{&from, -1.0}, {&to, 1.0}}) {
                    const double narrowerM = pavementAt(end->distance + beyondM, side);
                    if (narrowerM >= pavementM)
                        continue;
                    const double inner = side * (kRoadHalfWidthM + std::max(0.0, narrowerM));
                    upright(toWorld(*end, inner, footUp(*end)), toWorld(*end, outer, footUp(*end)), toWorld(*end, outer, kKerbM), toWorld(*end, inner, kKerbM));
                }
            }
        });
        const QColor dashColour = fade(QColor(235, 235, 235), kRoad, haze);
        const auto firstDash = static_cast<qint64>(std::floor(near.distance / (2 * kDashM)));
        const auto lastDash = static_cast<qint64>(std::floor(far.distance / (2 * kDashM)));
        for (qint64 dashIndex = firstDash; dashIndex <= lastDash; ++dashIndex) {
            const double dashStart = static_cast<double>(dashIndex) * 2 * kDashM;
            double from = std::max(near.distance, dashStart);
            const double to = std::min(far.distance, dashStart + kDashM);
            if (cobbled((from + to) / 2.0))   // nobody paints a line on cobbles
                continue;
            // The line stops where a word is painted across it, so its letters read.
            for (const auto &[gapFrom, gapTo] : std::as_const(centreGaps)) {
                if (gapTo <= from || gapFrom >= to)
                    continue;
                if (gapFrom > from && from >= 0.0)
                    quad(between(from), between(gapFrom), -0.08, 0.08, 0.06, dashColour);
                from = std::max(from, gapTo);
            }
            if (to > from && from >= 0.0)
                quad(between(from), between(to), -0.08, 0.08, 0.06, dashColour);
        }
        auto mark = [&](double from, double to, double left, double right, const QColor &colour) {
            from = std::max(near.distance, from);
            to = std::min(far.distance, to);
            if (to > from)
                quad(between(from), between(to), left, right, 0.07, colour);
        };
        for (const RoadCut &cut : std::as_const(roadCuts)) {
            const double from = std::max(near.distance, cut.fromM);
            const double to = std::min(far.distance, cut.toM);
            if (to <= from)
                continue;
            const double awayM = std::max(std::abs(from - yourDistance), std::abs(to - yourDistance));
            if (awayM >= cut.goneM)
                continue;
            const double shown = std::clamp((cut.goneM - awayM) / (cut.goneM - cut.fullM), 0.0, 1.0);
            QColor colour = fade(fade(cut.road, cut.colour, shown), kHaze, haze * 0.6);
            colour.setAlpha(254);
            quad(between(from), between(to), cut.leftM, cut.rightM, 0.06, colour);
        }
        // The start: a white line across the road, under the START banner.
        mark(-0.25, 0.25, -kRoadHalfWidthM, kRoadHalfWidthM, QColor(0xf2, 0xf2, 0xf2));
        if (!course.isLoop()) {
            constexpr int kSquares = 8;
            const double finish = course.totalDistanceM();
            const double squareM = 2 * kRoadHalfWidthM / kSquares;
            for (int row = 0; row < 2; ++row)
                for (int square = 0; square < kSquares; ++square) {
                    const double left = -kRoadHalfWidthM + squareM * square;
                    const double from = finish - 1.0 + row * 0.5;
                    mark(from, from + 0.5, left, left + squareM, (row + square) % 2 ? Qt::black : Qt::white);
                }
        }
        // Guard rails, stone walls and fences along the edge, where the real road has them.
        constexpr double kBarrierRangeM = 220.0;
        if (land && far.distance - yourDistance < kBarrierRangeM) {
            // What road.frag shades as a barrier rather than as paint on the road.
            constexpr int kRailAlpha = 128;
            constexpr int kStoneAlpha = 129;
            using Barrier = RaceScenery::Surroundings::Barrier;
            // A wall between two stations: from \a lateral, \a low to \a high metres up.
            auto face = [&](const Station &from, const Station &to, double lateral, double low, double high,
                            const QColor &colour) {
                const quint32 rgba = packColour(colour);
                const QVector3D corners[4] = {toWorld(from, lateral, low), toWorld(to, lateral, low),
                                              toWorld(to, lateral, high), toWorld(from, lateral, high)};
                for (const int corner : {0, 1, 2, 0, 2, 3})
                    frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
            };
            auto flat = [&](const Station &from, const Station &to, double fromLateral, double toLateral, double up,
                            const QColor &colour) {
                const quint32 rgba = packColour(colour);
                const QVector3D corners[4] = {toWorld(from, fromLateral, up), toWorld(from, toLateral, up),
                                              toWorld(to, toLateral, up), toWorld(to, fromLateral, up)};
                for (const int corner : {0, 1, 2, 0, 2, 3})
                    frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
            };
            // Upright posts every \a spacing metres from \a start to \a end: lit face to the road, darker sides.
            auto posts = [&](double start, double end, double spacing, double lateral, double halfWidth, double high,
                             const QColor &colour, double footM) {
                const auto first = static_cast<qint64>(std::ceil(start / spacing));
                const auto last = static_cast<qint64>(std::floor((end - 1e-6) / spacing));
                for (qint64 post = first; post <= last; ++post) {
                    const double at = static_cast<double>(post) * spacing;
                    const Station from = between(at - halfWidth);
                    const Station to = between(at + halfWidth);
                    const double inner = lateral - (lateral > 0 ? halfWidth : -halfWidth);
                    const double outer = lateral + (lateral > 0 ? halfWidth : -halfWidth);
                    face(from, to, inner, footM, high, colour);
                    const QColor side = colour.darker(135);
                    const quint32 rgba = packColour(side);
                    for (const Station *end : {&from, &to}) {
                        const QVector3D corners[4] = {toWorld(*end, inner, footM), toWorld(*end, outer, footM),
                                                      toWorld(*end, outer, high), toWorld(*end, inner, high)};
                        for (const int corner : {0, 1, 2, 0, 2, 3})
                            frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
                    }
                    flat(from, to, inner, outer, high, colour.lighter(115));
                }
            };
            constexpr double kBarrierStretchM = 10.0;
            const bool mallorcan = houseStyleNamed(land->houseStyle()) == HouseStyle::Mallorca;
            inStretches(kBarrierStretchM, [&](const Station &from, const Station &to, double middle) {
                const double lapPosition = course.isLoop() ? std::fmod(middle, course.lapDistanceM()) : middle;
                for (const int side : {-1, 1}) {
                    const Barrier barrier = from.onward ? Barrier::None : land->barrierAt(lapPosition, side > 0);
                    if (barrier == Barrier::None || barrier == Barrier::RockCutting)   // rock: one of gpuProps()
                        continue;
                    if (barrier != Barrier::Battlement && pavementWidthBeside(middle, side) > 0.0)   // not in front of people's doors
                        continue;
                    const double edge = side * (kRoadHalfWidthM + 0.7);
                    const double out = side;   // away from the road
                    // Not on the other leg's asphalt, and not at a hairpin's
                    // apex, where the road's own edge is held in short of it.
                    if (edgeLineOnOtherRoad(from.distance, to.distance, side))
                        continue;
                    auto reach = [side](const Station &station) { return side > 0 ? station.reachRightM : station.reachLeftM; };
                    if (std::min(reach(from), reach(to)) < std::abs(edge) + 0.3)
                        continue;
                    // Where the ground falls away under it, it reaches down
                    // into the ground rather than floating at the road's height.
                    double footM = 0.0;
                    for (const Station *end : {&from, &to})
                        for (const double lateral : {edge, edge + out * 0.5}) {
                            const QPointF map = end->ground + end->right * lateral;
                            footM = std::min(footM, (land->heightAt(map) - pose.originElevation) * kElevationScale - end->height);
                        }
                    constexpr double kDeepestFootM = 1.5;   // deeper reads as stilts
                    footM = std::max(footM - 0.2, -kDeepestFootM);
                    switch (barrier) {
                    case Barrier::GuardRail: {
                        // A galvanised W-beam on dark posts: the beam's face, a lit top lip and its shaded underside.
                        const QColor steel(0xb4, 0xba, 0xbf, kRailAlpha);
                        posts(from.distance, to.distance, 4.0, edge + out * 0.2, 0.06, 0.72, QColor(0x5a, 0x5e, 0x62, kRailAlpha), footM);
                        face(from, to, edge, 0.66, 0.74, steel);
                        face(from, to, edge, 0.58, 0.66, steel.darker(118));   // the groove
                        face(from, to, edge, 0.5, 0.58, steel);
                        face(from, to, edge, 0.45, 0.5, steel.darker(150));
                        flat(from, to, edge, edge + out * 0.12, 0.74, steel.lighter(118));
                        break;
                    }
                    case Barrier::Battlement:
                    case Barrier::StoneWall: {
                        if (mallorcan) {
                            // The cape road's low parapet: pale limestone in long lengths, a gap to let the rain out
                            // between them; by the lighthouse battlements on a lower wall.
                            const bool battled = barrier == Barrier::Battlement;
                            const double lengthM = battled ? 2.4 : 10.0;
                            const double gapM = battled ? 0.6 : 0.5;
                            const double thickM = 0.45;
                            constexpr double kCapM = 1.1;   // a capstone's length
                            constexpr double kLowM = 0.36;
                            const QColor limestone(0xcc, 0xc4, 0xb2, kStoneAlpha);
                            // Built by hand and seventy years out in the weather: it sinks and rises, leans in and
                            // out, and every capstone lies its own way.
                            auto worn = [side](double alongM, int salt) {
                                const double cell = std::floor(alongM);
                                const double share = alongM - cell;
                                const auto key = static_cast<qint64>(cell) * 2 + (side > 0 ? 1 : 0);
                                return scatter(key, salt) * (1.0 - share) + scatter(key + 2, salt) * share - 0.5;
                            };
                            auto wall = [&](double startM, double endM, double highM, bool capped) {
                                auto topAt = [&](double alongM) { return highM + 0.16 * worn(alongM / 7.0, 194) + 0.07 * worn(alongM / 1.7, 195); };
                                auto inAt = [&](double alongM) { return edge + out * 0.12 * worn(alongM / 5.0, 196); };
                                auto upright = [&](const Station &a, const Station &b, double fromOut, double toOut, double fromLow, double toLow, double fromHigh, double toHigh, const QColor &colour) {
                                    const quint32 rgba = packColour(colour);
                                    const QVector3D corners[4] = {toWorld(a, fromOut, fromLow), toWorld(b, toOut, toLow), toWorld(b, toOut, toHigh), toWorld(a, fromOut, fromHigh)};
                                    for (const int corner : {0, 1, 2, 0, 2, 3})
                                        frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
                                };
                                auto level = [&](const Station &a, const Station &b, double fromIn, double toIn, double fromOuter, double toOuter, double fromUp, double toUp, const QColor &colour) {
                                    const quint32 rgba = packColour(colour);
                                    const QVector3D corners[4] = {toWorld(a, fromIn, fromUp), toWorld(a, fromOuter, fromUp), toWorld(b, toOuter, toUp), toWorld(b, toIn, toUp)};
                                    for (const int corner : {0, 1, 2, 0, 2, 3})
                                        frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
                                };
                                for (auto each = static_cast<qint64>(std::floor(startM / kCapM + 1e-6)); static_cast<double>(each) * kCapM < endM - 1e-6; ++each) {
                                    const double fromM = std::max(startM, static_cast<double>(each) * kCapM), toM = std::min(endM, static_cast<double>(each + 1) * kCapM);
                                    if (toM - fromM < 0.02)
                                        continue;
                                    const qint64 key = each * 2 + (side > 0 ? 1 : 0);
                                    const double sits = 0.03 * (scatter(key, 198) - 0.5);
                                    const Station a = between(fromM), b = between(toM);
                                    const double inA = inAt(fromM), inB = inAt(toM), topA = topAt(fromM) + sits, topB = topAt(toM) + sits;
                                    const double bodyA = capped ? topA - 0.1 : topA, bodyB = capped ? topB - 0.1 : topB;
                                    const double outA = inA + out * thickM, outB = inB + out * thickM;
                                    upright(a, b, inA, inB, footM, footM, bodyA, bodyB, limestone);
                                    upright(a, b, outA, outB, footM, footM, bodyA, bodyB, limestone.darker(106));
                                    if (!capped) {
                                        level(a, b, inA, inB, outA, outB, bodyA, bodyB, limestone.lighter(108));
                                        continue;
                                    }
                                    const double wide = out * (0.03 + 0.05 * scatter(key, 199));
                                    const double tone = 0.93 + 0.13 * scatter(key, 200);
                                    const QColor cap = QColor::fromRgb(static_cast<int>(0xd6 * tone), static_cast<int>(0xd0 * tone), static_cast<int>(0xc2 * tone), kRailAlpha);
                                    upright(a, b, inA - wide, inB - wide, bodyA, bodyB, topA, topB, cap);
                                    upright(a, b, outA + wide, outB + wide, bodyA, bodyB, topA, topB, cap.darker(108));
                                    level(a, b, inA - wide, inB - wide, outA + wide, outB + wide, topA, topB, cap.lighter(106));
                                    // The joint with the next one, which lies a little higher or lower.
                                    for (const auto &[at, inner, outer, low, high] : {std::tuple{&a, inA, outA, bodyA, topA}, std::tuple{&b, inB, outB, bodyB, topB}})
                                        upright(*at, *at, inner - wide, outer + wide, low, low, high, high, cap);
                                }
                                for (const double cutM : {startM, endM}) {
                                    const Station cut = between(cutM);
                                    const double inner = inAt(cutM);
                                    upright(cut, cut, inner, inner + out * thickM, footM, footM, topAt(cutM) - (capped ? 0.1 : 0.0), topAt(cutM) - (capped ? 0.1 : 0.0), limestone.darker(112));
                                }
                            };
                            if (battled)
                                wall(from.distance, to.distance, kLowM, false);
                            for (auto each = static_cast<qint64>(std::floor(from.distance / lengthM + 1e-6)); static_cast<double>(each) * lengthM < to.distance - 1e-6; ++each) {
                                const double startM = std::max(from.distance, static_cast<double>(each) * lengthM);
                                const double endM = std::min(to.distance, static_cast<double>(each + 1) * lengthM - gapM);
                                if (endM - startM > 0.1)
                                    wall(startM, endM, battled ? 0.72 : 0.58 + 0.08 * scatter(each * 2 + (side > 0 ? 1 : 0), 193), true);
                            }
                            break;
                        }
                        // Dry stone: textured face, a lighter capping.
                        const QColor stone(0x9c, 0x92, 0x82, kStoneAlpha);
                        face(from, to, edge, footM, 0.85, stone);
                        const QColor cap(0xb4, 0xab, 0x9b, kStoneAlpha);
                        flat(from, to, edge, edge + out * 0.45, 0.9, cap);
                        face(from, to, edge, 0.85, 0.9, cap.darker(110));
                        // Its far side and both ends: seen where it starts, stops or bends away.
                        face(from, to, edge + out * 0.45, footM, 0.9, stone.darker(112));
                        for (const Station *end : {&from, &to}) {
                            const quint32 rgba = packColour(stone.darker(118));
                            const QVector3D corners[4] = {toWorld(*end, edge, footM), toWorld(*end, edge + out * 0.45, footM),
                                                          toWorld(*end, edge + out * 0.45, 0.9), toWorld(*end, edge, 0.9)};
                            for (const int corner : {0, 1, 2, 0, 2, 3})
                                frame.road.append({corners[corner].x(), corners[corner].y(), corners[corner].z(), rgba});
                        }
                        break;
                    }
                    case Barrier::Fence:
                    case Barrier::RockCutting:
                    case Barrier::None: {
                        // A post-and-rail wooden fence.
                        const QColor wood(0x7a, 0x62, 0x48, kRailAlpha);
                        posts(from.distance, to.distance, 2.5, edge, 0.06, 1.1, wood, footM);
                        face(from, to, edge - out * 0.07, 0.45, 0.57, wood.lighter(108));
                        face(from, to, edge - out * 0.07, 0.88, 1.0, wood.lighter(108));
                        break;
                    }
                    }
                }
            });
        }
    }
    return frame;
}

QVector<RaceView::RoadWord> RaceView::roadWords(double fromM, double toM) const
{
    // In the country's own words; the first two also go before your name.
    using Cheers = std::array<const char *, 4>;
    static const Cheers kFrench{"ALLEZ", "VAS-Y", "ALLEZ ALLEZ", "GO"};
    static const Cheers kAlpine{"ALLEZ", "HOP HOP", "VAS-Y", "ON EST ICI"};
    static const Cheers kItalian{"FORZA", "DAI", "VAI VAI", "DAI DAI"};
    static const Cheers kSpanish{"VAMOS", "VENGA", "VAMOS VAMOS", "VENGA VENGA"};
    static const Cheers kFlemish{"KOM AAN", "HUP", "HUP HUP", "ALLEZ"};
    const RaceScenery::Surroundings *land = m_race->course().surroundings();
    const HouseStyle country = houseStyleNamed(land ? land->houseStyle() : QString());
    const Cheers &cheers = country == HouseStyle::Riviera ? kItalian : country == HouseStyle::Mallorca ? kSpanish : country == HouseStyle::Flemish ? kFlemish : country == HouseStyle::Alpine ? kAlpine : kFrench;
    // Alpe d'Huez is painted from edge to edge, for weeks after the Tour.
    const bool covered = country == HouseStyle::Alpine;
    const double wordSpacingM = covered ? 13.0 : 35.0;
    // Only on a climb's upper part: from this share of the way up.
    constexpr double kFromShareUp = 0.45;
    const RaceCourse &course = m_race->course();
    constexpr double kWordLengthM = 2.6;
    const double jitterM = covered ? 7.0 : 20.0;
    QVector<RoadWord> words;
    // From a slot back: a word sits up to half the jitter off its slot, so the
    // slot before the first one in range can still put a word in front of the camera.
    for (auto slot = static_cast<qint64>(std::floor(std::max(0.0, fromM - jitterM / 2.0 - kWordLengthM) / wordSpacingM));
         slot * wordSpacingM <= toM + jitterM / 2.0; ++slot) {
        const double distance = static_cast<double>(slot) * wordSpacingM + (scatter(slot, 40) - 0.5) * jitterM;
        if (distance + kWordLengthM < fromM || distance > toM)
            continue;
        const RaceCourse::NamedClimb *on = nullptr;
        for (const RaceCourse::NamedClimb &climb : course.climbs())
            if (distance > climb.startM + 50.0 && distance < climb.endM() - 10.0)
                on = &climb;
        if (!on || course.gradeAt(distance) < 0.05)
            continue;
        const double shareUp = std::clamp((distance - on->startM) / std::max(1.0, on->lengthM), 0.0, 1.0);
        if (shareUp < kFromShareUp
            || scatter(slot, 41) >= (covered ? 0.35 : 0.2) + 0.5 * (shareUp - kFromShareUp) / (1.0 - kFromShareUp))
            continue;
        QString text;
        const auto pickCheer = static_cast<std::size_t>(scatter(slot, 43) * static_cast<double>(cheers.size())) % cheers.size();
        if (scatter(slot, 44) < 0.55 && !m_riderName.isEmpty())
            text = QStringLiteral("%1 %2").arg(QLatin1String(cheers.at(scatter(slot, 45) < 0.6 ? 0 : 1)), m_riderName);
        else
            text = QLatin1String(cheers.at(pickCheer));
        const QColor paint = scatter(slot, 46) < 0.75 ? QColor(0xf4, 0xf4, 0xee) : QColor(0xf5, 0xd0, 0x2e);
        const double widthM = std::clamp(0.55 * static_cast<double>(text.size()), 1.6, 4.2);
        const double lateral = (scatter(slot, 47) - 0.5) * 2.0 * std::max(0.0, kRoadHalfWidthM - 0.4 - widthM / 2.0);
        words.append({distance, kWordLengthM, lateral, widthM, text, paint});
    }
    return words;
}

// The riders, their shadows, numbers and name tags, the signs and the
// banners for the graphics card, built for this frame's camera.
void RaceView::buildGpuScene(const QSizeF &areaPx) const
{
    m_gpuUnseenBody.clear();
    m_gpuRiders.clear();
    for (Speech &speech : m_speeches)
        speech.inSight = false;   // until their rider is placed below
    m_gpuRidersSeeThrough.clear();
    m_gpuSeeThroughCasters = 0;
    m_gpuShadows.clear();
    m_gpuPanels.clear();
    const QRectF area(QPointF(0, 0), areaPx);
    const RaceCourse &course = m_race->course();
    const QVector<RaceSimulation::Rider> &riders = m_race->riders();
    const RaceSimulation::Rider &you = riders.constFirst();
    const double yourDistance = std::max(-kStartGridM, you.distanceM);
    const double lastDistance = course.isLoop() ? 1e12 : course.totalDistanceM();
    const double firstDistance = -kStartGridM - kLeadInM;
    const double raceSec = m_race->elapsedSec();

    // World: x east, y up, z south, in metres from you (floats stay precise).
    const std::optional<TurningRound> youTurning = turningRound(yourDistance, you.lateralM);
    const QPointF origin = youTurning ? youTurning->middle : project(yourDistance);   // as moveCamera()
    const double originElevation = youTurning ? youTurning->elevationM : course.elevationAt(yourDistance);
    auto height = [&](double distance) {
        return (course.elevationAt(std::clamp(distance, firstDistance, lastDistance)) - originElevation) * kElevationScale;
    };
    auto heading = [&](double distance) {
        const QPointF ahead = project(std::min(distance + 3.0, lastDistance));
        const QPointF behind = project(std::max(firstDistance, std::min(distance, lastDistance) - 3.0));
        const QPointF direction = ahead - behind;
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : QPointF(0, 1);
    };
    auto toWorld = [&](const QPointF &ground, double elevation) {
        return QVector3D(static_cast<float>(ground.x() - origin.x()), static_cast<float>(elevation),
                         static_cast<float>(-(ground.y() - origin.y())));
    };
    // lateralM > 0 is right of the direction of travel.
    auto mapPoint = [&](double distance, double lateralM) {
        const double clamped = std::clamp(distance, firstDistance, lastDistance);
        const QPointF along = heading(clamped);
        return project(clamped) + QPointF(along.y(), -along.x()) * lateralM;
    };
    auto world = [&](double distance, double lateralM, double upM = 0.0) {
        return toWorld(mapPoint(distance, lateralM), height(distance) + upM);
    };

    const CameraPose pose = moveCamera();
    const QVector3D toTarget = pose.target - pose.eye;
    const QVector3D facing = QVector3D(toTarget.x(), 0.0f, toTarget.z()).normalized();
    const QVector3D eye = pose.eye;
    const Lens lens(eye, pose.target, area, pose.fovDeg);
    const DayLight daylight = dayLightAt(hourOfDay(m_hour));
    g_goldenHour.store(static_cast<float>(goldenHourAt(daylight.sunElevationDeg) * (1.0 - 0.8 * m_weatherGrey)));
    // By day the card's shadow map casts every shadow; after sunset or under
    // cloud (the sun's shadows faint) riders stand in a pool of shade instead.
    const double sunShare = sunShadowShareAt(daylight.sunElevationDeg) * (1.0 - 0.9 * m_weatherGrey);
    g_toonSun = toonSunFor(daylight);
    // The fans' cached bodies are lit for the light they were built in: the
    // golden hour in twentieths, the toon sun to about a degree.
    auto rounded = [](float value) { return static_cast<qint64>(std::lround((value + 1.0f) * 50.0f)); };
    const qint64 fanLight = static_cast<qint64>(std::lround(goldenHourAt(daylight.sunElevationDeg) * 20.0))
        + 21 * (rounded(g_toonSun.x()) + 101 * (rounded(g_toonSun.y()) + 101 * rounded(g_toonSun.z())));
    if (fanLight != m_fanLight) {
        m_fanBodies.clear();
        m_fanNearBodies.clear();
        m_fanLight = fanLight;
    }
    const RaceScenery::Surroundings *land = course.surroundings();
    const QPointF eyeMap = origin + QPointF(eye.x(), -eye.z());
    const QPointF mapFacing(facing.x(), -facing.z());
    auto inView = [&](const QPointF &mapMetres, double sizeM) {
        const QPointF offset = mapMetres - eyeMap;
        const double ahead = QPointF::dotProduct(offset, mapFacing);
        const double across = std::abs(offset.x() * mapFacing.y() - offset.y() * mapFacing.x());
        return ahead > -sizeM && across < ahead * 1.45 + sizeM;
    };
    if (land) {
        const QVector<RaceScenery::Surroundings::Landmark> &landmarks = land->landmarks();
        gpuLandmarks();   // also where each sign's road runs
        for (qsizetype markIndex = 0; markIndex < landmarks.size(); ++markIndex) {
            const RaceScenery::Surroundings::Landmark &landmark = landmarks.at(markIndex);
            const QPointF offset = landmark.position - eyeMap;
            const double distance = std::hypot(offset.x(), offset.y());
            const bool sign = landmark.kind == QLatin1String("hairpin") || landmark.kind == QLatin1String("placesign");
            if ((sign && distance > kHairpinSignRangeM) || !inView(landmark.position, 200.0))
                continue;
            // The words cut into the road builder's monument, as they stand there.
            constexpr double kInscriptionRangeM = 90.0;
            if (landmark.kind == QLatin1String("parietti") && distance < kInscriptionRangeM && markIndex < m_landmarkFront.size()) {
                const QPointF front = m_landmarkFront.at(markIndex);
                const QPointF across(-front.y(), front.x());
                constexpr double kProudM = 0.785;   // of GpuShapes' roadBuilderMonument()
                constexpr double kWideM = 1.3, kHighM = 0.92, kLowM = 0.65;
                auto on = [&](double acrossM, double upM) {
                    return toWorld(landmark.position + across * acrossM + front * kProudM, (landmark.baseM - originElevation) * kElevationScale + upM);
                };
                m_gpuPanels.append({{on(-kWideM / 2.0, kLowM), on(kWideM / 2.0, kLowM), on(kWideM / 2.0, kLowM + kHighM), on(-kWideM / 2.0, kLowM + kHighM)},
                                    QStringLiteral("parietti"), QSizeF(kWideM, kHighM), [carved = font()](QPainter &face, const QRectF &box) {
                                        face.fillRect(box, QColor(0xcf, 0xca, 0xbe));
                                        static const std::array<const char *, 6> kLines{"AL INGENIERO", "ANTONIO PARIETTI COLL", "POR SU CAPACIDAD CREADORA", "INICIADA CON ESTA CARRETERA", "A FORMENTOR", "A\u00d1O 1968"};
                                        const double lineM = box.height() * 0.88 / static_cast<double>(kLines.size());
                                        for (std::size_t line = 0; line < kLines.size(); ++line) {
                                            QFont letters = carved;
                                            letters.setPixelSize(std::max(1, static_cast<int>(lineM * 0.62)));
                                            letters.setWeight(QFont::Medium);
                                            const QString words = QString::fromUtf8(kLines.at(line));
                                            const double wide = QFontMetricsF(letters).horizontalAdvance(words);
                                            face.save();
                                            face.translate(box.center().x(), box.top() + box.height() * 0.06 + lineM * (static_cast<double>(line) + 0.72));
                                            face.scale(std::min(1.0, box.width() * 0.92 / std::max(1.0, wide)), 1.0);
                                            face.setFont(letters);
                                            face.setPen(QColor(0x5e, 0x5a, 0x52));
                                            face.drawText(QPointF(-wide / 2.0, 0.0), words);
                                            face.restore();
                                        }
                                    }, false});
                continue;
            }
            // A sign: posts and a panel facing the riders coming up the road.
            if (!sign || markIndex >= m_landmarkRoadAhead.size())
                continue;
            const QPointF ahead = m_landmarkRoadAhead.at(markIndex);
            // On the road's edge, on its side, at the road's height: where
            // it is mapped can be metres off, up a slope.
            const double roadAt = m_landmarkRoadAt.at(markIndex);
            const QPointF roadPoint = project(roadAt);
            const QPointF roadRight(ahead.y(), -ahead.x());
            const double side = landmark.kind != QLatin1String("placesign")
                && QPointF::dotProduct(landmark.position - roadPoint, roadRight) < 0.0 ? -1.0 : 1.0;
            const QPointF roadside = roadPoint + roadRight * (side * (kRoadHalfWidthM + 1.0));
            const QPointF offsetFromEye = roadside - eyeMap;
            const double roadsideRise = (course.elevationAt(roadAt) - originElevation) * kElevationScale
                - QPointF::dotProduct(offsetFromEye, offsetFromEye) / (2.0 * kEarthRadiusM);
            QVector3D foot = toWorld(roadside, roadsideRise);
            // Square to the road beside it, facing the riders coming up.
            const QPointF facing = ahead;
            const QVector3D across(static_cast<float>(facing.y()), 0.0f, static_cast<float>(facing.x()));
            const QVector3D upward(0, 1, 0);
            const bool hairpin = landmark.kind == QLatin1String("hairpin");
            double widthM = 1.7;
            double heightM = 1.25;
            double postTopM = 1.4;
            QString key;
            std::function<void(QPainter &, const QRectF &)> face;
            if (hairpin) {
                key = QStringLiteral("hairpin|%1|%2").arg(landmark.number).arg(landmark.elevationM);
                face = [number = landmark.number, elevation = landmark.elevationM, signFont = font()](QPainter &face, const QRectF &box) {
                    const QColor blue(0x1f, 0x4e, 0x9c);
                    const double border = box.height() * 0.056;
                    face.setPen(QPen(blue, border));
                    face.setBrush(Qt::white);
                    face.drawRoundedRect(box.adjusted(border / 2, border / 2, -border / 2, -border / 2), box.height() * 0.064,
                                         box.height() * 0.064);
                    const double inset = box.width() * 0.1;
                    const double width = box.width() - 2 * inset;
                    drawFittedText(face, QRectF(box.left() + inset, box.top() + box.height() * 0.08, width, box.height() * 0.13),
                                   QStringLiteral("VIRAGE"), signFont, true, blue);
                    drawFittedText(face, QRectF(box.left() + inset, box.top() + box.height() * 0.29, width, box.height() * 0.38),
                                   QString::number(number), signFont, true, blue);
                    drawFittedText(face, QRectF(box.left() + inset, box.top() + box.height() * 0.77, width, box.height() * 0.12),
                                   QStringLiteral("%1 m").arg(elevation), signFont, false, blue);
                };
            } else {
                QFont nameFont = font();
                nameFont.setBold(true);
                nameFont.setPixelSize(100);
                const QString upper = landmark.text.toUpper();
                const QRectF ink = QFontMetricsF(nameFont).tightBoundingRect(upper);
                heightM = 0.75;
                postTopM = 1.3;
                const double textM = ink.height() > 0 ? ink.width() / ink.height() * heightM * 0.45 : 0.0;
                widthM = std::max(1.6, textM + heightM * 0.8);
                key = QStringLiteral("place|") + upper;
                face = [upper, textShare = textM / widthM, signFont = font()](QPainter &face, const QRectF &box) {
                    const double border = box.height() * 0.093;
                    face.setPen(QPen(QColor(0xc8, 0x1e, 0x1e), border));
                    face.setBrush(Qt::white);
                    face.drawRoundedRect(box.adjusted(border / 2, border / 2, -border / 2, -border / 2), box.height() * 0.08,
                                         box.height() * 0.08);
                    const QSizeF words(box.width() * textShare, box.height() * 0.45);
                    drawFittedText(face, QRectF(box.center() - QPointF(words.width() / 2, words.height() / 2), words), upper,
                                   signFont, true, Qt::black);
                };
            }
            // A long name's panel stands out from the road, never over it; where
            // a house is close it moves in to the road's edge, smaller if it must.
            constexpr double kClearOfEdgeM = 0.6;
            double standOutM = std::max(0.0, widthM / 2.0 + kClearOfEdgeM - 1.0);
            if (!hairpin) {
                constexpr double kSmallestShare = 0.6;
                const double roomM = m_landmarkRoomM.at(markIndex);
                const double share = std::clamp(roomM / widthM, kSmallestShare, 1.0);
                widthM *= share;
                heightM *= share;
                standOutM = std::min(standOutM, std::max(roomM, widthM) - widthM / 2.0 - 1.0);
            }
            foot += QVector3D(static_cast<float>(roadRight.x()), 0.0f, static_cast<float>(-roadRight.y()))
                * static_cast<float>(side * standOutM);
            RiderMesh posts(m_gpuRiders, 1.0);
            const QColor steel(0x9a, 0x9a, 0x9a);
            const std::array<double, 2> postsAt = hairpin ? std::array<double, 2>{0.0, 0.0} : std::array<double, 2>{-0.35, 0.35};
            for (qsizetype postIndex = 0; postIndex < (hairpin ? 1 : 2); ++postIndex) {
                const QVector3D post = foot + across * static_cast<float>(postsAt.at(static_cast<std::size_t>(postIndex)) * widthM);
                constexpr float kInGroundM = 2.0f;   // the ground may fall away from the road
                posts.tube(post - upward * kInGroundM, post + upward * static_cast<float>(postTopM + heightM * 0.5), 0.04, 0.04, steel, 6);
            }
            const QVector3D halfAcross = across * static_cast<float>(widthM / 2.0);
            const QVector3D low = foot + upward * static_cast<float>(postTopM);
            const QVector3D high = low + upward * static_cast<float>(heightM);
            // In front of the posts, by a few centimetres.
            const QVector3D proud = QVector3D(static_cast<float>(-facing.x()), 0.0f, static_cast<float>(facing.y())) * 0.06f;
            m_gpuPanels.append({{low - halfAcross + proud, low + halfAcross + proud, high + halfAcross + proud,
                                 high - halfAcross + proud},
                                key, QSizeF(widthM, heightM), face});
        }
    }
    const double lapLength = course.lapDistanceM();
    // Banners over the road: start, laps and finish, the last kilometre, and
    // the foot and top of each climb.
    struct Banner {
        double distance;
        QString text;
        QColor colour;
    };
    QVector<Banner> banners;
    const double finishLine = course.totalDistanceM();
    const QColor kCountdown(0x2f, 0x6f, 0xd6);
    if (m_startCountdownSec.value_or(0) > 0)
        banners.append({0.0, QString::number(*m_startCountdownSec), QColor(0xe8, 0x7a, 0x1e)});
    else
        banners.append({0.0, m_startCountdownSec ? tr("GO!") : tr("START"), QColor(0x2e, 0x7d, 0x4f)});
    for (int lap = 1; course.isLoop() && lap < course.laps(); ++lap)
        banners.append({lap * lapLength,
                        // On the endless road (riding on, a workout) the number of laps means nothing.
                        m_workoutMode ? tr("LAP %1").arg(lap + 1) : tr("LAP %1/%2").arg(lap + 1).arg(course.laps()),
                        QColor(0x33, 0x36, 0x3d)});
    banners.append({finishLine, tr("FINISH"), QColor(0x22, 0x22, 0x22)});
    banners.append({finishLine - 1000.0, tr("1 KM"), kCountdown});
    banners.append({finishLine - 500.0, tr("500 M"), kCountdown});
    banners.append({finishLine - 200.0, tr("200 M"), kCountdown});
    for (const RaceCourse::NamedClimb &climb : course.climbs()) {
        const bool named = !climb.key.startsWith(QLatin1String("at-"));
        const QString what = named ? climb.name.toUpper() : tr("CLIMB");
        banners.append({climb.startM, tr("%1 %2 km · %3 %").arg(what).arg(climb.lengthM / 1000.0, 0, 'f', 1)
                                          .arg(climb.grade * 100.0, 0, 'f', 1), kSprint});
        constexpr double kSamePlaceM = 5.0;   // the finish says it already
        if (climb.endM() < finishLine - kSamePlaceM)
            banners.append({climb.endM(), tr("TOP"), kSprint});
    }
    // On water the lanes the boats race in, side by side: their outer edges.
    double lanesLeftM = 0.0;
    double lanesRightM = 0.0;
    if (course.onWater()) {
        for (int slot = 0; slot < riders.size(); ++slot) {
            lanesLeftM = std::min(lanesLeftM, RaceSimulation::laneLateralM(slot));
            lanesRightM = std::max(lanesRightM, RaceSimulation::laneLateralM(slot));
        }
        lanesLeftM -= RaceSimulation::kLaneWidthM / 2.0;
        lanesRightM += RaceSimulation::kLaneWidthM / 2.0;
    }
    for (const Banner &banner : std::as_const(banners)) {
        if (banner.distance < yourDistance - pose.seesBehindM || banner.distance > yourDistance + kViewDistanceM
            || banner.distance > finishLine)
            continue;
        if (course.onWater()) {
            // A gantry over all the lanes, on a pontoon at each end.
            constexpr double kClothLowM = 5.0;
            constexpr double kClothHighM = 7.5;
            RiderMesh posts(m_gpuRiders, 1.0);
            for (const double lateral : {lanesLeftM, lanesRightM}) {
                posts.tube(world(banner.distance, lateral, -0.2), world(banner.distance, lateral, kClothHighM + 0.1), 0.15, 0.15,
                           QColor(0xdd, 0xdd, 0xdd), 8);
                posts.tube(world(banner.distance, lateral, -0.1), world(banner.distance, lateral, 0.25), 1.2, 1.2,
                           QColor(0x8a, 0x8e, 0x94), 8);
            }
            // The words on a cloth of their own in the middle: a picture is a
            // kilopixel at most across, and over all the lanes they blurred.
            constexpr double kWordsM = 12.0;
            const double middleM = (lanesLeftM + lanesRightM) / 2.0;
            const double wordsFromM = std::max(lanesLeftM, middleM - kWordsM / 2.0);
            const double wordsToM = std::min(lanesRightM, middleM + kWordsM / 2.0);
            auto cloth = [&](double fromM, double toM, const QString &text) {
                if (toM - fromM < 0.1)
                    return;
                const QString key = QStringLiteral("gantry|%1|%2").arg(text, banner.colour.name());
                m_gpuPanels.append({{world(banner.distance, fromM, kClothLowM), world(banner.distance, toM, kClothLowM),
                                     world(banner.distance, toM, kClothHighM), world(banner.distance, fromM, kClothHighM)},
                                    key, QSizeF(text.isEmpty() ? 1.0 : toM - fromM, kClothHighM - kClothLowM),
                                    [text, colour = banner.colour, bannerFont = font()](QPainter &face, const QRectF &box) {
                                        face.fillRect(box, colour);
                                        if (text.isEmpty())
                                            return;
                                        const QSizeF words(box.width() * 0.9, box.height() * 0.62);
                                        drawFittedText(face, QRectF(box.center() - QPointF(words.width() / 2, words.height() / 2), words),
                                                       text, bannerFont, true, Qt::white);
                                    }});
            };
            cloth(lanesLeftM, wordsFromM, {});
            cloth(wordsFromM, wordsToM, banner.text);
            cloth(wordsToM, lanesRightM, {});
            continue;
        }
        const double postLateral = kRoadHalfWidthM + 0.4;
        // Posts and a cloth across the road; at the line, where there is room, an inflated arch with the course's name.
        RiderMesh posts(m_gpuRiders, 1.0);
        const bool atTheLine = banner.distance <= 0.0 || banner.distance >= finishLine || (course.isLoop() && std::fmod(banner.distance, lapLength) < 0.01);
        constexpr double kLegM = 0.42;
        const double legLateral = postLateral + kLegM + 0.1;
        const bool arch = atTheLine && !(land && (land->nearBuilding(mapPoint(banner.distance, legLateral), kLegM) || land->nearBuilding(mapPoint(banner.distance, -legLateral), kLegM)));
        if (arch) {
            const QColor air(0xe8, 0x7a, 0x1e);
            constexpr double kShoulderHighM = 5.0;
            constexpr double kBeamHighM = 5.85;
            const double beamLateral = legLateral - 0.85;
            for (const double side : {-1.0, 1.0}) {
                posts.tube(world(banner.distance, side * legLateral, -0.4), world(banner.distance, side * legLateral, kShoulderHighM), kLegM + 0.06, kLegM, air, 12);
                posts.tube(world(banner.distance, side * legLateral, kShoulderHighM), world(banner.distance, side * beamLateral, kBeamHighM), kLegM, kLegM, air, 12);
            }
            posts.tube(world(banner.distance, -beamLateral, kBeamHighM), world(banner.distance, beamLateral, kBeamHighM), kLegM, kLegM, air, 12);
            // On the beam's own near face: in a bend the road runs another way just before the line.
            const QVector3D beam = world(banner.distance, beamLateral, 0.0) - world(banner.distance, -beamLateral, 0.0);
            const QVector3D towardsYou = QVector3D::crossProduct(QVector3D(0, 1, 0), beam).normalized() * -static_cast<float>(kLegM + 0.02);
            auto onBeam = [&](double lateral, double upM) { return world(banner.distance, lateral, upM) + towardsYou; };
            const double halfNameM = beamLateral - 0.1;
            m_gpuPanels.append({{onBeam(-halfNameM, kBeamHighM - 0.34), onBeam(halfNameM, kBeamHighM - 0.34),
                                 onBeam(halfNameM, kBeamHighM + 0.34), onBeam(-halfNameM, kBeamHighM + 0.34)},
                                QStringLiteral("arch|%1").arg(course.name()), QSizeF(2.0 * halfNameM, 0.68),
                                [name = course.name().toUpper(), air, archFont = font()](QPainter &face, const QRectF &box) {
                                    face.fillRect(box, air);
                                    const QSizeF words(box.width() * 0.94, box.height() * 0.72);
                                    drawFittedText(face, QRectF(box.center() - QPointF(words.width() / 2, words.height() / 2), words), name, archFont, true, Qt::white);
                                }});
        }
        if (!arch)
            for (const double side : {-1.0, 1.0})
                posts.tube(world(banner.distance, side * postLateral), world(banner.distance, side * postLateral, 5.3), 0.09,
                           0.09, QColor(0xdd, 0xdd, 0xdd), 8);
        const QString key = QStringLiteral("banner|%1|%2").arg(banner.text, banner.colour.name());
        m_gpuPanels.append({{world(banner.distance, -postLateral, 4.0), world(banner.distance, postLateral, 4.0),
                             world(banner.distance, postLateral, 5.2), world(banner.distance, -postLateral, 5.2)},
                            key, QSizeF(2.0 * postLateral, 1.2),
                            [banner, bannerFont = font()](QPainter &face, const QRectF &box) {
                                face.fillRect(box, banner.colour);
                                const QSizeF words(box.width() * 0.92, box.height() * 0.62);
                                drawFittedText(face, QRectF(box.center() - QPointF(words.width() / 2, words.height() / 2), words),
                                               banner.text, bannerFont, true, Qt::white);
                            }});
    }

    // Buoys between the lanes every 12.5 m, white, and red over the last 250 m.
    if (course.onWater()) {
        constexpr double kBuoySpacingM = 12.5;
        constexpr double kBuoysAheadM = 320.0;
        constexpr double kFinalStretchM = 250.0;
        RiderMesh buoys(m_gpuRiders, 1.0);
        const double from = std::max(0.0, yourDistance - pose.seesBehindM - 10.0);
        const double to = std::min(finishLine, yourDistance + kBuoysAheadM);
        for (auto slot = static_cast<qint64>(std::ceil(from / kBuoySpacingM)); static_cast<double>(slot) * kBuoySpacingM <= to; ++slot) {
            const double distance = static_cast<double>(slot) * kBuoySpacingM;
            const QColor colour = distance > finishLine - kFinalStretchM ? QColor(0xe0, 0x3a, 0x2c) : QColor(0xf4, 0xf2, 0xea);
            const int lines = static_cast<int>(std::lround((lanesRightM - lanesLeftM) / RaceSimulation::kLaneWidthM));
            for (int line = 0; line <= lines; ++line) {
                const double lateral = lanesLeftM + line * RaceSimulation::kLaneWidthM;
                const QVector3D buoy = world(distance, lateral, 0.04);
                const float fromEyeM = (buoy - eye).length();
                if (fromEyeM < 70.0f)
                    buoys.ball(buoy, 0.14, colour, QVector3D(0, 1, 0), 0.8, fromEyeM < 25.0f);
                else
                    buoys.tube(buoy - QVector3D(0, 0.06f, 0), buoy + QVector3D(0, 0.12f, 0), 0.16, 0.05, colour, 3, false);
            }
        }
    }

    // A tunnel hewn through the rock, its walls left rough: a line of small lamps
    // along the roof and loose stones at the foot of the walls (the Fumat tunnel, Mallorca).
    if (const RaceScenery::Surroundings *land = course.surroundings()) {
        using Land = RaceScenery::Surroundings;
        constexpr double kSeenM = 500.0;
        constexpr int kArchSteps = 10;
        constexpr qsizetype kRingSamples = 1;   // 2 m
        constexpr double kLineStepM = 2.0;      // Tunnel::line's
        constexpr qsizetype kLampEvery = 4;     // rings
        constexpr int kPoints = kArchSteps + 3;
        constexpr double kRoughM = 0.55;        // the rock stands back from the clear arch by up to this
        RiderMesh lining(m_gpuRiders, 1.0);
        for (const Land::Tunnel &tunnel : land->tunnels()) {
            if (std::hypot(tunnel.line.constFirst().x() - origin.x(), tunnel.line.constFirst().y() - origin.y()) > kSeenM
                && std::hypot(tunnel.line.constLast().x() - origin.x(), tunnel.line.constLast().y() - origin.y()) > kSeenM)
                continue;
            using Ring = std::array<QVector3D, kPoints>;
            const qsizetype last = tunnel.line.size() - 1;
            // Beside the road as it is drawn, its bends rounded: by the tunnel's own line,
            // up to 0.7 m off it at a mouth on a bend, stones lay over the road's edge.
            auto spot = [&](qsizetype index, double aheadM, double outM, double upM) {
                const double distance = tunnel.fromM + static_cast<double>(index) * kLineStepM;
                const QPointF ahead = heading(distance);
                return toWorld(project(distance) + ahead * aheadM + QPointF(ahead.y(), -ahead.x()) * outM,
                               (tunnel.levelM.at(index) - originElevation) * kElevationScale + upM);
            };
            // A point of the arch, pushed out from its clear line.
            auto archAt = [&](qsizetype index, double aheadM, int step, double pushM) {
                const double angle = M_PI * std::clamp(step - 1, 0, kArchSteps) / kArchSteps;
                const bool foot = step == 0 || step == kPoints - 1;
                return spot(index, aheadM, -(Land::kTunnelHalfWidthM + pushM) * std::cos(angle),
                            foot ? -0.4 : Land::kTunnelWallM + (Land::kTunnelHalfWidthM + pushM) * std::sin(angle));
            };
            auto ringAt = [&](qsizetype index) {
                Ring ring;
                for (int step = 0; step < kPoints; ++step)
                    ring.at(static_cast<std::size_t>(step)) = archAt(index, 0.0, step, 0.05 + kRoughM * scatter(index * kPoints + step, 181));
                return ring;
            };
            auto rock = [](double light, double cool, qint64 seed) {
                const double tone = light * (0.86 + 0.28 * scatter(seed, 182));
                // Ochre stains here and there in the grey.
                const double stain = scatter(seed / 3, 183) < 0.25 ? 0.05 : 0.0;
                auto part = [](double value) { return static_cast<float>(std::clamp(value, 0.0, 1.0)); };
                return QColor::fromRgbF(part(0.84 * tone + stain * light), part(0.77 * tone + 0.02 * cool), part(0.65 * tone - stain * light + 0.1 * cool));
            };
            const double lengthM = static_cast<double>(last) * 2.0;
            Ring before = ringAt(0);
            for (qsizetype index = 0; index < last; index += kRingSamples) {
                const qsizetype next = std::min(index + kRingSamples, last);
                const Ring after = ringAt(next);
                // Daylight reaches a little way in from each mouth; past it the lamps' pools.
                const double inM = std::min(static_cast<double>(index) * 2.0, lengthM - static_cast<double>(next) * 2.0);
                const double day = std::exp(-inM / 12.0);
                const auto fromLamp = static_cast<double>(std::abs(index % kLampEvery - kLampEvery / 2));
                const double lamp = 1.0 - 0.32 * fromLamp;
                for (std::size_t step = 0; step + 1 < before.size(); ++step) {
                    const double high = std::sin(M_PI * (static_cast<double>(step) + 0.5) / static_cast<double>(kPoints - 1));
                    const double lit = 0.3 + 0.5 * lamp * (0.35 + 0.65 * high) + 0.28 * day;
                    const qint64 seed = (index * kPoints + static_cast<qint64>(step)) * 2;
                    lining.flat(before.at(step), before.at(step + 1), after.at(step + 1), rock(lit, day, seed));
                    lining.flat(before.at(step), after.at(step + 1), after.at(step), rock(lit * 0.93, day, seed + 1));
                }
                // Loose stones and dust between the road and the wall.
                const double groundLit = 0.34 + 0.24 * lamp + 0.28 * day;
                for (const double side : {-1.0, 1.0}) {
                    auto heapM = [&](qsizetype at) { return 0.1 + 0.3 * scatter(at * 2 + (side > 0.0 ? 1 : 0), 184); };
                    const QVector3D a = spot(index, 0.0, side * (kRoadHalfWidthM - 0.04), 0.012), b = spot(index, 0.0, side * (Land::kTunnelHalfWidthM + kRoughM), heapM(index));
                    const QVector3D c = spot(next, 0.0, side * (Land::kTunnelHalfWidthM + kRoughM), heapM(next)), d = spot(next, 0.0, side * (kRoadHalfWidthM - 0.04), 0.012);
                    lining.flat(a, b, c, rock(groundLit, day, index * 4 + (side > 0.0 ? 1 : 0)));
                    lining.flat(a, c, d, rock(groundLit * 0.96, day, index * 4 + (side > 0.0 ? 3 : 2)));
                }
                if (index % kLampEvery == kLampEvery / 2) {
                    const double upM = Land::kTunnelWallM + Land::kTunnelHalfWidthM - 0.16;
                    lining.flat(spot(index, -0.45, -0.09, upM), spot(index, -0.45, 0.09, upM), spot(index, 0.45, 0.09, upM), QColor(0xff, 0xf6, 0xdc));
                    lining.flat(spot(index, -0.45, -0.09, upM), spot(index, 0.45, 0.09, upM), spot(index, 0.45, -0.09, upM), QColor(0xff, 0xf6, 0xdc));
                }
                before = after;
            }
            // Round each mouth the broken edge of the mountain, no two stones alike.
            for (const bool start : {true, false}) {
                const qsizetype index = start ? 0 : last;
                const double out = start ? -1.0 : 1.0;
                std::array<Ring, 4> edge;   // in the arch, proud of the face, across it and back into the rock
                for (int step = 0; step < kPoints; ++step) {
                    const auto at = static_cast<std::size_t>(step);
                    const qint64 seed = step + (start ? 500 : 900);
                    edge.at(0).at(at) = archAt(index, 0.0, step, 0.05 + kRoughM * scatter(index * kPoints + step, 181));
                    edge.at(1).at(at) = archAt(index, out * (0.4 + 0.4 * scatter(seed, 185)), step, 0.2 + 0.7 * scatter(seed, 186));
                    const double wideM = 2.0 + 1.6 * scatter(seed, 187);
                    edge.at(2).at(at) = archAt(index, out * (0.1 + 0.5 * scatter(seed, 188)), step, wideM);
                    edge.at(3).at(at) = archAt(index, -out * 2.5, step, wideM + 0.8);
                }
                for (std::size_t band = 0; band + 1 < edge.size(); ++band)
                    for (std::size_t step = 0; step + 1 < edge.at(band).size(); ++step) {
                        const Ring &inner = edge.at(band), &outer = edge.at(band + 1);
                        const qint64 seed = static_cast<qint64>(band * 40 + step) + (start ? 7000 : 8000);
                        lining.flat(inner.at(step), outer.at(step), outer.at(step + 1), rock(band == 0 ? 0.7 : 0.84, 0.5, seed * 2));
                        lining.flat(inner.at(step), outer.at(step + 1), inner.at(step + 1), rock(band == 0 ? 0.66 : 0.8, 0.5, seed * 2 + 1));
                    }
            }
        }
    }

    // Fans at the roadside, as many as RaceCourse::crowdAt() says.
    // Each spot along the road always has the same fan (or none).
    {
        auto ramp = [](double value, double from, double to) { return std::clamp((value - from) / (to - from), 0.0, 1.0); };
        const bool winter = land && land->underSnow();
        constexpr double kFanSpacingM = 1.1;
        constexpr double kCrowdAheadM = 220.0;   // far enough that the haze, not the eye, sees them arrive
        constexpr double kCheerRangeM = 30.0;
        // Just behind the camera: it follows you round every bend.
        const double crowdBehindM = std::max(10.0, pose.seesBehindM);
        const QVector3D looking = (pose.target - eye).normalized();
        const QVector3D lookingRight = QVector3D::crossProduct(looking, QVector3D(0.0f, 1.0f, 0.0f)).normalized();
        const auto halfWideTan = static_cast<float>(std::tan(qDegreesToRadians(pose.fovDeg) / 2.0) * areaPx.width()
                                                    / std::max(1.0, areaPx.height()));
        const double from = std::max(firstDistance, yourDistance - crowdBehindM);
        const double to = std::min({finishLine + 30.0, yourDistance + kCrowdAheadM, lastDistance});
        // Where the world's origin (you) lies from a fixed spot on the map.
        const QVector3D fixedSpot(static_cast<float>(origin.x()), static_cast<float>(originElevation * kElevationScale),
                                  static_cast<float>(-origin.y()));
        RiderMesh fans(m_gpuRiders, 1.0);
        const double fanSec = sceneSec();
        auto partyHere = [&](double along) {
            const QVector<RaceCourse::ClimbParty> &parties = course.climbParties();
            return std::any_of(parties.cbegin(), parties.cend(), [along](const RaceCourse::ClimbParty &party) { return along > party.fromM - 3.0 && along < party.toM + 3.0; });
        };
        // \a moved: how far a fan on the road has come from where their body was built.
        auto drawFan = [&](qint64 seed, const FanSpot &spot, const QVector3D &moved, FanDoes does) {
            const double along = spot.along;
            const QVector3D restFeet = spot.feet - fixedSpot;
            const QVector3D feet = restFeet + moved;
            const QVector3D facing = spot.facing;
            // Kept until wholly out of the side of the view: dropped while still
            // in the frame, a fan vanished beside the camera.
            constexpr float kNearestFanAheadM = 0.3f;
            constexpr float kFanHalfWidthM = 0.7f;
            const QVector3D toFan = feet + QVector3D(0.0f, 0.9f, 0.0f) - eye;
            const float fanAheadM = QVector3D::dotProduct(toFan, looking);
            if (fanAheadM < kNearestFanAheadM
                || std::abs(QVector3D::dotProduct(toFan, lookingRight)) - kFanHalfWidthM > fanAheadM * halfWideTan)
                return;
            if ((feet - eye).length() < 60.0f) {   // the shade where a fan stands; too small to see further off
                RiderMesh shade(m_gpuShadows, 1.0);
                const QVector3D facingFlat = QVector3D(facing.x(), 0.0f, facing.z()).normalized();
                contactShade(shade, QVector3D(feet.x(), (does.yells || does.runs > 0.0 ? feet.y() : restFeet.y()) + 0.03f, feet.z()), facingFlat,
                             QVector3D::crossProduct(facingFlat, QVector3D(0, 1, 0)), 0.3, 0.36, qRound(105.0 - 50.0 * sunShare));
            }
            const double fromYouM = along - yourDistance;
            const double cheer = 1.0 - ramp(std::abs(fromYouM), kCheerRangeM * 0.5, kCheerRangeM);
            const float fromEyeM = (feet - eye).length();
            const float middleToM = partyHere(along) ? 36.0f : 55.0f;   // packed in a party, they hide each other
            const FanDetail detail = fromEyeM < 12.0f ? FanDetail::Near : fromEyeM < middleToM ? FanDetail::Middle : FanDetail::Far;
            // Not cheering, clapping or waving a flag (or far off, where nobody claps
            // and a flag's flutter is too small to see), a fan stands still: built once, arms and all.
            const bool armsMove = detail != FanDetail::Far && !(partyHere(along) && fromEyeM > 24.0f) && (scatter(seed, 9) < 0.4 || scatter(seed, 10) < 0.18);
            does.smallArms = fromEyeM > (partyHere(along) ? 16.0f : 28.0f);
            FanDoes looks;   // what of it the kept body shows
            looks.dots = does.dots;
            const bool still = cheer <= 0.0 && !armsMove && !does.bigFlag && !does.sign;
            does.lean *= cheer;
            // Each notices you at their own distance, and follows you past and up the road.
            // Your head: the world is laid out from your map point and your height.
            const double noticeM = 22.0 + 18.0 * scatter(seed, 43);
            const QVector3D fromFeet = -feet;
            const double toYouM = std::hypot(static_cast<double>(fromFeet.x()), static_cast<double>(fromFeet.z()));
            const FanTurn turn(seed, restFeet, facing, fromFeet, world(along - 25.0, 0.0, 0.0) - feet,
                               1.0 - ramp(toYouM, noticeM, noticeM + 8.0));
            const QVector3D armsFacing = detail == FanDetail::Far ? facing : turn.shoulders(facing);
            // Leaning in from the feet up.
            auto leant = [&](const QVector3D &point) {
                return point + armsFacing * (static_cast<float>(does.lean) * std::max(0.0f, point.y() - restFeet.y())) + moved;
            };
            // Each cached body is kept in metres from the fixed spot, moved to here and turned as it is copied.
            auto copyMoved = [&](const QVector<GpuVertex> &built) {
                const qsizetype first = m_gpuRiders.size();
                m_gpuRiders.resize(first + built.size());
                GpuVertex *to = m_gpuRiders.data() + first;
                const bool faceShown = detail != FanDetail::Far;
                for (const GpuVertex &vertex : built) {
                    QVector3D point = QVector3D(vertex.x, vertex.y, vertex.z) - fixedSpot;
                    if (faceShown)
                        point = turn.at(point);
                    point = leant(point);
                    *to++ = {point.x(), point.y(), point.z(), vertex.rgba};
                }
            };
            auto movedToFixedSpot = [&](QVector<GpuVertex> &built) {
                for (GpuVertex &vertex : built) {
                    vertex.x += fixedSpot.x();
                    vertex.y += fixedSpot.y();
                    vertex.z += fixedSpot.z();
                }
            };
            if (does.runs > 0.0 || does.yells) {   // the whole body moves
                fans.ink(eye, detail == FanDetail::Near ? 0.018f * std::clamp((12.0f - fromEyeM) / 6.0f, 0.0f, 1.0f) : 0.0f);
                buildSpectator(fans, feet, facing, seed, cheer, fanSec, detail, FanPart::All, winter, does);
                return;
            }
            if (detail == FanDetail::Near) {
                // Near ones are inked round as seen from here: the body is
                // kept with the faces that may take ink, and only the ink is
                // redone. It grows in as they come closer rather than switching on.
                const qint64 key = seed * 4 + (cheer > 0.0 ? 1 : 0) + (still ? 2 : 0);
                auto cached = m_fanNearBodies.constFind(key);
                if (cached == m_fanNearBodies.constEnd()) {
                    if (m_fanNearBodies.size() > 2000)
                        m_fanNearBodies.clear();
                    NearFan built;
                    RiderMesh bodyMesh(built.vertices, 1.0);
                    bodyMesh.keepInkFaces(&built.ink);
                    // The smile is all of the body that cheering changes.
                    buildSpectator(bodyMesh, restFeet, facing, seed, cheer > 0.0 ? 1.0 : 0.0, 0.0, detail,
                                   still ? FanPart::All : FanPart::Body, winter, looks);
                    movedToFixedSpot(built.vertices);
                    for (FanInkFace &face : built.ink) {
                        for (QVector3D *corner : {&face.a, &face.b, &face.c, &face.inside})
                            *corner += fixedSpot;
                    }
                    cached = m_fanNearBodies.insert(key, built);
                }
                copyMoved(cached->vertices);
                fans.ink(eye, 0.018f * std::clamp((12.0f - fromEyeM) / 6.0f, 0.0f, 1.0f));
                QVector<FanInkFace> inked = cached->ink;
                for (FanInkFace &face : inked) {
                    for (QVector3D *corner : {&face.a, &face.b, &face.c, &face.inside})
                        *corner -= fixedSpot;
                    face = turn.at(face);
                    for (QVector3D *corner : {&face.a, &face.b, &face.c, &face.inside})
                        *corner = leant(*corner);
                }
                fans.inkFaces(inked);
                if (!still)
                    buildSpectator(fans, feet, armsFacing, seed, cheer, fanSec, detail, FanPart::Arms, winter, does);
            } else {
                fans.ink(eye, 0.0f);
                const qint64 key = seed * 4 + (detail == FanDetail::Far ? 1 : 0) + (still ? 2 : 0);
                auto cached = m_fanBodies.constFind(key);
                if (cached == m_fanBodies.constEnd()) {
                    if (m_fanBodies.size() > 20000)
                        m_fanBodies.clear();
                    QVector<GpuVertex> built;
                    RiderMesh bodyMesh(built, 1.0);
                    buildSpectator(bodyMesh, restFeet, facing, seed, 0.0, 0.0, detail, still ? FanPart::All : FanPart::Body, winter, looks);
                    movedToFixedSpot(built);
                    cached = m_fanBodies.insert(key, built);
                }
                copyMoved(*cached);
                if (!still)
                    buildSpectator(fans, feet, armsFacing, seed, cheer, fanSec, detail, FanPart::Arms, winter, does);
            }
        };
        for (auto slot = static_cast<qint64>(std::ceil(from / kFanSpacingM)); slot * kFanSpacingM <= to; ++slot) {
            const double distance = static_cast<double>(slot) * kFanSpacingM;
            // A workout is nobody's race: a few at the roadside, and no one on the road.
            constexpr double kWorkoutCrowdShare = 0.35;
            const double density = course.crowdAt(distance) * (m_workoutMode && !m_openRide ? kWorkoutCrowdShare : 1.0);
            if (density <= 0.0)
                continue;
            // Nobody in the arch's legs.
            constexpr double kArchLegsM = 1.0;
            const double fromLineM = course.isLoop() ? std::remainder(distance, lapLength) : std::min(std::abs(distance), std::abs(distance - finishLine));
            if (std::abs(fromLineM) < kArchLegsM && !course.onWater())
                continue;
            for (const int side : {-1, 1}) {
                for (int row = 0; row < 2; ++row) {
                    const qint64 seed = slot * 4 + (side > 0 ? 1 : 0) + static_cast<qint64>(row) * 2;
                    if (scatter(seed, 20) >= (row == 0 ? density : density - 0.55))
                        continue;
                    auto spotAt = m_fanSpots.constFind(seed);
                    if (spotAt == m_fanSpots.constEnd()) {
                        if (m_fanSpots.size() > 20000)
                            m_fanSpots.clear();
                        FanSpot spot;
                        // Behind the ploughed bank where there is one.
                        const double outM = kRoadHalfWidthM + (winter ? 2.4 : 0.7) + row * 0.9 + 0.3 * scatter(seed, 21);
                        spot.along = distance + (scatter(seed, 22) - 0.5) * 0.6;
                        const QPointF onMap = mapPoint(spot.along, side * outM);
                        // Not inside a guard rail or wall, nor on the drop behind it.
                        const double lapAlong = course.isLoop() ? std::fmod(std::max(0.0, spot.along), course.lapDistanceM())
                                                                : std::max(0.0, spot.along);
                        spot.there = outM <= vergeRoomM(distance, side) - 0.3
                            && !(land && (land->coverAt(onMap) == Cover::Water || land->nearBuilding(onMap, 0.8)
                                          || land->barrierAt(lapAlong, side > 0) != RaceScenery::Surroundings::Barrier::None));
                        if (spot.there) {
                            const bool onPavement = outM <= kRoadHalfWidthM + pavementWidthBeside(spot.along, side);
                            // On the verge's bank, which falls (or rises) to the ground beside the road.
                            // The verge is drawn straight between its 2 m slices: stood on
                            // as drawn, between the heights at the slices either side.
                            auto standAt = [&](double along, double outM) {
                                const double sliceRoadM = course.elevationAt(std::clamp(along, firstDistance, lastDistance));
                                auto groundBeside = [&](double beyondM) {
                                    return land->heightAt(mapPoint(along, side * (kRoadHalfWidthM + beyondM)));
                                };
                                return (outM > drawnVergeReachM(along, side)
                                            ? groundBeside(outM - kRoadHalfWidthM)
                                            : standOnVerge(sliceRoadM, outM - kRoadHalfWidthM, groundBeside,
                                                           land->benched(mapPoint(along, side * (kRoadHalfWidthM + kOntoBenchM)))))
                                    - sliceRoadM;
                            };
                            constexpr double kSliceM = 2.0;
                            auto drawnStand = [&](double along, double outM) {
                                const double sliceBefore = std::floor(along / kSliceM) * kSliceM;
                                const double share = (along - sliceBefore) / kSliceM;
                                return (1.0 - share) * standAt(sliceBefore, outM) + share * standAt(sliceBefore + kSliceM, outM);
                            };
                            // On the lowest of what is under the feet, not over a fold.
                            constexpr double kFootM = 0.15;
                            double standM = 0.0;
                            if (land && !onPavement) {
                                standM = drawnStand(spot.along, outM);
                                for (const double alongStep : {-kFootM, kFootM})
                                    standM = std::min(standM, drawnStand(spot.along + alongStep, outM));
                                for (const double outStep : {-kFootM, kFootM})
                                    standM = std::min(standM, drawnStand(spot.along, outM + outStep));
                            }
                            // Nobody stands up a steep bank, nor past the road's end.
                            constexpr double kSteepestStandM = 0.5;
                            spot.there = std::abs(standM) <= kSteepestStandM && spot.along + kSliceM <= lastDistance;
                            const QVector3D feet = world(spot.along, side * outM,
                                                         onPavement ? kKerbM : 0.02 + standM * kElevationScale);
                            // Facing the road, turned a little towards riders coming up.
                            const QVector3D toRoad = (world(spot.along, 0.0, 0.02) - feet).normalized();
                            const QVector3D towardsRiders = (world(spot.along - 15.0, 0.0, 0.02) - world(spot.along, 0.0, 0.02)).normalized();
                            spot.facing = (toRoad * 2.0f + towardsRiders).normalized();
                            spot.feet = feet + fixedSpot;
                        }
                        spotAt = m_fanSpots.insert(seed, spot);
                    }
                    if (!spotAt->there)
                        continue;
                    drawFan(seed, *spotAt, QVector3D(), {});
                }
            }
        }

        // Up a climb, with no barrier to hold them, the keenest stand on the road itself. They make way as
        // riders come and close in behind them, and one with a flag runs beside you for a while.
        constexpr double kFarthestInM = 1.9;
        constexpr double kFarthestOutM = 3.5;
        constexpr double kRiderRoomM = 1.35;
        auto smooth = [&](double value, double start, double end) {
            const double share = ramp(value, start, end);
            return share * share * (3.0 - 2.0 * share);
        };
        auto outAt = [&](double along, int side, double inM, double roomM) {
            double outM = inM;
            for (const RaceSimulation::Rider &rider : m_race->riders()) {
                if (rider.away)
                    continue;
                const double aheadM = along - rider.distanceM;
                const double near = aheadM >= 0.0 ? 1.0 - smooth(aheadM, 9.0, 26.0) : 1.0 - smooth(-aheadM, 3.0, 10.0);
                outM = std::max(outM, inM + (side * rider.lateralM + roomM - inM) * near);
            }
            return std::min(outM, kFarthestOutM);
        };
        // Setting off as you come up and stopping again after \a forM: how far they got, and how fast against you, 0 to 1.
        auto besideYou = [&](double youCameM, double forM, double easeM) {
            const double lastM = std::clamp(youCameM - forM, 0.0, easeM);
            const double wentM = youCameM < easeM ? youCameM * youCameM / (2.0 * easeM)
                                                  : std::min(youCameM, forM) - easeM / 2.0 + lastM - lastM * lastM / (2.0 * easeM);
            return std::pair{wentM, youCameM < forM ? smooth(youCameM, 0.0, easeM) : 1.0 - smooth(lastM, 0.0, easeM)};
        };
        // Who runs, walks along or carries a big flag: young, but for one in twenty-five.
        auto youngSeed = [&](qint64 seed) {
            const bool anyAge = scatter(seed, 74) < 0.04;
            auto older = [](qint64 fan) {   // grey, bald or in a long dress, as buildSpectator() picks them
                return scatter(fan, 16) >= 0.8 || scatter(fan, 15) > 0.88 || scatter(fan, 18) < 0.3;
            };
            while (fanShape(seed).build == FanBuild::Child || (!anyAge && (older(seed) || fanShape(seed).build == FanBuild::Stout)))
                seed += 1000003;
            return seed;
        };
        auto uphillAt = [&](double along) {
            const QVector3D onward = world(along + 1.0, 0.0) - world(along - 1.0, 0.0);
            const QVector3D level(onward.x(), 0.0f, onward.z());
            return level.normalized() * (onward.y() / std::max(0.1f, level.length()));
        };
        auto spotOnRoad = [&](double along, int side) {
            FanSpot spot;
            spot.there = true;
            spot.along = along;
            const QVector3D feet = world(along, side * kFarthestOutM, 0.02);
            const QVector3D toRoad = (world(along, 0.0, 0.02) - feet).normalized();
            const QVector3D towardsRiders = (world(along - 15.0, 0.0, 0.02) - world(along, 0.0, 0.02)).normalized();
            spot.facing = (toRoad + towardsRiders).normalized();
            spot.feet = feet + fixedSpot;
            return spot;
        };
        const HouseStyle country = houseStyleNamed(land ? land->houseStyle() : QString());
        auto homeMadeSign = [&](qint64 seed, int number) {
            static const std::array<const char *, 6> kFrench{"ALLEZ !", "PLUS VITE !", "COURAGE !", "ALLEZ ALLEZ", "HOP HOP HOP", "GO GO GO"};
            static const std::array<const char *, 6> kItalian{"FORZA !", "DAI DAI DAI", "VAI VAI !", "GRANDE !", "SU SU SU", "GO GO GO"};
            static const std::array<std::pair<QColor, QColor>, 4> kSheets{{{QColor(0xc9, 0x9f, 0x6c), QColor(0x2a, 0x24, 0x22)},
                                                                           {QColor(0xf4, 0xf0, 0xe4), QColor(0xd4, 0x38, 0x30)},
                                                                           {QColor(0xf6, 0xd6, 0x4a), QColor(0x2a, 0x28, 0x2a)},
                                                                           {QColor(0xf4, 0xf0, 0xe4), QColor(0x2c, 0x52, 0xa6)}}};
            static const std::array<const char *, 6> kSpanish{"\u00a1VAMOS!", "\u00a1VENGA!", "\u00a1\u00c1NIMO!", "\u00a1A TOPE!", "VAMOS VAMOS", "GO GO GO"};
            const bool italian = country == HouseStyle::Riviera;
            const bool spanish = country == HouseStyle::Mallorca;
            const auto &words = italian ? kItalian : spanish ? kSpanish : kFrench;
            const auto &[sheet, paint] = kSheets.at(static_cast<std::size_t>(scatter(seed, 91) * 4.0) % kSheets.size());
            // One of them is for you.
            const QString text = number == 1 && !m_riderName.isEmpty()
                ? spanish ? QStringLiteral("\u00a1VAMOS %1!").arg(m_riderName)
                          : QStringLiteral("%1 %2 !").arg(italian ? QStringLiteral("FORZA") : QStringLiteral("ALLEZ"), m_riderName)
                : QString::fromUtf8(words.at(static_cast<std::size_t>(scatter(seed, 92) * 6.0) % words.size()));
            return HomeMadeSign{text, sheet, paint};
        };
        auto holdUpSign = [&](qint64 seed, const FanSpot &spot, const QVector3D &moved, const HomeMadeSign &sign) {
            const FanShape shape = fanShape(seed);
            const QVector3D feet = spot.feet - fixedSpot + moved;
            const QVector3D up(0.0f, 1.0f, 0.0f);
            // Turned to you as you come, as the arms that hold it.
            const FanTurn turn(seed, feet, spot.facing, -feet, -feet, 1.0 - ramp(std::hypot(static_cast<double>(feet.x()), static_cast<double>(feet.z())), 22.0 + 18.0 * scatter(seed, 43), 30.0 + 18.0 * scatter(seed, 43)));
            const QVector3D front = turn.shoulders(spot.facing);
            const QVector3D left = QVector3D::crossProduct(up, front).normalized();   // as the reader sees it
            const double wave = std::sin(fanSec * (5.0 + 2.0 * scatter(seed, 7)) + 6.0 * scatter(seed, 8));
            const double lowM = shape.tall * (shape.shoulderUp + shape.headR * 1.95 + 0.06 + 0.03 * wave);
            const double wideM = std::clamp(0.1 * static_cast<double>(sign.text.size()), 0.8, 1.35);
            constexpr float kHighM = 0.5f;
            const QVector3D low = feet + front * 0.13f + up * static_cast<float>(lowM);
            const QVector3D half = left * static_cast<float>(wideM / 2.0);
            const std::array<QVector3D, 4> corners{low - half, low + half, low + half + up * kHighM, low - half + up * kHighM};
            const QVector3D behind = front * -0.012f;
            fans.flat(corners[0] + behind, corners[2] + behind, corners[1] + behind, sign.sheet.darker(125));
            fans.flat(corners[0] + behind, corners[3] + behind, corners[2] + behind, sign.sheet.darker(125));
            m_gpuPanels.append({corners, QStringLiteral("fansign|%1|%2").arg(sign.text, sign.sheet.name() + sign.paint.name()), QSizeF(wideM, static_cast<double>(kHighM)),
                                [sign, letters = font()](QPainter &face, const QRectF &box) {
                                    face.setRenderHint(QPainter::Antialiasing);
                                    face.fillRect(box, sign.sheet);
                                    QFont bold = letters;
                                    bold.setBold(true);
                                    bold.setPixelSize(100);
                                    // By hand: every letter a little its own way.
                                    QPainterPath path;
                                    double x = 0.0;
                                    for (qsizetype index = 0; index < sign.text.size(); ++index) {
                                        QPainterPath letter;
                                        letter.addText(0.0, 0.0, bold, sign.text.mid(index, 1));
                                        QTransform tilt;
                                        tilt.translate(x, 9.0 * (scatter(index, 93) - 0.5));
                                        tilt.rotate(9.0 * (scatter(index, 94) - 0.5));
                                        path.addPath(tilt.map(letter));
                                        x += QFontMetricsF(bold).horizontalAdvance(sign.text.at(index));
                                    }
                                    const QRectF ink = path.boundingRect();
                                    if (ink.isEmpty())
                                        return;
                                    const double scale = std::min(box.width() * 0.88 / ink.width(), box.height() * 0.7 / ink.height());
                                    QTransform fit;
                                    fit.translate(box.center().x(), box.center().y());
                                    fit.scale(scale, scale);
                                    fit.translate(-ink.center().x(), -ink.center().y());
                                    face.fillPath(fit.map(path), sign.paint);
                                }, false});
        };
        constexpr double kRoadFanSpacingM = 2.4;
        constexpr double kRunM = 28.0;
        constexpr double kRunFromM = 30.0;   // into the party
        if (!winter && !m_workoutMode && !m_groupCard.shown) {   // riding solo only
            for (const RaceCourse::ClimbParty &party : course.climbParties()) {
                if (party.toM < from || party.fromM > to)
                    continue;
                const auto partySeed = static_cast<qint64>(party.fromM) * 64 + 4000000;
                const int runnerSide = scatter(partySeed, 60) < 0.5 ? -1 : 1;
                const double runnerFromM = party.fromM + kRunFromM;
                int signs = 0;
                // Two of them yell right at you: one on either side, clear of the runner.
                const int firstYeller = 7 + static_cast<int>(scatter(partySeed, 75) * 6.0);
                const int lastYeller = 29 + static_cast<int>(scatter(partySeed, 76) * 7.0);
                for (int slot = 0; party.fromM + slot * kRoadFanSpacingM < party.toM; ++slot) {
                    for (const int side : {-1, 1}) {
                        qint64 seed = partySeed + static_cast<qint64>(slot) * 2 + (side > 0 ? 1 : 0);
                        const double along = party.fromM + (slot + 0.7 * scatter(seed, 61)) * kRoadFanSpacingM;
                        const int yellerSlot = side == runnerSide ? lastYeller : firstYeller;
                        // Nobody stands in front of them.
                        if ((scatter(seed, 62) > 0.85 && slot != yellerSlot) || slot == yellerSlot - 1 || slot == yellerSlot - 2)
                            continue;
                        const double part = scatter(seed, 63);
                        const bool yeller = slot == yellerSlot;
                        if (part < 0.13 || yeller)
                            seed = youngSeed(seed);
                        while (fanShape(seed).build == FanBuild::Child || (yeller && scatter(seed, 18) < 0.3))   // nobody crouches in a long dress; children watch from the roadside
                            seed += 1000003;
                        FanDoes does;
                        does.bigFlag = part < 0.13 && !yeller;
                        does.sign = !does.bigFlag && !yeller && part < 0.24;
                        does.dots = scatter(seed, 66) < 0.22;
                        const double way = scatter(seed, 67);
                        does.cheers = way < 0.4 ? FanDoes::Cheers::Fist : way < 0.62 ? FanDoes::Cheers::BothFists
                            : way < 0.86 ? FanDoes::Cheers::Claps : FanDoes::Cheers::ArmsUp;
                        const bool jumps = !does.bigFlag && !does.sign && does.cheers == FanDoes::Cheers::ArmsUp && scatter(seed, 68) < 0.6;
                        if (!does.bigFlag && !does.sign && !jumps)
                            does.lean = 0.1 + 0.12 * scatter(seed, 69) + 0.03 * std::sin(fanSec * 4.0 + 6.0 * scatter(seed, 65));
                        if (yeller) {
                            // Three quick steps in as you come, each foot planted till the next, then down in a crouch.
                            constexpr double kStandsM = 3.3;   // clear of riders right across the road
                            constexpr double kCloseM = 1.25;
                            constexpr double kSidewaysShare = 0.7;   // of a step that goes slantwise at you
                            const double yourMps = m_race->riders().constFirst().speedMps;
                            const double thereM = std::max(5.5, 1.5 * yourMps);
                            const double setsOffM = thereM + std::max(3.0, 1.4 * yourMps);
                            const double aheadM = along - yourDistance;
                            // No nearer than the whole bunch coming with you leaves room for.
                            double closestM = 0.6;
                            for (const RaceSimulation::Rider &rider : m_race->riders()) {
                                if (rider.away)
                                    continue;
                                const double toGoM = along - rider.distanceM;
                                const double coming = toGoM >= 0.0 ? 1.0 - smooth(toGoM, 35.0, 55.0) : 1.0 - smooth(-toGoM, 1.5, 5.0);
                                closestM = std::max(closestM, 0.6 + (side * rider.lateralM + kCloseM - 0.6) * coming);
                            }
                            const double roomM = std::clamp((kStandsM - closestM) / kSidewaysShare, 0.0, 2.3);
                            const double steps = 3.0 * (1.0 - ramp(aheadM, thereM, setsOffM));
                            const std::array<double, 3> step{smooth(steps, 0.0, 1.0), smooth(steps, 1.0, 2.0), smooth(steps, 2.0, 3.0)};
                            const double backM = roomM * 0.6 * step[1];
                            const double frontM = roomM * (0.35 * step[0] + 0.65 * step[2]);
                            const double bodyM = (backM + frontM) / 2.0;
                            does.yells = true;
                            does.crouch = smooth(steps, 1.8, 3.0) * (aheadM > 0.0 ? 1.0 : 1.0 - smooth(-aheadM, 3.0, 6.0));
                            does.footM = {backM - bodyM, frontM - bodyM};
                            does.footLiftM = {0.12 * std::sin(M_PI * step[1]), 0.12 * (std::sin(M_PI * step[0]) + std::sin(M_PI * step[2]))};
                            FanSpot spot = spotOnRoad(along, side);
                            does.stepsTo = QVector3D(spot.facing.x(), 0.0f, spot.facing.z()).normalized();
                            does.uphill = uphillAt(along);
                            const QVector3D root = world(along, side * kStandsM, 0.02)
                                + (does.stepsTo + QVector3D(0.0f, QVector3D::dotProduct(does.stepsTo, does.uphill), 0.0f)) * static_cast<float>(bodyM);
                            const QVector3D towardsYou = QVector3D(-root.x(), 0.0f, -root.z()).normalized();
                            spot.facing = (does.stepsTo + towardsYou * static_cast<float>(1.5 * does.crouch)).normalized();
                            drawFan(seed, spot, root - (spot.feet - fixedSpot), does);
                            continue;
                        }
                        const FanSpot spot = spotOnRoad(along, side);
                        // Not all in one line, and behind the runner's path.
                        double outM = outAt(along, side, kFarthestInM, kRiderRoomM) + 0.5 * scatter(seed, 70);
                        if (side == runnerSide && along > runnerFromM - 3.0 && along < runnerFromM + kRunM + 3.0)
                            outM += 0.8;
                        QVector3D moved = world(along, side * std::min(outM, kFarthestOutM + 0.35), 0.02) - (spot.feet - fixedSpot);
                        if (jumps && std::abs(along - yourDistance) < kCheerRangeM)
                            moved.setY(moved.y() + static_cast<float>(0.13 * std::abs(std::sin(fanSec * (5.0 + scatter(seed, 64)) + 6.0 * scatter(seed, 65)))));
                        drawFan(seed, spot, moved, does);
                        // Counted whether drawn or not: each keeps its words as others pass out of sight.
                        const int signNumber = does.sign ? signs++ : 0;
                        if (does.sign && along - yourDistance > -4.0 && along - yourDistance < 90.0)
                            holdUpSign(seed, spot, moved, homeMadeSign(seed, signNumber));
                    }
                }
                // The runner sets off as you come up, keeps just ahead of you, and stops when out of breath.
                constexpr double kSetsOffM = 5.0;
                constexpr double kEaseM = 4.0;
                const double youCameM = std::max(0.0, yourDistance + kSetsOffM - runnerFromM);
                const auto [ranM, pace] = besideYou(youCameM, kRunM, kEaseM);
                const qint64 seed = youngSeed(partySeed + 63);
                FanDoes does;
                does.bigFlag = true;
                does.dots = true;
                // Never quite still: a standing fan's body is kept where it was first built.
                does.runs = std::max(0.001, smooth(pace, 0.0, 0.4));
                does.stride = ranM / kStrideM;
                does.uphill = uphillAt(runnerFromM + ranM);
                const double along = runnerFromM + ranM;
                FanSpot spot = spotOnRoad(along, runnerSide);
                const QVector3D onward = (world(along + 2.0, 0.0) - world(along - 2.0, 0.0)).normalized();
                const QVector3D level = QVector3D(onward.x(), 0.0f, onward.z()).normalized();
                const auto running = static_cast<float>(does.runs);
                spot.facing = (spot.facing * (1.0f - running) + level * running).normalized();
                const QVector3D moved = world(along, runnerSide * outAt(along, runnerSide, kFarthestInM, kRiderRoomM), 0.02) - (spot.feet - fixedSpot);
                drawFan(seed, spot, moved, does);
            }
        }
    }

    // Words painted on the road up the climbs (roadWords()).
    {
        constexpr double kWordsAheadM = 220.0;
        const double from = std::max(0.0, yourDistance - pose.seesBehindM);
        const double to = std::min(finishLine, yourDistance + kWordsAheadM);
        for (const RoadWord &word : roadWords(from, to)) {
            const double distance = word.distanceM;
            const double widthM = word.widthM;
            const double lengthM = word.lengthM;
            const double lateral = word.lateralM;
            const QString text = word.text;
            const QColor paint = word.paint;
            // On the asphalt, which runs straight between the slices gpuFrame()
            // cuts it in (a climb's road bends up between them): the same slices here.
            auto onAsphalt = [&](double at, double acrossM) {
                double near = std::max(firstDistance, yourDistance - pose.seesBehindM - 4.0);
                double far = near;
                while (far < at) {
                    near = far;
                    far = near + 2.0 + std::max(0.0, near - yourDistance) / 25.0;
                }
                const double share = far > near ? (at - near) / (far - near) : 0.0;
                constexpr double kOverAsphaltM = 0.04 + 0.025;
                const QVector3D ground = world(at, acrossM);
                return QVector3D(ground.x(), static_cast<float>(height(near) + (height(far) - height(near)) * share + kOverAsphaltM),
                                 ground.z());
            };
            m_gpuPanels.append({{onAsphalt(distance, lateral - widthM / 2.0), onAsphalt(distance, lateral + widthM / 2.0),
                                 onAsphalt(distance + lengthM, lateral + widthM / 2.0),
                                 onAsphalt(distance + lengthM, lateral - widthM / 2.0)},
                                QStringLiteral("roadword|%1|%2").arg(text, paint.name()), QSizeF(widthM, lengthM),
                                [text, paint, wordFont = font()](QPainter &face, const QRectF &box) {
                                    QFont bold = wordFont;
                                    bold.setBold(true);
                                    bold.setPixelSize(100);
                                    QPainterPath path;
                                    path.addText(0.0, 0.0, bold, text);
                                    const QRectF ink = path.boundingRect();
                                    if (ink.isEmpty())
                                        return;
                                    // Stretched along the road, as painted words are, to read from a bike.
                                    QTransform fit;
                                    fit.translate(box.center().x(), box.center().y());
                                    fit.scale(box.width() * 0.94 / ink.width(), box.height() * 0.9 / ink.height());
                                    fit.translate(-ink.center().x(), -ink.center().y());
                                    face.setRenderHint(QPainter::Antialiasing);
                                    face.fillPath(fit.map(path), paint);
                                }, false});
        }
    }

    // Riders where the race puts them across the road (it keeps them from riding
    // through each other); lanes are only for the ghosts.
    const int riderCount = static_cast<int>(riders.size());
    auto lateralOf = [](double lane) { return (lane - (kLanes - 1) / 2.0) * kLaneSpacingM; };
    const double laneStep = laneStepSec();

    QVector<int> positionOf(riderCount);
    for (int place = 0; place < m_displayOrder.size(); ++place)
        positionOf[m_displayOrder.at(place)] = place + 1;

    // Your legs turn at your real cadence (and stop when you do); without a
    // cadence sensor (and for the bots) the cranks turn with the distance ridden.
    const double pedalStepSec = m_pedalRaceSec < 0.0 ? 0.0 : std::clamp(raceSec - m_pedalRaceSec, 0.0, 1.0);
    m_pedalRaceSec = raceSec;
    // Freewheeling, a rider brings the pedals level and holds them there.
    auto levelPedals = [pedalStepSec](double phase) {
        const double level = std::round(phase / M_PI) * M_PI;
        constexpr double kLevelSec = 0.35;
        return level + (phase - level) * std::exp(-pedalStepSec / kLevelSec);
    };
    if (m_cadenceRpm > 0)
        m_yourPedalPhase = std::fmod(m_yourPedalPhase - m_cadenceRpm / 60.0 * 2.0 * M_PI * pedalStepSec, 2.0 * M_PI);
    else
        m_yourPedalPhase = levelPedals(m_yourPedalPhase);
    if (m_pedalPhases.size() != riders.size())
        m_pedalPhases = QVector<double>(riders.size(), 0.0);
    if (m_poseShares.size() != riders.size())
        m_poseShares = QVector<QPointF>(riders.size(), QPointF());
    if (m_riderMotions.size() != riders.size()) {
        m_riderMotions = QVector<RiderMotion>(riders.size());
        for (qsizetype index = 0; index < riders.size(); ++index) {   // nobody breathes or drinks in step
            m_riderMotions[index].breath = 2.0 * M_PI * scatter(index, 63);
            m_riderMotions[index].sinceDrinkSec = 200.0 * scatter(index, 65);
        }
    }
    if (m_footDownShares.size() != riders.size())
        m_footDownShares = QVector<double>(riders.size(), 1.0);
    if (m_shownLateralM.size() != riders.size()) {
        m_shownLateralM.resize(riders.size());
        for (qsizetype index = 0; index < riders.size(); ++index)
            m_shownLateralM[index] = pastCarriages(riders.at(index).distanceM, riders.at(index).lateralM);
    }
    constexpr double kLateralEaseSec = 0.25;
    const double lateralShare = 1.0 - std::exp(-pedalStepSec / kLateralEaseSec);
    for (qsizetype index = 0; index < riders.size(); ++index)
        m_shownLateralM[index] += (pastCarriages(riders.at(index).distanceM, riders.at(index).lateralM) - m_shownLateralM.at(index)) * lateralShare;

    // Riders follow the road's line averaged over 16 m: the course is straight
    // pieces every ~20 m, and a sharper sample would swing them at each joint.
    auto smoothHeading = [&](double distance) {
        const QPointF direction = project(std::min(distance + 8.0, lastDistance)) - project(std::max(firstDistance, distance - 8.0));
        const double length = std::hypot(direction.x(), direction.y());
        return length > 0.01 ? direction / length : heading(distance);
    };
    // You stand up to climb below 65 rpm (and sit again above 70); bots stand
    // now and then on the steep bits, a few seconds at a time.
    const double cadenceAgeSec = m_cadenceReadMs > 0 ? (QDateTime::currentMSecsSinceEpoch() - m_cadenceReadMs) / 1000.0
                                                     : 0.0;
    const double ftpWatts = m_ftpWattsPerKg * you.riderKg;
    m_youStanding = RacePose::youStanding(m_youStanding, m_cadenceRpm, cadenceAgeSec, you.powerW > 0.0,
                                          you.finishTimeSec.has_value(), course.gradeAt(you.distanceM),
                                          ftpWatts > 0.0 ? you.powerW / ftpWatts : 0.0);
    auto climbingOutOfTheSaddle = [&](int index) {
        if (riders.at(index).isYou)
            return m_youStanding;
        if (riders.at(index).finishTimeSec || riders.at(index).isPaceRider)
            return false;
        const double grade = course.gradeAt(riders.at(index).distanceM);
        if (grade < 0.07)
            return false;
        const auto spell = static_cast<qint64>(std::floor(raceSec / 8.0));
        return scatter(static_cast<qint64>(index) * 7919 + spell, 41) < (grade >= 0.1 ? 0.45 : 0.25);
    };
    const bool drafting = draftState() == DraftState::Drafting;
    QVector<QRectF> tags;
    // A name tag over a solid rider, facing the camera, as many pixels tall
    // as the painted ones: \a over is the top of the helmet.
    const QVector3D cameraRight = QVector3D::crossProduct(facing, QVector3D(0, 1, 0)).normalized();
    auto tagPanel = [&](const QVector3D &over, double pxPerM, const QString &label, const QString &flag) {
        QFont tagFont = font();
        tagFont.setBold(true);
        const double heightPx = 18.0;
        const double flagPx = flag.isEmpty() ? 0.0 : 19.0;
        const double widthPx = QFontMetricsF(tagFont).horizontalAdvance(label) + 12.0 + flagPx;
        const auto overOnScreen = lens.project(over);
        if (!overOnScreen)
            return;
        constexpr double liftPx = 4.0;
        const QRectF onScreen(overOnScreen->first.x() - widthPx / 2, overOnScreen->first.y() - liftPx - heightPx, widthPx, heightPx);
        if (std::any_of(tags.cbegin(), tags.cend(), [&](const QRectF &other) { return other.intersects(onScreen); }))
            return;
        tags.append(onScreen);
        const auto halfWidth = static_cast<float>(widthPx / 2.0 / pxPerM);
        const auto bottom = static_cast<float>(liftPx / pxPerM);
        const auto top = static_cast<float>((liftPx + heightPx) / pxPerM);
        const QVector3D upward(0, 1, 0);
        GpuPanel panel;
        panel.casts = false;
        panel.corners = {over - cameraRight * halfWidth + upward * bottom, over + cameraRight * halfWidth + upward * bottom,
                         over + cameraRight * halfWidth + upward * top, over - cameraRight * halfWidth + upward * top};
        panel.key = QStringLiteral("tag|") + flag + QLatin1Char('|') + label;
        // Painted at twice its size on screen, so it stays sharp.
        panel.sizeM = QSizeF(2.0 * widthPx / 160.0, 2.0 * heightPx / 160.0);
        panel.paintFace = [label, tagFont, flag, flagShare = flagPx / widthPx](QPainter &face, const QRectF &place) {
            QFont faceFont = tagFont;
            faceFont.setPixelSize(std::max(6, static_cast<int>(place.height() * 0.62)));
            face.setFont(faceFont);
            const double radius = place.height() * 0.22;
            face.setPen(Qt::NoPen);
            face.setBrush(QColor(38, 38, 38));
            face.drawRoundedRect(place, radius, radius);
            const double flagRoom = flagShare * place.width();
            if (flagRoom > 0.0) {
                const double high = place.height() * 0.58;
                CountryFlags::paint(face, QRectF(place.left() + place.height() * 0.3, place.center().y() - high / 2.0, high * 4.0 / 3.0, high), flag);
            }
            face.setPen(Qt::white);
            face.drawText(place.adjusted(flagRoom, 0, 0, 0), Qt::AlignCenter, label);
        };
        m_gpuPanels.append(panel);
    };
    std::optional<QPointF> yourFeet;
    double yourLensM = 0.0;
    double yourPxPerM = 0.0;
    // In the rain each wheel throws up spray (the wet road's reflections are the GPU view's).
    struct WetRider {
        QVector3D ground, forward, right;
        double speedMps, opacity;
        int index;
    };
    QVector<WetRider> wetRiders;
    // Each rider's shapes are built on their own, so all at once on the
    // processor's cores, then added in order: the same frame, sooner.
    struct RiderBuild {
        QVector3D ground, forward, right, up;
        RiderLook look;
        double opacity = 1.0;
        double pxPerM = 0.0;
        double aheadM = 0.0;
        bool tagged = false;
        bool hiddenByYou = false;
        QString name;
        int watts = 0;   // the pace rider's
        QVector<GpuVertex> body, shadows;
        RiderMarks marks;
    };
    QVector<RiderBuild> riderBuilds;
    m_yourBars.reset();
    const bool raining = weatherAt(course, m_weatherChoice, yourDistance).wet > 0.5;   // spray off the wheels
    // On a loop a rider laps apart is on this same road: drawn where they are on it.
    const double lapM = course.lapDistanceM();
    auto onThisRoad = [&](double distanceM) {
        if (!course.isLoop())
            return distanceM;
        const double apartM = distanceM - yourDistance;
        return yourDistance + apartM - lapM * std::round(apartM / lapM);
    };
    // How far along the course the road's cross-section through a point is, near \a from.
    auto roadUnder = [&](const QPointF &point, double from) {
        constexpr double kFurthestM = 5.0;
        double at = from;
        for (int step = 0; step < 6; ++step) {
            const QPointF direction = heading(at);
            const QPointF off = point - project(at);
            at = std::clamp(at + off.x() * direction.x() + off.y() * direction.y(), from - kFurthestM, from + kFurthestM);
        }
        return at;
    };
    for (int index = 0; index < riderCount; ++index) {
        const RaceSimulation::Rider &rider = riders.at(index);
        if (rider.away)
            continue;
        double onRoadM = onThisRoad(rider.distanceM);
        // A bot past the line of a point-to-point road turns and rides back
        // down it; once you ride on, the road is up and back, and
        // whoever is on its other leg comes the other way, on the far side
        // of the road from you.
        bool oncoming = false;
        if (!rider.isYou && !course.isLoop() && rider.distanceM > course.totalDistanceM()) {
            const RaceCourse::RoadPlace place = course.placeOnRoad(rider.distanceM);
            onRoadM = place.alongM;
            oncoming = place.downward;
        } else if (!rider.isYou && course.isUpAndBack() && std::abs(onRoadM - yourDistance) > kViewDistanceM) {
            const RaceCourse::RoadPlace place = course.placeOnRoad(rider.distanceM);
            onRoadM = onThisRoad(place.downward ? place.alongM : lapM - place.alongM);
            oncoming = true;
        }
        if (std::abs(onRoadM - yourDistance) > kViewDistanceM)
            continue;
        const double distance = std::clamp(onRoadM, firstDistance, lastDistance);
        const QPointF roadAlong = smoothHeading(distance);
        const std::optional<TurningRound> turning = oncoming ? std::nullopt : turningRound(onRoadM, m_shownLateralM.at(index));
        const QPointF along = turning ? turning->along : oncoming ? -roadAlong : roadAlong;
        const double lateralM = oncoming ? (you.lateralM >= 0.0 ? -1.0 : 1.0) * (lateralOf(kLanes - 1) - 0.5 * (index % 3))
                                         : m_shownLateralM.at(index);
        const QPointF ground2d = turning ? turning->ground : project(distance) + QPointF(roadAlong.y(), -roadAlong.x()) * lateralM;
        // Each tyre on the road under it: round a hairpin the inside of the
        // road climbs far faster than the line it is measured along.
        const double turningUpM = turning ? (turning->elevationM - originElevation) * kElevationScale : 0.0;
        const double frontM = turning ? turningUpM : height(roadUnder(ground2d + along * kAxleM, distance));
        const double backM = turning ? turningUpM : height(roadUnder(ground2d - along * kAxleM, distance));
        const QVector3D ground = toWorld(ground2d, (frontM + backM) / 2.0);
        auto groundOnScreen = lens.project(ground);
        if (rider.isYou && pose.firstPerson)   // under your eyes: what is shown at your feet goes low in the middle
            groundOnScreen = {QPointF(area.center().x(), area.bottom() - 0.1 * area.height()), 1.4};
        if (!groundOnScreen)
            continue;
        const double slope = (frontM - backM) / (2.0 * kAxleM);
        const QVector3D forward = QVector3D(static_cast<float>(along.x()), static_cast<float>(slope),
                                            static_cast<float>(-along.y())).normalized();
        const QVector3D right(static_cast<float>(along.y()), 0.0f, static_cast<float>(along.x()));
        if (course.onWater()) {
            RiderLook look;
            look.jersey = rider.isYou ? kYou : rider.isPaceRider ? RaceColours::kRobotShell : teamOf(teamNumber(rider, index)).jersey;
            look.number = positionOf.at(index);
            look.rider = index;
            look.team = teamNumber(rider, index);
            look.you = rider.isYou;
            look.robot = rider.isPaceRider;
            look.shape = rider.isYou ? m_yourShape : rider.shape;
            // Your rower's stroke rate; without one (and for the bots) the
            // rate a rower holds at that power.
            const double strokeRateSpm = rider.isYou && m_cadenceRpm > 0 ? m_cadenceRpm : strokeRateAt(rider);
            double &phase = m_pedalPhases[index];
            if (rider.isYou && m_cadenceRpm > 0)
                phase = -m_yourPedalPhase / (2.0 * M_PI);
            else if (strokeRateSpm > 0.0)
                phase = std::fmod(phase + strokeRateSpm / 60.0 * pedalStepSec, 1.0);
            look.effort = strokeRateSpm > 0.0 ? 0.55 : 0.0;
            look.pedalPhase = (phase + (rider.isYou ? 0.0 : scatter(index, 62))) * 2.0 * M_PI;
            const double pxPerM = lens.pixels(1.0, groundOnScreen->second);
            if (index == 0) {
                yourFeet = groundOnScreen->first;
                yourPxPerM = pxPerM;
            }
            const double nearCamera = std::clamp((groundOnScreen->second - 3.0) / 3.0, 0.0, 1.0);
            if (!rider.isYou && nearCamera <= 0.0)
                continue;
            const double opacity = rider.isYou ? 1.0 : nearCamera;
            const RiderMarks marks = buildBoat(opacity < 1.0 ? m_gpuRidersSeeThrough : m_gpuRiders, ground, forward, right, look,
                                               strokeRateSpm, rider.speedMps, opacity, pxPerM > 25.0, &m_gpuShadows, eye,
                                               pxPerM > 20.0 ? static_cast<float>(2.4 / pxPerM) : 0.0f);
            constexpr double kBoatNameRangeM = 80.0;
            if (!rider.isYou && std::abs(gapM(index)) <= kBoatNameRangeM && pxPerM >= 4.0)
                tagPanel(marks.headTop, pxPerM, rider.name, m_riderFlags.value(index));
            if (const auto head = m_speeches.isEmpty() ? std::nullopt : lens.project(marks.headTop))
                placeSpeaker(index, head->first, pxPerM, oncoming ? onRoadM - yourDistance : gapM(index), opacity > 0.5);
            continue;
        }
        RiderLook look;
        look.jersey = rider.isYou ? kYou : rider.isPaceRider ? RaceColours::kRobotShell : teamOf(teamNumber(rider, index)).jersey;
        look.number = positionOf.at(index);
        look.rider = index;
        look.team = teamNumber(rider, index);
        look.you = rider.isYou;
        look.robot = rider.isPaceRider;
        look.shape = rider.isYou ? m_yourShape : rider.shape;
        look.pose = sprinting(index) ? Pose::Sprinting : climbingOutOfTheSaddle(index) ? Pose::Climbing : Pose::Seated;
        {
            // About 0.4 s to rise out of the saddle or sit down again.
            constexpr double kPoseChangeSec = 0.4;
            const double step = pedalStepSec / kPoseChangeSec;
            QPointF &shares = m_poseShares[index];
            auto towards = [step](double value, double target) {
                return value < target ? std::min(target, value + step) : std::max(target, value - step);
            };
            shares.setX(towards(shares.x(), look.pose == Pose::Climbing ? 1.0 : 0.0));
            shares.setY(towards(shares.y(), look.pose == Pose::Sprinting ? 1.0 : 0.0));
            auto smooth = [](double share) { return share * share * (3.0 - 2.0 * share); };
            const double total = shares.x() + shares.y();
            const double scale = total > 1.0 ? 1.0 / total : 1.0;
            look.climbShare = smooth(shares.x()) * scale;
            look.sprintShare = smooth(shares.y()) * scale;
        }
        bool pedalling = false;
        if (rider.isYou && (m_cadenceRpm > 0 || m_cadenceReadMs > 0)) {
            pedalling = m_cadenceRpm > 0;
            look.pedalPhase = m_yourPedalPhase;   // still at 0 rpm: coasting
        } else {
            const RacePose::Effort effort = look.pose == Pose::Sprinting ? RacePose::Effort::Sprinting
                : look.pose == Pose::Climbing                          ? RacePose::Effort::Climbing
                                                                       : RacePose::Effort::Seated;
            const int rpm = RacePose::botCadenceRpm(index, rider.powerW > 0.0 && !rider.finishTimeSec, effort);
            pedalling = rpm > 0;
            double &phase = m_pedalPhases[index];
            const double offset = index * 1.7;
            phase = rpm > 0 ? std::fmod(phase - rpm / 60.0 * 2.0 * M_PI * pedalStepSec, 2.0 * M_PI)
                            : levelPedals(phase + offset) - offset;
            look.pedalPhase = phase + offset;
        }
        {
            // About half a second to put the foot down or clip back in; the
            // free pedal comes round to the top, ready to push off.
            constexpr double kFootSec = 0.5;
            constexpr double kStoppedMps = 0.4;
            double &share = m_footDownShares[index];
            const double target = rider.speedMps < kStoppedMps && !rider.finishTimeSec ? 1.0 : 0.0;
            share = target > share ? std::min(target, share + pedalStepSec / kFootSec)
                                   : std::max(target, share - pedalStepSec / kFootSec);
            look.footDown = share * share * (3.0 - 2.0 * share);
            const double ready = 0.6 - M_PI;   // the right foot forward and up
            const double turn = std::remainder(ready - look.pedalPhase, 2.0 * M_PI);
            look.pedalPhase += look.footDown * turn;
        }
        look.drafting = rider.isYou && drafting;
        look.shelterToYou = drafting && !rider.isYou ? rider.shelterToYou : 0.0;
        // Lean into the bend as a real rider does (tan lean = v^2 / g r); a
        // sprinter also rocks the bike from side to side with each stroke.
        const QPointF before = smoothHeading(std::max(firstDistance, distance - 6.0));
        const QPointF after = smoothHeading(std::min(distance + 6.0, lastDistance));
        const double turnLeft = turning ? 12.0 * turning->turnLeftPerM : std::atan2(before.x() * after.y() - before.y() * after.x(),
                                                                                  before.x() * after.x() + before.y() * after.y());
        const double curvature = (oncoming ? -turnLeft : turnLeft) / 12.0;   // 1/m, positive turning left
        const double leanRight = -std::clamp(std::atan(rider.speedMps * rider.speedMps * curvature / 9.81), -0.6, 0.6);
        {
            RiderMotion &motion = m_riderMotions[index];
            auto ease = [pedalStepSec](double &value, double target, double sec) {
                value += (target - value) * (1.0 - std::exp(-pedalStepSec / sec));
            };
            // Another person's FTP isn't sent: taken as a fit rider's.
            const double ftpWattsPerKg = rider.isYou ? m_ftpWattsPerKg : rider.ftpWattsPerKg;
            const double shareOfFtp = rider.powerW / (rider.riderKg * (ftpWattsPerKg > 0.0 ? ftpWattsPerKg : 3.0));
            ease(motion.effort, rider.finishTimeSec ? 0.0 : RacePose::effortFor(shareOfFtp), 2.0);
            const double breathsPerSec = 0.3 + 0.5 * motion.effort;
            motion.breath = std::fmod(motion.breath + 2.0 * M_PI * breathsPerSec * pedalStepSec, 2.0 * M_PI);
            // Faster than this the spokes would seem to turn backwards.
            constexpr double kFastestSpokesRadPerSec = 14.0;
            constexpr double kWheelRadiusM = 0.34;
            motion.wheelAngle = std::fmod(motion.wheelAngle + std::min(rider.speedMps / kWheelRadiusM, kFastestSpokesRadPerSec) * pedalStepSec,
                                          2.0 * M_PI);
            // Eyes through the bend, and now and then a look around.
            const double glance = 0.07 * std::sin(raceSec * 0.41 + index * 2.1) * std::sin(raceSec * 0.17 + index);
            ease(motion.headTurn, std::clamp(-1.2 * (oncoming ? -turnLeft : turnLeft), -0.45, 0.45) + glance, 0.5);
            const bool onCobbles = course.surfaceAt(distance) == RaceCourse::Surface::Cobbles && !rider.finishTimeSec;
            ease(motion.cobbles, onCobbles ? 1.0 : 0.0, 0.15);
            const double grade = course.gradeAt(rider.distanceM);
            const bool riding = look.pose == Pose::Seated && !rider.finishTimeSec && !onCobbles;
            motion.tucked = riding && RacePose::tucking(motion.tucked, pedalling, rider.speedMps, grade, shareOfFtp);
            motion.drops = riding && RacePose::inTheDrops(motion.drops, rider.speedMps, grade, shareOfFtp, raceSec, index);
            ease(motion.tuckShare, motion.tucked ? 1.0 : 0.0, 0.45);
            ease(motion.dropsShare, motion.drops && motion.drinkSec < 0.0 ? 1.0 : 0.0, 0.35);
            // A sip every four minutes or so, once the road allows it.
            constexpr double kBetweenDrinksSec = 240.0;
            static const bool drinkNow = qEnvironmentVariableIsSet("MT_PREVIEW_DRINK");
            motion.sinceDrinkSec += pedalStepSec;
            if (motion.drinkSec >= 0.0) {
                // Up out of the saddle or onto cobbles: the bottle goes back at once.
                constexpr double kPutAwayFromSec = 3.5;
                motion.drinkSec += pedalStepSec;
                if (!riding && motion.drinkSec > 1.6)
                    motion.drinkSec = std::max(motion.drinkSec, kPutAwayFromSec);
                if (motion.drinkSec >= RacePose::kDrinkSec)
                    motion.drinkSec = -1.0;
            } else if (riding && !rider.isPaceRider && !motion.tucked && RacePose::canDrink(rider.speedMps, grade, shareOfFtp)
                       && (motion.sinceDrinkSec > kBetweenDrinksSec * (0.8 + 0.4 * scatter(index, 64)) || (drinkNow && rider.isYou))) {
                motion.drinkSec = 0.0;
                motion.sinceDrinkSec = 0.0;
            }
            look.tuckShare = motion.tuckShare;
            look.dropsShare = motion.dropsShare;
            if (motion.drinkSec >= 0.0)
                look.drink = RacePose::drinkAt(motion.drinkSec);
            if (const auto gesturing = m_gestures.constFind(index); gesturing != m_gestures.cend())
                look.armUp = RacePose::armUpAt(gesturing->gesture, static_cast<double>(messageClockMs() - gesturing->sinceMs) / 1000.0);
            if (rider.isYou)
                look.shiftPush = m_shifts.pushesAt(messageClockMs());
            look.effort = motion.effort;
            look.breath = motion.breath;
            look.wheelAngle = motion.wheelAngle;
            look.headTurn = motion.headTurn;
            if (motion.cobbles > 0.01)
                look.jolt = RacePose::cobbleJolt(raceSec, rider.speedMps * motion.cobbles, index);
        }
        // From your own eyes, level as they stay, the full lean would tip the bike
        // so far over that its frame shows where your legs should be.
        const double shownLean = rider.isYou && pose.firstPerson ? 0.45 * leanRight : leanRight;
        const QVector3D up = (QVector3D(0, 1, 0) * static_cast<float>(std::cos(shownLean))
                              + right * static_cast<float>(std::sin(shownLean))).normalized();
        const double pxPerM = lens.pixels(1.0, groundOnScreen->second);
        if (index == 0) {
            yourFeet = groundOnScreen->first;
            yourLensM = groundOnScreen->second;
            yourPxPerM = pxPerM;
        }
        // Riders behind you are see-through, so they never hide you, and fade
        // out as they pass right by the camera.
        // From another camera, so is whoever comes between it and you.
        constexpr double kSeeThrough = 0.6;
        constexpr double kFadesOverM = 1.5;   // as you draw past, not all at once
        const double lensM = groundOnScreen->second;
        double nearCamera = 1.0;
        double inTheWay = 1.0;
        bool hiddenByYou = false;
        if (pose.behindYou) {
            nearCamera = std::clamp((lensM - 2.0) / 2.2, 0.0, 1.0);
            inTheWay = oncoming ? 1.0 : 1.0 - (1.0 - kSeeThrough) * std::clamp(-gapM(index) / kFadesOverM, 0.0, 1.0);
        } else if (pose.firstPerson) {
            nearCamera = rider.isYou ? 1.0 : std::clamp((lensM - 0.45) / 0.35, 0.0, 1.0);
        } else if (!rider.isYou && yourFeet) {
            nearCamera = std::clamp((lensM - 1.0) / 1.2, 0.0, 1.0);
            const double fromYouM = std::abs(groundOnScreen->first.x() - yourFeet->x()) / pxPerM;
            const double clearShare = std::max(std::clamp((fromYouM - 0.9) / 0.8, 0.0, 1.0),
                                               std::clamp((lensM - yourLensM + 0.4) / 0.4, 0.0, 1.0));
            hiddenByYou = fromYouM < 0.7 && lensM > yourLensM;
            const bool fromAbove = eye.y() > 6.0f;
            constexpr double kLeast = 0.15;
            inTheWay = fromAbove ? 1.0 : kLeast + (1.0 - kLeast) * clearShare;
        }
        if (!rider.isYou && nearCamera * inTheWay < 0.02)
            continue;
        const double opacity = rider.isYou ? 1.0 : inTheWay * nearCamera;
        const double aheadM = oncoming ? onRoadM - yourDistance : gapM(index);
        const bool tagged = !rider.isYou && (pose.behindYou ? aheadM > 0.0 : !hiddenByYou && opacity > 0.5) && std::abs(aheadM) <= kNameRangeM;
        if (rider.isYou) {
            const double seated = 1.0 - look.climbShare - look.sprintShare;
            const double tucked = look.tuckShare * seated;
            const double low = look.dropsShare * seated + look.sprintShare;
            const double drive = -std::cos(look.pedalPhase + RacePose::kBodyLagRad);
            const double dip = 0.4 * std::cos(2.0 * (look.pedalPhase + RacePose::kBodyLagRad));
            m_yourBike = YourBike{forward, up, ground.y() - height(distance), lateralM,
                                  0.03 * low,
                                  (0.1 - 0.022 * dip) * look.climbShare - 0.035 * dip * look.sprintShare - 0.07 * low - 0.1 * tucked,
                                  0.014 * (1.0 - seated) * drive,
                                  0.1 * look.climbShare + 0.13 * low};
            if (pose.firstPerson) {
                buildRider(m_gpuUnseenBody, ground, forward, right, up, look, 1.0, true);
                look.handsOnly = true;
                look.gripSec = sceneSec();
            }
        }
        RiderBuild build;
        build.ground = ground;
        build.forward = forward;
        build.right = right;
        build.up = up;
        build.look = look;
        build.opacity = opacity;
        build.pxPerM = pxPerM;
        build.aheadM = aheadM;
        build.tagged = tagged;
        build.hiddenByYou = hiddenByYou;
        build.watts = rider.isPaceRider ? m_race->paceRiderShownWatts(index) : 0;
        build.name = rider.name;
        if (m_riderBodyRooms.size() <= riderBuilds.size())
            m_riderBodyRooms.append(QVector<GpuVertex>());
        build.body = std::exchange(m_riderBodyRooms[riderBuilds.size()], {});
        build.body.clear();
        riderBuilds.append(std::move(build));
        if (raining && pxPerM > 4.0)
            wetRiders.append({ground, forward, right, rider.speedMps, opacity, index});
    }
    // What a rider wears on the back: a number, or a bigger screen with a few letters and maybe a small unit.
    auto backPanel = [&](const RiderMarks &marks, double pxPerM, double opacity, const QString &text, const QColor &ground,
                         const QColor &ink, bool screen, const QString &unit = QString()) {
        // Edge on, the flat number would stand off the round back.
        constexpr float kEdgeOn = 0.3f;
        if (opacity <= 0.02 || 0.16 * pxPerM < 9.0
            || QVector3D::dotProduct((eye - marks.backCentre).normalized(), marks.backOut.normalized()) <= kEdgeOn)
            return;
        const QVector3D centre = marks.backCentre + marks.backOut * 0.02f;
        const QVector3D across = marks.across * (screen ? 0.145f : 0.1f);
        const QVector3D along = marks.backUp * (screen ? 0.085f : 0.072f);
        GpuPanel panel;
        panel.casts = false;
        panel.opacity = static_cast<float>(opacity);
        panel.corners = {centre - across - along, centre + across - along, centre + across + along, centre - across + along};
        panel.key = QStringLiteral("back|") + ground.name() + ink.name() + text + unit;
        panel.sizeM = screen ? QSizeF(0.99, 0.58) : QSizeF(0.7, 0.5);
        panel.paintFace = [text, unit, ground, ink](QPainter &face, const QRectF &place) {
            face.setPen(Qt::NoPen);
            face.setBrush(ground);
            face.drawRoundedRect(place, place.height() * 0.12, place.height() * 0.12);
            QFont backFont;
            backFont.setBold(true);
            backFont.setPixelSize(std::max(6, static_cast<int>(place.height() * 0.8)));
            QFont unitFont = backFont;
            unitFont.setPixelSize(std::max(6, backFont.pixelSize() / 2));
            const QFontMetricsF textMetrics(backFont);
            const double textWidth = textMetrics.horizontalAdvance(text);
            const double unitWidth = unit.isEmpty() ? 0.0 : QFontMetricsF(unitFont).horizontalAdvance(unit) + place.width() * 0.02;
            // As big as fits across.
            const double scale = std::min(1.0, place.width() * 0.92 / (textWidth + unitWidth));
            face.translate(place.center());
            face.scale(scale, scale);
            face.setPen(ink);
            face.setFont(backFont);
            const double left = -(textWidth + unitWidth) / 2.0;
            const double baseline = textMetrics.capHeight() / 2.0;
            face.drawText(QPointF(left, baseline), text);
            face.setFont(unitFont);
            face.drawText(QPointF(left + textWidth + place.width() * 0.02, baseline), unit);
        };
        m_gpuPanels.append(panel);
    };
    auto buildOne = [&](RiderBuild &build) {
        build.marks = buildRider(build.body, build.ground, build.forward, build.right, build.up, build.look, build.opacity,
                                 build.pxPerM > 25.0, &build.shadows, sunShare, eye,
                                 build.pxPerM > 20.0 ? static_cast<float>(2.4 / build.pxPerM) : 0.0f, build.pxPerM < 10.0);
    };
#ifndef GC_WASM_BUILD
    if (riderBuilds.size() > 1)
        QtConcurrent::blockingMap(riderBuilds, buildOne);
    else
#endif
        std::for_each(riderBuilds.begin(), riderBuilds.end(), buildOne);
    for (const RiderBuild &build : std::as_const(riderBuilds)) {
        (build.opacity < 1.0 ? m_gpuRidersSeeThrough : m_gpuRiders).append(build.body);
        m_gpuShadows.append(build.shadows);
        const RiderMarks &marks = build.marks;
        const double opacity = build.opacity;
        const double pxPerM = build.pxPerM;
        const RiderLook &look = build.look;
        const bool tagged = build.tagged;
        const QString &name = build.name;
        if (look.you) {
            const auto left = lens.project(marks.levers[GearShifts::Left]);
            const auto right = lens.project(marks.levers[GearShifts::Right]);
            const auto back = look.handsOnly ? std::nullopt : lens.project(marks.backCentre);
            if (left && right && area.contains(left->first) && area.contains(right->first))
                m_yourBars = YourBars{{left->first, right->first}, back ? back->first : (left->first + right->first) / 2.0, pxPerM};
        }
        // On the robot, a screen with its watts.
        if (look.robot)
            backPanel(marks, pxPerM, opacity, QString::number(build.watts), QColor(0x10, 0x1c, 0x1a), RaceColours::kRobotLight, true, tr("W"));
        else
            backPanel(marks, pxPerM, opacity, QString::number(look.number), Qt::white, Qt::black, false);
        if (tagged && !look.robot && pxPerM >= 6.0)
            tagPanel(marks.headTop, pxPerM, name, m_riderFlags.value(look.rider));
        if (const auto head = m_speeches.isEmpty() || look.handsOnly ? std::nullopt : lens.project(marks.headTop))
            placeSpeaker(look.rider, head->first, pxPerM, build.aheadM, !build.hiddenByYou && opacity > 0.5);
    }
    for (qsizetype index = 0; index < riderBuilds.size(); ++index)
        m_riderBodyRooms[index] = std::move(riderBuilds[index].body);

    m_gpuSeeThroughCasters = m_gpuRidersSeeThrough.size();
    if (!wetRiders.isEmpty()) {
        RiderMesh wet(m_gpuRidersSeeThrough, 1.0);
        const double sprayClock = sceneSec();
        const QVector3D upward(0, 1, 0);
        // A quad facing the eye, from \a from to \a to, \a halfWidthM across.
        auto streak = [&](const QVector3D &from, const QVector3D &to, float halfWidthM, const QColor &colour) {
            const QVector3D across = QVector3D::crossProduct(to - from, eye - from).normalized() * halfWidthM;
            wet.flat(from - across, from + across, to + across, colour);
            wet.flat(from - across, to + across, to - across, colour);
        };
        for (const WetRider &rider : wetRiders) {
            const auto fade = static_cast<float>(rider.opacity);
            // Spray off the wheels, more the faster they turn: drops thrown back
            // and up off the back wheel (a few off the front), a mist behind.
            const double hard = std::clamp((rider.speedMps - 2.0) / 9.0, 0.0, 1.0);
            if (hard <= 0.0)
                continue;
            const auto power = static_cast<float>(hard);
            for (const bool back : {true, false}) {
                const QVector3D tyre = rider.ground + rider.forward * (back ? -0.5f : 0.45f) + upward * 0.07f;
                const int drops = back ? 40 : 10;
                for (int drop = 0; drop < drops; ++drop) {
                    const qint64 seed = static_cast<qint64>(rider.index) * 131 + static_cast<qint64>(drop) * 3 + (back ? 0 : 1);
                    const double life = std::fmod(sprayClock * (2.0 + scatter(seed, 1)) + 7.0 * scatter(seed, 2), 1.0);
                    const auto age = static_cast<float>(life);
                    // Each drop its own throw, so they scatter rather than trace one arc.
                    const auto throwShare = static_cast<float>(0.5 + scatter(seed, 4));
                    const auto liftShare = static_cast<float>(0.35 + 1.1 * scatter(seed, 5));
                    const float reachM = ((back ? 0.4f : 0.2f) + (back ? 0.9f : 0.35f) * power) * throwShare;
                    const float riseM = ((back ? 0.22f : 0.1f) + (back ? 0.45f : 0.15f) * power) * liftShare;
                    auto at = [&](float when) {
                        return tyre - rider.forward * (reachM * when) + upward * (4.0f * riseM * when * (1.0f - when))
                            + rider.right * (static_cast<float>(scatter(seed, 3) - 0.5) * 0.12f * (1.0f + 3.0f * when));
                    };
                    // Fading before the lens, where a drop would fill the picture (a low camera behind the wheel).
                    const float lensShare = std::clamp(((at(age) - eye).length() - 1.6f) / 1.6f, 0.0f, 1.0f);
                    if (lensShare <= 0.0f)
                        continue;
                    QColor colour(222, 228, 236);
                    colour.setAlphaF(0.7f * fade * power * (1.0f - age) * lensShare);
                    streak(at(age), at(std::min(1.0f, age + 0.08f)), 0.014f, colour);
                }
                if (!back)
                    continue;
                for (int puff = 0; puff < 3; ++puff) {
                    const auto step = static_cast<float>(puff);
                    const QVector3D centre = tyre - rider.forward * (0.3f + 0.3f * step) * (0.6f + power)
                        + upward * (0.14f + 0.08f * step);
                    const float radius = (0.2f + 0.12f * step) * (0.6f + power);
                    QColor colour(208, 214, 222);
                    colour.setAlphaF(0.13f * fade * power * (1.0f - 0.25f * step));
                    const QVector3D side = QVector3D::crossProduct(upward, eye - centre).normalized();
                    constexpr int kSides = 14;
                    for (int edge = 0; edge < kSides; ++edge) {
                        auto rim = [&](int corner, float share) {
                            const double angle = 2.0 * M_PI * corner / kSides;
                            return centre + (side * static_cast<float>(std::cos(angle)) + upward * static_cast<float>(std::sin(angle)))
                                * (radius * share);
                        };
                        // Rings fainter outwards, so the mist has no edge.
                        wet.flat(centre, rim(edge, 0.35f), rim(edge + 1, 0.35f), colour);
                        float inner = 0.35f;
                        float shade = 1.0f;
                        for (const float outer : {0.7f, 1.0f}) {
                            shade *= 0.45f;
                            QColor ring = colour;
                            ring.setAlphaF(colour.alphaF() * shade);
                            wet.flat(rim(edge, inner), rim(edge, outer), rim(edge + 1, outer), ring);
                            wet.flat(rim(edge, inner), rim(edge + 1, outer), rim(edge + 1, inner), ring);
                            inner = outer;
                        }
                    }
                }
            }
        }
    }

    // Your best time up this climb one lane over from you, in a time trial your
    // best one on the other side: none of you ever merge.
    const double yourLane = you.lateralM / kLaneSpacingM + (kLanes - 1) / 2.0;
    constexpr double kBesideLanes = 1.5;
    // Changes side only once you are well over, so the ghosts don't swap on every wobble.
    if (yourLane + m_climbGhostSide * kBesideLanes < 0.0 || yourLane + m_climbGhostSide * kBesideLanes > kLanes - 1.0)
        m_climbGhostSide = -m_climbGhostSide;
    const double climbLane = yourLane + m_climbGhostSide * kBesideLanes;
    const double otherLane = yourLane - m_climbGhostSide * kBesideLanes;
    const double rideLane = otherLane >= 0.0 && otherLane <= kLanes - 1.0 ? otherLane : yourLane + 2.0 * m_climbGhostSide * kBesideLanes;
    auto drawGhost = [&](GhostOnRoad &ghost, std::optional<double> ghostAt, std::optional<double> inASecond, double targetLane,
                         const QColor &glow, const QColor &ink, const QString &label) {
        if (!ghostAt || std::abs(*ghostAt - yourDistance) > kViewDistanceM)
            return;
        ghost.lane = ghost.lane < 0.0 ? targetLane : glideLane(ghost.lane, targetLane, laneStep);
        const double distance = std::clamp(*ghostAt, firstDistance, lastDistance);
        const QPointF along = smoothHeading(distance);
        // On water between your lane and the next.
        const double lateralM = course.onWater() ? you.lateralM - RaceSimulation::kLaneWidthM / 2.0 : pastCarriages(distance, lateralOf(ghost.lane));
        const QPointF ground2d = project(distance) + QPointF(along.y(), -along.x()) * lateralM;
        const QVector3D ground = toWorld(ground2d, height(distance));
        const auto groundOnScreen = lens.project(ground);
        const double nearCamera = groundOnScreen ? std::clamp((groundOnScreen->second - 3.0) / 3.0, 0.0, 1.0) : 0.0;
        if (!groundOnScreen || nearCamera <= 0.0)
            return;
        const double slope = (height(distance + 3.0) - height(distance - 3.0)) / 6.0;
        const QVector3D forward = QVector3D(static_cast<float>(along.x()), static_cast<float>(slope),
                                            static_cast<float>(-along.y())).normalized();
        const QVector3D right(static_cast<float>(along.y()), 0.0f, static_cast<float>(along.x()));
        const double speedMps = std::max(0.0, inASecond.value_or(*ghostAt) - *ghostAt);
        const bool moving = speedMps > 0.5;
        const double pxPerM = lens.pixels(1.0, groundOnScreen->second);
        const double shimmer = (0.82 + 0.12 * std::sin(QDateTime::currentMSecsSinceEpoch() / 260.0)) * nearCamera;
        RiderLook look;
        look.ghost = true;
        look.shape = m_yourShape;
        look.jersey = glow;
        RiderMarks marks;
        if (course.onWater()) {
            constexpr double kStrokesPerMin = 24.0;
            if (moving)
                ghost.pedalPhase = std::fmod(ghost.pedalPhase + kStrokesPerMin / 60.0 * 2.0 * M_PI * pedalStepSec, 2.0 * M_PI);
            look.pedalPhase = ghost.pedalPhase;
            look.effort = moving ? 0.55 : 0.0;
            marks = buildBoat(m_gpuRidersSeeThrough, ground, forward, right, look, moving ? kStrokesPerMin : 0.0, speedMps, shimmer,
                              pxPerM > 25.0, nullptr);
        } else {
            constexpr double kPedalRpm = 88.0;
            ghost.pedalPhase = std::fmod(ghost.pedalPhase - kPedalRpm / 60.0 * 2.0 * M_PI * pedalStepSec, 2.0 * M_PI);
            look.pedalPhase = moving ? ghost.pedalPhase : 0.0;
            look.pose = course.gradeAt(distance) >= 0.08 ? Pose::Climbing : Pose::Seated;
            look.climbShare = look.pose == Pose::Climbing ? 1.0 : 0.0;
            marks = buildRider(m_gpuRidersSeeThrough, ground, forward, right, QVector3D(0, 1, 0), look, shimmer, pxPerM > 25.0);
            backPanel(marks, pxPerM, nearCamera, label, QColor(20, 26, 42), ink, true);
        }
    };
    drawGhost(m_climbGhost, m_race->ghostDistanceM(), m_race->ghostDistanceM(1.0), climbLane, RaceColours::kGhost,
              RaceColours::kGhost, tr("PR"));
    drawGhost(m_rideGhost, m_race->rideGhostDistanceM(), m_race->rideGhostDistanceM(1.0), rideLane,
              RaceColours::kRideGhostGlow, RaceColours::kRideGhost, tr("TT"));
    m_draftFeet = yourFeet;
    m_draftPxPerM = yourPxPerM;
}

// In the middle of the view: what is being got ready, how far it is, and a bar.
void RaceView::paintLoadingCard(QPainter &painter, const QRectF &area) const
{
    const bool onWater = m_race->course().onWater();
    QFont noteFont = font();
    noteFont.setPixelSize(std::clamp(static_cast<int>(area.height() / 34.0), 13, 18));
    painter.setFont(noteFont);
    const QFontMetricsF metrics(noteFont);
    // As wide as the longest line, so the card keeps its size from line to line.
    double lineWidth = 0.0;
    for (const QString &line : loadingLines(onWater))
        lineWidth = std::max(lineWidth, metrics.horizontalAdvance(line));
    constexpr double kMarginPx = 20.0;
    constexpr double kBarPx = 6.0;
    const double percentWidth = metrics.horizontalAdvance(tr("%1 %").arg(100));
    const QSizeF cardSize(lineWidth + 24.0 + percentWidth + 2.0 * kMarginPx, metrics.height() + kBarPx + 12.0 + 2.0 * 16.0);
    const QRectF card(area.center() - QPointF(cardSize.width() / 2.0, cardSize.height() / 2.0), cardSize);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0x1f, 0x22, 0x28, 215));
    painter.drawRoundedRect(card, 10, 10);
    const QRectF text(card.left() + kMarginPx, card.top() + 16.0, card.width() - 2.0 * kMarginPx, metrics.height());
    const QRectF bar(text.left(), text.bottom() + 12.0, text.width(), kBarPx);
    const double share = std::clamp(m_shownLoadedPercent / 100.0, 0.0, 1.0);
    painter.setBrush(QColor(255, 255, 255, 50));
    painter.drawRoundedRect(bar, kBarPx / 2.0, kBarPx / 2.0);
    painter.setBrush(kDraft);
    painter.drawRoundedRect(QRectF(bar.left(), bar.top(), std::max(kBarPx, bar.width() * share), kBarPx), kBarPx / 2.0, kBarPx / 2.0);
    painter.setPen(QColor(0xf0, 0xf0, 0xf0));
    painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, loadingLine(onWater, m_firstLoadingLine, m_loadingClock.elapsed()));
    painter.drawText(text, Qt::AlignRight | Qt::AlignVCenter, tr("%1 %").arg(static_cast<int>(share * 100.0)));
}

// What lies over the GPU's road view: the draft readout under your wheel and
// the course overview. Without a graphics card the course is not drawn.
void RaceView::paintRoad(QPainter &painter, const QRectF &area) const
{
    painter.save();
    painter.setClipRect(area);
    if (!m_gpuView) {
        painter.fillRect(area, kGroundHaze.darker(260));
        QFont noteFont = font();
        noteFont.setPixelSize(std::clamp(static_cast<int>(area.height() / 26.0), 13, 22));
        painter.setFont(noteFont);
        painter.setPen(QColor(0xe8, 0xe8, 0xe8));
        // Clear of the cards down the left and along the top.
        painter.drawText(area.adjusted(300, area.height() * 0.68, -40, -20), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
                         tr("Courses need a graphics card. Ride your workout with the graph instead."));
    }
    if (m_gpuView && m_courseLoading) {
        if (!m_sceneLoading)   // the scene warms up behind, at the start line: you join further on
            painter.fillRect(area, kGroundHaze);
        paintLoadingCard(painter, area);
        painter.restore();
        paintCardCached(painter, m_overviewCard, overviewCardRect(area), [&](QPainter &card) {
            paintOverview(card, area);
            paintProgressPanel(card, area);
        });
        return;
    }
    const RaceSimulation::Rider &you = m_race->riders().constFirst();
    const double yourPxPerM = m_draftPxPerM;
    const bool drafting = draftState() == DraftState::Drafting;
    // The power you save, under your wheel while drafting.
    if (drafting) {
        m_shownSaving = m_shownSaving <= 0.0 ? you.powerSaving : m_shownSaving + (you.powerSaving - m_shownSaving) * 0.1;
        if (const int savedPercent = qRound(m_shownSaving * 100); savedPercent > 0 && m_gpuView && m_draftFeet.has_value()) {
            // The road view lies under the whole of \a area, its corner at area's.
            const QPointF feet = m_draftFeet.value() + area.topLeft();
            QFont tagFont = font();
            tagFont.setBold(true);
            painter.setFont(tagFont);
            const QString label = tr("-%1 %").arg(savedPercent);
            const double width = QFontMetricsF(tagFont).horizontalAdvance(label) + 14;
            const QRectF tag(feet.x() - width / 2, feet.y() + 0.25 * yourPxPerM + 6, width, 20);
            painter.setPen(Qt::NoPen);
            painter.setBrush(kDraft);
            painter.drawRoundedRect(tag, 4, 4);
            painter.setPen(Qt::black);
            painter.drawText(tag, Qt::AlignCenter, label);
        }
    } else {
        m_shownSaving = 0.0;
    }
    painter.restore();
    paintCardCached(painter, m_overviewCard, overviewCardRect(area), [&](QPainter &card) {
        paintOverview(card, area);
        paintProgressPanel(card, area);
    });
}

QVector<QVector3D> RaceView::fanFeet() const
{
    QVector<QVector3D> feet;
    for (const FanSpot &spot : std::as_const(m_fanSpots))
        if (spot.there)
            feet.append(QVector3D(spot.feet.x(), -spot.feet.z(), spot.feet.y() / static_cast<float>(kElevationScale)));
    return feet;
}
