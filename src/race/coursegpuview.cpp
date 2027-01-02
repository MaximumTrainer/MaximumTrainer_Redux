#include "coursegpuview.h"

#include "setting_keys.h"

#include <cstdint>
#include <limits>
#include "gpushapes.h"

#include "courseterrainmesh.h"
#include "racecourse.h"
#include "racescenery.h"
#include "racesimulation.h"
#include "raceview.h"

#include <QElapsedTimer>
#include <QSettings>
#include <QtConcurrent/QtConcurrentRun>
#include <QFile>
#include <QImage>
#include <QMap>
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
// The near plane comes in to this when a rider is closer than kNearM to the lens.
constexpr float kNearestM = 0.15f;
constexpr float kFarM = 70000.0f;
constexpr float kElevationScale = 1.5f;
constexpr float kEarthRadiusM = 6371000.0f;
constexpr float kHazeM = 1300.0f;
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
    std::array<float, 4> props;
    std::array<float, 4> tint;
    std::array<float, 4> cameraUp;
    std::array<float, 4> cameraForward;
    std::array<float, 4> sun;
    std::array<float, 4> sunColour;
    std::array<float, 4> cloudTop;
    std::array<float, 4> cloudUnder;
    std::array<std::array<float, 4>, RaceView::GpuFrame::kClouds> clouds;
    std::array<std::array<float, 4>, RaceView::GpuFrame::kClouds * 6> puffs;
    std::array<float, 4> roadside;
    std::array<float, 4> wind;
    std::array<float, 4> birds;
    std::array<float, 4> grade;
    std::array<std::array<float, 16>, 4> sunShadow;
    std::array<float, 4> cascadeFar;
    std::array<float, 4> cascadeBias;
    std::array<float, 4> cascadeDepth;
    std::array<float, 4> shadow;
    std::array<float, 4> toonSun;
    std::array<float, 12> birdGround;
    std::array<float, 4> weather;
    std::array<float, 4> mirror;
    std::array<float, 4> eyeWorld;
    std::array<float, 16> mirrorView;
    std::array<float, 4> mirrorEye;
    std::array<float, 4> mirrorForward;
    std::array<std::array<float, 4>, 12> lamps;
};

constexpr double kWaterCellM = 100.0;
constexpr qint64 kWaterCellsAcross = qint64(1) << 20;
qint64 waterCellKey(double eastM, double northM)
{
    return static_cast<qint64>(std::floor(eastM / kWaterCellM)) * kWaterCellsAcross
           + static_cast<qint64>(std::floor(northM / kWaterCellM));
}
// The sun's shadow cascades: each a square of the 2x2 atlas (its size by
// the graphics level), covering the view out to these depths (metres); things
// at least this far along the sun's rays either side of a cascade's middle cast.
constexpr std::array<float, 4> kCascadeFarM = {22.0f, 75.0f, 500.0f, 4000.0f};
constexpr float kCascadeDepthM = 400.0f;
// From these cascades on trees cast with their far shape, then with their
// distant one, where a texel is half a metre or more: the shadow looks the
// same there at a fraction of the triangles.
constexpr std::size_t kFirstSharedCascade = 2;   // from this one on a square is drawn every other frame
constexpr std::size_t kPlainTreeCascade = 1;
constexpr double kDetailCasterM = 40.0;   // and in the first one, past this far from the eye
constexpr std::size_t kSimplestTreeCascade = 2;
constexpr quint32 kPalm = 8;   // of GpuShapes::tree()
// A lamp's shadow map: its glass's height (frame.glsl) and how far off straight down it sees.
constexpr float kLampHeadM = 4.55f;
constexpr float kLampShadowHalfDeg = 70.0f;
// Sun lower than this casts shadows as long as from this high (RaceView draws the same).
constexpr float kLowestShadowSunDeg = 12.0f;
constexpr float kPropRangeM = 600.0f;
constexpr int kPanelFloats = 8;   // a panel corner's place, picture, front and opacity
// The squares of the map props are drawn by: only those near enough to show.
constexpr double kPropCellM = 50.0;
// Grass is told in or out of sight by this many tufts at a time.
constexpr quint32 kGrassPatch = 128;
// How far each kind of prop shows, as a share of the pass's range (prop.vert).
float propReach(int kind)
{
    if (kind == 54)
        return 0.15f;
    if (kind == 82 || kind == 83 || kind == 87 || kind == 90 || kind == 92)
        return 1.0f;
    if (kind == 86)
        return 2.0f;
    if (kind == 93 || kind == 94)
        return 0.35f;
    if (kind == 98 || kind == 99)
        return 0.35f;
    if (kind == 100)
        return 2.0f;
    if (kind == 104)
        return 0.5f;
    if (kind > 94)
        return 3.0f;
    if (kind == 14 || (kind > 15 && kind < 23) || (kind > 25 && kind < 75 && kind != 38 && (kind < 41 || kind > 43) && kind != 53 && (kind < 63 || kind > 69)))
        return 0.35f;
    return kind > 5 && kind < 11 ? 2.0f : kind == 12 || kind == 13 ? 0.15f : kind > 1 && kind != 15 && kind != 38 ? 0.5f : 1.0f;
}

// The four sides of the view (clip space's w ± x, w ± y), as planes in the
// world: a box wholly behind one of them is out of sight.
struct ViewSides {
    std::array<QVector4D, 4> planes;
    explicit ViewSides(const QMatrix4x4 &viewProjection)
    {
        const QVector4D x = viewProjection.row(0);
        const QVector4D y = viewProjection.row(1);
        const QVector4D w = viewProjection.row(3);
        planes = {w + x, w - x, w + y, w - y};
    }
    bool sees(const QVector3D &low, const QVector3D &high) const
    {
        for (const QVector4D &plane : planes) {
            const QVector3D farthest(plane.x() > 0.0f ? high.x() : low.x(), plane.y() > 0.0f ? high.y() : low.y(),
                                     plane.z() > 0.0f ? high.z() : low.z());
            if (QVector3D::dotProduct(plane.toVector3D(), farthest) + plane.w() < 0.0f)
                return false;
        }
        return true;
    }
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

/// Sorts \a items by the 50 m square they stand in; the squares, in that order.
template <typename Cell, typename Item>
QVector<Cell> groupByCell(QVector<Item> &items)
{
    constexpr float kCellM = 50.0f;
    auto square = [](const Item &item) {
        return std::pair(static_cast<int>(std::floor(item.eastM / kCellM)), static_cast<int>(std::floor(item.northM / kCellM)));
    };
    std::stable_sort(items.begin(), items.end(), [&](const Item &a, const Item &b) { return square(a) < square(b); });
    QVector<Cell> cells;
    for (qsizetype at = 0; at < items.size(); ++at) {
        const auto [east, north] = square(items.at(at));
        if (at == 0 || square(items.at(at - 1)) != std::pair(east, north)) {
            Cell cell;
            cell.minEastM = static_cast<float>(east) * kCellM;
            cell.maxEastM = cell.minEastM + kCellM;
            cell.minNorthM = static_cast<float>(north) * kCellM;
            cell.maxNorthM = cell.minNorthM + kCellM;
            cell.first = static_cast<quint32>(at);
            cells.append(cell);
        }
        ++cells.last().count;
    }
    return cells;
}

} // namespace

CourseGpuView::CourseGpuView(RaceView *view) : QRhiWidget(view), m_view(view)
{
    QSettings settings;
    // MT_GRAPHICS=low|medium|high: a level for this run only (renders, benchmarks).
    const QString forced = qEnvironmentVariable("MT_GRAPHICS");
    const std::optional<GraphicsQuality::Level> saved = GraphicsQuality::forcedLevel()
        ? GraphicsQuality::forcedLevel()
        : GraphicsQuality::fromKey(forced.isEmpty() ? AppSettings::read(settings, SettingKeys::Courses::Graphics) : forced);
    m_levelGuessed = !saved;
    m_budget = GraphicsQuality::budget(saved.value_or(GraphicsQuality::Level::High));
    // Scaled down, the view is drawn with its samples into its own target; the widget only shows it.
    setSampleCount(m_budget.renderScale < 1.0 ? 1 : m_budget.sampleCount);
}

QSize CourseGpuView::scenePixels() const
{
    const QSize full = renderTarget() ? renderTarget()->pixelSize() : QSize();
    return QSize(std::max(16, qRound(full.width() * m_budget.renderScale)), std::max(16, qRound(full.height() * m_budget.renderScale)));
}

QRhiRenderPassDescriptor *CourseGpuView::scenePass() const
{
    return m_sceneTarget ? m_scenePass.get() : renderTarget()->renderPassDescriptor();
}

int CourseGpuView::sceneSampleCount() const
{
    return m_sceneTarget ? m_budget.sampleCount : sampleCount();
}

CourseGpuView::~CourseGpuView()
{
    if (m_prepared.isValid())
        m_prepared.waitForFinished();
}

void CourseGpuView::Patch::add(float eastM, float northM, float elevationM)
{
    minEastM = std::min(minEastM, eastM);
    maxEastM = std::max(maxEastM, eastM);
    minNorthM = std::min(minNorthM, northM);
    maxNorthM = std::max(maxNorthM, northM);
    lowM = std::min(lowM, elevationM);
    highM = std::max(highM, elevationM);
}

// Whether any of a patch shows in a pass: near enough, inside its sides and,
// in a shadow map, casting past what the cascade before it lights (as pickTrees()).
static bool inSight(const auto &patch, const RaceView::GpuFrame &frame, const ViewSides &sides, const auto &pass, double reachM)
{
    const QPointF eye = frame.eyeMap;
    const double west = patch.minEastM - patch.sidewaysM;
    const double east = patch.maxEastM + patch.sidewaysM;
    const double south = patch.minNorthM - patch.sidewaysM;
    const double north = patch.maxNorthM + patch.sidewaysM;
    const double nearM = std::hypot(std::max({west - eye.x(), eye.x() - east, 0.0}), std::max({south - eye.y(), eye.y() - north, 0.0}));
    if (nearM > reachM)
        return false;
    const double farM = std::hypot(std::max(std::abs(west - eye.x()), std::abs(east - eye.x())),
                                   std::max(std::abs(south - eye.y()), std::abs(north - eye.y())));
    if (pass.cascade > 0 && pass.sunHeight > 0.0f) {
        constexpr double kDownhillM = 40.0;   // how far below its foot a shadow may land
        const double shadowEndsM = farM + (patch.tallM + kDownhillM) / pass.sunHeight;
        if (shadowEndsM < 0.9 * kCascadeFarM.at(static_cast<std::size_t>(pass.cascade - 1)))
            return false;
    }
    auto up = [&](double groundM, double overM, double distanceM) {
        return static_cast<float>((groundM - frame.originElevationM) * kElevationScale + overM - distanceM * distanceM / (2.0 * kEarthRadiusM));
    };
    constexpr double kSunkM = 1.5;   // feet go into the ground
    const QPointF origin = frame.originMap;
    return sides.sees({static_cast<float>(west - origin.x()), up(patch.lowM, -kSunkM, farM), static_cast<float>(origin.y() - north)},
                      {static_cast<float>(east - origin.x()), up(patch.highM, patch.tallM, nearM), static_cast<float>(origin.y() - south)});
}

QVector<QPair<quint32, quint32>> CourseGpuView::grassInSight(const RaceView::GpuFrame &frame, const Pass &pass,
                                                             const QVector<QPair<quint32, quint32>> &runs) const
{
    constexpr double kGrassFarM = 140.0;   // grass.vert
    const ViewSides sides(pass.viewProjection);
    QVector<QPair<quint32, quint32>> seen;
    for (const auto &[first, count] : runs)
        for (quint32 at = first; at < first + count;) {
            const quint32 patch = at / kGrassPatch;
            const quint32 end = std::min(first + count, (patch + 1) * kGrassPatch);
            if (inSight(m_grassPatches.at(patch), frame, sides, pass, kGrassFarM)) {
                if (!seen.isEmpty() && seen.last().first + seen.last().second == at)
                    seen.last().second += end - at;
                else
                    seen.append({at, end - at});
            }
            at = end;
        }
    return seen;
}

void CourseGpuView::findNearProps(const QPointF &eyeMap)
{
    m_nearPropCells.clear();
    for (qsizetype index = 0; index < m_propCells.size(); ++index) {
        const PropCell &cell = m_propCells.at(index);
        const float reachM = kPropRangeM * propReach(cell.kind) + cell.patch.sidewaysM;
        const auto east = static_cast<float>(eyeMap.x());
        const auto north = static_cast<float>(eyeMap.y());
        if (east > cell.patch.minEastM - reachM && east < cell.patch.maxEastM + reachM && north > cell.patch.minNorthM - reachM
            && north < cell.patch.maxNorthM + reachM)
            m_nearPropCells.append(index);
    }
}

// A soft glow round each lit lamp: the streets' after dark, a tunnel's always,
// a lighthouse's with its beams (glow.vert).
void CourseGpuView::drawGlows(QRhiCommandBuffer *commands, QRhiGraphicsPipeline *pipeline, double night) const
{
    if (!m_glowQuad || !m_propInstances)
        return;
    constexpr std::array<std::size_t, 4> kLit{1, 101, 102, 103};
    constexpr std::size_t kTunnelLamp = 101;
    bool ready = false;
    for (const std::size_t kind : kLit) {
        const TreeKindDraw &lights = m_propKinds.at(kind);
        if (lights.instanceCount == 0 || (night <= 0.01 && kind != kTunnelLamp))
            continue;
        if (!ready) {
            commands->setGraphicsPipeline(pipeline);
            commands->setShaderResources();
            ready = true;
        }
        const QRhiCommandBuffer::VertexInput glowInput[] = {
            {m_glowQuad.get(), 0}, {m_propInstances.get(), lights.firstInstance * static_cast<quint32>(sizeof(RaceView::GpuProp))}};
        commands->setVertexInput(0, 2, glowInput);
        commands->draw(6, lights.instanceCount);
    }
}

void CourseGpuView::drawProps(QRhiCommandBuffer *commands, const RaceView::GpuFrame &frame, const Pass &pass, float rangeM) const
{
    const ViewSides sides(pass.viewProjection);
    for (qsizetype at = 0; at < m_nearPropCells.size();) {
        const PropCell &first = m_propCells.at(m_nearPropCells.at(at));
        const double reachM = rangeM < kPropRangeM ? std::min(rangeM, kPropRangeM * propReach(first.kind)) : rangeM * propReach(first.kind);   // prop.vert
        if (!inSight(first.patch, frame, sides, pass, reachM)) {
            ++at;
            continue;
        }
        // Neighbouring cells in the buffer that also show: one draw.
        quint32 count = first.count;
        for (++at; at < m_nearPropCells.size(); ++at) {
            const PropCell &next = m_propCells.at(m_nearPropCells.at(at));
            if (next.kind != first.kind || next.first != first.first + count || !inSight(next.patch, frame, sides, pass, reachM))
                break;
            count += next.count;
        }
        const TreeKindDraw &draw = m_propKinds.at(static_cast<std::size_t>(first.kind));
        const QRhiCommandBuffer::VertexInput props[] = {
            {m_propShapes.get(), draw.firstVertex * static_cast<quint32>(sizeof(GpuShapes::Vertex))},
            {m_propInstances.get(), first.first * static_cast<quint32>(sizeof(RaceView::GpuProp))}};
        commands->setVertexInput(0, 2, props);
        commands->draw(draw.vertexCount, count);
    }
}

QRectF CourseGpuView::placeFace(const RaceView::GpuPanel &panel, bool &changed)
{
    if (const auto known = m_facePlaces.constFind(panel.key); known != m_facePlaces.cend())
        return *known;
    // Sharp enough to read close up: about 160 pixels a metre, a kilopixel at most across.
    constexpr double kPxPerM = 160.0;
    constexpr double kMaxWidthPx = 1024.0;
    constexpr double kGapPx = 4.0;
    const double perM = std::min(kPxPerM, kMaxWidthPx / std::max(0.1, panel.sizeM.width()));
    const QSizeF size(std::ceil(panel.sizeM.width() * perM), std::ceil(panel.sizeM.height() * perM));
    auto room = [&]() {
        if (m_faceShelf.x() + size.width() > m_faces.width()) {
            m_faceShelf = {0.0, m_faceShelf.y() + m_faceShelfHeight + kGapPx};
            m_faceShelfHeight = 0.0;
        }
        return m_faceShelf.y() + size.height() <= m_faces.height();
    };
    if (!room()) {   // full: start again with the faces in view now
        m_faces.fill(Qt::transparent);
        m_facePlaces.clear();
        m_faceShelf = {};
        m_faceShelfHeight = 0.0;
        if (!room())
            return {};
    }
    const QRectF place(m_faceShelf, size);
    m_faceShelf.rx() += size.width() + kGapPx;
    m_faceShelfHeight = std::max(m_faceShelfHeight, size.height());
    {
        QPainter face(&m_faces);
        face.setRenderHint(QPainter::Antialiasing);
        face.setClipRect(place);
        if (panel.paintFace)
            panel.paintFace(face, place);
    }
    m_facePlaces.insert(panel.key, place);
    changed = true;
    return place;
}

namespace {

constexpr int kOverlayTile = 64;

// The tiles of an image that hold anything (premultiplied: clear is all zero), joined along each row of tiles.
QRegion occupiedTiles(const QImage &image)
{
    static constexpr std::array<uchar, static_cast<std::size_t>(kOverlayTile) * 4> kClear{};
    QRegion occupied;
    const int tilesAcross = (image.width() + kOverlayTile - 1) / kOverlayTile;
    std::vector<char> holds(static_cast<std::size_t>(tilesAcross));
    for (int top = 0; top < image.height(); top += kOverlayTile) {
        const int bottom = std::min(image.height(), top + kOverlayTile);
        std::fill(holds.begin(), holds.end(), 0);
        for (int y = top; y < bottom; ++y) {
            const uchar *line = image.constScanLine(y);
            for (int tile = 0; tile < tilesAcross; ++tile) {
                if (holds.at(static_cast<std::size_t>(tile)))
                    continue;
                const int left = tile * kOverlayTile;
                const std::size_t bytes = static_cast<std::size_t>(std::min(kOverlayTile, image.width() - left)) * 4;
                holds.at(static_cast<std::size_t>(tile)) =
                    static_cast<char>(std::memcmp(line + static_cast<qsizetype>(left) * 4, kClear.data(), bytes) != 0);
            }
        }
        for (int tile = 0; tile < tilesAcross;) {
            if (!holds.at(static_cast<std::size_t>(tile))) {
                ++tile;
                continue;
            }
            const int first = tile;
            while (tile < tilesAcross && holds.at(static_cast<std::size_t>(tile)))
                ++tile;
            occupied += QRect(first * kOverlayTile, top, std::min(tile * kOverlayTile, image.width()) - first * kOverlayTile, bottom - top);
        }
    }
    return occupied;
}

// Of the parts given, those where two images of the same size differ.
QRegion changedWithin(const QRegion &parts, const QImage &now, const QImage &before)
{
    QRegion changed;
    for (const QRect &part : parts)
        for (int top = part.top(); top <= part.bottom(); top += kOverlayTile)
            for (int left = part.left(); left <= part.right(); left += kOverlayTile) {
                const QRect tile = QRect(left, top, kOverlayTile, kOverlayTile) & part;
                const std::size_t bytes = static_cast<std::size_t>(tile.width()) * 4;
                const qsizetype offset = static_cast<qsizetype>(tile.left()) * 4;
                for (int y = tile.top(); y <= tile.bottom(); ++y)
                    if (std::memcmp(now.constScanLine(y) + offset, before.constScanLine(y) + offset, bytes) != 0) {
                        changed += tile;
                        break;
                    }
            }
    return changed;
}

} // namespace

QRegion CourseGpuView::setOverlay(const QImage &overlay)
{
    const QRegion occupied = occupiedTiles(overlay);
    if (overlay.size() != m_overlay.size() || overlay.format() != m_overlay.format())
        m_overlayStale = QRegion(overlay.rect());
    else
        m_overlayStale += changedWithin(occupied | m_overlayOccupied, overlay, m_overlay);
    m_overlay = overlay;
    m_overlayOccupied = occupied;
    return occupied;
}

void CourseGpuView::uploadOverlay(QRhiResourceUpdateBatch *updates)
{
    if (!m_overlayTexture || m_overlay.isNull())
        return;
    if (m_overlayTexture->pixelSize() != m_overlay.size()) {
        m_overlayTexture->setPixelSize(m_overlay.size());
        m_overlayTexture->create();
        m_overlayBindings->create();
        m_overlayStale = QRegion(m_overlay.rect());
    }
    if (m_overlayStale.isEmpty())
        return;
    QVarLengthArray<QRhiTextureUploadEntry, 16> entries;
    for (const QRect &part : m_overlayStale) {
        QRhiTextureSubresourceUploadDescription piece(m_overlay);
        piece.setSourceTopLeft(part.topLeft());
        piece.setSourceSize(part.size());
        piece.setDestinationTopLeft(part.topLeft());
        entries.append(QRhiTextureUploadEntry(0, 0, piece));
    }
    QRhiTextureUploadDescription upload;
    upload.setEntries(entries.cbegin(), entries.cend());
    updates->uploadTexture(m_overlayTexture.get(), upload);
    m_overlayStale = QRegion();
}

void CourseGpuView::drawOverlay(QRhiCommandBuffer *commands)
{
    if (m_overlay.isNull() || m_overlayTexture->pixelSize() != m_overlay.size())
        return;
    const QSize full = renderTarget()->pixelSize();
    commands->setViewport({0.0f, 0.0f, static_cast<float>(full.width()), static_cast<float>(full.height())});
    commands->setGraphicsPipeline(m_overlayPipeline.get());
    commands->setShaderResources();
    const QRhiCommandBuffer::VertexInput sky(m_skyVertices.get(), 0);
    commands->setVertexInput(0, 1, &sky);
    commands->draw(6);
}

void CourseGpuView::releaseResources()
{
    m_skyPipeline.reset();
    m_palmPipeline.reset();
    m_upscalePipeline.reset();
    m_upscaleBindings.reset();
    m_overlayPipeline.reset();
    m_overlayBindings.reset();
    m_overlayTexture.reset();
    m_sceneTarget.reset();
    m_scenePass.reset();
    m_sceneColour.reset();
    m_sceneSamples.reset();
    m_sceneDepth.reset();
    m_terrainPipeline.reset();
    m_roadPipeline.reset();
    m_riderPipeline.reset();
    m_shaftSkyPipeline.reset();
    m_shaftTerrainPipeline.reset();
    m_shaftBuildingPipeline.reset();
    m_shaftTreePipeline.reset();
    m_shaftRaysPipeline.reset();
    m_shaftAddPipeline.reset();
    m_shaftRaysBindings.reset();
    m_shaftAddBindings.reset();
    m_shaftMaskTarget.reset();
    m_shaftRaysTarget.reset();
    m_shaftMaskPass.reset();
    m_shaftRaysPass.reset();
    m_shaftMask.reset();
    m_shaftRays.reset();
    m_shaftSampler.reset();
    m_shaftSize = QSize();
    m_roadBindings.reset();
    for (auto *pipeline : {&m_mirrorSkyPipeline, &m_mirrorTerrainPipeline, &m_mirrorBuildingPipeline, &m_mirrorPropPipeline,
                           &m_mirrorTreePipeline, &m_mirrorLandmarkPipeline, &m_mirrorPanelPipeline, &m_mirrorRiderPipeline,
                           &m_mirrorGlowPipeline})
        pipeline->reset();
    m_mirrorTarget.reset();
    m_mirrorPass.reset();
    m_mirrorColour.reset();
    m_mirrorDepth.reset();
    m_mirrorSampler.reset();
    m_mirrorDepthSampler.reset();
    m_mirrorSize = QSize();
    m_shadowPipeline.reset();
    m_landmarkPipeline.reset();
    m_landmarkVertices.reset();
    m_landmarkVertexCount = 0;
    m_rockVertices.reset();
    m_panelPipeline.reset();
    m_fadedPanelPipeline.reset();
    m_panelBindings.reset();
    m_fadedPanelBindings.reset();
    m_faceTexture.reset();
    m_faceSampler.reset();
    m_panelVertices.reset();
    m_panelCapacity = 0;
    m_riderVertices.reset();
    m_riderCapacity = 0;
    m_pipelineBindings.clear();
    for (SunPipeline *sun : {&m_sunWipe, &m_sunRiders, &m_sunBuildings, &m_sunProps, &m_sunTrees, &m_sunPalms, &m_sunLandmarks, &m_sunTerrain,
                             &m_sunGrass, &m_sunPanels})
        *sun = {};
    m_sunTarget.reset();
    m_sunPass.reset();
    m_sunKeptTarget.reset();
    m_sunKeptPass.reset();
    m_sunTexture.reset();
    m_sunSampler.reset();
    for (auto &uniforms : m_sunUniforms)
        uniforms.reset();
    m_terrainBindings.reset();
    m_terrainLitBindings.reset();
    m_waterCells.clear();
    m_coverTexture.reset();
    m_coverNormals.reset();
    m_noiseTable.reset();
    m_coverSampler.reset();
    m_frameUniforms.reset();
    m_skyVertices.reset();
    m_terrainVertices.reset();
    m_terrainIndices.reset();
    m_terrainTiles.clear();
    m_roadVertices.reset();
    m_roadCapacity = 0;
    m_treePipeline.reset();
    m_treeOutlinePipeline.reset();
    m_treeShadowPipeline.reset();
    m_treeShadowDisc.reset();
    m_apronPipeline.reset();
    m_apronVertices.reset();
    m_apronBlocks.clear();
    m_treeShadowVertexCount = 0;
    m_buildingPipeline.reset();
    m_buildingVertices.reset();
    m_buildingVertexCount = 0;
    m_buildingBlocks.clear();
    m_propPipeline.reset();
    m_glowPipeline.reset();
    m_glowQuad.reset();
    m_propInstances.reset();
    m_propShapes.reset();
    m_propCount = 0;
    m_tintPipeline.reset();
    m_rainPipeline.reset();
    m_rainShape.reset();
    m_rainDrops.reset();
    m_rainDropCount = 0;
    m_treeShapes.reset();
    m_treeShapeIndices.reset();
    m_trees.clear();
    m_treeBlocks.clear();
    m_treeCells.clear();
    m_treeInstances.reset();
    m_treeCount = 0;
    m_grassPipeline.reset();
    m_gullPipeline.reset();
    m_gullShape.reset();
    m_gullVertexCount = 0;
    m_grassShape.reset();
    m_grassInstances.reset();
    m_butterflyShape.reset();
    m_butterflyInstances.reset();
    m_butterflyVertexCount = 0;
    m_butterflyCells.clear();
    m_butterflyPipeline.reset();
    m_leafShape.reset();
    m_leafInstances.reset();
    m_leafCells.clear();
    m_leafVertexCount = 0;
    m_leafPipeline.reset();
    m_animalShape.reset();
    m_animalInstances.reset();
    m_animalFirstVertex = {};
    m_animalCells = {};
    m_animalPipeline.reset();
    m_groundBirdInstances.reset();
    m_groundBirdCells.clear();
    m_groundBirdPipeline.reset();
    m_grassVertexCount = 0;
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
        // A software rasterizer takes a tenth of a second a frame, holding up the whole ride window.
        const QByteArray device = m_rhi->driverInfo().deviceName.toLower();
        const bool software = m_rhi->driverInfo().deviceType == QRhiDriverInfo::CpuDevice || device.contains("llvmpipe")
            || device.contains("softpipe") || device.contains("swiftshader") || device.contains("basic render")
            || device.contains("warp");
        if (software && qEnvironmentVariableIntValue("MT_COURSE_GPU") != 1) {
            QMetaObject::invokeMethod(
                m_view, [view = m_view]() { view->leaveGpu(QStringLiteral("only a software renderer")); }, Qt::QueuedConnection);
            return;
        }
        // No level picked yet: a first guess from the card, kept for the rides
        // after. Not from a software renderer forced on for screenshots.
        if (m_levelGuessed && !software) {
            m_levelGuessed = false;
            const QRhiDriverInfo::DeviceType type = m_rhi->driverInfo().deviceType;
            const GraphicsQuality::Device kind = type == QRhiDriverInfo::DiscreteDevice ? GraphicsQuality::Device::Discrete
                : type == QRhiDriverInfo::IntegratedDevice ? GraphicsQuality::Device::Integrated
                                                           : GraphicsQuality::Device::Unknown;
            const GraphicsQuality::Level level = GraphicsQuality::guess(kind, m_rhi->driverInfo().deviceName);
            m_budget = GraphicsQuality::budget(level);
            QSettings settings;
            AppSettings::write(settings, SettingKeys::Courses::Graphics, GraphicsQuality::key(level));
            qInfo().noquote() << "Course graphics, first guess:" << GraphicsQuality::key(level);
        }
    }
    if (m_skyPipeline || m_prepared.isValid())
        return;
    // The course's geometry takes a few hundred milliseconds: worked out off
    // the GUI thread while the view says it is loading, then sent to the card.
    m_view->setCourseLoading(true);
    m_prepared = QtConcurrent::run([view = m_view]() {
        PreparedScene prepared;
        const RaceScenery::Surroundings *land = view->race()->course().surroundings();
        if (land) {
            prepared.mesh = CourseTerrainMesh::build(*land);
            buildAprons(*land, prepared);
        }
        view->noteLoaded(RaceView::kLoadedGroundPercent);
        prepared.trees = view->gpuTrees();
        std::stable_sort(prepared.trees.begin(), prepared.trees.end(),
                         [](const RaceView::GpuTree &a, const RaceView::GpuTree &b) { return a.picture < b.picture; });
        view->gpuGrass();
        view->gpuBuildings();
        view->gpuLandmarks();
        view->gpuProps();
        view->vergeRoomM(0.0, 1);
        view->noteLoaded(RaceView::kLoadedScenePercent);
        return prepared;
    });
}

void CourseGpuView::buildAprons(const RaceScenery::Surroundings &land, PreparedScene &prepared)
{
    // Round each building a band 2.5 m wide, darkest at the wall, laid on the
    // ground a few metres a piece; fans round the corners close it. Grouped
    // by the 250 m square a building stands in, to draw only those near by.
    constexpr double kWideM = 2.5;
    constexpr double kPieceM = 4.0;
    constexpr double kBlockM = 250.0;
    QMap<QPair<int, int>, QVector<ApronVertex>> blocks;
    for (const RaceScenery::Surroundings::Building &building : land.buildings()) {
        const QVector<QPointF> &foot = building.footprint;
        const qsizetype corners = foot.size();
        if (corners < 3 || building.heightM < 2.0)
            continue;
        QVector<ApronVertex> &out = blocks[{static_cast<int>(std::floor(building.centre.x() / kBlockM)),
                                            static_cast<int>(std::floor(building.centre.y() / kBlockM))}];
        auto vertex = [&](const QPointF &at, float share) {
            return ApronVertex{static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(land.heightAt(at)), share};
        };
        auto outward = [&](qsizetype edge) {
            const QPointF along = foot.at((edge + 1) % corners) - foot.at(edge);
            const double length = std::max(1e-6, std::hypot(along.x(), along.y()));
            return QPointF(along.y(), -along.x()) / length;   // anticlockwise: out is to the right
        };
        for (qsizetype edge = 0; edge < corners; ++edge) {
            const QPointF from = foot.at(edge);
            const QPointF to = foot.at((edge + 1) % corners);
            const QPointF away = outward(edge) * kWideM;
            const int pieces = std::max(1, static_cast<int>(std::ceil(std::hypot(to.x() - from.x(), to.y() - from.y()) / kPieceM)));
            for (int piece = 0; piece < pieces; ++piece) {
                const QPointF a = from + (to - from) * (static_cast<double>(piece) / pieces);
                const QPointF b = from + (to - from) * (static_cast<double>(piece + 1) / pieces);
                out += {vertex(a, 0.0f), vertex(b, 0.0f), vertex(b + away, 1.0f), vertex(a, 0.0f), vertex(b + away, 1.0f), vertex(a + away, 1.0f)};
            }
            // Round the corner to the next wall's band.
            const QPointF next = outward((edge + 1) % corners) * kWideM;
            constexpr int kTurnSteps = 3;
            for (int step = 0; step < kTurnSteps; ++step) {
                auto turned = [&](int k) {
                    const QPointF mixed = away + (next - away) * (static_cast<double>(k) / kTurnSteps);
                    return to + mixed * (kWideM / std::max(1e-6, std::hypot(mixed.x(), mixed.y())));
                };
                out += {vertex(to, 0.0f), vertex(turned(step), 1.0f), vertex(turned(step + 1), 1.0f)};
            }
        }
    }
    for (auto block = blocks.cbegin(); block != blocks.cend(); ++block) {
        ApronBlock range;
        range.firstVertex = static_cast<quint32>(prepared.aprons.size());
        range.vertexCount = static_cast<quint32>(block->size());
        range.minEastM = static_cast<float>(block.key().first * kBlockM - kBlockM);
        range.minNorthM = static_cast<float>(block.key().second * kBlockM - kBlockM);
        range.maxEastM = static_cast<float>((block.key().first + 2) * kBlockM);
        range.maxNorthM = static_cast<float>((block.key().second + 2) * kBlockM);
        prepared.aprons += *block;
        prepared.apronBlocks.append(range);
    }
}

void CourseGpuView::buildScene(PreparedScene prepared)
{
    // Gulls over the sea; elsewhere a few small birds, fewest over a city.
    const RaceScenery::Surroundings *birdLand = m_view->race()->course().surroundings();
    const QString style = birdLand ? birdLand->houseStyle() : QString();
    if (style == QLatin1String("riviera") || style == QLatin1String("mallorca"))
        m_birds = {0.4f, 0.0f, 0.0f, 0.0f};
    else if (style == QLatin1String("paris") || style == QLatin1String("newyork") || style == QLatin1String("montreal"))
        m_birds = {0.15f, 1.0f, 0.0f, 0.0f};
    else
        m_birds = {0.25f, 1.0f, 0.0f, 0.0f};
    QElapsedTimer buildTimer;
    buildTimer.start();
    m_frameUniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(FrameUniforms)));
    m_frameUniforms->create();
    const std::array<float, 12> skyCorners = {0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1};
    m_skyVertices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(skyCorners)));
    m_skyVertices->create();

    const RaceScenery::Surroundings *land = m_view->race()->course().surroundings();
    const CourseTerrainMesh &mesh = prepared.mesh;
    m_terrainIndexCount = static_cast<quint32>(mesh.indices.size());
    m_terrainTiles = mesh.tiles;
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

    // Trees: every one along the course, as solid trees of their kind, one
    // draw per kind; a near shape and a far one, the shader shows one.
    const QVector<RaceView::GpuTree> &trees = prepared.trees;
    m_treeCount = static_cast<quint32>(trees.size());
    QVector<GpuShapes::Vertex> treeShapes;
    QVector<quint32> treeIndices;
    for (int kind = 0; kind < GpuShapes::kTreeKinds; ++kind) {
        TreeKindDraw &draw = m_treeKinds.at(static_cast<std::size_t>(kind));
        TreeShapes &shapes = m_treeShapeRanges.at(static_cast<std::size_t>(kind));
        shapes.nearFirst = static_cast<quint32>(treeIndices.size());
        GpuShapes::appendIndexed(GpuShapes::tree(kind, true), treeShapes, treeIndices);
        shapes.nearCount = static_cast<quint32>(treeIndices.size()) - shapes.nearFirst;
        shapes.farFirst = static_cast<quint32>(treeIndices.size());
        GpuShapes::appendIndexed(GpuShapes::tree(kind, false), treeShapes, treeIndices);
        shapes.farCount = static_cast<quint32>(treeIndices.size()) - shapes.farFirst;
        shapes.distantFirst = static_cast<quint32>(treeIndices.size());
        GpuShapes::appendIndexed(GpuShapes::distantTree(kind), treeShapes, treeIndices);
        shapes.distantCount = static_cast<quint32>(treeIndices.size()) - shapes.distantFirst;
        shapes.horizonFirst = static_cast<quint32>(treeIndices.size());
        GpuShapes::appendIndexed(GpuShapes::horizonTree(kind), treeShapes, treeIndices);
        shapes.horizonCount = static_cast<quint32>(treeIndices.size()) - shapes.horizonFirst;
        const auto first = std::find_if(trees.cbegin(), trees.cend(), [&](const RaceView::GpuTree &tree) {
            return static_cast<int>(std::lround(tree.picture)) >= kind;
        });
        const auto last = std::find_if(first, trees.cend(), [&](const RaceView::GpuTree &tree) {
            return static_cast<int>(std::lround(tree.picture)) > kind;
        });
        draw.firstInstance = static_cast<quint32>(first - trees.cbegin());
        draw.instanceCount = static_cast<quint32>(last - first);
    }
    m_treeShapes.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                        static_cast<quint32>(treeShapes.size() * sizeof(GpuShapes::Vertex))));
    m_treeShapes->create();
    uploads->uploadStaticBuffer(m_treeShapes.get(), treeShapes.constData());
    m_treeShapeIndices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer,
                                              static_cast<quint32>(treeIndices.size() * sizeof(quint32))));
    m_treeShapeIndices->create();
    uploads->uploadStaticBuffer(m_treeShapeIndices.get(), treeIndices.constData());
    // The shadow disc: a fan of triangles, one metre across; the shader
    // reads how far out a point is from its position.
    QVector<GpuShapes::Vertex> disc;
    constexpr int kDiscSides = 16;
    for (int side = 0; side < kDiscSides; ++side) {
        const double from = 2.0 * M_PI * side / kDiscSides;
        const double to = 2.0 * M_PI * (side + 1) / kDiscSides;
        disc.append({0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0xffffffffU});
        disc.append({static_cast<float>(std::cos(from)), 0.0f, static_cast<float>(std::sin(from)), 0.0f, 1.0f, 0.0f, 0xffffffffU});
        disc.append({static_cast<float>(std::cos(to)), 0.0f, static_cast<float>(std::sin(to)), 0.0f, 1.0f, 0.0f, 0xffffffffU});
    }
    m_treeShadowVertexCount = static_cast<quint32>(disc.size());
    m_treeShadowDisc.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                            static_cast<quint32>(disc.size() * sizeof(GpuShapes::Vertex))));
    m_treeShadowDisc->create();
    uploads->uploadStaticBuffer(m_treeShadowDisc.get(), disc.constData());
    m_apronBlocks = prepared.apronBlocks;
    if (!prepared.aprons.isEmpty()) {
        m_apronVertices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                               static_cast<quint32>(prepared.aprons.size() * sizeof(ApronVertex))));
        m_apronVertices->create();
        uploads->uploadStaticBuffer(m_apronVertices.get(), prepared.aprons.constData());
    }
    // By kind, then by 32 m cell (in Z order, so neighbouring cells in view
    // run on in the buffer and draw together); sixteen cells make a 128 m block.
    constexpr float kTreeCellM = 32.0f;
    constexpr int kCellsToBlockBits = 4;
    auto blockKey = [&](const RaceView::GpuTree &tree) {
        const auto east = static_cast<quint32>(std::clamp(tree.eastM / kTreeCellM + 32768.0f, 0.0f, 65535.0f));
        const auto north = static_cast<quint32>(std::clamp(tree.northM / kTreeCellM + 32768.0f, 0.0f, 65535.0f));
        quint64 morton = 0;
        for (int bit = 0; bit < 16; ++bit)
            morton |= (static_cast<quint64>((east >> bit) & 1U) << (2 * bit)) | (static_cast<quint64>((north >> bit) & 1U) << (2 * bit + 1));
        return (static_cast<quint64>(std::clamp(std::lround(tree.picture), 0L, static_cast<long>(GpuShapes::kTreeKinds - 1))) << 32) | morton;
    };
    m_trees = trees;
    std::stable_sort(m_trees.begin(), m_trees.end(),
                     [&](const RaceView::GpuTree &a, const RaceView::GpuTree &b) { return blockKey(a) < blockKey(b); });
    m_treeBlocks.clear();
    m_treeCells.clear();
    for (qsizetype index = 0; index < m_trees.size(); ++index) {
        const RaceView::GpuTree &tree = m_trees.at(index);
        const quint64 key = blockKey(tree);
        const quint64 before = index > 0 ? blockKey(m_trees.at(index - 1)) : 0;
        const TreeBlock fresh{static_cast<quint32>(key >> 32), static_cast<quint32>(index), 0, tree.eastM, tree.eastM, tree.northM,
                              tree.northM, tree.elevationM, tree.elevationM, tree.heightM, static_cast<quint32>(m_treeCells.size()), 0};
        if (index == 0 || (key >> kCellsToBlockBits) != (before >> kCellsToBlockBits))
            m_treeBlocks.append(fresh);
        if (index == 0 || key != before) {
            m_treeCells.append(fresh);
            ++m_treeBlocks.last().cellCount;
        }
        for (TreeBlock *block : {&m_treeBlocks.last(), &m_treeCells.last()}) {
            ++block->count;
            block->minEastM = std::min(block->minEastM, tree.eastM);
            block->maxEastM = std::max(block->maxEastM, tree.eastM);
            block->minNorthM = std::min(block->minNorthM, tree.northM);
            block->maxNorthM = std::max(block->maxNorthM, tree.northM);
            block->lowM = std::min(block->lowM, tree.elevationM);
            block->highM = std::max(block->highM, tree.elevationM);
            block->tallestM = std::max(block->tallestM, tree.heightM);
        }
    }
    if (!m_trees.isEmpty()) {
        const auto bytes = static_cast<quint32>(m_trees.size() * static_cast<qsizetype>(sizeof(RaceView::GpuTree)));
        m_treeInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, bytes));
        m_treeInstances->create();
        uploads->uploadStaticBuffer(m_treeInstances.get(), m_trees.constData());
    }
    m_treeTriangles = 0;
    for (const TreeKindDraw &draw : m_treeKinds)
        m_treeTriangles += static_cast<quint64>(draw.vertexCount) / 3 * draw.instanceCount;

    // Grass: one tuft shape, eleven blades leaning out from its middle, drawn
    // once for every tuft near you.
    QVector<GpuShapes::Vertex> tuft;
    constexpr int kBlades = 11;
    for (int blade = 0; blade < kBlades; ++blade) {
        const double angle = blade * 2.39996;   // the golden angle: blades all round
        const double from = 0.16 * std::sqrt((blade + 0.5) / kBlades);
        const float baseX = static_cast<float>(std::cos(angle) * from);
        const float baseZ = static_cast<float>(std::sin(angle) * from);
        const float leanX = static_cast<float>(std::cos(angle) * (0.1 + 0.05 * (blade % 3)));
        const float leanZ = static_cast<float>(std::sin(angle) * (0.1 + 0.05 * (blade % 3)));
        const float sideX = static_cast<float>(-std::sin(angle + 0.9) * 0.05);
        const float sideZ = static_cast<float>(std::cos(angle + 0.9) * 0.05);
        const float tip = 0.75f + 0.25f * static_cast<float>((blade * 5) % 4) / 3.0f;
        tuft.append({baseX - sideX, 0.0f, baseZ - sideZ, 0.0f, 1.0f, 0.0f, 0xffffffffU});
        tuft.append({baseX + sideX, 0.0f, baseZ + sideZ, 0.0f, 1.0f, 0.0f, 0xffffffffU});
        tuft.append({baseX + leanX, tip, baseZ + leanZ, 0.0f, 1.0f, 0.0f, 0xffffffffU});
    }
    // Four flower heads over the blades, each two crossed diamonds so it
    // reads from any side; marked by a clear colour, the shader hides them
    // on a tuft that is not in flower.
    constexpr int kHeads = 4;
    for (int head = 0; head < kHeads; ++head) {
        const double angle = head * 1.5708 + 0.4;
        const float x = static_cast<float>(std::cos(angle) * 0.1);
        const float z = static_cast<float>(std::sin(angle) * 0.1);
        const float y = 1.0f + 0.07f * static_cast<float>(head % 2);
        constexpr float kHalfWideM = 0.05f;
        constexpr float kHalfTall = 0.07f;
        for (const bool alongX : {true, false}) {
            const float wideX = alongX ? kHalfWideM : 0.0f;
            const float wideZ = alongX ? 0.0f : kHalfWideM;
            const GpuShapes::Vertex left{x - wideX, y, z - wideZ, 0.0f, 1.0f, 0.0f, 0U};
            const GpuShapes::Vertex right{x + wideX, y, z + wideZ, 0.0f, 1.0f, 0.0f, 0U};
            const GpuShapes::Vertex top{x, y + kHalfTall, z, 0.0f, 1.0f, 0.0f, 0U};
            const GpuShapes::Vertex bottom{x, y - kHalfTall, z, 0.0f, 1.0f, 0.0f, 0U};
            tuft += {left, top, right, left, right, bottom};
        }
    }
    m_grassVertexCount = static_cast<quint32>(tuft.size());
    m_grassShape.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                        static_cast<quint32>(tuft.size() * sizeof(GpuShapes::Vertex))));
    m_grassShape->create();
    uploads->uploadStaticBuffer(m_grassShape.get(), tuft.constData());
    // A gull: a white body with a yellow beak, wings white to black tips (gull.vert bends them).
    {
        QVector<GpuShapes::Vertex> gull;
        auto face = [&gull](std::array<float, 3> a, std::array<float, 3> b, std::array<float, 3> c, quint32 rgba) {
            for (const auto &corner : {a, b, c})
                gull.append({corner[0], corner[1], corner[2], 0.0f, 1.0f, 0.0f, rgba});
        };
        constexpr quint32 kWhite = 0xfff2f5f7U;    // a b g r
        constexpr quint32 kGrey = 0xffd8d2ccU;
        constexpr quint32 kBlack = 0xff3a3532U;
        constexpr quint32 kBeak = 0xff30c8f5U;
        const std::array<float, 3> nose{0.0f, 0.0f, 0.3f}, tail{0.0f, 0.0f, -0.3f}, top{0.0f, 0.06f, 0.0f},
            under{0.0f, -0.05f, 0.0f}, left{-0.06f, 0.0f, 0.02f}, right{0.06f, 0.0f, 0.02f};
        for (const auto &side : {left, right}) {
            face(nose, top, side, kWhite);
            face(nose, under, side, kWhite);
            face(tail, top, side, kGrey);
            face(tail, under, side, kWhite);
        }
        face({0.0f, 0.01f, 0.3f}, {0.0f, -0.01f, 0.3f}, {0.0f, -0.02f, 0.38f}, kBeak);
        face({-0.05f, 0.0f, -0.25f}, {0.05f, 0.0f, -0.25f}, {0.0f, 0.0f, -0.4f}, kWhite);   // the tail fan
        for (const float sign : {-1.0f, 1.0f}) {
            const std::array<float, 3> shoulderFront{sign * 0.06f, 0.0f, 0.1f}, shoulderBack{sign * 0.06f, 0.0f, -0.08f},
                elbowFront{sign * 0.45f, 0.0f, 0.08f}, elbowBack{sign * 0.45f, 0.0f, -0.1f},
                handFront{sign * 0.62f, 0.0f, 0.02f}, handBack{sign * 0.62f, 0.0f, -0.1f}, tipPoint{sign * 0.8f, 0.0f, -0.12f};
            face(shoulderFront, elbowFront, elbowBack, kGrey);
            face(shoulderFront, elbowBack, shoulderBack, kGrey);
            face(elbowFront, handFront, handBack, kGrey);
            face(elbowFront, handBack, elbowBack, kGrey);
            face(handFront, tipPoint, handBack, kBlack);
        }
        m_gullVertexCount = static_cast<quint32>(gull.size());
        m_gullShape.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                           static_cast<quint32>(gull.size() * sizeof(GpuShapes::Vertex))));
        m_gullShape->create();
        uploads->uploadStaticBuffer(m_gullShape.get(), gull.constData());
    }
    const QVector<RaceView::GpuGrass> &grass = m_view->gpuGrass();
    m_grassInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                            static_cast<quint32>(std::max<qsizetype>(1, grass.size()) * sizeof(RaceView::GpuGrass))));
    m_grassInstances->create();
    if (!grass.isEmpty())
        uploads->uploadStaticBuffer(m_grassInstances.get(), grass.constData());
    m_grassPatches.fill({}, (grass.size() + kGrassPatch - 1) / kGrassPatch);
    for (qsizetype index = 0; index < grass.size(); ++index) {
        const RaceView::GpuGrass &tuft = grass.at(index);
        Patch &patch = m_grassPatches[index / kGrassPatch];
        patch.add(tuft.eastM, tuft.northM, tuft.elevationM);
        patch.sidewaysM = 2.0f;   // blown and widened by grass.vert
        patch.tallM = std::max(patch.tallM, tuft.heightM + 0.5f);
    }

    // A butterfly: a thin dark body, a fore and a hind wing each side
    // (butterfly.vert beats them about the body).
    QVector<RaceView::GpuGrass> butterflies = m_view->gpuButterflies();
    if (!butterflies.isEmpty()) {
        QVector<GpuShapes::Vertex> butterfly;
        auto face = [&butterfly](std::array<float, 3> a, std::array<float, 3> b, std::array<float, 3> c, quint32 rgba) {
            for (const auto &corner : {a, b, c})
                butterfly.append({corner[0], 0.0f, corner[2], 0.0f, 1.0f, 0.0f, rgba});
        };
        face({0.0f, 0.0f, 0.035f}, {0.007f, 0.0f, -0.04f}, {-0.007f, 0.0f, -0.04f}, 0U);
        for (const float side : {-1.0f, 1.0f}) {
            face({0.0f, 0.0f, 0.02f}, {side * 0.085f, 0.0f, 0.055f}, {side * 0.075f, 0.0f, -0.008f}, 0xffffffffU);
            face({0.0f, 0.0f, 0.0f}, {side * 0.06f, 0.0f, -0.035f}, {side * 0.025f, 0.0f, -0.06f}, 0xffffffffU);
        }
        m_butterflyVertexCount = static_cast<quint32>(butterfly.size());
        m_butterflyShape.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                                static_cast<quint32>(butterfly.size() * sizeof(GpuShapes::Vertex))));
        m_butterflyShape->create();
        uploads->uploadStaticBuffer(m_butterflyShape.get(), butterfly.constData());
        m_butterflyCells = groupByCell<NearCell>(butterflies);
        m_butterflyInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                                    static_cast<quint32>(butterflies.size() * sizeof(RaceView::GpuGrass))));
        m_butterflyInstances->create();
        uploads->uploadStaticBuffer(m_butterflyInstances.get(), butterflies.constData());
    }
    // A leaf or petal: a pointed oval on a short stem, the one half a shade
    // darker as if folded on the midrib (leaf.vert sizes, tints and tumbles it).
    QVector<RaceView::GpuGrass> leaves = m_view->gpuLeaves();
    if (!leaves.isEmpty()) {
        QVector<GpuShapes::Vertex> leaf;
        constexpr std::array<std::array<float, 2>, 8> kRim{{{0.0f, 0.5f}, {0.19f, 0.3f}, {0.25f, 0.02f}, {0.17f, -0.28f},
                                                            {0.0f, -0.42f}, {-0.17f, -0.28f}, {-0.25f, 0.02f}, {-0.19f, 0.3f}}};
        for (std::size_t corner = 0; corner < kRim.size(); ++corner) {
            const auto &from = kRim.at(corner);
            const auto &to = kRim.at((corner + 1) % kRim.size());
            const quint32 rgba = corner < 4 ? 0xffffffffU : 0xffd8d8d8U;
            leaf.append({0.0f, 0.0f, 0.04f, 0.0f, 1.0f, 0.0f, rgba});
            leaf.append({from.at(0), 0.0f, from.at(1), 0.0f, 1.0f, 0.0f, rgba});
            leaf.append({to.at(0), 0.0f, to.at(1), 0.0f, 1.0f, 0.0f, rgba});
        }
        for (const auto &corner : {std::array<float, 2>{0.02f, -0.4f}, std::array<float, 2>{-0.02f, -0.4f}, std::array<float, 2>{0.0f, -0.6f}})
            leaf.append({corner.at(0), 0.0f, corner.at(1), 0.0f, 1.0f, 0.0f, 0xff707070U});
        m_leafVertexCount = static_cast<quint32>(leaf.size());
        m_leafShape.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                           static_cast<quint32>(leaf.size() * sizeof(GpuShapes::Vertex))));
        m_leafShape->create();
        uploads->uploadStaticBuffer(m_leafShape.get(), leaf.constData());
        m_leafCells = groupByCell<NearCell>(leaves);
        m_leafInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                               static_cast<quint32>(leaves.size() * sizeof(RaceView::GpuGrass))));
        m_leafInstances->create();
        uploads->uploadStaticBuffer(m_leafInstances.get(), leaves.constData());
    }
    // The rain: one streak shape, drawn once a drop (raindrop.vert falls and wraps them).
    if (!m_rainDrops) {
        constexpr std::array<float, 12> kStreak{-1, 0, 1, 0, 1, 1, -1, 0, 1, 1, -1, 1};
        m_rainShape.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(kStreak)));
        m_rainShape->create();
        uploads->uploadStaticBuffer(m_rainShape.get(), kStreak.data());
        // Near, middle and far boxes: few drops near by, many far off where each is a pixel.
        constexpr std::array<int, 3> kDropsPerBox{2000, 4500, 8000};
        // The same drops every run: a hash, not a seeded generator.
        std::uint32_t state = 0x9e3779b9U;
        auto unit = [&state] {
            state ^= state << 13U;
            state ^= state >> 17U;
            state ^= state << 5U;
            return static_cast<float>(state >> 8U) / static_cast<float>(1U << 24U);
        };
        QVector<std::array<float, 4>> drops;
        for (std::size_t box = 0; box < kDropsPerBox.size(); ++box)
            for (int drop = 0; drop < kDropsPerBox.at(box); ++drop) {
                const float x = unit();
                const float y = unit();
                const float z = unit();
                drops.append({x, y, z, static_cast<float>(box)});
            }
        m_rainDropCount = static_cast<quint32>(drops.size());
        m_rainDrops.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                           static_cast<quint32>(drops.size() * sizeof(std::array<float, 4>))));
        m_rainDrops->create();
        uploads->uploadStaticBuffer(m_rainDrops.get(), drops.constData());
    }
    // Cows, sheep and goats, one mesh each in one buffer (animal.vert keeps the
    // instance's own): rounded prisms, toon style. A vertex's alpha tags its
    // species and part (body, head, tail); white takes the instance's coat.
    const QVector<RaceView::GpuAnimal> &animals = m_view->gpuAnimals();
    if (!animals.isEmpty()) {
        QVector<GpuShapes::Vertex> mesh;
        auto tag = [](quint32 rgb, int species, int part) {
            const quint32 alpha = static_cast<quint32>(species * 64 + part * 16 + 8);
            return (rgb & 0x00ffffffU) | (alpha << 24);
        };
        // A tube from a to b, ellipses of half widths (wide, tall) at each end, capped.
        auto tube = [&mesh](QVector3D a, QVector3D b, float wideA, float tallA, float wideB, float tallB, quint32 rgba, int sides = 8) {
            const QVector3D along = (b - a).normalized();
            const QVector3D helper = std::abs(along.y()) < 0.9f ? QVector3D(0, 1, 0) : QVector3D(0, 0, 1);
            const QVector3D first = QVector3D::crossProduct(helper, along).normalized();
            const QVector3D second = QVector3D::crossProduct(along, first);
            auto rim = [&](const QVector3D &centre, float wide, float tall, int step) {
                const double angle = 2.0 * M_PI * step / sides;
                return centre + first * (wide * static_cast<float>(std::cos(angle))) + second * (tall * static_cast<float>(std::sin(angle)));
            };
            auto put = [&mesh, rgba](const QVector3D &point, const QVector3D &normal) {
                mesh.append({point.x(), point.y(), point.z(), normal.x(), normal.y(), normal.z(), rgba});
            };
            for (int step = 0; step < sides; ++step) {
                const QVector3D p0 = rim(a, wideA, tallA, step), p1 = rim(a, wideA, tallA, step + 1);
                const QVector3D q0 = rim(b, wideB, tallB, step), q1 = rim(b, wideB, tallB, step + 1);
                const QVector3D n0 = (p0 - a).normalized(), n1 = (p1 - a).normalized();
                put(p0, n0); put(p1, n1); put(q1, n1);
                put(p0, n0); put(q1, n1); put(q0, n0);
                put(a, -along); put(p1, -along); put(p0, -along);
                put(b, along); put(q0, along); put(q1, along);
            }
        };
        auto ball = [&mesh](const QVector3D &centre, const QVector3D &radii, quint32 rgba) {
            GpuShapes::Builder round;
            round.ball(centre, radii, QColor(255, 255, 255), 4, 8);
            for (GpuShapes::Vertex &corner : round.vertices) {
                corner.rgba = rgba;
                mesh.append(corner);
            }
        };
        constexpr quint32 kCoat = 0xffffffU;   // bytes r, g, b in memory: little endian 0xbbggrr
        auto rgb = [](int r, int g, int b) { return static_cast<quint32>(r) | (static_cast<quint32>(g) << 8) | (static_cast<quint32>(b) << 16); };
        const quint32 dark = rgb(0x2a, 0x24, 0x22), hoof = rgb(0x3a, 0x30, 0x2a), pink = rgb(0xe6, 0xa8, 0x9c), horn = rgb(0xe8, 0xdc, 0xc0);
        const quint32 patch = rgb(0xff, 0x00, 0xff);   // black on a pied cow, else its coat (animal.vert)
        m_animalFirstVertex.at(0) = 0;
        // Cow: a deep barrel between the rump and the chest, patches lying on it.
        tube({0, 1.0f, -0.46f}, {0, 0.99f, 0.42f}, 0.38f, 0.4f, 0.38f, 0.4f, tag(kCoat, 0, 0), 12);
        ball({0, 1.02f, -0.46f}, {0.38f, 0.41f, 0.4f}, tag(kCoat, 0, 0));
        ball({0, 1.0f, 0.42f}, {0.38f, 0.42f, 0.38f}, tag(kCoat, 0, 0));
        ball({0.18f, 1.12f, -0.5f}, {0.28f, 0.3f, 0.3f}, tag(patch, 0, 0));
        ball({0.19f, 1.04f, 0.14f}, {0.26f, 0.3f, 0.27f}, tag(patch, 0, 0));
        ball({-0.18f, 1.13f, 0.36f}, {0.28f, 0.3f, 0.32f}, tag(patch, 0, 0));
        ball({-0.19f, 0.98f, -0.34f}, {0.26f, 0.29f, 0.29f}, tag(patch, 0, 0));
        ball({0, 1.24f, -0.12f}, {0.24f, 0.19f, 0.2f}, tag(patch, 0, 0));
        ball({0.06f, 1.2f, 1.02f}, {0.115f, 0.13f, 0.14f}, tag(patch, 0, 1));
        ball({-0.07f, 1.2f, 0.98f}, {0.11f, 0.12f, 0.12f}, tag(patch, 0, 1));
        tube({0, 0.62f, -0.42f}, {0, 0.6f, -0.24f}, 0.12f, 0.1f, 0.1f, 0.08f, tag(pink, 0, 0), 6);
        for (const float x : {-0.22f, 0.22f})
            for (const float z : {-0.6f, 0.54f}) {
                tube({x, 0.05f, z}, {x, 0.8f, z}, 0.095f, 0.095f, 0.12f, 0.12f, tag(kCoat, 0, 0), 6);
                tube({x, 0.0f, z}, {x, 0.1f, z}, 0.1f, 0.1f, 0.1f, 0.1f, tag(hoof, 0, 0), 6);
            }
        tube({0, 1.12f, 0.62f}, {0, 1.2f, 0.92f}, 0.18f, 0.2f, 0.15f, 0.17f, tag(kCoat, 0, 1), 8);
        tube({0, 1.24f, 0.9f}, {0, 1.06f, 1.3f}, 0.16f, 0.17f, 0.13f, 0.13f, tag(kCoat, 0, 1), 8);
        tube({0, 1.04f, 1.26f}, {0, 1.0f, 1.4f}, 0.13f, 0.11f, 0.11f, 0.09f, tag(pink, 0, 1), 8);
        for (const float x : {-1.0f, 1.0f}) {
            tube({x * 0.1f, 1.33f, 0.98f}, {x * 0.24f, 1.4f, 0.94f}, 0.025f, 0.025f, 0.012f, 0.012f, tag(horn, 0, 1), 5);
            tube({x * 0.14f, 1.27f, 0.94f}, {x * 0.3f, 1.22f, 0.9f}, 0.05f, 0.03f, 0.06f, 0.02f, tag(kCoat, 0, 1), 5);
            tube({x * 0.13f, 1.2f, 1.08f}, {x * 0.15f, 1.2f, 1.1f}, 0.03f, 0.03f, 0.03f, 0.03f, tag(dark, 0, 1), 5);
        }
        // Its tail: out over the rump, hanging clear of it, a tuft at the end.
        const std::array<QVector3D, 6> tail{{{0, 1.27f, -0.7f}, {0, 1.33f, -0.83f}, {0, 1.24f, -0.93f}, {0, 1.03f, -0.96f}, {0, 0.82f, -0.94f}, {0, 0.66f, -0.93f}}};
        const std::array<float, 6> thickM{0.065f, 0.052f, 0.043f, 0.035f, 0.029f, 0.026f};
        for (std::size_t part = 0; part + 1 < tail.size(); ++part) {
            tube(tail.at(part), tail.at(part + 1), thickM.at(part), thickM.at(part), thickM.at(part + 1), thickM.at(part + 1), tag(kCoat, 0, 2), 10);
            ball(tail.at(part + 1), QVector3D(1, 1, 1) * thickM.at(part + 1), tag(kCoat, 0, 2));
        }
        ball({0, 0.58f, -0.93f}, {0.06f, 0.13f, 0.06f}, tag(dark, 0, 2));
        tube({0, 0.54f, -0.93f}, {0, 0.38f, -0.94f}, 0.052f, 0.052f, 0.008f, 0.008f, tag(dark, 0, 2), 8);
        m_animalFirstVertex.at(1) = static_cast<quint32>(mesh.size());
        // Sheep: a body of tufts of wool, black face and legs.
        const std::array<quint32, 3> wool{rgb(0xee, 0xe6, 0xd4), rgb(0xe2, 0xd9, 0xc6), rgb(0xf6, 0xf0, 0xe2)};
        ball({0, 0.64f, -0.02f}, {0.31f, 0.3f, 0.5f}, tag(wool.at(1), 1, 0));
        constexpr int kTufts = 26;
        for (int tuft = 0; tuft < kTufts; ++tuft) {
            const float along = -1.0f + 2.0f * (static_cast<float>(tuft) + 0.5f) / kTufts;
            const float round = 2.4f * static_cast<float>(tuft);
            const float girth = std::sqrt(1.0f - 0.75f * along * along);
            ball({0.27f * girth * std::cos(round), 0.65f + 0.25f * girth * std::sin(round), -0.02f + 0.46f * along}, {0.14f, 0.135f, 0.145f},
                 tag(wool.at(static_cast<std::size_t>(tuft % 3)), 1, 0));
        }
        for (const float x : {-0.14f, 0.14f})
            for (const float z : {-0.32f, 0.3f})
                tube({x, 0.0f, z}, {x, 0.42f, z}, 0.045f, 0.045f, 0.05f, 0.05f, tag(dark, 1, 0), 6);
        tube({0, 0.86f, 0.4f}, {0, 0.72f, 0.78f}, 0.13f, 0.14f, 0.08f, 0.09f, tag(dark, 1, 1), 8);
        for (const float x : {-0.06f, 0.06f})
            ball({x, 0.95f, 0.46f}, {0.09f, 0.07f, 0.09f}, tag(wool.at(2), 1, 1));   // its topknot
        for (const float x : {-1.0f, 1.0f}) {
            tube({x * 0.1f, 0.86f, 0.5f}, {x * 0.26f, 0.8f, 0.46f}, 0.04f, 0.02f, 0.05f, 0.02f, tag(dark, 1, 1), 5);
            tube({x * 0.09f, 0.83f, 0.62f}, {x * 0.115f, 0.83f, 0.64f}, 0.025f, 0.025f, 0.025f, 0.025f, tag(rgb(0xe8, 0xe0, 0xc8), 1, 1), 5);
        }
        tube({0, 0.7f, -0.52f}, {0, 0.5f, -0.6f}, 0.06f, 0.06f, 0.04f, 0.04f, tag(kCoat, 1, 2), 5);
        m_animalFirstVertex.at(2) = static_cast<quint32>(mesh.size());
        // Goat: slim, horns swept back, a beard.
        tube({0, 0.62f, -0.46f}, {0, 0.64f, 0.42f}, 0.2f, 0.22f, 0.19f, 0.2f, tag(kCoat, 2, 0), 8);
        for (const float x : {-0.11f, 0.11f})
            for (const float z : {-0.34f, 0.32f}) {
                tube({x, 0.04f, z}, {x, 0.48f, z}, 0.035f, 0.035f, 0.042f, 0.042f, tag(kCoat, 2, 0), 6);
                tube({x, 0.0f, z}, {x, 0.06f, z}, 0.04f, 0.04f, 0.04f, 0.04f, tag(hoof, 2, 0), 6);
            }
        tube({0, 0.7f, 0.36f}, {0, 0.92f, 0.55f}, 0.1f, 0.11f, 0.08f, 0.09f, tag(kCoat, 2, 1), 8);
        tube({0, 0.97f, 0.54f}, {0, 0.82f, 0.82f}, 0.085f, 0.09f, 0.055f, 0.06f, tag(kCoat, 2, 1), 8);
        tube({0, 0.78f, 0.76f}, {0, 0.62f, 0.72f}, 0.03f, 0.02f, 0.012f, 0.012f, tag(dark, 2, 1), 5);
        for (const float x : {-1.0f, 1.0f}) {
            tube({x * 0.04f, 1.02f, 0.58f}, {x * 0.07f, 1.13f, 0.44f}, 0.025f, 0.025f, 0.01f, 0.01f, tag(rgb(0x5a, 0x4a, 0x3a), 2, 1), 5);
            tube({x * 0.07f, 0.95f, 0.6f}, {x * 0.18f, 0.9f, 0.56f}, 0.035f, 0.015f, 0.04f, 0.012f, tag(kCoat, 2, 1), 5);
            tube({x * 0.065f, 0.92f, 0.68f}, {x * 0.08f, 0.92f, 0.7f}, 0.02f, 0.02f, 0.02f, 0.02f, tag(dark, 2, 1), 5);
        }
        tube({0, 0.74f, -0.44f}, {0, 0.84f, -0.52f}, 0.03f, 0.03f, 0.015f, 0.015f, tag(kCoat, 2, 2), 8);
        m_animalFirstVertex.at(3) = static_cast<quint32>(mesh.size());
        // Elk: long legs, a dark shaggy neck, a pale rump, antlers swept back and up.
        const quint32 neck = rgb(0x4e, 0x36, 0x26), shank = rgb(0x5a, 0x40, 0x2e), rump = rgb(0xe0, 0xc8, 0x9c), antler = rgb(0xc8, 0xb4, 0x90);
        tube({0, 1.24f, -0.44f}, {0, 1.22f, 0.4f}, 0.27f, 0.31f, 0.27f, 0.33f, tag(kCoat, 3, 0), 12);
        ball({0, 1.26f, -0.44f}, {0.275f, 0.32f, 0.34f}, tag(kCoat, 3, 0));
        ball({0, 1.23f, 0.42f}, {0.27f, 0.35f, 0.32f}, tag(kCoat, 3, 0));
        ball({0, 1.29f, -0.6f}, {0.2f, 0.24f, 0.22f}, tag(rump, 3, 0));
        for (const float x : {-0.16f, 0.16f})
            for (const float z : {-0.52f, 0.46f}) {
                tube({x, 0.72f, z}, {x, 1.15f, z}, 0.065f, 0.075f, 0.11f, 0.14f, tag(kCoat, 3, 0), 7);
                tube({x, 0.06f, z}, {x, 0.74f, z}, 0.04f, 0.045f, 0.062f, 0.07f, tag(shank, 3, 0), 7);
                tube({x, 0.0f, z}, {x, 0.08f, z}, 0.055f, 0.06f, 0.045f, 0.05f, tag(hoof, 3, 0), 7);
            }
        tube({0, 1.3f, 0.5f}, {0, 1.72f, 0.86f}, 0.19f, 0.25f, 0.12f, 0.15f, tag(neck, 3, 1), 9);
        ball({0, 1.76f, 0.9f}, {0.12f, 0.13f, 0.15f}, tag(neck, 3, 1));
        tube({0, 1.77f, 0.92f}, {0, 1.64f, 1.26f}, 0.105f, 0.115f, 0.065f, 0.07f, tag(rgb(0x6e, 0x50, 0x38), 3, 1), 8);
        ball({0, 1.635f, 1.27f}, {0.06f, 0.058f, 0.05f}, tag(dark, 3, 1));
        for (const float x : {-1.0f, 1.0f}) {
            tube({x * 0.09f, 1.83f, 0.86f}, {x * 0.24f, 1.88f, 0.8f}, 0.045f, 0.03f, 0.02f, 0.012f, tag(neck, 3, 1), 6);
            ball({x * 0.095f, 1.78f, 1.02f}, {0.02f, 0.024f, 0.024f}, tag(dark, 3, 1));
            // Each antler one curving beam, its tines pointing forward and up.
            const std::array<QVector3D, 5> beam{{{x * 0.05f, 1.86f, 0.9f}, {x * 0.2f, 2.1f, 0.76f}, {x * 0.34f, 2.38f, 0.58f}, {x * 0.38f, 2.64f, 0.44f}, {x * 0.32f, 2.86f, 0.4f}}};
            for (std::size_t part = 0; part + 1 < beam.size(); ++part) {
                const float thick = 0.032f - 0.006f * static_cast<float>(part);
                tube(beam.at(part), beam.at(part + 1), thick, thick, thick - 0.006f, thick - 0.006f, tag(antler, 3, 1), 6);
                tube(beam.at(part), beam.at(part) + QVector3D(x * 0.05f, 0.16f, 0.26f - 0.03f * static_cast<float>(part)), thick * 0.8f, thick * 0.8f, 0.006f, 0.006f,
                     tag(antler, 3, 1), 5);
            }
        }
        tube({0, 1.42f, -0.76f}, {0, 1.28f, -0.84f}, 0.035f, 0.03f, 0.02f, 0.015f, tag(rump, 3, 2), 6);
        m_animalFirstVertex.at(4) = static_cast<quint32>(mesh.size());
        m_animalShape.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                             static_cast<quint32>(mesh.size() * sizeof(GpuShapes::Vertex))));
        m_animalShape->create();
        uploads->uploadStaticBuffer(m_animalShape.get(), mesh.constData());
        QVector<RaceView::GpuAnimal> bySpecies;
        for (std::size_t species = 0; species < 4; ++species) {
            QVector<RaceView::GpuAnimal> herd;
            for (const RaceView::GpuAnimal &animal : animals)
                if (static_cast<std::size_t>(animal.kind) == species)
                    herd.append(animal);
            m_animalCells.at(species) = groupByCell<NearCell>(herd);
            for (NearCell &cell : m_animalCells.at(species))
                cell.first += static_cast<quint32>(bySpecies.size());
            bySpecies += herd;
        }
        m_animalInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                                 static_cast<quint32>(bySpecies.size() * sizeof(RaceView::GpuAnimal))));
        m_animalInstances->create();
        uploads->uploadStaticBuffer(m_animalInstances.get(), bySpecies.constData());
    }
    QVector<RaceView::GpuGrass> groundBirds = m_view->gpuGroundBirds();
    if (!groundBirds.isEmpty() && m_gullVertexCount > 0) {
        m_groundBirdCells = groupByCell<NearCell>(groundBirds);
        m_groundBirdInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                                     static_cast<quint32>(groundBirds.size() * sizeof(RaceView::GpuGrass))));
        m_groundBirdInstances->create();
        uploads->uploadStaticBuffer(m_groundBirdInstances.get(), groundBirds.constData());
    }

    // The buildings' triangles grouped by the 250 m square their first corner is in.
    QVector<RaceView::GpuBuildingVertex> buildings;
    QVector<quint32> buildingIndices;
    m_buildingBlocks.clear();
    {
        constexpr double kBlockM = 250.0;
        const QVector<RaceView::GpuBuildingVertex> &all = m_view->gpuBuildings();
        QMap<QPair<int, int>, QVector<qsizetype>> blocks;
        for (qsizetype corner = 0; corner + 2 < all.size(); corner += 3) {
            const RaceView::GpuBuildingVertex &at = all.at(corner);
            blocks[{static_cast<int>(std::floor(at.eastM / kBlockM)), static_cast<int>(std::floor(at.northM / kBlockM))}]
                .append(corner);
        }
        buildings.reserve(all.size() * 2 / 3);
        buildingIndices.reserve(all.size());
        for (const QVector<qsizetype> &triangles : std::as_const(blocks)) {
            BuildingBlock block;
            block.firstIndex = static_cast<quint32>(buildingIndices.size());
            const qsizetype blockCorners = buildings.size();
            const RaceView::GpuBuildingVertex &seed = all.at(triangles.front());
            block.minEastM = block.maxEastM = seed.eastM;
            block.minNorthM = block.maxNorthM = seed.northM;
            block.minBaseM = block.maxBaseM = seed.baseM;
            for (const qsizetype corner : triangles)
                for (qsizetype k = 0; k < 3; ++k) {
                    const RaceView::GpuBuildingVertex &vertex = all.at(corner + k);
                    block.minEastM = std::min(block.minEastM, vertex.eastM);
                    block.maxEastM = std::max(block.maxEastM, vertex.eastM);
                    block.minNorthM = std::min(block.minNorthM, vertex.northM);
                    block.maxNorthM = std::max(block.maxNorthM, vertex.northM);
                    block.minBaseM = std::min(block.minBaseM, vertex.baseM);
                    block.maxBaseM = std::max(block.maxBaseM, vertex.baseM);
                    block.tallestM = std::max(block.tallestM, vertex.upM);
                    // A wall's or a roof's triangles come one after another: a corner
                    // they share is among the last few.
                    constexpr qsizetype kLookBack = 6;
                    qsizetype known = buildings.size() - 1;
                    const qsizetype oldest = std::max(blockCorners, buildings.size() - kLookBack);
                    while (known >= oldest && !(buildings.at(known) == vertex))
                        --known;
                    if (known < oldest) {
                        known = buildings.size();
                        buildings.append(vertex);
                    }
                    buildingIndices.append(static_cast<quint32>(known));
                }
            block.indexCount = static_cast<quint32>(buildingIndices.size()) - block.firstIndex;
            m_buildingBlocks.append(block);
        }
    }
    m_buildingVertexCount = static_cast<quint32>(buildings.size());
    m_buildingVertices.reset(m_rhi->newBuffer(
        QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
        static_cast<quint32>(std::max<qsizetype>(1, buildings.size()) * sizeof(RaceView::GpuBuildingVertex))));
    m_buildingVertices->create();
    if (!buildings.isEmpty())
        uploads->uploadStaticBuffer(m_buildingVertices.get(), buildings.constData());
    m_buildingIndices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::IndexBuffer,
                                             static_cast<quint32>(std::max<qsizetype>(1, buildingIndices.size()) * sizeof(quint32))));
    m_buildingIndices->create();
    if (!buildingIndices.isEmpty())
        uploads->uploadStaticBuffer(m_buildingIndices.get(), buildingIndices.constData());

    const QVector<RaceView::GpuShapeVertex> &landmarks = m_view->gpuLandmarks();
    m_landmarkVertexCount = static_cast<quint32>(landmarks.size());
    m_landmarkVertices.reset(m_rhi->newBuffer(
        QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
        static_cast<quint32>(std::max<qsizetype>(1, landmarks.size()) * sizeof(RaceView::GpuShapeVertex))));
    m_landmarkVertices->create();
    if (!landmarks.isEmpty())
        uploads->uploadStaticBuffer(m_landmarkVertices.get(), landmarks.constData());
    static_assert(sizeof(RockFaces::Vertex) == sizeof(RaceView::GpuShapeVertex));
    if (const QVector<RockFaces::Vertex> &rock = m_view->gpuRock().vertices(); !rock.isEmpty()) {
        m_rockVertices.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                              static_cast<quint32>(rock.size() * static_cast<qsizetype>(sizeof(RockFaces::Vertex)))));
        m_rockVertices->create();
        uploads->uploadStaticBuffer(m_rockVertices.get(), rock.constData());
    }

    QVector<RaceView::GpuProp> props = m_view->gpuProps();
    // By kind, then by the square of the map each stands in, so each frame
    // draws only the squares near enough to show (drawProps()).
    auto cellOf = [](const RaceView::GpuProp &prop) {
        return std::make_pair(static_cast<int>(std::floor(prop.eastM / kPropCellM)),
                              static_cast<int>(std::floor(prop.northM / kPropCellM)));
    };
    std::stable_sort(props.begin(), props.end(), [&](const RaceView::GpuProp &a, const RaceView::GpuProp &b) {
        const int kindA = static_cast<int>(a.kind);
        const int kindB = static_cast<int>(b.kind);
        return kindA != kindB ? kindA < kindB : cellOf(a) < cellOf(b);
    });
    m_propCells.clear();
    for (qsizetype index = 0; index < props.size(); ++index) {
        const RaceView::GpuProp &prop = props.at(index);
        const int kind = static_cast<int>(prop.kind);
        const auto cell = cellOf(prop);
        if (m_propCells.isEmpty() || m_propCells.constLast().kind != kind || m_propCells.constLast().cell != cell)
            m_propCells.append({kind, cell, {}, static_cast<quint32>(index), 0});
        PropCell &standsIn = m_propCells.last();
        standsIn.patch.add(prop.eastM, prop.northM, prop.elevationM);
        ++standsIn.count;
    }
    m_propCount = static_cast<quint32>(props.size());
    m_lamps.clear();
    for (const RaceView::GpuProp &prop : std::as_const(props))
        if (static_cast<int>(prop.kind) == 1)
            m_lamps.append(prop);
    QVector<GpuShapes::Vertex> propShapes;
    for (int kind = 0; kind < static_cast<int>(m_propKinds.size()); ++kind) {
        TreeKindDraw &draw = m_propKinds.at(static_cast<std::size_t>(kind));
        draw.firstVertex = static_cast<quint32>(propShapes.size());
        propShapes += GpuShapes::prop(kind);
        draw.vertexCount = static_cast<quint32>(propShapes.size()) - draw.firstVertex;
        // How far it reaches, walked and widened by prop.vert and leaning with the ground.
        constexpr float kStirsM = 2.0f;
        constexpr float kTallestChimneyM = 13.0f;
        constexpr float kWalkM = 8.0f;
        const bool walks = kind == 59 || (kind > 71 && kind < 75);
        float sidewaysM = 0.0f;
        float tallM = 0.0f;
        for (quint32 at = draw.firstVertex; at < static_cast<quint32>(propShapes.size()); ++at) {
            sidewaysM = std::max(sidewaysM, std::hypot(propShapes.at(at).x, propShapes.at(at).z));
            tallM = std::max(tallM, propShapes.at(at).y);
        }
        constexpr auto kRoundTheTrackM = static_cast<float>(RaceScenery::Surroundings::kTrackHalfStraightM + RaceScenery::Surroundings::kTrackBendM);
        constexpr float kAfloatM = 4.0f;
        constexpr float kTrafficM = 5.0f;
        constexpr float kAloftM = 60.0f;
        sidewaysM += kStirsM + (walks ? kWalkM : kind == 82 ? kRoundTheTrackM : kind == 92 ? kTrafficM : kind > 94 && kind < 98 ? kAloftM : kind == 84 || kind == 85 ? kAfloatM : 0.0f);
        for (PropCell &cell : m_propCells)
            if (cell.kind == kind) {
                cell.patch.sidewaysM = sidewaysM;
                cell.patch.tallM = tallM + (kind == 87 ? kTallestChimneyM : 0.0f) + 0.5f * sidewaysM;
            }
        const auto first = std::find_if(props.cbegin(), props.cend(),
                                        [&](const RaceView::GpuProp &prop) { return static_cast<int>(prop.kind) >= kind; });
        const auto last = std::find_if(first, props.cend(),
                                       [&](const RaceView::GpuProp &prop) { return static_cast<int>(prop.kind) > kind; });
        draw.firstInstance = static_cast<quint32>(first - props.cbegin());
        draw.instanceCount = static_cast<quint32>(last - first);
    }
    // Skiers and carriages go round: told in or out of sight by their whole trail.
    for (PropCell &cell : m_propCells)
        if (cell.kind == m_view->trailPartyKind())
            for (const QPointF &at : m_view->trailPartyPath())
                cell.patch.add(static_cast<float>(at.x()), static_cast<float>(at.y()), static_cast<float>(m_view->race()->course().surroundings()->heightAt(at)));
    m_propShapes.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                        static_cast<quint32>(propShapes.size() * sizeof(GpuShapes::Vertex))));
    m_propShapes->create();
    uploads->uploadStaticBuffer(m_propShapes.get(), propShapes.constData());
    // The glow round a lamp: a square, -1..1, turned to face you in glow.vert.
    const std::array<GpuShapes::Vertex, 6> glowQuad = {{{-1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0xffffffffU},
                                                        {1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0xffffffffU},
                                                        {1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0xffffffffU},
                                                        {-1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0xffffffffU},
                                                        {1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0xffffffffU},
                                                        {-1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0xffffffffU}}};
    m_glowQuad.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(glowQuad)));
    m_glowQuad->create();
    uploads->uploadStaticBuffer(m_glowQuad.get(), glowQuad.data());
    qInfo().noquote() << QStringLiteral("Course on the GPU: %1 ground triangles, %2 building triangles, %3 trees (%6 triangles), %4 posts and lamps, built in %5 ms")
                             .arg(m_terrainIndexCount / 3).arg(m_buildingVertexCount / 3).arg(m_treeCount).arg(m_propCount)
                             .arg(buildTimer.elapsed()).arg(m_treeTriangles);
    m_propInstances.reset(m_rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                           static_cast<quint32>(std::max<qsizetype>(1, props.size()) * sizeof(RaceView::GpuProp))));
    m_propInstances->create();
    if (!props.isEmpty())
        uploads->uploadStaticBuffer(m_propInstances.get(), props.constData());

    // The sun's shadow atlas: drawn into each frame from the sun, read by
    // everything the shadows fall on (sampler binding 2).
    const QSize atlas(2 * m_budget.shadowMapPx, 2 * m_budget.shadowMapPx);
    const QRhiTexture::Format depthFormat =
        m_rhi->isTextureFormatSupported(QRhiTexture::D32F) ? QRhiTexture::D32F : QRhiTexture::D24;
    m_sunTexture.reset(m_rhi->newTexture(depthFormat, atlas, 1, QRhiTexture::RenderTarget));
    m_sunTexture->create();
    QRhiTextureRenderTargetDescription sunTarget;
    sunTarget.setDepthTexture(m_sunTexture.get());
    m_sunTarget.reset(m_rhi->newTextureRenderTarget(sunTarget));
    m_sunPass.reset(m_sunTarget->newCompatibleRenderPassDescriptor());
    m_sunTarget->setRenderPassDescriptor(m_sunPass.get());
    m_sunTarget->create();
    m_sunKeptTarget.reset(m_rhi->newTextureRenderTarget(sunTarget, QRhiTextureRenderTarget::PreserveDepthStencilContents));
    m_sunKeptPass.reset(m_sunKeptTarget->newCompatibleRenderPassDescriptor());
    m_sunKeptTarget->setRenderPassDescriptor(m_sunKeptPass.get());
    m_sunKeptTarget->create();
    m_drawnCascades = {};
    m_drawnMirror = {};
    // Compared by the card, blended between neighbouring texels: a soft edge a texel wide.
    m_sunSampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                         QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_sunSampler->setTextureCompareOp(QRhiSampler::LessOrEqual);
    m_sunSampler->create();
    for (auto &uniforms : m_sunUniforms) {
        uniforms.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(FrameUniforms)));
        uniforms->create();
    }
    const auto everyStage = QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage;
    const QRhiShaderResourceBinding sunDepth = QRhiShaderResourceBinding::sampledTexture(
        2, QRhiShaderResourceBinding::FragmentStage, m_sunTexture.get(), m_sunSampler.get());
    auto ownBindings = [&]() {
        auto &made = m_pipelineBindings.emplace_back(m_rhi->newShaderResourceBindings());
        made->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, everyStage, m_frameUniforms.get()), sunDepth});
        made->create();
        return made.get();
    };
    // The sun's pass: the frame's uniforms seen from the sun, a set per
    // cascade for each pipeline (see m_pipelineBindings); \a extra for one
    // that reads more (a banner's picture).
    auto sunPipeline = [&](const QString &vertexShader, const QRhiVertexInputLayout &layout,
                           const QString &fragmentShader = QStringLiteral("sundepth"),
                           const QVector<QRhiShaderResourceBinding> &extra = {}) {
        SunPipeline made;
        for (int cascade = 0; cascade < kSunCascades; ++cascade) {
            auto &bindings = m_pipelineBindings.emplace_back(m_rhi->newShaderResourceBindings());
            QVector<QRhiShaderResourceBinding> all{
                QRhiShaderResourceBinding::uniformBuffer(0, everyStage, m_sunUniforms.at(cascade).get())};
            all += extra;
            bindings->setBindings(all.cbegin(), all.cend());
            bindings->create();
            made.bindings.at(cascade) = bindings.get();
        }
        made.pipeline.reset(m_rhi->newGraphicsPipeline());
        made.pipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(vertexShader + QStringLiteral(".vert"))},
                                        {QRhiShaderStage::Fragment, loadShader(fragmentShader + QStringLiteral(".frag"))}});
        made.pipeline->setVertexInputLayout(layout);
        made.pipeline->setShaderResourceBindings(made.bindings.front());
        made.pipeline->setRenderPassDescriptor(m_sunPass.get());
        made.pipeline->setDepthTest(true);
        made.pipeline->setDepthWrite(true);
        made.pipeline->setCullMode(QRhiGraphicsPipeline::None);
        made.pipeline->create();
        return made;
    };

    QImage cover(1, 1, QImage::Format_RGBA8888);
    cover.fill(Qt::black);
    QImage normals(1, 1, QImage::Format_RGBA8888);
    normals.fill(QColor(128, 255, 128));
    m_roadside = {0.0f, 0.0f, 1.0f, 1.0f};
    if (land) {
        // The ground along the road, a pixel a cell: its cover colour, and
        // its normal (as the ground mesh's corners have it) for the verge to be lit by.
        const auto grid = land->roadsideGrid();
        const QVector<quint32> colours = land->roadsideCoverColours();
        cover = QImage(grid.cols, grid.rows, QImage::Format_RGBA8888);
        normals = QImage(grid.cols, grid.rows, QImage::Format_RGBA8888);
        for (int row = 0; row < grid.rows; ++row)
            for (int col = 0; col < grid.cols; ++col) {
                const QPointF middle(grid.x0 + (col + 0.5) * grid.step, grid.y0 + (row + 0.5) * grid.step);
                cover.setPixel(col, row, 0xff000000U | colours.at(static_cast<qsizetype>(row) * grid.cols + col));
                const quint32 normal = CourseTerrainMesh::normalAt(*land, middle, grid.step);
                normals.setPixel(col, row, qRgb(static_cast<int>(normal & 0xffU), static_cast<int>((normal >> 8) & 0xffU),
                                                static_cast<int>((normal >> 16) & 0xffU)));
            }
        m_roadside = {static_cast<float>(grid.x0), static_cast<float>(grid.y0), static_cast<float>(grid.step), 1.0f};
        // Open water as the ground shader tells it: blue well above red and green.
        m_waterCells.clear();
        for (int row = 0; row < grid.rows; ++row)
            for (int col = 0; col < grid.cols; ++col) {
                const quint32 rgb = colours.at(static_cast<qsizetype>(row) * grid.cols + col);
                const int red = qRed(rgb);
                const int green = qGreen(rgb);
                const int blue = qBlue(rgb);
                if (blue - std::max(red, green) <= 12)
                    continue;
                const QPointF middle(grid.x0 + (col + 0.5) * grid.step, grid.y0 + (row + 0.5) * grid.step);
                const double elevationM = land->heightAt(middle);
                // Out to the next cell's middle, as far as the ground's colour blends.
                const double reachM = 1.5 * grid.step;
                constexpr double kShoreRiseM = 3.0;
                const WaterExtent here{middle.x() - reachM, middle.x() + reachM, middle.y() - reachM, middle.y() + reachM,
                                       elevationM - kShoreRiseM, elevationM + kShoreRiseM};
                const qint64 key = waterCellKey(middle.x(), middle.y());
                const auto known = m_waterCells.find(key);
                if (known == m_waterCells.end()) {
                    m_waterCells.insert(key, here);
                    continue;
                }
                known->minEastM = std::min(known->minEastM, here.minEastM);
                known->maxEastM = std::max(known->maxEastM, here.maxEastM);
                known->minNorthM = std::min(known->minNorthM, here.minNorthM);
                known->maxNorthM = std::max(known->maxNorthM, here.maxNorthM);
                known->minElevationM = std::min(known->minElevationM, here.minElevationM);
                known->maxElevationM = std::max(known->maxElevationM, here.maxElevationM);
            }
    }
    m_coverTexture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, cover.size()));
    m_coverTexture->create();
    uploads->uploadTexture(m_coverTexture.get(), cover);
    m_coverNormals.reset(m_rhi->newTexture(QRhiTexture::RGBA8, normals.size()));
    m_coverNormals->create();
    uploads->uploadTexture(m_coverNormals.get(), normals);
    m_coverSampler.reset(m_rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                           QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_coverSampler->create();
    // noise.glsl's table of hashes.
    constexpr int kNoiseCells = 256;
    auto hashed = [](int column, int row) {
        auto fraction = [](float value) { return value - std::floor(value); };
        const auto x = static_cast<float>(column % kNoiseCells);
        const auto y = static_cast<float>(row % kNoiseCells);
        QVector3D p(fraction(x * 0.1031f), fraction(y * 0.1031f), fraction(x * 0.1031f));
        const float mixed = QVector3D::dotProduct(p, QVector3D(p.y(), p.z(), p.x()) + QVector3D(33.33f, 33.33f, 33.33f));
        p += QVector3D(mixed, mixed, mixed);
        return static_cast<int>(std::lround(fraction((p.x() + p.y()) * p.z()) * 255.0f));
    };
    QImage noise(kNoiseCells, kNoiseCells, QImage::Format_RGBA8888);
    for (int row = 0; row < kNoiseCells; ++row)
        for (int column = 0; column < kNoiseCells; ++column) {
            uchar *const texel = noise.scanLine(row) + static_cast<qsizetype>(column) * 4;
            for (int corner = 0; corner < 4; ++corner)
                texel[corner] = static_cast<uchar>(hashed(column + corner % 2, row + corner / 2));
        }
    m_noiseTable.reset(m_rhi->newTexture(QRhiTexture::RGBA8, noise.size()));
    m_noiseTable->create();
    uploads->uploadTexture(m_noiseTable.get(), noise);
    const QRhiShaderResourceBinding noiseTable = QRhiShaderResourceBinding::sampledTexture(
        6, QRhiShaderResourceBinding::FragmentStage, m_noiseTable.get(), m_coverSampler.get());
    m_terrainBindings.reset(m_rhi->newShaderResourceBindings());
    m_terrainBindings->setBindings(
        {QRhiShaderResourceBinding::uniformBuffer(
             0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_frameUniforms.get()),
         QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_coverTexture.get(),
                                                   m_coverSampler.get()),
         sunDepth,
         QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage, m_coverNormals.get(),
                                                   m_coverSampler.get()),
         noiseTable});
    m_terrainBindings->create();
    // The wet road's reflections (sized when first drawn, render()).
    m_mirrorColour.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(16, 16), 1, QRhiTexture::RenderTarget));
    m_mirrorColour->create();
    m_mirrorDepth.reset(m_rhi->newTexture(depthFormat, QSize(16, 16), 1, QRhiTexture::RenderTarget));
    m_mirrorDepth->create();
    {
        QRhiTextureRenderTargetDescription mirror{QRhiColorAttachment(m_mirrorColour.get())};
        mirror.setDepthTexture(m_mirrorDepth.get());
        m_mirrorTarget.reset(m_rhi->newTextureRenderTarget(mirror));
    }
    m_mirrorPass.reset(m_mirrorTarget->newCompatibleRenderPassDescriptor());
    m_mirrorTarget->setRenderPassDescriptor(m_mirrorPass.get());
    m_mirrorTarget->create();
    m_mirrorSize = QSize(16, 16);
    m_mirrorSampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                            QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_mirrorSampler->create();
    m_mirrorDepthSampler.reset(m_rhi->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                                 QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_mirrorDepthSampler->create();
    m_roadBindings.reset(m_rhi->newShaderResourceBindings());
    m_roadBindings->setBindings(
        {QRhiShaderResourceBinding::uniformBuffer(
             0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_frameUniforms.get()),
         QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_coverTexture.get(),
                                                   m_coverSampler.get()),
         sunDepth,
         QRhiShaderResourceBinding::sampledTexture(3, QRhiShaderResourceBinding::FragmentStage, m_coverNormals.get(),
                                                   m_coverSampler.get()),
         noiseTable,
         QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage, m_mirrorColour.get(),
                                                   m_mirrorSampler.get()),
         QRhiShaderResourceBinding::sampledTexture(5, QRhiShaderResourceBinding::FragmentStage, m_mirrorDepth.get(),
                                                   m_mirrorDepthSampler.get())});
    m_roadBindings->create();
    m_terrainLitBindings.reset(m_rhi->newShaderResourceBindings());
    {
        QVector<QRhiShaderResourceBinding> lit(m_terrainBindings->cbeginBindings(), m_terrainBindings->cendBindings());
        lit.append(QRhiShaderResourceBinding::sampledTexture(4, QRhiShaderResourceBinding::FragmentStage, m_mirrorColour.get(),
                                                             m_mirrorSampler.get()));
        lit.append(QRhiShaderResourceBinding::sampledTexture(5, QRhiShaderResourceBinding::FragmentStage, m_mirrorDepth.get(),
                                                             m_mirrorDepthSampler.get()));
        m_terrainLitBindings->setBindings(lit.cbegin(), lit.cend());
    }
    m_terrainLitBindings->create();

    if (m_budget.renderScale < 1.0) {
        m_sceneSize = scenePixels();
        m_sceneColour.reset(m_rhi->newTexture(QRhiTexture::RGBA8, m_sceneSize, 1, QRhiTexture::RenderTarget));
        m_sceneColour->create();
        m_sceneSamples.reset(m_rhi->newRenderBuffer(QRhiRenderBuffer::Color, m_sceneSize, m_budget.sampleCount, {}, QRhiTexture::RGBA8));
        m_sceneSamples->create();
        m_sceneDepth.reset(m_rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, m_sceneSize, m_budget.sampleCount));
        m_sceneDepth->create();
        QRhiColorAttachment colour(m_sceneSamples.get());
        colour.setResolveTexture(m_sceneColour.get());
        QRhiTextureRenderTargetDescription description(colour);
        description.setDepthStencilBuffer(m_sceneDepth.get());
        m_sceneTarget.reset(m_rhi->newTextureRenderTarget(description));
        m_scenePass.reset(m_sceneTarget->newCompatibleRenderPassDescriptor());
        m_sceneTarget->setRenderPassDescriptor(m_scenePass.get());
        m_sceneTarget->create();
    }

    auto pipeline = [&](const QString &shader, QRhiVertexInputLayout layout, bool depth,
                        QRhiShaderResourceBindings *bindings = nullptr) {
        std::unique_ptr<QRhiGraphicsPipeline> made(m_rhi->newGraphicsPipeline());
        made->setShaderStages({{QRhiShaderStage::Vertex, loadShader(shader + QStringLiteral(".vert"))},
                               {QRhiShaderStage::Fragment, loadShader(shader + QStringLiteral(".frag"))}});
        made->setVertexInputLayout(layout);
        made->setShaderResourceBindings(bindings ? bindings : ownBindings());
        made->setRenderPassDescriptor(scenePass());
        made->setSampleCount(sceneSampleCount());
        made->setDepthTest(depth);
        made->setDepthWrite(depth);
        made->setCullMode(QRhiGraphicsPipeline::None);
        made->create();
        return made;
    };
    QRhiVertexInputLayout skyLayout;
    skyLayout.setBindings({{2 * sizeof(float)}});
    skyLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}});
    m_sunWipe = sunPipeline(QStringLiteral("skyfar"), skyLayout);
    m_sunWipe.pipeline->setDepthOp(QRhiGraphicsPipeline::Always);
    m_sunWipe.pipeline->create();
    m_skyPipeline.reset(m_rhi->newGraphicsPipeline());
    m_skyPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("skyfar.vert"))},
                                    {QRhiShaderStage::Fragment, loadShader(QStringLiteral("sky.frag"))}});
    m_skyPipeline->setVertexInputLayout(skyLayout);
    m_skyPipeline->setShaderResourceBindings(ownBindings());
    m_skyPipeline->setRenderPassDescriptor(scenePass());
    m_skyPipeline->setSampleCount(sceneSampleCount());
    m_skyPipeline->setDepthTest(true);
    m_skyPipeline->setDepthWrite(false);
    m_skyPipeline->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    m_skyPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_skyPipeline->create();

    QRhiVertexInputLayout meshLayout;
    meshLayout.setBindings({{sizeof(RaceView::GpuVertex)}});
    meshLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, offsetof(RaceView::GpuVertex, x)},
                              {0, 1, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuVertex, rgba)}});
    QRhiVertexInputLayout terrainLayout;
    terrainLayout.setBindings({{sizeof(CourseTerrainMesh::Vertex)}});
    terrainLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, offsetof(CourseTerrainMesh::Vertex, eastM)},
                                 {0, 1, QRhiVertexInputAttribute::UNormByte4, offsetof(CourseTerrainMesh::Vertex, rgba)},
                                 {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(CourseTerrainMesh::Vertex, normal)}});
    m_terrainPipeline = pipeline(QStringLiteral("terrain"), terrainLayout, true, m_terrainLitBindings.get());
    // A hill's far side is behind its near one: never drawn, nor in the mirror's pass.
    m_terrainPipeline->setCullMode(QRhiGraphicsPipeline::Back);
    m_terrainPipeline->create();
    m_sunTerrain = sunPipeline(QStringLiteral("terrain"), terrainLayout);
    m_roadPipeline.reset(m_rhi->newGraphicsPipeline());
    {
        // The road and its verge lie on the ground mesh almost exactly: a
        // little depth bias keeps them in front, so the two never flicker.
        m_roadPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("road.vert"))},
                                         {QRhiShaderStage::Fragment, loadShader(QStringLiteral("road.frag"))}});
        m_roadPipeline->setVertexInputLayout(meshLayout);
        m_roadPipeline->setShaderResourceBindings(m_roadBindings.get());
        m_roadPipeline->setRenderPassDescriptor(scenePass());
        m_roadPipeline->setSampleCount(sceneSampleCount());
        m_roadPipeline->setDepthTest(true);
        m_roadPipeline->setDepthWrite(true);
        m_roadPipeline->setDepthBias(-4);
        m_roadPipeline->setSlopeScaledDepthBias(-2.0f);
        m_roadPipeline->setCullMode(QRhiGraphicsPipeline::None);
        m_roadPipeline->create();
    }
    // The riders: solid, premultiplied, some of them see-through.
    m_riderPipeline.reset(m_rhi->newGraphicsPipeline());
    m_riderPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("world.vert"))},
                                      {QRhiShaderStage::Fragment, loadShader(QStringLiteral("world.frag"))}});
    m_riderPipeline->setVertexInputLayout(meshLayout);
    m_riderPipeline->setShaderResourceBindings(ownBindings());
    m_riderPipeline->setRenderPassDescriptor(scenePass());
    m_riderPipeline->setSampleCount(sceneSampleCount());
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
    m_sunRiders = sunPipeline(QStringLiteral("world"), meshLayout);
    // Their shadows: each pixel of the road darkened once, however many fall on it.
    m_shadowPipeline.reset(m_rhi->newGraphicsPipeline());
    m_shadowPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("world.vert"))},
                                       {QRhiShaderStage::Fragment, loadShader(QStringLiteral("world.frag"))}});
    m_shadowPipeline->setVertexInputLayout(meshLayout);
    m_shadowPipeline->setShaderResourceBindings(ownBindings());
    m_shadowPipeline->setRenderPassDescriptor(scenePass());
    m_shadowPipeline->setSampleCount(sceneSampleCount());
    m_shadowPipeline->setDepthTest(true);
    m_shadowPipeline->setDepthWrite(false);
    m_shadowPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_shadowPipeline->setTargetBlends({riderBlend});
    // Each frame marks its shadows with a number of its own: the stencil is
    // not always cleared between frames.
    m_shadowPipeline->setStencilTest(true);
    QRhiGraphicsPipeline::StencilOpState once;
    once.compareOp = QRhiGraphicsPipeline::NotEqual;
    once.passOp = QRhiGraphicsPipeline::Replace;
    once.failOp = QRhiGraphicsPipeline::Keep;
    once.depthFailOp = QRhiGraphicsPipeline::Keep;
    m_shadowPipeline->setStencilFront(once);
    m_shadowPipeline->setStencilBack(once);
    m_shadowPipeline->create();

    QRhiVertexInputLayout landmarkLayout;
    landmarkLayout.setBindings({{sizeof(RaceView::GpuShapeVertex)}});
    landmarkLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float4, offsetof(RaceView::GpuShapeVertex, eastM)},
                                  {0, 1, QRhiVertexInputAttribute::Float3, offsetof(RaceView::GpuShapeVertex, nx)},
                                  {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuShapeVertex, rgba)}});
    m_landmarkPipeline = pipeline(QStringLiteral("shape"), landmarkLayout, true);
    m_sunLandmarks = sunPipeline(QStringLiteral("shape"), landmarkLayout);

    // The faces of signs and banners, painted as they first come into view.
    constexpr int kFaceAtlasPx = 2048;
    m_faces = QImage(kFaceAtlasPx, kFaceAtlasPx, QImage::Format_RGBA8888_Premultiplied);
    m_faces.fill(Qt::transparent);
    m_facePlaces.clear();
    m_faceShelf = {};
    m_faceShelfHeight = 0.0;
    m_faceTexture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, m_faces.size(), 1,
                                          QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
    m_faceTexture->create();
    m_faceSampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
                                          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_faceSampler->create();
    // One for each of its pipelines (see m_pipelineBindings).
    for (auto *each : {&m_panelBindings, &m_fadedPanelBindings}) {
        each->reset(m_rhi->newShaderResourceBindings());
        (*each)->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_frameUniforms.get()),
                              QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_faceTexture.get(), m_faceSampler.get()),
                              sunDepth});
        (*each)->create();
    }
    QRhiVertexInputLayout panelLayout;
    panelLayout.setBindings({{kPanelFloats * sizeof(float)}});
    panelLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                               {0, 1, QRhiVertexInputAttribute::Float2, 3 * sizeof(float)},
                               {0, 2, QRhiVertexInputAttribute::Float2, 5 * sizeof(float)},
                               {0, 3, QRhiVertexInputAttribute::Float, 7 * sizeof(float)}});
    m_panelPipeline.reset(m_rhi->newGraphicsPipeline());
    m_panelPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("panel.vert"))},
                                      {QRhiShaderStage::Fragment, loadShader(QStringLiteral("panel.frag"))}});
    m_panelPipeline->setVertexInputLayout(panelLayout);
    m_panelPipeline->setShaderResourceBindings(m_panelBindings.get());
    m_panelPipeline->setRenderPassDescriptor(scenePass());
    m_panelPipeline->setSampleCount(sceneSampleCount());
    m_panelPipeline->setDepthTest(true);
    m_panelPipeline->setDepthWrite(true);
    // A little more than the road's, so words painted on it show over it.
    m_panelPipeline->setDepthBias(-6);
    m_panelPipeline->setSlopeScaledDepthBias(-3.0f);
    m_panelPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_panelPipeline->create();
    m_fadedPanelPipeline.reset(m_rhi->newGraphicsPipeline());
    m_fadedPanelPipeline->setShaderStages(m_panelPipeline->cbeginShaderStages(), m_panelPipeline->cendShaderStages());
    m_fadedPanelPipeline->setVertexInputLayout(panelLayout);
    m_fadedPanelPipeline->setShaderResourceBindings(m_fadedPanelBindings.get());
    m_fadedPanelPipeline->setRenderPassDescriptor(scenePass());
    m_fadedPanelPipeline->setSampleCount(sceneSampleCount());
    m_fadedPanelPipeline->setDepthTest(true);
    m_fadedPanelPipeline->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    m_fadedPanelPipeline->setDepthBias(-6);
    m_fadedPanelPipeline->setSlopeScaledDepthBias(-3.0f);
    m_fadedPanelPipeline->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend faded;
    faded.enable = true;
    faded.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    faded.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    faded.srcAlpha = QRhiGraphicsPipeline::Zero;
    faded.dstAlpha = QRhiGraphicsPipeline::One;
    m_fadedPanelPipeline->setTargetBlends({faded});
    m_fadedPanelPipeline->create();
    m_sunPanels = sunPipeline(QStringLiteral("panel"), panelLayout, QStringLiteral("sunpanel"),
                              {QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                                         m_faceTexture.get(), m_faceSampler.get())});

    QRhiVertexInputLayout buildingLayout;
    buildingLayout.setBindings({{sizeof(RaceView::GpuBuildingVertex)}});
    buildingLayout.setAttributes(
        {{0, 0, QRhiVertexInputAttribute::Float3, offsetof(RaceView::GpuBuildingVertex, eastM)},
         {0, 1, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuBuildingVertex, rgba)},
         {0, 2, QRhiVertexInputAttribute::Float4, offsetof(RaceView::GpuBuildingVertex, alongM)},
         {0, 3, QRhiVertexInputAttribute::Float4, offsetof(RaceView::GpuBuildingVertex, floors)},
         {0, 4, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuBuildingVertex, shutterRgba)},
         {0, 5, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuBuildingVertex, normalRgba)}});
    m_buildingPipeline = pipeline(QStringLiteral("building"), buildingLayout, true);
    m_sunBuildings = sunPipeline(QStringLiteral("building"), buildingLayout);

    QRhiVertexInputLayout propLayout;
    propLayout.setBindings({{sizeof(GpuShapes::Vertex)}, {sizeof(RaceView::GpuProp), QRhiVertexInputBinding::PerInstance}});
    propLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, x)},
                              {0, 1, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, nx)},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(GpuShapes::Vertex, rgba)},
                              {1, 3, QRhiVertexInputAttribute::Float4, 0},
                              {1, 4, QRhiVertexInputAttribute::Float, offsetof(RaceView::GpuProp, riseM)}});
    m_propPipeline = pipeline(QStringLiteral("prop"), propLayout, true);
    m_sunProps = sunPipeline(QStringLiteral("prop"), propLayout);
    m_glowPipeline.reset(m_rhi->newGraphicsPipeline());
    m_glowPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("glow.vert"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral("glow.frag"))}});
    m_glowPipeline->setVertexInputLayout(propLayout);
    m_glowPipeline->setShaderResourceBindings(ownBindings());
    m_glowPipeline->setRenderPassDescriptor(scenePass());
    m_glowPipeline->setSampleCount(sceneSampleCount());
    m_glowPipeline->setDepthTest(true);
    m_glowPipeline->setDepthWrite(false);
    m_glowPipeline->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend glowAdded;
    glowAdded.enable = true;
    glowAdded.srcColor = QRhiGraphicsPipeline::One;
    glowAdded.dstColor = QRhiGraphicsPipeline::One;
    glowAdded.srcAlpha = QRhiGraphicsPipeline::Zero;
    glowAdded.dstAlpha = QRhiGraphicsPipeline::One;
    m_glowPipeline->setTargetBlends({glowAdded});
    m_glowPipeline->create();


    m_tintPipeline.reset(m_rhi->newGraphicsPipeline());
    m_tintPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("sky.vert"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tint.frag"))}});
    m_tintPipeline->setVertexInputLayout(skyLayout);
    m_tintPipeline->setShaderResourceBindings(ownBindings());
    m_tintPipeline->setRenderPassDescriptor(scenePass());
    m_tintPipeline->setSampleCount(sceneSampleCount());
    QRhiGraphicsPipeline::TargetBlend multiply;
    multiply.enable = true;
    multiply.srcColor = QRhiGraphicsPipeline::DstColor;
    multiply.dstColor = QRhiGraphicsPipeline::Zero;
    multiply.srcAlpha = QRhiGraphicsPipeline::Zero;
    multiply.dstAlpha = QRhiGraphicsPipeline::One;
    m_tintPipeline->setTargetBlends({multiply});
    m_tintPipeline->create();
    QRhiVertexInputLayout rainLayout;
    rainLayout.setBindings({{2 * sizeof(float)}, {4 * sizeof(float), QRhiVertexInputBinding::PerInstance}});
    rainLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float2, 0}, {1, 1, QRhiVertexInputAttribute::Float4, 0}});
    m_rainPipeline.reset(m_rhi->newGraphicsPipeline());
    m_rainPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("raindrop.vert"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral("raindrop.frag"))}});
    m_rainPipeline->setVertexInputLayout(rainLayout);
    m_rainPipeline->setShaderResourceBindings(ownBindings());
    m_rainPipeline->setRenderPassDescriptor(scenePass());
    m_rainPipeline->setSampleCount(sceneSampleCount());
    m_rainPipeline->setDepthTest(true);
    m_rainPipeline->setDepthWrite(false);
    m_rainPipeline->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend over;
    over.enable = true;
    over.srcColor = QRhiGraphicsPipeline::One;
    over.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    over.srcAlpha = QRhiGraphicsPipeline::One;
    over.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_rainPipeline->setTargetBlends({over});
    m_rainPipeline->create();

    QRhiVertexInputLayout treeLayout;
    treeLayout.setBindings({{sizeof(GpuShapes::Vertex)}, {sizeof(RaceView::GpuTree), QRhiVertexInputBinding::PerInstance}});
    treeLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, x)},
                              {0, 1, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, nx)},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(GpuShapes::Vertex, rgba)},
                              {1, 3, QRhiVertexInputAttribute::Float4, offsetof(RaceView::GpuTree, eastM)},
                              {1, 4, QRhiVertexInputAttribute::Float, offsetof(RaceView::GpuTree, picture)},
                              {1, 5, QRhiVertexInputAttribute::Float3, offsetof(RaceView::GpuTree, riseEast)}});
    m_treePipeline.reset(m_rhi->newGraphicsPipeline());
    m_treePipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("tree.vert"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral("treesnow.frag"))}});
    m_treePipeline->setVertexInputLayout(treeLayout);
    m_treePipeline->setShaderResourceBindings(ownBindings());
    m_treePipeline->setRenderPassDescriptor(scenePass());
    m_treePipeline->setSampleCount(sceneSampleCount());
    m_treePipeline->setDepthTest(true);
    m_treePipeline->setDepthWrite(true);
    m_treePipeline->setCullMode(QRhiGraphicsPipeline::Back);
    m_treePipeline->create();
    m_palmPipeline.reset(m_rhi->newGraphicsPipeline());
    m_palmPipeline->setShaderStages(m_treePipeline->cbeginShaderStages(), m_treePipeline->cendShaderStages());
    m_palmPipeline->setVertexInputLayout(m_treePipeline->vertexInputLayout());
    m_palmPipeline->setShaderResourceBindings(ownBindings());
    m_palmPipeline->setRenderPassDescriptor(scenePass());
    m_palmPipeline->setSampleCount(sceneSampleCount());
    m_palmPipeline->setDepthTest(true);
    m_palmPipeline->setDepthWrite(true);
    m_palmPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_palmPipeline->create();

    // Sun shafts: at a quarter of the screen, how far off the ground, trees
    // and buildings stand, then the sunlit air marched to them through the
    // sun's shadow map; sized when first drawn (render()).
    m_shaftMask.reset(m_rhi->newTexture(QRhiTexture::RGBA16F, QSize(16, 16), 1, QRhiTexture::RenderTarget));
    m_shaftMask->create();
    m_shaftRays.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(16, 16), 1, QRhiTexture::RenderTarget));
    m_shaftRays->create();
    m_shaftMaskTarget.reset(m_rhi->newTextureRenderTarget({QRhiColorAttachment(m_shaftMask.get())}));
    m_shaftMaskPass.reset(m_shaftMaskTarget->newCompatibleRenderPassDescriptor());
    m_shaftMaskTarget->setRenderPassDescriptor(m_shaftMaskPass.get());
    m_shaftMaskTarget->create();
    m_shaftRaysTarget.reset(m_rhi->newTextureRenderTarget({QRhiColorAttachment(m_shaftRays.get())}));
    m_shaftRaysPass.reset(m_shaftRaysTarget->newCompatibleRenderPassDescriptor());
    m_shaftRaysTarget->setRenderPassDescriptor(m_shaftRaysPass.get());
    m_shaftRaysTarget->create();
    m_shaftSize = QSize(16, 16);
    m_shaftSampler.reset(m_rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                           QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    m_shaftSampler->create();
    auto shaftBindings = [&](QRhiTexture *texture) {
        std::unique_ptr<QRhiShaderResourceBindings> made(m_rhi->newShaderResourceBindings());
        made->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, everyStage, m_frameUniforms.get()),
                           QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, texture,
                                                                     m_shaftSampler.get()),
                           sunDepth});
        made->create();
        return made;
    };
    m_shaftRaysBindings = shaftBindings(m_shaftMask.get());
    m_shaftAddBindings = shaftBindings(m_shaftRays.get());
    auto shaftPipeline = [&](const QString &vertexShader, const QString &fragmentShader, const QRhiVertexInputLayout &layout,
                             QRhiRenderPassDescriptor *pass, QRhiShaderResourceBindings *bindings) {
        std::unique_ptr<QRhiGraphicsPipeline> made(m_rhi->newGraphicsPipeline());
        made->setShaderStages({{QRhiShaderStage::Vertex, loadShader(vertexShader + QStringLiteral(".vert"))},
                               {QRhiShaderStage::Fragment, loadShader(fragmentShader + QStringLiteral(".frag"))}});
        made->setVertexInputLayout(layout);
        made->setShaderResourceBindings(bindings);
        made->setRenderPassDescriptor(pass);
        made->setCullMode(QRhiGraphicsPipeline::None);
        return made;
    };
    m_shaftSkyPipeline = shaftPipeline(QStringLiteral("sky"), QStringLiteral("shaftsky"), skyLayout, m_shaftMaskPass.get(), ownBindings());
    m_shaftTerrainPipeline = shaftPipeline(QStringLiteral("terrain"), QStringLiteral("shaftmask"), terrainLayout, m_shaftMaskPass.get(),
                                           m_terrainBindings.get());
    m_shaftBuildingPipeline = shaftPipeline(QStringLiteral("building"), QStringLiteral("shaftmask"), buildingLayout,
                                            m_shaftMaskPass.get(), ownBindings());
    m_shaftTreePipeline = shaftPipeline(QStringLiteral("treeshaft"), QStringLiteral("shaftmask"), treeLayout, m_shaftMaskPass.get(), ownBindings());
    m_shaftRaysPipeline = shaftPipeline(QStringLiteral("sky"), QStringLiteral("shaftmarch"), skyLayout, m_shaftRaysPass.get(),
                                        m_shaftRaysBindings.get());
    m_shaftAddPipeline = shaftPipeline(QStringLiteral("sky"), QStringLiteral("shaftadd"), skyLayout, scenePass(),
                                       m_shaftAddBindings.get());
    m_shaftAddPipeline->setSampleCount(sceneSampleCount());
    QRhiGraphicsPipeline::TargetBlend added;
    added.enable = true;
    added.srcColor = QRhiGraphicsPipeline::One;
    added.dstColor = QRhiGraphicsPipeline::One;
    added.srcAlpha = QRhiGraphicsPipeline::Zero;
    added.dstAlpha = QRhiGraphicsPipeline::One;
    m_shaftAddPipeline->setTargetBlends({added});
    for (auto *made : {m_shaftSkyPipeline.get(), m_shaftTerrainPipeline.get(), m_shaftBuildingPipeline.get(), m_shaftTreePipeline.get(),
                       m_shaftRaysPipeline.get(), m_shaftAddPipeline.get()})
        made->create();
    if (m_sceneTarget) {
        m_upscaleBindings = shaftBindings(m_sceneColour.get());
        m_upscalePipeline = shaftPipeline(QStringLiteral("sky"), QStringLiteral("upscale"), skyLayout, renderTarget()->renderPassDescriptor(),
                                          m_upscaleBindings.get());
        m_upscalePipeline->setSampleCount(sampleCount());
        m_upscalePipeline->create();
    }
    m_overlayTexture.reset(m_rhi->newTexture(QRhiTexture::RGBA8, QSize(1, 1)));
    m_overlayTexture->create();
    m_overlayStale = QRegion(m_overlay.rect());
    m_overlayBindings = shaftBindings(m_overlayTexture.get());
    m_overlayPipeline = shaftPipeline(QStringLiteral("sky"), QStringLiteral("overlay"), skyLayout, renderTarget()->renderPassDescriptor(),
                                      m_overlayBindings.get());
    m_overlayPipeline->setSampleCount(sampleCount());
    QRhiGraphicsPipeline::TargetBlend cards;   // premultiplied
    cards.enable = true;
    cards.srcColor = QRhiGraphicsPipeline::One;
    cards.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    cards.srcAlpha = QRhiGraphicsPipeline::One;
    cards.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_overlayPipeline->setTargetBlends({cards});
    m_overlayPipeline->create();
    m_sunTrees = sunPipeline(QStringLiteral("tree"), treeLayout);
    m_sunTrees.pipeline->setCullMode(QRhiGraphicsPipeline::Back);
    m_sunTrees.pipeline->create();
    m_sunPalms = sunPipeline(QStringLiteral("tree"), treeLayout);
    m_treeOutlinePipeline.reset(m_rhi->newGraphicsPipeline());
    m_treeOutlinePipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("treeoutline.vert"))},
                                            {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tree.frag"))}});
    m_treeOutlinePipeline->setVertexInputLayout(treeLayout);
    m_treeOutlinePipeline->setShaderResourceBindings(ownBindings());
    m_treeOutlinePipeline->setRenderPassDescriptor(scenePass());
    m_treeOutlinePipeline->setSampleCount(sceneSampleCount());
    m_treeOutlinePipeline->setDepthTest(true);
    m_treeOutlinePipeline->setDepthWrite(true);
    m_treeOutlinePipeline->setCullMode(QRhiGraphicsPipeline::Front);
    m_treeOutlinePipeline->create();

    QRhiVertexInputLayout grassLayout;
    grassLayout.setBindings({{sizeof(GpuShapes::Vertex)}, {sizeof(RaceView::GpuGrass), QRhiVertexInputBinding::PerInstance}});
    grassLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, x)},
                               {0, 1, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, nx)},
                               {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(GpuShapes::Vertex, rgba)},
                               {1, 3, QRhiVertexInputAttribute::Float4, offsetof(RaceView::GpuGrass, eastM)},
                               {1, 4, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuGrass, rgba)}});
    m_grassPipeline.reset(m_rhi->newGraphicsPipeline());
    m_grassPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("grass.vert"))},
                                      {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tree.frag"))}});
    m_grassPipeline->setVertexInputLayout(grassLayout);
    m_grassPipeline->setShaderResourceBindings(ownBindings());
    m_grassPipeline->setRenderPassDescriptor(scenePass());
    m_grassPipeline->setSampleCount(sceneSampleCount());
    m_grassPipeline->setDepthTest(true);
    m_grassPipeline->setDepthWrite(true);
    m_grassPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_grassPipeline->create();
    m_sunGrass = sunPipeline(QStringLiteral("grass"), grassLayout);
    m_butterflyPipeline.reset(m_rhi->newGraphicsPipeline());
    m_butterflyPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("butterfly.vert"))},
                                          {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tree.frag"))}});
    m_butterflyPipeline->setVertexInputLayout(grassLayout);
    m_butterflyPipeline->setShaderResourceBindings(ownBindings());
    m_butterflyPipeline->setRenderPassDescriptor(scenePass());
    m_butterflyPipeline->setSampleCount(sceneSampleCount());
    m_butterflyPipeline->setDepthTest(true);
    m_butterflyPipeline->setDepthWrite(true);
    m_butterflyPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_butterflyPipeline->create();
    m_groundBirdPipeline.reset(m_rhi->newGraphicsPipeline());
    m_groundBirdPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("groundbird.vert"))},
                                           {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tree.frag"))}});
    m_groundBirdPipeline->setVertexInputLayout(grassLayout);
    m_groundBirdPipeline->setShaderResourceBindings(ownBindings());
    m_groundBirdPipeline->setRenderPassDescriptor(scenePass());
    m_groundBirdPipeline->setSampleCount(sceneSampleCount());
    m_groundBirdPipeline->setDepthTest(true);
    m_groundBirdPipeline->setDepthWrite(true);
    m_groundBirdPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_groundBirdPipeline->create();
    m_leafPipeline.reset(m_rhi->newGraphicsPipeline());
    m_leafPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("leaf.vert"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tree.frag"))}});
    m_leafPipeline->setVertexInputLayout(grassLayout);
    m_leafPipeline->setShaderResourceBindings(ownBindings());
    m_leafPipeline->setRenderPassDescriptor(scenePass());
    m_leafPipeline->setSampleCount(sceneSampleCount());
    m_leafPipeline->setDepthTest(true);
    m_leafPipeline->setDepthWrite(true);
    m_leafPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_leafPipeline->create();
    m_animalPipeline.reset(m_rhi->newGraphicsPipeline());
    m_animalPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("animal.vert"))},
                                       {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tree.frag"))}});
    QRhiVertexInputLayout animalLayout;
    animalLayout.setBindings({{sizeof(GpuShapes::Vertex)}, {sizeof(RaceView::GpuAnimal), QRhiVertexInputBinding::PerInstance}});
    animalLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, x)},
                                {0, 1, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, nx)},
                                {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(GpuShapes::Vertex, rgba)},
                                {1, 3, QRhiVertexInputAttribute::Float4, offsetof(RaceView::GpuAnimal, eastM)},
                                {1, 4, QRhiVertexInputAttribute::UNormByte4, offsetof(RaceView::GpuAnimal, rgba)},
                                {1, 5, QRhiVertexInputAttribute::Float2, offsetof(RaceView::GpuAnimal, slopeEast)}});
    m_animalPipeline->setVertexInputLayout(animalLayout);
    m_animalPipeline->setShaderResourceBindings(ownBindings());
    m_animalPipeline->setRenderPassDescriptor(scenePass());
    m_animalPipeline->setSampleCount(sceneSampleCount());
    m_animalPipeline->setDepthTest(true);
    m_animalPipeline->setDepthWrite(true);
    m_animalPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_animalPipeline->create();
    QRhiVertexInputLayout gullLayout;
    gullLayout.setBindings({{sizeof(GpuShapes::Vertex)}});
    gullLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, x)},
                              {0, 1, QRhiVertexInputAttribute::Float3, offsetof(GpuShapes::Vertex, nx)},
                              {0, 2, QRhiVertexInputAttribute::UNormByte4, offsetof(GpuShapes::Vertex, rgba)}});
    m_gullPipeline.reset(m_rhi->newGraphicsPipeline());
    m_gullPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("gull.vert"))},
                                     {QRhiShaderStage::Fragment, loadShader(QStringLiteral("tree.frag"))}});
    m_gullPipeline->setVertexInputLayout(gullLayout);
    m_gullPipeline->setShaderResourceBindings(ownBindings());
    m_gullPipeline->setRenderPassDescriptor(scenePass());
    m_gullPipeline->setSampleCount(sceneSampleCount());
    m_gullPipeline->setDepthTest(true);
    m_gullPipeline->setDepthWrite(true);
    m_gullPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_gullPipeline->create();

    m_treeShadowPipeline.reset(m_rhi->newGraphicsPipeline());
    m_treeShadowPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("treeshadow.vert"))},
                                           {QRhiShaderStage::Fragment, loadShader(QStringLiteral("treeshadow.frag"))}});
    m_treeShadowPipeline->setVertexInputLayout(treeLayout);
    m_treeShadowPipeline->setShaderResourceBindings(ownBindings());
    m_treeShadowPipeline->setRenderPassDescriptor(scenePass());
    m_treeShadowPipeline->setSampleCount(sceneSampleCount());
    m_treeShadowPipeline->setDepthTest(true);
    m_treeShadowPipeline->setDepthWrite(false);
    m_treeShadowPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_treeShadowPipeline->setTargetBlends({multiply});
    m_treeShadowPipeline->create();

    QRhiVertexInputLayout apronLayout;
    apronLayout.setBindings({{sizeof(ApronVertex)}});
    apronLayout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float4, 0}});
    m_apronPipeline.reset(m_rhi->newGraphicsPipeline());
    m_apronPipeline->setShaderStages({{QRhiShaderStage::Vertex, loadShader(QStringLiteral("apron.vert"))},
                                      {QRhiShaderStage::Fragment, loadShader(QStringLiteral("treeshadow.frag"))}});
    m_apronPipeline->setVertexInputLayout(apronLayout);
    m_apronPipeline->setShaderResourceBindings(ownBindings());
    m_apronPipeline->setRenderPassDescriptor(scenePass());
    m_apronPipeline->setSampleCount(sceneSampleCount());
    m_apronPipeline->setDepthTest(true);
    m_apronPipeline->setDepthWrite(false);
    m_apronPipeline->setCullMode(QRhiGraphicsPipeline::None);
    m_apronPipeline->setTargetBlends({multiply});
    m_apronPipeline->create();

    // The same pipelines for the reflections' pass: one sample, its own target.
    auto mirrored = [&](const QRhiGraphicsPipeline *from, const QString &fragment = QString(),
                        QRhiShaderResourceBindings *bindings = nullptr, const QString &vertex = QString()) {
        std::unique_ptr<QRhiGraphicsPipeline> made(m_rhi->newGraphicsPipeline());
        QVector<QRhiShaderStage> stages(from->cbeginShaderStages(), from->cendShaderStages());
        for (QRhiShaderStage &stage : stages) {
            if (!fragment.isEmpty() && stage.type() == QRhiShaderStage::Fragment)
                stage = {QRhiShaderStage::Fragment, loadShader(fragment)};
            if (!vertex.isEmpty() && stage.type() == QRhiShaderStage::Vertex)
                stage = {QRhiShaderStage::Vertex, loadShader(vertex)};
        }
        made->setShaderStages(stages.cbegin(), stages.cend());
        made->setVertexInputLayout(from->vertexInputLayout());
        made->setShaderResourceBindings(bindings ? bindings : from->shaderResourceBindings());
        made->setTargetBlends(from->cbeginTargetBlends(), from->cendTargetBlends());
        made->setDepthTest(from->hasDepthTest());
        made->setDepthWrite(from->hasDepthWrite());
        made->setDepthOp(from->depthOp());
        made->setDepthBias(from->depthBias());
        made->setSlopeScaledDepthBias(from->slopeScaledDepthBias());
        made->setCullMode(from->cullMode());
        made->setTopology(from->topology());
        made->setRenderPassDescriptor(m_mirrorPass.get());
        made->setSampleCount(1);
        made->create();
        return made;
    };
    m_mirrorSkyPipeline = mirrored(m_skyPipeline.get());
    m_mirrorTerrainPipeline = mirrored(m_terrainPipeline.get(), QStringLiteral("terrainmirror.frag"), m_terrainBindings.get());
    m_mirrorBuildingPipeline = mirrored(m_buildingPipeline.get());
    m_mirrorPropPipeline = mirrored(m_propPipeline.get());
    // The trees in their far shape (treemirror.vert): the near one's detail
    // is lost at half size and in the blur.
    m_mirrorTreePipeline = mirrored(m_palmPipeline.get(), QString(), nullptr, QStringLiteral("treemirror.vert"));
    m_mirrorLandmarkPipeline = mirrored(m_landmarkPipeline.get());
    m_mirrorPanelPipeline = mirrored(m_panelPipeline.get());
    m_mirrorRiderPipeline = mirrored(m_riderPipeline.get());
    m_mirrorGlowPipeline = mirrored(m_glowPipeline.get());
}

void CourseGpuView::pickTrees(const RaceView::GpuFrame &frame, const QMatrix4x4 &viewProjection,
                              const std::array<QMatrix4x4, kSunCascades> &sunViewProjections,
                              const std::array<bool, kSunCascades> &sunDue, float sunHeight)
{
    // The last cascade reaches far for the mountains' shadows; a tree's out
    // there is under its texel.
    constexpr double kFarCasterM = 1200.0;
    // Trees past treeShadowM cast no shadow: in the woods' canopy it does not
    // show and would cost the sun's passes about as much as the view (Ventoux).
    const ViewSides sides(viewProjection);
    std::vector<ViewSides> sunSides;
    sunSides.reserve(kSunCascades);
    for (const QMatrix4x4 &sunViewProjection : sunViewProjections)
        sunSides.emplace_back(sunViewProjection);
    m_viewTreeRuns.clear();
    m_inkTreeRuns.clear();
    m_contactTreeRuns.clear();
    m_shaftTreeRuns.clear();
    m_mirrorTreeRuns.clear();
    for (QVector<TreeRun> &runs : m_sunTreeRuns)
        runs.clear();
    auto add = [](QVector<TreeRun> &runs, const TreeBlock &block, quint8 shapes, double nearM = 0.0) {
        if (!runs.isEmpty()) {
            TreeRun &last = runs.last();
            if (last.kind == block.kind && last.shapes == shapes && last.first + last.count == block.first) {
                last.count += block.count;
                last.nearM = std::min(last.nearM, static_cast<float>(nearM));
                return;
            }
        }
        runs.append({block.kind, block.first, block.count, shapes, static_cast<float>(nearM)});
    };
    const QPointF origin = frame.originMap;
    const QPointF eye = frame.eyeMap;
    auto pick = [&](const TreeBlock &block, bool whole) {
        const double nearEast = std::clamp(eye.x(), static_cast<double>(block.minEastM), static_cast<double>(block.maxEastM));
        const double nearNorth = std::clamp(eye.y(), static_cast<double>(block.minNorthM), static_cast<double>(block.maxNorthM));
        const double nearM = std::hypot(nearEast - eye.x(), nearNorth - eye.y());
        if (nearM > m_budget.treeRangeM)
            return true;
        // Near by a whole block is mostly out of a pass that shows some of it.
        constexpr double kCellsWithinM = 250.0;
        if (whole && block.cellCount > 1 && nearM < kCellsWithinM)
            return false;
        const double farM = std::hypot(std::max(std::abs(block.minEastM - eye.x()), std::abs(block.maxEastM - eye.x())),
                                       std::max(std::abs(block.minNorthM - eye.y()), std::abs(block.maxNorthM - eye.y())));
        auto up = [&](double groundM, double overM, double distanceM) {
            return static_cast<float>((groundM - frame.originElevationM) * kElevationScale + overM
                                      - distanceM * distanceM / (2.0 * kEarthRadiusM));
        };
        const float crownM = 0.6f * block.tallestM;
        const QVector3D low(static_cast<float>(block.minEastM - origin.x()) - crownM, up(block.lowM, -1.0, farM),
                            static_cast<float>(-(block.maxNorthM - origin.y())) - crownM);
        const QVector3D high(static_cast<float>(block.maxEastM - origin.x()) + crownM, up(block.highM, 1.2 * block.tallestM, nearM),
                             static_cast<float>(-(block.minNorthM - origin.y())) + crownM);
        // The shader picks a tree's shape by its distance from the eye in
        // every pass, so every pass needs only the ones a block's trees show.
        const bool keepsFar = block.kind == kPalm;
        auto shapesShown = [&](double detailM, double distantM) {
            quint8 shapes = 0;
            if (nearM < detailM)
                shapes |= NearShape;
            if (farM >= detailM && (nearM < distantM || keepsFar))
                shapes |= FarShape;
            if (farM >= distantM && nearM < GpuShapes::kHorizonTreeM && !keepsFar)
                shapes |= DistantShape;
            if (farM >= GpuShapes::kHorizonTreeM && !keepsFar)
                shapes |= HorizonShape;
            return shapes;
        };
        const quint8 shape = shapesShown(m_budget.detailTreeM, m_budget.distantTreeM);
        // Where the detail changes across a block, each of its trees would be sent in both shapes.
        if (whole && block.cellCount > 1 && (shape & (shape - 1)) != 0)
            return false;
        const quint8 plainShape = shapesShown(0.0, m_budget.distantTreeM);
        const quint8 simplestShape = shapesShown(0.0, 0.0);
        // Each cascade lights only what is past the one before (shadow.glsl blends
        // them over its last tenth): a shadow that ends nearer is not in it.
        constexpr double kDownhillM = 40.0;   // how far below the tree its shadow may land
        const double shadowEndsM = sunHeight > 0.0f ? farM + crownM + (1.2 * block.tallestM + kDownhillM) / sunHeight
                                                    : std::numeric_limits<double>::max();
        for (std::size_t cascade = 0; cascade < sunSides.size(); ++cascade) {
            if (!sunDue.at(cascade) || (cascade > 0 && shadowEndsM < 0.9 * kCascadeFarM.at(cascade - 1)))
                continue;
            if ((cascade + 1 < kSunCascades || nearM < kFarCasterM) && nearM < m_budget.treeShadowM && sunSides.at(cascade).sees(low, high))
                add(m_sunTreeRuns.at(cascade), block, sunHeight <= 0.0f ? shape
                        : cascade == 0 ? shapesShown(kDetailCasterM, m_budget.distantTreeM)
                        : cascade >= kSimplestTreeCascade ? simplestShape
                        : cascade >= kPlainTreeCascade    ? plainShape
                                                          : shape);
        }
        if (sides.sees(low, high)) {
            add(m_viewTreeRuns, block, shape, nearM);
            constexpr double kInkM = 90.0;   // treeoutline.vert
            if (nearM < kInkM)
                add(m_inkTreeRuns, block, NearShape);
            constexpr double kContactShadowM = 180.0;   // treeshadow.vert
            if (nearM < kContactShadowM)
                add(m_contactTreeRuns, block, NearShape);
            constexpr double kShaftTreeM = 1000.0;        // past it a pixel or two of the shafts' mask
            constexpr double kShaftDistantM = 150.0;      // treeshaft.vert
            if (m_budget.sunShafts && nearM < kShaftTreeM)
                add(m_shaftTreeRuns, block, shapesShown(0.0, kShaftDistantM));
            // Reflected only near, half size and blurred: further off a tree's
            // reflection is a few smeared pixels, and the woods' instances cost
            // the pass 3 ms a frame in Central Park.
            constexpr double kMirrorTreeM = 250.0;
            if (nearM < kMirrorTreeM)
                add(m_mirrorTreeRuns, block, FarShape);
        }
        return true;
    };
    for (const TreeBlock &block : std::as_const(m_treeBlocks))
        if (!pick(block, true))
            for (quint32 cell = 0; cell < block.cellCount; ++cell)
                pick(m_treeCells.at(block.firstCell + cell), false);
    // The nearest first: in the woods they hide most of those behind, which then cost no shading.
    std::sort(m_viewTreeRuns.begin(), m_viewTreeRuns.end(), [](const TreeRun &a, const TreeRun &b) { return a.nearM < b.nearM; });
}

void CourseGpuView::drawRock(QRhiCommandBuffer *commands, const RaceView::GpuFrame &frame, const QMatrix4x4 &viewProjection, double reachM) const
{
    const QRhiCommandBuffer::VertexInput rock(m_rockVertices.get(), 0);
    commands->setVertexInput(0, 1, &rock);
    const ViewSides sides(viewProjection);
    const QPointF eye = frame.eyeMap;
    quint32 first = 0, count = 0;
    for (const RockFaces::Chunk &chunk : m_view->gpuRock().chunks()) {
        const double nearM = std::hypot(std::clamp(eye.x(), static_cast<double>(chunk.low.x()), static_cast<double>(chunk.high.x())) - eye.x(),
                                        std::clamp(eye.y(), static_cast<double>(chunk.low.y()), static_cast<double>(chunk.high.y())) - eye.y());
        auto up = [&](float elevationM, double curveM) { return static_cast<float>((elevationM - frame.originElevationM) * kElevationScale - curveM); };
        const double curveM = (nearM + 100.0) * (nearM + 100.0) / (2.0 * kEarthRadiusM);
        const QVector3D low(static_cast<float>(chunk.low.x() - frame.originMap.x()), up(chunk.low.z(), curveM), static_cast<float>(-(chunk.high.y() - frame.originMap.y())));
        const QVector3D high(static_cast<float>(chunk.high.x() - frame.originMap.x()), up(chunk.high.z(), 0.0), static_cast<float>(-(chunk.low.y() - frame.originMap.y())));
        if (nearM > reachM || !sides.sees(low, high))
            continue;
        if (count > 0 && first + count != chunk.first) {
            commands->draw(count, 1, first);
            count = 0;
        }
        if (count == 0)
            first = chunk.first;
        count += chunk.count;
    }
    if (count > 0)
        commands->draw(count, 1, first);
}

QVector<QPair<quint32, quint32>> CourseGpuView::pickBuildings(const RaceView::GpuFrame &frame,
                                                               const QMatrix4x4 &viewProjection, int cascade,
                                                               float sunHeight) const
{
    constexpr double kNearerFirstM = 100.0;
    const ViewSides sides(viewProjection);
    const QPointF origin = frame.originMap;
    const QPointF eye = frame.eyeMap;
    struct Seen {
        int step;
        quint32 first, count;
    };
    QVector<Seen> ranges;
    for (const BuildingBlock &block : m_buildingBlocks) {
        const double nearEast = std::clamp(eye.x(), static_cast<double>(block.minEastM), static_cast<double>(block.maxEastM));
        const double nearNorth = std::clamp(eye.y(), static_cast<double>(block.minNorthM), static_cast<double>(block.maxNorthM));
        const double nearM = std::hypot(nearEast - eye.x(), nearNorth - eye.y());
        const double farM = std::hypot(std::max(std::abs(block.minEastM - eye.x()), std::abs(block.maxEastM - eye.x())),
                                       std::max(std::abs(block.minNorthM - eye.y()), std::abs(block.maxNorthM - eye.y())));
        // As pickTrees(): a cascade lights only what is past the one before
        // (shadow.glsl blends them over its last tenth), so a block whose
        // shadow ends nearer casts nothing in it. In a town the far cascade
        // drew every house again, six times the view's buildings.
        if (cascade > 0 && sunHeight > 0.0f) {
            constexpr double kDownhillM = 40.0;   // how far below the house its shadow may land
            const double shadowEndsM = farM + (block.tallestM + kDownhillM) / sunHeight;
            if (shadowEndsM < 0.9 * kCascadeFarM.at(static_cast<std::size_t>(cascade - 1)))
                continue;
        }
        // As building.vert lifts a wall: from a metre under its base.
        auto up = [&](double baseM, double overM, double distanceM) {
            return static_cast<float>((baseM - frame.originElevationM) * kElevationScale + overM
                                      - distanceM * distanceM / (2.0 * kEarthRadiusM));
        };
        const QVector3D low(static_cast<float>(block.minEastM - origin.x()), up(block.minBaseM, -1.0, farM),
                            static_cast<float>(-(block.maxNorthM - origin.y())));
        const QVector3D high(static_cast<float>(block.maxEastM - origin.x()), up(block.maxBaseM, block.tallestM, nearM),
                             static_cast<float>(-(block.minNorthM - origin.y())));
        if (sides.sees(low, high))
            ranges.append({cascade < 0 ? static_cast<int>(nearM / kNearerFirstM) : 0, block.firstIndex, block.indexCount});
    }
    // In the view the nearest first, in broad steps: they hide the ones behind,
    // whose windows and tiles are then never painted.
    if (cascade < 0)
        std::stable_sort(ranges.begin(), ranges.end(), [](const Seen &a, const Seen &b) { return a.step < b.step; });
    QVector<QPair<quint32, quint32>> merged;
    for (const Seen &range : std::as_const(ranges)) {
        if (!merged.isEmpty() && merged.last().first + merged.last().second == range.first)
            merged.last().second += range.count;
        else
            merged.append({range.first, range.count});
    }
    return merged;
}

// Open water within a kilometre of the eye and not behind it: then the
// mirror is drawn for it to reflect.
bool CourseGpuView::waterInView(const RaceView::GpuFrame &frame, const QMatrix4x4 &viewProjection) const
{
    if (m_waterCells.isEmpty())
        return false;
    constexpr int kReachCells = 10;
    const ViewSides sides(viewProjection);
    const QPointF eye = frame.eyeMap;
    const QPointF origin = frame.originMap;
    // As terrain.vert lifts the ground; its drop with the Earth's curve is under 20 cm this near.
    constexpr float kCurveDropM = 0.2f;
    auto up = [&](double elevationM) { return static_cast<float>((elevationM - frame.originElevationM) * kElevationScale); };
    const auto eyeEast = static_cast<qint64>(std::floor(eye.x() / kWaterCellM));
    const auto eyeNorth = static_cast<qint64>(std::floor(eye.y() / kWaterCellM));
    for (qint64 east = eyeEast - kReachCells; east <= eyeEast + kReachCells; ++east)
        for (qint64 north = eyeNorth - kReachCells; north <= eyeNorth + kReachCells; ++north) {
            const auto water = m_waterCells.constFind(east * kWaterCellsAcross + north);
            if (water == m_waterCells.constEnd())
                continue;
            const QVector3D low(static_cast<float>(water->minEastM - origin.x()), up(water->minElevationM) - kCurveDropM,
                                static_cast<float>(origin.y() - water->maxNorthM));
            const QVector3D high(static_cast<float>(water->maxEastM - origin.x()), up(water->maxElevationM),
                                 static_cast<float>(origin.y() - water->minNorthM));
            if (sides.sees(low, high))
                return true;
        }
    return false;
}

QVector<QPair<quint32, quint32>> CourseGpuView::visibleTerrain(const RaceView::GpuFrame &frame,
                                                               const QMatrix4x4 &viewProjection) const
{
    // Full detail within 1.5 km, half to 4 km, a quarter beyond: a 20 m
    // cell is then under a few pixels, and the haze is setting in.
    constexpr double kHalfDetailM = 1500.0;
    constexpr double kQuarterDetailM = 4000.0;
    const ViewSides sides(viewProjection);
    const QPointF origin = frame.originMap;
    const QPointF eye = frame.eyeMap;
    struct Seen {
        double nearM;
        quint32 first;
        quint32 count;
    };
    QVector<Seen> seen;
    seen.reserve(m_terrainTiles.size());
    for (const CourseTerrainMesh::Tile &tile : m_terrainTiles) {
        const double nearEast = std::clamp(eye.x(), static_cast<double>(tile.minEastM), static_cast<double>(tile.maxEastM));
        const double nearNorth = std::clamp(eye.y(), static_cast<double>(tile.minNorthM), static_cast<double>(tile.maxNorthM));
        const double nearM = std::hypot(nearEast - eye.x(), nearNorth - eye.y());
        const double farM = std::hypot(std::max(std::abs(tile.minEastM - eye.x()), std::abs(tile.maxEastM - eye.x())),
                                       std::max(std::abs(tile.minNorthM - eye.y()), std::abs(tile.maxNorthM - eye.y())));
        // As terrain.vert lifts it: scaled up, and dropping away with the Earth's curve.
        auto up = [&](double elevationM, double distanceM) {
            return static_cast<float>((elevationM - frame.originElevationM) * kElevationScale
                                      - distanceM * distanceM / (2.0 * kEarthRadiusM));
        };
        const QVector3D low(static_cast<float>(tile.minEastM - origin.x()), up(tile.minElevationM, farM),
                            static_cast<float>(-(tile.maxNorthM - origin.y())));
        const QVector3D high(static_cast<float>(tile.maxEastM - origin.x()), up(tile.maxElevationM, nearM),
                             static_cast<float>(-(tile.minNorthM - origin.y())));
        if (!sides.sees(low, high))
            continue;
        const int level = nearM < kHalfDetailM ? 0 : nearM < kQuarterDetailM ? 1 : 2;
        const auto at = static_cast<std::size_t>(level);
        if (tile.indexCount.at(at) > 0)
            seen.append({nearM, tile.firstIndex.at(at), tile.indexCount.at(at)});
    }
    // Nearest first: what a hill hides is then never painted. Tiles next to
    // each other in the index list go in one draw.
    std::sort(seen.begin(), seen.end(),
              [](const Seen &a, const Seen &b) { return a.nearM < b.nearM || (a.nearM == b.nearM && a.first < b.first); });
    QVector<QPair<quint32, quint32>> merged;
    for (const Seen &tile : std::as_const(seen)) {
        if (!merged.isEmpty() && merged.last().first + merged.last().second == tile.first)
            merged.last().second += tile.count;
        else
            merged.append({tile.first, tile.count});
    }
    return merged;
}

void CourseGpuView::render(QRhiCommandBuffer *commands)
{
    if (!m_skyPipeline && m_prepared.isValid() && m_prepared.isFinished()) {
        QElapsedTimer ready;
        ready.start();
        buildScene(m_prepared.takeResult());
        // Near nothing: the window stands still meanwhile. Seconds mean a
        // driver compiling shaders (Direct3D from source, without their bytecode).
        qInfo().noquote() << QStringLiteral("Course scene and pipelines ready in %1 ms").arg(ready.elapsed());
        m_view->setCourseLoading(false);
    }
    if (!m_skyPipeline) {   // still loading, or given up on this card
        commands->beginPass(renderTarget(), kGroundHaze, {1.0f, 0});
        commands->endPass();
        if (m_prepared.isValid())
            update();
        return;
    }
    ++m_frames;
    QElapsedTimer timer;
    timer.start();
    if (m_sceneTarget && scenePixels() != m_sceneSize) {
        m_sceneSize = scenePixels();
        m_sceneColour->setPixelSize(m_sceneSize);
        m_sceneColour->create();
        for (QRhiRenderBuffer *buffer : {m_sceneSamples.get(), m_sceneDepth.get()}) {
            buffer->setPixelSize(m_sceneSize);
            buffer->create();
        }
        m_sceneTarget->create();
        m_upscaleBindings->create();
    }
    QRhiRenderTarget *const scene = m_sceneTarget ? static_cast<QRhiRenderTarget *>(m_sceneTarget.get()) : renderTarget();
    const QSize pixels = scene->pixelSize();
    const RaceView::GpuFrame frame = m_view->gpuFrame(size());
    // The riders, signs and banners for this very camera.
    m_view->buildGpuScene(size());
    const double sceneMs = static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
    const auto riderParts = m_view->gpuRiderParts();
    qsizetype riderVertices = 0;
    for (const QVector<RaceView::GpuVertex> *part : riderParts)
        riderVertices += part->size();

    // The near plane in close only while a rider is that near the lens (a bot
    // alongside, low in the picture), else it cuts their wheels away; out at
    // a metre otherwise, for the depth's precision far off.
    float nearM = std::min(kNearM, static_cast<float>(frame.nearestM));
    // The depth is minus the view's third row on the point (the view is rigid, w stays 1).
    const float depthX = -frame.view(2, 0);
    const float depthY = -frame.view(2, 1);
    const float depthZ = -frame.view(2, 2);
    const float depthW = -frame.view(2, 3);
    // From your own eyes the nearest thing is known: your hands. (The saddle, nearer, is out of sight.)
    for (const QVector<RaceView::GpuVertex> *part : riderParts) {
        if (frame.firstPerson)
            break;
        for (const RaceView::GpuVertex &vertex : *part) {
            const float depthM = depthX * vertex.x + depthY * vertex.y + depthZ * vertex.z + depthW;
            nearM = std::min(nearM, depthM > 0.0f ? depthM : kNearM);
        }
    }
    nearM = std::clamp(nearM * 0.8f, kNearestM, kNearM);
    QMatrix4x4 projection = m_rhi->clipSpaceCorrMatrix();
    projection.perspective(static_cast<float>(frame.fovDeg), static_cast<float>(pixels.width()) / static_cast<float>(std::max(1, pixels.height())),
                           nearM, kFarM);
    QMatrix4x4 screen = m_rhi->clipSpaceCorrMatrix();
    screen.ortho(0.0f, 1.0f, 1.0f, 0.0f, -1.0f, 1.0f);

    FrameUniforms uniforms{};
    uniforms.viewProjection = columns(projection * frame.view);
    uniforms.screen = columns(screen);
    uniforms.originEye = {static_cast<float>(frame.originMap.x()), static_cast<float>(frame.originMap.y()),
                          static_cast<float>(frame.eyeMap.x()), static_cast<float>(frame.eyeMap.y())};
    // Thicker on a grey or rainy day, thickest in the morning mist.
    const float hazeM = kHazeM * (1.0f - 0.3f * frame.weather.w() - 0.35f * frame.weather.y()) * (1.0f - 0.6f * frame.weather.z());
    uniforms.params = {static_cast<float>(frame.originElevationM), kElevationScale, kEarthRadiusM, hazeM};
    // The haze takes on the sky's colour at its horizon, a little of it; the mist is paler.
    const float pale = 0.5f * frame.weather.z();
    const QColor haze = QColor::fromRgbF((0.55f * kGroundHaze.redF() + 0.45f * frame.skyHorizon.redF()) * (1.0f - pale) + 0.9f * pale,
                                         (0.55f * kGroundHaze.greenF() + 0.45f * frame.skyHorizon.greenF()) * (1.0f - pale) + 0.92f * pale,
                                         (0.55f * kGroundHaze.blueF() + 0.45f * frame.skyHorizon.blueF()) * (1.0f - pale) + 0.95f * pale);
    uniforms.hazeColour = rgb(haze);
    uniforms.weather = {frame.weather.x(), frame.weather.y(), frame.weather.z(), frame.weather.w()};
    // A projected y to a texture's v (the backends disagree on which way is up).
    const float mirrorFlip = m_rhi->isYUpInNDC() == m_rhi->isYUpInFramebuffer() ? 1.0f : -1.0f;
    const bool mirrorOn = frame.weather.x() > 0.0f || waterInView(frame, projection * frame.view);
    uniforms.mirror = {mirrorOn ? 1.0f : 0.0f, nearM, kFarM, mirrorFlip};
    const QVector3D eyeWorld = frame.view.inverted().map(QVector3D());
    uniforms.eyeWorld = {eyeWorld.x(), eyeWorld.y(), eyeWorld.z(), 0.0f};
    const WorldOrigin origin{frame.originMap, frame.originElevationM};
    // This frame's world to that of a frame gone by.
    auto toWorldOf = [&origin](const WorldOrigin &then) {
        QMatrix4x4 moved;
        moved.translate(static_cast<float>(origin.map.x() - then.map.x()),
                        static_cast<float>((origin.elevationM - then.elevationM) * kElevationScale),
                        static_cast<float>(then.map.y() - origin.map.y()));
        return moved;
    };
    uniforms.skyTop = rgb(frame.skyTop);
    uniforms.skyHorizon = rgb(frame.skyHorizon);
    uniforms.skyBand = {static_cast<float>(frame.horizonShare), static_cast<float>(m_budget.renderScale), 0.0f, 0.0f};
    // The camera's right, level: rows of the view matrix are its axes in the world.
    QVector3D right(frame.view(0, 0), 0.0f, frame.view(0, 2));
    right.normalize();
    uniforms.cameraRight = {right.x(), right.y(), right.z(), m_budget.treeRangeM};
    const int heightPx = pixels.height();
    const float pixelM = heightPx > 0 ? 2.0f * std::tan(qDegreesToRadians(static_cast<float>(frame.fovDeg)) / 2.0f) / static_cast<float>(heightPx) : 0.0f;
    uniforms.props = {kPropRangeM, pixelM, m_budget.detailTreeM, m_budget.distantTreeM};
    uniforms.tint = rgb(frame.tint);
    QVector3D up(frame.view(1, 0), frame.view(1, 1), frame.view(1, 2));
    QVector3D forward(-frame.view(2, 0), -frame.view(2, 1), -frame.view(2, 2));
    up.normalize();
    forward.normalize();
    uniforms.cameraUp = {up.x(), up.y(), up.z(), std::tan(qDegreesToRadians(static_cast<float>(frame.fovDeg)) / 2.0f)};
    // Reflected in open water, far off and stirred, the picture of a frame ago
    // will do, traced from where it was drawn; a wet road and a rowing basin have you in them, close by.
    const QSize mirrorSize(std::max(16, pixels.width() / m_budget.mirrorDivisor), std::max(16, pixels.height() / m_budget.mirrorDivisor));
    constexpr float kMirrorMovedM = 3.0f;
    constexpr float kMirrorTurned = 0.9995f;   // the cosine of 1.8 degrees
    bool mirrorDue = false;
    if (mirrorOn) {
        const QMatrix4x4 toThen = toWorldOf(m_drawnMirror.origin);
        mirrorDue = !m_drawnMirror.drawn || frame.weather.x() > 0.0f || m_view->race()->course().onWater() || m_frames % 2 == 1 || mirrorSize != m_mirrorSize
            || (toThen.map(eyeWorld) - m_drawnMirror.eye).length() > kMirrorMovedM
            || QVector3D::dotProduct(forward, m_drawnMirror.forward) < kMirrorTurned;
        if (mirrorDue)
            m_drawnMirror = {true, projection * frame.view, origin, eyeWorld, forward, nearM};
        const QMatrix4x4 toDrawn = toWorldOf(m_drawnMirror.origin);
        const QVector3D eyeThen = toDrawn.inverted().map(m_drawnMirror.eye);
        uniforms.mirrorView = columns(m_drawnMirror.viewProjection * toDrawn);
        uniforms.mirrorEye = {eyeThen.x(), eyeThen.y(), eyeThen.z(), 0.0f};
        uniforms.mirrorForward = {m_drawnMirror.forward.x(), m_drawnMirror.forward.y(), m_drawnMirror.forward.z(), 0.0f};
        uniforms.mirror[1] = m_drawnMirror.nearM;
    } else {
        m_drawnMirror.drawn = false;
    }
    uniforms.cameraForward = {forward.x(), forward.y(), forward.z(),
                              static_cast<float>(pixels.width()) / static_cast<float>(std::max(1, pixels.height()))};
    uniforms.sun = {frame.toSun.x(), frame.toSun.y(), frame.toSun.z(), frame.sunUp ? 1.0f : 0.0f};
    uniforms.toonSun = {frame.toonSun.x(), frame.toonSun.y(), frame.toonSun.z(), 0.0f};
    uniforms.sunColour = rgb(frame.sunColour);
    uniforms.grade = {static_cast<float>(frame.golden), static_cast<float>(frame.night), 0.0f, 0.0f};
    // After dark, the lamps nearest the eye light the ground and glint in the wet.
    uniforms.lamps = {};
    if (frame.night > 0.01 && !m_lamps.isEmpty()) {
        QVector<std::pair<float, int>> nearest;
        nearest.reserve(m_lamps.size());
        for (int index = 0; index < m_lamps.size(); ++index) {
            const float east = m_lamps.at(index).eastM - static_cast<float>(frame.eyeMap.x());
            const float north = m_lamps.at(index).northM - static_cast<float>(frame.eyeMap.y());
            nearest.append({east * east + north * north, index});
        }
        const auto shown = std::min<qsizetype>(nearest.size(), static_cast<qsizetype>(uniforms.lamps.size()));
        std::partial_sort(nearest.begin(), nearest.begin() + shown, nearest.end());
        for (qsizetype slot = 0; slot < shown; ++slot) {
            const RaceView::GpuProp &lamp = m_lamps.at(nearest.at(slot).second);
            uniforms.lamps.at(static_cast<std::size_t>(slot)) = {lamp.eastM, lamp.northM, lamp.elevationM, static_cast<float>(frame.night)};
        }
    }
    uniforms.cloudTop = rgb(frame.cloudTop);
    uniforms.cloudUnder = rgb(frame.cloudUnder);
    uniforms.roadside = m_roadside;
    // A steady breeze from the west-south-west, by the wall clock: the grass moves while you stand still too.
    const QVector2D windWay(static_cast<float>(RaceView::kWindEast), static_cast<float>(-RaceView::kWindNorth));
    uniforms.birds = m_birds;
    // Each bird square's highest ground, for its flock to wheel over (gull.vert's squares).
    if (const RaceScenery::Surroundings *birdLand = m_view->race()->course().surroundings()) {
        constexpr double kBirdSquareM = 90.0;
        const double firstEast = std::floor(frame.eyeMap.x() / kBirdSquareM) - 1.0;
        const double firstNorth = std::floor(frame.eyeMap.y() / kBirdSquareM) - 1.0;
        for (int flock = 0; flock < 9; ++flock) {
            const int column = flock % 3;
            const int row = flock / 3;
            const QPointF corner((firstEast + column) * kBirdSquareM, (firstNorth + row) * kBirdSquareM);
            double highestM = -1e9;
            for (int across = 0; across <= 4; ++across)
                for (int up = 0; up <= 4; ++up)
                    highestM = std::max(highestM, birdLand->heightAt(corner + QPointF(across, up) * (kBirdSquareM / 4.0)));
            uniforms.birdGround.at(static_cast<std::size_t>(flock)) = static_cast<float>(highestM);
        }
    } else {
        uniforms.birdGround.fill(static_cast<float>(frame.originElevationM));
    }
    if (const RaceScenery::Surroundings *land = m_view->race()->course().surroundings())
        uniforms.birds[3] = land->underSnow() ? 1.0f : 0.0f;
    uniforms.birds[2] = frame.view.inverted().map(QVector3D()).y();   // the eye's height, for the sun shafts
    uniforms.wind = {static_cast<float>(std::fmod(m_view->sceneSec(), 3600.0)), windWay.x(), windWay.y(),
                     static_cast<float>(frame.windStrength)};
    for (std::size_t cloud = 0; cloud < uniforms.clouds.size(); ++cloud) {
        const QVector4D &box = frame.clouds.at(cloud);
        uniforms.clouds.at(cloud) = {box.x(), box.y(), box.z(), box.w()};
    }
    for (std::size_t puff = 0; puff < uniforms.puffs.size(); ++puff) {
        const QVector4D &ellipse = frame.puffs.at(puff);
        uniforms.puffs.at(puff) = {ellipse.x(), ellipse.y(), ellipse.z(), ellipse.w()};
    }

    // The sun's shadow cascades: each the smallest sphere round its slice of
    // the view, seen from the sun as an upright square of the atlas, moved
    // only in whole texels so its edges never crawl.
    const QVector3D level(0.0f, 1.0f, 0.0f);
    const float lowest = std::sin(qDegreesToRadians(kLowestShadowSunDeg));
    QVector3D toSun = frame.toSun.normalized();
    const bool sunShadows = frame.sunUp && frame.sunShadowShare > 0.0;
    if (sunShadows && toSun.y() < lowest) {
        const QVector3D flat = QVector3D(toSun.x(), 0.0f, toSun.z()).normalized();
        toSun = flat * std::sqrt(1.0f - lowest * lowest) + level * lowest;
    }
    std::array<FrameUniforms, kSunCascades> sunUniforms{};
    std::array<QMatrix4x4, kSunCascades> sunViewProjections;
    std::array<bool, kSunCascades> sunDue{};
    if (!sunShadows)
        m_drawnCascades = {};
    if (sunShadows) {
        const QVector3D eye = frame.view.inverted().map(QVector3D());
        const QVector3D look = forward.normalized();
        // How far a corner of the view stands off its middle, a metre ahead.
        const float tanHalfHeight = 1.0f / std::abs(projection(1, 1));
        const float aspect = std::abs(projection(1, 1) / projection(0, 0));
        const float spread = tanHalfHeight * std::sqrt(1.0f + aspect * aspect);
        const float spreadSquared = spread * spread;
        // Clip space to the map's picture (0..1, as the API lays out a texture) and depth (0..1).
        const bool flipped = m_rhi->isYUpInNDC() && !m_rhi->isYUpInFramebuffer();
        const bool zeroToOne = m_rhi->isClipDepthZeroToOne();
        const QMatrix4x4 toPicture(0.5f, 0.0f, 0.0f, 0.5f,
                                   0.0f, flipped ? -0.5f : 0.5f, 0.0f, 0.5f,
                                   0.0f, 0.0f, zeroToOne ? 1.0f : 0.5f, zeroToOne ? 0.0f : 0.5f,
                                   0.0f, 0.0f, 0.0f, 1.0f);
        // Against acne: a texel and a half of ground slope towards the sun, and a little more.
        const float slope = std::sqrt(1.0f - toSun.y() * toSun.y()) / toSun.y();
        float nearM = 0.5f;
        for (std::size_t cascade = 0; cascade < kSunCascades; ++cascade) {
            const float farM = kCascadeFarM.at(cascade);
            const float middleM = std::min(farM, 0.5f * (farM + nearM) * (1.0f + spreadSquared));
            // In whole steps, so the texels keep their size while the view widens with speed.
            const float radiusStepM = 0.02f * farM;
            const float radiusM = radiusStepM * std::ceil(std::max(std::hypot(farM - middleM, farM * spread), std::hypot(middleM - nearM, nearM * spread)) / radiusStepM);
            nearM = farM;
            const float depthM = std::max(kCascadeDepthM, radiusM + kCascadeDepthM);
            const QVector3D middle = eye + look * middleM;
            QMatrix4x4 sunView;
            sunView.lookAt(middle + toSun * depthM, middle, std::abs(toSun.y()) > 0.99f ? QVector3D(0, 0, -1) : level);
            const float texelM = 2.0f * radiusM / static_cast<float>(m_budget.shadowMapPx);
            // Where its middle stands on the map, which stays put: the world's own origin rides along with you.
            constexpr double kAnchorM = 1024.0;
            const double eastM = std::fmod(origin.map.x(), kAnchorM) + static_cast<double>(middle.x());
            const double upM = origin.elevationM * kElevationScale + static_cast<double>(middle.y());
            const double southM = static_cast<double>(middle.z()) - std::fmod(origin.map.y(), kAnchorM);
            auto offTexel = [&](int row) {
                const double at = static_cast<double>(sunView(row, 0)) * eastM + static_cast<double>(sunView(row, 1)) * upM + static_cast<double>(sunView(row, 2)) * southM;
                const auto texel = static_cast<double>(texelM);
                return static_cast<float>(at - std::round(at / texel) * texel);
            };
            QMatrix4x4 snapped;
            snapped.translate(offTexel(0), offTexel(1), 0.0f);
            sunView = snapped * sunView;
            QMatrix4x4 sunProjection = m_rhi->clipSpaceCorrMatrix();
            sunProjection.ortho(-radiusM, radiusM, -radiusM, radiusM, 1.0f, 2.0f * depthM);
            const QMatrix4x4 sunViewProjection = sunProjection * sunView;
            sunViewProjections.at(cascade) = sunViewProjection;
            // Its square of the atlas: columns left to right, rows from the
            // viewport's bottom, which is the texture's top where y runs down.
            const auto column = static_cast<float>(cascade % 2);
            const auto row = static_cast<float>(cascade >= 2 ? 1 : 0);
            const QMatrix4x4 toSquare(0.5f, 0.0f, 0.0f, 0.5f * column,
                                      0.0f, 0.5f, 0.0f, m_rhi->isYUpInFramebuffer() ? 0.5f * row : 0.5f * (1.0f - row),
                                      0.0f, 0.0f, 1.0f, 0.0f,
                                      0.0f, 0.0f, 0.0f, 1.0f);
            const float depthRangeM = 2.0f * depthM - 1.0f;
            // Past 75 m a shadow moves less than a texel between two frames: those
            // squares are drawn every other one, unless the view turned away from what they hold.
            DrawnCascade &drawn = m_drawnCascades.at(cascade);
            const float offM = (toWorldOf(drawn.origin).map(middle) - drawn.middle).length() + std::abs(radiusM - drawn.radiusM);
            sunDue.at(cascade) = cascade < kFirstSharedCascade || !drawn.drawn || m_frames % 2 == 0 || offM > 0.01f * radiusM
                || QVector3D::dotProduct(toSun, drawn.toSun) < 0.999999f;
            if (sunDue.at(cascade))
                drawn = {true, toSquare * toPicture * sunViewProjection, origin, middle, toSun, radiusM,
                         (0.03f + 1.5f * texelM * slope) / depthRangeM, 1.0f / depthRangeM};
            uniforms.sunShadow.at(cascade) = columns(drawn.toAtlas * toWorldOf(drawn.origin));
            uniforms.cascadeFar.at(cascade) = farM;
            uniforms.cascadeBias.at(cascade) = drawn.bias;
            uniforms.cascadeDepth.at(cascade) = drawn.depth;
        }
        uniforms.shadow = {static_cast<float>(frame.sunShadowShare), 0.5f / static_cast<float>(m_budget.shadowMapPx), 0.0f, 0.0f};
        for (std::size_t cascade = 0; cascade < kSunCascades; ++cascade) {
            FrameUniforms &fromSun = sunUniforms.at(cascade);
            fromSun = uniforms;
            fromSun.viewProjection = columns(sunViewProjections.at(cascade));
            fromSun.shadow[2] = 1.0f;
            fromSun.shadow[3] = m_rhi->isClipDepthZeroToOne() ? 0.0f : -1.0f;   // the near side's depth
            // Posts and lamps further off than the cascade reaches fold away.
            fromSun.props[2] = cascade >= kPlainTreeCascade ? 0.0f : static_cast<float>(kDetailCasterM);
            if (cascade >= kSimplestTreeCascade)
                fromSun.props[3] = 0.0f;
            fromSun.props[0] = std::min(kPropRangeM, 1.2f * kCascadeFarM.at(cascade) + 40.0f);
        }
    }
    // With no sun to cast them, the nearest lamps' shadows: each looking
    // straight down from its glass into one square of the sun's atlas
    // (lampPools() darkens its light past what stands in the way).
    int lampShadows = 0;
    if (!sunShadows && frame.night > 0.2)
        while (lampShadows < kSunCascades && uniforms.lamps.at(static_cast<std::size_t>(lampShadows))[3] > 0.0f)
            ++lampShadows;
    if (lampShadows > 0) {
        const bool zeroToOne = m_rhi->isClipDepthZeroToOne();
        const QMatrix4x4 toPicture(0.5f, 0.0f, 0.0f, 0.5f,
                                   0.0f, m_rhi->isYUpInNDC() && !m_rhi->isYUpInFramebuffer() ? -0.5f : 0.5f, 0.0f, 0.5f,
                                   0.0f, 0.0f, zeroToOne ? 1.0f : 0.5f, zeroToOne ? 0.0f : 0.5f,
                                   0.0f, 0.0f, 0.0f, 1.0f);
        for (int slot = 0; slot < lampShadows; ++slot) {
            const auto at = static_cast<std::size_t>(slot);
            sunDue.at(at) = true;
            const std::array<float, 4> &lamp = uniforms.lamps.at(at);
            const float east = lamp[0] - static_cast<float>(frame.eyeMap.x());
            const float north = lamp[1] - static_cast<float>(frame.eyeMap.y());
            const float up = (lamp[2] - static_cast<float>(frame.originElevationM)) * kElevationScale
                             - (east * east + north * north) / (2.0f * kEarthRadiusM) + kLampHeadM;
            const QVector3D glass(lamp[0] - static_cast<float>(frame.originMap.x()), up,
                                  -(lamp[1] - static_cast<float>(frame.originMap.y())));
            QMatrix4x4 lampView;
            lampView.lookAt(glass, glass - level, QVector3D(0.0f, 0.0f, -1.0f));
            QMatrix4x4 lampProjection = m_rhi->clipSpaceCorrMatrix();
            // From past the lamp's own housing (its plate under the glass is
            // 0.35 m down), or that cast a square shadow round the post.
            constexpr float kPastHousingM = 0.5f;
            lampProjection.perspective(2.0f * kLampShadowHalfDeg, 1.0f, kPastHousingM, 40.0f);
            sunViewProjections.at(at) = lampProjection * lampView;
            const auto column = static_cast<float>(slot % 2);
            const auto row = static_cast<float>(slot >= 2 ? 1 : 0);
            const QMatrix4x4 toSquare(0.5f, 0.0f, 0.0f, 0.5f * column,
                                      0.0f, 0.5f, 0.0f, m_rhi->isYUpInFramebuffer() ? 0.5f * row : 0.5f * (1.0f - row),
                                      0.0f, 0.0f, 1.0f, 0.0f,
                                      0.0f, 0.0f, 0.0f, 1.0f);
            uniforms.sunShadow.at(at) = columns(toSquare * toPicture * sunViewProjections.at(at));
        }
        uniforms.shadow = {0.0f, 0.5f / static_cast<float>(m_budget.shadowMapPx), 0.0f, static_cast<float>(lampShadows)};
        for (std::size_t slot = 0; slot < static_cast<std::size_t>(lampShadows); ++slot) {
            FrameUniforms &fromLamp = sunUniforms.at(slot);
            fromLamp = uniforms;
            fromLamp.viewProjection = columns(sunViewProjections.at(slot));
            fromLamp.shadow[2] = 1.0f;
            fromLamp.shadow[3] = m_rhi->isClipDepthZeroToOne() ? 0.0f : -1.0f;
            fromLamp.props[0] = 80.0f;
        }
    }
    const int shadowMaps = sunShadows ? kSunCascades : lampShadows;

    QRhiResourceUpdateBatch *updates = m_pendingUploads ? m_pendingUploads : m_rhi->nextResourceUpdateBatch();
    const int partyKind = m_view->trailPartyKind();
    const TreeKindDraw &parties = m_propKinds.at(partyKind);
    if (parties.instanceCount > 0 && std::any_of(m_nearPropCells.cbegin(), m_nearPropCells.cend(), [&](qsizetype at) { return m_propCells.at(at).kind == partyKind; })) {
        const QVector<RaceView::GpuProp> now = m_view->trailPartiesNow();
        if (now.size() == static_cast<qsizetype>(parties.instanceCount)) {
            constexpr auto kBytes = static_cast<quint32>(sizeof(RaceView::GpuProp));
            updates->uploadStaticBuffer(m_propInstances.get(), parties.firstInstance * kBytes, parties.instanceCount * kBytes, now.constData());
        }
    }
    uploadOverlay(updates);
    m_pendingUploads = nullptr;
    pickTrees(frame, projection * frame.view, sunViewProjections, sunDue, sunShadows ? toSun.y() : 0.0f);
    const bool anyTrees = m_treeInstances != nullptr;
    // Each run of picked trees with its shapes. Every tree is a closed shape,
    // its back never drawn, but the palm's fronds are single sheets: with
    // \a palms given, those are drawn both sides.
    auto drawTrees = [&](QRhiCommandBuffer *on, const QVector<TreeRun> &runs, QRhiGraphicsPipeline *closed = nullptr,
                         QRhiGraphicsPipeline *palms = nullptr, QRhiShaderResourceBindings *bindings = nullptr,
                         QRhiShaderResourceBindings *palmBindings = nullptr) {
        const QRhiGraphicsPipeline *used = nullptr;
        for (const TreeRun &run : runs) {
            const quint8 wanted = run.shapes;
            if (wanted == 0)
                continue;
            QRhiGraphicsPipeline *const wantedPipeline = run.kind == kPalm ? palms : closed;
            if (wantedPipeline != used) {
                on->setGraphicsPipeline(wantedPipeline);
                on->setShaderResources(run.kind == kPalm ? palmBindings : bindings);
                used = wantedPipeline;
            }
            const TreeShapes &shapes = m_treeShapeRanges.at(run.kind);
            const quint32 firstIndex = (wanted & NearShape) ? shapes.nearFirst : (wanted & FarShape) ? shapes.farFirst
                : (wanted & DistantShape) ? shapes.distantFirst : shapes.horizonFirst;
            const quint32 endIndex = (wanted & HorizonShape) ? shapes.horizonFirst + shapes.horizonCount
                : (wanted & DistantShape)                     ? shapes.distantFirst + shapes.distantCount
                : (wanted & FarShape)                         ? shapes.farFirst + shapes.farCount
                                                              : shapes.nearFirst + shapes.nearCount;
            const QRhiCommandBuffer::VertexInput trees[] = {
                {m_treeShapes.get(), 0},
                {m_treeInstances.get(), run.first * static_cast<quint32>(sizeof(RaceView::GpuTree))}};
            on->setVertexInput(0, 2, trees, m_treeShapeIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
            on->drawIndexed(endIndex - firstIndex, run.count, firstIndex);
        }
    };
    updates->updateDynamicBuffer(m_frameUniforms.get(), 0, sizeof(uniforms), &uniforms);
    for (std::size_t cascade = 0; cascade < static_cast<std::size_t>(shadowMaps); ++cascade)
        updates->updateDynamicBuffer(m_sunUniforms.at(cascade).get(), 0, sizeof(FrameUniforms), &sunUniforms.at(cascade));
    const auto roadCount = static_cast<quint32>(frame.road.size());
    if (roadCount > m_roadCapacity) {
        m_roadCapacity = roadCount + roadCount / 2;
        m_roadVertices.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                              m_roadCapacity * sizeof(RaceView::GpuVertex)));
        m_roadVertices->create();
    }
    if (roadCount > 0)
        updates->updateDynamicBuffer(m_roadVertices.get(), 0, roadCount * sizeof(RaceView::GpuVertex), frame.road.constData());

    // The riders, signs and banners for this very camera.
    const auto riderCount = static_cast<quint32>(riderVertices);
    const auto shadowCount = static_cast<quint32>(m_view->gpuShadows().size());
    if (riderCount > m_riderCapacity) {
        m_riderCapacity = riderCount + riderCount / 2;
        m_riderVertices.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                               static_cast<quint32>(sizeof(RaceView::GpuVertex) * m_riderCapacity)));
        m_riderVertices->create();
    }
    quint32 riderOffset = 0;
    for (const QVector<RaceView::GpuVertex> *part : riderParts) {
        const auto bytes = static_cast<quint32>(sizeof(RaceView::GpuVertex) * part->size());
        if (bytes > 0)
            updates->updateDynamicBuffer(m_riderVertices.get(), riderOffset, bytes, part->constData());
        riderOffset += bytes;
    }
    // The panels that cast a shadow first: the sun's pass draws only those.
    QVector<float> panelCorners;
    bool facesChanged = false;
    quint32 panelCasterCount = 0;
    QVector<const RaceView::GpuPanel *> panels;
    for (const RaceView::GpuPanel &panel : m_view->gpuPanels())
        if (panel.casts)
            panels.append(&panel);
    const auto casterPanels = panels.size();
    for (const RaceView::GpuPanel &panel : m_view->gpuPanels())
        if (!panel.casts && panel.opacity >= 1.0f)
            panels.append(&panel);
    // And last those on riders you see through, drawn over them.
    const auto solidPanels = panels.size();
    quint32 solidPanelCount = 0;
    for (const RaceView::GpuPanel &panel : m_view->gpuPanels())
        if (!panel.casts && panel.opacity < 1.0f)
            panels.append(&panel);
    for (qsizetype index = 0; index < panels.size(); ++index) {
        const RaceView::GpuPanel &panel = *panels.at(index);
        if (index == casterPanels)
            panelCasterCount = static_cast<quint32>(panelCorners.size() / kPanelFloats);
        if (index == solidPanels)
            solidPanelCount = static_cast<quint32>(panelCorners.size() / kPanelFloats);
        const QRectF place = placeFace(panel, facesChanged);
        if (place.isEmpty())
            continue;
        const auto u0 = static_cast<float>(place.left() / m_faces.width());
        const auto u1 = static_cast<float>(place.right() / m_faces.width());
        const auto v0 = static_cast<float>(place.top() / m_faces.height());
        const auto v1 = static_cast<float>(place.bottom() / m_faces.height());
        const QVector3D across = panel.corners[1] - panel.corners[0];
        QVector3D front = QVector3D::crossProduct(across, panel.corners[3] - panel.corners[0]).normalized();
        // Lying on the road (painted words), it has no back: always its front.
        if (std::abs(front.y()) > 0.9f)
            front = QVector3D();
        const std::array<std::array<float, 2>, 4> uvs = {{{u0, v1}, {u1, v1}, {u1, v0}, {u0, v0}}};
        for (const int corner : {0, 1, 2, 0, 2, 3})
            panelCorners.append({panel.corners.at(corner).x(), panel.corners.at(corner).y(), panel.corners.at(corner).z(),
                                 uvs.at(corner)[0], uvs.at(corner)[1], front.x(), front.z(), panel.opacity});
    }
    if (facesChanged) {
        updates->uploadTexture(m_faceTexture.get(), m_faces);
        updates->generateMips(m_faceTexture.get());
    }
    const auto panelCount = static_cast<quint32>(panelCorners.size() / kPanelFloats);
    if (solidPanels == panels.size())
        solidPanelCount = panelCount;
    if (casterPanels == panels.size())
        panelCasterCount = panelCount;
    if (panelCount > m_panelCapacity) {
        m_panelCapacity = panelCount + panelCount / 2;
        m_panelVertices.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer,
                                               static_cast<quint32>(sizeof(float) * kPanelFloats * m_panelCapacity)));
        m_panelVertices->create();
    }
    if (panelCount > 0)
        updates->updateDynamicBuffer(m_panelVertices.get(), 0, static_cast<quint32>(sizeof(float) * kPanelFloats * panelCount),
                                     panelCorners.constData());

    // Grass along the road near you: its runs, for the sun's pass and the view.
    // Along the road further than grass.vert shows it in a straight line: on
    // a winding road a stretch 110 m on can be 60 m away, and its tufts
    // would pop up there; grass.vert fades them by their real distance.
    constexpr double kGrassBehindM = 110.0;
    constexpr double kGrassAheadM = 220.0;
    const double you = m_view->yourDistanceM();
    const QVector<QPair<quint32, quint32>> grassRuns = m_grassVertexCount > 0
        ? m_view->gpuGrassRuns(you - kGrassBehindM, you + kGrassAheadM)
        : QVector<QPair<quint32, quint32>>();
    const Pass viewPass{projection * frame.view};
    findNearProps(frame.eyeMap);
    auto drawGrass = [&](const Pass &pass) {
        for (const auto &[first, count] : grassInSight(frame, pass, grassRuns)) {
            const QRhiCommandBuffer::VertexInput grassInput[] = {
                {m_grassShape.get(), 0}, {m_grassInstances.get(), first * static_cast<quint32>(sizeof(RaceView::GpuGrass))}};
            commands->setVertexInput(0, 2, grassInput);
            commands->draw(m_grassVertexCount, count);
        }
    };

    if (shadowMaps > 0) {
        const bool allDue = std::all_of(sunDue.cbegin(), sunDue.cbegin() + shadowMaps, [](bool due) { return due; });
        commands->beginPass(allDue ? m_sunTarget.get() : m_sunKeptTarget.get(), Qt::white, {1.0f, 0}, updates);
        updates = nullptr;
        const auto casterCount = static_cast<quint32>(m_view->gpuCasterVertices());
        for (int cascade = 0; cascade < shadowMaps; ++cascade) {
            const auto at = static_cast<std::size_t>(cascade);
            if (!sunDue.at(at))
                continue;
            const QMatrix4x4 &fromSun = sunViewProjections.at(at);
            const Pass sunPass{fromSun, cascade, sunShadows ? toSun.y() : 0.0f};
            auto use = [&](const SunPipeline &sun) {
                commands->setGraphicsPipeline(sun.pipeline.get());
                commands->setShaderResources(sun.bindings.at(at));
            };
            commands->setViewport({static_cast<float>((cascade % 2) * m_budget.shadowMapPx), static_cast<float>(cascade >= 2 ? m_budget.shadowMapPx : 0),
                                   static_cast<float>(m_budget.shadowMapPx), static_cast<float>(m_budget.shadowMapPx)});
            if (!allDue) {
                use(m_sunWipe);
                const QRhiCommandBuffer::VertexInput square(m_skyVertices.get(), 0);
                commands->setVertexInput(0, 1, &square);
                commands->draw(6);
            }
            // The ground casts for the sun only: under a lamp's glass a bank
            // beside the road would shade itself in long wedges.
            if (sunShadows && m_terrainIndexCount > 0) {
                use(m_sunTerrain);
                const QRhiCommandBuffer::VertexInput terrain(m_terrainVertices.get(), 0);
                commands->setVertexInput(0, 1, &terrain, m_terrainIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
                for (const auto &[first, count] : visibleTerrain(frame, fromSun))
                    commands->drawIndexed(count, 1, first);
            }
            if (m_buildingVertexCount > 0) {
                use(m_sunBuildings);
                const QRhiCommandBuffer::VertexInput buildingInput(m_buildingVertices.get(), 0);
                commands->setVertexInput(0, 1, &buildingInput, m_buildingIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
                for (const auto &[first, count] : pickBuildings(frame, fromSun, cascade, sunShadows ? toSun.y() : 0.0f))
                    commands->drawIndexed(count, 1, first);
            }
            if (m_landmarkVertexCount > 0) {
                use(m_sunLandmarks);
                const QRhiCommandBuffer::VertexInput landmarkInput(m_landmarkVertices.get(), 0);
                commands->setVertexInput(0, 1, &landmarkInput);
                commands->draw(m_landmarkVertexCount);
            }
            if (m_rockVertices) {
                use(m_sunLandmarks);
                constexpr double kRockShadowM = 700.0;
                drawRock(commands, frame, fromSun, kRockShadowM);
            }
            if (m_propCount > 0) {
                use(m_sunProps);
                drawProps(commands, frame, sunPass, sunUniforms.at(at).props[0]);
            }
            if (anyTrees) {
                drawTrees(commands, m_sunTreeRuns.at(at), m_sunTrees.pipeline.get(), m_sunPalms.pipeline.get(), m_sunTrees.bindings.at(at), m_sunPalms.bindings.at(at));
            }
            if (sunShadows && cascade < m_budget.grassShadowCascades && !grassRuns.isEmpty()) {
                use(m_sunGrass);
                drawGrass(sunPass);
            }
            if (panelCasterCount > 0) {
                use(m_sunPanels);
                const QRhiCommandBuffer::VertexInput panelInput(m_panelVertices.get(), 0);
                commands->setVertexInput(0, 1, &panelInput);
                commands->draw(panelCasterCount);
            }
            // A texel of the sun's last cascade is metres across: nobody shows in it.
            if (casterCount > 0 && !(sunShadows && cascade + 1 == kSunCascades)) {
                use(m_sunRiders);
                const QRhiCommandBuffer::VertexInput riderInput(m_riderVertices.get(), 0);
                commands->setVertexInput(0, 1, &riderInput);
                commands->draw(casterCount, 1, shadowCount);
            }
        }
        commands->endPass();
    }

    const QVector<QPair<quint32, quint32>> groundInView = visibleTerrain(frame, projection * frame.view);
    const QVector<QPair<quint32, quint32>> buildingsInView = pickBuildings(frame, projection * frame.view);

    // Sun shafts, only looking towards a low sun (as shaftStrength() and
    // shaftPhase() in shafts.glsl).
    const QVector3D forwardFlat = QVector3D(forward.x(), 0.0f, forward.z()).normalized();
    const QVector3D sunFlat = QVector3D(frame.toSun.x(), 0.0f, frame.toSun.z()).normalized();
    const float sunElevationDeg = qRadiansToDegrees(std::asin(std::clamp(frame.toSun.normalized().y(), -1.0f, 1.0f)));
    const bool shafts = m_budget.sunShafts && sunShadows && QVector3D::dotProduct(forwardFlat, sunFlat) > 0.0f && sunElevationDeg > 0.5f
        && sunElevationDeg < 48.0f;
    const QRhiCommandBuffer::VertexInput sky(m_skyVertices.get(), 0);
    if (shafts) {
        const QSize shaftSize(std::max(16, pixels.width() / 4), std::max(16, pixels.height() / 4));
        if (shaftSize != m_shaftSize) {
            m_shaftSize = shaftSize;
            for (QRhiTexture *texture : {m_shaftMask.get(), m_shaftRays.get()}) {
                texture->setPixelSize(shaftSize);
                texture->create();
            }
            m_shaftMaskTarget->create();
            m_shaftRaysTarget->create();
            m_shaftRaysBindings->create();
            m_shaftAddBindings->create();
        }
        const QRhiViewport shaftView(0.0f, 0.0f, static_cast<float>(shaftSize.width()), static_cast<float>(shaftSize.height()));
        commands->beginPass(m_shaftMaskTarget.get(), Qt::black, {1.0f, 0}, updates);
        updates = nullptr;
        commands->setViewport(shaftView);
        commands->setGraphicsPipeline(m_shaftSkyPipeline.get());
        commands->setShaderResources();
        commands->setVertexInput(0, 1, &sky);
        commands->draw(6);
        if (m_terrainIndexCount > 0) {
            commands->setGraphicsPipeline(m_shaftTerrainPipeline.get());
            commands->setShaderResources();
            const QRhiCommandBuffer::VertexInput terrain(m_terrainVertices.get(), 0);
            commands->setVertexInput(0, 1, &terrain, m_terrainIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
            for (const auto &[first, count] : groundInView)
                commands->drawIndexed(count, 1, first);
        }
        if (m_buildingVertexCount > 0) {
            commands->setGraphicsPipeline(m_shaftBuildingPipeline.get());
            commands->setShaderResources();
            const QRhiCommandBuffer::VertexInput buildingInput(m_buildingVertices.get(), 0);
            commands->setVertexInput(0, 1, &buildingInput, m_buildingIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
            for (const auto &[first, count] : buildingsInView)
                commands->drawIndexed(count, 1, first);
        }
        if (anyTrees) {
            commands->setGraphicsPipeline(m_shaftTreePipeline.get());
            commands->setShaderResources();
            drawTrees(commands, m_shaftTreeRuns);
        }
        commands->endPass();
        commands->beginPass(m_shaftRaysTarget.get(), Qt::black, {1.0f, 0});
        commands->setViewport(shaftView);
        commands->setGraphicsPipeline(m_shaftRaysPipeline.get());
        commands->setShaderResources(m_shaftRaysBindings.get());
        commands->setVertexInput(0, 1, &sky);
        commands->draw(6);
        commands->endPass();
    }

    // The wet road's reflections: what stands above the road, drawn again at
    // half size for road.frag to trace (the road itself is left out).
    if (mirrorDue) {
        if (mirrorSize != m_mirrorSize) {
            m_mirrorSize = mirrorSize;
            for (QRhiTexture *texture : {m_mirrorColour.get(), m_mirrorDepth.get()}) {
                texture->setPixelSize(mirrorSize);
                texture->create();
            }
            m_mirrorTarget->create();
            m_roadBindings->create();
            m_terrainLitBindings->create();
        }
        commands->beginPass(m_mirrorTarget.get(), kGroundHaze, {1.0f, 0}, updates);
        updates = nullptr;
        commands->setViewport({0.0f, 0.0f, static_cast<float>(mirrorSize.width()), static_cast<float>(mirrorSize.height())});
        // As in the view: the ground and the sky after what stands in front of them.
        if (m_buildingVertexCount > 0) {
            commands->setGraphicsPipeline(m_mirrorBuildingPipeline.get());
            commands->setShaderResources();
            const QRhiCommandBuffer::VertexInput buildingInput(m_buildingVertices.get(), 0);
            commands->setVertexInput(0, 1, &buildingInput, m_buildingIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
            for (const auto &[first, count] : buildingsInView)
                commands->drawIndexed(count, 1, first);
        }
        if (m_propCount > 0) {
            commands->setGraphicsPipeline(m_mirrorPropPipeline.get());
            commands->setShaderResources();
            drawProps(commands, frame, viewPass, kPropRangeM);
        }
        if (anyTrees) {
            commands->setGraphicsPipeline(m_mirrorTreePipeline.get());
            commands->setShaderResources();
            drawTrees(commands, m_mirrorTreeRuns);
        }
        if (m_landmarkVertexCount > 0) {
            commands->setGraphicsPipeline(m_mirrorLandmarkPipeline.get());
            commands->setShaderResources();
            const QRhiCommandBuffer::VertexInput landmarkInput(m_landmarkVertices.get(), 0);
            commands->setVertexInput(0, 1, &landmarkInput);
            commands->draw(m_landmarkVertexCount);
        }
        if (solidPanelCount > 0) {
            commands->setGraphicsPipeline(m_mirrorPanelPipeline.get());
            commands->setShaderResources(m_panelBindings.get());
            const QRhiCommandBuffer::VertexInput panelInput(m_panelVertices.get(), 0);
            commands->setVertexInput(0, 1, &panelInput);
            commands->draw(solidPanelCount);
        }
        if (m_terrainIndexCount > 0) {
            commands->setGraphicsPipeline(m_mirrorTerrainPipeline.get());
            commands->setShaderResources();
            const QRhiCommandBuffer::VertexInput terrain(m_terrainVertices.get(), 0);
            commands->setVertexInput(0, 1, &terrain, m_terrainIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
            for (const auto &[first, count] : groundInView)
                commands->drawIndexed(count, 1, first);
        }
        commands->setGraphicsPipeline(m_mirrorSkyPipeline.get());
        commands->setShaderResources();
        commands->setVertexInput(0, 1, &sky);
        commands->draw(6);
        if (riderCount > shadowCount) {
            commands->setGraphicsPipeline(m_mirrorRiderPipeline.get());
            commands->setShaderResources();
            const QRhiCommandBuffer::VertexInput riderInput(m_riderVertices.get(), 0);
            commands->setVertexInput(0, 1, &riderInput);
            commands->draw(riderCount - shadowCount, 1, shadowCount);
        }
        drawGlows(commands, m_mirrorGlowPipeline.get(), frame.night);
        commands->endPass();
    }

    commands->beginPass(scene, kGroundHaze, {1.0f, 0}, updates);
    commands->setViewport({0.0f, 0.0f, static_cast<float>(pixels.width()), static_cast<float>(pixels.height())});

    // What stands on the ground first and the ground after it, the sky last of
    // the solid things: the depth test then spares the ground's and the sky's
    // costly shading wherever something nearer covers them.
    if (m_buildingVertexCount > 0) {
        commands->setGraphicsPipeline(m_buildingPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput buildingInput(m_buildingVertices.get(), 0);
        commands->setVertexInput(0, 1, &buildingInput, m_buildingIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
        for (const auto &[first, count] : buildingsInView)
            commands->drawIndexed(count, 1, first);
    }
    if (m_propCount > 0) {
        commands->setGraphicsPipeline(m_propPipeline.get());
        commands->setShaderResources();
        drawProps(commands, frame, viewPass, kPropRangeM);
    }
    if (anyTrees) {
        drawTrees(commands, m_viewTreeRuns, m_treePipeline.get(), m_palmPipeline.get());
        // Ink lines only on near trees.
        commands->setGraphicsPipeline(m_treeOutlinePipeline.get());
        commands->setShaderResources();
        drawTrees(commands, m_inkTreeRuns);
    }
    if (roadCount > 0) {
        commands->setGraphicsPipeline(m_roadPipeline.get());
        commands->setShaderResources(m_roadBindings.get());
        const QRhiCommandBuffer::VertexInput road(m_roadVertices.get(), 0);
        commands->setVertexInput(0, 1, &road);
        commands->draw(roadCount);
    }
    if (m_terrainIndexCount > 0) {
        commands->setGraphicsPipeline(m_terrainPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput terrain(m_terrainVertices.get(), 0);
        commands->setVertexInput(0, 1, &terrain, m_terrainIndices.get(), 0, QRhiCommandBuffer::IndexUInt32);
        for (const auto &[first, count] : groundInView)
            commands->drawIndexed(count, 1, first);
    }
    if (m_gullVertexCount > 0) {
        constexpr quint32 kGulls = 36;   // gull.vert: nine squares of four
        commands->setGraphicsPipeline(m_gullPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput gullInput(m_gullShape.get(), 0);
        commands->setVertexInput(0, 1, &gullInput);
        commands->draw(m_gullVertexCount, kGulls);
    }
    if (!grassRuns.isEmpty()) {
        commands->setGraphicsPipeline(m_grassPipeline.get());
        commands->setShaderResources();
        drawGrass(viewPass);
    }
    // Each shader hides what is past its kShownM; these reach a little further, as they wander.
    auto drawNear = [&](const QVector<NearCell> &cells, QRhiBuffer *shape, quint32 shapeVertices, QRhiBuffer *instances, double reachM,
                        quint32 firstVertex = 0, std::size_t instanceBytes = sizeof(RaceView::GpuGrass)) {
        const QPointF eye = frame.eyeMap;
        for (qsizetype at = 0; at < cells.size();) {
            const quint32 first = cells.at(at).first;
            quint32 count = 0;
            for (; at < cells.size(); ++at) {
                const NearCell &cell = cells.at(at);
                const double east = std::max({cell.minEastM - eye.x(), eye.x() - cell.maxEastM, 0.0});
                const double north = std::max({cell.minNorthM - eye.y(), eye.y() - cell.maxNorthM, 0.0});
                if (std::hypot(east, north) > reachM)
                    break;
                count += cell.count;
            }
            if (count == 0) {
                ++at;
                continue;
            }
            const QRhiCommandBuffer::VertexInput input[] = {{shape, 0}, {instances, first * static_cast<quint32>(instanceBytes)}};
            commands->setVertexInput(0, 2, input);
            commands->draw(shapeVertices, count, firstVertex);
        }
    };
    if (!m_butterflyCells.isEmpty()) {
        commands->setGraphicsPipeline(m_butterflyPipeline.get());
        commands->setShaderResources();
        drawNear(m_butterflyCells, m_butterflyShape.get(), m_butterflyVertexCount, m_butterflyInstances.get(), 75.0);
    }
    if (!m_groundBirdCells.isEmpty()) {
        commands->setGraphicsPipeline(m_groundBirdPipeline.get());
        commands->setShaderResources();
        drawNear(m_groundBirdCells, m_gullShape.get(), m_gullVertexCount, m_groundBirdInstances.get(), 85.0);
    }
    if (!m_leafCells.isEmpty()) {
        commands->setGraphicsPipeline(m_leafPipeline.get());
        commands->setShaderResources();
        drawNear(m_leafCells, m_leafShape.get(), m_leafVertexCount, m_leafInstances.get(), 50.0);
    }
    if (m_animalInstances) {
        commands->setGraphicsPipeline(m_animalPipeline.get());
        commands->setShaderResources();
        for (std::size_t species = 0; species < 4; ++species) {
            const quint32 first = m_animalFirstVertex.at(species);
            drawNear(m_animalCells.at(species), m_animalShape.get(), m_animalFirstVertex.at(species + 1) - first, m_animalInstances.get(), 270.0,
                     first, sizeof(RaceView::GpuAnimal));
        }
    }
    commands->setGraphicsPipeline(m_skyPipeline.get());
    commands->setShaderResources();
    commands->setVertexInput(0, 1, &sky);
    commands->draw(6);
    if (m_apronVertices) {
        commands->setGraphicsPipeline(m_apronPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput apronInput(m_apronVertices.get(), 0);
        commands->setVertexInput(0, 1, &apronInput);
        const QPointF eye = frame.eyeMap;
        for (const ApronBlock &block : std::as_const(m_apronBlocks))
            if (eye.x() > block.minEastM && eye.x() < block.maxEastM && eye.y() > block.minNorthM && eye.y() < block.maxNorthM)
                commands->draw(block.vertexCount, 1, block.firstVertex);
    }
    if (anyTrees && m_treeShadowVertexCount > 0) {
        commands->setGraphicsPipeline(m_treeShadowPipeline.get());
        commands->setShaderResources();
        for (const TreeRun &run : std::as_const(m_contactTreeRuns)) {
            const QRhiCommandBuffer::VertexInput discs[] = {
                {m_treeShadowDisc.get(), 0}, {m_treeInstances.get(), run.first * static_cast<quint32>(sizeof(RaceView::GpuTree))}};
            commands->setVertexInput(0, 2, discs);
            commands->draw(m_treeShadowVertexCount, run.count);
        }
    }
    if (shadowCount > 0) {
        commands->setGraphicsPipeline(m_shadowPipeline.get());
        commands->setShaderResources();
        commands->setStencilRef(static_cast<quint32>(1 + m_frames % 255));
        const QRhiCommandBuffer::VertexInput shadowInput(m_riderVertices.get(), 0);
        commands->setVertexInput(0, 1, &shadowInput);
        commands->draw(shadowCount);
    }
    if (m_landmarkVertexCount > 0) {
        commands->setGraphicsPipeline(m_landmarkPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput landmarkInput(m_landmarkVertices.get(), 0);
        commands->setVertexInput(0, 1, &landmarkInput);
        commands->draw(m_landmarkVertexCount);
    }
    if (m_rockVertices) {
        commands->setGraphicsPipeline(m_landmarkPipeline.get());
        commands->setShaderResources();
        constexpr double kRockRangeM = 2500.0;
        drawRock(commands, frame, projection * frame.view, kRockRangeM);
    }
    if (solidPanelCount > 0) {
        commands->setGraphicsPipeline(m_panelPipeline.get());
        commands->setShaderResources(m_panelBindings.get());
        const QRhiCommandBuffer::VertexInput panelInput(m_panelVertices.get(), 0);
        commands->setVertexInput(0, 1, &panelInput);
        commands->draw(solidPanelCount);
    }
    const quint32 firstSeen = shadowCount + static_cast<quint32>(m_view->gpuUnseenBody().size());
    if (riderCount > firstSeen) {
        commands->setGraphicsPipeline(m_riderPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput riderInput(m_riderVertices.get(), 0);
        commands->setVertexInput(0, 1, &riderInput);
        commands->draw(riderCount - firstSeen, 1, firstSeen);
    }
    if (panelCount > solidPanelCount) {
        commands->setGraphicsPipeline(m_fadedPanelPipeline.get());
        commands->setShaderResources(m_fadedPanelBindings.get());
        const QRhiCommandBuffer::VertexInput panelInput(m_panelVertices.get(), 0);
        commands->setVertexInput(0, 1, &panelInput);
        commands->draw(panelCount - solidPanelCount, 1, solidPanelCount);
    }
    if (shafts) {
        commands->setGraphicsPipeline(m_shaftAddPipeline.get());
        commands->setShaderResources(m_shaftAddBindings.get());
        commands->setVertexInput(0, 1, &sky);
        commands->draw(6);
    }
    drawGlows(commands, m_glowPipeline.get(), frame.night);
    // The rain, in the world: hidden behind what stands nearer, darkened at night with the rest.
    if (frame.weather.y() > 0.0f && m_rainDropCount > 0) {
        commands->setGraphicsPipeline(m_rainPipeline.get());
        commands->setShaderResources();
        const QRhiCommandBuffer::VertexInput rainInput[] = {{m_rainShape.get(), 0}, {m_rainDrops.get(), 0}};
        commands->setVertexInput(0, 2, rainInput);
        commands->draw(6, m_rainDropCount);
    }
    if (frame.tint != QColor(Qt::white)) {
        commands->setGraphicsPipeline(m_tintPipeline.get());
        commands->setShaderResources();
        commands->setVertexInput(0, 1, &sky);
        commands->draw(6);
    }
    if (!m_sceneTarget)
        drawOverlay(commands);
    commands->endPass();
    if (m_sceneTarget) {
        commands->beginPass(renderTarget(), kGroundHaze, {1.0f, 0});
        const QSize full = renderTarget()->pixelSize();
        commands->setViewport({0.0f, 0.0f, static_cast<float>(full.width()), static_cast<float>(full.height())});
        commands->setGraphicsPipeline(m_upscalePipeline.get());
        commands->setShaderResources();
        commands->setVertexInput(0, 1, &sky);
        commands->draw(6);
        drawOverlay(commands);
        commands->endPass();
    }

    m_recordMs = static_cast<double>(timer.nsecsElapsed()) / 1.0e6;
    m_sceneMs = m_sceneMs * 0.98 + sceneMs * 0.02;
    m_handOverMs = m_handOverMs * 0.98 + (m_recordMs - sceneMs) * 0.02;
    m_drawMs = commands->lastCompletedGpuTime() * 1000.0;
}
