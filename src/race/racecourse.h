#ifndef RACECOURSE_H
#define RACECOURSE_H

#include <QPointF>
#include <QString>
#include <QVector>

#include <memory>
#include <optional>

namespace RaceScenery {
class Surroundings;
}

/// A race course built by tools/courses/build_course.py: a road sampled every
/// ~20 m with position and smoothed elevation. Distances are measured along
/// the whole race, so on a loop course they keep growing lap after lap.
class RaceCourse
{
public:
    /// A course that is not a loop is drawn with its road running on
    /// straight back from the start line this far, level: the grid lines up there.
    static constexpr double kRoadBehindStartM = 120.0;
    /// What the course is raced in: a road ridden on a bike, or water rowed in a boat.
    enum class Sport { Cycling, Rowing };
    struct Point {
        double distanceM = 0.0;   // along one lap
        double latitude = 0.0;
        double longitude = 0.0;
        double elevationM = 0.0;
    };

    struct Climb {
        double startsInM = 0.0;   // distance from the rider to its foot
        double lengthM = 0.0;
        double averageGrade = 0.0;   // 0.08 = 8 %
    };

    /// One climb of the race, found from the road's gradient. On a loop it
    /// comes round each lap: the laps share its \a key and \a name.
    struct NamedClimb {
        QString key;          // stable across laps and rides: the name, or where it starts in the lap
        QString name;         // from the course file, or "Climb at 3.2 km"
        double startM = 0.0;  // race distance of its foot
        double lengthM = 0.0;
        double grade = 0.0;
        int lap = 1;
        double endM() const { return startM + lengthM; }
    };

    static std::optional<RaceCourse> fromJson(const QByteArray &json);
    static std::optional<RaceCourse> fromFile(const QString &path);

    QString id() const { return m_id; }
    QString name() const { return m_name; }
    QString place() const { return m_place; }
    QString attribution() const { return m_attribution; }
    /// From the course file's "sport" ("rowing"); cycling when it has none.
    Sport sport() const { return m_sport; }
    bool onWater() const { return m_sport == Sport::Rowing; }
    int laps() const { return m_laps; }
    bool isLoop() const { return m_loop; }
    /// A point-to-point road made a loop by endless(): up, then back down.
    bool isUpAndBack() const { return m_upAndBack; }
    double lapDistanceM() const { return m_lapDistanceM; }
    double totalDistanceM() const { return m_lapDistanceM * m_laps; }
    const QVector<Point> &points() const { return m_points; }
    /// The real ground, buildings and landmarks around the road; null when
    /// the course file has none.
    const RaceScenery::Surroundings *surroundings() const { return m_surroundings.get(); }

    /// Position on the road at a race distance (laps wrap on a loop course;
    /// clamped to the finish otherwise).
    Point pointAt(double raceDistanceM) const;
    double elevationAt(double raceDistanceM) const { return pointAt(raceDistanceM).elevationM; }
    /// Road grade at a race distance, as a fraction (0.08 = 8 %), measured
    /// over the surrounding 40 m.
    double gradeAt(double raceDistanceM) const;
    /// The next section of at least \a minLengthM averaging \a minGrade or
    /// more, starting within \a lookAheadM of the rider. Empty when none.
    std::optional<Climb> nextClimb(double raceDistanceM, double minGrade = 0.06,
                                   double minLengthM = 200.0, double lookAheadM = 3000.0) const;
    /// Every climb of the race, in order (each lap's on a loop).
    const QVector<NamedClimb> &climbs() const { return m_climbs; }

    /// The same road for a workout, long enough for at least \a minDistanceM:
    /// a loop gets more laps, and a point-to-point road becomes an up-and-back
    /// loop (to the end and back down), so the road never runs out and the
    /// GPS track stays continuous.
    RaceCourse endless(double minDistanceM) const;
    /// The turning loop endless() puts past the end of a point-to-point
    /// road: its length from the line, round, and back to the line.
    double turnLengthM() const { return m_turnLengthM; }
    /// That loop on the map (metres east and north of the first point).
    QVector<QPointF> turnOnMap() const;
    /// Where a race distance is on a point-to-point road ridden on past its
    /// end (up, round the turning loop, back down, and up again): how far
    /// up the road, and which way the rider faces. \a turning while on the
    /// loop itself (\a alongM is then the end of the road).
    struct RoadPlace {
        double alongM = 0.0;
        bool downward = false;
        bool turning = false;
    };
    /// For a point-to-point road, or one endless() made up and back; on any
    /// other loop, the distance round the lap, facing on.
    RoadPlace placeOnRoad(double raceDistanceM) const;
    /// A loop ridden \a laps times (at least one); any other road as it is.
    RaceCourse withLaps(int laps) const;

private:
    double lapPosition(double raceDistanceM) const;
    struct ClimbName {
        QString name;
        double atM;   // a point on the climb, along the lap
        // Foot and top, for a long steady climb under the 5 % the scan
        // looks for; 0 when the course leaves it to the scan.
        double fromM = 0.0;
        double toM = 0.0;
    };
    void findClimbs(const QVector<ClimbName> &names);
    /// Where the route meets itself (a crossing, or a street ridden twice),
    /// eases each pass to one shared height.
    void levelWhereRouteMeets();
    /// Rounds a corner too sharp for the road's width (a hairpin is one or
    /// two points turning 100 degrees or more) into an arc it can follow,
    /// clear of \a walls (map metres, each two points a wall).
    void roundSharpCorners(const QVector<QPointF> &walls);
    /// The largest turning loop past the end that keeps clear of \a walls.
    void chooseTurn(const QVector<QPointF> &walls);

    QString m_id;
    QString m_name;
    QString m_place;
    QString m_attribution;
    Sport m_sport = Sport::Cycling;
    int m_laps = 1;
    bool m_loop = false;
    bool m_upAndBack = false;   // endless() made a point-to-point road a loop
    double m_lapDistanceM = 0.0;
    QVector<Point> m_points;
    QVector<QPointF> m_turnShape;   // x right of the way up, y on along it, from the end; back to the end
    double m_turnLengthM = 0.0;
    QVector<NamedClimb> m_climbs;
    QVector<ClimbName> m_climbNames;
    std::shared_ptr<const RaceScenery::Surroundings> m_surroundings;
};

#endif // RACECOURSE_H
