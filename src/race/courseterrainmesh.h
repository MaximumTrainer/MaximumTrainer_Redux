#ifndef COURSETERRAINMESH_H
#define COURSETERRAINMESH_H

#include <QVector>
#include <QtGlobal>

namespace RaceScenery {
class Surroundings;
}

/// The whole map's ground as one triangle mesh for the graphics card: the
/// coarse grid everywhere, the fine one along the road in its place.
struct CourseTerrainMesh {
    struct Vertex {
        float eastM;
        float northM;
        float elevationM;   // as on the map; the shader scales it and curves it with the Earth
        quint32 rgba;       // bytes r, g, b, a in memory
    };
    QVector<Vertex> vertices;
    QVector<quint32> indices;

    static CourseTerrainMesh build(const RaceScenery::Surroundings &land);
    /// 0xRRGGBB to the vertex colour's byte order, opaque.
    static quint32 packRgb(quint32 rgb);
    /// A fine corner's alpha is its light factor over this (never 0); a coarse one's is 0.
    static constexpr double kMaxLightFactor = 1.2;
};

#endif // COURSETERRAINMESH_H
