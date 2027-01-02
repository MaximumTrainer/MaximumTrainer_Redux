#ifndef RACEVIEW_H
#define RACEVIEW_H

#include "rockfaces.h"
#include "speechbubble.h"
#include "gearshifts.h"
#include "coursesound.h"
#include "racecamera.h"
#include "ridershape.h"

#include <QDateTime>
#include <QColor>
#include <QElapsedTimer>
#include <QTimer>
#include <QHash>
#include <QImage>
#include <QRegion>
#include <QMatrix4x4>
#include <QVector3D>
#include <QPointF>
#include <QRandomGenerator>
#include <QStringList>
#include <QVector>
#include <QPixmap>
#include <QWidget>

#include <atomic>
#include <memory>
#include <optional>
#include <functional>
#include <QVector4D>
#include <array>

#include "intervalsummary.h"
#include "climbsplits.h"

class CourseRecords;
class Workout;
class RaceSimulation;

/// The race screen: progress bar, the road in 3D from a camera behind you with
/// every rider on it, the standings, and the whole course coloured by
/// gradient with what is coming next. Drawn natively; it only reads the
/// simulation, so call update() after each race step.
class RaceView : public QWidget
{
    Q_OBJECT

public:
    explicit RaceView(const RaceSimulation *race, QWidget *parent = nullptr);

    // The standings: the leaders, then the riders around you, kStandingsAround
    // either side, as far as the view's height allows.
    static constexpr int kStandingsHead = 5;
    static constexpr int kStandingsAround = 5;
    static constexpr int kMostStandingsRows = kStandingsHead + 2 * kStandingsAround + 1 + 2;
    // The places shown, from 0; -1 then a count stands for a "... n more" row.
    static QVector<int> standingsPlaces(int riders, int yourPlace, int rowsThatFit);
    /// From a row's left edge to its name: past the widest place number of a field of \a riders.
    static double standingsNameOffsetPx(const QFont &rowFont, int riders);
    ~RaceView() override;
    /// While the course's 3D world is being built: how far it is, over the road view.
    void setCourseLoading(bool loading);
    /// Joining a ride under way: the loading card stays until you are beside the others.
    void setJoining(bool joining);
    /// Loaded, and the first pictures drawn: those can take seconds.
    bool readyToJoin() const;
    /// How much of the world is built, 0 to 100, as the steps of building it
    /// report from their threads. Never goes back during a load.
    void noteLoaded(int percent) const;
    // Each step's share is about its share of the time, averaged over the courses.
    static constexpr int kLoadedGroundPercent = 25;
    static constexpr int kLoadedWoodsPercent = 42;
    static constexpr int kLoadedPropsPercent = 50;
    static constexpr int kLoadedGrassPercent = 80;
    static constexpr int kLoadedScenePercent = 85;   // the rest: handing it to the graphics card
    int loadedPercent() const { return m_loadedPercent.load(std::memory_order_relaxed); }
    /// What the loading card says \a elapsedMs into a load: a new line every
    /// two seconds, from line \a first on.
    static QString loadingLine(bool onWater, int first, qint64 elapsedMs);
    static QStringList loadingLines(bool onWater);
    bool courseLoading() const { return m_courseLoading; }
    const RaceSimulation *race() const { return m_race; }

    QSize sizeHint() const override { return {960, 520}; }

    /// Your FTP over your weight. A rider at 1.5 times their own FTP (a bot's:
    /// its steady W/kg) is sprinting: the W/kg turns red and the rider gets out of the saddle and sprints.
    void setFtpWattsPerKg(double wattsPerKg);
    /// Fair, grey, rain or random, as on the Courses page; switched live.
    void setWeatherChoice(const QString &choice) { m_weatherChoice = choice; }
    /// Ride at this hour (0-24) instead of the time it is.
    void setHour(double hour) { m_hour = hour; }
    /// Your first name, painted on the road up the climbs ("ALLEZ MAX").
    void setRiderName(const QString &name) { m_riderName = name.trimmed().toUpper(); }

    /// The virtual gear, drawn top left of the map with ▼/▲ buttons.
    void setGear(int gear, int gearCount, bool visible);
    bool gearShown() const { return m_gearVisible; }
    /// Shows \a strip (the sensor connection chips) at the top of the map, right
    /// of the progress panel. The view takes ownership.
    void setTopStrip(QWidget *strip);
    /// A shift up (\a direction > 0) or down, once setGear() has the new gear: your
    /// hand on the lever, the gear beside it, and the ▲ or ▼ button lit, drawn at once.
    void flashShift(int direction);
    /// Light the watts lock's - (\a direction -1) or + (1) for a moment.
    void flashWattsLock(int direction);
    /// Simulated rides only: the course runs \a factor times as fast (1 = real time).
    void setTimeWarp(int factor) { m_timeWarp = factor; update(); }
    /// A prompt over the map (how to start or resume); empty hides it.
    void setMessage(const QString &message);
    QString message() const { return m_message; }
    /// What there is to hear where you are, while you ride.
    CourseSound::Scene soundScene() const;
    /// Cadence and heart rate for the card (power comes from the race). 0 = none.
    void setLiveMetrics(int cadenceRpm, int heartRateBpm);
    /// A reading came in from the cadence sensor (even an unchanged one).
    void noteCadenceReading();
    /// Your FTP and power-zone upper bounds (% of FTP, see PowerZones).
    void setZones(int ftpWatts, const QVector<int> &zoneBoundsPct);
    /// Count \a seconds of riding in the zone your power is in now.
    void addRideTime(double seconds);
    const QVector<double> &secondsInZone() const { return m_zoneSeconds; }

    /// Your draft, as the ring under your wheels shows it.
    enum class DraftState { None, Drafting };
    DraftState draftState() const;
    /// The saving the dashboard shows, eased while you sit on a wheel.
    double shownDraftSaving() const { return m_dashSaving; }
    /// The standings order as last drawn.
    const QVector<int> &displayOrder() const { return m_displayOrder; }

    /// \a current lane offset after \a stepSec of drifting towards \a target:
    /// eased, and never faster than about a lane a second.
    static double glideLane(double current, double target, double stepSec);

    /// Your bests on this course, for the climb card. Not owned.
    void setCourseRecords(const CourseRecords *records) { m_records = records; }
    /// A workout ridden on the road: the road never ends (the lap and the
    /// distance, the profile of the lap you are on, no finish), and the power
    /// shows the workout's target.
    void setWorkoutMode(bool workoutMode) { m_workoutMode = workoutMode; update(); }
    bool workoutMode() const { return m_workoutMode; }
    /// A free ride on a road without a finish: laid out as a workout without its card, with a race's crowd.
    void setOpenRide() { m_openRide = true; setWorkoutMode(true); }
    /// The race moved on to its endless road (RaceSimulation::rideOn): no
    /// finish, no standings, the profile follows you.
    void rideOn();
    /// The workout's power target (ERG); 0 for none.
    void setTargetWatts(int watts) { m_targetWatts = watts; }
    /// The watts lock on the power: offered (a course ride with trainer
    /// control), on (the trainer holds \a watts) or off (it follows the road).
    void setWattsLock(bool offered, bool on, int watts);
    bool wattsLockOn() const { return m_wattsLockOn; }
    /// The metric card in the top middle, as last drawn (empty before).
    QRectF metricCardRect() const { return m_metricCard; }
    /// Where the lock and its - / + buttons are drawn, empty when not shown.
    QRectF wattsLockRect() const { return m_wattsLockRect; }
    QRectF wattsLockMinusRect() const { return m_wattsLockMinusRect; }
    QRectF wattsLockPlusRect() const { return m_wattsLockPlusRect; }

    /// A workout on the course: the card under the map.
    struct WorkoutCard {
        int interval = 0;          ///< 1-based
        int intervalCount = 0;
        QString zoneLabel;         ///< "Z4 Threshold"
        int zone = -1;
        int targetWatts = 0;
        int targetPctFtp = 0;
        int secondsLeft = 0;       ///< in the interval
        QString next;              ///< "Next 3:00 @ 55 %"; empty on the last interval
        double progress = 0.0;     ///< 0..1 through the workout
        int elapsedSec = 0;
        int totalSec = 0;
        bool canSkip = false;      ///< a button skips to the next interval
        int difficultyPct = 0;     ///< the whole workout made harder (+) or easier (-)
    };
    void setWorkoutCard(const WorkoutCard &card) { m_workoutCard = card; }
    const WorkoutCard &workoutCard() const { return m_workoutCard; }
    bool showsWorkoutCard() const { return m_workoutMode && m_workout != nullptr; }
    /// The workout drawn on the card (zone blocks, as in the workout list).
    void setWorkoutProfile(const Workout &workout);
    /// A message in large white type over the road for \a seconds.
    void showCue(const QString &message, int seconds);
    const QString &cue() const { return m_cue; }
    /// How the interval that just ended went, under the metric card.
    void showIntervalSummary(const IntervalSummary &summary);
    const IntervalSummary &intervalSummary() const { return m_intervalSummary; }
    /// Where it is drawn, empty when not shown.
    QRectF intervalSummaryRect() const { return m_intervalSummaryRect; }
    /// A warning low over the road for \a seconds (a sensor's battery).
    void showNotice(const QString &notice, int seconds);
    const QString &notice() const { return m_notice; }
    /// A group ride: everyone's power against their target, in place of the standings.
    struct GroupCard {
        struct Row {
            QString name;
            QString numbers;   ///< "2.9 W/kg", or why there are none
            QString gap;       ///< "+120 m" up the road, when each rides at their own pace; "24 min" ridden in today's ride
            QColor colour;     ///< on or off their target
            bool isYou = false;
            bool dimmed = false;
            QString flag = {};   ///< a country's code
            bool onWorkout = false;   ///< a small graph after the name
        };
        bool shown = false;
        QString code;          ///< the room's; a click copies it
        QString status;
        QString pace;          ///< kept together: who the group follows, in place of the draft
        QVector<Row> rows;
    };
    void setGroupCard(const GroupCard &card) { m_groupCard = card; }
    const GroupCard &groupCard() const { return m_groupCard; }
    /// A message under the group card for a while; \a name empty: a note.
    void addGroupMessage(const QString &name, const QString &text);
    struct GroupMessage {
        QString name;
        QString text;
        qint64 shownMs = 0;
        qint64 untilMs = 0;
    };
    /// Rider \a rider says \a text: in a cloud over their head while they are in sight ahead.
    void say(int rider, const QString &text);
    /// Rider \a rider, you being 0, puts an arm up.
    void gesture(int rider, RacePose::Gesture gesture);
    RacePose::Gesture lastGesture(int rider) const { return m_gestures.value(rider).gesture; }
    /// A country's code by rider, for the name over their head.
    void setRiderFlags(const QHash<int, QString> &flags) { m_riderFlags = flags; }
    /// Where that cloud is now; empty when it is not shown.
    QRectF speechRect(int rider) const;
    /// Seconds to a group's start, on the start banner; 0: GO!, none: START.
    void setStartCountdown(std::optional<int> seconds) { m_startCountdownSec = seconds; }
    std::optional<int> startCountdown() const { return m_startCountdownSec; }
    const QVector<GroupMessage> &groupMessages() const { return m_groupMessages; }
    /// The messages' clock, for a video stepped frame by frame.
    /// The world's own time, in seconds: what the wind, the animals and the crowd move by.
    double sceneSec() const
    {
        if (m_previewSceneSec)
            return *m_previewSceneSec;
        if (!m_sceneClock.isValid())
            m_sceneClock.start();
        return static_cast<double>(m_sceneClock.elapsed()) / 1000.0;
    }
    /// A video is drawn slower than it plays: its frames say what time it is.
    void setSceneClockForPreview(double nowSec) { m_previewSceneSec = nowSec; }
    void setMessageClockForPreview(qint64 nowMs) { m_previewMessageMs = nowMs; }
    QRectF groupCodeRect() const { return m_groupCodeRect; }
    QRectF workoutCardToggleRect() const { return m_workoutCardToggleRect; }
    QRectF workoutCardSkipRect() const { return m_workoutCardSkipRect; }
    QRectF workoutCardEasierRect() const { return m_workoutCardEasierRect; }
    QRectF workoutCardHarderRect() const { return m_workoutCardHarderRect; }
    bool workoutCardHidden() const { return m_workoutCardHidden; }
    /// The workout is over (you ride on): no card, message or cue.
    void clearWorkout();

    /// The window's top bar, drawn over the course: start / pause and what you
    /// ride at the top left, the window and music buttons top right (dimmed
    /// until the mouse moves). The dialog hides its own bar meanwhile.
    struct TopBar {
        enum class Start { Hidden, Start, Pause, Resume, FinishExit };
        Start start = Start::Start;
        QString startText;
        QString title;        ///< the workout; empty on a course ride (the map card names it)
        QString rideTime;     ///< beside the title when no workout card shows it
        bool radioPlaying = false;
    };
    static constexpr qint64 kTopBarFlashMs = 350;
    enum class TopBarButton { Start, RadioPrevious, RadioPlayPause, RadioNext, Config, Camera, Expand, Exit };
    /// Light a top bar button green for a moment: it was pressed.
    void flashTopBarButton(TopBarButton button);
    bool topBarFlashing(TopBarButton button) const
    {
        return QDateTime::currentMSecsSinceEpoch() - m_topBarFlashAtMs.at(static_cast<std::size_t>(button)) < kTopBarFlashMs;
    }
    enum class CardButton { Easier, Harder, Next };
    /// Light a workout card button green for a moment, whatever pressed it
    /// (mouse, keys or a Zwift Click).
    void flashCardButton(CardButton button);
    bool cardButtonFlashing(CardButton button) const
    {
        return QDateTime::currentMSecsSinceEpoch() - m_cardFlashAtMs.at(static_cast<std::size_t>(button)) < kTopBarFlashMs;
    }
    void setTopBar(const TopBar &bar) { m_topBar = bar; }
    const TopBar &topBar() const { return m_topBar; }
    void setTopBarShown(bool shown);
    /// Where you watch the course from; kept for the next ride.
    RaceCamera::View camera() const { return m_camera; }
    void nextCamera();
    static QString cameraName(RaceCamera::View view);
    bool topBarShown() const { return m_topBarShown; }
    /// The radio's status (station, or "Connecting to ..."; may hold HTML):
    /// shown under the music buttons.
    void setRadioStatus(const QString &status);
    const QString &radioStatus() const { return m_radioStatus; }
    /// Where \a button was drawn last (empty when not drawn).
    QRectF topBarButtonRect(TopBarButton button) const { return m_topBarRects.at(static_cast<std::size_t>(button)); }
    void setWorkoutCardHidden(bool hidden);
    /// You topped \a climbName in \a seconds; \a previousBest is what your
    /// best was before (none: the first time up). Shown under the map for a while.
    void showClimbResult(const QString &climbName, double seconds, std::optional<double> previousBest);
    /// The finish card compares your time with \a previousBest (none: your first ride here).
    void setFinishBest(std::optional<double> previousBest);

    /// "1:05:09" / "4:05".
    static QString clockText(double seconds);
    /// "+0:12" (behind), "−0:12" (ahead).
    static QString gapText(double seconds);

    /// Recent paint cost per frame, smoothed over about a second.
    double recentPaintMs() const { return m_recentPaintMs; }

    /// What the graphics card needs to draw the course for one frame.
    struct GpuVertex {
        float x, y, z;   // world metres from you: x east, y up, z south
        quint32 rgba;    // bytes r, g, b, a in memory
    };
    // A face of a near fan that may take an ink line, which depends on where
    // the eye is: kept with the cached body so only the line is redone.
    struct FanInkFace {
        QVector3D a, b, c, inside, normal;
        quint32 dark;
        float share;   // of the ink's width (thinner round the head)
    };
    struct NearFan {
        QVector<GpuVertex> vertices;
        QVector<FanInkFace> ink;
    };
    struct GpuFrame {
        QMatrix4x4 view;
        QPointF originMap;          // your map point
        QPointF eyeMap;             // the camera's
        double originElevationM = 0.0;
        double fovDeg = 60.0;       // the camera's, up and down
        double nearestM = 1.0;      // how close to its lens the road comes
        bool firstPerson = false;
        double horizonShare = 0.5;  // where the level horizon is, down the road view (0..1)
        QColor skyTop;
        QColor skyHorizon;
        QColor tint = Qt::white;    // the whole view is multiplied by it
        QVector3D toSun;
        QVector3D toonSun;   // where the toon light comes from (toonSunFor())
        bool sunUp = false;
        double sunShadowShare = 0.0;   // how strong the sun's cast shadows are: 0 under 1 degree up, 1 over 8
        QColor sunColour;
        double golden = 0.0;        // the golden hour: warm sun, cool shade (0..1)
        double night = 0.0;         // windows and street lamps lit (0..1)
        // Clouds, in degrees round the sky: each one's box (azimuth,
        // elevation, half width, half height), then six ellipses (offsets
        // and radii), the shade under it first.
        static constexpr std::size_t kClouds = 18;
        QColor cloudTop;
        QColor cloudUnder;
        QVector4D weather;          // the road wet (x), rain falling (y), morning mist (z), a grey sky (w), 0..1
        double windStrength = 1.0;  // how hard the wind blows (0..1): grass, trees and the water's foam
        std::array<QVector4D, kClouds> clouds{};
        std::array<QVector4D, kClouds * 6> puffs{};
        QVector<GpuVertex> road;    // triangles
    };
    /// A tree for the graphics card: where it stands (map metres, the
    /// ground's real height) and which picture.
    struct GpuTree {
        float eastM, northM, elevationM, heightM;
        float picture;
        // The ground round its foot: its rise a metre east and north, and how
        // nearly it lies in that plane (1 flat or an even slope, 0 a crest).
        float riseEast = 0.0f, riseNorth = 0.0f, even = 1.0f;
    };
    /// Every tree along the course, worked out once.
    const QVector<GpuTree> &gpuTrees() const;
    /// A corner of a building's wall or roof for the graphics card; the
    /// windows are drawn by the shader from the wall's own coordinates.
    struct GpuBuildingVertex {
        float eastM, northM, baseM;
        quint32 rgba;
        float alongM, upM, wallM, windows;   // windows across the wall: 0 a band of glass, -1 none (a roof)
        float floors, roofSlopeM, cornice, wallHeightM;
        quint32 shutterRgba;                 // 0: no shutters
        quint32 normalRgba;                  // the face's normal (world axes), each byte -1..1 as 0..255; in alpha a wall's door step (building.vert)
        bool operator==(const GpuBuildingVertex &) const = default;
    };
    /// Every building on the course as triangles, worked out once.
    const QVector<GpuBuildingVertex> &gpuBuildings() const;
    /// A corner of a solid landmark for the graphics card: on the map, at the
    /// ground's real height, some metres up from it; its normal in world axes.
    struct GpuShapeVertex {
        float eastM, northM, baseM, upM;
        float nx, ny, nz;
        quint32 rgba;
    };
    /// Every landmark along the course, as solid shapes facing the road, worked out once.
    const QVector<GpuShapeVertex> &gpuLandmarks() const;
    /// The rock the road is cut into, and round its tunnels' mouths.
    const RockFaces &gpuRock() const;
    void hangBunting(double roadM) const;
    void setRacecourseAndMill() const;
    void layTrail() const;
    /// How far round the lap a horse carriage is now.
    double carriageAtM(int carriage) const;
    /// Where a rider \a lateralM right of the middle is drawn: further left while passing a horse carriage.
    double pastCarriages(double distanceM, double lateralM) const;
    bool onTrail(const QPointF &map, double clearM) const;
    /// A flat panel with a picture on its front (a sign, a banner's cloth) for this frame.
    struct GpuPanel {
        std::array<QVector3D, 4> corners;   // world: bottom left, bottom right, top right, top left, seen from the front
        QString key;                        // the same picture, the same key
        QSizeF sizeM;
        std::function<void(QPainter &, const QRectF &)> paintFace;
        bool casts = true;   // a sign or banner casts a shadow; a name tag, a bib or a word on the road does not
        float opacity = 1.0f;   // below 1 on a rider you see through
    };
    /// The middle of the road as drawn (smoothed through bends), metres east and north of the start.
    QPointF drawnRoadAt(double raceDistanceM) const { return project(raceDistanceM); }
    /// The panels built by buildGpuScene.
    const QVector<GpuPanel> &gpuPanels() const { return m_gpuPanels; }
    /// A marker post (kind 0) or a street lamp (kind 1) for the graphics card.
    struct GpuProp {
        float eastM, northM, elevationM, kind;
        float riseM = 0.0f;   // up a metre along its own length: a fence follows the ground
    };
    /// Every post and lamp along the course, worked out with the trees.
    const QVector<GpuProp> &gpuProps() const;
    /// Where the skiers are on their trail now, as props; none on a course without one.
    QVector<GpuProp> trailPartiesNow() const;
    const QVector<QPointF> &trail() const { return m_trail; }
    /// Where those parties go: the trail, or all round the drive.
    QVector<QPointF> trailPartyPath() const;
    int trailPartyKind() const { return m_trailPartyKind; }   // of GpuShapes::prop()
    /// A tuft of grass beside the road: where it stands, how tall, its colour.
    /// The way the wind blows over the course (map east, north) and how far
    /// it carries a falling leaf (leaf.vert).
    static constexpr double kWindEast = 0.8486;
    static constexpr double kWindNorth = 0.5291;
    static constexpr double kLeafDriftM = 4.5;
    struct GpuGrass {
        float eastM, northM, elevationM, heightM;
        quint32 rgba;
    };
    /// Every tuft along the course (one lap of a loop), in order along the
    /// road, worked out with the trees.
    const QVector<GpuGrass> &gpuGrass() const;
    /// Butterflies' homes among the flower drifts (a GpuGrass each: heightM
    /// holds its own seed, rgba its wings' colour).
    const QVector<GpuGrass> &gpuButterflies() const;
    /// Birds on the verge, startled up as you come by (a GpuGrass each:
    /// heightM holds its own seed).
    const QVector<GpuGrass> &gpuGroundBirds() const;
    /// Leaves falling in the woods by the road and petals lifted off the
    /// flower drifts (a GpuGrass each: heightM the crown's height for a leaf,
    /// below 0 for a petal; rgba its colour).
    const QVector<GpuGrass> &gpuLeaves() const;
    /// Cows, sheep and goats out in the fields (a GpuGrass each: heightM the
    /// species, 0 cow, 1 sheep, 2 goat, plus its own seed as the fraction;
    /// rgba its coat, alpha below 255 patched black and white).
    /// A grazing animal: its spot, the ground's height and slope there (rise
    /// a metre east and north, so it keeps its feet on it as it wanders),
    /// species + its own seed, and its coat.
    struct GpuAnimal {
        float eastM, northM, elevationM, kind;
        quint32 rgba;
        float slopeEast, slopeNorth;
    };
    const QVector<GpuAnimal> &gpuAnimals() const;
    /// Where the roadside fans placed so far stand: map metres east, north, and their feet's elevation (metres).
    QVector<QVector3D> fanFeet() const;
    QPointF project(double raceDistanceM) const;   // metres east/north of the start
    void hearAnimals(CourseSound::Scene &scene, double distance) const;
    QPointF projectExact(double raceDistanceM) const;   // the same, worked out rather than read from the table
    /// How wide the verge on \a side (-1 left, 1 right) may be at \a distanceM
    /// before it would reach over another stretch of the road.
    double vergeRoomM(double distanceM, int side) const;
    /// How far out from the road's middle its verge is drawn on \a side at
    /// \a distanceM: its room, pulled in round a bend's inside as the road's
    /// frames pull it in (no verge at all: the road's half width).
    double drawnVergeReachM(double distanceM, int side) const;
    /// The narrowest it may be anywhere from \a fromM to \a toM.
    double vergeRoomM(double fromM, double toM, int side) const;
    /// Whether the edge line on \a side anywhere from \a fromM to \a toM would
    /// lie on another stretch's asphalt (a junction), where it is left out.
    /// \a drawnFromM to \a drawnToM: only a stretch that is there to see.
    bool edgeLineOnOtherRoad(double fromM, double toM, int side, double drawnFromM = -1e12, double drawnToM = 1e12) const;
    /// How far along the road you are (from the start line; behind it on the grid).
    double yourDistanceM() const;
    /// The tufts beside the road from \a fromM to \a toM along it, as
    /// (first, count) runs of gpuGrass(): two where a loop's lap wraps.
    QVector<QPair<quint32, quint32>> gpuGrassRuns(double fromM, double toM) const;
    /// Builds the riders, their shadows, numbers and name tags, the signs
    /// and the banners for the view's camera now (\a areaPx: the road view's size).
    void buildGpuScene(const QSizeF &areaPx) const;
    /// The riders as solid shapes, built by buildGpuScene: their shadows
    /// first (gpuShadows), your own body when you look out from it (it casts
    /// its shadow but is not drawn), then the riders, the see-through ones last.
    QVector<GpuVertex> gpuRiders() const { return m_gpuShadows + m_gpuUnseenBody + m_gpuRiders + m_gpuRidersSeeThrough; }
    /// gpuRiders() in its four parts, in that order, without joining them.
    std::array<const QVector<GpuVertex> *, 4> gpuRiderParts() const
    {
        return {&m_gpuShadows, &m_gpuUnseenBody, &m_gpuRiders, &m_gpuRidersSeeThrough};
    }
    const QVector<GpuVertex> &gpuUnseenBody() const { return m_gpuUnseenBody; }
    /// The riders' shadows on the road, as triangles: overlapping, they darken it once.
    const QVector<GpuVertex> &gpuShadows() const { return m_gpuShadows; }
    /// How many of gpuRiders() after the shadows cast a shadow: the solid
    /// riders and fans, then the see-through riders behind you (not your ghost).
    qsizetype gpuCasterVertices() const { return m_gpuUnseenBody.size() + m_gpuRiders.size() + m_gpuSeeThroughCasters; }
    /// Moves the camera on to now. \a areaPx: the road view's size.
    GpuFrame gpuFrame(const QSizeF &areaPx) const;
    /// The course is drawn on the graphics card (never with MT_COURSE_GPU=0,
    /// a build without QRhi, or a card that cannot draw it).
    bool drawsOnGpu() const { return m_gpuView != nullptr; }
    /// Puts the course on the graphics card now. Call it before the window
    /// opens: a GPU view added to a window already on screen makes Qt
    /// rebuild that window, and its screen then kept the first frame.
    void prepareGpu();
    /// Makes \a window open ready to show a GPU course view later (call it
    /// before it is first shown): Qt composites a window on the graphics card
    /// only if a GPU widget is in it when it opens.
    static void prepareWindowForGpu(QWidget *window);
    /// Draws the next frame: the cards and, on the graphics card, the road.
    void nextFrame();
    /// Whether a shown course view will try the graphics card.
    static bool gpuWanted();
    /// The road is drawn in 3D (else a note says to ride with the graph).
    bool drawsRoad() const;
    /// Why the road is not drawn ("" when it is).
    QString roadUnavailableReason() const;
    /// Tests run without a graphics card: treat the road as drawn.
    static void assumeRoadDrawnForTesting(bool drawn);
    /// Stops drawing the course for good (no graphics card, or only a software one).
    void leaveGpu(const QString &why);
    /// The GPU view's last frame: CPU time to record it, GPU time to draw it (0 when unknown).
    double gpuRecordMs() const;
    double gpuSceneMs() const;
    double gpuHandOverMs() const;
    /// Frames the GPU view has drawn so far.
    quint64 gpuFrames() const;
    double gpuDrawMs() const;

signals:
    void groupCodeClicked();
    void gearUpClicked();
    void gearDownClicked();
    void wattsLockClicked();
    /// The locked target moved by \a deltaWatts (- / + pressed, or held).
    void wattsLockNudged(int deltaWatts);
    void topBarClicked(RaceView::TopBarButton button);
    void workoutSkipClicked();
    void workoutEasierClicked();
    void workoutHarderClicked();
    /// The graphics card could not draw the road after all, and why.
    void roadUnavailable(const QString &why);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private:
    friend class RaceOverlay;
    struct CameraPose {
        QPointF origin;              // your map point
        double originElevation = 0.0;
        QVector3D eye;               // world metres from you
        QVector3D target;
        double fovDeg = 60.0;        // up and down: widens with your speed
        double seesBehindM = 0.0;    // how far back down the road from you it may look
        bool behindYou = true;       // the riding view, or another camera
        double nearestM = 1.0;       // how close to the lens the road comes
        bool firstPerson = false;    // from your eyes: your hands and the bars in view, never your body
    };
    /// Turns the camera smoothly towards where the road goes and returns where it is.
    CameraPose moveCamera() const;
    /// \a behind, the view from behind you, moved to \a view.
    CameraPose cameraFrom(RaceCamera::View view, const CameraPose &behind, double raceSec) const;
    /// The road view, left of the standings and above the profile.
    QRectF mapRect() const;
    QWidget *m_gpuView = nullptr;
    bool m_gpuFailed = false;
    mutable QVector<GpuTree> m_gpuTrees;
    mutable bool m_gpuTreesBuilt = false;
    mutable QVector<GpuProp> m_gpuProps;
    mutable QVector<QPointF> m_trail;   // a loop, closed from its last point to its first
    mutable QRectF m_trailBox;
    mutable int m_trailPartyKind = 88;
    mutable bool m_carriages = false;   // horse carriages go round the course
    double m_trailStart = 0.14;   // how far round the first party sets off
    mutable QVector<GpuGrass> m_gpuGrass;
    mutable QVector<GpuGrass> m_gpuButterflies;
    mutable QVector<GpuGrass> m_gpuGroundBirds;
    mutable QVector<GpuGrass> m_gpuLeaves;
    mutable QVector<GpuAnimal> m_gpuAnimals;
    mutable QVector<float> m_vergeRoom;   // vergeRoomM's table: left and right, every 10 m
    void layVergesBackDown();   // a race's table, for the road there and back
    mutable QVector<float> m_edgeOnOtherRoad;   // edgeLineOnOtherRoad's, filled with it: where that stretch is along the road, kNoOtherRoad if none
    static constexpr float kNoOtherRoad = -1.0f;
    /// Calls \a visit with each table index (into m_vergeRoom, m_edgeOnOtherRoad) covering the stretch.
    template<typename Visit>
    void forVergeSamples(double fromM, double toM, int side, Visit visit) const;
    mutable QVector<quint32> m_grassBuckets;   // the first tuft of each kGrassBucketM along the road
    mutable double m_grassFromM = 0.0;
    mutable QVector<GpuVertex> m_gpuUnseenBody;
    mutable QVector<GpuVertex> m_gpuRiders;              // built by buildGpuScene
    // Each roadside fan's body (all but the arms), by fan and detail, in metres
    // from a fixed spot rather than from you, so it is built once.
    mutable QHash<qint64, QVector<GpuVertex>> m_fanBodies;
    mutable QHash<qint64, NearFan> m_fanNearBodies;
    mutable qint64 m_fanLight = -1;   // the light they were lit in (golden hour and toon sun, rounded)
    struct FanSpot {
        bool there = false;
        QVector3D feet;     // metres from the same fixed spot
        QVector3D facing;
        double along = 0.0;
    };
    mutable QHash<qint64, FanSpot> m_fanSpots;   // where each roadside fan stands, if anywhere
    mutable std::optional<QPointF> m_draftFeet;          // where your wheels are on the road view, for the draft readout
    mutable double m_draftPxPerM = 0.0;
    mutable QVector<GpuVertex> m_gpuRidersSeeThrough;
    mutable qsizetype m_gpuSeeThroughCasters = 0;   // the riders at its start, before the ghost
    mutable QVector<GpuVertex> m_gpuShadows;
    mutable QVector<GpuBuildingVertex> m_gpuBuildings;
    mutable QVector<GpuProp> m_windowBoxes;   // their riseM the petals' colour (prop.vert)
    mutable bool m_gpuBuildingsBuilt = false;
    mutable QVector<GpuShapeVertex> m_gpuLandmarks;
    mutable RockFaces m_rock;   // with m_gpuTrees
    mutable bool m_gpuLandmarksBuilt = false;
    mutable QVector<QPointF> m_landmarkRoadAhead;   // per landmark: the road's direction where it passes nearest
    mutable QVector<double> m_landmarkRoadAt;       // and how far along the course that is
    mutable QVector<QPointF> m_landmarkFront;      // the way each one drawn as a solid faces
    mutable QVector<double> m_landmarkRoomM;       // for a place's sign, from the road's edge to the nearest wall
    mutable QVector<double> m_drawnVergeReach;      // drawnVergeReachM every 2 m, left then right
    mutable QVector<GpuPanel> m_gpuPanels;          // built by buildGpuScene
    QWidget *m_overlay = nullptr;
    // The cards painted into an image the 3D view draws over the road, so the
    // window itself stays still (a widget over it would have the whole window
    // copied and sent to the card each frame). Two, to tell what changed.
    struct OverlayImage {
        QImage image;
        QRegion painted;   // where it is not clear
    };
    std::array<OverlayImage, 2> m_overlayImages;
    std::size_t m_overlayImageNext = 0;
    bool m_overlayOnGpu = false;
    bool overlayOnGpu() const;
    void paintOverlayToGpu();
    bool m_courseLoading = false;   // the card shows: the scene is loading, or you are joining
    bool m_sceneLoading = false;
    bool m_joining = false;
    quint64 m_framesWhenLoaded = 0;
    void showLoading(bool loading);
    QElapsedTimer m_loadingClock;
    mutable std::atomic<int> m_loadedPercent{0};
    double m_shownLoadedPercent = 0.0;   // glides after m_loadedPercent
    int m_firstLoadingLine = 0;
    const qint64 m_marketDay = QRandomGenerator::global()->bounded(1, 1000000);   // how busy the stalls are, another each ride
    void paintLoadingCard(QPainter &painter, const QRectF &area) const;
    // The world's own time (fans, clouds): it runs on before the start and in a pause, as the wind does.
    mutable QElapsedTimer m_sceneClock;
    std::optional<double> m_previewSceneSec;
    QTimer *m_loadingTicks = nullptr;
    void paintRoad(QPainter &painter, const QRectF &area) const;
    void paintOverview(QPainter &painter, const QRectF &mapArea) const;
    void paintProgressPanel(QPainter &painter, const QRectF &mapArea) const;
    QRectF progressPanelRect(const QRectF &mapArea) const;
    void updateDisplayOrder();
    void paintTopBar(QPainter &painter, const QRectF &mapArea) const;
    void paintGearButtons(QPainter &painter, const QPointF &centre) const;
    /// The grade shown where you ride (dashboard and profile alike): the
    /// road's over 40 m round you, so it reads steadily without lagging.
    double shownGrade(double distanceM) const;
    void paintShiftCallouts(QPainter &painter, const QRectF &mapArea) const;
    bool gearButtonLit(int direction) const;
    void paintTimeWarp(QPainter &painter, const QRectF &mapArea) const;
    /// Time in each zone ridden so far, as one bar (only zones ridden, by share).
    void paintZoneShareBar(QPainter &painter, const QRectF &bar) const;
    int currentZone() const;   // -1 without an FTP
    QRectF nowCardRect(const QRectF &mapArea) const;
    void paintNowPanel(QPainter &painter, const QRectF &mapArea) const;
    /// The now panel from its cached picture, drawn live while a button flashes.
    void paintNowPanelCached(QPainter &painter, const QRectF &mapArea) const;
    void easeDashSaving() const;
    void paintBoatGapLine(QPainter &painter, const QRectF &card) const;
    void paintStandings(QPainter &painter, const QRectF &area) const;
    QRectF standingsRect(const QRectF &mapArea) const;
    QRectF overviewCardRect(const QRectF &mapArea) const;
    /// A card kept as a picture and painted again at most every kCardRefreshMs.
    struct CardCache {
        QImage image;
        QRect outer;
        QElapsedTimer age;
        std::size_t key = 0;
    };
    /// Repainted at once when \a key changes, else every tenth of a second.
    void paintCardCached(QPainter &painter, CardCache &cache, const QRectF &area,
                         const std::function<void(QPainter &)> &paint, std::size_t key = 0) const;
    mutable CardCache m_standingsCard;
    mutable CardCache m_nowCard;
    mutable CardCache m_overviewCard;
    mutable CardCache m_climbCard;
    void paintProfile(QPainter &painter, const QRectF &area) const;
    void paintFinish(QPainter &painter, const QRectF &area) const;
    void paintMessage(QPainter &painter, const QRectF &area) const;
    void paintClimbCard(QPainter &painter, const QRectF &mapArea) const;
    /// The climb's kilometres, \a rows of them, under the climb card's time.
    void paintClimbSplits(QPainter &painter, const QRectF &table, int rows) const;
    void paintClimbFace(QPainter &painter, const QRectF &card) const;
    /// The workout card under the map (or its one-line pill when hidden); its
    /// bottom, for the climb card under it.
    double paintWorkoutCard(QPainter &painter, const QRectF &mapArea) const;
    QRectF workoutCardRect(const QRectF &mapArea) const;
    void paintCue(QPainter &painter, const QRectF &mapArea) const;
    void paintIntervalSummary(QPainter &painter, const QRectF &mapArea) const;
    void paintNotice(QPainter &painter, const QRectF &mapArea) const;
    QRectF overviewRect(const QRectF &mapArea) const;
    /// The elevation strip at the bottom of the course card.
    QRectF profileRect(const QRectF &mapArea) const;

    QPointF routeAt(double raceDistanceM) const;        // the course's own line, before smoothing
    /// The road as it is seen from \a fromM: past a point-to-point road's end
    /// (where a workout turns round) it goes on, rather than fold back on itself.
    struct StraightOn {
        QPointF ground;
        double elevationM = 0.0;
        bool onward = false;   // past the ridden road
    };
    StraightOn straightOn(double raceDistanceM, double fromM) const;
    /// Turning round at the road's end: where a rider at \a raceDistanceM is on
    /// the way, riding \a lateralM right of the middle before and after it.
    struct TurningRound {
        QPointF middle;         // of the road, beside the rider
        double elevationM = 0.0;
        QPointF ground;
        QPointF along;          // where the bike points
        double turnLeftPerM = 0.0;
        bool inTheTurn = false;
    };
    std::optional<TurningRound> turningRound(double raceDistanceM, double lateralM) const;
    void buildProjectTable();
    /// A town pavement along the road at \a distance on \a side (-1 left, 1 right).
    bool pavementBeside(double distance, int side) const;
    double pavementWidthBeside(double distance, int side) const;   // 0 where there is none
    bool townStretchBeside(qint64 stretch, int side) const;   // town and houses beside this 20 m stretch
    double townStretchRoomM(qint64 stretch, int side) const;  // < 0 out of town, else the pavement's width
    mutable QHash<qint64, double> m_pavementStretches;   // by 20 m stretch and side
    double gapM(int riderIndex) const;
    bool sprinting(int riderIndex) const;             // metres ahead of you (negative: behind)
    QPointF routePoint(double raceDistanceM, const QRectF &area, const QRectF &bounds, double margin = 28.0) const;
    QColor gradeColor(double grade) const;

    const RaceSimulation *m_race;
    RaceCamera::View m_camera = RaceCamera::View::Behind;
    mutable int m_roadsideShot = -1;       // TV's cut the roadside camera was set down for
    mutable double m_roadsideAtM = 0.0;
    mutable bool m_roadsideTooSlow = false;   // you would take too long to reach it: a side shot instead
    mutable RaceCamera::SideOfYou m_cameraSide;
    mutable double m_cameraYaw = 0.0;       // radians, east = 0; turns smoothly through bends
    mutable double m_cameraPitch = 0.0;
    mutable double m_cameraRaceSec = -1.0;  // race time the camera was last moved at
    mutable double m_cameraLateral = 0.0;   // metres right of the road's middle: your line, eased
    /// Your bike as last drawn, for the camera on it: the way it points, its lean, and
    /// how far its road is over the middle of it.
    struct YourBike {
        QVector3D forward, up;
        double overRoadM = 0.0;
        double lateralM = 0.0;
        // Where your posture puts your eyes, from seated on the hoods.
        double eyeAheadM = 0.0;
        double eyeUpM = 0.0;
        double eyeAcrossM = 0.0;
        double looksDownRad = 0.0;
    };
    mutable std::optional<YourBike> m_yourBike;
    mutable double m_cameraFovDeg = 60.0;   // widens with your speed, eased
    mutable double m_laneRaceSec = -1.0;    // race time the lanes were last moved at
    /// Race seconds since the last frame moved the riders across the road.
    double laneStepSec() const;
    mutable double m_yourPedalPhase = 0.0;   // radians, from your cadence
    mutable double m_pedalRaceSec = -1.0;
    mutable QVector<double> m_pedalPhases;   // radians, per rider without a cadence reading
    struct RiderMotion {
        double effort = 0.0;        // eased, RacePose::effortFor()
        double breath = 0.0;        // radians
        double wheelAngle = 0.0;    // radians
        double headTurn = 0.0;      // radians, to the right
        double cobbles = 0.0;       // eased on and off them, 0..1
        double tuckShare = 0.0;     // eased, 0..1
        double dropsShare = 0.0;
        double drinkSec = -1.0;     // into a drink; negative: not drinking
        double sinceDrinkSec = 0.0;
        bool tucked = false;
        bool drops = false;
    };
    mutable QVector<RiderMotion> m_riderMotions;
    mutable QVector<QVector<GpuVertex>> m_riderBodyRooms;   // the riders' bodies, their room kept from frame to frame
    mutable QVector<double> m_footDownShares;   // per rider, eased: stopped with a foot on the road
    mutable QVector<QPointF> m_poseShares;   // per rider, eased: x out of the saddle climbing, y sprinting
    mutable QVector<double> m_shownLateralM;   // per rider, eased: the race nudges them a few cm step to step
    mutable bool m_youStanding = false;      // out of the saddle at a low cadence
    // The lap's route projected flat once (x east, y north, in metres).
    QVector<QPointF> m_projected;
    QVector<QPointF> m_projectTable;   // project() every eighth of a metre from m_projectFromM
    double m_projectFromM = 0.0;
    QRectF m_projectedBounds;
    double m_ftpWattsPerKg = 0.0;
    QString m_riderName;
    /// A word painted on the road up a climb: where along it and across it, its size and paint.
    struct RoadWord {
        double distanceM, lengthM, lateralM, widthM;
        QString text;
        QColor paint;
    };
    /// The words painted between \a fromM and \a toM: "ALLEZ" and your
    /// name, on the upper part of the climbs, more of them near the top.
    /// Each stretch of road always has the same words (or none).
    QVector<RoadWord> roadWords(double fromM, double toM) const;
    // Each rider's lane across the road (0 to 3) and where their dot is on
    // its way to it; kept between frames so riders don't hop sides.
    QVector<int> m_displayOrder;   // standings as shown: bots pass each other by a clear margin, you by any
    int m_cadenceRpm = 0;
    void paintScene(QPaintDevice *device);
    void paintTimed(QPaintDevice *device);
    // Paint cost, logged once a minute (a slow frame shows as a stutter).
    qint64 m_paintStatsSinceMs = 0;
    int m_paintFrames = 0;
    double m_paintTotalMs = 0.0;
    double m_paintWorstMs = 0.0;
    double m_recentPaintMs = 0.0;
    // The overview's panel and route, drawn once per size and lap.
    mutable QPixmap m_overviewBase;
    mutable QRectF m_overviewBox;
    mutable int m_overviewLeg = -1;
    mutable QVector<QPointF> m_overviewPoints;   // each course point on the overview
    mutable QString m_weatherLoggedFor;            // the course whose weather the log has
    mutable double m_weatherGrey = 0.0;           // the last frame's cloud cover, 0..1, for what is lit on the CPU
    RiderShape m_yourShape;
    std::optional<double> m_hour;
    QString m_weatherChoice;                     // as picked on the Courses page: random, fair, grey or rain
    mutable QPixmap m_overviewRidden;            // the base with the line ridden so far on it
    mutable QPointF m_overviewRiddenEnd;         // where that line stops on the overview
    mutable bool m_overviewRiddenFresh = false;
    qint64 m_cadenceReadMs = 0;   // the last cadence reading, to spot a sensor that went quiet
    int m_ftpWatts = 0;
    QVector<int> m_zoneBoundsPct;
    QVector<double> m_zoneSeconds;
    int m_heartRateBpm = 0;
    int m_gear = 1;
    int m_gearCount = 1;
    bool m_gearVisible = false;
    bool m_workoutMode = false;
    bool m_openRide = false;
    int m_targetWatts = 0;
    bool m_wattsLockOffered = false;
    bool m_wattsLockOn = false;
    int m_wattsLockWatts = 0;
    mutable QRectF m_metricCard;
    mutable QRectF m_wattsLockRect;
    mutable QRectF m_wattsLockMinusRect;
    mutable QRectF m_wattsLockPlusRect;
    // Held - / +: repeats, faster the longer it is held.
    QTimer m_wattsLockRepeat;
    int m_wattsLockHeldDirection = 0;
    int m_wattsLockRepeats = 0;
    qint64 m_wattsLockNudgeAtMs = 0;
    int m_wattsLockFlashDirection = 0;
    void paintWattsLock(QPainter &painter, const QRectF &powerBox, double labelWidth, double buttonsTop) const;
    void repeatWattsLockNudge();
    WorkoutCard m_workoutCard;
    std::shared_ptr<const Workout> m_workout;
    mutable QPixmap m_workoutProfile;   // drawn once per size
    QString m_cue;
    qint64 m_cueUntilMs = 0;
    IntervalSummary m_intervalSummary;
    qint64 m_intervalSummaryUntilMs = 0;
    mutable QRectF m_intervalSummaryRect;
    GroupCard m_groupCard;
    std::optional<int> m_startCountdownSec;
    QVector<GroupMessage> m_groupMessages;
    std::optional<qint64> m_previewMessageMs;
    struct Speech {
        int rider = 0;
        SpeechBubble::Words words;
        qint64 untilMs = 0;
        QPointF headPx;            // where buildGpuScene last drew the helmet
        double pxPerM = 0.0;
        bool inSight = false;      // of the last scene built
        QPointF easedHeadPx;       // the head bobs, the cloud does not
        double lift = 0.0;         // px, over another's cloud
        qint64 easedAtMs = 0;
        int side = 0;              // of the rider: -1 left, 1 right
        std::optional<qint64> shownAtMs;
        std::optional<qint64> leavingAtMs;
        QRectF box;
    };
    struct Gesturing {
        RacePose::Gesture gesture = RacePose::Gesture::None;
        qint64 sinceMs = 0;
    };
    QHash<int, Gesturing> m_gestures;
    QHash<int, QString> m_riderFlags;
    mutable QVector<Speech> m_speeches;   // the latest first
    QFont speechFont() const;
    void placeSpeaker(int rider, const QPointF &headPx, double pxPerM, double aheadM, bool clear) const;
    void paintSpeeches(QPainter &painter, const QRectF &mapArea) const;
    qint64 messageClockMs() const;
    mutable QRectF m_groupCodeRect;
    void paintGroupCard(QPainter &painter, const QRectF &mapArea) const;
    QString m_notice;
    qint64 m_noticeUntilMs = 0;
    bool m_workoutCardHidden = false;
    mutable QRectF m_workoutCardToggleRect;
    mutable QRectF m_workoutCardSkipRect;
    mutable QRectF m_workoutCardEasierRect;
    mutable QRectF m_workoutCardHarderRect;
    quint64 m_lastPressTimestamp = 0;
    QString m_gpuFailReason;
    TopBar m_topBar;
    bool m_topBarShown = false;
    QString m_radioStatus;
    qint64 m_mouseMovedAtMs = 0;
    mutable std::array<QRectF, 8> m_topBarRects;
    std::array<qint64, 8> m_topBarFlashAtMs {};
    std::array<qint64, 3> m_cardFlashAtMs {};
    QString m_message;
    int m_timeWarp = 1;
    GearShifts m_shifts;
    mutable QRectF m_gearUpRect;
    mutable QRectF m_gearDownRect;
    mutable double m_shownSaving = 0.0;     // smoothed, so the number does not flicker
    mutable double m_dashSaving = 0.0;      // the dashboard's draft line, eased in and out
    struct YourBars {   // on screen, in the last scene built
        std::array<QPointF, 2> levers;   // left and right
        QPointF body;
        double pxPerM = 0.0;
    };
    mutable std::optional<YourBars> m_yourBars;   // unset: out of view
    struct GhostOnRoad {
        double lane = -1.0;
        double pedalPhase = 0.0;
    };
    mutable GhostOnRoad m_climbGhost;
    mutable GhostOnRoad m_rideGhost;
    mutable double m_climbGhostSide = 1.0;   // the lane it takes beside yours, -1 left; the ride's ghost takes the other
    const CourseRecords *m_records = nullptr;
    struct ClimbResult {
        QString name;
        double seconds = 0.0;
        std::optional<double> previousBest;
        qint64 shownAtMs = 0;
    };
    std::optional<ClimbResult> m_climbResult;
    ClimbSplits m_climbSplits;
    mutable QPixmap m_climbSplitsPicture;   // painted anew each second, not each frame
    mutable QString m_climbSplitsShown;     // what it shows
    bool m_finishCompared = false;
    std::optional<double> m_finishPreviousBest;
};

#endif // RACEVIEW_H
