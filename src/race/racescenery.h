#ifndef RACESCENERY_H
#define RACESCENERY_H

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QRectF>
#include <QPoint>
#include <QPointF>
#include <QString>
#include <QVector>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <optional>

namespace RaceScenery {

/// Shortest distance (m) from \a point to the polyline \a route (map metres).
/// Used to keep trees and posts off every stretch of road, including the
/// other legs of a hairpin.
inline double distanceToRoute(const QVector<QPointF> &route, const QPointF &point)
{
    double best = std::numeric_limits<double>::max();
    for (qsizetype index = 1; index < route.size(); ++index) {
        const QPointF a = route.at(index - 1);
        const QPointF ab = route.at(index) - a;
        const double lengthSq = ab.x() * ab.x() + ab.y() * ab.y();
        const double t = lengthSq > 0.0
            ? std::clamp(((point.x() - a.x()) * ab.x() + (point.y() - a.y()) * ab.y()) / lengthSq, 0.0, 1.0)
            : 0.0;
        const QPointF nearest = a + ab * t;
        best = std::min(best, std::hypot(point.x() - nearest.x(), point.y() - nearest.y()));
    }
    return best;
}

/// What covers the ground; the values match tools/courses/build_scenery.py.
enum class Cover : quint8 {
    Unknown = 0, Meadow, Forest, Conifer, Rock, Water, Town, Park, Snow, Farmland, Scrub, Vineyard, Limestone
};

/// The real surroundings of a course, from the "scenery" object
/// build_scenery.py adds: the ground's height and cover out to the horizon,
/// buildings and landmarks. Positions are the course's map metres (x east,
/// y north of its first point).
class Surroundings
{
public:
    struct Building {
        double heightM = 0.0;
        double baseM = 0.0;            // what it stands on: the street beside a road, else the lowest ground
        double footM = 0.0;            // the lowest ground under it: on a slope its walls reach down to it
        double cellarM = 0.0;          // how far baseM went down a slope, for more storeys on the low side
        QVector<QPointF> footprint;    // convex, anticlockwise
        int house = 0;                 // the parts of one house, cut up to be convex, share it: one floor, one eave
        QPointF centre;
        quint32 wallRgb = 0xd8d0c0;
        quint32 roofRgb = 0x606064;
        bool pitched = false;          // a sloping roof rather than a flat one
        /// Per footprint edge: the stretch of wall not up against a neighbour
        /// as tall, as shares of its length (x from, y to; the same: none).
        QVector<QPointF> openWalls;
        double areaM2() const;
        bool wallHidden(qsizetype edge) const { return edge < openWalls.size() && openWalls.at(edge).x() >= openWalls.at(edge).y(); }
        /// A shop, cafe or hotel on the ground floor: an awning and an icon.
        struct Shopfront {
            int wall = 0;              // footprint edge
            double alongU = 0.5;       // its middle, 0..1 along the wall
            double widthM = 3.0;
            int kind = 0;              // 0 shop, 1 cafe, 2 restaurant, 3 pharmacy, 4 hotel, 5 bakery, 6 bikes
        };
        QVector<Shopfront> shopfronts;
    };
    struct Landmark {
        QString kind;                  // eiffel, mast, hairpin, placesign, steeple, fountain, bowbridge, castle, cross, windmill, chapel, chalet, dome, lattice
        QPointF position;
        double heightM = 0.0;
        double baseM = 0.0;
        int number = 0;                // hairpin number
        int elevationM = 0;            // shown on a hairpin sign
        QString text;                  // a place sign's name
        double clearM = 0.0;           // the ground kept clear around one drawn in full
        std::optional<double> bearingDeg;   // the way a racecourse or its grandstand runs; its front is to the right of that
        /// Metres along its bearing and to the right of it, from its middle to \a mapMetres.
        QPointF alongAndRight(const QPointF &mapMetres) const;
    };
    /// A racecourse's oval, for its rails and its horses (prop.vert's kind 82): two straights
    /// this long either way from its middle, the bends round their ends.
    static constexpr double kTrackHalfStraightM = 75.0;
    static constexpr double kTrackBendM = 20.0;      // to the middle of the turf between the rails
    static constexpr double kTrackHalfWidthM = 6.5;  // from there to either rail
    // One stretch of an avenue with its traffic, as prop.vert drives it.
    static constexpr double kAvenueHalfLengthM = 90.0;
    static constexpr double kAvenueHalfWidthM = 6.0;
    enum class Barrier : quint8 { None = 0, GuardRail, StoneWall, Fence, RockCutting, Battlement };
    struct Lamp {
        QPointF position;
        double baseM = 0.0;
    };
    /// A tree mapped in OpenStreetMap (city street-tree surveys).
    struct MappedTree {
        QPointF position;
        double heightM = 0.0;   // 0 when not mapped
        bool conifer = false;
        bool plane = false;
        double baseM = 0.0;
    };

    /// A stretch of road under the mountain. The ground is cut to it like any
    /// road; CourseTerrainMesh lays the mountain back over the cut, and
    /// RaceView lines it with an arch.
    struct Tunnel {
        QVector<QPointF> line;      // its middle, a couple of metres apart, mouth to mouth
        QVector<double> levelM;     // the road's height at each
        double fromM = 0.0;         // the first one's distance along the course
    };
    static constexpr double kTunnelHalfWidthM = 4.4;     // the arch, in drawn metres
    static constexpr double kTunnelWallM = 2.4;          // its walls, up to where the vault springs
    static constexpr double kTunnelRockM = 1.2;          // the least rock over it
    static constexpr double kTunnelReachM = 44.0;        // how far to each side the mountain is laid back
    /// Set before fitToRoad(); its road is left out of what that lowers.
    void setTunnels(const QVector<Tunnel> &tunnels) { m_tunnels = tunnels; }
    const QVector<Tunnel> &tunnels() const { return m_tunnels; }
    /// Whether \a mapMetres lies in a cut the mountain is laid back over.
    bool underMountain(const QPointF &mapMetres) const;

    static std::optional<Surroundings> fromJson(const QJsonObject &scenery);
    /// Settles the ground beside the road onto it: \a road is the route on
    /// the map every couple of metres, \a roadHeightsM its heights. The 20 m
    /// height grid, carved to the nearest road point, rose over the road on
    /// hillsides and hairpins and hid it (and the riders on it).
    void fitToRoad(const QVector<QPointF> &road, const QVector<double> &roadHeightsM);
    /// Benches the road into the hillside, as a road is built: along it the
    /// ground gets a finer grid (kBenchStepM) that keeps level with the road
    /// for a shoulder's width, then stays within a cut slope above and a
    /// fill slope below every road near by. Between two hairpin legs too
    /// close for both slopes, one even bank runs from shoulder to shoulder.
    /// \a road is the centre line every couple of metres, \a roadHeightsM
    /// its heights. Call after fitToRoad().
    void benchRoad(const QVector<QPointF> &road, const QVector<double> &roadHeightsM);
    /// Where the road is cut into rock (Barrier::RockCutting; in Flanders, earth), the hill goes
    /// on from the top of the rock: the height data is too coarse to have it,
    /// and the rock stood alone, a wall before level ground. \a lapStart is
    /// the index in \a road of the start line, \a sampleM the metres
    /// between its points. Call before benchRoad(), with the same road.
    void raiseHillsOverCuttings(const QVector<QPointF> &road, const QVector<double> &roadHeightsM, qsizetype lapStart, double sampleM);
    /// Bow Bridge crosses the Lake's narrows on this bearing (degrees east
    /// of north): its shape spans it, and the water runs on under it.
    static constexpr double kBowBridgeBearingDeg = -31.0;
    static constexpr double kBowBridgeHalfSpanM = 22.0;
    static constexpr double kBenchStepM = 5.0;
    static constexpr int kBenchTileCells = 32;   // 160 m: eight of the fine grid's cells
    /// The (col, row) of every bench tile; each spans kBenchTileCells cells.
    QVector<QPoint> benchTiles() const;
    bool hasBenchTile(int tileCol, int tileRow) const { return m_bench.contains(cellKey(tileCol, tileRow)); }
    /// Whether the bench's fine grid gives the ground's height at \a mapMetres.
    bool benched(const QPointF &mapMetres) const { return benchHeightAt(mapMetres).has_value(); }
    /// Gives the road a dry bank: the fine cells along it (\a road, its
    /// points on the map) that the map's coarse water reaches take the land
    /// round them instead, so a pond or river never laps at the asphalt.
    /// Call before fitToRoad(), which bakes the colours again.
    void keepRoadDry(const QVector<QPointF> &road);
    /// A course on water (rowing): the lake or river \a route runs on, all of
    /// it that joins up, lies still at \a levelM, and its banks rise to it.
    void stillWater(const QVector<QPointF> &route, double levelM);
    /// A church from the map is a plain block with its steeple at its middle:
    /// give it a pitched roof and stand the tower at the end of the nave
    /// nearest the \a road, as a church's front faces the street.
    void shapeChurches(const QVector<QPointF> &road);
    /// Marks the walls of terraced houses that stand against a neighbour at
    /// least as tall: drawn, they showed through at the neighbour's foot.
    void hideSharedWalls();
    /// Puts each shop from the map on the wall of its building that faces
    /// the \a road, as its front does.
    void placeShopfronts(const QVector<QPointF> &road);

    /// Ground height (m), smoothly between grid points: the fine grid near
    /// the road, the coarse one beyond; the nearest edge value outside both.
    double heightAt(const QPointF &mapMetres) const;
    /// The level of the road the ground at \a mapMetres stands over (the
    /// lowest at or below it, else the nearest), where benchRoad() shaped
    /// the ground; exact at the bench grid's corners.
    std::optional<double> benchRoadLevelAt(const QPointF &mapMetres) const;
    /// The ground as it was before benchRoad() cut and filled it.
    double unbenchedHeightAt(const QPointF &mapMetres) const;
    /// The fine roadside cover where there is one, else the coarse grid.
    Cover coverAt(const QPointF &mapMetres) const;
    /// The ground's cover colour (0xRRGGBB) there, before any light.
    quint32 unlitColourAt(const QPointF &mapMetres) const;
    /// The fine grid's ground colours unlit (0xRRGGBB), a cell at a time, row by row from the south.
    QVector<quint32> roadsideCoverColours() const;
    /// How much the light brightens or darkens the ground's colour (about 0.5 to 1.15).
    static double lightFactor(double light) { return 0.5 + 0.65 * light; }
    bool contains(const QPointF &mapMetres) const;

    /// 0xRRGGBB of ground with this cover in full sun.
    static quint32 coverRgb(Cover cover);
    /// This place's colour for \a cover: its villages' gardens, its own rock.
    quint32 localRgb(Cover cover) const;
    /// The ground's colour there, in its light: fine near the road, coarse beyond.
    quint32 colourAt(const QPointF &mapMetres) const;
    /// The same, blended smoothly between the fine cells near the road.
    quint32 smoothColourAt(const QPointF &mapMetres) const;
    /// What lines the road \a lapDistanceM along one lap, on the left
    /// (\a right false) or the right.
    Barrier barrierAt(double lapDistanceM, bool right) const;
    /// How high the rock beside the road stands over it, in real metres; 0 where there is none.
    double cutTopAt(double lapDistanceM, bool right) const;
    const QVector<Lamp> &lamps() const { return m_lamps; }
    /// Where along the course snow poles line the road (from, to); none if from > to.
    std::pair<double, double> snowPolesM() const { return m_snowPolesM; }
    /// Whether a white paddock fence follows the road there.
    bool whiteFenceAt(double lapDistanceM) const;
    const QVector<MappedTree> &mappedTrees() const { return m_mappedTrees; }
    double highestM() const { return m_highestM; }
    /// Where a height grid's samples are: sample (col, row) sits at
    /// (x0 + (col + 0.5) step, y0 + (row + 0.5) step) on the map.
    struct GridExtent {
        double x0 = 0.0;
        double y0 = 0.0;
        double step = 1.0;
        int cols = 0;
        int rows = 0;
    };
    /// The coarse grid over the whole map, and the fine one along the road.
    GridExtent terrainGrid() const { return {m_terrain.x0, m_terrain.y0, m_terrain.step, m_terrain.cols, m_terrain.rows}; }
    GridExtent roadsideGrid() const { return {m_roadside.x0, m_roadside.y0, m_roadside.step, m_roadside.cols, m_roadside.rows}; }
    /// The bench grid: its samples fall on the fine grid's and three between
    /// each; only tiles along the road hold heights (benchTiles()).
    GridExtent benchGrid() const { return {m_benchGrid.x0, m_benchGrid.y0, m_benchGrid.step, m_benchGrid.cols, m_benchGrid.rows}; }
    /// The far grid out to the mountains on the horizon (none: no columns).
    GridExtent horizonGrid() const { return {m_horizon.x0, m_horizon.y0, m_horizon.step, m_horizon.cols, m_horizon.rows}; }
    /// The far ground's height; over the terrain, tucked under it so the
    /// two never show through each other where they overlap.
    double horizonHeightAt(const QPointF &mapMetres) const;
    /// The far ground's colour before light, from its cover.
    quint32 horizonColourAt(const QPointF &mapMetres) const;

    const QVector<Building> &buildings() const { return m_buildings; }
    const QVector<Landmark> &landmarks() const { return m_landmarks; }
    /// How the local houses look: riviera, mallorca, provence, alpine, flemish, paris, newyork, montreal.
    const QString &houseStyle() const { return m_houseStyle; }
    /// Snow lies on the ground, the trees and the roofs, and the water is frozen.
    bool underSnow() const { return m_underSnow; }
    /// Whether a point is inside a building or within \a marginM of its walls.
    bool nearBuilding(const QPointF &mapMetres, double marginM) const;
    /// Whether a landmark's own model stands in this building's place (the
    /// Eiffel Tower is two dozen 330 m blocks on the map): it is not drawn.
    bool replacedByLandmark(const Building &building) const;
    bool nearMappedTree(const QPointF &mapMetres, double radiusM) const;
    /// How many mapped trees stand within \a radiusM, counting up to \a enough.
    int mappedTreesNear(const QPointF &mapMetres, double radiusM, int enough) const;

private:
    struct Grid {
        double x0 = 0.0;
        double y0 = 0.0;
        double step = 1.0;
        int cols = 0;
        int rows = 0;
        bool contains(const QPointF &point) const
        {
            return point.x() >= x0 && point.y() >= y0 && point.x() < x0 + cols * step && point.y() < y0 + rows * step;
        }
    };
    static std::optional<Grid> readGrid(const QJsonObject &object);
    static std::array<double, 4> cornerWeights(double tx, double ty);
    static double sampled(const Grid &grid, const QVector<float> &values, const QPointF &mapMetres);
    static QVector<float> readHeights(const QJsonValue &packed, const Grid &grid, double unitM);
    static QVector<float> lightOf(const QVector<float> &heights, const Grid &grid);
    static void bareTheHeights(const QVector<float> &heights, QVector<quint8> &cover, const Grid &grid);
    static void wetUnderBridges(const QJsonArray &landmarks, QVector<quint8> &cover, const Grid &grid);
    /// Opens and levels the turf a racecourse lies on, out to the road in front of it.
    /// Each avenue paved, an even slope from one end to the other.
    void layAvenues();
    static void layRacecourses(const QJsonArray &landmarks, QVector<float> &heights, QVector<quint8> &cover, const Grid &grid);
    /// Water lies level: each body of it (a pond, a lake, the sea) at one
    /// height, a river falling smoothly along its length, whatever slope the
    /// elevation data smears across it. What lies far off that level is a
    /// hillside no water could hold: dry ground. The bank starts just over
    /// the water.
    /// The land's first cell beside water back down to just over it: higher, the water's painted edge climbs the bank.
    void lowerShores();
    static void levelWater(QVector<float> &heights, QVector<quint8> &cover, const Grid &grid);
    /// Lays cliffs over water back to a slope the grid can draw: sheer ones,
    /// stepping along a slanting shore, stood up like a saw's teeth.
    static void layBackShoreCliffs(QVector<float> &heights, const QVector<quint8> &cover, const Grid &grid);
    bool earthBanks() const;
    double hillSlope() const;   // up from the top of a cutting
    void bakeColours();
    /// Sets what stands on the ground (landmarks, lamps, trees, houses) on it;
    /// \a outOfTheHill: a house deep in a slope is raised out of it.
    void settleOnGround(bool outOfTheHill = false);
    void terraceUnderHouses(const QVector<QPointF> &road);
    std::optional<double> benchHeightAt(const QPointF &mapMetres) const;
    std::optional<double> sampledBench(const QHash<qint64, QVector<float>> &tiles, const QPointF &mapMetres) const;
    static constexpr double kBuildingCellM = 20.0;
    static int cellOf(double metres) { return static_cast<int>(std::floor(metres / kBuildingCellM)); }
    static qint64 cellKey(int x, int y) { return (static_cast<qint64>(x) << 32) ^ static_cast<quint32>(y); }

    Grid m_terrain;
    QVector<float> m_heights;
    QVector<float> m_light;
    QVector<quint8> m_cover;
    Grid m_roadside;
    QVector<quint8> m_roadsideCover;
    QVector<float> m_roadsideHeights;
    QVector<float> m_roadsideLight;
    Grid m_benchGrid;
    Grid m_horizon{0.0, 0.0, 1.0, 0, 0};
    QVector<float> m_horizonHeights;
    QVector<quint8> m_horizonCover;
    QHash<qint64, QVector<float>> m_bench;   // (kBenchTileCells + 1)^2 heights a tile, by cellKey(tile col, row)
    QVector<Tunnel> m_tunnels;
    QHash<qint64, QVector<float>> m_benchRoadLevel;   // likewise, benchRoadLevelAt() (NaN for a tile out of reach)
    QVector<Building> m_buildings;
    QVector<Landmark> m_landmarks;
    QString m_houseStyle;
    bool m_underSnow = false;
    QHash<qint64, QVector<int>> m_buildingCells;   // building indexes by 20 m cell
    QHash<qint64, QVector<int>> m_treeCells;       // mapped tree indexes by 20 m cell
    QVector<quint8> m_barriers;   // left, right per road point
    QVector<float> m_cutTopsM;    // the same way, the rock's top over the road
    qsizetype m_cutStart = 0;     // the lap's first point, and how far apart they are
    double m_cutStepM = 1.0;
    QVector<float> m_cutShares;   // left, right per point of benchRoad()'s road: 1 in a rock cutting, less towards its ends
    double m_roadStepM = 20.0;
    QVector<Lamp> m_lamps;
    std::pair<double, double> m_snowPolesM{1.0, 0.0};
    QVector<std::pair<double, double>> m_whiteFencesM;
    QVector<MappedTree> m_mappedTrees;
    QVector<std::pair<QPointF, int>> m_shops;   // where the map has a shop, and its kind
    QVector<quint32> m_coarseColours;
    QVector<quint32> m_fineColours;
    quint32 m_townRgb = 0;
    quint32 m_rockRgb = 0;
    double m_highestM = 0.0;
};

} // namespace RaceScenery

#endif // RACESCENERY_H
