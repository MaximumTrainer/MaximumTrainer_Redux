#include "graphicssettings.h"

#ifdef MT_COURSE_GPU
#include "graphicsbenchmark.h"
#endif
#include "setting_keys.h"

#include <QButtonGroup>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QSettings>
#include <QVBoxLayout>

#include <array>
#include <tuple>

namespace {

QString levelName(GraphicsQuality::Level level)
{
    switch (level) {
    case GraphicsQuality::Level::Low:
        return GraphicsSettings::tr("Low");
    case GraphicsQuality::Level::Medium:
        return GraphicsSettings::tr("Medium");
    case GraphicsQuality::Level::High:
        return GraphicsSettings::tr("High");
    }
    return {};
}

} // namespace

GraphicsSettings::GraphicsSettings(QWidget *parent) : QGroupBox(tr("Graphics"), parent)
{
    using GraphicsQuality::Level;
    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("How much of the 3D course view is drawn. Lower levels draw it at fewer pixels, "
                                "so it runs smoothly on slower computers. Applies from the next ride."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_levels = new QButtonGroup(this);
    const std::optional<Level> saved = GraphicsQuality::fromKey(AppSettings::read(QSettings(), SettingKeys::Courses::Graphics));
    const std::array<std::pair<Level, QString>, 3> levels{{
        {Level::High, tr("High - the full look")},
        {Level::Medium, tr("Medium - drawn at three quarters of the size, a little softer")},
        {Level::Low, tr("Low - drawn at about half the size, softer, no sun rays: for older or slower graphics")},
    }};
    for (const auto &[level, text] : levels) {
        auto *button = new QRadioButton(text, this);
        button->setObjectName(QStringLiteral("graphics_") + GraphicsQuality::key(level));
        button->setChecked(saved == level);
        m_levels->addButton(button, static_cast<int>(level));
        layout->addWidget(button);
        connect(button, &QRadioButton::toggled, this, [this, level](bool on) {
            if (on)
                pick(level);
        });
    }

    auto *detectRow = new QHBoxLayout();
    m_detect = new QPushButton(tr("Auto detect"), this);
    m_detect->setObjectName(QStringLiteral("graphicsDetect"));
    detectRow->addWidget(m_detect);
    auto *detectNote = new QLabel(tr("Rides the busiest scene full screen for a few seconds at each level (Esc stops it)"), this);
    detectNote->setWordWrap(true);
    detectNote->setEnabled(false);
    detectRow->addWidget(detectNote, 1);
    layout->addLayout(detectRow);

    m_result = new QLabel(this);
    m_result->setObjectName(QStringLiteral("graphicsResult"));
    m_result->setWordWrap(true);
    m_result->setText(saved ? QString() : tr("Not set yet: your first course ride picks a level from your graphics card."));
    m_result->setVisible(!m_result->text().isEmpty());
    layout->addWidget(m_result);

#ifdef MT_COURSE_GPU
    connect(m_detect, &QPushButton::clicked, this, &GraphicsSettings::detect);
#else
    m_detect->hide();
    detectNote->hide();
#endif
}

void GraphicsSettings::pick(GraphicsQuality::Level level)
{
    QSettings settings;
    AppSettings::write(settings, SettingKeys::Courses::Graphics, GraphicsQuality::key(level));
}

QString GraphicsSettings::describe(const QVector<QPair<GraphicsQuality::Level, double>> &framesPerSecond,
                                   GraphicsQuality::Level suggested, double targetFps)
{
    QStringList measured;
    for (const auto &[level, fps] : framesPerSecond)
        measured << tr("%1 %2 fps").arg(levelName(level)).arg(qRound(fps));
    const bool held = std::any_of(framesPerSecond.cbegin(), framesPerSecond.cend(), [&](const auto &run) {
        return run.first == suggested && GraphicsQuality::holdsFrameRate(run.second, targetFps);
    });
    QString text = tr("Auto detect rode the start of Milan-San Remo, the busiest scene (the whole field, the town and its crowd), "
                      "full screen: %1.").arg(measured.join(QStringLiteral(", ")));
    text += QLatin1Char(' ');
    if (!held)
        text += tr("Even Low stays under %1 fps here, so Low is recommended and now selected. "
                   "A smaller ride window, or closing other programs, helps.").arg(qRound(targetFps));
    else if (suggested == GraphicsQuality::Level::High)
        text += tr("High holds over %1 fps, so this computer draws the full look smoothly: High is recommended and now selected.")
                    .arg(qRound(targetFps));
    else
        text += tr("%1 is the best level that holds over %2 fps, so it is recommended and now selected.")
                    .arg(levelName(suggested)).arg(qRound(targetFps));
    text += QLatin1Char(' ') + tr("Most of a ride is lighter than this scene. You can still pick another level.");
    return text;
}

void GraphicsSettings::detect()
{
#ifdef MT_COURSE_GPU
    m_detect->setEnabled(false);
    const GraphicsBenchmark::Result result = GraphicsBenchmark::run(window()->screen(), 3.0);
    m_detect->setEnabled(true);
    window()->activateWindow();
    if (result.cancelled || result.runs.isEmpty()) {
        m_result->setText(result.cancelled ? tr("Auto detect stopped; nothing was changed.")
                                           : tr("Auto detect could not draw the course on this computer; nothing was changed."));
        m_result->show();
        return;
    }
    QVector<QPair<GraphicsQuality::Level, double>> runs;
    for (const GraphicsBenchmark::Run &each : result.runs)
        runs.append({each.level, each.framesPerSecond});
    if (QAbstractButton *button = m_levels->button(static_cast<int>(result.suggested)))
        button->setChecked(true);
    pick(result.suggested);
    m_result->setText(describe(runs, result.suggested, result.targetFps));
    m_result->show();
#endif
}
