#include "courseterrainmesh.h"

#include "racescenery.h"

#include <QPointF>
#include <QRectF>

#include <algorithm>
#include <cmath>

quint32 CourseTerrainMesh::packRgb(quint32 rgb)
{
    return ((rgb >> 16) & 0xffU) | (((rgb >> 8) & 0xffU) << 8) | ((rgb & 0xffU) << 16) | 0xff000000U;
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

    // The fine grid's colour comes from its cover picture in the shader: its
    // corners carry only how the light shades them, in their alpha.
    auto addGrid = [&](const Grid &grid, bool skipFine) {
        if (grid.cols < 2 || grid.rows < 2)
            return;
        const auto first = static_cast<quint32>(mesh.vertices.size());
        for (int row = 0; row < grid.rows; ++row)
            for (int col = 0; col < grid.cols; ++col) {
                const QPointF map = sampleAt(grid, col, row);
                quint32 rgba = packRgb(land.colourAt(map)) & 0x00ffffffU;   // alpha 0: a coarse corner
                if (!skipFine) {
                    const double shade = RaceScenery::Surroundings::lightFactor(land.lightAt(map)) / kMaxLightFactor;
                    const auto alpha = static_cast<quint32>(std::clamp(std::lround(shade * 255.0), 1L, 255L));
                    rgba = (rgba & 0x00ffffffU) | (alpha << 24);
                }
                mesh.vertices.append({static_cast<float>(map.x()), static_cast<float>(map.y()),
                                      static_cast<float>(land.heightAt(map)), rgba});
            }
        for (int row = 0; row + 1 < grid.rows; ++row)
            for (int col = 0; col + 1 < grid.cols; ++col) {
                if (skipFine && !fineArea.isNull()
                    && fineArea.contains(sampleAt(grid, col, row) + QPointF(grid.step / 2, grid.step / 2)))
                    continue;
                const quint32 southWest = first + static_cast<quint32>(row * grid.cols + col);
                const quint32 southEast = southWest + 1;
                const quint32 northWest = southWest + static_cast<quint32>(grid.cols);
                const quint32 northEast = northWest + 1;
                mesh.indices.append({southWest, southEast, northEast, southWest, northEast, northWest});
            }
    };
    addGrid(coarse, true);
    addGrid(fine, false);
    return mesh;
}
