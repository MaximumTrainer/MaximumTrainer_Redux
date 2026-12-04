#include "coursegpuview.h"

#include "courseterrainmesh.h"
#include "racecourse.h"
#include "racescenery.h"
#include "racesimulation.h"
#include "raceview.h"

#include <QElapsedTimer>
#include <QFile>
#include <QtDebug>
#include <rhi/qrhi.h>

#include <array>
#include <cstring>

namespace {

constexpr float kNearM = 1.0f;
constexpr float kFarM = 40000.0f;
constexpr float kFovDeg = 60.0f;
constexpr float kElevationScale = 1.5f;
constexpr float kEarthRadiusM = 6371000.0f;
constexpr float kHazeM = 11000.0f;
const QColor kGroundHaze(0xa9, 0xc2, 0xd6);

// The shaders' Frame block (std140).
struct FrameUniforms {
    std::array<float, 16> viewProjection;
    std::array<float, 16> screen;
    std::array<float, 4> originEye;
    std::array<float, 4> params;
    std::array<float, 4> hazeColour;
    std::array<float, 4> skyTop;
    std::array<float, 4> skyHorizon;
    std::array<float, 4> skyBand;
};

std::array<float, 16> columns(const QMatrix4x4 &matrix)
{
    std::array<float, 16> result{};
    std::memcpy(result.data(), matrix.constData(), sizeof(result));
    return result;
}

std::array<float, 4> rgb(const QColor &colour)
{
    return {colour.redF(), colour.greenF(), colour.blueF(), 1.0f};
}

QShader loadShader(const QString &name)
{
    QFile file(QStringLiteral(":/course/shaders/%1.qsb").arg(name));
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Course GPU view: no shader" << name;
        return {};
    }
    return QShader::fromSerialized(file.readAll());
}

} // namespace

CourseGpuView::CourseGpuView(RaceView *view) : m_view(view)
{
    setSampleCount(4);
    // Reparented rather than created inside the view: a window already on
    // screen switches to GPU compositing only when a GPU widget moves in.
    setParent(view);
}

CourseGpuView::~CourseGpuView() = default;

void CourseGpuView::releaseResources()
{
    m_skyPipeline.reset();
    m_terrainPipeline.reset();
    m_roadPipeline.reset();
    m_bindings.reset();
    m_frameUniforms.reset();
    m_skyVertices.reset();
    m_terrainVertices.reset();
    m_terrainIndices.reset();
    m_roadVertices.reset();
    m_roadCapacity = 0;
    if (m_pendingUploads) {
        m_pendingUploads->release();
        m_pendingUploads = nullptr;
    }
}

void CourseGpuView::initialize(QRhiCommandBuffer *)
{
    if (m_rhi != rhi()) {
        releaseResources();
        m_rhi = rhi();
        qInfo().noquote() << "Course view on the GPU:" << m_rhi->backendName() << m_rhi->driverInfo().deviceName;
    }
    if (m_skyPipeline)
        return;

    m_frameUniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(FrameUniforms)));
    m_frameUniforms->create();
    const std::array<float, 12> skyCorners = {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
    m_skyVertices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(skyCorners)));
    m_skyVertices->create();

    const RaceScenery::Surroundings *land = m_view->race()->course().surroundings();
    const CourseTerrainMesh mesh = land ? CourseTerrainMesh::build(*land) : CourseTerrainMesh();
    m_terrainIndexCount = static_cast<quint32>(mesh.indices.size());
    m_terrainVertices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                             static_cast<quint32>(std::max<qsizetype>(1, mesh.vertices.size()) * sizeof(CourseTerrainMesh::Vertex))));
    m_terrainVertices->create();
    m_terrainIndices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer,
                                            static_cast<quint32>(std::max<qsizetype>(1, mesh.indices.size()) * sizeof(quint32))));
    m_terrainIndices->create();

    QRhiResourceUpdateBatch *uploads = m_rhi->nextResourceUpdateBatch();
    uploads->uploadStaticBuffer(m_skyVertices.get(), skyCorners.data());
    if (!mesh.vertices.isEmpty()) {
        uploads->uploadStaticBuffer(m_terrainVertices.get(), mesh.vertices.constData());
        uploads->uploadStaticBuffer(m_terrainIndices.get(), mesh.indices.constData());
    }
    // Sent with the first frame.
    m_pendingUploads = uploads;

    m_bindings.reset(m_rhi->newShaderResourceBindings());
    m_bindings->setBindings({QRhiShaderResourceBinding::uniformBuffer(
        0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_frameUniforms.get())});
    m_bindings->create();

    auto pipeline = [&](const QString &shader, QRhiVertexInputLayout layout, bool depth) {
        std::unique_ptr<QRhiGraphicsPipeline> made(m_rhi->newGraphicsPipeline());
        made->setShaderStages({{QRhiShaderStage::Vertex, loadShader(shader + QStringLiteral(".vert"))},
                               {QRhiShaderStage::Fragment, loadShader(shader + QStringLiteral(".frag"))}});
        made->setVertexInputLayout(layout);
        made->setShaderResourceBindings(m_bindings.get());
        made->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        made->setSampleCount(sampleCount());
        made->setDepthTest(depth);
        made->setDepthWrite(depth);
        made->setCullMode(QRhiGraphicsPipeline::None);
        made->create();
        return made;
    };
    QRhiVertexInputLayout skyLayout;
    skyLayout.setBindings({{2 * sizeof(float)}});
    skyLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
    m_skyPipeline = pipeline(QStringLiteral("sky"), skyLayout, false);

    QRhiVertexInputLayout meshLayout;
    meshLayout.setBindings({{sizeof(CourseTerrainMesh::Vertex)}});
    meshLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                              {0, 1, QRhiVertexInputAttribute::UNormByte4, 3 * sizeof(float)}});
    m_terrainPipeline = pipeline(QStringLiteral("terrain"), meshLayout, true);
    m_roadPipeline = pipeline(QStringLiteral("world"), meshLayout, true);
}

void CourseGpuView::render(QRhiCommandBuffer *commands)
{
    QElapsedTimer timer;
    timer.start();
    const QSize pixels = renderTarget()->pixelSize();
    const RaceView::GpuFrame frame = m_view->gpuFrame(size());

    QMatrix4x4 projection = m_rhi->clipSpaceCorrMatrix();
    projection.perspective(kFovDeg, static_cast<float>(pixels.width()) / static_cast<float>(std::max(1, pixels.height())),
                           kNearM, kFarM);
    QMatrix4x4 screen = m_rhi->clipSpaceCorrMatrix();
    screen.ortho(0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f);

    FrameUniforms uniforms{};
    uniforms.viewProjection = columns(projection * frame.view);
    uniforms.screen = columns(screen);
    uniforms.originEye = {static_cast<float>(frame.originMap.x()), static_cast<float>(frame.originMap.y()),
                          static_cast<float>(frame.eyeMap.x()), static_cast<float>(frame.eyeMap.y())};
    uniforms.params = {static_cast<float>(frame.originElevationM), kElevationScale, kEarthRadiusM, kHazeM};
    uniforms.hazeColour = rgb(kGroundHaze);
    uniforms.skyTop = rgb(frame.skyTop);
    uniforms.skyHorizon = rgb(frame.skyHorizon);
    uniforms.skyBand = {static_cast<float>(frame.horizonShare), 0.0f, 0.0f, 0.0f};

    QRhiResourceUpdateBatch *updates = m_pendingUploads ? m_pendingUploads : m_rhi->nextResourceUpdateBatch();
    m_pendingUploads = nullptr;
    updates->updateDynamicBuffer(m_frameUniforms.get(), 0, sizeof(uniforms), &uniforms);
    const auto roadCount = static_cast<quint32>(frame.road.size());
    if (roadCount > m_roadCapacity) {
        m_roadCapacity = roadCount + roadCount / 2;
        m_roadVertices.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                              m_roadCapacity * sizeof(RaceView::GpuVertex)));
        m_roadVertices->create();
    }
    if (roadCount > 0)
        updates->updateDynamicBuffer(m_roadVertices.get(), 0, roadCount * sizeof(RaceView::GpuVertex), frame.road.constData());

    commands->beginPass(renderTarget(), kGroundHaze, {1.0f, 0}, updates);
    commands->setViewport({0.0f, 0.0f, static_cast<float>(pixels.width()), static_cast<float>(pixels.height())});

    commands->setGraphicsPipeline(m_skyPipeline.get());
    commands->setShaderResources();
    const QRhiCommandBuffer::VertexInput sky(m_skyVertices.get(), 0);
    commands->setVertexInput(0, 1, &sky);
    commands->draw(6);

    if (m_terrainIndexCount > 0) {
        commands->setGraphicsPipeline(m_terrainPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput terrain(m_terrainVertices.get(), 0);
        commands->setVertexInput(0, 1, &terrain, m_terrainIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
        commands->drawIndexed(m_terrainIndexCount);
    }
    if (roadCount > 0) {
        commands->setGraphicsPipeline(m_roadPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput road(m_roadVertices.get(), 0);
        commands->setVertexInput(0, 1, &road);
        commands->draw(roadCount);
    }
    commands->endPass();

    m_recordMs = static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
    m_drawMs = commands->lastCompletedGpuTime() * 1000.0;
}
