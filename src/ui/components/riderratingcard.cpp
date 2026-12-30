#include "riderratingcard.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QVBoxLayout>

namespace {

QString percent(double share)
{
    return QStringLiteral("%1%").arg(qRound(share * 100.0));
}

QLabel *smallLabel(const QString &text, QWidget *parent)
{
    auto *label = new QLabel(text, parent);
    label->setStyleSheet(QStringLiteral("color: #8a8a94; font-size: 9pt;"));
    return label;
}

QLabel *numberLabel(int points, int pointSize, QWidget *parent)
{
    auto *label = new QLabel(QString::number(points), parent);
    label->setObjectName(QStringLiteral("points"));
    label->setStyleSheet(QStringLiteral("font-size: %1pt; font-weight: 700;").arg(pointSize));
    return label;
}

} // namespace

RiderRatingCard::RiderRatingCard(const RiderRating::Rating &rating, QWidget *parent) : QFrame(parent)
{
    setObjectName(QStringLiteral("riderRatingCard"));
    setStyleSheet(QStringLiteral(
        "QFrame#riderRatingCard { border: 1px solid palette(mid); border-radius: 10px; background: palette(base); }"));
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(12, 10, 12, 10);
    row->setSpacing(16);

    addTotal(row, rating);
    const QString twentyMinutes = tr("20 minutes");
    addAbility(row, QStringLiteral("flat"), tr("Flat"), tr("on a flat road"), twentyMinutes, rating.flat, RiderRating::kFlatWeight);
    addAbility(row, QStringLiteral("climb"), tr("Climb"), tr("on a 7% climb"), twentyMinutes, rating.climb, RiderRating::kClimbWeight);
    addAbility(row, QStringLiteral("punch"), tr("Punch"), tr("on a short 5% hill"), tr("5 minutes"), rating.punch, RiderRating::kPunchWeight);
    addAbility(row, QStringLiteral("sprint"), tr("Sprint"), tr("on a flat road"), tr("20 seconds"), rating.sprint, RiderRating::kSprintWeight);
}

void RiderRatingCard::addTotal(QHBoxLayout *row, const RiderRating::Rating &rating)
{
    auto *total = new QWidget(this);
    total->setObjectName(QStringLiteral("total"));
    auto *column = new QVBoxLayout(total);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(2);
    column->addWidget(numberLabel(rating.points, 26, total));
    column->addWidget(smallLabel(rating.confirmed ? tr("✓ Confirmed by your rides")
                                                  : tr("Estimate: ride a hard 20 minutes to confirm it"), total));
    total->setToolTip(QStringLiteral("<p>") + tr("How fast you are on the road, from your best efforts, your FTP and your weight. "
                                                 "200 points is about 1 W/kg for a 75 kg rider.")
        + QStringLiteral("</p><p>") + tr("Made of: Flat %1, Climb %2, Punch %3, Sprint %4.")
              .arg(percent(RiderRating::kFlatWeight), percent(RiderRating::kClimbWeight),
                   percent(RiderRating::kPunchWeight), percent(RiderRating::kSprintWeight))
        + QStringLiteral("</p><p>") + tr("An effort counts in full for %1 days, then less and less until day %2. Your FTP does not fade. "
                                         "Rowing and rides on simulated sensors do not count.")
              .arg(RiderRating::kFreshDays).arg(RiderRating::kForgottenDays)
        + QStringLiteral("</p>"));
    row->addWidget(total, 2);
}

void RiderRatingCard::addAbility(QHBoxLayout *row, const QString &objectName, const QString &name, const QString &road,
                                 const QString &duration, const RiderRating::Ability &ability, double share)
{
    const bool ridden = ability.date.isValid();
    auto *tile = new QWidget(this);
    tile->setObjectName(objectName);
    auto *column = new QVBoxLayout(tile);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(2);
    column->addWidget(smallLabel(name, tile));
    column->addWidget(numberLabel(ability.points, 16, tile));
    column->addWidget(smallLabel(ridden ? tr("%1 W · %2").arg(qRound(ability.riddenWatts)).arg(duration) : tr("From your FTP"), tile));

    QString source;
    if (!ridden)
        source = tr("No recent effort says more, so it is estimated from your FTP: %1 W for %2.").arg(qRound(ability.watts)).arg(duration);
    else {
        source = tr("Your best %1: %2 W on %3.").arg(duration).arg(qRound(ability.riddenWatts))
                     .arg(QLocale().toString(ability.date, QStringLiteral("d MMM yyyy")));
        if (qRound(ability.watts) < qRound(ability.riddenWatts))
            source += QLatin1Char(' ') + tr("It is getting old and now counts as %1 W.").arg(qRound(ability.watts));
    }
    tile->setToolTip(QStringLiteral("<p>") + tr("How fast you are %1.").arg(road) + QLatin1Char(' ') + source
        + QStringLiteral("</p><p>") + tr("Counts for %1 of your rating.").arg(percent(share)) + QStringLiteral("</p>"));
    row->addWidget(tile, 1);
}
