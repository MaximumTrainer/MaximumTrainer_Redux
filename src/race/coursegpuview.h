#ifndef COURSEGPUVIEW_H
#define COURSEGPUVIEW_H

#include <QFuture>
#include <QHash>
#include <QImage>
#include <QRect>
#include <QRegion>
#include <QVector>
#include <QRhiWidget>

#include <array>
#include <memory>
#include <vector>

#include "courseterrainmesh.h"
#include "gpushapes.h"
#include "graphicsquality.h"
#include "raceview.h"
class QRhiBuffer;
class QRhiRenderPassDescriptor;
class QRhiTextureRenderTarget;
class QRhiResourceUpdateBatch;
class QRhiGraphicsPipeline;
class QRhiSampler;
class QRhiShaderResourceBindings;
class QRhiTexture;

/// The road view drawn by the graphics card (through Qt's QRhi: Direct3D,
/// Metal, Vulkan, OpenGL or WebGL): the sky, the whole map's ground as one
/// mesh, and the road. It sits under the RaceView's cards and reads the
/// camera and the road from it each frame.
class CourseGpuView : public QRhiWidget
{
public:
    explicit CourseGpuView(RaceView *view);
    ~CourseGpuView() override;

    /// The last frame: CPU time spent recording it, GPU time drawing it (0 when the API cannot tell).
    double recordMs() const { return m_recordMs; }
    /// Of it, building the road, riders and crowd; the rest is handing the frame to the driver. Averaged.
    double sceneMs() const { return m_sceneMs; }
    double handOverMs() const { return m_handOverMs; }
    double drawMs() const { return m_drawMs; }
    /// Frames drawn so far.
    quint64 frames() const { return m_frames; }
    /// The RaceView's cards for the next frame (RGBA, premultiplied), drawn over
    /// the road in its last pass: only the tiles that changed since the last
    /// image reach the card. Returns the tiles the image holds anything in.
    QRegion setOverlay(const QImage &overlay);
    /// The cards are drawn here (the course is loaded and its pipelines made).
    bool drawsOverlay() const { return m_overlayPipeline != nullptr; }

protected:
    void initialize(QRhiCommandBuffer *commands) override;
    void render(QRhiCommandBuffer *commands) override;
    void releaseResources() override;

private:
    // What the worker thread works out for the card: the ground mesh and the trees in kind order.
    /// A corner of the shade round a building's foot.
    struct ApronVertex {
        float eastM = 0.0f;
        float northM = 0.0f;
        float elevationM = 0.0f;
        float out = 0.0f;   // 0 at the wall, 1 at the rim
    };
    struct ApronBlock {
        float minEastM = 0.0f;
        float minNorthM = 0.0f;
        float maxEastM = 0.0f;
        float maxNorthM = 0.0f;
        quint32 firstVertex = 0;
        quint32 vertexCount = 0;
    };
    struct PreparedScene {
        CourseTerrainMesh mesh;
        QVector<RaceView::GpuTree> trees;
        QVector<ApronVertex> aprons;
        QVector<ApronBlock> apronBlocks;
    };
    static void buildAprons(const RaceScenery::Surroundings &land, PreparedScene &prepared);
    void buildScene(PreparedScene prepared);
    /// The ground tiles in view, at the detail their distance calls for, as
    /// index ranges (first, count) to draw.
    QVector<QPair<quint32, quint32>> visibleTerrain(const RaceView::GpuFrame &frame, const QMatrix4x4 &viewProjection) const;

    RaceView *m_view;
    QFuture<PreparedScene> m_prepared;
    QRhi *m_rhi = nullptr;
    std::unique_ptr<QRhiBuffer> m_frameUniforms;
    std::unique_ptr<QRhiBuffer> m_skyVertices;
    std::unique_ptr<QRhiBuffer> m_terrainVertices;
    std::unique_ptr<QRhiBuffer> m_terrainIndices;
    QVector<CourseTerrainMesh::Tile> m_terrainTiles;
    std::unique_ptr<QRhiBuffer> m_roadVertices;
    // One set over the frame's uniforms per pipeline: OpenGL sends a set's
    // uniforms again only when the set changes between draws, and pipelines
    // sharing one kept the first frame's (the grass and posts rode along).
    std::vector<std::unique_ptr<QRhiShaderResourceBindings>> m_pipelineBindings;
    // The ground along the road: its cover, a pixel a cell of the fine grid.
    std::unique_ptr<QRhiTexture> m_coverTexture;
    std::unique_ptr<QRhiTexture> m_noiseTable;   // the ground's and road's noise (noise.glsl)
    std::unique_ptr<QRhiTexture> m_coverNormals;   // the ground's normal there, for the verge's light
    std::unique_ptr<QRhiSampler> m_coverSampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_terrainBindings;        // the ground in the mirror and the shafts' mask
    std::unique_ptr<QRhiShaderResourceBindings> m_terrainLitBindings;     // and on screen: its water traces the mirror
    // Where the open water lies in a 100 m square along the road (map metres):
    // the mirror is drawn only while some of it is in view.
    struct WaterExtent {
        double minEastM, maxEastM, minNorthM, maxNorthM, minElevationM, maxElevationM;
    };
    QHash<qint64, WaterExtent> m_waterCells;
    bool waterInView(const RaceView::GpuFrame &frame, const QMatrix4x4 &viewProjection) const;
    // The sun's shadow atlas, drawn first each frame: the depth the sun sees
    // over each of four slices of the view (cascades), a square of it each.
    static constexpr int kSunCascades = 4;
    std::unique_ptr<QRhiTexture> m_sunTexture;   // a depth texture, read with the card's own compare
    std::unique_ptr<QRhiTextureRenderTarget> m_sunTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> m_sunPass;
    // The same atlas, kept as it was: for a frame that draws only some of its squares.
    std::unique_ptr<QRhiTextureRenderTarget> m_sunKeptTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> m_sunKeptPass;
    /// Where the world's middle was in a frame: it moves along with you.
    struct WorldOrigin {
        QPointF map;
        double elevationM = 0.0;
    };
    /// A square of the atlas as last drawn; the far ones are drawn every other frame.
    struct DrawnCascade {
        bool drawn = false;
        QMatrix4x4 toAtlas;
        WorldOrigin origin;
        QVector3D middle, toSun;
        float radiusM = 0.0f, bias = 0.0f, depth = 0.0f;
    };
    std::array<DrawnCascade, kSunCascades> m_drawnCascades;
    /// The reflections' picture as last drawn: on a dry day, for open water only, every other frame.
    struct DrawnMirror {
        bool drawn = false;
        QMatrix4x4 viewProjection;
        WorldOrigin origin;
        QVector3D eye, forward;
        float nearM = 0.0f;
    };
    DrawnMirror m_drawnMirror;
    std::unique_ptr<QRhiSampler> m_sunSampler;
    std::array<std::unique_ptr<QRhiBuffer>, kSunCascades> m_sunUniforms;   // the frame seen from the sun, each cascade
    // A pipeline of the sun's pass, and its set over each cascade's uniforms.
    struct SunPipeline {
        std::unique_ptr<QRhiGraphicsPipeline> pipeline;
        std::array<QRhiShaderResourceBindings *, kSunCascades> bindings{};
    };
    SunPipeline m_sunRiders, m_sunBuildings, m_sunProps, m_sunTrees, m_sunPalms, m_sunLandmarks, m_sunTerrain, m_sunGrass, m_sunPanels;
    SunPipeline m_sunWipe;   // one square of the atlas back to empty
    std::array<float, 4> m_roadside{};
    QVector<RaceView::GpuProp> m_lamps;   // their light at night: the nearest go to the shaders
    std::unique_ptr<QRhiGraphicsPipeline> m_skyPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_terrainPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_roadPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_treePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_palmPipeline;   // its fronds have two sides
    std::unique_ptr<QRhiGraphicsPipeline> m_grassPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_gullPipeline;
    std::unique_ptr<QRhiBuffer> m_gullShape;
    quint32 m_gullVertexCount = 0;
    std::unique_ptr<QRhiGraphicsPipeline> m_treeOutlinePipeline;
    std::unique_ptr<QRhiBuffer> m_grassShape;
    /// A patch of the map and what stands on it: the ground's lowest and
    /// highest, how far its things reach sideways and up.
    struct Patch {
        float minEastM = 1e9f, maxEastM = -1e9f, minNorthM = 1e9f, maxNorthM = -1e9f;
        float lowM = 1e9f, highM = -1e9f, sidewaysM = 0.0f, tallM = 0.0f;
        void add(float eastM, float northM, float elevationM);
    };
    /// What a pass looks through: the view, or a square of the shadow atlas (cascade; the sun's height, 0 under a lamp).
    struct Pass {
        QMatrix4x4 viewProjection;
        int cascade = 0;
        float sunHeight = 0.0f;
    };
    std::unique_ptr<QRhiBuffer> m_grassInstances;   // in order along the road
    QVector<Patch> m_grassPatches;   // of each kGrassPatch tufts in the buffer, which run along the road
    /// The parts of \a runs (tufts of the buffer) that \a pass sees.
    QVector<QPair<quint32, quint32>> grassInSight(const RaceView::GpuFrame &frame, const Pass &pass,
                                                  const QVector<QPair<quint32, quint32>> &runs) const;
    std::unique_ptr<QRhiBuffer> m_butterflyShape;
    std::unique_ptr<QRhiBuffer> m_butterflyInstances;
    quint32 m_butterflyVertexCount = 0;
    /// Instances standing in one square of the map: small life shows only near you.
    struct NearCell {
        float minEastM = 0.0f, maxEastM = 0.0f, minNorthM = 0.0f, maxNorthM = 0.0f;
        quint32 first = 0, count = 0;
    };
    QVector<NearCell> m_butterflyCells;
    std::unique_ptr<QRhiGraphicsPipeline> m_butterflyPipeline;
    std::unique_ptr<QRhiBuffer> m_groundBirdInstances;
    QVector<NearCell> m_groundBirdCells;
    std::unique_ptr<QRhiGraphicsPipeline> m_groundBirdPipeline;
    std::unique_ptr<QRhiBuffer> m_leafShape;
    std::unique_ptr<QRhiBuffer> m_leafInstances;
    QVector<NearCell> m_leafCells;
    std::unique_ptr<QRhiBuffer> m_rainShape;   // one streak: a quad, across and along
    std::unique_ptr<QRhiBuffer> m_rainDrops;   // each drop's place in its box round the eye, and the box
    quint32 m_rainDropCount = 0;
    quint32 m_leafVertexCount = 0;
    std::unique_ptr<QRhiGraphicsPipeline> m_leafPipeline;
    std::unique_ptr<QRhiBuffer> m_animalShape;
    std::unique_ptr<QRhiBuffer> m_animalInstances;
    std::array<quint32, 5> m_animalFirstVertex{};     // per species, and the end
    std::array<QVector<NearCell>, 4> m_animalCells;
    std::unique_ptr<QRhiGraphicsPipeline> m_animalPipeline;
    quint32 m_grassVertexCount = 0;
    std::array<float, 4> m_birds{};   // frame.glsl birds
    std::unique_ptr<QRhiBuffer> m_treeShapes;      // each kind's near and far shape
    std::unique_ptr<QRhiBuffer> m_treeShapeIndices;
    std::unique_ptr<QRhiBuffer> m_treeInstances;   // every tree, by kind then block
    struct TreeKindDraw {
        quint32 firstVertex = 0, vertexCount = 0, firstInstance = 0, instanceCount = 0;
    };
    std::array<TreeKindDraw, GpuShapes::kTreeKinds> m_treeKinds{};
    // Every tree is on the card once (m_treeInstances), by kind and then by
    // 128 m block; each frame the blocks in view are picked with the shapes
    // their distances span (near, far, distant: treebody.glsl shows the
    // right one for each tree).
    QVector<RaceView::GpuTree> m_trees;
    struct TreeShapes {
        quint32 nearFirst = 0, nearCount = 0, farFirst = 0, farCount = 0, distantFirst = 0, distantCount = 0,
                horizonFirst = 0, horizonCount = 0;   // indices, in that order
    };
    std::array<TreeShapes, GpuShapes::kTreeKinds> m_treeShapeRanges{};
    struct TreeBlock {
        quint32 kind = 0, first = 0, count = 0;
        float minEastM = 0, maxEastM = 0, minNorthM = 0, maxNorthM = 0, lowM = 0, highM = 0, tallestM = 0;
        quint32 firstCell = 0, cellCount = 0;   // the block's own small cells in m_treeCells
    };
    QVector<TreeBlock> m_treeBlocks;
    QVector<TreeBlock> m_treeCells;   // the same trees in smaller squares, for the blocks near by
    enum TreeShape : quint8 { NearShape = 1, FarShape = 2, DistantShape = 4, HorizonShape = 8 };
    struct TreeRun {
        quint32 kind = 0, first = 0, count = 0;   // instances in m_treeInstances
        quint8 shapes = 0;                        // TreeShape bits, always a run of them
        float nearM = 0;                          // the nearest of its blocks
    };
    QVector<TreeRun> m_viewTreeRuns;
    QVector<TreeRun> m_inkTreeRuns;      // the ones near enough for ink lines
    QVector<TreeRun> m_contactTreeRuns;  // and for the soft shadow at the foot
    QVector<TreeRun> m_shaftTreeRuns;    // the sun shafts' mask: no near shapes
    QVector<TreeRun> m_mirrorTreeRuns;   // the wet road's reflections: the near ones, in their far shape
    std::array<QVector<TreeRun>, kSunCascades> m_sunTreeRuns;
    /// Picks this frame's tree blocks: those \a viewProjection sees, and
    /// those each of \a sunViewProjections drawn this frame (\a sunDue) sees.
    void drawRock(QRhiCommandBuffer *commands, const RaceView::GpuFrame &frame, const QMatrix4x4 &viewProjection, double reachM) const;
    void pickTrees(const RaceView::GpuFrame &frame, const QMatrix4x4 &viewProjection,
                   const std::array<QMatrix4x4, kSunCascades> &sunViewProjections,
                   const std::array<bool, kSunCascades> &sunDue, float sunHeight);
    // A soft dark disc on the ground under each nearby tree, multiplied in.
    std::unique_ptr<QRhiGraphicsPipeline> m_treeShadowPipeline;
    std::unique_ptr<QRhiBuffer> m_treeShadowDisc;
    std::unique_ptr<QRhiGraphicsPipeline> m_apronPipeline;
    std::unique_ptr<QRhiBuffer> m_apronVertices;
    QVector<ApronBlock> m_apronBlocks;
    quint32 m_treeShadowVertexCount = 0;
    quint32 m_treeCount = 0;
    quint64 m_treeTriangles = 0;   // drawn (near and far shapes both counted)
    std::unique_ptr<QRhiGraphicsPipeline> m_buildingPipeline;
    std::unique_ptr<QRhiBuffer> m_buildingVertices;   // grouped by square of the map
    // A square of the map's buildings: its box (base elevations, and the
    // tallest wall over them) and its vertices, drawn only when in view.
    struct BuildingBlock {
        float minEastM = 0.0f, minNorthM = 0.0f, minBaseM = 0.0f;
        float maxEastM = 0.0f, maxNorthM = 0.0f, maxBaseM = 0.0f, tallestM = 0.0f;
        quint32 firstIndex = 0, indexCount = 0;
    };
    QVector<BuildingBlock> m_buildingBlocks;
    std::unique_ptr<QRhiBuffer> m_buildingIndices;
    /// The blocks \a viewProjection (the camera's or a cascade's) sees, as merged index ranges.
    /// For a sun cascade past the first (\a sunHeight over 0), only those whose shadow reaches it.
    QVector<QPair<quint32, quint32>> pickBuildings(const RaceView::GpuFrame &frame, const QMatrix4x4 &viewProjection,
                                                   int cascade = -1, float sunHeight = 0.0f) const;
    quint32 m_buildingVertexCount = 0;
    std::unique_ptr<QRhiGraphicsPipeline> m_propPipeline;
    std::unique_ptr<QRhiBuffer> m_propShapes;      // a post's shape, then a lamp's
    std::unique_ptr<QRhiGraphicsPipeline> m_glowPipeline;
    std::unique_ptr<QRhiBuffer> m_glowQuad;
    std::unique_ptr<QRhiBuffer> m_propInstances;   // the posts, then the lamps
    quint32 m_propCount = 0;
    struct PropCell {
        int kind = 0;
        std::pair<int, int> cell;
        Patch patch;
        quint32 first = 0, count = 0;
    };
    QVector<PropCell> m_propCells;   // by kind, then by square of the map: runs of the prop buffer
    QVector<qsizetype> m_nearPropCells;   // those any pass of this frame may show
    void findNearProps(const QPointF &eyeMap);
    /// Draws the props that \a pass sees within \a rangeM of the eye (each kind its share of it).
    void drawProps(QRhiCommandBuffer *commands, const RaceView::GpuFrame &frame, const Pass &pass, float rangeM) const;
    void drawGlows(QRhiCommandBuffer *commands, QRhiGraphicsPipeline *pipeline, double night) const;
    std::array<TreeKindDraw, 104> m_propKinds{};   // posts, lamps, fences, hay bales, café tables (two), boats, boulders (two), outcrops (two), vine rows, stones (two), fallen logs, snow poles, a mountain village's eight, Flanders' six, shoppers (three), the Riviera's eight, the great climbs' six, a park's twenty-one, the rowing basin's seven, three more vine rows, a frozen lake's four, racehorses, their rail, a rowing boat, swans, a mill's sails, chimney smoke, skiers, a snowplough, a lodge's windows, a horse and carriage, an avenue's traffic, the crowd's barriers (two), hot-air balloons (two), paragliders, Mallorca's three (GpuShapes::prop), then lights without a shape: a tunnel's lamps, a lighthouse's lantern and its beams (glow.vert)
    std::unique_ptr<QRhiGraphicsPipeline> m_tintPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_rainPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_landmarkPipeline;
    std::unique_ptr<QRhiBuffer> m_landmarkVertices;
    quint32 m_landmarkVertexCount = 0;
    std::unique_ptr<QRhiBuffer> m_rockVertices;   // RaceView::gpuRock(), with the landmarks' pipelines
    // Signs and banners: flat panels, their faces painted once onto an atlas.
    std::unique_ptr<QRhiGraphicsPipeline> m_panelPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_fadedPanelPipeline;   // on riders you see through
    std::unique_ptr<QRhiShaderResourceBindings> m_panelBindings, m_fadedPanelBindings;
    std::unique_ptr<QRhiTexture> m_faceTexture;
    std::unique_ptr<QRhiSampler> m_faceSampler;
    std::unique_ptr<QRhiBuffer> m_panelVertices;
    quint32 m_panelCapacity = 0;   // vertices
    QImage m_faces;
    QHash<QString, QRectF> m_facePlaces;   // in atlas pixels
    QPointF m_faceShelf;                   // where the next face goes
    double m_faceShelfHeight = 0.0;
    /// The face's place on the atlas, painting it there first if it is new;
    /// \a changed is set when the atlas has to be sent again.
    QRectF placeFace(const RaceView::GpuPanel &panel, bool &changed);
    std::unique_ptr<QRhiGraphicsPipeline> m_riderPipeline;
    // Sun shafts (shafts.glsl): how far each quarter-screen pixel reaches,
    // the sunlit air along it, added onto the view.
    std::unique_ptr<QRhiTexture> m_shaftMask;
    std::unique_ptr<QRhiTexture> m_shaftRays;
    std::unique_ptr<QRhiTextureRenderTarget> m_shaftMaskTarget;
    std::unique_ptr<QRhiTextureRenderTarget> m_shaftRaysTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> m_shaftMaskPass;
    std::unique_ptr<QRhiRenderPassDescriptor> m_shaftRaysPass;
    std::unique_ptr<QRhiSampler> m_shaftSampler;
    // The wet road's reflections: the scene drawn again at half size (colour
    // and depth), which road.frag traces its mirrored rays across.
    std::unique_ptr<QRhiTexture> m_mirrorColour;
    std::unique_ptr<QRhiTexture> m_mirrorDepth;
    std::unique_ptr<QRhiTextureRenderTarget> m_mirrorTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> m_mirrorPass;
    std::unique_ptr<QRhiSampler> m_mirrorSampler;
    std::unique_ptr<QRhiSampler> m_mirrorDepthSampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_roadBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorSkyPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorTerrainPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorBuildingPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorPropPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorTreePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorLandmarkPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorPanelPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorRiderPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_mirrorGlowPipeline;
    QSize m_mirrorSize;
    std::unique_ptr<QRhiShaderResourceBindings> m_shaftRaysBindings;
    std::unique_ptr<QRhiShaderResourceBindings> m_shaftAddBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_shaftSkyPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_shaftTerrainPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_shaftBuildingPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_shaftTreePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_shaftRaysPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_shaftAddPipeline;
    QSize m_shaftSize;
    // Below High: the view drawn into this at fewer pixels, then stretched (smoothly) onto the widget.
    std::unique_ptr<QRhiTexture> m_sceneColour;
    std::unique_ptr<QRhiRenderBuffer> m_sceneSamples;
    std::unique_ptr<QRhiRenderBuffer> m_sceneDepth;
    std::unique_ptr<QRhiTextureRenderTarget> m_sceneTarget;
    std::unique_ptr<QRhiRenderPassDescriptor> m_scenePass;
    std::unique_ptr<QRhiShaderResourceBindings> m_upscaleBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_upscalePipeline;
    std::unique_ptr<QRhiTexture> m_overlayTexture;
    std::unique_ptr<QRhiShaderResourceBindings> m_overlayBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_overlayPipeline;
    QImage m_overlay;
    QRegion m_overlayStale;   // what the texture lacks of m_overlay
    QRegion m_overlayOccupied;
    void uploadOverlay(QRhiResourceUpdateBatch *updates);
    void drawOverlay(QRhiCommandBuffer *commands);
    QSize m_sceneSize;
    QSize scenePixels() const;
    QRhiRenderPassDescriptor *scenePass() const;
    int sceneSampleCount() const;
    std::unique_ptr<QRhiGraphicsPipeline> m_shadowPipeline;
    std::unique_ptr<QRhiBuffer> m_riderVertices;
    quint32 m_riderCapacity = 0;   // vertices
    quint32 m_terrainIndexCount = 0;
    quint32 m_roadCapacity = 0;   // vertices
    QRhiResourceUpdateBatch *m_pendingUploads = nullptr;   // the static meshes, sent with the next frame
    double m_recordMs = 0.0;
    double m_sceneMs = 0.0;
    double m_handOverMs = 0.0;
    double m_drawMs = 0.0;
    GraphicsQuality::Budget m_budget;
    bool m_levelGuessed = false;   // nothing saved: guess from the card once it is known
    quint64 m_frames = 0;
};

#endif // COURSEGPUVIEW_H
