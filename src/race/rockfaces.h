#pragma once

#include <QPointF>
#include <QColor>
#include <QHash>
#include <QPoint>
#include <QVector>
#include <QVector3D>

#include <array>
#include <functional>
#include <optional>

/// The rock a road is cut into, as one broken face along it that runs back
/// into the hill (or the earth banks of a sunken lane), and the cliff round a tunnel's mouths.
class RockFaces
{
public:
    /// As RaceView::GpuShapeVertex: on the map, at a real height, drawn metres up from it.
    struct Vertex {
        float eastM, northM, baseM, upM;
        float nx, ny, nz;
        quint32 rgba;
    };
    /// A run of vertices near each other, so what is out of sight is left out.
    struct Chunk {
        quint32 first = 0, count = 0;
        QVector3D low, high;   // map metres east, north; real metres up
    };
    struct Mouth {
        QPointF middle;
        QPointF inwards;   // into the mountain, one metre long
        double levelM = 0.0;
    };
    struct Site {
        double lengthM = 0.0;
        bool brown = false;   // gneiss, not limestone
        bool earth = false;   // no rock at all: a sunken lane's bank, grown over
        std::function<QPointF(double distanceM, double lateralM)> mapPoint;   // lateral from the road's middle, right positive
        std::function<double(double distanceM)> roadLevelM;
        std::function<double(double distanceM, bool right)> topM;             // the rock over the road, real metres; 0 none
        std::function<bool(const QPointF &map, double clearanceM)> clearOfRoad;
        std::function<bool(const QPointF &map)> open;                         // no house there
        std::function<double(const QPointF &map)> groundM;
        std::function<QRgb(const QPointF &map)> groundColour;
        std::function<double(const QPointF &map)> mountainM;                  // as it was before the tunnel's cut
        QVector<Mouth> mouths;
    };

    void build(const Site &site);
    const QVector<Vertex> &vertices() const { return m_vertices; }
    const QVector<Chunk> &chunks() const { return m_chunks; }
    /// The rock's own height \a outM out from the road's middle, in real
    /// metres; nothing where there is none.
    std::optional<double> heightAt(double distanceM, bool right, double outM) const;
    // The top of the rock over a spot on the map, in metres; nothing where there is none.
    std::optional<double> topOver(const QPointF &map) const;

private:
    static constexpr double kStepM = 0.9;
    static constexpr int kBeds = 5;
    static constexpr int kTopRow = 2 * kBeds - 1;   // foot, then each bed's edge and the ledge on it
    static constexpr int kBackRows = 7;
    static constexpr int kRows = kTopRow + 1 + kBackRows;
    struct Column {
        bool there = false;
        double baseM = 0.0;
        QPointF at, out;   // the road's middle, and a metre out from it
        std::array<float, kRows> outM{}, upM{};   // drawn metres
    };
    void addTriangle(double baseM, const std::array<QVector3D, 3> &corners, const QVector3D &towards, QRgb colour);
    void addSide(const Site &site, bool right);
    void addMouth(const Site &site, const Mouth &mouth, int number);
    void endChunk(quint32 first);

    std::array<QVector<Column>, 2> m_columns;   // left, right
    QVector<Vertex> m_vertices;
    QHash<QPoint, QVector<quint32>> m_cells;   // the first corner of each triangle over a cell
    QVector<Chunk> m_chunks;
    bool m_earth = false;
};
