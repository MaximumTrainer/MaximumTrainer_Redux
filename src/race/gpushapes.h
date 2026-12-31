#ifndef GPUSHAPES_H
#define GPUSHAPES_H

#include <QColor>
#include <QString>
#include <QVector3D>
#include <QVector>

/// Solid shapes for the course on the graphics card: trees, landmarks.
namespace GpuShapes {

/// A corner of a shape: its own metres (y up), its outward normal, its colour.
struct Vertex {
    float x, y, z;
    float nx, ny, nz;
    quint32 rgba;   // bytes r, g, b, a in memory
};

class Builder
{
public:
    QVector<Vertex> vertices;

    /// A tube from \a from to \a to, \a sides round, closed at both ends.
    void tube(const QVector3D &from, const QVector3D &to, float fromRadius, float toRadius, const QColor &colour, int sides);
    /// One ring of a body: its middle, and how far it reaches across and front to back.
    struct Section {
        QVector3D middle;
        float acrossR, deepR;
    };
    /// A smooth body or limb through \a sections, from the lowest up, turned \a yaw radians about y.
    void body(const QVector<Section> &sections, const QColor &colour, int sides, float yaw = 0.0f);
    /// An ellipsoid with \a radii along x, y and z.
    void ball(const QVector3D &centre, const QVector3D &radii, const QColor &colour, int rings, int segments);
    /// A flat quad seen from both sides.
    void leaf(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QVector3D &d, const QColor &colour);
    /// A box with its faces flat-lit: \a centre of its base, \a size, turned \a yaw radians about y.
    void box(const QVector3D &baseCentre, const QVector3D &size, const QColor &colour, float yaw = 0.0f);
    /// A pyramid roof on a box's top: \a baseCentre, width, depth, height.
    void pyramid(const QVector3D &baseCentre, float width, float depth, float height, const QColor &colour, float yaw = 0.0f);
    /// A ridged roof on \a baseCentre: the ridge runs along x (turned by \a yaw), \a width x \a depth, \a height tall.
    void gable(const QVector3D &baseCentre, float width, float depth, float height, const QColor &colour, float yaw = 0.0f);
    /// The top half of an ellipsoid.
    void dome(const QVector3D &centre, const QVector3D &radii, const QColor &colour, int rings, int segments);
    /// A flat quad, corners in order round it.
    void quad(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QVector3D &d, const QColor &colour);
    /// One triangle, its normal from its winding (counter-clockwise seen from outside).
    void flatTriangle(const QVector3D &a, const QVector3D &b, const QVector3D &c, const QColor &colour);

    /// A round spire on \a base, \a sides round, its underside closed.
    void cone(const QVector3D &base, float radius, float height, const QColor &colour, int sides);
    /// Drops the triangles nobody can see: those inside the balls, and those with no area.
    void dropHidden();

private:
    struct Ball {
        QVector3D centre, radii;
        float innerShare;   // the largest sphere inside its facets, of its radius
    };
    QVector<Ball> m_balls;
    void add(const QVector3D &position, const QVector3D &normal, const QColor &colour);
};

/// Appends \a shape's distinct corners to \a corners and its triangles to
/// \a indices: the card then works out each corner once, not once a triangle.
void appendIndexed(const QVector<Vertex> &shape, QVector<Vertex> &corners, QVector<quint32> &indices);

/// The tree of \a kind (RaceView's tree pictures, in order) one metre tall,
/// standing on the origin: detailed when \a near, else a few shapes.
QVector<Vertex> tree(int kind, bool near);
/// The same tree seen from far off (GraphicsQuality::Budget::distantTreeM): one simple crown
/// in its colours and proportions; empty for a kind that keeps its far shape.
QVector<Vertex> distantTree(int kind);
/// And from past kHorizonTreeM, where it is a few pixels tall: the same outline in the fewest triangles.
QVector<Vertex> horizonTree(int kind);
constexpr double kHorizonTreeM = 1200.0;   // treebody.glsl

/// A landmark of \a kind (RaceScenery's: steeple, eiffel, mast, ...) \a heightM
/// tall where it has a height of its own, in its own metres: its foot at the
/// origin, its front towards +z, walls running 5 m below it for a slope.
/// Empty for the kinds that are signs.
QVector<Vertex> landmark(const QString &kind, double heightM);

/// A roadside post (kind 0: white, a red top, a metre tall) or a street
/// lamp (kind 1: an iron pole and its lantern), and the rest prop.vert lists, in metres, its foot at the origin.
QVector<Vertex> prop(int kind);

/// How many tree kinds there are.
constexpr int kTreeKinds = 19;

} // namespace GpuShapes

#endif // GPUSHAPES_H
