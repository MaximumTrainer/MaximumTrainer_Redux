#ifndef RIDERSHAPE_H
#define RIDERSHAPE_H

#include <QString>
#include <QtMath>

#include <algorithm>
#include <cmath>

/// How a rider is drawn: the body from their sex, height and weight, the rest
/// as they picked it. Looks only: the race works from the weight and the CdA.
struct RiderShape
{
    enum class Hair { Auto, Short, Ponytail };   // Auto: a ponytail on a woman
    enum class Glasses { None, Dark, Red, Blue };

    bool woman = false;
    double size = 1.0;    // their height against a 1.75 m rider's
    double girth = 1.0;   // slim to solid: how wide the body is for its height
    int skin = -1;        // RaceColours::kSkins; -1: not picked
    int hairColour = -1;  // RaceColours::kHairs
    Hair hair = Hair::Auto;
    Glasses glasses = Glasses::None;
    bool helmet = true;   // on the water, a cap

    bool ponytail() const { return hair == Hair::Auto ? woman : hair == Hair::Ponytail; }

    static constexpr double kMinSize = 0.86, kMaxSize = 1.14;      // 1.50 to 2.00 m
    static constexpr double kMinGirth = 0.88, kMaxGirth = 1.2;

    /// Without a height (0), an average one.
    static RiderShape of(bool woman, double heightCm, double weightKg)
    {
        const double heightM = heightCm > 0.0 ? std::clamp(heightCm, 120.0, 220.0) / 100.0 : woman ? 1.65 : 1.75;
        const double usual = woman ? 21.5 : 22.5;
        const double massIndex = weightKg > 0.0 ? weightKg / (heightM * heightM) : usual;
        // Twice the weight on the same height is wider and deeper, not twice as wide.
        RiderShape shape;
        shape.woman = woman;
        shape.size = std::clamp(heightM / 1.75, kMinSize, kMaxSize);
        shape.girth = std::clamp(std::sqrt(massIndex / usual), kMinGirth, kMaxGirth);
        return shape;
    }

    /// A bot's, the same for good: \a tall and \a solid from 0 to 1.
    static RiderShape ofBot(bool woman, double tall, double solid)
    {
        const double heightCm = (woman ? 156.0 : 168.0) + 24.0 * tall;
        const double massIndex = (woman ? 19.0 : 20.0) + 5.5 * solid;
        return of(woman, heightCm, massIndex * heightCm * heightCm / 10000.0);
    }

    /// What friends in a room are told: a few steps of size and girth, not a height
    /// or a weight, then the picks (skin, hair colour, hair, glasses, helmet; "-": not picked).
    QString toWire() const
    {
        auto pick = [](int picked) { return picked >= 0 ? QString::number(picked) : QStringLiteral("-"); };
        return QStringLiteral("%1%2%3").arg(woman ? QLatin1Char('w') : QLatin1Char('m'))
                   .arg(step(size, kMinSize, kMaxSize, kSizes)).arg(step(girth, kMinGirth, kMaxGirth, kGirths))
            + pick(skin) + pick(hairColour) + pick(static_cast<int>(hair)) + pick(static_cast<int>(glasses)) + pick(helmet ? 1 : 0);
    }
    /// An older app sends nothing: the usual rider.
    static RiderShape fromWire(const QString &wire)
    {
        if (wire.size() < 3 || (wire.at(0) != QLatin1Char('w') && wire.at(0) != QLatin1Char('m')) || !wire.at(1).isDigit() || !wire.at(2).isDigit())
            return {};
        RiderShape shape;
        shape.woman = wire.at(0) == QLatin1Char('w');
        shape.size = value(wire.at(1).digitValue(), kMinSize, kMaxSize, kSizes);
        shape.girth = value(wire.at(2).digitValue(), kMinGirth, kMaxGirth, kGirths);
        auto pick = [&wire](qsizetype at, int none) { return at < wire.size() && wire.at(at).isDigit() ? wire.at(at).digitValue() : none; };
        shape.skin = pick(3, -1);
        shape.hairColour = pick(4, -1);
        shape.hair = hairOf(pick(5, 0));
        shape.glasses = glassesOf(pick(6, 0));
        shape.helmet = pick(7, 1) != 0;
        return shape;
    }

    static Hair hairOf(int picked) { return static_cast<Hair>(picked >= 0 && picked <= 2 ? picked : 0); }
    static Glasses glassesOf(int picked) { return static_cast<Glasses>(picked >= 0 && picked <= 3 ? picked : 0); }

private:
    static constexpr int kSizes = 6, kGirths = 4;   // steps from the least to the most
    static int step(double what, double low, double high, int steps) { return qRound((what - low) / (high - low) * steps); }
    static double value(int step, double low, double high, int steps) { return low + (high - low) * std::min(step, steps) / steps; }
};

#endif // RIDERSHAPE_H
