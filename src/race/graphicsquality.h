#pragma once

#include <QByteArray>
#include <QPair>
#include <QString>
#include <QVector>
#include <optional>

/// How much the course view draws: High is the full look. Medium and Low draw
/// it at fewer pixels (stretched to the view; the cards stay sharp), with less
/// anti-aliasing and smaller shadow maps: the frame's cost goes with its pixels.
namespace GraphicsQuality {

enum class Level { Low, Medium, High };

struct Budget {
    double renderScale = 1.0;      // the 3D view drawn at this share of its width and height, then stretched
    int sampleCount = 4;           // anti-aliasing samples
    int shadowMapPx = 1536;        // each square of the sun's 2x2 shadow atlas
    int grassShadowCascades = 2;   // the nearest sun cascades grass casts into
    bool sunShafts = true;
    int mirrorDivisor = 2;         // the wet road's reflections at 1/n size
    float detailTreeM = 160.0f;    // trees nearer than this have their full shape
    float distantTreeM = 420.0f;   // and past this one simple crown
    float treeRangeM = 3000.0f;    // none are drawn further off
    float treeShadowM = 600.0f;    // nor cast a shadow past this
};

Budget budget(Level level);

/// As saved in the settings: "low", "medium" or "high".
QString key(Level level);
std::optional<Level> fromKey(const QString &key);

enum class Device { Unknown, Software, Integrated, Discrete };

/// A first guess before anything is measured, from the card the view draws with.
Level guess(Device device, const QByteArray &deviceName);

/// A level for the views made from now on, over the saved one (the benchmark's runs); nullopt clears it.
void setForcedLevel(std::optional<Level> level);
std::optional<Level> forcedLevel();

/// What the busiest scene must hold: three quarters of the screen's rate, up to
/// 60 (45 fps); the rest of a ride is lighter.
double targetFps(double screenHz);
/// Frames a second drawn nonstop at one level: does it hold \a targetFps?
bool holdsFrameRate(double framesPerSecond, double targetFps);
/// The level to pick from the rates measured, best level first: the best one
/// that holds \a targetFps, or that a lower level would hardly speed up (then
/// the processor sets the pace, and drawing less would only look worse). When
/// none holds it, a ride draws 30 a second: the best level that holds 30 with
/// room to spare.
Level suggest(const QVector<QPair<Level, double>> &framesPerSecond, double targetFps);

} // namespace GraphicsQuality
