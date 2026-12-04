#ifndef COURSEGPUVIEW_H
#define COURSEGPUVIEW_H

#include <QRhiWidget>

#include <memory>

class RaceView;
class QRhiBuffer;
class QRhiResourceUpdateBatch;
class QRhiGraphicsPipeline;
class QRhiShaderResourceBindings;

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
    quint32 m_terrainIndexCount = 0;
    quint32 m_roadCapacity = 0;   // vertices
    QRhiResourceUpdateBatch *m_pendingUploads = nullptr;   // the static meshes, sent with the next frame
    double m_recordMs = 0.0;
    double m_drawMs = 0.0;
};

#endif // COURSEGPUVIEW_H
