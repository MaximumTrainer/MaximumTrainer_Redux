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
    addGrid(land.horizonGrid(), false, false, false, true);
    addGrid(coarse, false, false);
    addGrid(fine, true, true);
    // Along the road, the bench grid's tiles in the fine one's place.
    const Grid bench = land.benchGrid();
    for (const QPoint &tile : land.benchTiles())
        addGrid({bench.x0 + tile.x() * RaceScenery::Surroundings::kBenchTileCells * bench.step,
                 bench.y0 + tile.y() * RaceScenery::Surroundings::kBenchTileCells * bench.step, bench.step,
                 RaceScenery::Surroundings::kBenchTileCells + 1, RaceScenery::Surroundings::kBenchTileCells + 1},
                true, false, true);
    // One index list: the first level's, then the second's, then the third's.
    for (int level = 0; level < kLevels; ++level) {
        const auto offset = static_cast<quint32>(mesh.indices.size());
        for (Tile &tile : mesh.tiles)
            tile.firstIndex.at(static_cast<std::size_t>(level)) += offset;
        mesh.indices += levelIndices.at(static_cast<std::size_t>(level));
    }
    return mesh;
}
