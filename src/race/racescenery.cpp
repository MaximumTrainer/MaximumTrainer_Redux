#include "racescenery.h"

#include "courseterrainmesh.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <thread>
#include <unordered_map>
#include <vector>

#include <QHash>
#include <QJsonArray>
#include <QLineF>
#include <QStringList>
#include <QVarLengthArray>
#include <QtEndian>

namespace RaceScenery {

namespace {

QByteArray unpack(const QJsonValue &value)
{
    return qUncompress(QByteArray::fromBase64(value.toString().toLatin1()));
}

// How much ground a landmark drawn in full keeps clear around it, as its
// map building did; none for steeples, signs and the far-off ones.
double landmarkClearM(const QString &kind)
{
    static const QHash<QString, double> kClearM{
        {QStringLiteral("chalet"), 30.0},      {QStringLiteral("dome"), 45.0},     {QStringLiteral("chapel"), 22.0},
        {QStringLiteral("windmill"), 14.0},    {QStringLiteral("lodge"), 20.0},       {QStringLiteral("memorial"), 3.0},  {QStringLiteral("lighthouse"), 14.0},
        {QStringLiteral("watchtower"), 12.0},  {QStringLiteral("villa"), 14.0},    {QStringLiteral("mountainchurch"), 13.0},
        {QStringLiteral("whitechurch"), 13.0}, {QStringLiteral("cathedral"), 26.0},
        {QStringLiteral("brickchurch"), 15.0}, {QStringLiteral("roadchapel"), 4.0}, {QStringLiteral("racetent"), 13.0},
        {QStringLiteral("flandersflags"), 4.0}, {QStringLiteral("cartier"), 14.0},
        {QStringLiteral("formentorlight"), 19.0}, {QStringLiteral("parietti"), 4.0},
    };
    return kClearM.value(kind, 0.0);
}

// As GpuShapes' grandstand().
constexpr double kGrandstandLengthShare = 5.5;

} // namespace

std::optional<Surroundings::Grid> Surroundings::readGrid(const QJsonObject &object)
{
    Grid grid;
    grid.x0 = object.value(QStringLiteral("x0")).toDouble();
    grid.y0 = object.value(QStringLiteral("y0")).toDouble();
    grid.step = object.value(QStringLiteral("step")).toDouble();
    grid.cols = object.value(QStringLiteral("cols")).toInt();
    grid.rows = object.value(QStringLiteral("rows")).toInt();
    if (grid.step <= 0.0 || grid.cols < 2 || grid.rows < 2)
        return std::nullopt;
    return grid;
}

std::optional<Surroundings> Surroundings::fromJson(const QJsonObject &scenery)
{
    const QJsonObject terrain = scenery.value(QStringLiteral("terrain")).toObject();
    const QJsonObject cover = scenery.value(QStringLiteral("cover")).toObject();
    const QJsonObject roadside = scenery.value(QStringLiteral("roadside")).toObject();
    const auto terrainGrid = readGrid(terrain);
    const auto coverGrid = readGrid(cover);
    const auto roadsideGrid = readGrid(roadside);
    if (!terrainGrid || !coverGrid || !roadsideGrid || coverGrid->cols != terrainGrid->cols
        || coverGrid->rows != terrainGrid->rows)
        return std::nullopt;

    Surroundings result;
    result.m_terrain = *terrainGrid;
    const qsizetype cells = static_cast<qsizetype>(terrainGrid->cols) * terrainGrid->rows;

    result.m_heights = readHeights(terrain.value(QStringLiteral("heights")), *terrainGrid, 1.0);
    if (result.m_heights.isEmpty())
        return std::nullopt;
    const QByteArray coarse = unpack(cover.value(QStringLiteral("classes")));
    if (coarse.size() != cells)
        return std::nullopt;
    result.m_cover = QVector<quint8>(coarse.cbegin(), coarse.cend());
    levelWater(result.m_heights, result.m_cover, *terrainGrid);
    layBackShoreCliffs(result.m_heights, result.m_cover, *terrainGrid);
    result.m_light = lightOf(result.m_heights, *terrainGrid);

    result.m_roadside = *roadsideGrid;
    const QByteArray fine = unpack(roadside.value(QStringLiteral("classes")));
    if (fine.size() != static_cast<qsizetype>(roadsideGrid->cols) * roadsideGrid->rows)
        return std::nullopt;
    result.m_roadsideCover = QVector<quint8>(fine.cbegin(), fine.cend());
    result.m_roadsideHeights = readHeights(roadside.value(QStringLiteral("heights")), *roadsideGrid, 0.5);
    if (result.m_roadsideHeights.isEmpty())
        return std::nullopt;
    // Rows of vines belong to wine country: a small vineyard elsewhere is a field like the others.
    const QString country = scenery.value(QStringLiteral("style")).toString();
    if (country != QLatin1String("provence") && country != QLatin1String("riviera") && country != QLatin1String("mallorca"))
        for (QVector<quint8> *classes : {&result.m_cover, &result.m_roadsideCover})
            std::replace(classes->begin(), classes->end(), static_cast<quint8>(Cover::Vineyard), static_cast<quint8>(Cover::Farmland));
    if (country == QLatin1String("provence")) {
        bareTheHeights(result.m_heights, result.m_cover, *terrainGrid);
        bareTheHeights(result.m_roadsideHeights, result.m_roadsideCover, *roadsideGrid);
    }
    wetUnderBridges(scenery.value(QStringLiteral("landmarks")).toArray(), result.m_roadsideCover, *roadsideGrid);
    layRacecourses(scenery.value(QStringLiteral("landmarks")).toArray(), result.m_roadsideHeights, result.m_roadsideCover, *roadsideGrid);
    levelWater(result.m_roadsideHeights, result.m_roadsideCover, *roadsideGrid);
    layBackShoreCliffs(result.m_roadsideHeights, result.m_roadsideCover, *roadsideGrid);
    result.m_roadsideLight = lightOf(result.m_roadsideHeights, *roadsideGrid);

    const QJsonObject horizon = scenery.value(QStringLiteral("horizon")).toObject();
    if (const auto horizonGrid = readGrid(horizon)) {
        QVector<float> heights = readHeights(horizon.value(QStringLiteral("heights")), *horizonGrid, 1.0);
        const QByteArray classes = unpack(horizon.value(QStringLiteral("classes")));
        if (!heights.isEmpty() && classes.size() == static_cast<qsizetype>(horizonGrid->cols) * horizonGrid->rows) {
            result.m_horizon = *horizonGrid;
            result.m_horizonHeights = std::move(heights);
            result.m_horizonCover = QVector<quint8>(classes.cbegin(), classes.cend());
            if (country == QLatin1String("provence"))
                bareTheHeights(result.m_horizonHeights, result.m_horizonCover, *horizonGrid);
        }
    }

    result.m_highestM = *std::max_element(result.m_heights.cbegin(), result.m_heights.cend());
    result.m_houseStyle = scenery.value(QStringLiteral("style")).toString();
    result.m_underSnow = scenery.value(QStringLiteral("winter")).toBool();
    result.bakeColours();

    for (const auto &value : scenery.value(QStringLiteral("buildings")).toArray()) {
        // [height, wall rgb, roof rgb, pitched, base height, x, y, x, y, ...]
        const QJsonArray row = value.toArray();
        constexpr qsizetype kHeader = 5;
        if (row.size() < kHeader + 6 || (row.size() - kHeader) % 2 != 0)
            continue;
        Building building;
        building.heightM = row.at(0).toDouble();
        building.wallRgb = static_cast<quint32>(row.at(1).toInteger());
        building.roofRgb = static_cast<quint32>(row.at(2).toInteger());
        building.pitched = row.at(3).toInt() != 0;
        building.baseM = row.at(4).toDouble();
        building.footM = building.baseM;
        for (qsizetype index = kHeader; index + 1 < row.size(); index += 2) {
            building.footprint.append(QPointF(row.at(index).toDouble(), row.at(index + 1).toDouble()));
            building.centre += building.footprint.constLast();
        }
        building.centre /= static_cast<double>(building.footprint.size());
        // The builder writes the parts of one house one after the other.
        if (!result.m_buildings.isEmpty()) {
            const Building &before = result.m_buildings.constLast();
            const bool samePlace = before.heightM == building.heightM && before.wallRgb == building.wallRgb
                                   && before.roofRgb == building.roofRgb && before.baseM == building.baseM;
            building.house = before.house + (samePlace ? 0 : 1);
        }
        result.m_buildings.append(building);
    }
    // Garden sheds and kiosks: the map gives them no height, and one drawn
    // two storeys tall stood by the road like a chimney.
    constexpr double kSmallestHouseM2 = 30.0;
    constexpr double kUnknownHeightM = 8.0;   // build_scenery.py's building_height()
    QHash<int, double> houseAreaM2;
    for (const Building &building : std::as_const(result.m_buildings))
        houseAreaM2[building.house] += building.areaM2();
    result.m_buildings.removeIf([&](const Building &building) {
        return building.heightM <= kUnknownHeightM && houseAreaM2.value(building.house) < kSmallestHouseM2;
    });
    for (const auto &value : scenery.value(QStringLiteral("landmarks")).toArray()) {
        const QJsonObject object = value.toObject();
        Landmark landmark;
        landmark.kind = object.value(QStringLiteral("kind")).toString();
        landmark.position = QPointF(object.value(QStringLiteral("x")).toDouble(), object.value(QStringLiteral("y")).toDouble());
        landmark.heightM = object.value(QStringLiteral("height")).toDouble();
        landmark.number = object.value(QStringLiteral("number")).toInt();
        landmark.elevationM = object.value(QStringLiteral("elevation")).toInt();
        landmark.text = object.value(QStringLiteral("text")).toString();
        landmark.baseM = result.heightAt(landmark.position);
        landmark.clearM = landmarkClearM(landmark.kind);
        if (const QJsonValue bearing = object.value(QStringLiteral("bearing")); bearing.isDouble())
            landmark.bearingDeg = bearing.toDouble();
        result.m_landmarks.append(landmark);
    }
    const QJsonObject road = scenery.value(QStringLiteral("road")).toObject();
    result.m_roadStepM = std::max(1.0, road.value(QStringLiteral("step")).toDouble(20.0));
    const QJsonArray snowPoles = road.value(QStringLiteral("snowPoles")).toArray();
    if (snowPoles.size() == 2)
        result.m_snowPolesM = {snowPoles.at(0).toDouble(), snowPoles.at(1).toDouble()};
    const QJsonArray whiteFences = road.value(QStringLiteral("whiteFences")).toArray();
    for (const QJsonValue run : whiteFences)
        result.m_whiteFencesM.append({run.toArray().at(0).toDouble(), run.toArray().at(1).toDouble()});
    const QByteArray barriers = unpack(road.value(QStringLiteral("barriers")));
    result.m_barriers = QVector<quint8>(barriers.cbegin(), barriers.cend());
    // The map leaves short holes in a rail or wall (a stretch it lost, a
    // bend drawn in pieces): one runs on through a hole up to this long.
    constexpr double kLongestHoleM = 60.0;
    const auto longestHole = static_cast<qsizetype>(kLongestHoleM / result.m_roadStepM);
    const qsizetype samples = result.m_barriers.size() / 2;
    for (const qsizetype side : {0, 1}) {
        qsizetype lastBarrier = -1;
        for (qsizetype sample = 0; sample < samples; ++sample) {
            const quint8 here = result.m_barriers.at(sample * 2 + side);
            if (here == 0)
                continue;
            if (lastBarrier >= 0 && sample - lastBarrier - 1 <= longestHole && result.m_barriers.at(lastBarrier * 2 + side) == here)
                for (qsizetype hole = lastBarrier + 1; hole < sample; ++hole)
                    result.m_barriers[hole * 2 + side] = here;
            lastBarrier = sample;
        }
    }
    // Mapped street lamps stand as little as 13 m apart (a seafront's on
    // both sides): drawn with their heads, so many read as a fence of
    // posts. One every 28 m or so, as a street's lighting looks.
    constexpr double kLampsApartM = 28.0;
    for (const auto &value : road.value(QStringLiteral("lamps")).toArray()) {
        const QJsonArray pair = value.toArray();
        const QPointF position(pair.at(0).toDouble(), pair.at(1).toDouble());
        const bool crowded = std::any_of(result.m_lamps.cbegin(), result.m_lamps.cend(), [&position](const Lamp &kept) {
            return QLineF(kept.position, position).length() < kLampsApartM;
        });
        if (!crowded)
            result.m_lamps.append({position, result.heightAt(position)});
    }
    for (const auto &value : scenery.value(QStringLiteral("shops")).toArray()) {
        // [x, y, kind]
        const QJsonArray row = value.toArray();
        if (row.size() >= 3)
            result.m_shops.append({QPointF(row.at(0).toDouble(), row.at(1).toDouble()), row.at(2).toInt()});
    }
    for (const auto &value : scenery.value(QStringLiteral("trees")).toArray()) {
        // [x, y, height or 0, kind: 0 broadleaf, 1 conifer, 2 plane tree]
        const QJsonArray row = value.toArray();
        if (row.size() < 4)
            continue;
        MappedTree tree;
        tree.position = QPointF(row.at(0).toDouble(), row.at(1).toDouble());
        tree.heightM = row.at(2).toDouble();
        tree.conifer = row.at(3).toInt() == 1;
        tree.plane = row.at(3).toInt() == 2;
        tree.baseM = result.heightAt(tree.position);
        result.m_treeCells[cellKey(cellOf(tree.position.x()), cellOf(tree.position.y()))].append(
            static_cast<int>(result.m_mappedTrees.size()));
        result.m_mappedTrees.append(tree);
    }
    for (qsizetype index = 0; index < result.m_buildings.size(); ++index) {
        QRectF box;
        for (const QPointF &corner : result.m_buildings.at(index).footprint)
            box = box.isNull() ? QRectF(corner, QSizeF(0.01, 0.01)) : box.united(QRectF(corner, QSizeF(0.01, 0.01)));
        for (int x = cellOf(box.left()); x <= cellOf(box.right()); ++x)
            for (int y = cellOf(box.top()); y <= cellOf(box.bottom()); ++y)
                result.m_buildingCells[cellKey(x, y)].append(static_cast<int>(index));
    }
    return result;
}

bool Surroundings::nearMappedTree(const QPointF &mapMetres, double radiusM) const
{
    for (int x = cellOf(mapMetres.x() - radiusM); x <= cellOf(mapMetres.x() + radiusM); ++x)
        for (int y = cellOf(mapMetres.y() - radiusM); y <= cellOf(mapMetres.y() + radiusM); ++y) {
            const auto cell = m_treeCells.constFind(cellKey(x, y));
            if (cell == m_treeCells.cend())
                continue;
            for (const int index : *cell) {
                const QPointF offset = m_mappedTrees.at(index).position - mapMetres;
                if (offset.x() * offset.x() + offset.y() * offset.y() <= radiusM * radiusM)
                    return true;
            }
        }
    return false;
}

int Surroundings::mappedTreesNear(const QPointF &mapMetres, double radiusM, int enough) const
{
    int found = 0;
    for (int x = cellOf(mapMetres.x() - radiusM); x <= cellOf(mapMetres.x() + radiusM); ++x)
        for (int y = cellOf(mapMetres.y() - radiusM); y <= cellOf(mapMetres.y() + radiusM); ++y) {
            const auto cell = m_treeCells.constFind(cellKey(x, y));
            if (cell == m_treeCells.cend())
                continue;
            for (const int index : *cell) {
                const QPointF offset = m_mappedTrees.at(index).position - mapMetres;
                if (offset.x() * offset.x() + offset.y() * offset.y() <= radiusM * radiusM && ++found >= enough)
                    return found;
            }
        }
    return found;
}

bool Surroundings::nearBuilding(const QPointF &mapMetres, double marginM) const
{
    // A landmark drawn in full keeps the ground around it clear, as its map
    // building did.
    for (const Landmark &landmark : m_landmarks)
        if (landmark.clearM > 0.0 && QLineF(landmark.position, mapMetres).length() < landmark.clearM + marginM)
            return true;
    for (const Landmark &landmark : m_landmarks) {
        if (!landmark.bearingDeg)
            continue;
        const QPointF from = landmark.alongAndRight(mapMetres);
        const double alongM = std::abs(from.x());
        if (landmark.kind == QLatin1String("racetrack")) {
            constexpr double kOutsideRailM = kTrackBendM + kTrackHalfWidthM;
            if (std::hypot(std::max(0.0, alongM - kTrackHalfStraightM), from.y()) < kOutsideRailM + 1.0 + marginM)
                return true;
        } else if (landmark.kind == QLatin1String("avenue")) {
            if (alongM < kAvenueHalfLengthM && std::abs(from.y()) < kAvenueHalfWidthM + marginM)
                return true;
        } else if (landmark.kind == QLatin1String("grandstand") && alongM < 0.5 * kGrandstandLengthShare * landmark.heightM + marginM && std::abs(from.y()) < 0.75 * landmark.heightM + marginM) {
            return true;
        }
    }
    for (int x = cellOf(mapMetres.x() - marginM); x <= cellOf(mapMetres.x() + marginM); ++x)
        for (int y = cellOf(mapMetres.y() - marginM); y <= cellOf(mapMetres.y() + marginM); ++y) {
            const auto cell = m_buildingCells.constFind(cellKey(x, y));
            if (cell == m_buildingCells.cend())
                continue;
            for (const int index : *cell) {
                // Inside the convex footprint, or within the margin of one of its walls.
                const QVector<QPointF> &footprint = m_buildings.at(index).footprint;
                bool inside = true;
                for (qsizetype corner = 0; corner < footprint.size(); ++corner) {
                    const QPointF a = footprint.at(corner);
                    const QPointF ab = footprint.at((corner + 1) % footprint.size()) - a;
                    const double lengthSq = ab.x() * ab.x() + ab.y() * ab.y();
                    if (lengthSq <= 0.0)
                        continue;
                    const QPointF ap = mapMetres - a;
                    inside = inside && ab.x() * ap.y() - ab.y() * ap.x() >= 0.0;
                    const double t = std::clamp((ap.x() * ab.x() + ap.y() * ab.y()) / lengthSq, 0.0, 1.0);
                    const QPointF nearest = a + ab * t;
                    if (std::hypot(mapMetres.x() - nearest.x(), mapMetres.y() - nearest.y()) < marginM)
                        return true;
                }
                if (inside)
                    return true;
            }
        }
    return false;
}

QVector<float> Surroundings::readHeights(const QJsonValue &packed, const Grid &grid, double unitM)
{
    // Each row holds differences from the cell to its west.
    const qsizetype cells = static_cast<qsizetype>(grid.cols) * grid.rows;
    const QByteArray deltas = unpack(packed);
    if (deltas.size() != cells * 2)
        return {};
    QVector<float> heights(cells);
    const auto *raw = reinterpret_cast<const uchar *>(deltas.constData());
    for (int row = 0; row < grid.rows; ++row) {
        int height = 0;
        for (int col = 0; col < grid.cols; ++col) {
            const qsizetype index = static_cast<qsizetype>(row) * grid.cols + col;
            height += qFromLittleEndian<qint16>(raw + index * 2);
            heights[index] = static_cast<float>(height * unitM);
        }
    }
    return heights;
}

// The map calls the Ventoux wooded up to the bare summit. In truth the woods
// break up from about Chalet Reynard: scree between stands of pines, low
// scrub at their edges, then only stones.
void Surroundings::bareTheHeights(const QVector<float> &heights, QVector<quint8> &cover, const Grid &grid)
{
    constexpr double kWoodsEndM = 1370.0;
    constexpr double kAllBareM = 1600.0;
    constexpr double kBareAtFirst = 0.35;
    constexpr double kScrubShare = 0.11;
    auto corner = [](qint64 x, qint64 y, int salt) {
        quint64 mixed = static_cast<quint64>(x * 92821 + y * 68917) * 0x9E3779B97F4A7C15ULL + static_cast<quint64>(salt);
        mixed ^= mixed >> 31;
        mixed *= 0x94D049BB133111EBULL;
        mixed ^= mixed >> 29;
        return static_cast<double>(mixed & 0xffff) / 65535.0;
    };
    auto field = [&corner](double x, double y, double cellM, int salt) {
        const double column = std::floor(x / cellM);
        const double row = std::floor(y / cellM);
        const double shareX = x / cellM - column;
        const double shareY = y / cellM - row;
        const auto cellX = static_cast<qint64>(column);
        const auto cellY = static_cast<qint64>(row);
        const double south = std::lerp(corner(cellX, cellY, salt), corner(cellX + 1, cellY, salt), shareX);
        const double north = std::lerp(corner(cellX, cellY + 1, salt), corner(cellX + 1, cellY + 1, salt), shareX);
        return std::lerp(south, north, shareY);
    };
    for (int row = 0; row < grid.rows; ++row)
        for (int col = 0; col < grid.cols; ++col) {
            const qsizetype cell = static_cast<qsizetype>(row) * grid.cols + col;
            const auto here = static_cast<Cover>(cover.at(cell));
            if (heights.at(cell) < kWoodsEndM || (here != Cover::Forest && here != Cover::Conifer && here != Cover::Meadow && here != Cover::Unknown))
                continue;
            const double x = grid.x0 + col * grid.step;
            const double y = grid.y0 + row * grid.step;
            const double stand = 0.6 * field(x, y, 48.0, 1) + 0.4 * field(x, y, 17.0, 2);
            const double bare = kBareAtFirst + (1.0 - kBareAtFirst) * std::min(1.0, (heights.at(cell) - kWoodsEndM) / (kAllBareM - kWoodsEndM));
            if (stand < bare)
                cover[cell] = static_cast<quint8>(Cover::Rock);
            else if (stand < bare + kScrubShare)
                cover[cell] = static_cast<quint8>(Cover::Scrub);
        }
}

// The fine grid loses a narrows thinner than about two of its cells, so a
// bridge over one stood on grass: the cells along a bridge's span and
// either side of it are water, and levelWater() sets them to the lake.
void Surroundings::wetUnderBridges(const QJsonArray &landmarks, QVector<quint8> &cover, const Grid &grid)
{
    constexpr double kWaterAlongM = 14.5;
    constexpr double kWaterBesideM = 18.0;
    const double bearing = qDegreesToRadians(kBowBridgeBearingDeg);
    const QPointF along(std::sin(bearing), std::cos(bearing));
    for (const auto &value : landmarks) {
        const QJsonObject object = value.toObject();
        if (object.value(QStringLiteral("kind")).toString() != QLatin1String("bowbridge"))
            continue;
        const QPointF middle(object.value(QStringLiteral("x")).toDouble(), object.value(QStringLiteral("y")).toDouble());
        for (int row = 0; row < grid.rows; ++row)
            for (int col = 0; col < grid.cols; ++col) {
                const QPointF offset = QPointF(grid.x0 + (col + 0.5) * grid.step, grid.y0 + (row + 0.5) * grid.step) - middle;
                const double alongM = offset.x() * along.x() + offset.y() * along.y();
                const double besideM = offset.x() * along.y() - offset.y() * along.x();
                if (std::abs(alongM) < kWaterAlongM && std::abs(besideM) < kWaterBesideM)
                    cover[static_cast<qsizetype>(row) * grid.cols + col] = static_cast<quint8>(Cover::Water);
            }
    }
}

QPointF Surroundings::Landmark::alongAndRight(const QPointF &mapMetres) const
{
    const double bearing = qDegreesToRadians(bearingDeg.value_or(0.0));
    const QPointF offset = mapMetres - position;
    return {offset.x() * std::sin(bearing) + offset.y() * std::cos(bearing), offset.x() * std::cos(bearing) - offset.y() * std::sin(bearing)};
}

void Surroundings::layRacecourses(const QJsonArray &landmarks, QVector<float> &heights, QVector<quint8> &cover, const Grid &grid)
{
    constexpr double kLevelAlongM = kTrackHalfStraightM + kTrackBendM + kTrackHalfWidthM + 4.0;
    constexpr double kLevelBesideM = kTrackBendM + kTrackHalfWidthM + 4.0;
    constexpr double kEaseM = 10.0;          // back to the lie of the land over this much
    constexpr double kOpenAlongM = 230.0;    // no wood between the road and the horses
    constexpr double kOpenOnM = 125.0;
    constexpr double kOpenRightM = 58.0;
    constexpr double kOpenLeftM = 75.0;
    for (const auto &value : landmarks) {
        const QJsonObject object = value.toObject();
        if (object.value(QStringLiteral("kind")).toString() != QLatin1String("racetrack"))
            continue;
        Landmark track;
        track.position = QPointF(object.value(QStringLiteral("x")).toDouble(), object.value(QStringLiteral("y")).toDouble());
        track.bearingDeg = object.value(QStringLiteral("bearing")).toDouble();
        auto eachCell = [&](const auto &visit) {
            for (int row = 0; row < grid.rows; ++row)
                for (int col = 0; col < grid.cols; ++col)
                    visit(static_cast<qsizetype>(row) * grid.cols + col,
                          track.alongAndRight(QPointF(grid.x0 + col * grid.step, grid.y0 + row * grid.step)));
        };
        const double levelM = object.value(QStringLiteral("level")).toDouble();
        eachCell([&](qsizetype cell, const QPointF &from) {
            const double outM = std::max({0.0, std::abs(from.x()) - kLevelAlongM, std::abs(from.y()) - kLevelBesideM});
            if (outM < kEaseM)
                heights[cell] = static_cast<float>(levelM + (heights.at(cell) - levelM) * outM / kEaseM);
            const auto here = static_cast<Cover>(cover.at(cell));
            if (from.x() > -kOpenAlongM && from.x() < kOpenOnM && from.y() < kOpenRightM && from.y() > -kOpenLeftM && (here == Cover::Forest || here == Cover::Conifer || here == Cover::Scrub))
                cover[cell] = static_cast<quint8>(Cover::Park);
        });
    }
}

void Surroundings::layAvenues()
{
    constexpr double kEaseM = 10.0;
    const Grid &grid = m_roadside;
    const QVector<float> before = m_roadsideHeights;
    auto cellAt = [&grid](const QPointF &at) {
        const int col = std::clamp(static_cast<int>(std::floor((at.x() - grid.x0) / grid.step)), 0, grid.cols - 1);
        const int row = std::clamp(static_cast<int>(std::floor((at.y() - grid.y0) / grid.step)), 0, grid.rows - 1);
        return static_cast<qsizetype>(row) * grid.cols + col;
    };
    for (const Landmark &avenue : std::as_const(m_landmarks)) {
        if (avenue.kind != QLatin1String("avenue"))
            continue;
        const double bearing = qDegreesToRadians(avenue.bearingDeg.value_or(0.0));
        const QPointF along(std::sin(bearing), std::cos(bearing));
        const QPointF right(along.y(), -along.x());
        const double startM = before.at(cellAt(avenue.position - along * kAvenueHalfLengthM));
        const double endM = before.at(cellAt(avenue.position + along * kAvenueHalfLengthM));
        for (int row = 0; row < grid.rows; ++row)
            for (int col = 0; col < grid.cols; ++col) {
                // A cell's height is that of its middle.
                const QPointF from = avenue.alongAndRight(QPointF(grid.x0 + (col + 0.5) * grid.step, grid.y0 + (row + 0.5) * grid.step));
                const double outM = std::max(0.0, std::abs(from.y()) - kAvenueHalfWidthM - 1.2 * grid.step);
                if (std::abs(from.x()) > kAvenueHalfLengthM + 0.75 * grid.step || outM >= kEaseM)
                    continue;
                float &height = m_roadsideHeights[static_cast<qsizetype>(row) * grid.cols + col];
                const double paved = startM + (endM - startM) * (0.5 + 0.5 * from.x() / kAvenueHalfLengthM);
                height = static_cast<float>(paved + (height - paved) * outM / kEaseM);
            }
        constexpr int kLengths = 60;
        constexpr int kWidths = 4;
        for (int length = -kLengths; length <= kLengths; ++length)
            for (int width = -kWidths; width <= kWidths; ++width)
                m_roadsideCover[cellAt(avenue.position + along * (kAvenueHalfLengthM * length / kLengths) + right * (kAvenueHalfWidthM * width / kWidths))]
                    = static_cast<quint8>(Cover::Town);
    }
}

void Surroundings::layBackShoreCliffs(QVector<float> &heights, const QVector<quint8> &cover, const Grid &grid)
{
    constexpr double kSteepest = 1.7;   // about 60 degrees
    const auto straightM = static_cast<float>(kSteepest * grid.step);
    const auto slantM = static_cast<float>(kSteepest * grid.step * M_SQRT2);
    // How high the ground may stand, from the nearest water up: one sweep each way over the grid.
    QVector<float> highest(heights.size(), std::numeric_limits<float>::infinity());
    for (qsizetype cell = 0; cell < heights.size(); ++cell)
        if (cover.at(cell) == static_cast<quint8>(Cover::Water))
            highest[cell] = heights.at(cell);
    auto sweep = [&](int towards) {
        const int firstRow = towards > 0 ? 0 : grid.rows - 1, firstCol = towards > 0 ? 0 : grid.cols - 1;
        for (int row = firstRow; row >= 0 && row < grid.rows; row += towards)
            for (int col = firstCol; col >= 0 && col < grid.cols; col += towards) {
                float &here = highest[static_cast<qsizetype>(row) * grid.cols + col];
                auto from = [&](int nearCol, int nearRow, float riseM) {
                    if (nearCol >= 0 && nearRow >= 0 && nearCol < grid.cols && nearRow < grid.rows)
                        here = std::min(here, highest.at(static_cast<qsizetype>(nearRow) * grid.cols + nearCol) + riseM);
                };
                from(col - towards, row, straightM);
                from(col, row - towards, straightM);
                from(col - towards, row - towards, slantM);
                from(col + towards, row - towards, slantM);
            }
    };
    sweep(1);
    sweep(-1);
    for (qsizetype cell = 0; cell < heights.size(); ++cell)
        heights[cell] = std::min(heights.at(cell), highest.at(cell));
    // Then the crest: no cell of it alone far over those round it.
    const auto aloneM = static_cast<float>(0.25 * grid.step);
    for (int pass = 0; pass < 8; ++pass) {
        const QVector<float> before = heights;
        for (int row = 1; row + 1 < grid.rows; ++row)
            for (int col = 1; col + 1 < grid.cols; ++col) {
                const qsizetype cell = static_cast<qsizetype>(row) * grid.cols + col;
                const float roundM = (before.at(cell - 1) + before.at(cell + 1) + before.at(cell - grid.cols) + before.at(cell + grid.cols)) / 4.0f;
                if (std::isfinite(highest.at(cell)) && before.at(cell) > roundM + aloneM)
                    heights[cell] = roundM + aloneM;
            }
    }
}

void Surroundings::levelWater(QVector<float> &heights, QVector<quint8> &cover, const Grid &grid)
{
    const auto water = static_cast<quint8>(Cover::Water);
    if (std::find(cover.cbegin(), cover.cend(), water) == cover.cend())
        return;
    constexpr double kLongestTileM = 320.0;      // water is level over this, or over less where it falls...
    constexpr double kShortestTileM = 60.0;
    constexpr double kFallPerTileM = 1.5;        // ...this much along it
    constexpr float kHillside = 0.06f;           // the ground's slope under most of it: a lake's is under 0.055
    constexpr float kOffLevelM = 3.0f;           // on a hillside, ground this far from the water's level is dry
    constexpr double kLakeFill = 0.2;            // a lake fills this much of the square round it, a river less
    constexpr float kLakeCoreM = 1.5f;           // and its lowest two fifths lie this level, whatever its shores do
    constexpr float kLakeShoreM = 9.0f;          // the elevation data smears a lake's bank this far up its shore cells
    constexpr double kSteepestFall = 0.03;       // of a river
    constexpr float kTallestDamM = 3.0f;         // of the bank raised to hold it
    constexpr float kLipM = 0.2f;                // the bank over the water
    constexpr float kTallestCutM = 4.0f;         // of the bank down to it
    auto at = [&grid](int col, int row) { return static_cast<qsizetype>(row) * grid.cols + col; };
    const std::array<std::array<int, 2>, 4> kSides{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
    auto eachSide = [&](qsizetype cell, const auto &visit) {
        const int col = static_cast<int>(cell % grid.cols);
        const int row = static_cast<int>(cell / grid.cols);
        for (const auto &[stepCol, stepRow] : kSides)
            if (col + stepCol >= 0 && row + stepRow >= 0 && col + stepCol < grid.cols && row + stepRow < grid.rows)
                visit(at(col + stepCol, row + stepRow));
    };

    const QVector<float> ground = heights;
    auto slopeAt = [&](qsizetype cell) {
        const int col = static_cast<int>(cell % grid.cols);
        const int row = static_cast<int>(cell / grid.cols);
        auto across = [&](int lowCol, int lowRow, int highCol, int highRow) {
            const int apart = std::max(1, highCol - lowCol + highRow - lowRow);
            return (ground.at(at(highCol, highRow)) - ground.at(at(lowCol, lowRow))) / static_cast<float>(apart * grid.step);
        };
        return std::hypot(across(std::max(0, col - 1), row, std::min(grid.cols - 1, col + 1), row),
                          across(col, std::max(0, row - 1), col, std::min(grid.rows - 1, row + 1)));
    };
    QVector<bool> seen(cover.size(), false);
    QVector<qsizetype> dry;
    for (qsizetype start = 0; start < cover.size(); ++start) {
        if (cover.at(start) != water || seen.at(start))
            continue;
        // One body of water: every cell joined to this one.
        std::vector<qsizetype> body{start};
        seen[start] = true;
        for (std::size_t next = 0; next < body.size(); ++next)
            eachSide(body.at(next), [&](qsizetype side) {
                if (cover.at(side) == water && !seen.at(side)) {
                    seen[side] = true;
                    body.push_back(side);
                }
            });
        // Its level, tile by tile: under the middle, as the shores' cells
        // carry some of the bank's height.
        struct Tile {
            std::vector<float> ground;
            float level = 0.0f;
        };
        std::unordered_map<int, Tile> tiles;
        auto levelOf = [](std::vector<float> &values) {
            const auto low = values.begin() + static_cast<std::ptrdiff_t>(values.size() * 2 / 5);
            std::nth_element(values.begin(), low, values.end());
            return *low;
        };
        int minCol = grid.cols, maxCol = 0, minRow = grid.rows, maxRow = 0;
        std::vector<float> all;
        all.reserve(body.size());
        for (const qsizetype cell : body) {
            const int col = static_cast<int>(cell % grid.cols);
            const int row = static_cast<int>(cell / grid.cols);
            all.push_back(ground.at(cell));
            minCol = std::min(minCol, col);
            maxCol = std::max(maxCol, col);
            minRow = std::min(minRow, row);
            maxRow = std::max(maxRow, row);
        }
        auto shareOf = [&all](double share) {
            const auto nth = all.begin() + static_cast<std::ptrdiff_t>(share * static_cast<double>(all.size() - 1));
            std::nth_element(all.begin(), nth, all.end());
            return static_cast<double>(*nth);
        };
        const int extentCells = std::max(maxCol - minCol, maxRow - minRow) + 1;
        const double fall = (shareOf(0.9) - shareOf(0.1)) / (0.8 * extentCells * grid.step);
        const double tileM = std::clamp(kFallPerTileM / std::max(fall, 1e-6), kShortestTileM, kLongestTileM);
        const int tileCells = std::max(1, static_cast<int>(std::lround(tileM / grid.step)));
        const int tileCols = grid.cols / tileCells + 1;
        for (const qsizetype cell : body)
            tiles[static_cast<int>(cell / grid.cols) / tileCells * tileCols + static_cast<int>(cell % grid.cols) / tileCells]
                .ground.push_back(ground.at(cell));
        for (auto &[index, tile] : tiles)
            tile.level = levelOf(tile.ground);
        const bool lake = static_cast<double>(body.size()) >= kLakeFill * extentCells * extentCells
            && shareOf(0.4) - shareOf(0.05) <= static_cast<double>(kLakeCoreM);
        std::vector<float> level(body.size());
        if (lake || extentCells <= 2 * tileCells) {
            std::fill(level.begin(), level.end(), levelOf(all));
        } else {
            // Blended between the tiles' middles, each weighing as much water as it holds.
            for (std::size_t index = 0; index < body.size(); ++index) {
                const auto col = static_cast<int>(body.at(index) % grid.cols);
                const auto row = static_cast<int>(body.at(index) / grid.cols);
                const double across = (col + 0.5) / tileCells - 0.5;
                const double up = (row + 0.5) / tileCells - 0.5;
                const int tileCol = static_cast<int>(std::floor(across));
                const int tileRow = static_cast<int>(std::floor(up));
                double sum = 0.0;
                double weight = 0.0;
                for (int stepRow = 0; stepRow < 2; ++stepRow)
                    for (int stepCol = 0; stepCol < 2; ++stepCol) {
                        if (tileCol + stepCol < 0 || tileRow + stepRow < 0 || tileCol + stepCol >= tileCols)
                            continue;
                        const auto tile = tiles.find((tileRow + stepRow) * tileCols + tileCol + stepCol);
                        if (tile == tiles.end())
                            continue;
                        const double share = (stepCol ? across - tileCol : 1.0 - across + tileCol)
                            * (stepRow ? up - tileRow : 1.0 - up + tileRow) * static_cast<double>(tile->second.ground.size());
                        sum += share * static_cast<double>(tile->second.level);
                        weight += share;
                    }
                level[index] = weight > 1e-9 ? static_cast<float>(sum / weight) : ground.at(body.at(index));
            }
        }
        std::vector<float> slopes;
        slopes.reserve(body.size());
        for (const qsizetype cell : body)
            slopes.push_back(slopeAt(cell));
        const auto middle = slopes.begin() + static_cast<std::ptrdiff_t>(slopes.size() / 2);
        std::nth_element(slopes.begin(), middle, slopes.end());
        const bool onHillside = !lake && *middle > kHillside;
        for (std::size_t index = 0; index < body.size(); ++index) {
            const qsizetype cell = body.at(index);
            const float offLevelM = std::abs(ground.at(cell) - level.at(index));
            if ((onHillside && offLevelM > kOffLevelM) || (lake && offLevelM > kLakeShoreM))
                dry.append(cell);
            heights[cell] = level.at(index);
        }
    }
    // A river falling faster than any river with a smooth face.
    for (qsizetype cell = 0; cell < cover.size(); ++cell) {
        bool steep = false;
        if (cover.at(cell) == water)
            eachSide(cell, [&](qsizetype side) {
                steep = steep || (cover.at(side) == water && heights.at(cell) - heights.at(side) > static_cast<float>(kSteepestFall * grid.step));
            });
        if (steep)
            dry.append(cell);
    }
    auto dryUp = [&]() {
        for (const qsizetype cell : std::as_const(dry)) {
            cover[cell] = static_cast<quint8>(Cover::Meadow);
            heights[cell] = ground.at(cell);
        }
        dry.clear();
    };
    dryUp();
    auto eachAround = [&](qsizetype cell, const auto &visit) {
        const int col = static_cast<int>(cell % grid.cols);
        const int row = static_cast<int>(cell / grid.cols);
        for (int nearRow = std::max(0, row - 1); nearRow <= std::min(grid.rows - 1, row + 1); ++nearRow)
            for (int nearCol = std::max(0, col - 1); nearCol <= std::min(grid.cols - 1, col + 1); ++nearCol)
                visit(at(nearCol, nearRow));
    };
    // Ground falling well away beside it would not hold it. Drying a cell
    // bares the next one, up to where the ground does.
    do {
        dryUp();
        for (qsizetype cell = 0; cell < cover.size(); ++cell) {
            bool spills = false;
            if (cover.at(cell) == water)
                eachAround(cell, [&](qsizetype around) {
                    spills = spills || (cover.at(around) != water && heights.at(cell) - ground.at(around) > kTallestDamM);
                });
            if (spills)
                dry.append(cell);
        }
    } while (!dry.isEmpty());
    // The bank's first cell stands just over the water: lower, it would leave
    // a dip the water should have filled; higher, the water's own edge, half
    // a cell out, would climb it.
    const QVector<float> levelled = heights;
    for (qsizetype cell = 0; cell < cover.size(); ++cell) {
        if (cover.at(cell) == water)
            continue;
        float beside = -std::numeric_limits<float>::infinity();
        eachAround(cell, [&](qsizetype around) {
            if (cover.at(around) == water)
                beside = std::max(beside, levelled.at(around));
        });
        if (std::isfinite(beside))
            heights[cell] = std::max(beside + kLipM, levelled.at(cell) - kTallestCutM);
    }
}

QVector<float> Surroundings::lightOf(const QVector<float> &heights, const Grid &grid)
{
    // Sunlight from the north-west, high in the sky, on the ground's slope.
    QVector<float> light(heights.size());
    for (int row = 0; row < grid.rows; ++row)
        for (int col = 0; col < grid.cols; ++col) {
            auto at = [&](int c, int r) {
                return heights.at(static_cast<qsizetype>(std::clamp(r, 0, grid.rows - 1)) * grid.cols
                                  + std::clamp(c, 0, grid.cols - 1));
            };
            const double nx = -(at(col + 1, row) - at(col - 1, row)) / (2.0 * grid.step);
            const double ny = -(at(col, row + 1) - at(col, row - 1)) / (2.0 * grid.step);
            const double length = std::sqrt(nx * nx + ny * ny + 1.0);
            constexpr double kSunX = -0.45;
            constexpr double kSunY = 0.45;
            constexpr double kSunUp = 0.77;
            const double lit = (nx * kSunX + ny * kSunY + kSunUp) / length;
            light[static_cast<qsizetype>(row) * grid.cols + col] = static_cast<float>(std::clamp(lit, 0.0, 1.0));
        }
    return light;
}

void Surroundings::keepRoadDry(const QVector<QPointF> &road)
{
    // From the road's middle to a dry cell's: every cell fitToRoad() moves, so it never tips the water.
    constexpr double kBankM = 30.0;
    constexpr double kPuddleReachM = 60.0;   // a stray water cell this near is dried too
    const Grid &grid = m_roadside;
    if (m_roadsideCover.isEmpty() || grid.cols < 1)
        return;
    auto cellOf = [&](int col, int row) { return static_cast<qsizetype>(row) * grid.cols + col; };
    auto isWater = [&](int col, int row) {
        return col >= 0 && row >= 0 && col < grid.cols && row < grid.rows
            && static_cast<Cover>(m_roadsideCover.at(cellOf(col, row))) == Cover::Water;
    };
    // The water cells within \a reachM of the road that \a dry picks
    // (given the cell and its distance), each turned to the land cover most
    // common round it (parkland if none).
    auto dryWhere = [&](double reachM, const auto &dry) {
        const int reach = static_cast<int>(std::ceil(reachM / grid.step));
        QVector<double> nearestM(m_roadsideCover.size(), std::numeric_limits<double>::infinity());
        QVector<qsizetype> wet;
        for (const QPointF &point : road) {
            const int pointCol = static_cast<int>(std::floor((point.x() - grid.x0) / grid.step));
            const int pointRow = static_cast<int>(std::floor((point.y() - grid.y0) / grid.step));
            for (int row = std::max(0, pointRow - reach); row <= std::min(grid.rows - 1, pointRow + reach); ++row)
                for (int col = std::max(0, pointCol - reach); col <= std::min(grid.cols - 1, pointCol + reach); ++col) {
                    if (!isWater(col, row))
                        continue;
                    const qsizetype cell = cellOf(col, row);
                    const QPointF middle(grid.x0 + (col + 0.5) * grid.step, grid.y0 + (row + 0.5) * grid.step);
                    const double fromRoadM = std::hypot(middle.x() - point.x(), middle.y() - point.y());
                    if (std::isinf(nearestM.at(cell)))
                        wet.append(cell);
                    nearestM[cell] = std::min(nearestM.at(cell), fromRoadM);
                }
        }
        QVector<quint8> dried = m_roadsideCover;
        for (const qsizetype cell : std::as_const(wet)) {
            const int col = static_cast<int>(cell % grid.cols);
            const int row = static_cast<int>(cell / grid.cols);
            if (nearestM.at(cell) > reachM || !dry(col, row, nearestM.at(cell)))
                continue;
            std::array<int, 256> votes{};
            int best = -1;
            for (int nearRow = std::max(0, row - 2); nearRow <= std::min(grid.rows - 1, row + 2); ++nearRow)
                for (int nearCol = std::max(0, col - 2); nearCol <= std::min(grid.cols - 1, col + 2); ++nearCol) {
                    const quint8 cover = m_roadsideCover.at(cellOf(nearCol, nearRow));
                    if (static_cast<Cover>(cover) == Cover::Water)
                        continue;
                    ++votes.at(cover);
                    if (best < 0 || votes.at(cover) > votes.at(static_cast<std::size_t>(best)))
                        best = cover;
                }
            dried[cell] = best >= 0 ? static_cast<quint8>(best) : static_cast<quint8>(Cover::Park);
        }
        m_roadsideCover = dried;
    };
    dryWhere(kBankM, [](int, int, double) { return true; });
    // Then what the bank cut off from its pond or river: a lone cell or two.
    dryWhere(kPuddleReachM, [&](int col, int row, double) {
        return static_cast<int>(isWater(col - 1, row)) + static_cast<int>(isWater(col + 1, row))
            + static_cast<int>(isWater(col, row - 1)) + static_cast<int>(isWater(col, row + 1)) <= 1;
    });
}

void Surroundings::lowerShores()
{
    constexpr float kLipM = 0.2f;   // as levelWater() left it, before the ground was fitted to the road
    const Grid &grid = m_roadside;
    if (m_roadsideCover.isEmpty() || grid.cols < 1)
        return;
    const auto water = static_cast<quint8>(Cover::Water);
    for (int row = 0; row < grid.rows; ++row)
        for (int col = 0; col < grid.cols; ++col) {
            const qsizetype cell = static_cast<qsizetype>(row) * grid.cols + col;
            if (m_roadsideCover.at(cell) == water)
                continue;
            float besideM = -std::numeric_limits<float>::infinity();
            for (int nearRow = std::max(0, row - 1); nearRow <= std::min(grid.rows - 1, row + 1); ++nearRow)
                for (int nearCol = std::max(0, col - 1); nearCol <= std::min(grid.cols - 1, col + 1); ++nearCol) {
                    const qsizetype near = static_cast<qsizetype>(nearRow) * grid.cols + nearCol;
                    if (m_roadsideCover.at(near) == water)
                        besideM = std::max(besideM, m_roadsideHeights.at(near));
                }
            if (std::isfinite(besideM))
                m_roadsideHeights[cell] = std::min(m_roadsideHeights.at(cell), besideM + kLipM);
        }
}

void Surroundings::stillWater(const QVector<QPointF> &route, double levelM)
{
    const Grid &grid = m_roadside;
    if (m_roadsideCover.isEmpty() || grid.cols < 1)
        return;
    const auto water = static_cast<quint8>(Cover::Water);
    auto cellOf = [&grid](int col, int row) { return static_cast<qsizetype>(row) * grid.cols + col; };
    QVector<bool> still(m_roadsideCover.size(), false);
    QVector<QPoint> todo;
    for (const QPointF &point : route) {
        const int col = static_cast<int>(std::floor((point.x() - grid.x0) / grid.step));
        const int row = static_cast<int>(std::floor((point.y() - grid.y0) / grid.step));
        if (col >= 0 && row >= 0 && col < grid.cols && row < grid.rows && m_roadsideCover.at(cellOf(col, row)) == water
            && !still.at(cellOf(col, row))) {
            still[cellOf(col, row)] = true;
            todo.append(QPoint(col, row));
        }
    }
    const std::array<QPoint, 4> kSides{QPoint(-1, 0), QPoint(1, 0), QPoint(0, -1), QPoint(0, 1)};
    while (!todo.isEmpty()) {
        const QPoint cell = todo.takeLast();
        for (const QPoint &side : kSides) {
            const QPoint next = cell + side;
            if (next.x() < 0 || next.y() < 0 || next.x() >= grid.cols || next.y() >= grid.rows)
                continue;
            const qsizetype at = cellOf(next.x(), next.y());
            if (still.at(at) || m_roadsideCover.at(at) != water)
                continue;
            still[at] = true;
            todo.append(next);
        }
    }
    const auto level = static_cast<float>(levelM);
    for (int row = 0; row < grid.rows; ++row)
        for (int col = 0; col < grid.cols; ++col) {
            const qsizetype at = cellOf(col, row);
            if (still.at(at)) {
                m_roadsideHeights[at] = level;
                continue;
            }
            // The bank's first cell a lip just over the water (a basin's
            // edge): higher, the ground sampled between the cells would
            // slope up out of the water well before the shore.
            constexpr float kLipM = 0.3f;
            for (const QPoint &side : kSides) {
                const int nextCol = col + side.x(), nextRow = row + side.y();
                if (nextCol >= 0 && nextRow >= 0 && nextCol < grid.cols && nextRow < grid.rows && still.at(cellOf(nextCol, nextRow))) {
                    m_roadsideHeights[at] = level + kLipM;
                    break;
                }
            }
        }
    // The coarse ground under the same water, where the fine grid has it.
    for (int row = 0; row < m_terrain.rows; ++row)
        for (int col = 0; col < m_terrain.cols; ++col) {
            const QPointF middle(m_terrain.x0 + (col + 0.5) * m_terrain.step, m_terrain.y0 + (row + 0.5) * m_terrain.step);
            if (!grid.contains(middle))
                continue;
            const int fineCol = std::clamp(static_cast<int>((middle.x() - grid.x0) / grid.step), 0, grid.cols - 1);
            const int fineRow = std::clamp(static_cast<int>((middle.y() - grid.y0) / grid.step), 0, grid.rows - 1);
            if (still.at(cellOf(fineCol, fineRow)))
                m_heights[static_cast<qsizetype>(row) * m_terrain.cols + col] = level;
        }
    m_light = lightOf(m_heights, m_terrain);
    m_roadsideLight = lightOf(m_roadsideHeights, grid);
    bakeColours();
}

void Surroundings::fitToRoad(const QVector<QPointF> &road, const QVector<double> &roadHeightsM)
{
    // Pulls the four cells under each road point towards it, a few passes:
    // ground over the road is lowered to just under it; ground well below
    // (the road on an embankment) is raised, but never over any road near by,
    // or the slope under a hairpin's upper leg would rise over the lower one.
    // To the road's own level: the bench grid along it keeps the ground from
    // showing through the asphalt (benchRoad).
    constexpr double kUnderRoadM = 0.0;
    constexpr double kBelowAllowedM = 0.6;
    constexpr double kCapReachM = 30.0;
    constexpr double kCapFlatM = 2.0;
    constexpr double kCapBankSlope = 0.4;
    constexpr int kPasses = 16;
    constexpr int kLowerOnlyPasses = 6;
    const Grid &grid = m_roadside;
    if (road.size() != roadHeightsM.size() || m_roadsideHeights.isEmpty())
        return;
    QVector<double> cap(m_roadsideHeights.size(), std::numeric_limits<double>::infinity());
    const int reachCells = static_cast<int>(std::ceil(kCapReachM / grid.step));
    for (qsizetype index = 0; index < road.size(); ++index) {
        const QPointF &point = road.at(index);
        const int col = static_cast<int>(std::floor((point.x() - grid.x0) / grid.step - 0.5));
        const int row = static_cast<int>(std::floor((point.y() - grid.y0) / grid.step - 0.5));
        for (int r = std::max(0, row - reachCells); r <= std::min(grid.rows - 1, row + reachCells + 1); ++r)
            for (int c = std::max(0, col - reachCells); c <= std::min(grid.cols - 1, col + reachCells + 1); ++c) {
                const QPointF cell(grid.x0 + (c + 0.5) * grid.step, grid.y0 + (r + 0.5) * grid.step);
                const QPointF offset = cell - point;
                if (offset.x() * offset.x() + offset.y() * offset.y() > kCapReachM * kCapReachM)
                    continue;
                // A bank may rise away from a road: a flat cap at the lower
                // road's height left a road next to it, a few metres up, on
                // a tall embankment (Mont-Royal at 0.5 km).
                const double awayM = std::max(0.0, std::hypot(offset.x(), offset.y()) - kCapFlatM);
                double &capM = cap[static_cast<qsizetype>(r) * grid.cols + c];
                capM = std::min(capM, roadHeightsM.at(index) - kUnderRoadM + kCapBankSlope * awayM);
            }
    }
    QVector<double> lower(m_roadsideHeights.size());
    QVector<double> lowerWeight(m_roadsideHeights.size());
    QVector<double> raise(m_roadsideHeights.size());
    QVector<double> raiseWeight(m_roadsideHeights.size());
    QVector<double> raiseTopM(m_roadsideHeights.size());
    for (int pass = 0; pass < kPasses; ++pass) {
        for (QVector<double> *values : {&lower, &lowerWeight, &raise, &raiseWeight})
            std::fill(values->begin(), values->end(), 0.0);
        std::fill(raiseTopM.begin(), raiseTopM.end(), -std::numeric_limits<double>::infinity());
        for (qsizetype index = 0; index < road.size(); ++index) {
            const QPointF &point = road.at(index);
            if (!grid.contains(point))
                continue;
            const double error = sampled(grid, m_roadsideHeights, point) - (roadHeightsM.at(index) - kUnderRoadM);
            const bool lowerOnly = pass >= kPasses - kLowerOnlyPasses;   // the last passes only lower
            if (error < 0.0 && (error > -kBelowAllowedM || lowerOnly))
                continue;
            const double fx = std::clamp((point.x() - grid.x0) / grid.step - 0.5, 0.0, grid.cols - 1.001);
            const double fy = std::clamp((point.y() - grid.y0) / grid.step - 0.5, 0.0, grid.rows - 1.001);
            const int col = static_cast<int>(fx);
            const int row = static_cast<int>(fy);
            const double tx = fx - col;
            const double ty = fy - row;
            const qsizetype cell = static_cast<qsizetype>(row) * grid.cols + col;
            const std::array<double, 4> share = cornerWeights(tx, ty);
            const std::array<std::pair<qsizetype, double>, 4> corners{{{cell, share[0]}, {cell + 1, share[1]},
                                                                       {cell + grid.cols, share[2]},
                                                                       {cell + grid.cols + 1, share[3]}}};
            QVector<double> &push = error > 0.0 ? lower : raise;
            QVector<double> &weight = error > 0.0 ? lowerWeight : raiseWeight;
            for (const auto &[at, w] : corners) {
                push[at] -= error * w;
                weight[at] += w;
                if (error < 0.0)
                    raiseTopM[at] = std::max(raiseTopM.at(at), roadHeightsM.at(index));
            }
        }
        for (qsizetype at = 0; at < lower.size(); ++at) {
            if (lowerWeight.at(at) > 1e-6) {
                m_roadsideHeights[at] = static_cast<float>(m_roadsideHeights.at(at) + lower.at(at) / lowerWeight.at(at));
            } else if (raiseWeight.at(at) > 1e-6) {
                // Never over the road it is raised to: a corner that hardly
                // counts under the road rose pass after pass, into a peak.
                const double raised = std::min({m_roadsideHeights.at(at) + raise.at(at) / raiseWeight.at(at), cap.at(at), raiseTopM.at(at)});
                m_roadsideHeights[at] = static_cast<float>(std::max<double>(m_roadsideHeights.at(at), raised));
            }
        }
    }
    lowerShores();
    layAvenues();
    m_roadsideLight = lightOf(m_roadsideHeights, grid);
    bakeColours();
    settleOnGround();
}

double Surroundings::Building::areaM2() const
{
    double twiceM2 = 0.0;
    for (qsizetype index = 0; index < footprint.size(); ++index) {
        const QPointF &from = footprint.at(index);
        const QPointF &to = footprint.at((index + 1) % footprint.size());
        twiceM2 += from.x() * to.y() - to.x() * from.y();
    }
    return std::abs(twiceM2) / 2.0;
}

void Surroundings::settleOnGround(bool outOfTheHill)
{
    // A landmark is drawn flat across its width: it stands on the highest
    // ground there, or the ground in front of it hid its walls.
    constexpr double kLandmarkHalfWidthM = 12.0;
    for (Landmark &landmark : m_landmarks) {
        landmark.baseM = heightAt(landmark.position);
        for (const QPointF step : {QPointF(kLandmarkHalfWidthM, 0.0), QPointF(-kLandmarkHalfWidthM, 0.0),
                                   QPointF(0.0, kLandmarkHalfWidthM), QPointF(0.0, -kLandmarkHalfWidthM)})
            landmark.baseM = std::max(landmark.baseM, heightAt(landmark.position + step));
    }
    for (Lamp &lamp : m_lamps)
        lamp.baseM = heightAt(lamp.position);
    for (MappedTree &tree : m_mappedTrees)
        tree.baseM = heightAt(tree.position);
    // The builder set each house on the ground as it was before the road was
    // settled into it; where that raised the ground, a house was buried.
    for (qsizetype first = 0; first < m_buildings.size();) {
        qsizetype end = first;
        double baseM = -std::numeric_limits<double>::max();
        double footM = std::numeric_limits<double>::max();
        for (; end < m_buildings.size() && m_buildings.at(end).house == m_buildings.at(first).house; ++end) {
            // Settled again after each change to the ground: from where it stood.
            Building &part = m_buildings[end];
            part.baseM += part.cellarM;
            part.heightM -= part.cellarM * CourseTerrainMesh::kElevationScale;
            part.cellarM = 0.0;
            double lowestM = std::numeric_limits<double>::max();
            double highestM = -std::numeric_limits<double>::max();
            for (const QPointF &corner : part.footprint) {
                const double cornerM = heightAt(corner);
                lowestM = std::min(lowestM, cornerM);
                highestM = std::max(highestM, cornerM);
            }
            baseM = std::max({baseM, part.baseM, lowestM});
            // Built up out of a steep slope, not swallowed by it.
            constexpr double kMostInTheHill = 0.35;
            constexpr double kMostRaisedM = 15.0;
            if (outOfTheHill && !part.footprint.isEmpty())
                baseM = std::max(baseM, std::min(part.baseM + kMostRaisedM, highestM - kMostInTheHill * part.heightM / CourseTerrainMesh::kElevationScale));
            footM = std::min(footM, lowestM);
        }
        footM = std::min(footM, baseM);
        // Where the ground falls away under a house (a road cut below it), it
        // has more storeys on the low side, as houses on a Ligurian hillside
        // do, rather than standing on a tall blank plinth.
        constexpr double kPlinthM = 1.0;
        const double extraM = std::max(0.0, baseM - footM - kPlinthM);
        for (qsizetype index = first; index < end; ++index) {
            Building &building = m_buildings[index];
            building.cellarM = extraM;
            building.baseM = baseM - extraM;
            building.footM = footM;
            building.heightM += extraM * CourseTerrainMesh::kElevationScale;
            // Its walls run down into the lowest ground along them too, not only
            // at the corners: a long wall can cross a dip (a road's cut, a bank).
            constexpr double kAlongWallStepM = 0.5;
            const qsizetype corners = building.footprint.size();
            for (qsizetype corner = 0; corner < corners; ++corner) {
                const QPointF from = building.footprint.at(corner);
                const QPointF to = building.footprint.at((corner + 1) % corners);
                const int steps = static_cast<int>(std::ceil(std::hypot(to.x() - from.x(), to.y() - from.y()) / kAlongWallStepM));
                for (int step = 1; step < steps; ++step)
                    building.footM = std::min(building.footM, heightAt(from + (to - from) * (static_cast<double>(step) / steps)));
            }
        }
        first = end;
    }
}

namespace {

// Gives each NaN in a square grid the value of the nearest set corner, so
// what a tile's triangles interpolate stays one road's all across it.
void fillFromNeighbours(QVector<float> &values, int side)
{
    QVector<qsizetype> frontier;
    for (qsizetype index = 0; index < values.size(); ++index)
        if (std::isfinite(values.at(index)))
            frontier.append(index);
    while (!frontier.isEmpty()) {
        QVector<qsizetype> next;
        for (const qsizetype index : std::as_const(frontier)) {
            const int col = static_cast<int>(index % side);
            const int row = static_cast<int>(index / side);
            for (const auto &[stepCol, stepRow] : {std::pair{1, 0}, std::pair{-1, 0}, std::pair{0, 1}, std::pair{0, -1}}) {
                const int toCol = col + stepCol;
                const int toRow = row + stepRow;
                if (toCol < 0 || toRow < 0 || toCol >= side || toRow >= side)
                    continue;
                const qsizetype to = static_cast<qsizetype>(toRow) * side + toCol;
                if (std::isfinite(values.at(to)))
                    continue;
                values[to] = values.at(index);
                next.append(to);
            }
        }
        frontier = next;
    }
}

// The hill over a rock cutting: the slope up from the rock's top, in real metres.
constexpr double kHillSlope = 0.4;
constexpr double kFieldSlope = 0.02;   // over Flanders' earth banks
constexpr double kEarthBankShare = 0.62;   // and how high those are beside the rock
constexpr double kHillRunM = 15.0;
// The rock over the road \a alongM along it: high and low by turns, never one even wall.
double rockTopM(double alongM, int side)
{
    auto wave = [&](double lengthM, double turn) { return std::sin(2.0 * M_PI * alongM / lengthM + turn + 2.1 * side); };
    return 2.1 + 0.6 * wave(83.0, 0.4) + 0.45 * wave(37.0, 1.9) + 0.25 * wave(19.0, 4.0);
}
// Which side of the road's point \a index \a at is on: 0 left, 1 right.
int sideOfRoad(const QVector<QPointF> &road, qsizetype index, const QPointF &at)
{
    const QPointF along = road.at(std::min(index + 1, road.size() - 1)) - road.at(std::max<qsizetype>(index - 1, 0));
    const QPointF offset = at - road.at(index);
    return along.y() * offset.x() - along.x() * offset.y() > 0.0 ? 1 : 0;
}

}   // namespace

bool Surroundings::earthBanks() const { return m_houseStyle == QLatin1String("flemish"); }
double Surroundings::hillSlope() const { return earthBanks() ? kFieldSlope : kHillSlope; }

void Surroundings::raiseHillsOverCuttings(const QVector<QPointF> &road, const QVector<double> &roadHeightsM, qsizetype lapStart, double sampleM)
{
    constexpr double kHillTopM = 11.0 + kHillRunM;   // out from the road's middle
    constexpr double kReachM = 110.0;                // the ground as it was from here on
    constexpr double kEndM = 14.0;                   // a cutting's hill comes down over its last metres
    m_cutShares.clear();
    m_cutTopsM.clear();
    m_cutStart = lapStart;
    m_cutStepM = sampleM;
    if (road.size() != roadHeightsM.size() || road.isEmpty() || m_roadsideHeights.isEmpty()
        || !m_barriers.contains(static_cast<quint8>(Barrier::RockCutting)))
        return;
    const auto endSamples = static_cast<qsizetype>(kEndM / sampleM);
    m_cutShares = QVector<float>(road.size() * 2, 0.0f);
    m_cutTopsM = QVector<float>(road.size() * 2, 0.0f);
    for (qsizetype index = 0; index < road.size(); ++index)
        for (const int side : {0, 1}) {
            int cut = 0;
            for (qsizetype near = index - endSamples; near <= index + endSamples; ++near)
                cut += barrierAt(static_cast<double>(near - lapStart) * sampleM, side == 1) == Barrier::RockCutting ? 1 : 0;
            m_cutShares[index * 2 + side] = static_cast<float>(cut) / static_cast<float>(2 * endSamples + 1);
            m_cutTopsM[index * 2 + side] = static_cast<float>((earthBanks() ? kEarthBankShare : 1.0) * rockTopM(static_cast<double>(index - lapStart) * sampleM, side));
        }
    struct Nearest {
        double awayM = std::numeric_limits<double>::infinity();
        qsizetype index = 0;
    };
    QHash<qsizetype, Nearest> cells;
    const int cellsOut = static_cast<int>(std::ceil(kReachM / m_roadside.step));
    for (qsizetype index = 0; index < road.size(); ++index) {
        if (m_cutShares.at(index * 2) <= 0.0f && m_cutShares.at(index * 2 + 1) <= 0.0f)
            continue;
        const int col = static_cast<int>((road.at(index).x() - m_roadside.x0) / m_roadside.step);
        const int row = static_cast<int>((road.at(index).y() - m_roadside.y0) / m_roadside.step);
        for (int y = std::max(0, row - cellsOut); y <= std::min(m_roadside.rows - 1, row + cellsOut); ++y)
            for (int x = std::max(0, col - cellsOut); x <= std::min(m_roadside.cols - 1, col + cellsOut); ++x) {
                const QPointF at(m_roadside.x0 + (x + 0.5) * m_roadside.step, m_roadside.y0 + (y + 0.5) * m_roadside.step);
                const double awayM = std::hypot(at.x() - road.at(index).x(), at.y() - road.at(index).y());
                Nearest &nearest = cells[static_cast<qsizetype>(y) * m_roadside.cols + x];
                if (awayM < nearest.awayM)
                    nearest = {awayM, index};
            }
    }
    for (auto cell = cells.cbegin(); cell != cells.cend(); ++cell) {
        const auto [awayM, index] = cell.value();
        const qsizetype row = cell.key() / m_roadside.cols;
        const qsizetype col = cell.key() % m_roadside.cols;
        const QPointF at(m_roadside.x0 + (static_cast<double>(col) + 0.5) * m_roadside.step, m_roadside.y0 + (static_cast<double>(row) + 0.5) * m_roadside.step);
        const double share = m_cutShares.at(index * 2 + sideOfRoad(road, index, at));
        if (share <= 0.0 || awayM >= kReachM || awayM < kHillTopM - kHillRunM || coverAt(at) == Cover::Water)
            continue;
        float &heightM = m_roadsideHeights[cell.key()];
        const double hillM = roadHeightsM.at(index) + m_cutTopsM.at(index * 2 + sideOfRoad(road, index, at)) + hillSlope() * (std::min(awayM, kHillTopM) - (kHillTopM - kHillRunM));
        const double fade = std::clamp((awayM - kHillTopM) / (kReachM - kHillTopM), 0.0, 1.0);
        heightM += static_cast<float>(std::max(0.0, hillM - heightM) * share * (1.0 - fade * fade * (3.0 - 2.0 * fade)));
    }
}

double Surroundings::cutTopAt(double lapDistanceM, bool right) const
{
    if (m_cutTopsM.isEmpty() || barrierAt(lapDistanceM, right) != Barrier::RockCutting)
        return 0.0;
    const qsizetype index = std::clamp<qsizetype>(m_cutStart + std::lround(lapDistanceM / m_cutStepM), 0, m_cutTopsM.size() / 2 - 1);
    return m_cutTopsM.at(index * 2 + (right ? 1 : 0));
}

void Surroundings::benchRoad(const QVector<QPointF> &road, const QVector<double> &roadHeightsM)
{
    constexpr double kReachM = 40.0;      // from the road's middle; the fitted ground beyond
    constexpr double kFadeM = 12.0;       // and blended back into it over this
    constexpr double kShoulderM = 4.8;    // the road and a level shoulder, from its middle; the ground may fall away beyond
    // It may rise only from where no grid triangle that reaches the road
    // (half its width, then a cell's diagonal) has a corner, or the
    // triangle's slope would cut over the asphalt's edge.
    constexpr double kCutFromM = 3.6 + 1.5 * kBenchStepM;
    // Just under the road (its depth bias covers the rest): further down,
    // every road stood on a low bank its verge sloped down from.
    constexpr double kUnderRoadM = 0.05;
    // Real metres a metre out; drawn half as steep again (about 42 and 37 degrees).
    constexpr double kCutSlope = 0.6;
    constexpr double kFillSlope = 0.5;
    constexpr double kCellM = 20.0;
    constexpr int kFineCellsATile = kBenchTileCells / 4;
    m_bench.clear();
    m_benchRoadLevel.clear();
    if (road.size() != roadHeightsM.size() || m_roadsideHeights.isEmpty() || m_roadside.cols < 2 || m_roadside.rows < 2)
        return;
    m_benchGrid = {m_roadside.x0 + m_roadside.step / 2.0 - kBenchStepM / 2.0,
                   m_roadside.y0 + m_roadside.step / 2.0 - kBenchStepM / 2.0, kBenchStepM, (m_roadside.cols - 1) * 4 + 1,
                   (m_roadside.rows - 1) * 4 + 1};
    const int tilesAcross = (m_roadside.cols - 1) / kFineCellsATile;
    const int tilesUp = (m_roadside.rows - 1) / kFineCellsATile;
    const double tileM = kBenchTileCells * kBenchStepM;
    const double firstX = m_benchGrid.x0 + kBenchStepM / 2.0;
    const double firstY = m_benchGrid.y0 + kBenchStepM / 2.0;
    QHash<qint64, QVector<int>> byCell;
    QVector<QPoint> tiles;
    QHash<qint64, bool> wanted;
    for (qsizetype index = 0; index < road.size(); ++index) {
        const QPointF &point = road.at(index);
        byCell[cellKey(static_cast<int>(std::floor(point.x() / kCellM)), static_cast<int>(std::floor(point.y() / kCellM)))]
            .append(static_cast<int>(index));
        const int fromCol = std::max(0, static_cast<int>(std::floor((point.x() - kReachM - firstX) / tileM)));
        const int toCol = std::min(tilesAcross - 1, static_cast<int>(std::floor((point.x() + kReachM - firstX) / tileM)));
        const int fromRow = std::max(0, static_cast<int>(std::floor((point.y() - kReachM - firstY) / tileM)));
        const int toRow = std::min(tilesUp - 1, static_cast<int>(std::floor((point.y() + kReachM - firstY) / tileM)));
        for (int row = fromRow; row <= toRow; ++row)
            for (int col = fromCol; col <= toCol; ++col)
                if (!wanted.contains(cellKey(col, row))) {
                    wanted.insert(cellKey(col, row), true);
                    tiles.append(QPoint(col, row));
                }
    }
    auto pointAway = [&road](const QPointF &at, int index) {
        const QPointF offset = at - road.at(index);
        return std::hypot(offset.x(), offset.y());
    };
    auto benched = [&](const QPointF &at) {
        const double fittedM = sampled(m_roadside, m_roadsideHeights, at);
        double lowM = -std::numeric_limits<double>::infinity();
        double highM = std::numeric_limits<double>::infinity();
        double lowOutM = 0.0;
        double highOutM = 0.0;
        double nearestLowM = 0.0;
        double nearestHighM = 0.0;
        double nearHighM = std::numeric_limits<double>::infinity();
        double nearestM = kReachM;
        double nearestLevelM = std::numeric_limits<double>::quiet_NaN();
        QVarLengthArray<std::pair<double, double>, 8> legs;   // each leg's distance and road level
        const int cellX = static_cast<int>(std::floor(at.x() / kCellM));
        const int cellY = static_cast<int>(std::floor(at.y() / kCellM));
        const int cellsOut = static_cast<int>(std::ceil(kReachM / kCellM));
        // Each leg once, where it passes closest: its nearest point, then the
        // segment either side. Round a hairpin the road passes about as close
        // at several points, a few metres apart in height: one leg, its nearest.
        struct Pass {
            int index;
            double closestM;
            double roadM;
        };
        QVarLengthArray<Pass, 16> passes;
        QVarLengthArray<std::pair<int, double>, 64> reachable;   // road samples its triangles could reach, and their level
        for (int y = cellY - cellsOut; y <= cellY + cellsOut; ++y)
            for (int x = cellX - cellsOut; x <= cellX + cellsOut; ++x) {
                const auto found = byCell.constFind(cellKey(x, y));
                if (found == byCell.constEnd())
                    continue;
                for (const int index : *found) {
                    const double awayM = pointAway(at, index);
                    if (awayM <= kCutFromM) {
                        // The road's surface carried out to here: up its
                        // grade (it is level across). A triangle whose corners
                        // are all under it is under it where it reaches the
                        // asphalt; under the sample's own height instead, a
                        // corner on a 10 % climb sank a metre below the road.
                        const int before = std::max(0, index - 1);
                        const int after = std::min(static_cast<int>(road.size()) - 1, index + 1);
                        const QPointF along = road.at(after) - road.at(before);
                        const double alongM = std::hypot(along.x(), along.y());
                        double surfaceM = roadHeightsM.at(index);
                        if (alongM > 1e-6) {
                            const QPointF offset = at - road.at(index);
                            const double grade = (roadHeightsM.at(after) - roadHeightsM.at(before)) / alongM;
                            surfaceM += grade * (offset.x() * along.x() + offset.y() * along.y()) / alongM;
                        }
                        reachable.append({index, surfaceM});
                    }
                    if (awayM >= kReachM || (index > 0 && pointAway(at, index - 1) <= awayM)
                        || (index + 1 < road.size() && pointAway(at, index + 1) < awayM))
                        continue;
                    double closestM = awayM;
                    double roadM = roadHeightsM.at(index);
                    for (const int other : {index - 1, index + 1}) {
                        if (other < 0 || other >= road.size())
                            continue;
                        const QPointF ab = road.at(other) - road.at(index);
                        const double lengthSq = ab.x() * ab.x() + ab.y() * ab.y();
                        if (lengthSq < 1e-9)
                            continue;
                        const QPointF ap = at - road.at(index);
                        const double t = std::clamp((ap.x() * ab.x() + ap.y() * ab.y()) / lengthSq, 0.0, 1.0);
                        const QPointF off = ap - ab * t;
                        const double segmentM = std::hypot(off.x(), off.y());
                        if (segmentM < closestM) {
                            closestM = segmentM;
                            roadM = roadHeightsM.at(index) + (roadHeightsM.at(other) - roadHeightsM.at(index)) * t;
                        }
                    }
                    passes.append({index, closestM, roadM});
                }
            }
        constexpr int kOneLegSamples = 15;   // 30 m along the road
        int nearestIndex = -1;
        for (const Pass &pass : passes) {
            const bool nearerOnThisLeg = std::any_of(passes.cbegin(), passes.cend(), [&pass](const Pass &other) {
                return std::abs(other.index - pass.index) <= kOneLegSamples
                    && (other.closestM < pass.closestM || (other.closestM == pass.closestM && other.index < pass.index));
            });
            if (nearerOnThisLeg)
                continue;
            const double closestM = pass.closestM;
            const double roadM = pass.roadM;
            const double fallOutM = std::max(0.0, closestM - kShoulderM);
            const double riseOutM = std::max(0.0, closestM - kCutFromM);
            const double levelM = roadM - kUnderRoadM;
            legs.append({closestM, roadM});
            // The hill over a rock cutting starts at the rock's top.
            const double cutShare = m_cutShares.isEmpty() || riseOutM <= 0.0 ? 0.0 : m_cutShares.at(pass.index * 2 + sideOfRoad(road, pass.index, at));
            const double cutTopM = cutShare > 0.0 ? m_cutTopsM.at(pass.index * 2 + sideOfRoad(road, pass.index, at)) : 0.0;
            const double leastM = cutShare > 0.0 ? levelM + cutShare * (cutTopM + hillSlope() * std::min(riseOutM, kHillRunM)) : levelM - kFillSlope * fallOutM;
            const double mostM = levelM + cutShare * cutTopM + kCutSlope * riseOutM;
            if (closestM < nearestM) {
                nearestM = closestM;
                nearestIndex = pass.index;
                nearestLevelM = roadM;
                nearestLowM = leastM;
                nearestHighM = mostM;
            }
            if (riseOutM <= 0.0)
                nearHighM = std::min(nearHighM, levelM);
            if (leastM > lowM) {
                lowM = leastM;
                lowOutM = fallOutM;
            }
            if (mostM < highM) {
                highM = mostM;
                highOutM = riseOutM;
            }
        }
        // Under all of the nearest road its triangles could reach, not only
        // its nearest point: round a hairpin the far side of the bend stands
        // higher than the near one.
        for (const auto &[index, levelM] : reachable)
            if (nearestIndex >= 0 && std::abs(index - nearestIndex) <= kOneLegSamples)
                nearHighM = std::min(nearHighM, levelM - kUnderRoadM);
        if (nearestM >= kReachM)
            return std::pair{fittedM, std::numeric_limits<double>::quiet_NaN()};
        double benchM = std::clamp(fittedM, std::min(lowM, highM), std::max(lowM, highM));
        // Two legs too close for both slopes: one bank between their
        // shoulders, though never off the nearest road's own slopes.
        if (lowM > highM) {
            const double share = lowOutM + highOutM > 1e-6 ? highOutM / (lowOutM + highOutM) : 0.5;
            benchM = std::clamp(highM + (lowM - highM) * share, std::min(nearestLowM, nearestHighM), nearestHighM);
        }
        // A grid corner whose triangles reach a road never stands over it;
        // an upper road there sits on a ledge its verge banks down from.
        benchM = std::min(benchM, nearHighM);
        const double fade = std::clamp((nearestM - (kReachM - kFadeM)) / kFadeM, 0.0, 1.0);
        const double heightM = benchM + (fittedM - benchM) * fade * fade * (3.0 - 2.0 * fade);
        // The road it stands over: the lowest at or below it (between two
        // legs of a hairpin, the lower one's), else (on a fill under a road)
        // the nearest.
        constexpr double kLevelWithM = 0.5;
        double belowM = std::numeric_limits<double>::quiet_NaN();
        for (const auto &[awayM, levelM] : legs)
            if (levelM <= heightM + kLevelWithM && (std::isnan(belowM) || levelM < belowM))
                belowM = levelM;
        return std::pair{heightM, std::isfinite(belowM) ? belowM : nearestLevelM};
    };
    constexpr int kSide = kBenchTileCells + 1;
    std::vector<QVector<float>> tileHeights(static_cast<std::size_t>(tiles.size()));
    std::vector<QVector<float>> tileRoadLevels(static_cast<std::size_t>(tiles.size()));
    auto work = [&](qsizetype from, qsizetype to) {
        for (qsizetype index = from; index < to; ++index) {
            const QPoint &tile = tiles.at(index);
            QVector<float> heights(static_cast<qsizetype>(kSide) * kSide);
            QVector<float> roadLevels(static_cast<qsizetype>(kSide) * kSide);
            for (int row = 0; row < kSide; ++row)
                for (int col = 0; col < kSide; ++col) {
                    const QPointF at(firstX + (tile.x() * kBenchTileCells + col) * kBenchStepM,
                                     firstY + (tile.y() * kBenchTileCells + row) * kBenchStepM);
                    const auto [heightM, roadLevelM] = benched(at);
                    heights[static_cast<qsizetype>(row) * kSide + col] = static_cast<float>(heightM);
                    roadLevels[static_cast<qsizetype>(row) * kSide + col] = static_cast<float>(roadLevelM);
                }
            fillFromNeighbours(roadLevels, kSide);
            tileHeights[static_cast<std::size_t>(index)] = heights;
            tileRoadLevels[static_cast<std::size_t>(index)] = roadLevels;
        }
    };
    const auto threads = static_cast<qsizetype>(std::clamp(std::thread::hardware_concurrency(), 1U, 16U));
    const qsizetype share = (tiles.size() + threads - 1) / threads;
    std::vector<std::thread> workers;
    for (qsizetype from = share; from < tiles.size(); from += share)
        workers.emplace_back(work, from, std::min(from + share, tiles.size()));
    work(0, std::min(share, tiles.size()));
    for (std::thread &worker : workers)
        worker.join();
    for (qsizetype index = 0; index < tiles.size(); ++index) {
        const qint64 key = cellKey(tiles.at(index).x(), tiles.at(index).y());
        m_bench.insert(key, tileHeights.at(static_cast<std::size_t>(index)));
        m_benchRoadLevel.insert(key, tileRoadLevels.at(static_cast<std::size_t>(index)));
    }
    settleOnGround();
    terraceUnderHouses(road);
    settleOnGround(true);
}

void Surroundings::terraceUnderHouses(const QVector<QPointF> &road)
{
    // A house on a hillside stands on a terrace cut into it, a retaining
    // wall behind: the benched ground's slope never rises through its walls.
    constexpr double kMarginM = kBenchStepM;   // a grid cell, so the ground is level right up to the walls
    constexpr double kClearOfRoadM = 6.0;   // the road's shoulder keeps its own level
    constexpr double kBucketM = 20.0;
    if (m_bench.isEmpty() || road.size() < 2)
        return;
    auto bucketOf = [](const QPointF &point) {
        return cellKey(static_cast<int>(std::floor(point.x() / kBucketM)), static_cast<int>(std::floor(point.y() / kBucketM)));
    };
    QHash<qint64, QVector<qsizetype>> segments;
    for (qsizetype index = 0; index + 1 < road.size(); ++index) {
        const QPointF a = road.at(index);
        const QPointF b = road.at(index + 1);
        for (int col = static_cast<int>(std::floor(std::min(a.x(), b.x()) / kBucketM)) - 1;
             col <= static_cast<int>(std::floor(std::max(a.x(), b.x()) / kBucketM)) + 1; ++col)
            for (int row = static_cast<int>(std::floor(std::min(a.y(), b.y()) / kBucketM)) - 1;
                 row <= static_cast<int>(std::floor(std::max(a.y(), b.y()) / kBucketM)) + 1; ++row)
                segments[cellKey(col, row)].append(index);
    }
    auto nearRoad = [&](const QPointF &point) {
        for (const qsizetype index : segments.value(bucketOf(point))) {
            const QPointF from = road.at(index);
            const QPointF along = road.at(index + 1) - from;
            const double lengthSq = std::max(1e-9, QPointF::dotProduct(along, along));
            const double share = std::clamp(QPointF::dotProduct(point - from, along) / lengthSq, 0.0, 1.0);
            const QPointF gap = point - (from + along * share);
            if (QPointF::dotProduct(gap, gap) < kClearOfRoadM * kClearOfRoadM)
                return true;
        }
        return false;
    };
    auto outsideBy = [](const QVector<QPointF> &footprint, const QPointF &point) {
        double worstM = -std::numeric_limits<double>::max();
        double nearestM = std::numeric_limits<double>::max();
        for (qsizetype corner = 0; corner < footprint.size(); ++corner) {
            const QPointF a = footprint.at(corner);
            const QPointF edge = footprint.at((corner + 1) % footprint.size()) - a;
            const double length = std::hypot(edge.x(), edge.y());
            if (length < 1e-6)
                continue;
            // Anticlockwise: outward is to the edge's right.
            worstM = std::max(worstM, (edge.y() * (point.x() - a.x()) - edge.x() * (point.y() - a.y())) / length);
            const double share = std::clamp(QPointF::dotProduct(point - a, edge) / (length * length), 0.0, 1.0);
            nearestM = std::min(nearestM, QLineF(a + edge * share, point).length());
        }
        return worstM <= 0.0 ? 0.0 : nearestM;
    };
    constexpr int kSide = kBenchTileCells + 1;
    const double firstX = m_benchGrid.x0 + kBenchStepM / 2.0;
    const double firstY = m_benchGrid.y0 + kBenchStepM / 2.0;
    const double tileM = kBenchTileCells * kBenchStepM;
    for (const Building &building : std::as_const(m_buildings)) {
        if (building.footprint.size() < 3)
            continue;
        QRectF box(building.footprint.constFirst(), QSizeF(0.0, 0.0));
        for (const QPointF &corner : building.footprint)
            box = box.united(QRectF(corner, QSizeF(1e-6, 1e-6)));
        box.adjust(-kMarginM, -kMarginM, kMarginM, kMarginM);
        const auto floorM = static_cast<float>(building.baseM);
        for (int tileRow = static_cast<int>(std::floor((box.top() - firstY) / tileM));
             tileRow <= static_cast<int>(std::floor((box.bottom() - firstY) / tileM)); ++tileRow)
            for (int tileCol = static_cast<int>(std::floor((box.left() - firstX) / tileM));
                 tileCol <= static_cast<int>(std::floor((box.right() - firstX) / tileM)); ++tileCol) {
                const auto found = m_bench.find(cellKey(tileCol, tileRow));
                if (found == m_bench.end())
                    continue;
                QVector<float> &heights = *found;
                for (int row = 0; row < kSide; ++row)
                    for (int col = 0; col < kSide; ++col) {
                        const QPointF at(firstX + (tileCol * kBenchTileCells + col) * kBenchStepM,
                                         firstY + (tileRow * kBenchTileCells + row) * kBenchStepM);
                        float &height = heights[static_cast<qsizetype>(row) * kSide + col];
                        if (!box.contains(at) || height <= floorM || outsideBy(building.footprint, at) > kMarginM || nearRoad(at))
                            continue;
                        height = floorM;
                    }
            }
    }
}

QVector<QPoint> Surroundings::benchTiles() const
{
    QVector<QPoint> tiles;
    tiles.reserve(m_bench.size());
    for (auto it = m_bench.constBegin(); it != m_bench.constEnd(); ++it)
        tiles.append(QPoint(static_cast<int>(it.key() >> 32), static_cast<int>(static_cast<qint32>(it.key() & 0xffffffff))));
    std::sort(tiles.begin(), tiles.end(), [](const QPoint &a, const QPoint &b) { return a.y() != b.y() ? a.y() < b.y() : a.x() < b.x(); });
    return tiles;
}

std::optional<double> Surroundings::benchHeightAt(const QPointF &mapMetres) const
{
    return sampledBench(m_bench, mapMetres);
}

std::optional<double> Surroundings::benchRoadLevelAt(const QPointF &mapMetres) const
{
    const std::optional<double> levelM = sampledBench(m_benchRoadLevel, mapMetres);
    return levelM && std::isfinite(*levelM) ? levelM : std::nullopt;
}

std::optional<double> Surroundings::sampledBench(const QHash<qint64, QVector<float>> &tiles, const QPointF &mapMetres) const
{
    const double fx = (mapMetres.x() - m_benchGrid.x0) / m_benchGrid.step - 0.5;
    const double fy = (mapMetres.y() - m_benchGrid.y0) / m_benchGrid.step - 0.5;
    if (fx < 0.0 || fy < 0.0)
        return std::nullopt;
    const int tileCol = static_cast<int>(fx) / kBenchTileCells;
    const int tileRow = static_cast<int>(fy) / kBenchTileCells;
    const auto found = tiles.constFind(cellKey(tileCol, tileRow));
    if (found == tiles.constEnd())
        return std::nullopt;
    const double localX = fx - tileCol * kBenchTileCells;
    const double localY = fy - tileRow * kBenchTileCells;
    const int col = std::min(static_cast<int>(localX), kBenchTileCells - 1);
    const int row = std::min(static_cast<int>(localY), kBenchTileCells - 1);
    constexpr int kSide = kBenchTileCells + 1;
    const qsizetype index = static_cast<qsizetype>(row) * kSide + col;
    const std::array<double, 4> weights = cornerWeights(localX - col, localY - row);
    const QVector<float> &heights = *found;
    return heights.at(index) * weights[0] + heights.at(index + 1) * weights[1] + heights.at(index + kSide) * weights[2]
        + heights.at(index + kSide + 1) * weights[3];
}

bool Surroundings::replacedByLandmark(const Building &building) const
{
    // Signs, flags and marquees stand beside houses, not in their place.
    static const QStringList kBesideHouses{QStringLiteral("hairpin"), QStringLiteral("placesign"), QStringLiteral("flandersflags"),
                                           QStringLiteral("racetent")};
    return std::any_of(m_landmarks.cbegin(), m_landmarks.cend(), [&](const Landmark &mark) {
        const double reachM = std::max(15.0, 0.5 * mark.heightM);
        return building.heightM > 0.5 * mark.heightM && QLineF(building.centre, mark.position).length() < reachM
            && !kBesideHouses.contains(mark.kind);
    });
}

void Surroundings::hideSharedWalls()
{
    constexpr double kCellM = 40.0;
    constexpr double kTouchM = 0.15;       // further apart there is a slit between the two, which must not show through
    constexpr double kPartM = 0.5;
    constexpr double kBehindM = 1.5;       // a wall runs on this far behind its neighbour, past any slit at its corner
    constexpr double kTallEnoughM = 0.5;   // a neighbour this much lower still hides the wall
    auto topOf = [](const Building &building) {
        return building.baseM * CourseTerrainMesh::kElevationScale + building.heightM;
    };
    auto cellOf = [](const QPointF &point) {
        return qMakePair(static_cast<int>(std::floor(point.x() / kCellM)), static_cast<int>(std::floor(point.y() / kCellM)));
    };
    QHash<QPair<int, int>, QVector<int>> cells;
    for (int index = 0; index < m_buildings.size(); ++index) {
        if (replacedByLandmark(m_buildings.at(index)))
            continue;   // not drawn, so it hides nothing
        QRectF box;
        for (const QPointF &corner : m_buildings.at(index).footprint)
            box = box.isNull() ? QRectF(corner, QSizeF(0.01, 0.01)) : box.united(QRectF(corner, QSizeF(0.01, 0.01)));
        const auto [left, top] = cellOf(box.topLeft());
        const auto [right, bottom] = cellOf(box.bottomRight());
        for (int x = left; x <= right; ++x)
            for (int y = top; y <= bottom; ++y)
                cells[qMakePair(x, y)].append(index);
    }
    auto inside = [](const QVector<QPointF> &outline, const QPointF &point) {
        for (qsizetype corner = 0; corner < outline.size(); ++corner) {
            const QPointF &a = outline.at(corner);
            const QPointF &b = outline.at((corner + 1) % outline.size());
            if ((b.x() - a.x()) * (point.y() - a.y()) - (b.y() - a.y()) * (point.x() - a.x()) < 0.0)
                return false;
        }
        return outline.size() >= 3;
    };
    auto onOutline = [](const QVector<QPointF> &outline, const QPointF &point) {
        constexpr double kOnM = 0.15;
        for (qsizetype corner = 0; corner < outline.size(); ++corner) {
            const QPointF a = outline.at(corner);
            const QPointF ab = outline.at((corner + 1) % outline.size()) - a;
            const double lengthSq = ab.x() * ab.x() + ab.y() * ab.y();
            if (lengthSq < 1e-6)
                continue;
            const double t = std::clamp(((point.x() - a.x()) * ab.x() + (point.y() - a.y()) * ab.y()) / lengthSq, 0.0, 1.0);
            const QPointF nearest = a + ab * t;
            if (std::hypot(point.x() - nearest.x(), point.y() - nearest.y()) < kOnM)
                return true;
        }
        return false;
    };
    for (int index = 0; index < m_buildings.size(); ++index) {
        Building &building = m_buildings[index];
        const QVector<QPointF> &footprint = building.footprint;
        building.openWalls = QVector<QPointF>(footprint.size(), QPointF(0.0, 1.0));
        const double topM = topOf(building);
        for (qsizetype edge = 0; edge < footprint.size(); ++edge) {
            const QPointF a = footprint.at(edge);
            const QPointF b = footprint.at((edge + 1) % footprint.size());
            const double length = std::hypot(b.x() - a.x(), b.y() - a.y());
            if (length < 0.5)
                continue;
            const QPointF outward = QPointF(b.y() - a.y(), -(b.x() - a.x())) / length * kTouchM;
            enum class Hidden { No, Covered, Shared };
            auto hiddenAt = [&](double along) {
                const QPointF onWall = a + (b - a) * along;
                const QPointF probe = onWall + outward;
                const QVector<int> &near = cells.value(cellOf(probe));
                if (std::any_of(near.cbegin(), near.cend(), [&](int other) {
                        return other != index && topOf(m_buildings.at(other)) >= topM - kTallEnoughM
                            && inside(m_buildings.at(other).footprint, probe);
                    }))
                    return Hidden::Covered;
                // The map's parts of one building often share walls: in the
                // same plane they would flicker through each other, so the
                // taller part's wall (the first one's, if as tall) is drawn.
                const QVector<int> &touching = cells.value(cellOf(onWall));
                const bool shared = std::any_of(touching.cbegin(), touching.cend(), [&](int other) {
                    if (other == index)
                        return false;
                    const double otherTopM = topOf(m_buildings.at(other));
                    return (otherTopM > topM || (otherTopM == topM && other < index))
                        && onOutline(m_buildings.at(other).footprint, onWall)
                        && inside(m_buildings.at(other).footprint, onWall - outward);
                });
                return shared ? Hidden::Shared : Hidden::No;
            };
            // From each end in to the first spot that shows, corners included.
            const int parts = std::max(3, static_cast<int>(std::ceil(length / kPartM)));
            auto shareAt = [&](int spot) {
                constexpr double kCornerM = 0.05;
                if (spot == 0)
                    return kCornerM / length;
                return spot > parts ? 1.0 - kCornerM / length : (spot - 0.5) / parts;
            };
            int first = 0;
            Hidden before = Hidden::No;
            for (; first <= parts + 1; ++first) {
                const Hidden here = hiddenAt(shareAt(first));
                if (here == Hidden::No)
                    break;
                before = here;
            }
            if (first > parts + 1) {
                building.openWalls[edge] = QPointF(0.0, 0.0);
                continue;
            }
            int last = parts + 1;
            Hidden after = Hidden::No;
            for (; last > first; --last) {
                const Hidden here = hiddenAt(shareAt(last));
                if (here == Hidden::No)
                    break;
                after = here;
            }
            auto runsOnM = [](Hidden hidden) { return hidden == Hidden::Covered ? kBehindM : kPartM / 2.0; };
            building.openWalls[edge] = QPointF(std::max(0.0, shareAt(first) - runsOnM(before) / length),
                                               std::min(1.0, shareAt(last) + runsOnM(after) / length));
        }
    }
}

void Surroundings::placeShopfronts(const QVector<QPointF> &road)
{
    constexpr double kFrontM = 3.0;
    constexpr double kReachM = 25.0;       // from the map's shop point to its wall
    constexpr double kStreetM = 22.0;      // the wall's middle to the road
    if (road.isEmpty())
        return;
    for (const auto &[point, kind] : std::as_const(m_shops)) {
        const QPointF street = *std::min_element(road.cbegin(), road.cend(), [&](const QPointF &a, const QPointF &b) {
            return QLineF(a, point).length() < QLineF(b, point).length();
        });
        int bestBuilding = -1;
        int bestWall = 0;
        double bestU = 0.5;
        double bestScore = kReachM;
        for (int cellX = cellOf(point.x() - kReachM); cellX <= cellOf(point.x() + kReachM); ++cellX)
            for (int cellY = cellOf(point.y() - kReachM); cellY <= cellOf(point.y() + kReachM); ++cellY)
                for (const int index : m_buildingCells.value(cellKey(cellX, cellY))) {
                    const Building &building = m_buildings.at(index);
                    const QVector<QPointF> &footprint = building.footprint;
                    for (qsizetype wall = 0; wall < footprint.size(); ++wall) {
                        const QPointF a = footprint.at(wall);
                        const QPointF edge = footprint.at((wall + 1) % footprint.size()) - a;
                        const double length = std::hypot(edge.x(), edge.y());
                        if (length < kFrontM + 0.5 || building.wallHidden(wall))
                            continue;
                        const QPointF outward = QPointF(edge.y(), -edge.x()) / length;
                        const QPointF middle = a + edge / 2.0;
                        const QPointF toStreet = street - middle;
                        const double streetM = std::hypot(toStreet.x(), toStreet.y());
                        if (streetM > kStreetM || QPointF::dotProduct(outward, toStreet) < 0.6 * streetM)
                            continue;
                        // On a wall narrower than the front, its middle.
                        const double margin = std::min(0.5, (kFrontM / 2.0 + 0.3) / length);
                        const double u = std::clamp(QPointF::dotProduct(point - a, edge) / (length * length), margin, 1.0 - margin);
                        const double score = QLineF(a + edge * u, point).length();
                        if (score < bestScore) {
                            bestScore = score;
                            bestBuilding = index;
                            bestWall = static_cast<int>(wall);
                            bestU = u;
                        }
                    }
                }
        if (bestBuilding < 0)
            continue;
        Building &building = m_buildings[bestBuilding];
        const QPointF edge = building.footprint.at((bestWall + 1) % building.footprint.size()) - building.footprint.at(bestWall);
        const double length = std::hypot(edge.x(), edge.y());
        // Two shops on one stretch of wall stand side by side, not on top of each other.
        const bool crowded = std::any_of(building.shopfronts.cbegin(), building.shopfronts.cend(), [&](const auto &other) {
            return other.wall == bestWall && std::abs(other.alongU - bestU) * length < kFrontM + 0.4;
        });
        if (!crowded)
            building.shopfronts.append({bestWall, bestU, kFrontM, kind});
    }
}

void Surroundings::shapeChurches(const QVector<QPointF> &road)
{
    constexpr double kNearPieceM = 3.0;
    constexpr double kNaveTopM = 13.0;
    constexpr double kTowerInsetM = 3.0;   // the tower's half width: it stands inside the end wall
    constexpr quint32 kStone = 0xd8ccb0;
    constexpr quint32 kTiles = 0xa4553a;
    auto inside = [](const QVector<QPointF> &outline, const QPointF &point) {
        for (qsizetype index = 0; index < outline.size(); ++index) {
            const QPointF &a = outline.at(index);
            const QPointF &b = outline.at((index + 1) % outline.size());
            if ((b.x() - a.x()) * (point.y() - a.y()) - (b.y() - a.y()) * (point.x() - a.x()) < 0.0)
                return false;   // anticlockwise: inside is on the left of every edge
        }
        return true;
    };
    auto distanceToEdge = [](const QVector<QPointF> &outline, const QPointF &point) {
        double nearest = std::numeric_limits<double>::max();
        for (qsizetype index = 0; index < outline.size(); ++index) {
            const QPointF a = outline.at(index);
            const QPointF ab = outline.at((index + 1) % outline.size()) - a;
            const double length2 = QPointF::dotProduct(ab, ab);
            const double t = length2 > 0 ? std::clamp(QPointF::dotProduct(point - a, ab) / length2, 0.0, 1.0) : 0.0;
            const QPointF offset = point - (a + ab * t);
            nearest = std::min(nearest, std::hypot(offset.x(), offset.y()));
        }
        return nearest;
    };
    // A church further out than the buildings are kept would be a lone
    // tower on bare ground: it goes, with its church.
    QVector<bool> lone(m_landmarks.size(), false);
    for (qsizetype mark = 0; mark < m_landmarks.size(); ++mark) {
        Landmark &tower = m_landmarks[mark];
        if (tower.kind != QLatin1String("steeple"))
            continue;
        QVector<int> pieces;
        for (int index = 0; index < m_buildings.size(); ++index) {
            const Building &building = m_buildings.at(index);
            if (inside(building.footprint, tower.position) || distanceToEdge(building.footprint, tower.position) < kNearPieceM)
                pieces.append(index);
        }
        if (pieces.isEmpty()) {
            lone[mark] = true;
            continue;
        }
        // The nave's long axis, from the spread of its corners.
        QPointF mean;
        int corners = 0;
        for (const int index : std::as_const(pieces))
            for (const QPointF &corner : m_buildings.at(index).footprint) {
                mean += corner;
                ++corners;
            }
        if (corners == 0)
            continue;
        mean = QPointF(mean.x() / corners, mean.y() / corners);
        double xx = 0.0;
        double xy = 0.0;
        double yy = 0.0;
        for (const int index : std::as_const(pieces))
            for (const QPointF &corner : m_buildings.at(index).footprint) {
                const QPointF d = corner - mean;
                xx += d.x() * d.x();
                xy += d.x() * d.y();
                yy += d.y() * d.y();
            }
        const double angle = 0.5 * std::atan2(2.0 * xy, xx - yy);
        const QPointF axis(std::cos(angle), std::sin(angle));
        double front = -std::numeric_limits<double>::max();
        double back = std::numeric_limits<double>::max();
        for (const int index : std::as_const(pieces))
            for (const QPointF &corner : m_buildings.at(index).footprint) {
                const double along = QPointF::dotProduct(corner - mean, axis);
                front = std::max(front, along);
                back = std::min(back, along);
            }
        const QPointF ends[2] = {mean + axis * (front - kTowerInsetM), mean + axis * (back + kTowerInsetM)};
        auto roadDistance = [&road](const QPointF &point) {
            double nearest = std::numeric_limits<double>::max();
            for (const QPointF &on : road)
                nearest = std::min(nearest, std::hypot(on.x() - point.x(), on.y() - point.y()));
            return nearest;
        };
        tower.position = roadDistance(ends[0]) <= roadDistance(ends[1]) ? ends[0] : ends[1];
        for (const int index : std::as_const(pieces)) {
            Building &nave = m_buildings[index];
            nave.pitched = true;
            nave.heightM = std::min(nave.heightM, kNaveTopM);
            nave.wallRgb = kStone;
            nave.roofRgb = kTiles;
        }
    }
    qsizetype kept = 0;
    for (qsizetype mark = 0; mark < m_landmarks.size(); ++mark)
        if (!lone.at(mark))
            m_landmarks[kept++] = m_landmarks.at(mark);
    m_landmarks.resize(kept);
}

double Surroundings::sampled(const Grid &grid, const QVector<float> &values, const QPointF &mapMetres)
{
    const double fx = std::clamp((mapMetres.x() - grid.x0) / grid.step - 0.5, 0.0, grid.cols - 1.001);
    const double fy = std::clamp((mapMetres.y() - grid.y0) / grid.step - 0.5, 0.0, grid.rows - 1.001);
    const int col = static_cast<int>(fx);
    const int row = static_cast<int>(fy);
    const double tx = fx - col;
    const double ty = fy - row;
    const qsizetype index = static_cast<qsizetype>(row) * grid.cols + col;
    const std::array<double, 4> weights = cornerWeights(tx, ty);
    return values.at(index) * weights[0] + values.at(index + 1) * weights[1] + values.at(index + grid.cols) * weights[2]
        + values.at(index + grid.cols + 1) * weights[3];
}

std::array<double, 4> Surroundings::cornerWeights(double tx, double ty)
{
    // As the ground is drawn: two triangles a cell, split south-west to
    // north-east. Blended smoothly instead, a hillside's 20 m cell rose over
    // the road on a bend. South-west, south-east, north-west, north-east.
    if (tx >= ty)
        return {1.0 - tx, tx - ty, 0.0, ty};
    return {1.0 - ty, 0.0, ty - tx, tx};
}

double Surroundings::heightAt(const QPointF &mapMetres) const
{
    if (!m_bench.isEmpty())
        if (const std::optional<double> benchM = benchHeightAt(mapMetres))
            return *benchM;
    return m_roadside.contains(mapMetres) ? sampled(m_roadside, m_roadsideHeights, mapMetres)
                                          : sampled(m_terrain, m_heights, mapMetres);
}

bool Surroundings::underMountain(const QPointF &mapMetres) const
{
    for (const Tunnel &tunnel : m_tunnels) {
        const auto awayFrom = [&mapMetres](const QPointF &point) { return std::hypot(mapMetres.x() - point.x(), mapMetres.y() - point.y()); };
        qsizetype nearest = 0;
        for (qsizetype index = 1; index < tunnel.line.size(); ++index)
            if (awayFrom(tunnel.line.at(index)) < awayFrom(tunnel.line.at(nearest)))
                nearest = index;
        if (nearest > 0 && nearest + 1 < tunnel.line.size() && awayFrom(tunnel.line.at(nearest)) < kTunnelReachM)
            return true;
    }
    return false;
}

double Surroundings::unbenchedHeightAt(const QPointF &mapMetres) const
{
    return m_roadside.contains(mapMetres) ? sampled(m_roadside, m_roadsideHeights, mapMetres)
                                          : sampled(m_terrain, m_heights, mapMetres);
}

double Surroundings::horizonHeightAt(const QPointF &mapMetres) const
{
    constexpr double kTuckM = 30.0;
    if (m_terrain.contains(mapMetres) || m_horizonHeights.isEmpty())
        return unbenchedHeightAt(mapMetres) - kTuckM;
    return sampled(m_horizon, m_horizonHeights, mapMetres);
}

quint32 Surroundings::horizonColourAt(const QPointF &mapMetres) const
{
    if (m_terrain.contains(mapMetres) || m_horizonCover.isEmpty())
        return unlitColourAt(mapMetres);
    const int col = std::clamp(static_cast<int>((mapMetres.x() - m_horizon.x0) / m_horizon.step), 0, m_horizon.cols - 1);
    const int row = std::clamp(static_cast<int>((mapMetres.y() - m_horizon.y0) / m_horizon.step), 0, m_horizon.rows - 1);
    const auto cover = static_cast<Cover>(m_horizonCover.at(static_cast<qsizetype>(row) * m_horizon.cols + col));
    return localRgb(cover);
}

bool Surroundings::contains(const QPointF &mapMetres) const
{
    return m_terrain.contains(mapMetres);
}

quint32 Surroundings::localRgb(Cover cover) const
{
    if (cover == Cover::Town)
        return m_townRgb;
    if (cover == Cover::Rock && m_rockRgb != 0)
        return m_rockRgb;
    if (cover == Cover::Farmland && m_houseStyle == QLatin1String("flemish"))
        return 0x98ae58;   // spring, when the race is run: young corn and grass
    if (m_houseStyle == QLatin1String("mallorca")) {
        // Summer: pale limestone, dry grass, grey-green scrub and pines.
        switch (cover) {
        case Cover::Limestone: return 0xc3bba8;
        case Cover::Rock: return 0xaaa394;
        case Cover::Meadow:
        case Cover::Unknown: return 0xb0a874;
        case Cover::Scrub: return 0x9c946a;
        case Cover::Forest:
        case Cover::Conifer: return 0x767044;
        default: break;
        }
    }
    return coverRgb(cover);
}

quint32 Surroundings::coverRgb(Cover cover)
{
    switch (cover) {
    case Cover::Forest: return 0x3f6c34;
    case Cover::Conifer: return 0x2c5733;
    case Cover::Rock: return 0x9c978c;
    case Cover::Water: return 0x4b7da6;
    case Cover::Town: return 0x9c9d8a;
    case Cover::Park: return 0x6c9c4a;
    case Cover::Snow: return 0xeef1f5;
    case Cover::Farmland: return 0xb9ae6c;
    case Cover::Scrub: return 0x7a864b;
    case Cover::Vineyard: return 0x938c58;
    case Cover::Limestone: return 0xece9e1;
    case Cover::Meadow:
    case Cover::Unknown: break;
    }
    return 0x80a750;
}

void Surroundings::bakeColours()
{
    // A village's houses stand among gardens and grass, a city's on paving.
    const bool village = m_houseStyle == QLatin1String("alpine") || m_houseStyle == QLatin1String("provence")
        || m_houseStyle == QLatin1String("riviera") || m_houseStyle == QLatin1String("flemish")
        || m_houseStyle == QLatin1String("mallorca");
    // Montreal's plexes and campuses round the mountain stand on lawns.
    const quint32 townRgb = m_houseStyle == QLatin1String("alpine") ? 0x84a25a
        : m_houseStyle == QLatin1String("montreal")               ? 0x6f9c50
        : m_houseStyle == QLatin1String("flemish")                ? 0x86a458
        : village                                                 ? 0xa4aa6a
                                                                  : coverRgb(Cover::Town);
    m_townRgb = townRgb;
    // Provence's bare rock is the white limestone of the Ventoux's upper
    // slopes (the map tags it rock or scree); a little under the Limestone
    // cover's white, so sunlit scree does not burn out.
    m_rockRgb = m_houseStyle == QLatin1String("provence") ? 0xd8d4cb : coverRgb(Cover::Rock);
    // Shade with the light: a slope facing away from the sun is darker.
    auto paint = [this](Cover cover, double light) {
        const quint32 rgb = localRgb(cover);
        const double factor = lightFactor(light);
        auto channel = [&](int shift) {
            return static_cast<quint32>(std::clamp(((rgb >> shift) & 0xff) * factor, 0.0, 255.0)) << shift;
        };
        return channel(16) | channel(8) | channel(0);
    };
    m_coarseColours.resize(m_cover.size());
    for (int row = 0; row < m_terrain.rows; ++row)
        for (int col = 0; col < m_terrain.cols; ++col) {
            const qsizetype index = static_cast<qsizetype>(row) * m_terrain.cols + col;
            m_coarseColours[index] = paint(static_cast<Cover>(m_cover.at(index)), m_light.at(index));
        }
    m_fineColours.resize(m_roadsideCover.size());
    for (int row = 0; row < m_roadside.rows; ++row)
        for (int col = 0; col < m_roadside.cols; ++col) {
            const qsizetype index = static_cast<qsizetype>(row) * m_roadside.cols + col;
            m_fineColours[index] = paint(static_cast<Cover>(m_roadsideCover.at(index)), m_roadsideLight.at(index));
        }
}

QVector<quint32> Surroundings::roadsideCoverColours() const
{
    QVector<quint32> colours;
    colours.reserve(m_roadsideCover.size());
    for (const quint8 cover : m_roadsideCover)
        colours.append(localRgb(static_cast<Cover>(cover)));
    return colours;
}

quint32 Surroundings::unlitColourAt(const QPointF &mapMetres) const
{
    return localRgb(coverAt(mapMetres));
}

quint32 Surroundings::colourAt(const QPointF &mapMetres) const
{
    if (m_roadside.contains(mapMetres)) {
        const int col = static_cast<int>((mapMetres.x() - m_roadside.x0) / m_roadside.step);
        const int row = static_cast<int>((mapMetres.y() - m_roadside.y0) / m_roadside.step);
        return m_fineColours.at(static_cast<qsizetype>(row) * m_roadside.cols + col);
    }
    const int col = std::clamp(static_cast<int>((mapMetres.x() - m_terrain.x0) / m_terrain.step), 0, m_terrain.cols - 1);
    const int row = std::clamp(static_cast<int>((mapMetres.y() - m_terrain.y0) / m_terrain.step), 0, m_terrain.rows - 1);
    return m_coarseColours.at(static_cast<qsizetype>(row) * m_terrain.cols + col);
}

quint32 Surroundings::smoothColourAt(const QPointF &mapMetres) const
{
    const Grid &fine = m_roadside;
    const double fx = (mapMetres.x() - fine.x0) / fine.step - 0.5;
    const double fy = (mapMetres.y() - fine.y0) / fine.step - 0.5;
    if (fx < 0.0 || fy < 0.0 || fx >= fine.cols - 1 || fy >= fine.rows - 1)
        return colourAt(mapMetres);
    const int col = static_cast<int>(fx);
    const int row = static_cast<int>(fy);
    const auto tx = static_cast<quint32>((fx - col) * 256.0);
    const auto ty = static_cast<quint32>((fy - row) * 256.0);
    const qsizetype index = static_cast<qsizetype>(row) * fine.cols + col;
    const quint32 a = m_fineColours.at(index);
    const quint32 b = m_fineColours.at(index + 1);
    const quint32 c = m_fineColours.at(index + fine.cols);
    const quint32 d = m_fineColours.at(index + fine.cols + 1);
    quint32 result = 0;
    for (const int shift : {16, 8, 0}) {
        const quint32 south = ((a >> shift) & 0xff) * (256 - tx) + ((b >> shift) & 0xff) * tx;
        const quint32 north = ((c >> shift) & 0xff) * (256 - tx) + ((d >> shift) & 0xff) * tx;
        result |= (((south * (256 - ty) + north * ty) >> 16) & 0xff) << shift;
    }
    return result;
}

bool Surroundings::whiteFenceAt(double lapDistanceM) const
{
    return std::any_of(m_whiteFencesM.cbegin(), m_whiteFencesM.cend(),
                       [&](const auto &run) { return lapDistanceM >= run.first && lapDistanceM <= run.second; });
}

Surroundings::Barrier Surroundings::barrierAt(double lapDistanceM, bool right) const
{
    const auto index = static_cast<qsizetype>(std::lround(lapDistanceM / m_roadStepM)) * 2 + (right ? 1 : 0);
    if (index < 0 || index >= m_barriers.size())
        return Barrier::None;
    return static_cast<Barrier>(m_barriers.at(index));
}

Cover Surroundings::coverAt(const QPointF &mapMetres) const
{
    const Grid &fine = m_roadside;
    if (fine.contains(mapMetres)) {
        const int col = static_cast<int>((mapMetres.x() - fine.x0) / fine.step);
        const int row = static_cast<int>((mapMetres.y() - fine.y0) / fine.step);
        return static_cast<Cover>(m_roadsideCover.at(static_cast<qsizetype>(row) * fine.cols + col));
    }
    const int col = std::clamp(static_cast<int>((mapMetres.x() - m_terrain.x0) / m_terrain.step), 0, m_terrain.cols - 1);
    const int row = std::clamp(static_cast<int>((mapMetres.y() - m_terrain.y0) / m_terrain.step), 0, m_terrain.rows - 1);
    return static_cast<Cover>(m_cover.at(static_cast<qsizetype>(row) * m_terrain.cols + col));
}

} // namespace RaceScenery
