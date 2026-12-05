#include "coursesummarywidget.h"

#include "racecolours.h"
#include "raceview.h"

#include <QGridLayout>
#include <QLabel>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

QString CourseSummaryWidget::verdict(double seconds, std::optional<double> previousBestSec)
{
    if (!previousBestSec)
        return tr("First time");
    const double delta = seconds - *previousBestSec;
    if (std::abs(delta) < 0.05)
        return tr("Equals your best");
    if (delta < 0.0)
        return tr("New best! %1").arg(RaceView::gapText(delta));
    return tr("%1 on your best").arg(RaceView::gapText(delta));
}

QColor CourseSummaryWidget::verdictColour(double seconds, std::optional<double> previousBestSec)
{
    if (!previousBestSec)
        return RaceColours::kGhost;
    return seconds < *previousBestSec ? RaceColours::kDraft : RaceColours::kSprint;
}

CourseSummaryWidget::CourseSummaryWidget(const CourseRideSummary &summary, QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("courseSummary"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto *title = new QLabel(tr("Course splits"), this);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    title->setFont(titleFont);
    title->setStyleSheet(QStringLiteral("color: #6fb3ff;"));
    layout->addWidget(title);

    auto *grid = new QGridLayout();
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(3);
    int row = 0;
    auto addRow = [&](const QString &name, double seconds, const QString &note, const QColor &noteColour, bool bold) {
        auto *nameLabel = new QLabel(name, this);
        auto *timeLabel = new QLabel(RaceView::clockText(seconds), this);
        auto *noteLabel = new QLabel(note, this);
        timeLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        if (bold) {
            QFont font = nameLabel->font();
            font.setBold(true);
            nameLabel->setFont(font);
            timeLabel->setFont(font);
        }
        if (noteColour.isValid())
            noteLabel->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(noteColour.name()));
        grid->addWidget(nameLabel, row, 0);
        grid->addWidget(timeLabel, row, 1);
        grid->addWidget(noteLabel, row, 2);
        ++row;
    };

    if (summary.finishSec)
        addRow(tr("Finish"), *summary.finishSec, verdict(*summary.finishSec, summary.previousBestFinishSec),
               verdictColour(*summary.finishSec, summary.previousBestFinishSec), true);

    // Laps: the fastest one is marked when there is more than one.
    if (summary.lapSeconds.size() > 1 || (summary.lapSeconds.size() == 1 && summary.laps != 1)) {
        const auto fastest = std::min_element(summary.lapSeconds.cbegin(), summary.lapSeconds.cend());
        for (int lap = 0; lap < summary.lapSeconds.size(); ++lap) {
            const bool isFastest = summary.lapSeconds.size() > 1 && summary.lapSeconds.cbegin() + lap == fastest;
            addRow(tr("Lap %1").arg(lap + 1), summary.lapSeconds.at(lap), isFastest ? tr("Fastest lap") : QString(),
                   isFastest ? RaceColours::kDraft : QColor(), false);
        }
    }

    bool severalLaps = false;
    for (const CourseRideSummary::Climb &climb : summary.climbs)
        severalLaps = severalLaps || climb.lap > 1;
    for (const CourseRideSummary::Climb &climb : summary.climbs) {
        const QString name = severalLaps ? tr("%1 (lap %2)").arg(climb.name).arg(climb.lap) : climb.name;
        addRow(QStringLiteral("⛰ ") + name, climb.seconds, verdict(climb.seconds, climb.previousBestSec),
               verdictColour(climb.seconds, climb.previousBestSec), false);
    }
    grid->setColumnStretch(2, 1);
    layout->addLayout(grid);
}
