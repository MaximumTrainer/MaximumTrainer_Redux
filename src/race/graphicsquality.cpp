#include "graphicsquality.h"

#include <algorithm>

namespace GraphicsQuality {

Budget budget(Level level)
{
    switch (level) {
    case Level::High:
        return {};
    case Level::Medium:
        return {0.75, 2, 1024, 1, true, 2};
    case Level::Low:
        return {0.55, 2, 1024, 0, false, 3};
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

} // namespace GraphicsQuality
