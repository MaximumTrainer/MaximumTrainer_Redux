#ifndef RACEVIEW_H
#define RACEVIEW_H

#include <QPointF>
#include <QVector>
#include <QWidget>

class RaceSimulation;

/// The race screen: progress bar, the route seen from above with every rider
/// as a numbered dot, the standings, and the whole course coloured by
/// gradient with what is coming next. Drawn natively; it only reads the
/// simulation, so call update() after each race step.
class RaceView : public QWidget
{
    Q_OBJECT

public:
    explicit RaceView(const RaceSimulation *race, QWidget *parent = nullptr);

    QSize sizeHint() const override { return {960, 520}; }

    /// Your FTP over your weight. A rider at 1.5 times their own FTP (a bot's:
    /// its steady W/kg) is sprinting: the W/kg turns red and the dot flashes red.
    void setFtpWattsPerKg(double wattsPerKg);

    /// The virtual gear, drawn top left of the map with ▼/▲ buttons.
    void setGear(int gear, int gearCount, bool visible);
    /// Shows \a strip (the sensor connection chips) at the top of the map, right
    /// of the progress panel. The view takes ownership.
    void setTopStrip(QWidget *strip);
    /// Light the ▲ (direction > 0) or ▼ button briefly after a shift.
    void flashShift(int direction);
    /// A prompt over the map (how to start or resume); empty hides it.
    void setMessage(const QString &message);
    QString message() const { return m_message; }
    /// Cadence and heart rate for the card (power comes from the race). 0 = none.
    void setLiveMetrics(int cadenceRpm, int heartRateBpm);
    /// Your FTP and power-zone upper bounds (% of FTP, see PowerZones).
    void setZones(int ftpWatts, const QVector<int> &zoneBoundsPct);
    /// Count \a seconds of riding in the zone your power is in now.
    void addRideTime(double seconds);
    const QVector<double> &secondsInZone() const { return m_zoneSeconds; }

    /// Top: the route seen from above. Chase: a camera behind and above you,
    /// looking up the road, the riders as dots on it.
    enum class Camera { Top, Chase };
    void setCamera(Camera camera);
    Camera camera() const { return m_camera; }
    void toggleCamera() { setCamera(m_camera == Camera::Top ? Camera::Chase : Camera::Top); }

    /// The lane (0 to 3, across the road) a rider's dot is in, as last drawn.
    int laneOf(int riderIndex) const { return riderIndex < m_lanes.size() ? m_lanes.at(riderIndex) : -1; }
    /// Your draft, as the ring around your dot shows it.
    enum class DraftState { None, Drafting };
    DraftState draftState() const;
    /// The standings order as last drawn.
    const QVector<int> &displayOrder() const { return m_displayOrder; }

signals:
    void gearUpClicked();
    void gearDownClicked();

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void paintRoute(QPainter &painter, const QRectF &area) const;
    void paintChase(QPainter &painter, const QRectF &area) const;
    QRectF cameraButtonRect(const QRectF &mapArea) const;
    void paintCameraButton(QPainter &painter, const QRectF &mapArea) const;
    void paintOverview(QPainter &painter, const QRectF &mapArea) const;
    void paintProgressPanel(QPainter &painter, const QRectF &mapArea) const;
    QRectF progressPanelRect(const QRectF &mapArea) const;
    void updateDisplayOrder();
    QRectF gearPanelRect(const QRectF &mapArea) const;
    void paintGearPanel(QPainter &painter, const QRectF &mapArea) const;
    void paintZonePanel(QPainter &painter, const QRectF &mapArea) const;
    int currentZone() const;   // -1 without an FTP
    QRectF nowCardRect(const QRectF &mapArea) const;
    void paintNowPanel(QPainter &painter, const QRectF &mapArea) const;
    void paintStandings(QPainter &painter, const QRectF &area) const;
    void paintProfile(QPainter &painter, const QRectF &area) const;
    void paintFinish(QPainter &painter, const QRectF &area) const;
    void paintMessage(QPainter &painter, const QRectF &area) const;

    QPointF project(double raceDistanceM) const;   // metres east/north of the start
    QRectF zoomBounds() const;                     // the stretch of road around you
    double gapM(int riderIndex) const;
    bool sprinting(int riderIndex) const;             // metres ahead of you (negative: behind)
    QPointF routePoint(double raceDistanceM, const QRectF &area, const QRectF &bounds, double margin = 28.0) const;
    QColor gradeColor(double grade) const;

    const RaceSimulation *m_race;
    Camera m_camera = Camera::Chase;
    mutable QRectF m_cameraButtonRect;
    mutable double m_cameraYaw = 0.0;       // radians, east = 0; turns smoothly through bends
    mutable double m_cameraPitch = 0.0;
    mutable double m_cameraRaceSec = -1.0;  // race time the camera was last moved at
    qint64 m_lastPaintMs = 0;
    mutable double m_laneRaceSec = -1.0;    // race time the lanes were last moved at
    /// Race seconds since the last frame moved the riders across the road.
    double laneStepSec() const;
    /// \a current lane offset after \a stepSec of drifting towards \a target:
    /// eased, and never faster than about a lane a second.
    static double glideLane(double current, double target, double stepSec);
    // The lap's route projected flat once (x east, y north, in metres).
    QVector<QPointF> m_projected;
    QRectF m_projectedBounds;
    double m_ftpWattsPerKg = 0.0;
    // Each rider's lane across the road (0 to 3) and where their dot is on
    // its way to it; kept between frames so riders don't hop sides.
    QVector<int> m_displayOrder;   // standings as shown: bots pass each other by a clear margin, you by any
    mutable QVector<int> m_lanes;
    mutable QVector<int> m_tagSides;          // which side of its dot each name tag sits
    int m_cadenceRpm = 0;
    int m_ftpWatts = 0;
    QVector<int> m_zoneBoundsPct;
    QVector<double> m_zoneSeconds;
    int m_heartRateBpm = 0;
    int m_gear = 1;
    int m_gearCount = 1;
    bool m_gearVisible = false;
    QString m_message;
    int m_shiftDirection = 0;
    qint64 m_shiftAtMs = 0;
    mutable QRectF m_gearUpRect;
    mutable QRectF m_gearDownRect;
    mutable QVector<double> m_laneOffsets;
    mutable double m_shownSaving = 0.0;     // smoothed, so the number does not flicker
    mutable double m_yourSlideBack = 0.0;   // pixels your dot sits behind the wheel you follow
};

#endif // RACEVIEW_H
