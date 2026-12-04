#include "racesimulation.h"

#include "racephysics.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
constexpr double kMinGapSpeedMps = 1.0;

// Sitting on a wheel, for every rider. Speed always comes from watts and draft;
// near a wheel a rider may only ease off (soft-pedal, or feather the brakes) to
// stay behind it instead of running past. Nobody is ever pushed along, so too
// few watts means slipping back.
constexpr double kWheelGapM = 1.5;
constexpr double kOnWheelGapM = 1.0;      // where a wheel gives its full draft
constexpr double kPowerSmoothingSec = 3.0;
constexpr double kHoldRangeM = 15.0;      // ease off early enough to arrive smoothly
constexpr double kEnoughToPass = 1.08;    // of the watts their speed takes without draft
constexpr double kMinHoldWatts = 20.0;    // nearly coasting downhill: plain physics
constexpr double kLettingGoMps = 0.15;    // a wheel this much slower than one further up is losing it
constexpr double kLostWheelM = 3.0;        // ...and it has really opened a gap
constexpr double kLetGoM = 6.0;           // a gap that wide is let go, however slowly it opened
constexpr double kGapPull = 0.06;         // 1/s^2
constexpr double kSpeedPull = 0.5;        // 1/s
constexpr double kMaxEaseOff = 0.6;       // m/s^2
}

RaceSimulation::RaceSimulation(RaceCourse course, QString yourName, double yourRiderKg, double yourBikeKg,
                               double referenceCda)
    : m_course(std::move(course)), m_referenceCda(referenceCda)
{
    Rider you;
    you.name = std::move(yourName);
    you.isYou = true;
    you.riderKg = yourRiderKg;
    you.massKg = yourRiderKg + yourBikeKg;
    you.cda = RacePhysics::cdaForWeight(referenceCda, yourRiderKg);
    you.distanceM = gridDistanceM(0);
    m_riders.append(you);
}

void RaceSimulation::rideOn(RaceCourse road)
{
    m_course = std::move(road);
    Rider you = m_riders.constFirst();
    you.finishTimeSec.reset();
    you.draftingBehind = -1;
    you.draftReduction = 0.0;
    you.powerSaving = 0.0;
    you.ridersSheltering = 0;
    m_riders = {you};
    m_bots.clear();
    m_smoothedPowerW.resize(1);
    m_bestRide.reset();
    m_climbGhosts.clear();
    m_climbStartSec.clear();
}

void RaceSimulation::setYourPower(double watts)
{
    m_yourPowerW = watts;
    if (!m_riders.constFirst().finishTimeSec)
        m_riders.first().powerW = watts;
}

void RaceSimulation::addBot(const RaceBot &bot)
{
    Rider rider;
    rider.name = bot.name();
    rider.riderKg = bot.massKg();
    rider.ftpWattsPerKg = bot.wattsPerKg();
    rider.massKg = bot.massKg() + you().massKg - you().riderKg;
    rider.cda = RacePhysics::cdaForWeight(m_referenceCda, bot.massKg());
    rider.powerW = bot.wattsPerKg() * bot.massKg();   // on the start line, before the first step
    const int slot = static_cast<int>(m_bots.size());
    rider.distanceM = gridDistanceM(slot);
    m_riders.first().distanceM = gridDistanceM((slot / kGridAcross + 1) * kGridAcross);
    m_riders.append(rider);
    m_bots.append(bot);
}

void RaceSimulation::lineUp(int yourSlot)
{
    const int riders = static_cast<int>(m_riders.size());
    yourSlot = std::clamp(yourSlot, 0, riders - 1);
    m_riders.first().distanceM = gridDistanceM(yourSlot);
    for (int bot = 1; bot < riders; ++bot) {
        const int slot = bot - 1;
        m_riders[bot].distanceM = gridDistanceM(slot < yourSlot ? slot : slot + 1);
    }
}

void RaceSimulation::updateDrafting()
{
    for (Rider &rider : m_riders) {
        QVector<double> gaps;
        double nearestGap = RacePhysics::kDraftRangeM + 1.0;
        rider.draftingBehind = -1;
        for (int other = 0; other < m_riders.size(); ++other) {
            const Rider &ahead = m_riders.at(other);
            if (&ahead == &rider || ahead.finishTimeSec)
                continue;
            const double gap = ahead.distanceM - rider.distanceM;
            if (gap <= 0.0 || gap > RacePhysics::kDraftRangeM)
                continue;
            gaps.append(gap);
            if (gap < nearestGap) {
                nearestGap = gap;
                rider.draftingBehind = other;
            }
        }
        rider.draftReduction = RacePhysics::draftReduction(gaps);
        rider.ridersSheltering = static_cast<int>(gaps.size());
    }
}

double RaceSimulation::speedAfter(int riderIndex, double watts, double dtSec, double grade) const
{
    const Rider &me = m_riders.at(riderIndex);
    const double smoothedW = m_smoothedPowerW.at(riderIndex);
    const double plain = RacePhysics::stepSpeed(me.speedMps, watts, me.massKg, me.cda, grade,
                                                me.draftReduction, dtSec);
    QVector<int> wheelsAhead;
    for (int index = 0; index < m_riders.size(); ++index) {
        const double gapAhead = m_riders.at(index).distanceM - me.distanceM;
        if (index != riderIndex && gapAhead > 0.0 && gapAhead <= kHoldRangeM && !m_riders.at(index).finishTimeSec)
            wheelsAhead.append(index);
    }
    if (wheelsAhead.isEmpty())
        return plain;
    std::sort(wheelsAhead.begin(), wheelsAhead.end(), [this](int left, int right) {
        return m_riders.at(left).distanceM < m_riders.at(right).distanceM;
    });
    const auto wattsAtSpeedOf = [&](const Rider &rider, double draft) {
        return RacePhysics::steadyPower(rider.speedMps, me.massKg, me.cda, grade, draft);
    };
    // On that wheel you are sheltered by everyone ahead of it too.
    const auto wattsOnWheelOf = [&](const Rider &rider) {
        QVector<double> gaps;
        for (const int index : std::as_const(wheelsAhead))
            if (m_riders.at(index).distanceM >= rider.distanceM)
                gaps.append(m_riders.at(index).distanceM - rider.distanceM + kOnWheelGapM);
        return wattsAtSpeedOf(rider, RacePhysics::draftReduction(gaps));
    };
    // The nearest wheel, unless it is letting a faster one go whose draft these
    // watts fully cover (a wheel you would lose again is not worth leaving this one for).
    int chosen = wheelsAhead.constFirst();
    for (const int candidate : std::as_const(wheelsAhead)) {
        const double openedM = m_riders.at(candidate).distanceM - m_riders.at(chosen).distanceM;
        const bool lettingGo = (m_riders.at(candidate).speedMps > m_riders.at(chosen).speedMps + kLettingGoMps
                                && openedM > kLostWheelM)
                               || openedM > kLetGoM;
        if (lettingGo && smoothedW >= wattsOnWheelOf(m_riders.at(candidate)))
            chosen = candidate;
    }
    const Rider &wheel = m_riders.at(chosen);
    if (wattsOnWheelOf(wheel) < kMinHoldWatts || smoothedW > kEnoughToPass * wattsAtSpeedOf(wheel, 0.0))
        return plain;
    const double gap = wheel.distanceM - me.distanceM;
    const double accel = std::max(kGapPull * (gap - kWheelGapM) + kSpeedPull * (wheel.speedMps - me.speedMps),
                                  -kMaxEaseOff);
    return std::clamp(me.speedMps + accel * dtSec, 0.0, plain);
}

void RaceSimulation::step(double dtSec)
{
    if (dtSec <= 0.0)
        return;
    updateDrafting();
    m_smoothedPowerW.resize(m_riders.size());
    const double total = m_course.totalDistanceM();
    for (int index = 0; index < m_riders.size(); ++index) {
        Rider &rider = m_riders[index];
        if (rider.finishTimeSec)
            continue;
        const double grade = m_course.gradeAt(std::max(0.0, rider.distanceM));
        const double watts = rider.isYou ? m_yourPowerW
                                         : m_bots[index - 1].nextPower(grade, dtSec, total - rider.distanceM);
        m_smoothedPowerW[index] += (watts - m_smoothedPowerW.at(index)) * std::min(1.0, dtSec / kPowerSmoothingSec);
        const double nextSpeed = speedAfter(index, watts, dtSec, grade);
        rider.powerW = rider.isYou
            ? watts
            : std::min(watts, RacePhysics::powerForStep(rider.speedMps, nextSpeed, rider.massKg, rider.cda, grade,
                                                        rider.draftReduction, dtSec));
        rider.speedMps = nextSpeed;
        rider.powerSaving = RacePhysics::powerSaving(rider.speedMps, rider.massKg, rider.cda,
                                                     grade, rider.draftReduction);
        const double before = rider.distanceM;
        rider.distanceM += rider.speedMps * dtSec;
        double after = rider.distanceM;
        double endSec = m_elapsedSec + dtSec;
        if (rider.distanceM >= total) {
            const double share = rider.speedMps > 0.0 ? (total - before) / (rider.speedMps * dtSec) : 1.0;
            rider.finishTimeSec = m_elapsedSec + std::clamp(share, 0.0, 1.0) * dtSec;
            rider.distanceM = total;
            after = total;
            endSec = *rider.finishTimeSec;
        }
        if (rider.isYou)
            noteYourProgress(before, after, m_elapsedSec, endSec);
    }
    m_elapsedSec += dtSec;
}

void RaceSimulation::noteYourProgress(double fromM, double toM, double fromSec, double toSec)
{
    const auto at = [&](double sec) {
        return toSec > fromSec ? fromM + (toM - fromM) * (sec - fromSec) / (toSec - fromSec) : toM;
    };
    const auto when = [&](double distanceM) {
        return toM > fromM ? fromSec + (toSec - fromSec) * (distanceM - fromM) / (toM - fromM) : toSec;
    };
    if (m_yourTrack.isEmpty())
        m_yourTrack.append(static_cast<float>(fromM));
    while (static_cast<double>(m_yourTrack.size()) <= toSec)
        m_yourTrack.append(static_cast<float>(at(static_cast<double>(m_yourTrack.size()))));

    const QVector<RaceCourse::NamedClimb> &climbs = m_course.climbs();
    m_climbStartSec.resize(climbs.size());
    for (int index = 0; index < climbs.size(); ++index) {
        const RaceCourse::NamedClimb &climb = climbs.at(index);
        if (fromM < climb.startM && toM >= climb.startM)
            m_climbStartSec[index] = when(climb.startM);
        const std::optional<double> startedAt = m_climbStartSec.at(index);
        if (startedAt && fromM < climb.endM() && toM >= climb.endM()) {
            const double seconds = when(climb.endM()) - *startedAt;
            const auto distanceAt = [&](double sec) {
                const auto second = static_cast<qsizetype>(std::floor(sec));
                if (sec >= fromSec || second + 1 >= m_yourTrack.size())
                    return at(std::max(sec, fromSec));
                const double share = sec - static_cast<double>(second);
                return static_cast<double>(m_yourTrack.at(second))
                    + share * static_cast<double>(m_yourTrack.at(second + 1) - m_yourTrack.at(second));
            };
            QVector<float> track;
            for (int second = 0; second <= static_cast<int>(seconds); ++second)
                track.append(static_cast<float>(std::clamp(distanceAt(*startedAt + second) - climb.startM, 0.0, climb.lengthM)));
            m_climbEfforts.append({index, seconds, track});
            m_climbStartSec[index].reset();
        }
    }
}

std::optional<double> RaceSimulation::bestRideGapSec() const
{
    if (!m_bestRide)
        return std::nullopt;
    const Rider &me = you();
    const double yourSec = me.finishTimeSec.value_or(m_elapsedSec);
    const std::optional<double> bestSec = m_bestRide->timeAt(me.distanceM);
    if (!bestSec)
        return std::nullopt;
    return yourSec - *bestSec;
}

const RaceGhost *RaceSimulation::activeClimbGhost(double *footM, double *startedAtSec) const
{
    const std::optional<OnClimb> on = onClimb();
    if (!on)
        return nullptr;
    const RaceCourse::NamedClimb &climb = m_course.climbs().at(on->climb);
    const auto ghost = m_climbGhosts.constFind(climb.key);
    if (ghost == m_climbGhosts.constEnd())
        return nullptr;
    *footM = climb.startM;
    *startedAtSec = on->startedAtSec;
    return &*ghost;
}

std::optional<double> RaceSimulation::ghostDistanceM(double aheadSec) const
{
    double footM = 0.0;
    double startedAtSec = 0.0;
    const RaceGhost *ghost = activeClimbGhost(&footM, &startedAtSec);
    if (!ghost)
        return std::nullopt;
    return footM + ghost->distanceAt(m_elapsedSec + aheadSec - startedAtSec);
}

std::optional<double> RaceSimulation::climbGhostGapSec() const
{
    double footM = 0.0;
    double startedAtSec = 0.0;
    const RaceGhost *ghost = activeClimbGhost(&footM, &startedAtSec);
    if (!ghost)
        return std::nullopt;
    const std::optional<double> ghostSec = ghost->timeAt(you().distanceM - footM);
    if (!ghostSec)
        return std::nullopt;
    return m_elapsedSec - startedAtSec - *ghostSec;
}

std::optional<RaceSimulation::OnClimb> RaceSimulation::onClimb() const
{
    for (int index = 0; index < m_climbStartSec.size(); ++index) {
        const std::optional<double> startedAt = m_climbStartSec.at(index);
        if (startedAt && you().distanceM < m_course.climbs().at(index).endM())
            return OnClimb{index, *startedAt};
    }
    return std::nullopt;
}

QVector<int> RaceSimulation::standings() const
{
    QVector<int> order(m_riders.size());
    for (int index = 0; index < order.size(); ++index)
        order[index] = index;
    std::stable_sort(order.begin(), order.end(), [this](int left, int right) {
        const Rider &a = m_riders.at(left);
        const Rider &b = m_riders.at(right);
        if (a.finishTimeSec && b.finishTimeSec)
            return *a.finishTimeSec < *b.finishTimeSec;
        if (a.finishTimeSec != b.finishTimeSec)
            return a.finishTimeSec.has_value();
        return a.distanceM > b.distanceM;
    });
    return order;
}

int RaceSimulation::yourPosition() const
{
    return static_cast<int>(standings().indexOf(0)) + 1;
}

double RaceSimulation::gapToYouSec(int riderIndex) const
{
    const Rider &other = m_riders.at(riderIndex);
    const Rider &me = you();
    if (other.finishTimeSec && me.finishTimeSec)
        return *other.finishTimeSec - *me.finishTimeSec;
    const double speed = std::max(kMinGapSpeedMps, me.finishTimeSec ? other.speedMps : me.speedMps);
    return (me.distanceM - other.distanceM) / speed;
}
