#ifndef RIDERRATINGCARD_H
#define RIDERRATINGCARD_H

#include <QFrame>

#include "riderrating.h"

class QHBoxLayout;

/// The Rider Rating and the four abilities it is made of. Tooltips say how
/// each is worked out, from which ride, and how much it counts.
class RiderRatingCard : public QFrame
{
    Q_OBJECT
public:
    explicit RiderRatingCard(const RiderRating::Rating &rating, QWidget *parent = nullptr);

private:
    void addTotal(QHBoxLayout *row, const RiderRating::Rating &rating);
    void addAbility(QHBoxLayout *row, const QString &objectName, const QString &name, const QString &road,
                    const QString &duration, const RiderRating::Ability &ability, double share);
};

#endif // RIDERRATINGCARD_H
