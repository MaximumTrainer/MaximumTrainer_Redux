#include "achievementswidget.h"

#include <QApplication>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLocale>
#include <QProgressBar>
#include <QScrollArea>
#include <QVBoxLayout>


#include "account.h"
#include "achievementcatalog.h"
#include "achievementstore.h"
#include "managerachievement.h"
#include "riderratingcard.h"
#include "periodgoals.h"
#include "personalbesttracker.h"

using namespace AchievementCatalog;

namespace {
constexpr int kColumns = 3;

QPixmap greyed(const QPixmap &source)
{
    QImage image = source.toImage().convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
        auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const int grey = qGray(line[x]);
            line[x] = qRgba(grey, grey, grey, qAlpha(line[x]) * 2 / 5);
        }
    }
    return QPixmap::fromImage(image);
}

QString progressText(const Definition &definition, double value)
{
    const auto number = [&](double v) {
        if (definition.kind == Kind::TotalHours || definition.kind == Kind::WeekHours
            || definition.kind == Kind::WattsPerKg)
            return QString::number(v, 'f', 1);
        return QLocale().toString(qRound(v));
    };
    QString unit;
    switch (definition.kind) {
    case Kind::TotalHours:
    case Kind::WeekHours:   unit = QStringLiteral(" h");   break;
    case Kind::WattsPerKg:  unit = QStringLiteral(" W/kg"); break;
    case Kind::TotalKm:
    case Kind::RideKm:      unit = QStringLiteral(" km");  break;
    case Kind::TotalClimbM:
    case Kind::RideClimbM:  unit = QStringLiteral(" m");   break;
    case Kind::RideMinutes: unit = QStringLiteral(" min"); break;
    case Kind::RideTss:
    case Kind::WeekTss:     unit = QStringLiteral(" TSS"); break;
    case Kind::RideKcal:    unit = QStringLiteral(" kcal"); break;
    case Kind::StreakDays:  unit = QStringLiteral(" days"); break;
    case Kind::FullWeeks:
    case Kind::GoalWeeks:   unit = QStringLiteral(" weeks"); break;
    case Kind::FullMonths:  unit = QStringLiteral(" months"); break;
    default: break;
    }
    return number(qMin(value, definition.target)) + QStringLiteral(" / ") + number(definition.target) + unit;
}
} // namespace

AchievementsWidget::AchievementsWidget(QWidget *parent) : QWidget(parent)
{
    m_manager = qApp->property("ManagerAchievement").value<ManagerAchievement*>();
    m_trophy = QPixmap(QStringLiteral(":/image/icon/trophy"))
                   .scaled(48, 48, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    m_trophyLocked = greyed(m_trophy);

    auto *mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(16, 16, 16, 16);
    mainLayout->setSpacing(10);

    auto *header = new QHBoxLayout();
    auto *icon = new QLabel(this);
    icon->setPixmap(m_trophy.scaled(40, 40, Qt::KeepAspectRatio, Qt::SmoothTransformation));
    header->addWidget(icon);
    auto *titles = new QVBoxLayout();
    titles->setSpacing(2);
    auto *title = new QLabel(tr("Achievements"), this);
    QFont titleFont = title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 4);
    titleFont.setBold(true);
    title->setFont(titleFont);
    m_summary = new QLabel(this);
    titles->addWidget(title);
    titles->addWidget(m_summary);
    header->addLayout(titles);
    header->addStretch();
    m_overall = new QProgressBar(this);
    m_overall->setTextVisible(false);
    m_overall->setFixedSize(220, 10);
    m_overall->setStyleSheet(QStringLiteral(
        "QProgressBar { border: none; border-radius: 5px; background: rgba(140,140,150,70); }"
        "QProgressBar::chunk { border-radius: 5px; background: #f2b830; }"));
    header->addWidget(m_overall);
    mainLayout->addLayout(header);

    auto *scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    m_content = new QWidget(scroll);
    m_sections = new QVBoxLayout(m_content);
    m_sections->setContentsMargins(0, 0, 0, 0);
    m_sections->setSpacing(14);
    scroll->setWidget(m_content);
    mainLayout->addWidget(scroll, 1);

    if (m_manager) {
        connect(m_manager, &ManagerAchievement::achievementsChanged, this, &AchievementsWidget::render);
        connect(m_manager, &ManagerAchievement::personalRecordsChanged, this, &AchievementsWidget::render);
    }
    render();
}

QWidget *AchievementsWidget::buildRatingSection(QWidget *parent)
{
    const auto *account = qApp->property("Account").value<Account*>();
    if (!m_manager || !account || account->rowing_mode)
        return nullptr;
    const RiderRating::Rating rating = m_manager->riderRating();
    if (rating.points <= 0)
        return nullptr;

    auto *section = new QWidget(parent);
    auto *sectionLayout = new QVBoxLayout(section);
    sectionLayout->setContentsMargins(0, 0, 0, 0);
    sectionLayout->setSpacing(8);
    auto *heading = new QLabel(tr("Rider Rating"), section);
    QFont headingFont = heading->font();
    headingFont.setBold(true);
    headingFont.setPointSizeF(headingFont.pointSizeF() + 1);
    heading->setFont(headingFont);
    sectionLayout->addWidget(heading);
    sectionLayout->addWidget(new RiderRatingCard(rating, section));
    return section;
}

QWidget *AchievementsWidget::buildGoalsSection(QWidget *parent)
{
    using namespace PeriodGoals;
    QList<WorkoutHistorySummary> ridden = m_manager->history();
    ridden.removeIf([](const WorkoutHistorySummary &ride) { return ride.simulated; });
    const QDate today = QDate::currentDate();
    const auto *account = qApp->property("Account").value<Account*>();
    const bool rowing = account && account->rowing_mode;

    auto *section = new QWidget(parent);
    auto *row = new QHBoxLayout(section);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(10);
    for (Period period : {Period::Week, Period::Month}) {
        const Progress progress = progressOf(ridden, period, today);
        const bool all = allReached(period, progress);
        auto *card = new QFrame(section);
        card->setObjectName(QStringLiteral("goalsCard"));
        card->setStyleSheet(QStringLiteral(
            "QFrame#goalsCard { border: %1; border-radius: 10px; background: palette(base); }")
            .arg(all ? QStringLiteral("2px solid #f2b830") : QStringLiteral("1px solid palette(mid)")));
        auto *grid = new QGridLayout(card);
        grid->setContentsMargins(14, 10, 14, 12);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(8);
        grid->setColumnStretch(1, 1);

        auto *heading = new QLabel(period == Period::Week
            ? tr("Goals of the week") : tr("Goals of the month"), card);
        QFont headingFont = heading->font();
        headingFont.setBold(true);
        headingFont.setPointSizeF(headingFont.pointSizeF() + 1);
        heading->setFont(headingFont);
        grid->addWidget(heading, 0, 0, 1, 2);
        const int days = daysLeft(period, today);
        auto *left = new QLabel(all ? tr("✓ All reached") : days == 1 ? tr("Last day") : tr("%1 days left").arg(days), card);
        left->setStyleSheet(all ? QStringLiteral("color: #d99a1c; font-weight: bold;") : QStringLiteral("color: #8a8a94;"));
        grid->addWidget(left, 0, 2, Qt::AlignRight);

        int line = 1;
        for (Goal goal : kGoals) {
            const double scale = goal == Goal::Distance && rowing ? kBikeKmPerRowedKm : 1.0;
            const double wanted = target(period, goal);
            // Never rounded up to the target before it is reached.
            const QString count = QStringLiteral("%1 / %2").arg(
                QLocale().toString(static_cast<int>(value(progress, goal) / scale)),
                QLocale().toString(qRound(wanted / scale)));
            const bool done = PeriodGoals::reached(period, goal, progress);
            auto *name = new QLabel(goal == Goal::Rides ? tr("Rides")
                                    : goal == Goal::Distance ? tr("Distance") : tr("One long ride"), card);
            auto *bar = new QProgressBar(card);
            bar->setTextVisible(false);
            bar->setFixedHeight(8);
            bar->setRange(0, 1000);
            bar->setValue(static_cast<int>(qMin(1.0, value(progress, goal) / wanted) * 1000));
            bar->setStyleSheet(QStringLiteral(
                "QProgressBar { border: none; border-radius: 4px; background: rgba(140,140,150,70); }"
                "QProgressBar::chunk { border-radius: 4px; background: %1; }")
                .arg(done ? QStringLiteral("#f2b830") : QStringLiteral("#6ea8fe")));
            auto *amount = new QLabel((done ? QStringLiteral("✓ ") : QString()) + count
                + (goal == Goal::Distance ? tr(" km") : goal == Goal::LongRide ? tr(" min") : QString()), card);
            amount->setStyleSheet(done ? QStringLiteral("color: #d99a1c; font-weight: bold;") : QStringLiteral("color: #8a8a94;"));
            grid->addWidget(name, line, 0);
            grid->addWidget(bar, line, 1);
            grid->addWidget(amount, line, 2, Qt::AlignRight);
            ++line;
        }
        row->addWidget(card, 1);
    }
    return section;
}

QWidget *AchievementsWidget::buildRecordsSection(QWidget *parent)
{
    auto *section = new QWidget(parent);
    auto *sectionLayout = new QVBoxLayout(section);
    sectionLayout->setContentsMargins(0, 0, 0, 0);
    sectionLayout->setSpacing(8);

    auto *headingRow = new QHBoxLayout();
    auto *heading = new QLabel(tr("Personal records"), section);
    QFont headingFont = heading->font();
    headingFont.setBold(true);
    headingFont.setPointSizeF(headingFont.pointSizeF() + 1);
    heading->setFont(headingFont);
    headingRow->addWidget(heading);
    headingRow->addStretch();
    sectionLayout->addLayout(headingRow);

    const auto *account = qApp->property("Account").value<Account*>();
    const double weightKg = account ? account->weight_kg : 0.0;
    auto *grid = new QGridLayout();
    grid->setHorizontalSpacing(10);
    const QVector<ManagerAchievement::PersonalRecord> records =
        m_manager ? m_manager->personalRecords() : QVector<ManagerAchievement::PersonalRecord>{};
    for (int column = 0; column < PersonalBestTracker::trackedDurations().size(); ++column) {
        const int seconds = PersonalBestTracker::trackedDurations().at(column);
        ManagerAchievement::PersonalRecord record;
        for (const auto &candidate : records)
            if (candidate.seconds == seconds)
                record = candidate;

        auto *card = new QFrame(section);
        card->setObjectName(QStringLiteral("recordCard"));
        card->setStyleSheet(QStringLiteral(
            "QFrame#recordCard { border: 1px solid palette(mid); border-radius: 10px; background: palette(base); }"));
        auto *layout = new QVBoxLayout(card);
        layout->setContentsMargins(12, 10, 12, 10);
        layout->setSpacing(2);
        auto *caption = new QLabel(PersonalBestTracker::durationLabel(seconds), card);
        caption->setStyleSheet(QStringLiteral("color: #9a9aa6; font-size: 8pt;"));
        layout->addWidget(caption);
        if (record.allTime.watts <= 0) {
            auto *none = new QLabel(tr("No power data yet"), card);
            none->setStyleSheet(QStringLiteral("color: #8a8a94;"));
            layout->addWidget(none);
        } else {
            QString value = QStringLiteral("<span style='font-size:18pt;font-weight:700'>%1</span> W")
                                .arg(qRound(record.allTime.watts));
            if (weightKg > 0)
                value += QStringLiteral(" <span style='color:#9a9aa6'>· %1 W/kg</span>")
                             .arg(QString::number(record.allTime.watts / weightKg, 'f', 1));
            auto *watts = new QLabel(value, card);
            watts->setTextFormat(Qt::RichText);
            layout->addWidget(watts);
            auto *when = new QLabel(QStringLiteral("%1 · %2").arg(
                QLocale().toString(record.allTime.date.date(), QStringLiteral("d MMM yyyy")),
                record.allTime.workoutName), card);
            when->setStyleSheet(QStringLiteral("color: #8a8a94; font-size: 9pt;"));
            when->setToolTip(when->text());
            layout->addWidget(when);
            auto *recent = new QLabel(record.recent.watts > 0
                ? tr("Last 90 days: %1 W").arg(qRound(record.recent.watts))
                : tr("Last 90 days: no ride"), card);
            recent->setStyleSheet(QStringLiteral("color: #8a8a94; font-size: 9pt;"));
            layout->addWidget(recent);
        }
        grid->addWidget(card, 0, column);
        grid->setColumnStretch(column, 1);
    }
    sectionLayout->addLayout(grid);
    return section;
}

void AchievementsWidget::reload()
{
    if (m_manager)
        m_manager->evaluateHistory(false);   // emits achievementsChanged -> render()
    else
        render();
}

QWidget *AchievementsWidget::buildCard(const QString &key, QWidget *parent)
{
    const Definition *definition = AchievementCatalog::find(key);
    const QMap<QString, QDateTime> earned = AchievementStore::unlocked();
    const bool isEarned = earned.contains(key);

    auto *card = new QFrame(parent);
    card->setObjectName(QStringLiteral("achievementCard"));
    card->setStyleSheet(isEarned
        ? QStringLiteral("QFrame#achievementCard { border: 2px solid #f2b830; border-radius: 10px; background: palette(base); }")
        : QStringLiteral("QFrame#achievementCard { border: 1px solid palette(mid); border-radius: 10px; background: palette(base); }"));
    card->setMinimumHeight(96);

    auto *layout = new QHBoxLayout(card);
    layout->setContentsMargins(12, 10, 12, 10);
    layout->setSpacing(12);
    auto *icon = new QLabel(card);
    icon->setPixmap(isEarned ? m_trophy : m_trophyLocked);
    icon->setAlignment(Qt::AlignTop);
    layout->addWidget(icon);

    auto *text = new QVBoxLayout();
    text->setSpacing(3);
    auto *name = new QLabel(definition->name, card);
    QFont nameFont = name->font();
    nameFont.setBold(true);
    nameFont.setPointSizeF(nameFont.pointSizeF() + 1);
    name->setFont(nameFont);
    if (!isEarned)
        name->setStyleSheet(QStringLiteral("color: #a0a0aa;"));
    auto *description = new QLabel(definition->description, card);
    description->setWordWrap(true);
    description->setStyleSheet(QStringLiteral("color: #8a8a94;"));
    text->addWidget(name);
    text->addWidget(description);

    if (isEarned) {
        auto *date = new QLabel(tr("✓ Earned %1").arg(QLocale().toString(earned.value(key).date(), QStringLiteral("d MMM yyyy"))), card);
        date->setStyleSheet(QStringLiteral("color: #d99a1c; font-weight: bold;"));
        text->addWidget(date);
    } else if (!isYesNo(*definition) && m_manager) {
        const double value = progress(*definition, m_manager->historyStats());
        auto *row = new QHBoxLayout();
        auto *bar = new QProgressBar(card);
        bar->setTextVisible(false);
        bar->setFixedHeight(6);
        bar->setRange(0, 1000);
        bar->setValue(qRound(qMin(1.0, value / definition->target) * 1000));
        bar->setStyleSheet(QStringLiteral(
            "QProgressBar { border: none; border-radius: 3px; background: rgba(140,140,150,70); }"
            "QProgressBar::chunk { border-radius: 3px; background: #8a8a94; }"));
        auto *count = new QLabel(progressText(*definition, value), card);
        count->setStyleSheet(QStringLiteral("color: #8a8a94; font-size: 9pt;"));
        row->addWidget(bar, 1);
        row->addWidget(count);
        text->addLayout(row);
    } else {
        auto *locked = new QLabel(tr("Not earned yet"), card);
        locked->setStyleSheet(QStringLiteral("color: #8a8a94; font-size: 9pt;"));
        text->addWidget(locked);
    }
    text->addStretch();
    layout->addLayout(text, 1);
    return card;
}

void AchievementsWidget::render()
{
    // Rebuild the sections from scratch: the list is small.
    while (QLayoutItem *item = m_sections->takeAt(0)) {
        delete item->widget();
        delete item;
    }

    const QMap<QString, QDateTime> earned = AchievementStore::unlocked();
    int earnedCount = 0;
    for (const Definition &definition : all())
        if (earned.contains(definition.key))
            ++earnedCount;
    m_summary->setText(tr("%1 of %2 earned").arg(earnedCount).arg(all().size()));
    m_overall->setRange(0, all().size());
    m_overall->setValue(earnedCount);

    if (QWidget *rating = buildRatingSection(m_content))
        m_sections->addWidget(rating);
    if (m_manager)
        m_sections->addWidget(buildGoalsSection(m_content));
    m_sections->addWidget(buildRecordsSection(m_content));

    for (Category category : {Category::Milestones, Category::Endurance, Category::Consistency,
                              Category::Fitness, Category::Power, Category::Courses, Category::Special}) {
        auto *section = new QWidget(m_content);
        auto *sectionLayout = new QVBoxLayout(section);
        sectionLayout->setContentsMargins(0, 0, 0, 0);
        sectionLayout->setSpacing(8);
        auto *heading = new QLabel(categoryName(category), section);
        QFont headingFont = heading->font();
        headingFont.setBold(true);
        headingFont.setPointSizeF(headingFont.pointSizeF() + 1);
        heading->setFont(headingFont);
        sectionLayout->addWidget(heading);

        auto *grid = new QGridLayout();
        grid->setHorizontalSpacing(10);
        grid->setVerticalSpacing(10);
        int index = 0;
        for (const Definition &definition : all()) {
            if (definition.category != category)
                continue;
            grid->addWidget(buildCard(definition.key, section), index / kColumns, index % kColumns);
            ++index;
        }
        for (int column = 0; column < kColumns; ++column)
            grid->setColumnStretch(column, 1);
        sectionLayout->addLayout(grid);
        m_sections->addWidget(section);
    }
    m_sections->addStretch();
}
