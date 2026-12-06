#ifndef COURSETERRAINMESH_H
#define COURSETERRAINMESH_H

#include <QVector>
#include <QtGlobal>

#include <array>

namespace RaceScenery {
class Surroundings;
}

/// The whole map's ground as triangles for the graphics card: the coarse
/// grid everywhere, the fine one along the road in its place, cut into
/// square tiles so only those in view are drawn, the fine ones in less
/// detail further off.
struct CourseTerrainMesh {
    struct Vertex {
        float eastM;
        float northM;
        float elevationM;   // as on the map; the shader scales it and curves it with the Earth
        quint32 rgba;       // bytes r, g, b, a in memory
    };
    /// Levels of detail: every corner, every second one, every fourth.
    static constexpr int kLevels = 3;
    /// A tile: its box on the map (and in elevation), and its triangles at each level.
    struct Tile {
        float minEastM = 0.0f, minNorthM = 0.0f, minElevationM = 0.0f;
        float maxEastM = 0.0f, maxNorthM = 0.0f, maxElevationM = 0.0f;
        std::array<quint32, kLevels> firstIndex{};
        std::array<quint32, kLevels> indexCount{};   // the coarse grid's tiles have only the first level
    };
    QVector<Vertex> vertices;
    QVector<quint32> indices;   // every tile's first level in turn, then every tile's second, then third
    QVector<Tile> tiles;

    static CourseTerrainMesh build(const RaceScenery::Surroundings &land);
    /// 0xRRGGBB to the vertex colour's byte order, opaque.
    static quint32 packRgb(quint32 rgb);
    /// A fine corner's alpha is its light factor over this (never 0); a coarse one's is 0.
    static constexpr double kMaxLightFactor = 1.2;
};

#endif // COURSETERRAINMESH_H
