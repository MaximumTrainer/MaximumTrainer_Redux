#ifndef COURSEGPUVIEW_H
#define COURSEGPUVIEW_H

#include <QImage>
#include <QRect>
#include <QVector>
#include <QRhiWidget>

#include <array>
#include <memory>

class RaceView;
class QRhiBuffer;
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
    double drawMs() const { return m_drawMs; }
    /// Frames drawn so far.
    quint64 frames() const { return m_frames; }

protected:
    void initialize(QRhiCommandBuffer *commands) override;
    void render(QRhiCommandBuffer *commands) override;
    void releaseResources() override;

private:
    RaceView *m_view;
    QRhi *m_rhi = nullptr;
    std::unique_ptr<QRhiBuffer> m_frameUniforms;
    std::unique_ptr<QRhiBuffer> m_skyVertices;
    std::unique_ptr<QRhiBuffer> m_terrainVertices;
    std::unique_ptr<QRhiBuffer> m_terrainIndices;
    std::unique_ptr<QRhiBuffer> m_roadVertices;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_skyPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_terrainPipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_roadPipeline;
    std::unique_ptr<QRhiShaderResourceBindings> m_treeBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_treePipeline;
    std::unique_ptr<QRhiTexture> m_treeAtlas;
    std::unique_ptr<QRhiSampler> m_treeSampler;
    std::unique_ptr<QRhiBuffer> m_treeCorners;
    std::unique_ptr<QRhiBuffer> m_treeInstances;
    std::array<std::array<float, 4>, 9> m_treeRect{};
    std::array<std::array<float, 4>, 9> m_treeShape{};
    quint32 m_treeCount = 0;
    std::unique_ptr<QRhiGraphicsPipeline> m_buildingPipeline;
    std::unique_ptr<QRhiBuffer> m_buildingVertices;
    quint32 m_buildingVertexCount = 0;
    std::unique_ptr<QRhiGraphicsPipeline> m_propPipeline;
    std::unique_ptr<QRhiBuffer> m_propInstances;
    quint32 m_propCount = 0;
    std::unique_ptr<QRhiShaderResourceBindings> m_spriteBindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_spritePipeline;
    std::unique_ptr<QRhiGraphicsPipeline> m_tintPipeline;
    std::unique_ptr<QRhiTexture> m_spriteTexture;
    std::unique_ptr<QRhiSampler> m_spriteSampler;
    std::unique_ptr<QRhiBuffer> m_spriteVertices;
    quint32 m_spriteCapacity = 0;   // vertices
    QImage m_spriteLayer;
    QVector<QRect> m_spriteDirty;   // pixels the last frame's sprites covered
    quint32 m_terrainIndexCount = 0;
    quint32 m_roadCapacity = 0;   // vertices
    QRhiResourceUpdateBatch *m_pendingUploads = nullptr;   // the static meshes, sent with the next frame
    double m_recordMs = 0.0;
    double m_drawMs = 0.0;
    quint64 m_frames = 0;
};

#endif // COURSEGPUVIEW_H
