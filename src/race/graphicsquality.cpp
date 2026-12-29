#include "graphicsquality.h"

#include <algorithm>

namespace GraphicsQuality {

Budget budget(Level level)
{
    switch (level) {
    case Level::High:
        return {};
    case Level::Medium:
        return {0.75, 2, 1024, 1, true, 2, 130.0f, 340.0f, 3000.0f, 400.0f};
    case Level::Low:
        return {0.55, 2, 1024, 0, false, 3, 95.0f, 240.0f, 2000.0f, 250.0f};
    }
    return {};
}

QString key(Level level)
{
    switch (level) {
    case Level::Low:
        return QStringLiteral("low");
    case Level::Medium:
        return QStringLiteral("medium");
    case Level::High:
        return QStringLiteral("high");
    }
    return QStringLiteral("high");
}

std::optional<Level> fromKey(const QString &key)
{
    for (const Level level : {Level::Low, Level::Medium, Level::High})
        if (key == GraphicsQuality::key(level))
            return level;
    return std::nullopt;
}

Level guess(Device device, const QByteArray &deviceName)
{
    const QByteArray name = deviceName.toLower();
    if (device == Device::Software || name.contains("llvmpipe") || name.contains("softpipe")
        || name.contains("swiftshader") || name.contains("basic render"))
        return Level::Low;
    if (device == Device::Discrete)
        return Level::High;
    // Direct3D does not say which kind of card it is: the gaming cards by name.
    for (const char *gaming : {"rtx", "gtx 1", "titan", "radeon rx 5", "radeon rx 6", "radeon rx 7", "radeon rx 9", "radeon pro w"})
        if (name.contains(gaming))
            return Level::High;
    // Integrated graphics from 2023 on draws the full look at 1080p; older
    // Intel HD/UHD parts do not, and Iris Xe sits between.
    for (const char *recent : {"780m", "760m", "880m", "890m", "8060s", "8050s", "arc", "apple m"})
        if (name.contains(recent))
            return Level::High;
    if (name.contains("uhd") || name.contains("hd graphics") || name.contains("mali") || name.contains("adreno"))
        return Level::Low;
    return Level::Medium;
}

namespace {
std::optional<Level> s_forced;
} // namespace

void setForcedLevel(std::optional<Level> level)
{
    s_forced = level;
}

std::optional<Level> forcedLevel()
{
    return s_forced;
}

double targetFps(double screenHz)
{
    constexpr double kShare = 0.75;
    return kShare * std::min(60.0, screenHz > 1.0 ? screenHz : 60.0);
}

bool holdsFrameRate(double framesPerSecond, double targetFps)
{
    return framesPerSecond >= targetFps;
}

Level suggest(const QVector<QPair<Level, double>> &framesPerSecond, double targetFps)
{
    if (framesPerSecond.isEmpty())
        return Level::Low;
    constexpr double kWorthwhileGain = 1.2;
    double best = 0.0;
    for (const auto &run : framesPerSecond)
        best = std::max(best, run.second);
    constexpr double kRideFps = 30.0;
    constexpr double kRideHeadroom = 1.1;
    for (const auto &[level, rate] : framesPerSecond)
        if (holdsFrameRate(rate, targetFps) || rate * kWorthwhileGain >= best
            || (!holdsFrameRate(best, targetFps) && rate >= kRideFps * kRideHeadroom))
            return level;
    return framesPerSecond.last().first;
}

} // namespace GraphicsQuality
