#include "racebot.h"

#include <QSet>
#include <QCoreApplication>

#include <algorithm>
#include <iterator>
#include <cmath>
#include <utility>

namespace {
constexpr double kWanderLimit = 0.05;
constexpr double kWanderPullPerSec = 0.05;   // how fast the wander drifts back to 0
constexpr double kWanderKickPerSec = 0.02;
constexpr double kDescentGrade = -0.02;
constexpr double kDescentEase = 0.45;
}

RaceBot::RaceBot(QString name, double wattsPerKg, double massKg, quint32 seed)
    : m_name(std::move(name)), m_wattsPerKg(wattsPerKg), m_massKg(massKg), m_random(seed)
{
    m_sprintFromM = 200.0 + m_random.generateDouble() * 100.0;
    m_sprintFactor = 2.0 + m_random.generateDouble() * 0.6;
}

double RaceBot::nextPower(double grade, double dtSec, double metresToFinish)
{
    // The finish sprint: from 200-300 m out (each bot its own), all in. A short
    // all-out effort is about 2 to 2.6 times what the bot holds all race, so a
    // 3 W/kg bot sprints near 7 W/kg; capped at a realistic 15 W/kg.
    if (metresToFinish <= m_sprintFromM && metresToFinish > 0.0)
        return std::min(m_sprintFactor * m_wattsPerKg, kMaxSprintWattsPerKg) * m_massKg;

    const double kick = (m_random.generateDouble() * 2.0 - 1.0) * kWanderKickPerSec * std::sqrt(dtSec);
    m_wander += kick - m_wander * kWanderPullPerSec * dtSec;
    m_wander = std::clamp(m_wander, -kWanderLimit, kWanderLimit);

    const double terrain = grade <= kDescentGrade ? kDescentEase : 1.0;
    return m_wattsPerKg * m_massKg * terrain * (1.0 + m_wander);
}

double RaceBot::rivalPower(double yourWatts, double gapM, double dtSec, double metresToFinish)
{
    const double ftpWatts = m_wattsPerKg * m_massKg;
    if (metresToFinish <= m_sprintFromM && metresToFinish > 0.0)
        return std::min(m_sprintFactor * m_wattsPerKg, kMaxSprintWattsPerKg) * m_massKg;
    // A metre of gap is worth 1 % more (or less) power, up to 30 %.
    constexpr double kPerGapM = 0.01;
    constexpr double kMostCorrection = 0.3;
    constexpr double kMostOfFtp = 1.5;
    // Never below a steady tempo: when you stop pedalling the rival rides on.
    constexpr double kLeastOfFtp = 0.5;
    const double wanted = std::max(kLeastOfFtp * ftpWatts,
                                   std::max(0.0, yourWatts) * (1.0 + std::clamp(gapM * kPerGapM, -kMostCorrection, kMostCorrection)));
    const double most = m_reserveJ > 0.0 ? kMostOfFtp * ftpWatts : ftpWatts;
    const double watts = std::min(wanted, most);
    m_reserveJ = std::clamp(m_reserveJ - (watts - ftpWatts) * dtSec, 0.0, kRivalReserveJPerKg * m_massKg);
    return watts;
}

RaceBot::FieldSettings RaceBot::fieldFor(const QString &kind, double yourWattsPerKg, double customMin, double customMax)
{
    const double level = yourWattsPerKg > 0.0 ? yourWattsPerKg : kPaceWattsPerKg;
    auto tenth = [](double wattsPerKg) { return std::round(wattsPerKg * 10.0) / 10.0; };
    FieldSettings field;
    field.paceWattsPerKg = tenth(level);
    if (kind == QLatin1String("custom")) {
        field.minWattsPerKg = customMin;
        field.maxWattsPerKg = customMax;
    } else if (kind == QLatin1String("stronger")) {
        field.minWattsPerKg = tenth(0.95 * level);
        field.maxWattsPerKg = tenth(1.35 * level);
    } else if (kind == QLatin1String("easier")) {
        field.minWattsPerKg = tenth(0.55 * level);
        field.maxWattsPerKg = tenth(level);
    } else {
        field.minWattsPerKg = tenth(0.75 * level);
        field.maxWattsPerKg = tenth(1.15 * level);
    }
    return field;
}

bool RaceBot::isWoman() const
{
    static const QSet<QString> kWomen{
        QStringLiteral("Ana"), QStringLiteral("Carla"), QStringLiteral("Fatou"), QStringLiteral("Hana"), QStringLiteral("Jade"),
        QStringLiteral("Lena"), QStringLiteral("Nora"), QStringLiteral("Pia"), QStringLiteral("Sara"), QStringLiteral("Uma"),
        QStringLiteral("Yara"), QStringLiteral("Zoe"), QStringLiteral("Bea"), QStringLiteral("Chloe"), QStringLiteral("Emma"),
        QStringLiteral("Greta"), QStringLiteral("Ines"), QStringLiteral("Kira"), QStringLiteral("Maya"), QStringLiteral("Olga"),
        QStringLiteral("Rosa"), QStringLiteral("Tara"), QStringLiteral("Vera"), QStringLiteral("Yuki"), QStringLiteral("Zara")};
    return kWomen.contains(m_name);
}

RiderShape RaceBot::shape() const
{
    if (m_paceRider)
        return {};
    quint32 letters = 2166136261U;   // the same on every computer, unlike qHash
    for (const QChar letter : m_name)
        letters = (letters ^ letter.unicode()) * 16777619U;
    RiderShape shape = RiderShape::ofBot(isWoman(), (letters >> 8U) % 101U / 100.0, (letters >> 18U) % 101U / 100.0);
    shape.glasses = RiderShape::glassesOf(static_cast<int>((letters >> 25U) % 6U));   // half of them wear some
    return shape;
}

QVector<RaceBot> RaceBot::field(const FieldSettings &settings, quint32 seed, double riderKg)
{
    QRandomGenerator random(seed);
    const auto massKg = [&random, riderKg] { return riderKg - 3.0 + random.generateDouble() * 6.0; };
    const int count = std::clamp(settings.count, 0, kMaxBots);
    const double low = std::min(settings.minWattsPerKg, settings.maxWattsPerKg);
    const double high = std::max(settings.minWattsPerKg, settings.maxWattsPerKg);

    // Real first names, shuffled, so the standings read like a bunch of people.
    static const char *const kNames[] = {   // isWoman() knows which are women
        "Ana", "Ben", "Carla", "Dev", "Elio", "Fatou", "Gus", "Hana", "Ivo", "Jade", "Kenji", "Lena",
        "Milo", "Nora", "Omar", "Pia", "Quinn", "Rui", "Sara", "Tom", "Uma", "Vic", "Wen", "Xavi",
        "Yara", "Zoe", "Amir", "Bea", "Chloe", "Dario", "Emma", "Finn", "Greta", "Hugo", "Ines",
        "Jonas", "Kira", "Luca", "Maya", "Nico", "Olga", "Pablo", "Rosa", "Sven", "Tara", "Ugo",
        "Vera", "Will", "Yuki", "Zara"};
    QVector<QString> names;
    for (const char *name : kNames)
        names.append(QString::fromLatin1(name));
    for (qsizetype index = names.size() - 1; index > 0; --index)
        std::swap(names[index], names[random.bounded(static_cast<int>(index + 1))]);

    QVector<RaceBot> bots;
    const int pace = count >= 3 ? static_cast<int>(std::lround(count * 0.3)) : 0;
    const double paceWattsPerKg = std::clamp(settings.paceWattsPerKg, low, high);
    const int others = count - pace;
    for (int index = 0; index < count; ++index) {
        const double wattsPerKg = index < pace ? paceWattsPerKg
            : others == 1 ? (low + high) / 2.0
                          : low + (high - low) * (index - pace) / (others - 1);
        // The pace group shares one build (your weight, give or take 1 kg), so at the same
        // W/kg they push the same watts and stay together; at different weights
        // the heavier ones would ride away on the flat.
        const double mass = index < pace ? riderKg - 1.0 + random.generateDouble() * 2.0 : massKg();
        bots.append(RaceBot(names.at(index % names.size()), wattsPerKg, mass, random.generate()));
    }
    if (settings.rival) {
        RaceBot rival(QCoreApplication::translate("RaceBot", "Rival"), settings.paceWattsPerKg, riderKg, random.generate());
        rival.m_rival = true;
        rival.m_reserveJ = kRivalReserveJPerKg * riderKg;
        bots.append(rival);
    }
    if (settings.paceRiderWatts > 0 && riderKg > 0.0) {
        // Your weight, so the same watts give you its speed.
        RaceBot pace(QCoreApplication::translate("RaceBot", "Pacer"), settings.paceRiderWatts / riderKg,
                     riderKg, random.generate());
        pace.m_paceRider = true;
        bots.append(pace);
    }
    return bots;
}
