#include "courseterrainmesh.h"

#include "racescenery.h"

#include <QPointF>
#include <QRectF>
#include <QVector3D>

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

quint32 CourseTerrainMesh::packRgb(quint32 rgb)
{
    return ((rgb >> 16) & 0xffU) | (((rgb >> 8) & 0xffU) << 8) | ((rgb & 0xffU) << 16) | 0xff000000U;
}

quint32 CourseTerrainMesh::normalAt(const RaceScenery::Surroundings &land, const QPointF &map, double stepM, bool onHorizon)
{
    // The six triangles round the corner as the grid draws them (each cell
    // cut from its south-west to its north-east corner), summed by area. A
    // difference across the corner would cancel over a bank narrower than a
    // cell: the tips of its steps would face straight up and be lit (and
    // coloured) as level grass down the whole bank.
    auto height = [&](double east, double north) {
        const QPointF at = map + QPointF(east * stepM, north * stepM);
        return (onHorizon ? land.horizonHeightAt(at) : land.heightAt(at)) * kElevationScale;
    };
    const double middleM = height(0.0, 0.0);
    // In the world's axes (x east, y up, z south), anticlockwise seen from above.
    const std::array<std::pair<double, double>, 6> ring{{{1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}, {-1.0, 0.0}, {-1.0, -1.0}, {0.0, -1.0}}};
    std::array<QVector3D, 6> spokes;
    for (std::size_t index = 0; index < ring.size(); ++index) {
        const auto [east, north] = ring.at(index);
        spokes.at(index) = QVector3D(static_cast<float>(east * stepM), static_cast<float>(height(east, north) - middleM),
                                     static_cast<float>(-north * stepM));
    }
    QVector3D sum;
    for (std::size_t index = 0; index < spokes.size(); ++index)
        sum += QVector3D::crossProduct(spokes.at(index), spokes.at((index + 1) % spokes.size()));
    const QVector3D normal = sum.length() > 1e-6f ? sum.normalized() : QVector3D(0.0f, 1.0f, 0.0f);
    auto byte = [](float value) { return static_cast<quint32>(std::clamp(std::lround((value * 0.5f + 0.5f) * 255.0f), 0L, 255L)); };
    return byte(normal.x()) | (byte(normal.y()) << 8) | (byte(normal.z()) << 16);
}

namespace {

// The mountain laid back over a tunnel's cut: a strip along the road at the
// ground's height before the cut, hung down to it at its rim, with the arch
// left open at each mouth.
void addMountainOver(CourseTerrainMesh &mesh, std::array<QVector<quint32>, CourseTerrainMesh::kLevels> &levelIndices,
                     const RaceScenery::Surroundings &land, const RaceScenery::Surroundings::Tunnel &tunnel)
{
    using Land = RaceScenery::Surroundings;
    constexpr double kAlongStepM = 4.0;
    constexpr double kAcrossStepM = 4.0;
    constexpr int kArchSteps = 12;
    constexpr double kOverGroundM = 0.15;    // over the same ground beside the cut
    constexpr double kIntoGroundM = 0.6;
    constexpr double kScale = CourseTerrainMesh::kElevationScale;
    if (tunnel.line.size() < 3)
        return;
    QVector<double> across;
    const auto beside = static_cast<int>(std::ceil((Land::kTunnelReachM - Land::kTunnelHalfWidthM - 1.0) / kAcrossStepM));
    for (int step = 0; step < beside; ++step)
        across.append(-Land::kTunnelReachM + kAcrossStepM * step);
    for (int step = 0; step <= kArchSteps; ++step)
        across.append(-Land::kTunnelHalfWidthM * std::cos(M_PI * step / kArchSteps));
    for (qsizetype index = across.size() - kArchSteps - 2; index >= 0; --index)
        across.append(-across.at(index));
    const auto archTopM = [](double outM) {   // drawn metres over the road
        const double share = std::min(1.0, std::abs(outM) / Land::kTunnelHalfWidthM);
        return Land::kTunnelWallM + Land::kTunnelHalfWidthM * std::sqrt(1.0 - share * share);
    };
    const double roofM = (archTopM(0.0) + Land::kTunnelRockM) / kScale;
    struct Corner {
        QPointF map;
        double topM;
        double openM;   // the arch's edge here, or the cut's ground
    };
    const int rows = std::max(2, static_cast<int>(std::ceil(static_cast<double>(tunnel.line.size() - 1) * 2.0 / kAlongStepM)) + 1);
    const auto cols = static_cast<int>(across.size());
    QVector<Corner> corners;
    corners.reserve(static_cast<qsizetype>(rows) * cols);
    for (int row = 0; row < rows; ++row) {
        const double at = static_cast<double>(tunnel.line.size() - 1) * row / (rows - 1);
        const auto from = std::min(static_cast<qsizetype>(at), tunnel.line.size() - 2);
        const double share = at - static_cast<double>(from);
        const QPointF middle = tunnel.line.at(from) * (1.0 - share) + tunnel.line.at(from + 1) * share;
        const double levelM = tunnel.levelM.at(from) * (1.0 - share) + tunnel.levelM.at(from + 1) * share;
        const QPointF along = tunnel.line.at(std::min(from + 4, tunnel.line.size() - 1)) - tunnel.line.at(std::max<qsizetype>(from - 3, 0));
        const double length = std::max(0.01, std::hypot(along.x(), along.y()));
        for (const double outM : std::as_const(across)) {
            const QPointF map = middle + QPointF(along.y(), -along.x()) / length * outM;
            const double leastM = levelM + roofM - 0.9 * std::max(0.0, std::abs(outM) - Land::kTunnelHalfWidthM - 1.5);
            const bool arch = std::abs(outM) <= Land::kTunnelHalfWidthM + 1e-6;
            corners.append({map, std::max({land.unbenchedHeightAt(map), leastM, land.heightAt(map)}) + kOverGroundM,
                            arch ? levelM + archTopM(outM) / kScale : land.heightAt(map) - kIntoGroundM});
        }
    }
    const auto worldOf = [](const QPointF &map, double heightM) {
        return QVector3D(static_cast<float>(map.x()), static_cast<float>(heightM * kScale), static_cast<float>(-map.y()));
    };
    const auto packed = [](const QVector3D &normal) {
        const auto byte = [](float value) { return static_cast<quint32>(std::clamp(std::lround((value * 0.5f + 0.5f) * 255.0f), 0L, 255L)); };
        return byte(normal.x()) | (byte(normal.y()) << 8) | (byte(normal.z()) << 16);
    };
    CourseTerrainMesh::Tile tile;
    tile.minEastM = tile.minNorthM = tile.minElevationM = 1e9f;
    tile.maxEastM = tile.maxNorthM = tile.maxElevationM = -1e9f;
    QVector<quint32> indices;
    const auto add = [&](const QPointF &map, double heightM, const QVector3D &normal) {
        const auto east = static_cast<float>(map.x()), north = static_cast<float>(map.y()), up = static_cast<float>(heightM);
        tile.minEastM = std::min(tile.minEastM, east);
        tile.maxEastM = std::max(tile.maxEastM, east);
        tile.minNorthM = std::min(tile.minNorthM, north);
        tile.maxNorthM = std::max(tile.maxNorthM, north);
        tile.minElevationM = std::min(tile.minElevationM, up);
        tile.maxElevationM = std::max(tile.maxElevationM, up);
        mesh.vertices.append({east, north, up, CourseTerrainMesh::packRgb(land.unlitColourAt(map)) | 0xff000000U, packed(normal)});
        return static_cast<quint32>(mesh.vertices.size() - 1);
    };
    const auto cornerAt = [&](int row, int col) -> const Corner & { return corners.at(static_cast<qsizetype>(row) * cols + col); };
    const auto top = [&](int row, int col) {
        const Corner &corner = cornerAt(std::clamp(row, 0, rows - 1), std::clamp(col, 0, cols - 1));
        return worldOf(corner.map, corner.topM);
    };
    const auto first = static_cast<quint32>(mesh.vertices.size());
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < cols; ++col) {
            QVector3D normal = QVector3D::crossProduct(top(row, col + 1) - top(row, col - 1), top(row + 1, col) - top(row - 1, col)).normalized();
            if (normal.y() < 0.0f)
                normal = -normal;
            add(cornerAt(row, col).map, cornerAt(row, col).topM, normal);
        }
    const auto topIndex = [&](int row, int col) { return first + static_cast<quint32>(row * cols + col); };
    for (int row = 0; row + 1 < rows; ++row)
        for (int col = 0; col + 1 < cols; ++col)
            indices.append({topIndex(row, col), topIndex(row, col + 1), topIndex(row + 1, col + 1),
                            topIndex(row, col), topIndex(row + 1, col + 1), topIndex(row + 1, col)});
    // Down from the rim to the ground of the cut, or to the arch.
    const auto hang = [&](int rowA, int colA, int rowB, int colB, const QVector3D &outward) {
        const Corner &a = cornerAt(rowA, colA), &b = cornerAt(rowB, colB);
        const quint32 topA = add(a.map, a.topM, outward), topB = add(b.map, b.topM, outward);
        const quint32 footA = add(a.map, std::min(a.topM, a.openM), outward), footB = add(b.map, std::min(b.topM, b.openM), outward);
        indices.append({topA, topB, footB, topA, footB, footA});
    };
    for (const int row : {0, rows - 1}) {
        const int inner = row == 0 ? 1 : rows - 2;
        const QPointF out = cornerAt(row, cols / 2).map - cornerAt(inner, cols / 2).map;
        const QVector3D outward = QVector3D(static_cast<float>(out.x()), 0.0f, static_cast<float>(-out.y())).normalized();
        for (int col = 0; col + 1 < cols; ++col)
            hang(row, col, row, col + 1, outward);
    }
    for (const int col : {0, cols - 1}) {
        const QPointF out = cornerAt(0, col).map - cornerAt(0, cols / 2).map;
        const QVector3D outward = QVector3D(static_cast<float>(out.x()), 0.0f, static_cast<float>(-out.y())).normalized();
        for (int row = 0; row + 1 < rows; ++row)
            hang(row, col, row + 1, col, outward);
    }
    for (std::size_t level = 0; level < levelIndices.size(); ++level) {
        tile.firstIndex.at(level) = static_cast<quint32>(levelIndices.at(level).size());
        tile.indexCount.at(level) = static_cast<quint32>(indices.size());
        levelIndices.at(level) += indices;
    }
    mesh.tiles.append(tile);
}

}   // namespace

CourseTerrainMesh CourseTerrainMesh::build(const RaceScenery::Surroundings &land)
{
    using Grid = RaceScenery::Surroundings::GridExtent;
    CourseTerrainMesh mesh;
    const Grid coarse = land.terrainGrid();
    const Grid fine = land.roadsideGrid();
    auto sampleAt = [](const Grid &grid, int col, int row) {
        return QPointF(grid.x0 + (col + 0.5) * grid.step, grid.y0 + (row + 0.5) * grid.step);
    };
    // The fine grid's samples, as a rectangle the coarse cells give way to.
    const QRectF fineArea = fine.cols > 1 && fine.rows > 1
        ? QRectF(sampleAt(fine, 0, 0), sampleAt(fine, fine.cols - 1, fine.rows - 1))
        : QRectF();
    std::array<QVector<quint32>, kLevels> levelIndices;
    constexpr int kFineCellsABenchTile = RaceScenery::Surroundings::kBenchTileCells / 4;

    // The fine grid's colour comes from its cover picture in the shader; the
    // light from the sun of the moment on each corner's normal.
    // Along the road, alpha says how high the ground stands over the road
    // beneath it (128 level, a quarter metre a step), so the shader faces
    // only a few metres of a steep cut or bank with a retaining wall; even
    // across one triangle between two legs of a hairpin. 255 elsewhere.
    auto aboveRoadAlpha = [&land](bool isBench, const QPointF &map) -> quint32 {
        const std::optional<double> roadLevelM = isBench ? land.benchRoadLevelAt(map) : std::nullopt;
        if (!roadLevelM)
            return 255U;
        constexpr double kStepsAMetre = 4.0;
        constexpr double kMostSteps = 120.0;
        // Ground left as it was (not cut or built up) reads as far over it: no wall.
        constexpr double kCutM = 1.0;
        const double heightM = land.heightAt(map);
        const double aboveM = std::abs(heightM - land.unbenchedHeightAt(map)) > kCutM ? heightM - *roadLevelM : kMostSteps;
        return static_cast<quint32>(128.0 + std::clamp(std::round(aboveM * kStepsAMetre), -kMostSteps, kMostSteps));
    };
    // The far grid gives way to the terrain wherever the terrain covers a whole cell.
    const QRectF terrainArea(sampleAt(coarse, 0, 0), sampleAt(coarse, coarse.cols - 1, coarse.rows - 1));
    auto addGrid = [&](const Grid &grid, bool isFine, bool givesWayToBench, bool isBench = false, bool isHorizon = false) {
        if (grid.cols < 2 || grid.rows < 2)
            return;
        const auto first = static_cast<quint32>(mesh.vertices.size());
        for (int row = 0; row < grid.rows; ++row)
            for (int col = 0; col < grid.cols; ++col) {
                const QPointF map = sampleAt(grid, col, row);
                if (isHorizon) {
                    mesh.vertices.append({static_cast<float>(map.x()), static_cast<float>(map.y()),
                                          static_cast<float>(land.horizonHeightAt(map)),
                                          packRgb(land.horizonColourAt(map)) & 0x00ffffffU, normalAt(land, map, grid.step, true)});
                    continue;
                }
                quint32 rgba = packRgb(land.unlitColourAt(map)) & 0x00ffffffU;   // alpha 0: a coarse corner
                if (isFine)
                    rgba |= aboveRoadAlpha(isBench, map) << 24;
                mesh.vertices.append({static_cast<float>(map.x()), static_cast<float>(map.y()),
                                      static_cast<float>(land.heightAt(map)), rgba, normalAt(land, map, grid.step)});
            }
        auto corner = [&](int col, int row) { return first + static_cast<quint32>(row * grid.cols + col); };
        auto heightAt = [&](int col, int row) { return mesh.vertices.at(corner(col, row)).elevationM; };
        // About 640 m a tile on the fine grid, 1.6 km on the coarse one.
        const int tileCells = isFine ? 32 : 16;
        const int levels = isFine ? kLevels : 1;
        for (int row0 = 0; row0 + 1 < grid.rows; row0 += tileCells)
            for (int col0 = 0; col0 + 1 < grid.cols; col0 += tileCells) {
                const int col1 = std::min(col0 + tileCells, grid.cols - 1);
                const int row1 = std::min(row0 + tileCells, grid.rows - 1);
                Tile tile;
                const QPointF south = sampleAt(grid, col0, row0);
                const QPointF north = sampleAt(grid, col1, row1);
                tile.minEastM = static_cast<float>(south.x());
                tile.minNorthM = static_cast<float>(south.y());
                tile.maxEastM = static_cast<float>(north.x());
                tile.maxNorthM = static_cast<float>(north.y());
                tile.minElevationM = heightAt(col0, row0);
                tile.maxElevationM = tile.minElevationM;
                for (int row = row0; row <= row1; ++row)
                    for (int col = col0; col <= col1; ++col) {
                        tile.minElevationM = std::min(tile.minElevationM, heightAt(col, row));
                        tile.maxElevationM = std::max(tile.maxElevationM, heightAt(col, row));
                    }
                // The corners a level keeps along one side: every step-th, and the last.
                auto kept = [](int from, int to, int step) {
                    QVector<int> at;
                    for (int index = from; index < to; index += step)
                        at.append(index);
                    at.append(to);
                    return at;
                };
                // Where a coarser level cuts the corners off a side, the ground
                // sags or bulges against its neighbour: a skirt hangs from each
                // side, deeper than the most it can differ, so no crack shows.
                float skirtM = 0.0f;
                if (isFine) {
                    for (int level = 1; level < levels; ++level) {
                        const int step = 1 << level;
                        auto sag = [&](const QVector<int> &along, auto heightOn) {
                            for (qsizetype index = 0; index + 1 < along.size(); ++index) {
                                const int from = along.at(index);
                                const int to = along.at(index + 1);
                                for (int at = from + 1; at < to; ++at) {
                                    const float share = static_cast<float>(at - from) / static_cast<float>(to - from);
                                    const float straight = heightOn(from) + (heightOn(to) - heightOn(from)) * share;
                                    skirtM = std::max(skirtM, std::abs(straight - heightOn(at)));
                                }
                            }
                        };
                        const QVector<int> cols = kept(col0, col1, step);
                        const QVector<int> rows = kept(row0, row1, step);
                        for (const int row : {row0, row1})
                            sag(cols, [&](int col) { return heightAt(col, row); });
                        for (const int col : {col0, col1})
                            sag(rows, [&](int row) { return heightAt(col, row); });
                    }
                    skirtM += 2.0f;
                    tile.minElevationM -= skirtM;
                }
                std::array<QVector<quint32>, kLevels> tileIndices;
                for (int level = 0; level < levels; ++level) {
                    const int step = 1 << level;
                    const QVector<int> cols = kept(col0, col1, step);
                    const QVector<int> rows = kept(row0, row1, step);
                    QVector<quint32> &out = tileIndices.at(static_cast<std::size_t>(level));
                    for (qsizetype r = 0; r + 1 < rows.size(); ++r)
                        for (qsizetype c = 0; c + 1 < cols.size(); ++c) {
                            const int col = cols.at(c);
                            const int row = rows.at(r);
                            const int nextCol = cols.at(c + 1);
                            const int nextRow = rows.at(r + 1);
                            if (!isFine && !isHorizon && !fineArea.isNull()
                                && fineArea.contains(sampleAt(grid, col, row) + QPointF(grid.step / 2, grid.step / 2)))
                                continue;
                            if (isHorizon && terrainArea.contains(sampleAt(grid, col, row))
                                && terrainArea.contains(sampleAt(grid, nextCol, nextRow)))
                                continue;
                            if (givesWayToBench && land.hasBenchTile(col / kFineCellsABenchTile, row / kFineCellsABenchTile))
                                continue;
                            out.append({corner(col, row), corner(nextCol, row), corner(nextCol, nextRow),
                                        corner(col, row), corner(nextCol, nextRow), corner(col, nextRow)});
                        }
                    if (!isFine)
                        continue;
                    // The skirt's corners keep their height and carry their drop
                    // (kSkirtStepM a step, in the normal's spare byte): the
                    // ground's view lowers them, the sun's leaves the skirt
                    // flat so it casts no line of shade where it shows.
                    const auto drop = static_cast<quint32>(std::clamp(std::ceil(skirtM / kSkirtStepM), 1.0f, 255.0f));
                    auto skirt = [&](int colA, int rowA, int colB, int rowB) {
                        const auto top = static_cast<quint32>(mesh.vertices.size());
                        for (const quint32 index : {corner(colA, rowA), corner(colB, rowB)}) {
                            Vertex hanging = mesh.vertices.at(index);
                            hanging.normal |= drop << 24;
                            mesh.vertices.append(hanging);
                        }
                        out.append({corner(colA, rowA), corner(colB, rowB), top + 1, corner(colA, rowA), top + 1, top});
                    };
                    // None along a cell the bench draws instead: its top ran
                    // straight between corners 20 m apart, over a road that
                    // crossed the edge between them.
                    auto benched = [&](int col, int row) {
                        return givesWayToBench && land.hasBenchTile(col / kFineCellsABenchTile, row / kFineCellsABenchTile);
                    };
                    for (qsizetype c = 0; c + 1 < cols.size(); ++c) {
                        if (!benched(cols.at(c), row0))
                            skirt(cols.at(c), row0, cols.at(c + 1), row0);
                        if (!benched(cols.at(c), row1 - 1))
                            skirt(cols.at(c), row1, cols.at(c + 1), row1);
                    }
                    for (qsizetype r = 0; r + 1 < rows.size(); ++r) {
                        if (!benched(col0, rows.at(r)))
                            skirt(col0, rows.at(r), col0, rows.at(r + 1));
                        if (!benched(col1 - 1, rows.at(r)))
                            skirt(col1, rows.at(r), col1, rows.at(r + 1));
                    }
                }
                if (tileIndices.front().isEmpty())
                    continue;
                for (int level = 0; level < kLevels; ++level) {
                    // A coarse tile draws its one level at every distance.
                    const QVector<quint32> &own = tileIndices.at(static_cast<std::size_t>(level < levels ? level : 0));
                    QVector<quint32> &all = levelIndices.at(static_cast<std::size_t>(level));
                    tile.firstIndex.at(static_cast<std::size_t>(level)) = static_cast<quint32>(all.size());
                    tile.indexCount.at(static_cast<std::size_t>(level)) = static_cast<quint32>(own.size());
                    all += own;
                }
                mesh.tiles.append(tile);
            }
    };
    auto addStrip = [&](const QRectF &strip) {
        if (strip.width() <= 1.5 && strip.height() <= 1.5)
            return;
        const auto cols = std::max(1, static_cast<int>(std::ceil(strip.width() / fine.step)));
        const auto rows = std::max(1, static_cast<int>(std::ceil(strip.height() / fine.step)));
        const auto first = static_cast<quint32>(mesh.vertices.size());
        Tile tile;
        tile.minEastM = static_cast<float>(strip.left());
        tile.maxEastM = static_cast<float>(strip.right());
        tile.minNorthM = static_cast<float>(strip.top());
        tile.maxNorthM = static_cast<float>(strip.bottom());
        tile.minElevationM = std::numeric_limits<float>::max();
        tile.maxElevationM = std::numeric_limits<float>::lowest();
        for (int row = 0; row <= rows; ++row)
            for (int col = 0; col <= cols; ++col) {
                const QPointF map(strip.left() + strip.width() * col / cols, strip.top() + strip.height() * row / rows);
                const auto heightM = static_cast<float>(land.heightAt(map));
                tile.minElevationM = std::min(tile.minElevationM, heightM);
                tile.maxElevationM = std::max(tile.maxElevationM, heightM);
                mesh.vertices.append({static_cast<float>(map.x()), static_cast<float>(map.y()), heightM,
                                      packRgb(land.unlitColourAt(map)) & 0x00ffffffU, normalAt(land, map, fine.step)});
            }
        QVector<quint32> indices;
        for (int row = 0; row < rows; ++row)
            for (int col = 0; col < cols; ++col) {
                const quint32 corner = first + static_cast<quint32>(row * (cols + 1) + col);
                const quint32 above = corner + static_cast<quint32>(cols) + 1;
                indices.append({corner, corner + 1, above + 1, corner, above + 1, above});
            }
        for (std::size_t level = 0; level < levelIndices.size(); ++level) {
            tile.firstIndex.at(level) = static_cast<quint32>(levelIndices.at(level).size());
            tile.indexCount.at(level) = static_cast<quint32>(indices.size());
            levelIndices.at(level) += indices;
        }
        mesh.tiles.append(tile);
    };
    addGrid(land.horizonGrid(), false, false, false, true);
    addGrid(coarse, false, false);
    addGrid(fine, true, true);
    // The coarse cells whose middle lies in the fine grid are left out whole:
    // where one of them reaches past the fine grid's edge, ground to join the two.
    if (!fineArea.isNull()) {
        auto droppedOver = [](double from, double to, double first, double step, int cells) {
            const double lowest = std::ceil((from - first) / step - 0.5);
            const double highest = std::floor((to - first) / step - 0.5);
            return std::pair{first + std::max(0.0, lowest) * step, first + std::min(static_cast<double>(cells) - 1.0, highest + 1.0) * step};
        };
        const QPointF firstSample = sampleAt(coarse, 0, 0);
        const auto [holeWestM, holeEastM] = droppedOver(fineArea.left(), fineArea.right(), firstSample.x(), coarse.step, coarse.cols);
        const auto [holeSouthM, holeNorthM] = droppedOver(fineArea.top(), fineArea.bottom(), firstSample.y(), coarse.step, coarse.rows);
        const double westM = std::min(holeWestM, fineArea.left()), eastM = std::max(holeEastM, fineArea.right());
        const double southM = std::min(holeSouthM, fineArea.top()), northM = std::max(holeNorthM, fineArea.bottom());
        // Under the fine grid's own edge by a little, so the two meet closed.
        constexpr double kTuckM = 1.0;
        for (const QRectF &strip : {QRectF(QPointF(westM, southM), QPointF(fineArea.left() + kTuckM, northM)), QRectF(QPointF(fineArea.right() - kTuckM, southM), QPointF(eastM, northM)),
                                    QRectF(QPointF(fineArea.left(), southM), QPointF(fineArea.right(), fineArea.top() + kTuckM)),
                                    QRectF(QPointF(fineArea.left(), fineArea.bottom() - kTuckM), QPointF(fineArea.right(), northM))})
            addStrip(strip);
    }
    // Along the road, the bench grid's tiles in the fine one's place.
    const Grid bench = land.benchGrid();
    for (const QPoint &tile : land.benchTiles())
        addGrid({bench.x0 + tile.x() * RaceScenery::Surroundings::kBenchTileCells * bench.step,
                 bench.y0 + tile.y() * RaceScenery::Surroundings::kBenchTileCells * bench.step, bench.step,
                 RaceScenery::Surroundings::kBenchTileCells + 1, RaceScenery::Surroundings::kBenchTileCells + 1},
                true, false, true);
    for (const RaceScenery::Surroundings::Tunnel &tunnel : land.tunnels())
        addMountainOver(mesh, levelIndices, land, tunnel);
    // One index list: the first level's, then the second's, then the third's.
    for (int level = 0; level < kLevels; ++level) {
        const auto offset = static_cast<quint32>(mesh.indices.size());
        for (Tile &tile : mesh.tiles)
            tile.firstIndex.at(static_cast<std::size_t>(level)) += offset;
        mesh.indices += levelIndices.at(static_cast<std::size_t>(level));
    }
    return mesh;
}
