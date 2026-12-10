#ifndef COURSETERRAINMESH_H
#define COURSETERRAINMESH_H

#include <QPointF>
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
        quint32 rgba;       // the cover's colour before any light; alpha 255 on the fine grid (its colour comes from the cover picture)
        quint32 normal;     // world axes (x east, y up, z south), each byte -1..1 as 0..255, at the drawn steepness;
                            // the top byte: a skirt corner's drop, in kSkirtStepM steps
    };
    static constexpr float kSkirtStepM = 2.0f;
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
    /// Climbs are drawn this much steeper than they are (frame.glsl params.y); normals follow.
    static constexpr double kElevationScale = 1.5;
    /// The ground's normal at \a map, a corner of a grid \a stepM apart, from the triangles round it.
    static quint32 normalAt(const RaceScenery::Surroundings &land, const QPointF &map, double stepM, bool onHorizon = false);
};

#endif // COURSETERRAINMESH_H
