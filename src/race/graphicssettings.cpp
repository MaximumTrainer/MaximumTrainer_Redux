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
    auto *intro = new QLabel(tr("Lower this if the course view stutters. Applies from your next ride."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    m_levels = new QButtonGroup(this);
    const std::optional<Level> saved = GraphicsQuality::fromKey(AppSettings::read(QSettings(), SettingKeys::Courses::Graphics));
    const std::array<std::pair<Level, QString>, 3> levels{{
        {Level::High, tr("High")},
        {Level::Medium, tr("Medium")},
        {Level::Low, tr("Low (older computers)")},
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
    auto *detectNote = new QLabel(tr("Tests your computer for a few seconds (Esc to stop)"), this);
    detectNote->setWordWrap(true);
    detectNote->setEnabled(false);
    detectRow->addWidget(detectNote, 1);
    layout->addLayout(detectRow);

    m_result = new QLabel(this);
    m_result->setObjectName(QStringLiteral("graphicsResult"));
    m_result->setWordWrap(true);
    m_result->setText(saved ? QString() : tr("Not set yet: picked for you on your first course ride."));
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
    const bool held = std::any_of(framesPerSecond.cbegin(), framesPerSecond.cend(), [&](const auto &run) {
        return run.first == suggested && GraphicsQuality::holdsFrameRate(run.second, targetFps);
    });
    if (!held)
        return tr("Best for this computer: %1. Closing other programs may help.").arg(levelName(suggested));
    return tr("Best for this computer: %1. You can still pick another.").arg(levelName(suggested));
}

void GraphicsSettings::detect()
{
#ifdef MT_COURSE_GPU
    m_detect->setEnabled(false);
    const GraphicsBenchmark::Result result = GraphicsBenchmark::run(window()->screen(), 3.0);
    m_detect->setEnabled(true);
    window()->activateWindow();
    if (result.cancelled || result.runs.isEmpty()) {
        m_result->setText(result.cancelled ? tr("Auto detect stopped. Nothing changed.")
                                           : tr("Auto detect did not work on this computer. Nothing changed."));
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
