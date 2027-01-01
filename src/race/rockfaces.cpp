#include "rockfaces.h"

#include "courseterrainmesh.h"
#include "racescenery.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr double kScale = CourseTerrainMesh::kElevationScale;
constexpr double kRoadHalfWidthM = 3.6;
constexpr double kCellM = 3.0;

QPoint cellOf(double eastM, double northM)
{
    return {static_cast<int>(std::floor(eastM / kCellM)), static_cast<int>(std::floor(northM / kCellM))};
}

double hash(qint64 x, qint64 y, int salt)
{
    quint64 bits = static_cast<quint64>(x) * 0x9E3779B97F4A7C15ULL ^ static_cast<quint64>(y) * 0xC2B2AE3D27D4EB4FULL
        ^ static_cast<quint64>(salt) * 0x165667B19E3779F9ULL;
    bits ^= bits >> 31;
    bits *= 0xD6E8FEB86659FD93ULL;
    bits ^= bits >> 29;
    return static_cast<double>(bits >> 40) / static_cast<double>(1ULL << 24);
}

double smooth(double share)
{
    share = std::clamp(share, 0.0, 1.0);
    return share * share * (3.0 - 2.0 * share);
}

// Smooth noise, 0 to 1, about one hill a cell.
double noise(double x, double y, int salt)
{
    const double cellX = std::floor(x), cellY = std::floor(y);
    const auto col = static_cast<qint64>(cellX), row = static_cast<qint64>(cellY);
    const double shareX = smooth(x - cellX), shareY = smooth(y - cellY);
    const double low = hash(col, row, salt) * (1.0 - shareX) + hash(col + 1, row, salt) * shareX;
    const double high = hash(col, row + 1, salt) * (1.0 - shareX) + hash(col + 1, row + 1, salt) * shareX;
    return low * (1.0 - shareY) + high * shareY;
}

struct Stone {
    QColor plain, stained, streaked;
};

Stone stoneOf(bool brown, bool earth)
{
    if (earth)
        return {QColor(0x86, 0x6c, 0x4c), QColor(0x9a, 0x80, 0x58), QColor(0x68, 0x54, 0x3c)};
    // Pale limestone by the sea; the brown gneiss of the Oisans at Alpe d'Huez.
    return brown ? Stone{QColor(0x94, 0x84, 0x78), QColor(0xa0, 0x78, 0x5c), QColor(0x70, 0x68, 0x64)}
                 : Stone{QColor(0xb6, 0xaf, 0xa2), QColor(0xbc, 0x98, 0x6e), QColor(0x8c, 0x8a, 0x86)};
}

QRgb mixed(const QColor &from, const QColor &to, double share, double light)
{
    share = std::clamp(share, 0.0, 1.0);
    auto part = [&](int a, int b) { return std::clamp(static_cast<int>(std::lround((a + (b - a) * share) * light)), 0, 255); };
    return qRgb(part(from.red(), to.red()), part(from.green(), to.green()), part(from.blue(), to.blue()));
}

}   // namespace

void RockFaces::addTriangle(double baseM, const std::array<QVector3D, 3> &corners, const QVector3D &towards, QRgb colour)
{
    // Corners as east, north, drawn metres up; the normal in the world's axes (south for north).
    auto world = [](const QVector3D &corner) { return QVector3D(corner.x(), corner.z(), -corner.y()); };
    QVector3D normal = QVector3D::crossProduct(world(corners[1]) - world(corners[0]), world(corners[2]) - world(corners[0]));
    if (normal.lengthSquared() < 1e-8f)
        return;
    normal.normalize();
    const bool turned = QVector3D::dotProduct(normal, world(towards)) < 0.0f;
    if (turned)
        normal = -normal;
    if (m_earth)   // grass, lit nearer to how the ground beside it is
        normal = (normal + QVector3D(0.0f, 1.2f, 0.0f)).normalized();
    const quint32 rgba = static_cast<quint32>(qRed(colour)) | (static_cast<quint32>(qGreen(colour)) << 8)
        | (static_cast<quint32>(qBlue(colour)) << 16) | 0xff000000U;
    for (const std::size_t index : {std::size_t(0), turned ? std::size_t(2) : std::size_t(1), turned ? std::size_t(1) : std::size_t(2)})
        m_vertices.append({corners.at(index).x(), corners.at(index).y(), static_cast<float>(baseM), corners.at(index).z(),
                           normal.x(), normal.y(), normal.z(), rgba});
}

void RockFaces::endChunk(quint32 first)
{
    const auto end = static_cast<quint32>(m_vertices.size());
    if (end == first)
        return;
    Chunk chunk{first, end - first, QVector3D(1e9f, 1e9f, 1e9f), QVector3D(-1e9f, -1e9f, -1e9f)};
    for (quint32 index = first; index < end; ++index) {
        const Vertex &vertex = m_vertices.at(index);
        const QVector3D at(vertex.eastM, vertex.northM, vertex.baseM + vertex.upM / static_cast<float>(kScale));
        for (int axis = 0; axis < 3; ++axis) {
            chunk.low[axis] = std::min(chunk.low[axis], at[axis]);
            chunk.high[axis] = std::max(chunk.high[axis], at[axis]);
        }
    }
    m_chunks.append(chunk);
}

void RockFaces::build(const Site &site)
{
    m_vertices.clear();
    m_cells.clear();
    m_chunks.clear();
    m_earth = site.earth;
    addSide(site, false);
    addSide(site, true);
    for (qsizetype index = 0; index < site.mouths.size(); ++index)
        addMouth(site, site.mouths.at(index), static_cast<int>(index));
    for (qsizetype first = 0; first + 2 < m_vertices.size(); first += 3) {
        const Vertex &a = m_vertices.at(first), &b = m_vertices.at(first + 1), &c = m_vertices.at(first + 2);
        const QPoint low = cellOf(std::min({a.eastM, b.eastM, c.eastM}), std::min({a.northM, b.northM, c.northM}));
        const QPoint high = cellOf(std::max({a.eastM, b.eastM, c.eastM}), std::max({a.northM, b.northM, c.northM}));
        for (int x = low.x(); x <= high.x(); ++x)
            for (int y = low.y(); y <= high.y(); ++y)
                m_cells[QPoint(x, y)].append(static_cast<quint32>(first));
    }
}

void RockFaces::addSide(const Site &site, bool right)
{
    constexpr double kLeastRunBackM = 3.4;   // out from the road's edge
    constexpr double kTaperM = 13.0;         // a face comes out of the ground over this
    const int salt = right ? 40 : 10;
    const double side = right ? 1.0 : -1.0;
    const auto count = static_cast<qsizetype>(site.lengthM / kStepM) + 1;
    auto distanceOf = [](qsizetype index) { return static_cast<double>(index) * kStepM; };
    // How far out each column may run before it nears another leg of the road; 0 none there.
    QVector<double> runBackM(count, 0.0);
    for (qsizetype index = 0; index < count; ++index) {
        const double distanceM = distanceOf(index);
        if (site.topM(distanceM, right) <= 0.0)
            continue;
        const double wantedM = site.earth ? 8.0 + 1.5 * noise(distanceM / 17.0, 0.0, salt) : 10.5 + 5.0 * noise(distanceM / 17.0, 0.0, salt);
        double reachedM = 0.0;
        for (int step = 0; 2.0 + 1.5 * step <= wantedM; ++step) {
            const double outM = 2.0 + 1.5 * step;
            const QPointF map = site.mapPoint(distanceM, side * (kRoadHalfWidthM + outM));
            if (!site.clearOfRoad(map, kRoadHalfWidthM + outM - 0.7) || !site.open(map))
                break;
            reachedM = outM;
        }
        runBackM[index] = reachedM < kLeastRunBackM ? 0.0 : std::min(wantedM, reachedM + 1.0);
    }
    // Metres to where it stops, along the road.
    QVector<double> insideM(count, 0.0);
    for (qsizetype index = 0; index < count; ++index)
        insideM[index] = runBackM.at(index) <= 0.0 ? 0.0 : (index > 0 ? insideM.at(index - 1) : 0.0) + kStepM;
    for (qsizetype index = count - 1; index >= 0; --index)
        insideM[index] = std::min(insideM.at(index), (index + 1 < count ? insideM.at(index + 1) : 0.0) + kStepM);

    QVector<Column> &columns = m_columns.at(right ? 1 : 0);
    columns = QVector<Column>(count);
    for (qsizetype index = 0; index < count; ++index) {
        if (runBackM.at(index) <= 0.0)
            continue;
        const double distanceM = distanceOf(index);
        Column &column = columns[index];
        column.there = true;
        column.baseM = site.roadLevelM(distanceM);
        column.at = site.mapPoint(distanceM, 0.0);
        column.out = site.mapPoint(distanceM, side) - column.at;
        const double taper = smooth(insideM.at(index) / kTaperM);
        auto jitter = [&](int row, int which) { return hash(index, row, salt + which) - 0.5; };
        // A gully here and there, where the face stands back and is lower.
        const double gully = smooth((noise(distanceM / 6.5, 3.0, salt + 1) - 0.62) / 0.2);
        const double highM = site.topM(distanceM, right) * kScale * taper * (0.88 + 0.3 * noise(distanceM / 4.0, 1.0, salt + 2)) * (1.0 - 0.3 * gully);
        const double footM = 1.35 + 0.9 * noise(distanceM / 8.0, 2.0, salt + 3) + 0.7 * gully + 1.2 * (1.0 - taper);
        // Beds of rock, tilting along the road, each broken into blocks and standing back from the one under it.
        double outM = footM;
        double lowM = 0.0;
        std::size_t row = 0;
        // Down in the ground where the face ends, all of it: an edge left in the air stood out as a blade.
        const double grounded = smooth(insideM.at(index) / 7.0);
        auto put = [&](double atM, double upM) {
            const double groundUpM = (site.groundM(column.at + column.out * (kRoadHalfWidthM + atM)) - column.baseM) * kScale - 0.35;
            column.outM.at(row) = static_cast<float>(kRoadHalfWidthM + atM);
            column.upM.at(row) = static_cast<float>(groundUpM + (upM - groundUpM) * grounded);
            ++row;
        };
        put(footM + 0.1 * jitter(0, 4), -0.8);
        constexpr std::array<double, kBeds> kBedTops{0.22, 0.43, 0.63, 0.82, 1.0};
        for (std::size_t bed = 0; bed < kBedTops.size(); ++bed) {
            const auto number = static_cast<int>(bed);
            const double drift = bed + 1 == kBedTops.size() ? 0.0 : 0.2 * (noise(distanceM / 11.0, 5.0 + 3.0 * number, salt + 5) - 0.5);
            const double upM = std::max(lowM + 0.07 * highM, (kBedTops.at(bed) + drift + 0.12 * jitter(number, 6)) * highM);
            const double blockM = 1.3 + 1.3 * hash(number, 0, salt + 7);
            const auto block = static_cast<qint64>(std::floor((distanceM + 1.5 * noise(distanceM / 5.0, number, salt + 8)) / blockM));
            // Earth lies back at the slope it holds, rounded; rock stands in blocks.
            const double leanShare = site.earth ? 0.72 : 0.12;
            const double jutM = (site.earth ? 0.3 : 1.0) * taper * (0.75 * (hash(block, number, salt + 9) - 0.5) + 0.5 * jitter(number, 24));
            const double edgeM = outM + leanShare * (upM - lowM) + jutM;
            put(std::max(edgeM, footM - 0.1), upM);
            outM += leanShare * (upM - lowM) + (site.earth ? 0.2 : 1.0) * taper * (0.08 + 0.6 * noise(distanceM / 4.5, 9.0 + number, salt + 11));
            lowM = upM;
            if (bed + 1 < kBedTops.size())
                put(std::max(edgeM + 0.12, outM), upM + 0.12 * highM * 0.3 * hash(index, number, salt + 12));
        }
        // Back and up into the hill, down into the ground where it ends.
        const double joinM = std::max(outM + 1.0, runBackM.at(index));
        const QPointF joint = column.at + column.out * (kRoadHalfWidthM + joinM);
        const double joinUpM = (site.groundM(joint) - column.baseM) * kScale - 0.3;
        const double rough = std::max(taper, 0.9 * grounded);
        constexpr std::array<double, kBackRows> kBack{0.1, 0.24, 0.39, 0.54, 0.7, 0.85, 1.0};
        for (std::size_t step = 0; step < kBack.size(); ++step) {
            const double share = kBack.at(step);
            const double bump = std::sin(M_PI * share) * rough * (1.5 * noise(distanceM / 5.5, 4.0 * share, salt + 13) - 0.45 + 1.0 * jitter(static_cast<int>(step), 14));
            const double backM = outM + (joinM - outM) * share + (step + 1 < kBack.size() ? 0.7 * jitter(static_cast<int>(step), 15) : 0.0);
            put(backM, highM + (joinUpM - highM) * share + bump);
        }
    }

    const Stone stone = stoneOf(site.brown, site.earth);
    constexpr qsizetype kChunkColumns = 50;
    auto first = static_cast<quint32>(m_vertices.size());
    for (qsizetype index = 0; index + 1 < count; ++index) {
        if (index % kChunkColumns == 0) {
            endChunk(first);
            first = static_cast<quint32>(m_vertices.size());
        }
        const Column &near = columns.at(index), &far = columns.at(index + 1);
        if (!near.there || !far.there)
            continue;
        const double distanceM = distanceOf(index);
        auto corner = [&](const Column &column, std::size_t row) {
            const QPointF map = column.at + column.out * static_cast<double>(column.outM.at(row));
            return QVector3D(static_cast<float>(map.x()), static_cast<float>(map.y()),
                             column.upM.at(row) + static_cast<float>((column.baseM - near.baseM) * kScale));
        };
        const QVector3D towards(static_cast<float>(-near.out.x()), static_cast<float>(-near.out.y()), 1.2f);
        for (std::size_t row = 0; row + 1 < kRows; ++row) {
            const QVector3D a = corner(near, row), b = corner(far, row), c = corner(far, row + 1), d = corner(near, row + 1);
            const auto bedRow = static_cast<double>(row);
            const double tone = 0.93 + 0.14 * hash(index, static_cast<qint64>(row), salt + 16);
            const bool face = row < kTopRow && row % 2 == 0;
            const double stain = smooth((noise(distanceM / 3.7, bedRow * 0.7, salt + 17) - 0.6) / 0.2);
            const double streak = face ? 0.8 * smooth((noise(distanceM / 1.9, 0.0, salt + 18) - 0.55) / 0.2) : 0.0;
            QColor rock = QColor::fromRgb(mixed(stone.plain, stone.stained, 0.55 * stain, 1.0));
            rock = QColor::fromRgb(mixed(rock, stone.streaked, streak, 1.0));
            // Earth and grass on the ledges, and more of them the further back into the hill.
            const double back = row <= kTopRow ? 0.0 : (bedRow - kTopRow) / kBackRows;
            // Roots and bare earth low down, rough grass over the rest.
            const double grown = site.earth ? smooth((noise(distanceM / 2.8, bedRow * 0.5, salt + 19) + 0.17 * bedRow - 0.45) / 0.3)
                : face ? 0.0
                : row <= kTopRow ? 0.6 * smooth((noise(distanceM / 2.6, bedRow, salt + 19) - 0.6) / 0.15)
                          : smooth((noise(distanceM / 4.5, bedRow * 0.6, salt + 20) + 1.25 * back - 0.75) / 0.25);
            const QColor cover = QColor::fromRgb(site.groundColour(QPointF(d.x(), d.y())));
            // Rough grass is yellower than the map's plain green, as the meadow beside it is painted.
            const QColor ground = site.earth ? QColor::fromRgb(mixed(cover, QColor(0x80, 0x92, 0x20), 0.55, 0.95)) : cover;
            const QRgb colour = mixed(rock, ground, grown, row == 0 ? 0.92 * tone : tone);
            const QRgb other = mixed(rock, ground, grown, (row == 0 ? 0.92 : 1.0) * (tone + 0.05 * (hash(index, static_cast<qint64>(row), salt + 21) - 0.5)));
            if (hash(index, static_cast<qint64>(row), salt + 22) < 0.5) {
                addTriangle(near.baseM, {a, b, c}, towards, colour);
                addTriangle(near.baseM, {a, c, d}, towards, other);
            } else {
                addTriangle(near.baseM, {a, b, d}, towards, colour);
                addTriangle(near.baseM, {b, c, d}, towards, other);
            }
        }
        // What has come down, at its foot.
        if (!site.earth && near.upM.at(kTopRow) > 1.0f && hash(index, 0, salt + 23) < 0.45) {
            const double wideM = 0.16 + 0.34 * std::pow(hash(index, 1, salt + 23), 2.0);
            const QPointF spot = near.at + near.out * (static_cast<double>(near.outM.at(0)) - 0.1 - 0.55 * hash(index, 2, salt + 23));
            const double groundUpM = (std::max(site.groundM(spot), near.baseM - 0.3) - near.baseM) * kScale;
            constexpr int kSides = 5;
            auto rim = [&](int step) {
                const double around = 2.0 * M_PI * (step % kSides) / kSides + hash(index, 3, salt + 23);
                const double reach = wideM * (0.75 + 0.5 * hash(index, 4 + step % kSides, salt + 23));
                return QVector3D(static_cast<float>(spot.x() + reach * std::cos(around)), static_cast<float>(spot.y() + reach * std::sin(around)),
                                 static_cast<float>(groundUpM - 0.12));
            };
            // A block, its top broken off slantwise.
            const QVector3D middle(static_cast<float>(spot.x()), static_cast<float>(spot.y()), static_cast<float>(groundUpM));
            auto crown = [&](int step) {
                const QVector3D low = rim(step);
                return middle + QVector3D(0.62f * (low.x() - middle.x()), 0.62f * (low.y() - middle.y()),
                                          static_cast<float>(wideM * (0.45 + 0.55 * hash(index, 21 + step % kSides, salt + 23))));
            };
            const QVector3D peak = middle + QVector3D(0.0f, 0.0f, static_cast<float>(wideM * 0.85));
            for (int step = 0; step < kSides; ++step) {
                const QVector3D a = rim(step), b = rim(step + 1), c = crown(step + 1), d = crown(step);
                const QVector3D outwards = (a + b) * 0.5f - middle + QVector3D(0.0f, 0.0f, 0.3f);
                const QRgb colour = mixed(stone.plain, stone.stained, 0.4 * hash(index, 9 + step, salt + 23), 0.92 + 0.12 * hash(index, 15 + step, salt + 23));
                addTriangle(near.baseM, {a, b, c}, outwards, colour);
                addTriangle(near.baseM, {a, c, d}, outwards, colour);
                addTriangle(near.baseM, {d, c, peak}, QVector3D(0.0f, 0.0f, 1.0f), colour);
            }
        }
    }
    endChunk(first);
}

void RockFaces::addMouth(const Site &site, const Mouth &mouth, int number)
{
    using Land = RaceScenery::Surroundings;
    constexpr double kWideM = 40.0;       // to each side
    constexpr double kColumnM = 1.5;
    constexpr double kClearM = 0.35;       // of the arch, whose own broken edge covers this
    constexpr int kUp = 12;
    const int salt = 70 + 30 * number;
    const QPointF left(-mouth.inwards.y(), mouth.inwards.x());
    const double archM = Land::kTunnelHalfWidthM + kClearM;
    const auto half = static_cast<int>(kWideM / kColumnM);
    struct Point {
        QVector3D at;
        double upM = 0.0;
    };
    QVector<std::array<Point, kUp + 1>> columns;
    QVector<double> acrossM;
    for (int step = -half; step <= half; ++step)
        acrossM.append(step * kColumnM + (step == 0 ? 0.0 : 0.5 * (hash(step, 0, salt) - 0.5)));
    acrossM.append({-archM - 0.01, archM + 0.01, -archM + 0.25, archM - 0.25});
    std::sort(acrossM.begin(), acrossM.end());
    for (const double outM : std::as_const(acrossM)) {
        const QPointF foot = mouth.middle + left * outM;
        const double roofM = (Land::kTunnelWallM + Land::kTunnelHalfWidthM + Land::kTunnelRockM) / kScale;
        const double leastM = mouth.levelM + roofM - 0.9 * std::max(0.0, std::abs(outM) - Land::kTunnelHalfWidthM - 1.5);
        const double groundUpM = (site.groundM(foot) - mouth.levelM) * kScale;
        const double topUpM = (std::max({site.mountainM(foot), leastM, site.groundM(foot)}) - mouth.levelM) * kScale + 0.35;
        const double overArch = std::abs(outM) < archM ? Land::kTunnelWallM + std::sqrt(std::max(0.0, archM * archM - outM * outM)) : -1e9;
        const double lowUpM = std::max(groundUpM - 0.8, overArch);
        const double highM = std::max(0.0, topUpM - lowUpM);
        const double edge = smooth((kWideM - std::abs(outM)) / 6.0) * smooth(highM / 3.0);
        const double nearArch = smooth((std::abs(outM) - archM) / 3.0);
        std::array<Point, kUp + 1> column;
        for (int row = 0; row <= kUp; ++row) {
            const double share = static_cast<double>(row) / kUp;
            const double upM = lowUpM + highM * share + (row > 0 && row < kUp ? 0.35 * highM / kUp * (hash(static_cast<qint64>(outM * 8.0), row, salt + 1) - 0.5) * 2.0 : 0.0);
            // Bulges and overhangs metres across, ribs down the face, broken small.
            const double overArchShare = std::abs(outM) < archM ? smooth((upM - lowUpM) / 3.0) : 0.0;
            const double loose = std::max(nearArch, overArchShare);
            const double bulge = 2.6 * noise(outM / 7.0, upM / 5.0, salt + 2) + 1.0 * noise(outM / 2.4, upM / 6.0, salt + 3)
                + 0.5 * hash(static_cast<qint64>(outM * 8.0), row, salt + 4) - 1.0;
            const double proudM = 0.5 + edge * loose * std::max(0.0, bulge) * (1.0 - 0.6 * share);
            // The last row back over the brow, onto the mountain.
            const double backM = row == kUp ? 2.0 : 0.0;
            // Beside the arch no straight edge: broken back by up to a metre.
            const double brokenM = std::abs(outM) > archM && std::abs(outM) < archM + 0.02 ? std::copysign(1.0 * hash(row, outM > 0.0 ? 1 : 2, salt + 9), outM) : 0.0;
            const QPointF map = foot + left * brokenM - mouth.inwards * (proudM - backM);
            column.at(static_cast<std::size_t>(row)) = {QVector3D(static_cast<float>(map.x()), static_cast<float>(map.y()), static_cast<float>(upM)), upM};
        }
        columns.append(column);
    }
    const Stone stone = stoneOf(site.brown, false);
    const auto first = static_cast<quint32>(m_vertices.size());
    const QVector3D towards(static_cast<float>(-mouth.inwards.x()), static_cast<float>(-mouth.inwards.y()), 0.5f);
    for (qsizetype index = 0; index + 1 < columns.size(); ++index)
        for (std::size_t row = 0; row < kUp; ++row) {
            const double outM = acrossM.at(index);
            const double upM = columns.at(index).at(row).upM;
            const QVector3D a = columns.at(index).at(row).at, b = columns.at(index + 1).at(row).at;
            const QVector3D c = columns.at(index + 1).at(row + 1).at, d = columns.at(index).at(row + 1).at;
            // Rust where the water runs out of the rock, dark where it runs down.
            const double rust = smooth((noise(outM / 3.2, upM / 14.0, salt + 5) - 0.5) / 0.25);
            const double dark = smooth((noise(outM / 1.6, upM / 18.0, salt + 6) - 0.62) / 0.15);
            QColor rock = QColor::fromRgb(mixed(stone.plain, stone.stained, 0.8 * rust, 1.0));
            rock = QColor::fromRgb(mixed(rock, stone.streaked, 0.7 * dark, 1.0));
            const double grown = row + 1 == kUp ? 0.6 : 0.8 * smooth((noise(outM / 2.8, upM / 2.0, salt + 7) - 0.78) / 0.08);
            const QColor ground = QColor::fromRgb(site.groundColour(QPointF(d.x(), d.y())));
            const auto seed = static_cast<qint64>(index) * 32 + static_cast<qint64>(row);
            const double tone = 0.92 + 0.14 * hash(seed, 0, salt + 8);
            const bool slant = hash(seed, 1, salt + 8) < 0.5;
            addTriangle(mouth.levelM, slant ? std::array{a, b, c} : std::array{a, b, d}, towards, mixed(rock, ground, grown, tone));
            addTriangle(mouth.levelM, slant ? std::array{a, c, d} : std::array{b, c, d}, towards, mixed(rock, ground, grown, tone * 0.97));
        }
    endChunk(first);
}

std::optional<double> RockFaces::heightAt(double distanceM, bool right, double outM) const
{
    const QVector<Column> &columns = m_columns.at(right ? 1 : 0);
    const auto index = static_cast<qsizetype>(std::lround(distanceM / kStepM));
    if (index < 0 || index >= columns.size() || !columns.at(index).there)
        return std::nullopt;
    const Column &column = columns.at(index);
    const auto wanted = static_cast<float>(outM);
    if (wanted < column.outM.front() || wanted > column.outM.back())
        return std::nullopt;
    float highestM = -std::numeric_limits<float>::infinity();
    for (std::size_t row = 0; row + 1 < kRows; ++row) {
        const float from = column.outM.at(row), to = column.outM.at(row + 1);
        if (wanted < std::min(from, to) || wanted > std::max(from, to))
            continue;
        const float share = std::abs(to - from) > 1e-4f ? (wanted - from) / (to - from) : 1.0f;
        highestM = std::max(highestM, column.upM.at(row) + (column.upM.at(row + 1) - column.upM.at(row)) * share);
    }
    return column.baseM + static_cast<double>(highestM) / kScale;
}

std::optional<double> RockFaces::topOver(const QPointF &map) const
{
    const auto found = m_cells.constFind(cellOf(map.x(), map.y()));
    if (found == m_cells.cend())
        return std::nullopt;
    std::optional<double> topM;
    for (const quint32 first : *found) {
        const Vertex &a = m_vertices.at(first), &b = m_vertices.at(first + 1), &c = m_vertices.at(first + 2);
        const QPointF ab(b.eastM - a.eastM, b.northM - a.northM), ac(c.eastM - a.eastM, c.northM - a.northM), to(map.x() - a.eastM, map.y() - a.northM);
        const double area = ab.x() * ac.y() - ac.x() * ab.y();
        if (std::abs(area) < 1e-4)
            continue;
        const double shareB = (to.x() * ac.y() - ac.x() * to.y()) / area, shareC = (ab.x() * to.y() - to.x() * ab.y()) / area;
        if (shareB < 0.0 || shareC < 0.0 || shareB + shareC > 1.0)
            continue;
        auto heightM = [](const Vertex &vertex) { return static_cast<double>(vertex.baseM) + static_cast<double>(vertex.upM) / kScale; };
        const double hereM = heightM(a) + (heightM(b) - heightM(a)) * shareB + (heightM(c) - heightM(a)) * shareC;
        topM = std::max(topM.value_or(hereM), hereM);
    }
    return topM;
}
