#include "coursegpuview.h"

#include "courseterrainmesh.h"
#include "racecourse.h"
#include "racescenery.h"
#include "racesimulation.h"
#include "raceview.h"

#include <QElapsedTimer>
#include <QFile>
#include <QImage>
#include <QPainter>
#include <QVarLengthArray>
#include <QtDebug>
#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <utility>
#include <cstddef>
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
    std::array<float, 4> cameraRight;
    std::array<std::array<float, 4>, 9> treeRect;
    std::array<std::array<float, 4>, 9> treeShape;
    std::array<float, 4> props;
    std::array<float, 4> tint;
};

constexpr float kTreeRangeM = 3000.0f;
constexpr float kPropRangeM = 600.0f;
constexpr int kAtlasPadPx = 8;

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

CourseGpuView::CourseGpuView(RaceView *view) : QRhiWidget(view), m_view(view)
{
    setSampleCount(4);
}

CourseGpuView::~CourseGpuView() = default;

void CourseGpuView::resizeSpriteAtlas()
{
    const QSize atlasPixels = spriteAtlasPixels();
    if (!m_spriteTexture || m_spriteTexture->pixelSize() == atlasPixels)
        return;
    m_spriteTexture->setPixelSize(atlasPixels);
    m_spriteTexture->create();
    m_spriteBindings->create();
    m_spriteLayer = QImage(atlasPixels, QImage::Format_RGBA8888_Premultiplied);
    m_spriteLayer.fill(Qt::transparent);
    m_spriteUsedRows = atlasPixels.height();
}

QSize CourseGpuView::spriteAtlasPixels() const
{
    const QSize view = renderTarget() ? renderTarget()->pixelSize() : QSize(1, 1);
    const int limit = m_rhi ? m_rhi->resourceLimit(QRhi::TextureSizeMax) : 4096;
    return {std::clamp(view.width(), 1, limit), std::clamp(m_spriteAtlasViews * view.height(), 1, limit)};
}

void CourseGpuView::releaseResources()
{
    m_skyPipeline.reset();
    m_terrainPipeline.reset();
    m_roadPipeline.reset();
    m_riderPipeline.reset();
    m_riderVertices.reset();
    m_riderCapacity = 0;
    m_bindings.reset();
    m_frameUniforms.reset();
    m_skyVertices.reset();
    m_terrainVertices.reset();
    m_terrainIndices.reset();
    m_roadVertices.reset();
    m_roadCapacity = 0;
    m_treePipeline.reset();
    m_buildingPipeline.reset();
    m_buildingVertices.reset();
    m_buildingVertexCount = 0;
    m_propPipeline.reset();
    m_propInstances.reset();
    m_propCount = 0;
    m_spritePipeline.reset();
    m_tintPipeline.reset();
    m_spriteBindings.reset();
    m_spriteTexture.reset();
    m_spriteSampler.reset();
    m_spriteVertices.reset();
    m_spriteCapacity = 0;
    m_spriteLayer = QImage();
    m_treeBindings.reset();
    m_treeAtlas.reset();
    m_treeSampler.reset();
    m_treeCorners.reset();
    m_treeInstances.reset();
    m_treeCount = 0;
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
        // A software rasterizer draws all this far slower than the CPU path does.
        const QByteArray device = m_rhi->driverInfo().deviceName.toLower();
        const bool software = m_rhi->driverInfo().deviceType == QRhiDriverInfo::CpuDevice || device.contains("llvmpipe")
            || device.contains("softpipe") || device.contains("swiftshader") || device.contains("basic render")
            || device.contains("warp");
        if (software && qEnvironmentVariableIntValue("MT_COURSE_GPU") != 1) {
            QMetaObject::invokeMethod(
                m_view, [view = m_view]() { view->leaveGpu(QStringLiteral("only a software renderer")); }, Qt::QueuedConnection);
            return;
        }
    }
    if (m_skyPipeline) {
        resizeSpriteAtlas();   // a new view size
        return;
    }

    QElapsedTimer buildTimer;
    buildTimer.start();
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

    // Trees: every one along the course, drawn as pictures facing you.
    const QVector<RaceView::GpuTree> &trees = m_view->gpuTrees();
    m_treeCount = static_cast<quint32>(trees.size());
    const QStringList pictures = RaceView::gpuTreePictures();
    QVector<QImage> images;
    int atlasWidth = 0;
    int atlasHeight = 1;
    for (const QString &path : pictures) {
        images.append(QImage(path).convertToFormat(QImage::Format_RGBA8888_Premultiplied));
        atlasWidth += images.constLast().width() + 2 * kAtlasPadPx;
        atlasHeight = std::max(atlasHeight, images.constLast().height() + 2 * kAtlasPadPx);
    }
    QImage atlas(std::max(1, atlasWidth), atlasHeight, QImage::Format_RGBA8888_Premultiplied);
    atlas.fill(Qt::transparent);
    {
        QPainter paint(&atlas);
        paint.setCompositionMode(QPainter::CompositionMode_Source);
        int x = 0;
        for (qsizetype index = 0; index < images.size() && index < static_cast<qsizetype>(m_treeRect.size()); ++index) {
            const QImage &image = images.at(index);
            // The edge pixels repeated into the padding, so smaller mips do not bleed in the neighbours.
            paint.drawImage(QRect(x, 0, image.width() + 2 * kAtlasPadPx, image.height() + 2 * kAtlasPadPx), image);
            paint.drawImage(QPoint(x + kAtlasPadPx, kAtlasPadPx), image);
            m_treeRect.at(index) = {static_cast<float>(x + kAtlasPadPx) / static_cast<float>(atlas.width()),
                                    static_cast<float>(kAtlasPadPx) / static_cast<float>(atlas.height()),
                                    static_cast<float>(x + kAtlasPadPx + image.width()) / static_cast<float>(atlas.width()),
                                    static_cast<float>(kAtlasPadPx + image.height()) / static_cast<float>(atlas.height())};
            m_treeShape.at(index) = {image.height() > 0 ? static_cast<float>(image.width()) / static_cast<float>(image.height()) : 1.0f,
                                     0.0f, 0.0f, 0.0f};
            x += image.width() + 2 * kAtlasPadPx;
        }
    }
    m_treeAtlas.reset(m_rhi->newTexture(QRhiTexture::RGBA8, atlas.size(), 1,
                                        QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
    m_treeAtlas->create();
    m_treeSampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
                                          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_treeSampler->create();
    uploads->uploadTexture(m_treeAtlas.get(), atlas);
    uploads->generateMips(m_treeAtlas.get());
    const std::array<float, 12> treeCorners = {-0.5f, 0.0f, 0.5f, 0.0f, 0.5f, 1.0f, -0.5f, 0.0f, 0.5f, 1.0f, -0.5f, 1.0f};
    m_treeCorners.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(treeCorners)));
    m_treeCorners->create();
    uploads->uploadStaticBuffer(m_treeCorners.get(), treeCorners.data());
    m_treeInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                           static_cast<quint32>(std::max<qsizetype>(1, trees.size()) * sizeof(RaceView::GpuTree))));
    m_treeInstances->create();
    if (!trees.isEmpty())
        uploads->uploadStaticBuffer(m_treeInstances.get(), trees.constData());

    const QVector<RaceView::GpuBuildingVertex> &buildings = m_view->gpuBuildings();
    m_buildingVertexCount = static_cast<quint32>(buildings.size());
    m_buildingVertices.reset(m_rhi->newBuffer(
        QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
        static_cast<quint32>(std::max<qsizetype>(1, buildings.size()) * sizeof(RaceView::GpuBuildingVertex))));
    m_buildingVertices->create();
    if (!buildings.isEmpty())
        uploads->uploadStaticBuffer(m_buildingVertices.get(), buildings.constData());

    const QVector<RaceView::GpuProp> &props = m_view->gpuProps();
    m_propCount = static_cast<quint32>(props.size());
    qInfo().noquote() << QStringLiteral("Course on the GPU: %1 ground triangles, %2 building triangles, %3 trees, %4 posts and lamps, built in %5 ms")
                             .arg(m_terrainIndexCount / 3).arg(m_buildingVertexCount / 3).arg(m_treeCount).arg(m_propCount)
                             .arg(buildTimer.elapsed());
    m_propInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                           static_cast<quint32>(std::max<qsizetype>(1, props.size()) * sizeof(RaceView::GpuProp))));
    m_propInstances->create();
    if (!props.isEmpty())
        uploads->uploadStaticBuffer(m_propInstances.get(), props.constData());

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
    // The riders: solid, premultiplied, some of them see-through.
    m_riderPipeline.reset(m_rhi->newGraphicsPipeline());
    m_riderPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("world.vert"))},
                                      {QRhiShaderStage::Fragment, loadShader(QStringLiteral("world.frag"))}});
    m_riderPipeline->setVertexInputLayout(meshLayout);
    m_riderPipeline->setShaderResourceBindings(m_bindings.get());
    m_riderPipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_riderPipeline->setSampleCount(sampleCount());
    m_riderPipeline->setDepthTest(true);
    m_riderPipeline->setDepthWrite(true);
    m_riderPipeline->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend riderBlend;
    riderBlend.enable = true;
    riderBlend.srcColor = QRhiGraphicsPipeline::One;
    riderBlend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    riderBlend.srcAlpha = QRhiGraphicsPipeline::One;
    riderBlend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_riderPipeline->setTargetBlends({riderBlend});
    m_riderPipeline->create();

    QRhiVertexInputLayout buildingLayout;
    buildingLayout.setBindings({{sizeof(RaceView::GpuBuildingVertex)}});
    buildingLayout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float3, offsetof(RaceView::GpuBuildingVertex, eastM)},
         {0, 1, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuBuildingVertex, rgba)},
         {0, 2, QRhiVertexInputAttribute::Float4, offsetof(RaceView::GpuBuildingVertex, alongM)},
         {0, 3, QRhiVertexInputAttribute::Float4, offsetof(RaceView::GpuBuildingVertex, floors)},
         {0, 4, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuBuildingVertex, shutterRgba)}});
    m_buildingPipeline = pipeline(QStringLiteral("building"), buildingLayout, true);

    QRhiVertexInputLayout propLayout;
    propLayout.setBindings({{2 * sizeof(float)}, {sizeof(RaceView::GpuProp), QRhiVertexInputBinding::PerInstance}});
    propLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}, {1, 1, QRhiVertexInputAttribute::Float4, 0}});
    m_propPipeline = pipeline(QStringLiteral("prop"), propLayout, true);

    // The riders, landmarks and banners: painted by the CPU each frame, each
    // in its own place on an atlas, and laid in at their depths.
    m_spriteSampler.reset(m_rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                            QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_spriteSampler->create();
    m_spriteTexture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, spriteAtlasPixels()));
    m_spriteTexture->create();
    m_spriteLayer = QImage(spriteAtlasPixels(), QImage::Format_RGBA8888_Premultiplied);
    m_spriteLayer.fill(Qt::transparent);
    uploads->uploadTexture(m_spriteTexture.get(), m_spriteLayer);
    m_spriteUsedRows = 0;
    m_spriteBindings.reset(m_rhi->newShaderResourceBindings());
    m_spriteBindings->setBindings(
        {QRhiShaderResourceBinding::uniformBuffer(
             0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_frameUniforms.get()),
         QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_spriteTexture.get(),
                                                   m_spriteSampler.get())});
    m_spriteBindings->create();
    QRhiVertexInputLayout spriteLayout;
    spriteLayout.setBindings({{kSpriteFloats * sizeof(float)}});
    spriteLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                                {0, 1, QRhiVertexInputAttribute::Float2, 3 * sizeof(float)}});
    m_spritePipeline.reset(m_rhi->newGraphicsPipeline());
    m_spritePipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("sprite.vert"))},
                                       {QRhiShaderStage::Fragment, loadShader(QStringLiteral("sprite.frag"))}});
    m_spritePipeline->setVertexInputLayout(spriteLayout);
    m_spritePipeline->setShaderResourceBindings(m_spriteBindings.get());
    m_spritePipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_spritePipeline->setSampleCount(sampleCount());
    m_spritePipeline->setDepthTest(true);
    m_spritePipeline->setDepthWrite(true);
    QRhiGraphicsPipeline::TargetBlend premultiplied;
    premultiplied.enable = true;
    premultiplied.srcColor = QRhiGraphicsPipeline::One;
    premultiplied.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    premultiplied.srcAlpha = QRhiGraphicsPipeline::One;
    premultiplied.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_spritePipeline->setTargetBlends({premultiplied});
    m_spritePipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_spritePipeline->create();

    m_tintPipeline.reset(m_rhi->newGraphicsPipeline());
    m_tintPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("sky.vert"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tint.frag"))}});
    m_tintPipeline->setVertexInputLayout(skyLayout);
    m_tintPipeline->setShaderResourceBindings(m_bindings.get());
    m_tintPipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_tintPipeline->setSampleCount(sampleCount());
    QRhiGraphicsPipeline::TargetBlend multiply;
    multiply.enable = true;
    multiply.srcColor = QRhiGraphicsPipeline::DstColor;
    multiply.dstColor = QRhiGraphicsPipeline::Zero;
    multiply.srcAlpha = QRhiGraphicsPipeline::Zero;
    multiply.dstAlpha = QRhiGraphicsPipeline::One;
    m_tintPipeline->setTargetBlends({multiply});
    m_tintPipeline->create();

    m_treeBindings.reset(m_rhi->newShaderResourceBindings());
    m_treeBindings->setBindings(
        {QRhiShaderResourceBinding::uniformBuffer(
             0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_frameUniforms.get()),
         QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_treeAtlas.get(),
                                                   m_treeSampler.get())});
    m_treeBindings->create();
    QRhiVertexInputLayout treeLayout;
    treeLayout.setBindings({{2 * sizeof(float)}, {sizeof(RaceView::GpuTree), QRhiVertexInputBinding::PerInstance}});
    treeLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0},
                              {1, 1, QRhiVertexInputAttribute::Float4, 0},
                              {1, 2, QRhiVertexInputAttribute::Float, 4 * sizeof(float)}});
    m_treePipeline.reset(m_rhi->newGraphicsPipeline());
    m_treePipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("tree.vert"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tree.frag"))}});
    m_treePipeline->setVertexInputLayout(treeLayout);
    m_treePipeline->setShaderResourceBindings(m_treeBindings.get());
    m_treePipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_treePipeline->setSampleCount(sampleCount());
    m_treePipeline->setDepthTest(true);
    m_treePipeline->setDepthWrite(true);
    m_treePipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_treePipeline->create();
}

void CourseGpuView::render(QRhiCommandBuffer *commands)
{
    if (!m_skyPipeline) {   // handed back to the CPU
        commands->beginPass(renderTarget(), kGroundHaze, {1.0f, 0});
        commands->endPass();
        return;
    }
    if (std::exchange(m_spriteGrow, false))
        resizeSpriteAtlas();
    ++m_frames;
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
    // The camera's right, level: rows of the view matrix are its axes in the world.
    QVector3D right(frame.view(0, 0), 0.0f, frame.view(0, 2));
    right.normalize();
    uniforms.cameraRight = {right.x(), right.y(), right.z(), kTreeRangeM};
    uniforms.treeRect = m_treeRect;
    uniforms.treeShape = m_treeShape;
    const int heightPx = renderTarget()->pixelSize().height();
    const float pixelM = heightPx > 0 ? 2.0f * std::tan(qDegreesToRadians(kFovDeg) / 2.0f) / static_cast<float>(heightPx) : 0.0f;
    uniforms.props = {kPropRangeM, pixelM, 0.0f, 0.0f};
    uniforms.tint = rgb(frame.tint);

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

    // The sprites, painted for this very camera, each in its own place on the atlas.
    QVector<RaceView::GpuSprite> sprites;
    QVector<float> spriteCorners;
    if (!m_spriteLayer.isNull()) {
        const double ratio = static_cast<double>(pixels.width()) / std::max(1, size().width());
        m_spriteLayer.setDevicePixelRatio(ratio);
        const QSizeF atlasSize = QSizeF(m_spriteLayer.size()) / ratio;
        {
            QPainter atlas(&m_spriteLayer);
            atlas.setCompositionMode(QPainter::CompositionMode_Clear);
            atlas.fillRect(QRectF(0, 0, atlasSize.width(), m_spriteUsedRows / ratio), Qt::transparent);
            atlas.setCompositionMode(QPainter::CompositionMode_SourceOver);
            m_view->paintGpuSprites(atlas, atlasSize, size(), sprites);
        }
        // Too small for this view's sprites: a taller atlas from the next frame.
        if (m_view->gpuAtlasFull() && m_spriteAtlasViews < 8
            && spriteAtlasPixels().height() < m_rhi->resourceLimit(QRhi::TextureSizeMax)) {
            ++m_spriteAtlasViews;
            m_spriteGrow = true;
            qInfo("Course on the GPU: sprite atlas %d view heights tall", m_spriteAtlasViews);
        }
        const QSizeF area(std::max(1, size().width()), std::max(1, size().height()));
        // Nearest first, writing depth: where sprites overlap, a pixel is laid in once, by the nearest.
        std::sort(sprites.begin(), sprites.end(),
                  [](const RaceView::GpuSprite &a, const RaceView::GpuSprite &b) { return a.depthM < b.depthM; });
        int usedRows = 0;
        for (const RaceView::GpuSprite &sprite : std::as_const(sprites)) {
            usedRows = std::max(usedRows, static_cast<int>(std::ceil((sprite.atlasAt.y() + sprite.bounds.height()) * ratio)));
            const float depthM = static_cast<float>(std::max(static_cast<double>(kNearM) * 1.05, sprite.depthM));
            const QVector4D clip = projection.map(QVector4D(0.0f, 0.0f, -depthM, 1.0f));
            const float z = clip.z() / clip.w();
            const auto x0 = static_cast<float>(sprite.bounds.left() / area.width());
            const auto x1 = static_cast<float>(sprite.bounds.right() / area.width());
            const auto y0 = static_cast<float>(sprite.bounds.top() / area.height());
            const auto y1 = static_cast<float>(sprite.bounds.bottom() / area.height());
            const auto u0 = static_cast<float>(sprite.atlasAt.x() / atlasSize.width());
            const auto u1 = static_cast<float>((sprite.atlasAt.x() + sprite.bounds.width()) / atlasSize.width());
            const auto v0 = static_cast<float>(sprite.atlasAt.y() / atlasSize.height());
            const auto v1 = static_cast<float>((sprite.atlasAt.y() + sprite.bounds.height()) / atlasSize.height());
            spriteCorners.append({x0, y0, z, u0, v0, x1, y0, z, u1, v0, x1, y1, z, u1, v1,
                                  x0, y0, z, u0, v0, x1, y1, z, u1, v1, x0, y1, z, u0, v1});
        }
        // Send the rows used now or cleared from the last frame.
        const int rows = std::min(m_spriteLayer.height(), std::max(usedRows, m_spriteUsedRows));
        m_spriteUsedRows = usedRows;
        if (rows > 0) {
            QRhiTextureSubresourceUploadDescription part(m_spriteLayer);
            part.setSourceSize(QSize(m_spriteLayer.width(), rows));
            updates->uploadTexture(m_spriteTexture.get(), QRhiTextureUploadDescription({0, 0, part}));
        }
    }
    const QVector<RaceView::GpuVertex> riders = m_view->gpuRiders();
    const auto riderCount = static_cast<quint32>(riders.size());
    if (riderCount > m_riderCapacity) {
        m_riderCapacity = riderCount + riderCount / 2;
        m_riderVertices.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                               static_cast<quint32>(sizeof(RaceView::GpuVertex) * m_riderCapacity)));
        m_riderVertices->create();
    }
    if (riderCount > 0)
        updates->updateDynamicBuffer(m_riderVertices.get(), 0, static_cast<quint32>(sizeof(RaceView::GpuVertex) * riderCount),
                                     riders.constData());
    const auto spriteCount = static_cast<quint32>(spriteCorners.size() / kSpriteFloats);
    if (spriteCount > m_spriteCapacity) {
        m_spriteCapacity = spriteCount + spriteCount / 2;
        m_spriteVertices.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                                static_cast<quint32>(sizeof(float) * kSpriteFloats * m_spriteCapacity)));
        m_spriteVertices->create();
    }
    if (spriteCount > 0)
        updates->updateDynamicBuffer(m_spriteVertices.get(), 0, static_cast<quint32>(sizeof(float) * kSpriteFloats * spriteCount), spriteCorners.constData());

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
    if (m_buildingVertexCount > 0) {
        commands->setGraphicsPipeline(m_buildingPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput buildingInput(m_buildingVertices.get(), 0);
        commands->setVertexInput(0, 1, &buildingInput);
        commands->draw(m_buildingVertexCount);
    }
    if (m_propCount > 0) {
        commands->setGraphicsPipeline(m_propPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput props[] = {{m_treeCorners.get(), 0}, {m_propInstances.get(), 0}};
        commands->setVertexInput(0, 2, props);
        commands->draw(6, m_propCount);
    }
    if (m_treeCount > 0) {
        commands->setGraphicsPipeline(m_treePipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput trees[] = {{m_treeCorners.get(), 0}, {m_treeInstances.get(), 0}};
        commands->setVertexInput(0, 2, trees);
        commands->draw(6, m_treeCount);
    }
    if (roadCount > 0) {
        commands->setGraphicsPipeline(m_roadPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput road(m_roadVertices.get(), 0);
        commands->setVertexInput(0, 1, &road);
        commands->draw(roadCount);
    }
    if (riderCount > 0) {
        commands->setGraphicsPipeline(m_riderPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput riderInput(m_riderVertices.get(), 0);
        commands->setVertexInput(0, 1, &riderInput);
        commands->draw(riderCount);
    }
    if (spriteCount > 0) {
        commands->setGraphicsPipeline(m_spritePipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput spriteInput(m_spriteVertices.get(), 0);
        commands->setVertexInput(0, 1, &spriteInput);
        commands->draw(spriteCount);
    }
    if (frame.tint != QColor(Qt::white)) {
        commands->setGraphicsPipeline(m_tintPipeline.get());
        commands->setShaderResources();
        commands->setVertexInput(0, 1, &sky);
        commands->draw(6);
    }
    commands->endPass();

    m_recordMs = static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
    m_drawMs = commands->lastCompletedGpuTime() * 1000.0;
}
