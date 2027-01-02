#include "racesimulation.h"

#include "rowingphysics.h"

#include "racephysics.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace {
constexpr double kMinGapSpeedMps = 1.0;

// Sitting on a wheel, for every rider. Speed always comes from watts and draft;
// near a wheel a rider may only ease off, at most to coasting, to stay behind
// it. Nobody brakes to hold a wheel: rolling up faster than that, they come
// alongside and steer round. Nobody is ever pushed along, so too few watts
// means slipping back.
constexpr double kWheelGapM = 2.0;        // front to front: a bike length and a little
constexpr double kBikeLengthM = 1.8;
constexpr double kSideBySideM = 1.0;      // closer than this along the road: beside, not behind
// You ride through the bots and they through you, so their wheel shelters
// you until you are nearly level with it, not only from a bike length back.
constexpr double kYouNoDraftGapM = 0.3;
constexpr double kYouFullDraftGapM = 0.8;
constexpr double kInLineM = 0.75;         // closer than this sideways and you ride into each other
constexpr double kAbreastM = 0.9;         // side by side, a shoulder apart
constexpr double kBridgeRangeM = 40.0;    // a bot this close behind riders digs in to get back on
constexpr double kBridgeEffort = 1.15;
constexpr double kBridgeBelowDraft = 0.2;  // ...while it gets less shelter than this
constexpr double kSteerMps = 0.7;         // how fast a rider moves across the road
constexpr double kSteerEaseSec = 0.8;
constexpr double kPassRoomM = 6.0;        // clear road needed ahead to pull out and pass
constexpr double kShelterSeekM = 12.0;    // a wheel this close ahead is worth moving over for
constexpr double kLaneWeight = 4.0;       // metres of gap a wheel may be further for each metre nearer a bot's lane
constexpr double kPassAfterSec = 3.0;     // a bot; you go as soon as your watts say so
constexpr double kYouPassAfterSec = 2.0;   // on top of your watts smoothed over 3 s: a surge does not pull you out
constexpr double kYouEnoughToPass = 1.15;  // you leave a wheel only when clearly stronger than it needs...
constexpr double kYouPassMarginW = 30.0;
constexpr double kYouFarStronger = 2.0;     // this many times what passing takes: no waiting   // ...and by this much, so an easy descent does not pull you out
constexpr double kYouDropBackMps = 0.4;    // wheels overlapping: you ease back onto the wheel
constexpr int kMaxAbreast = 3;            // more side by side than this and the back one tucks in
constexpr double kTuckEase = 0.3;         // m/s^2 a bot eases off to drop onto a wheel
constexpr double kOnWheelGapM = 1.0;      // where a wheel gives its full draft
constexpr double kPowerSmoothingSec = 3.0;
constexpr double kHoldRangeM = 15.0;      // ease off early enough to arrive smoothly
constexpr double kEnoughToPass = 1.15;    // of the watts their speed takes without draft: clearly stronger
constexpr double kLettingGoMps = 0.15;    // a wheel this much slower than one further up is losing it
constexpr double kLostWheelM = 3.0;        // ...and it has really opened a gap
constexpr double kLetGoM = 6.0;           // a gap that wide is let go, however slowly it opened
constexpr double kGapPull = 0.06;         // 1/s^2
constexpr double kSpeedPull = 0.5;        // 1/s
}

RaceSimulation::RaceSimulation(RaceCourse course, QString yourName, double yourRiderKg, double yourBikeKg,
                               double referenceCda)
    : m_course(std::move(course)), m_referenceCda(referenceCda)
{
    m_finishLineM = m_course.totalDistanceM();
    if (!m_course.isLoop() && !m_course.onWater())
        m_roadOn = m_course.endless(m_finishLineM);
    Rider you;
    you.name = std::move(yourName);
    you.isYou = true;
    you.riderKg = yourRiderKg;
    you.massKg = yourRiderKg + (m_course.onWater() ? RowingPhysics::kSingleScullKg : yourBikeKg);
    you.cda = RacePhysics::cdaForWeight(referenceCda, yourRiderKg);
    you.distanceM = startDistanceM(0);
    you.lateralM = startLateralM(0);
    m_riders.append(you);
}

void RaceSimulation::rideOn(RaceCourse road)
{
    // Everyone rolls on past the line: those who finished before you are as
    // far ahead as their lead (riding easy since; on a loop they really
    // have), and the results stand.
    constexpr double kEasyAfterLineMps = 7.0;
    constexpr double kFurthestAheadM = 600.0;
    m_course = std::move(road);
    Rider &you = m_riders.first();
    m_yourResultSec = you.finishTimeSec;
    you.finishTimeSec.reset();
    m_yourWheel = -1;
    // Up and back: turning round where the road is drawn going on; else straight
    // onto the way down, past where its line folds back on itself.
    const double pastTheTurnM = m_course.onward().isEmpty() ? 20.0 : 0.1;
    if (m_course.isUpAndBack())
        you.distanceM = std::max(you.distanceM, m_finishLineM + pastTheTurnM);
    for (int index = 1; index < m_riders.size(); ++index) {
        Rider &rider = m_riders[index];
        if (!rider.isRemote && rider.finishTimeSec && m_yourResultSec && rider.distanceM <= m_finishLineM) {
            const double leadSec = std::max(0.0, *m_yourResultSec - *rider.finishTimeSec);
            rider.distanceM = m_finishLineM + std::min(kFurthestAheadM, leadSec * kEasyAfterLineMps);
            rider.speedMps = std::min(rider.speedMps, kEasyAfterLineMps + 2.0);
        }
    }
    for (Rider &rider : m_riders) {
        rider.draftingBehind = -1;
        rider.draftReduction = 0.0;
        rider.powerSaving = 0.0;
        rider.ridersSheltering = 0;
    }
    m_rollingOn = true;
    m_bestRide.reset();
    m_climbGhosts.clear();
    m_climbStartSec.clear();
}

std::optional<double> RaceSimulation::resultSec(int riderIndex) const
{
    const Rider &rider = m_riders.at(riderIndex);
    return rider.isYou && !rider.finishTimeSec ? m_yourResultSec : rider.finishTimeSec;
}

void RaceSimulation::setYourPower(double watts)
{
    m_yourPowerW = watts;
    if (!m_riders.constFirst().finishTimeSec)
        m_riders.first().powerW = watts;
}

void RaceSimulation::setPaceRiderTarget(double watts)
{
    m_paceTargetW = watts;
}

double RaceSimulation::paceRiderWatts(const Rider &rider) const
{
    const double ownWatts = rider.ftpWattsPerKg * rider.riderKg;
    if (m_paceTargetW <= 0.0)
        return ownWatts;
    constexpr double kAheadM = 3.0;
    constexpr double kPerM = 0.01;
    constexpr double kMostCorrection = 0.15;
    const double tooFarM = rider.distanceM - you().distanceM - kAheadM;
    return m_paceTargetW * (1.0 - std::clamp(tooFarM * kPerM, -kMostCorrection, kMostCorrection));
}

int RaceSimulation::paceRiderShownWatts(int riderIndex) const
{
    const Rider &rider = m_riders.at(riderIndex);
    return qRound(m_paceTargetW > 0.0 ? m_paceTargetW : rider.ftpWattsPerKg * rider.riderKg);
}

void RaceSimulation::addBot(const RaceBot &bot)
{
    Rider rider;
    rider.name = bot.name();
    rider.isPaceRider = bot.isPaceRider();
    rider.shape = bot.shape();
    rider.riderKg = bot.massKg();
    rider.ftpWattsPerKg = bot.wattsPerKg();
    rider.massKg = bot.massKg() + (m_course.onWater() ? RowingPhysics::kSingleScullKg : you().massKg - you().riderKg);
    rider.cda = RacePhysics::cdaForWeight(m_referenceCda, bot.massKg());
    rider.powerW = bot.wattsPerKg() * bot.massKg();   // on the start line, before the first step
    const int slot = static_cast<int>(m_bots.size());
    // On water you keep the middle lane, the boats beside you either side.
    const int botSlot = m_course.onWater() ? slot + 1 : slot;
    rider.distanceM = startDistanceM(botSlot);
    rider.lateralM = startLateralM(botSlot);
    if (!m_course.onWater()) {
        const int yourSlot = (slot / kGridAcross + 1) * kGridAcross;
        m_riders.first().distanceM = gridDistanceM(yourSlot);
        m_riders.first().lateralM = gridLateralM(yourSlot);
    }
    m_riders.append(rider);
    m_bots.append(bot);
}

int RaceSimulation::addRemoteRider(const QString &name, double riderKg, const RiderShape &shape)
{
    // A bot's slot holds their place on the grid; the power is theirs.
    // Only before the start: someone joining later does not send you back to it.
    const Rider you = m_riders.constFirst();
    RaceBot placeholder(name, 0.0, riderKg, 0);
    addBot(placeholder);
    Rider &rider = m_riders.last();
    if (m_elapsedSec > 0.0 || you.joinedLate) {
        m_riders.first() = you;
        rider.distanceM = you.distanceM;
        rider.speedMps = you.speedMps;
    }
    rider.isRemote = true;
    rider.shape = shape;
    rider.powerW = 0.0;
    const int index = static_cast<int>(m_riders.size()) - 1;
    m_remote.insert(index, {});
    return index;
}

void RaceSimulation::setRemoteRider(int index, double watts, double distanceM, double ageSec,
                                    std::optional<double> speedMps, std::optional<double> lateralM, double accelMps2)
{
    auto report = m_remote.find(index);
    if (report == m_remote.end())
        return;
    report->watts = std::max(0.0, watts);
    if (m_keepTogether && !report->carried)
        return;   // drawn beside you, wherever their own ride has got to
    Rider &rider = m_riders[index];
    const Moving now = movedOn({distanceM, speedMps.value_or(rider.speedMps), accelMps2}, std::max(0.0, ageSec));
    report->offsetM = now.distanceM - rider.distanceM;
    report->speedOffsetMps.reset();
    if (speedMps)
        report->speedOffsetMps = now.speedMps - rider.speedMps;
    report->lateralM = lateralM;
    report->theirMps = speedMps ? now.speedMps : 0.0;
    report->theirMps2 = now.accelMps2;
    // Just joined, or back after a while: there at once, not racing past everyone to get there.
    constexpr double kFarOffM = 40.0;
    if (rider.away || std::exchange(report->justBack, false) || std::abs(report->offsetM) > kFarOffM)
        putInPlace(rider, *report);
}

void RaceSimulation::setRemoteAway(int index, bool away)
{
    if (const auto report = m_remote.find(index); report != m_remote.end() && m_riders.at(index).away && !away)
        report->justBack = true;
    m_riders[index].away = away;
}

// A change of speed wears off: nobody goes on speeding up for long.
RaceSimulation::Moving RaceSimulation::movedOn(const Moving &from, double seconds)
{
    constexpr double kWearsOffSec = 3.0;
    const double left = std::exp(-seconds / kWearsOffSec);
    const double gainedMps = from.accelMps2 * kWearsOffSec;
    Moving to;
    to.speedMps = std::max(0.0, from.speedMps + gainedMps * (1.0 - left));
    to.accelMps2 = to.speedMps > 0.0 ? from.accelMps2 * left : 0.0;
    to.distanceM = from.distanceM + std::max(0.0, from.speedMps * seconds + gainedMps * (seconds - kWearsOffSec * (1.0 - left)));
    return to;
}

// What to make up of \a gapM in a step that moves everyone \a movedM: gently, and never riding backwards.
double RaceSimulation::settleM(double gapM, double movedM, double dtSec)
{
    constexpr double kSettleSec = 1.0;
    constexpr double kMostMps = 4.0;
    const double mostM = kMostMps * dtSec;
    return std::clamp(gapM * (1.0 - std::exp(-dtSec / kSettleSec)), -std::min(mostM, movedM), mostM);
}

// Towards where a rider says they are: soon, but not at a speed nobody rides.
double RaceSimulation::catchUpM(double offM, double dtSec)
{
    constexpr double kCatchUpSec = 0.6;
    constexpr double kMostMps = 10.0;
    return std::clamp(offM * std::min(1.0, dtSec / kCatchUpSec), -kMostMps * dtSec, kMostMps * dtSec);
}

void RaceSimulation::setRemoteCarried(int index, bool carried)
{
    if (const auto report = m_remote.find(index); report != m_remote.end())
        report->carried = carried;
}

void RaceSimulation::moveCarried(int index, double dtSec)
{
    constexpr double kAcrossSec = 0.5;
    Rider &rider = m_riders[index];
    RemoteReport &report = m_remote[index];
    rider.powerW = report.watts;
    const Moving moved = movedOn({0.0, report.theirMps, report.theirMps2}, dtSec);
    report.theirMps = rider.speedMps = moved.speedMps;
    report.theirMps2 = moved.accelMps2;
    const double moveM = std::max(-moved.distanceM, catchUpM(report.offsetM, dtSec));
    report.offsetM -= moveM;
    rider.distanceM += moved.distanceM + moveM;
    if (!report.lateralM)
        return;
    // They rode round the others as they saw them, which is not quite where everyone is here.
    const double acrossM = m_keepTogether ? lineRoundOthers(index, *report.lateralM).value_or(*report.lateralM) : *report.lateralM;
    rider.lateralM += (acrossM - rider.lateralM) * (1.0 - std::exp(-dtSec / kAcrossSec));
}

// Passing at clearly another speed: the line nearest \a wantedM that clears everyone on the way.
// Nobody to pass: nullopt.
std::optional<double> RaceSimulation::lineRoundOthers(int riderIndex, double wantedM) const
{
    constexpr double kFasterMps = 2.0;
    constexpr double kLookAheadSec = 4.0;
    constexpr double kLevelM = 2.0;
    constexpr double kStepM = 0.1;
    const Rider &me = m_riders.at(riderIndex);
    QVector<double> taken;
    for (int other = 0; other < m_riders.size(); ++other) {
        const Rider &rider = m_riders.at(other);
        if (other == riderIndex || outOfRace(rider) || !(rider.isRemote || rider.isYou))
            continue;
        const double gapM = roadGapM(me, rider);
        const double closingMps = gapM >= 0.0 ? me.speedMps - rider.speedMps : rider.speedMps - me.speedMps;
        // One coming from behind goes round you by themselves, unless they are only carried along.
        const bool theyGoRound = gapM < 0.0 && me.isYou && !isCarried(other);
        const bool meeting = closingMps > kFasterMps && !theyGoRound && std::abs(gapM) < closingMps * kLookAheadSec;
        const bool level = std::abs(gapM) < kLevelM && std::abs(me.speedMps - rider.speedMps) > kFasterMps;
        if (meeting || level)
            taken.append(rider.lateralM);
    }
    if (taken.isEmpty())
        return std::nullopt;
    // Counting from where they are too: once on the way round one side, they do not turn back for the other.
    std::optional<double> best;
    double bestM = 0.0;
    constexpr int kSteps = static_cast<int>(2.0 * kRoadHalfWidthM / kStepM);
    for (int step = 0; step <= kSteps; ++step) {
        const double lineM = -kRoadHalfWidthM + step * kStepM;
        const double awayM = 1.1 * std::abs(lineM - wantedM) + std::abs(lineM - me.lateralM);
        if ((!best || awayM < bestM) && std::ranges::all_of(taken, [lineM](double theirs) { return std::abs(lineM - theirs) >= kAbreastM; })) {
            best = lineM;
            bestM = awayM;
        }
    }
    return best;
}

void RaceSimulation::joinLate(double distanceM, double lateralM, double speedMps, int behind)
{
    // Everyone else where they are now, not still on their way there.
    for (auto report = m_remote.begin(); report != m_remote.end(); ++report)
        putInPlace(m_riders[report.key()], *report);
    Rider &you = m_riders.first();
    you.distanceM = distanceM;
    if (!m_course.onWater())   // a boat keeps its lane
        you.lateralM = lateralM;
    you.speedMps = speedMps;
    you.joinedLate = true;
    m_joinedAtM = distanceM;
    m_heldBehind = behind;
    if (behind > 0)
        m_heldGapM = m_riders.at(behind).distanceM - distanceM;
    m_bestRide.reset();
}

void RaceSimulation::putInPlace(Rider &rider, RemoteReport &report) const
{
    rider.distanceM += std::exchange(report.offsetM, 0.0);
    rider.speedMps += report.speedOffsetMps.value_or(0.0);
    if (report.speedOffsetMps)
        report.speedOffsetMps = 0.0;
    if (report.lateralM && !m_course.onWater())
        rider.lateralM = *report.lateralM;
}

double RaceSimulation::groupBehindM(int place)
{
    constexpr double kRowM = 2.3;
    constexpr double kStaggerM = 0.5;
    const int row = (place + 1) / 2;
    return row * kRowM + (place > 0 && place % 2 == 0 ? kStaggerM : 0.0);
}

double RaceSimulation::groupLateralM(int place)
{
    constexpr double kHalfApartM = 0.55;
    return place == 0 ? 0.0 : place % 2 == 0 ? kHalfApartM : -kHalfApartM;
}

double RaceSimulation::groupBehindNowM(int place) const
{
    return groupBehindM(place) - (place > 0 ? 0.25 * std::sin(m_sharedSec * 0.23 + place * 1.7) : 0.0);
}

double RaceSimulation::groupLateralNowM(int place) const
{
    return groupLateralM(place) + 0.15 * std::sin(m_sharedSec * 0.17 + place * 2.3);
}

void RaceSimulation::moveWithGroup(Moving &front, double dtSec)
{
    constexpr double kFarOffM = 60.0;
    Rider &me = m_riders.first();
    me.powerW = m_yourPowerW;
    me.powerSaving = 0.0;
    std::ranges::fill(m_climbStartSec, std::nullopt);
    const double frontWasM = front.distanceM;
    front = movedOn(front, dtSec);
    const double movedM = front.distanceM - frontWasM;
    const double behindM = m_course.onWater() ? 0.0 : groupBehindNowM(static_cast<int>(std::max<qsizetype>(0, m_groupOrder.indexOf(0))));
    if (const double offM = frontWasM - behindM - me.distanceM; std::abs(offM) > kFarOffM) {   // back after a pause, or a lost connection
        me.distanceM += offM;
        m_joinedAtM += offM;
    }
    const double before = me.distanceM;
    me.speedMps = front.speedMps;
    me.distanceM += movedM + settleM(frontWasM - behindM - before, movedM, dtSec);
    noteYourProgress(before, me.distanceM, m_elapsedSec, m_elapsedSec + dtSec);
    std::ranges::fill(m_climbStartSec, std::nullopt);
}

// Two abreast behind whoever is at the front, each swaying a little of their own. On
// water: in the lanes either side of yours, a little ahead.
void RaceSimulation::placeGroup(double dtSec)
{
    constexpr double kSettleSec = 2.0;
    constexpr double kFirstBoatsM = 20.0;   // beside you they would be out of the picture
    constexpr double kBoatRowM = 25.0;
    Rider &me = m_riders.first();
    const double share = 1.0 - std::exp(-dtSec / kSettleSec);
    int others = 0;
    for (int index = 1; index < m_riders.size(); ++index)
        others += m_riders.at(index).isRemote && !m_riders.at(index).away && !isCarried(index) ? 1 : 0;
    const auto placeOf = [this](int index, int unlisted) {
        const qsizetype listed = m_groupOrder.indexOf(index);
        return listed < 0 ? unlisted : static_cast<int>(listed);
    };
    const int yourPlace = placeOf(0, others);
    if (!m_course.onWater())
        me.lateralM += (groupLateralNowM(yourPlace) - me.lateralM) * share;
    // From the front itself, not from you: an error of yours is not theirs too.
    const double frontM = m_front ? m_front->distanceM : me.distanceM + groupBehindNowM(yourPlace);
    int place = 0;
    for (int index = 1; index < m_riders.size(); ++index) {
        Rider &rider = m_riders[index];
        if (!rider.isRemote || rider.away || isCarried(index))
            continue;
        const int theirPlace = placeOf(index, place);
        double ahead = frontM - groupBehindNowM(theirPlace) - me.distanceM;
        double lateral = groupLateralNowM(theirPlace);
        if (m_course.onWater()) {
            const int lane = place % (kMaxLanes - 1);
            const int row = place / (kMaxLanes - 1);
            ahead = kFirstBoatsM + row * kBoatRowM + 0.6 * std::sin(m_elapsedSec * 0.23 + index * 1.7);
            lateral = me.lateralM + laneLateralM(lane + 1);
        }
        const double gap = rider.distanceM - me.distanceM;
        constexpr double kFarOffM = 50.0;   // you have just joined them: there at once
        const bool atOnce = std::exchange(m_remote[index].justBack, false) || std::abs(ahead - gap) > kFarOffM;
        rider.distanceM += atOnce ? ahead - gap : settleM(ahead - gap, me.speedMps * dtSec, dtSec);
        rider.lateralM += (lateral - rider.lateralM) * share;
        rider.speedMps = me.speedMps;
        rider.powerW = m_remote.value(index).watts;
        ++place;
    }
}

void RaceSimulation::lineUp(int yourSlot)
{
    const int riders = static_cast<int>(m_riders.size());
    yourSlot = std::clamp(yourSlot, 0, riders - 1);
    m_riders.first().distanceM = startDistanceM(yourSlot);
    m_riders.first().lateralM = startLateralM(yourSlot);
    for (int bot = 1; bot < riders; ++bot) {
        const int slot = bot - 1 < yourSlot ? bot - 1 : bot;
        m_riders[bot].distanceM = startDistanceM(slot);
        m_riders[bot].lateralM = startLateralM(slot);
    }
}

// Where across the road a bot likes to ride when nothing else decides it,
// so a bunch rides a few abreast rather than in one long line. You have no
// lane: you follow the wheel you are on.
// On a loop, riders a lap or more apart meet on the road: their gap there is
// the shorter way round the lap.
double RaceSimulation::startDistanceM(int slot) const
{
    return m_course.onWater() ? 0.0 : gridDistanceM(slot);
}

double RaceSimulation::startLateralM(int slot) const
{
    return m_course.onWater() ? laneLateralM(slot) : gridLateralM(slot);
}

double RaceSimulation::roadGapM(const Rider &from, const Rider &to) const
{
    const double gap = to.distanceM - from.distanceM;
    if (!m_course.isLoop())
        return gap;
    const double lapM = m_course.lapDistanceM();
    return gap - lapM * std::round(gap / lapM);
}

double RaceSimulation::laneOf(int riderIndex)
{
    static constexpr std::array<double, 5> kLanesM{0.0, -1.2, 1.2, -0.6, 0.6};
    return riderIndex == 0 ? 0.0 : kLanesM.at(static_cast<std::size_t>(riderIndex) % kLanesM.size());
}

// Where across the road the riders around one are, as a school of fish
// sees its neighbours: those nearer along the road count more. None near: none.
// For a bot, only the bots: you never move a bot.
std::optional<double> RaceSimulation::groupCentreFor(int riderIndex) const
{
    constexpr double kBunchM = 25.0;
    const Rider &me = m_riders.at(riderIndex);
    double weighted = 0.0;
    double weights = 0.0;
    for (int other = 0; other < m_riders.size(); ++other) {
        const Rider &rider = m_riders.at(other);
        const double apart = std::abs(roadGapM(me, rider));
        // A bot never moves for you: it keeps to the bots around it.
        if (other == riderIndex || outOfRace(rider) || apart >= kBunchM || (!me.isYou && rider.isYou))
            continue;
        const double weight = 1.0 - apart / kBunchM;
        weighted += weight * rider.lateralM;
        weights += weight;
    }
    if (weights < 0.3)
        return std::nullopt;
    // The whole bunch drifts across the road together, the sway running back
    // through it like a wave through a school.
    constexpr double kSwayM = 0.9;
    const double sway = kSwayM * std::sin(m_elapsedSec * 0.04 - me.distanceM * 0.005);
    constexpr double kKeepOffEdgeM = 1.6;
    return std::clamp(0.3 * weighted / weights + 0.7 * sway, -(kRoadHalfWidthM - kKeepOffEdgeM), kRoadHalfWidthM - kKeepOffEdgeM);
}

// A bot's lane within its bunch: its place in a tight few-abreast pack round
// the bunch's middle, wherever that is on the road. Alone: its own lane.
double RaceSimulation::groupLaneOf(int riderIndex) const
{
    constexpr double kPackedShare = 0.35;
    const std::optional<double> centre = groupCentreFor(riderIndex);
    return centre ? *centre + kPackedShare * laneOf(riderIndex) : laneOf(riderIndex);
}

bool RaceSimulation::inLine(int riderIndex, int otherIndex) const
{
    return std::abs(m_riders.at(riderIndex).lateralM - m_riders.at(otherIndex).lateralM) < kInLineM;
}

// A wheel shelters you when it is in front of you on the road, not beside you:
// its draft fades with the gap behind it (measured from a bike length back)
// and with how far to one side of it you ride.
void RaceSimulation::updateDrafting()
{
    for (Rider &rider : m_riders)
        rider.shelterToYou = 0.0;
    if (m_course.onWater() || m_keepTogether) {   // each boat in its own lane, or drawn side by side: nobody sheltered
        for (Rider &rider : m_riders) {
            rider.draftReduction = 0.0;
            rider.draftingBehind = -1;
            rider.ridersSheltering = 0;
        }
        return;
    }
    for (Rider &rider : m_riders) {
        QVector<double> shelters;
        double bestShelter = 0.0;
        rider.draftingBehind = -1;
        rider.ridersSheltering = 0;
        for (int other = 0; other < m_riders.size(); ++other) {
            const Rider &ahead = m_riders.at(other);
            if (&ahead == &rider || outOfRace(ahead) || isOnlyYours(ahead))   // no help your friends don't have
                continue;
            const double gap = roadGapM(rider, ahead);
            if (gap <= 0.0)
                continue;
            // Wheels overlapping (beside, not behind): no shelter, so two riders
            // side by side never pull each other along.
            const double behind = rider.isYou
                ? std::clamp((gap - kYouNoDraftGapM) / (kYouFullDraftGapM - kYouNoDraftGapM), 0.0, 1.0)
                : std::clamp((gap - kSideBySideM) / (kBikeLengthM - kSideBySideM), 0.0, 1.0);
            // You get a wheel's full draft anywhere on its tail, as in Zwift's
            // bunch: with nobody holding you, a draft fading behind the sweet
            // spot would drop you off a wheel your watts can hold.
            constexpr double kStickyTailM = 4.0;
            const double fadeGap = rider.isYou && gap < kStickyTailM ? std::min(gap, kWheelGapM) : gap;
            const double shelter = behind * RacePhysics::draftFade(std::max(0.01, fadeGap - (kWheelGapM - 1.0)))
                * RacePhysics::sideFade(ahead.lateralM - rider.lateralM);
            if (shelter <= 0.0)
                continue;
            shelters.append(shelter);
            ++rider.ridersSheltering;
            if (rider.isYou)
                m_riders[other].shelterToYou = shelter;
            if (shelter > bestShelter) {
                bestShelter = shelter;
                rider.draftingBehind = other;
            }
        }
        rider.draftReduction = rider.isPaceRider ? 0.0 : RacePhysics::draftFromShelters(shelters);
    }
    // Someone on your wheel helps you along a little. Between people only: races against bots are tuned without it.
    const auto isPerson = [](const Rider &rider) { return rider.isYou || rider.isRemote; };
    for (Rider &rider : m_riders) {
        if (!isPerson(rider))
            continue;
        double push = 0.0;
        for (const Rider &follower : std::as_const(m_riders)) {
            const double gap = roadGapM(follower, rider);
            if (&follower == &rider || !isPerson(follower) || outOfRace(follower) || gap <= kYouNoDraftGapM || gap >= kBikeLengthM + 1.0)
                continue;
            const double behind = std::min(1.0, (gap - kYouNoDraftGapM) / (kYouFullDraftGapM - kYouNoDraftGapM));
            push = std::max(push, behind * RacePhysics::frontRiderReduction(gap - kBikeLengthM)
                                      * RacePhysics::sideFade(follower.lateralM - rider.lateralM));
        }
        rider.draftReduction = 1.0 - (1.0 - rider.draftReduction) * (1.0 - push);
    }
}

double RaceSimulation::rollingResistanceOf(const Rider &rider) const
{
    const bool onRoadOn = m_roadOn && !m_course.isLoop() && rider.distanceM > m_finishLineM;
    return (onRoadOn ? *m_roadOn : m_course).rollingResistanceAt(std::max(0.0, rider.distanceM));
}

double RaceSimulation::speedAfter(int riderIndex, double watts, double dtSec, double grade, int *heldBehind,
                                  bool *strongEnough) const
{
    *heldBehind = -1;
    *strongEnough = false;
    const Rider &me = m_riders.at(riderIndex);
    if (m_course.onWater())   // in lanes: nobody's boat holds up another's
        return RowingPhysics::stepSpeed(me.speedMps, watts, me.massKg, dtSec);
    const double smoothedW = m_smoothedPowerW.at(riderIndex);
    const double crr = rollingResistanceOf(me);
    const double plain = RacePhysics::stepSpeed(me.speedMps, watts, me.massKg, me.cda, grade,
                                                me.draftReduction, dtSec, crr);
    const double coasting = std::min(plain, RacePhysics::stepSpeed(me.speedMps, 0.0, me.massKg, me.cda, grade,
                                                                   me.draftReduction, dtSec, crr));
    // Only riders in your line are in your way; one beside the line you ride past.
    // Bots ride through you, as you through them: you shelter them, never hold them.
    QVector<int> wheelsAhead;
    for (int index = 0; index < m_riders.size(); ++index) {
        const double gapAhead = roadGapM(me, m_riders.at(index));
        if (index != riderIndex && gapAhead > 0.0 && gapAhead <= kHoldRangeM && !outOfRace(m_riders.at(index))
            && !m_riders.at(index).isYou && inLine(riderIndex, index))
            wheelsAhead.append(index);
    }
    const bool ridesTheirOwn = me.isRemote && m_remote.value(riderIndex).speedOffsetMps;   // what held them back is in it
    if (wheelsAhead.isEmpty() || me.isPaceRider || ridesTheirOwn)
        return plain;
    std::sort(wheelsAhead.begin(), wheelsAhead.end(), [this, &me](int left, int right) {
        return roadGapM(me, m_riders.at(left)) < roadGapM(me, m_riders.at(right));
    });
    const auto wattsAtSpeedOf = [&](const Rider &rider, double draft) {
        return RacePhysics::steadyPower(rider.speedMps, me.massKg, me.cda, grade, draft, crr);
    };
    // On that wheel you are sheltered by everyone ahead of it in the line too.
    const auto wattsOnWheelOf = [&](const Rider &rider) {
        QVector<double> gaps;
        for (const int index : std::as_const(wheelsAhead))
            if (roadGapM(rider, m_riders.at(index)) >= 0.0)
                gaps.append(roadGapM(rider, m_riders.at(index)) + kOnWheelGapM);
        return wattsAtSpeedOf(rider, RacePhysics::draftReduction(gaps));
    };
    // You, as in Zwift: nobody holds you back; with the watts for more speed
    // you ride on through (updateDrafting() keeps your draft from fading on a wheel's tail).
    if (me.isYou)
        return plain;
    // The nearest wheel, unless it is letting a faster one go whose draft these
    // watts fully cover (a wheel you would lose again is not worth leaving this one for).
    // A gap opening in the line: the rider just in front of it is losing the wheel.
    int chosen = wheelsAhead.constFirst();
    for (qsizetype place = 1; place < wheelsAhead.size(); ++place) {
        const Rider &candidate = m_riders.at(wheelsAhead.at(place));
        const Rider &losing = m_riders.at(wheelsAhead.at(place - 1));
        const double openedM = roadGapM(losing, candidate);
        const bool lettingGo = (candidate.speedMps > losing.speedMps + kLettingGoMps && openedM > kLostWheelM)
                               || openedM > kLetGoM;
        if (lettingGo && smoothedW >= wattsOnWheelOf(candidate))
            chosen = wheelsAhead.at(place);
    }
    const Rider &wheel = m_riders.at(chosen);
    const double gap = roadGapM(me, wheel);
    // Strong enough to ride at the front at this speed, for a few seconds (not
    // just while the wheel eases for a moment): pull out and pass. You, far
    // stronger than that, go at once.
    const double aloneW = RacePhysics::steadyPower(m_smoothedSpeedMps.at(chosen), me.massKg, me.cda, grade, 0.0, crr);
    const double enoughW = me.isYou ? std::max(kYouEnoughToPass * aloneW, aloneW + kYouPassMarginW)
                                    : kEnoughToPass * aloneW;
    *strongEnough = smoothedW > enoughW;
    const bool passing = *strongEnough
                         && (m_strongForSec.at(riderIndex) >= (me.isYou ? kYouPassAfterSec : kPassAfterSec)
                             || (me.isYou && smoothedW > kYouFarStronger * enoughW));
    // Strong enough to ride at the front at this speed: pull out and pass (steer()
    // finds the room). Boxed in, or not that strong: sit on the wheel.
    // Side by side in one line (steer() moves the two apart): no faster than it,
    // and no braking either, or the two would hold each other back in turn.
    // You, come up beside the wheel you were closing on: ease back onto it.
    if (gap < kSideBySideM) {
        if (me.isYou && passing)
            return plain;
        if (me.isYou) {
            *heldBehind = chosen;
            return std::clamp(wheel.speedMps - kYouDropBackMps, coasting, plain);
        }
        return std::clamp(wheel.speedMps, coasting, plain);
    }
    if (passing)
        return plain;
    *heldBehind = chosen;
    const double accel = kGapPull * (gap - kWheelGapM) + kSpeedPull * (wheel.speedMps - me.speedMps);
    return std::clamp(me.speedMps + accel * dtSec, coasting, plain);
}

// Across the road: tuck in behind the wheel you sit on; pull out to pass one
// you are faster than; otherwise move over behind a rider just ahead for the
// shelter, if nobody sits there already. Never sideways into a rider beside you.
// You: straight in behind the nearest wheel within reach for its draft,
// keeping to it unless another is clearly nearer (no swapping between two);
// none near, you drift in with the bunch around you, or alone hold your line.
// Bots never block you (you ride through). Level with a friend you both make
// room: their copy of the app moves them the same way, to the other side.
void RaceSimulation::steerYou(double dtSec)
{
    constexpr double kFromM = 0.3;          // a wheel at least this far ahead
    constexpr double kClearlyNearerM = 2.0;
    constexpr double kLevelM = 1.5;         // wheels overlapping
    Rider &me = m_riders[0];
    // A bike only goes sideways by rolling forward: stopped with a foot down, you stay put.
    constexpr double kMostAcrossPerAlong = 0.25;
    // Behind friends, gently: where you are across the road takes a moment to reach them, and your draft depends on it.
    constexpr double kAmongFriendsMps = 0.3;
    constexpr double kRoomM = 0.6;
    const bool amongFriends = m_yourWheel > 0 && m_yourWheel < m_riders.size() && m_riders.at(m_yourWheel).isRemote;
    double steerMps = std::min(amongFriends ? kAmongFriendsMps : kSteerMps, kMostAcrossPerAlong * me.speedMps);
    if (const std::optional<double> round = lineRoundOthers(0, me.lateralM)) {
        constexpr double kRoundMps = 0.5;   // no faster than the others' screens can follow
        constexpr double kRoundEaseSec = 0.4;
        const double mostM = std::min(kRoundMps, kMostAcrossPerAlong * me.speedMps) * dtSec;
        me.lateralM += std::clamp((*round - me.lateralM) * (1.0 - std::exp(-dtSec / kRoundEaseSec)), -mostM, mostM);
        return;
    }
    double leftEdgeM = -kRoadHalfWidthM, rightEdgeM = kRoadHalfWidthM;   // as far as the friends beside you leave room
    double makeRoomM = 0.0;
    for (int index = 1; index < m_riders.size(); ++index) {
        const Rider &beside = m_riders.at(index);
        const double gap = roadGapM(me, beside);
        if (!beside.isRemote || outOfRace(beside) || std::abs(gap) >= kLevelM)
            continue;
        const double across = me.lateralM - beside.lateralM;
        constexpr double kSameLineM = 0.05;
        const double side = std::abs(across) > kSameLineM ? std::copysign(1.0, across) : std::copysign(1.0, gap);
        makeRoomM += side * std::max(0.0, kRoomM - std::abs(across));
        if (side > 0.0)
            leftEdgeM = std::max(leftEdgeM, std::min(me.lateralM, beside.lateralM + kRoomM));
        else
            rightEdgeM = std::min(rightEdgeM, std::max(me.lateralM, beside.lateralM - kRoomM));
    }
    if (makeRoomM != 0.0) {
        steerMps = std::min(steerMps, kAmongFriendsMps);
        const double eased = makeRoomM * (1.0 - std::exp(-dtSec / kSteerEaseSec));
        me.lateralM = std::clamp(me.lateralM + std::clamp(eased, -steerMps * dtSec, steerMps * dtSec), -kRoadHalfWidthM, kRoadHalfWidthM);
        return;
    }
    auto gapTo = [&](int index) { return roadGapM(me, m_riders.at(index)); };
    auto usable = [&](int index) {
        if (index <= 0 || index >= m_riders.size() || outOfRace(m_riders.at(index)))
            return false;
        const double gap = gapTo(index);
        return gap > kFromM && gap < kShelterSeekM;
    };
    int nearest = -1;
    for (int index = 1; index < m_riders.size(); ++index)
        if (usable(index) && (nearest < 0 || gapTo(index) < gapTo(nearest)))
            nearest = index;
    if (!usable(m_yourWheel) || (nearest >= 0 && gapTo(nearest) < gapTo(m_yourWheel) - kClearlyNearerM))
        m_yourWheel = nearest;
    // No wheel to follow: drift in with the bunch around you, gently, or hold your line alone.
    constexpr double kDriftInSec = 3.0;
    const std::optional<double> bunch = m_yourWheel < 0 ? groupCentreFor(0) : std::nullopt;
    if (m_yourWheel < 0 && !bunch)
        return;
    const double target = std::clamp(bunch ? *bunch : m_riders.at(m_yourWheel).lateralM, -kRoadHalfWidthM, kRoadHalfWidthM);
    const double eased = (target - me.lateralM) * (1.0 - std::exp(-dtSec / (bunch ? kDriftInSec : kSteerEaseSec)));
    me.lateralM = std::clamp(me.lateralM + std::clamp(eased, -steerMps * dtSec, steerMps * dtSec), leftEdgeM, rightEdgeM);
}

void RaceSimulation::steer(int riderIndex, int heldBehind, double dtSec)
{
    Rider &me = m_riders[riderIndex];
    if (me.isYou) {
        steerYou(dtSec);
        return;
    }
    // You and the bots ride through each other: a bot never swerves for you,
    // so the wheel you follow holds its line.
    const auto ignored = [&](int other) {
        return other == riderIndex || m_riders.at(other).isYou || outOfRace(m_riders.at(other));
    };
    const auto isFree = [&](double lateral, double fromGapM, double toGapM) {
        for (int other = 0; other < m_riders.size(); ++other) {
            const Rider &rider = m_riders.at(other);
            if (ignored(other))
                continue;
            const double gap = roadGapM(me, rider);
            if (gap >= fromGapM && gap <= toGapM && std::abs(rider.lateralM - lateral) < kInLineM)
                return false;
        }
        return true;
    };
    const auto nearestFree = [&](double fromGapM, double toGapM) -> std::optional<double> {
        constexpr double kStepM = 0.25;
        constexpr int kSteps = static_cast<int>(2.0 * kRoadHalfWidthM / kStepM);
        // Round on the side of your own lane first, not always the same side.
        const double towardLane = groupLaneOf(riderIndex) >= me.lateralM ? 1.0 : -1.0;
        for (int step = 0; step <= kSteps; ++step)
            for (const double lateral : {me.lateralM + towardLane * step * kStepM, me.lateralM - towardLane * step * kStepM})
                if (std::abs(lateral) <= kRoadHalfWidthM && isFree(lateral, fromGapM, toGapM))
                    return lateral;
        return std::nullopt;
    };

    double target = me.lateralM;
    // Wheels overlapping in one line: move apart, to whichever side has room.
    for (int other = 0; other < m_riders.size(); ++other) {
        const Rider &rider = m_riders.at(other);
        if (ignored(other) || std::abs(roadGapM(me, rider)) >= kSideBySideM || !inLine(riderIndex, other))
            continue;
        const double away = me.lateralM > rider.lateralM || (me.lateralM == rider.lateralM && riderIndex > other) ? 1.0 : -1.0;
        double side = rider.lateralM + away * kAbreastM;
        if (std::abs(side) > kRoadHalfWidthM)
            side = rider.lateralM - away * kAbreastM;
        // Squeezed between two: moving away from one only rides into the
        // other, and back again the next step. Hold the line.
        for (int third = 0; third < m_riders.size(); ++third) {
            const Rider &squeezing = m_riders.at(third);
            if (!ignored(third) && third != other
                && std::abs(roadGapM(me, squeezing)) < kSideBySideM
                && std::abs(squeezing.lateralM - side) < kInLineM) {
                return;
            }
        }
        target = side;
        me.lateralM += std::clamp(target - me.lateralM, -kSteerMps * dtSec, kSteerMps * dtSec);
        me.lateralM = std::clamp(me.lateralM, -kRoadHalfWidthM, kRoadHalfWidthM);
        return;
    }
    // Too many side by side: the back one (a bot) eases off to slot in behind one of them.
    int abreast = 1;
    bool backOfTheRow = true;
    for (int other = 0; other < m_riders.size(); ++other) {
        const Rider &rider = m_riders.at(other);
        if (ignored(other) || std::abs(roadGapM(me, rider)) >= kBikeLengthM)
            continue;
        ++abreast;
        if (roadGapM(me, rider) < 0.0 || (roadGapM(me, rider) == 0.0 && other > riderIndex))
            backOfTheRow = false;
    }
    m_tuckingIn[riderIndex] = heldBehind < 0 && abreast > kMaxAbreast && backOfTheRow;
    if (m_tuckingIn.at(riderIndex)) {
        double bestSideways = 1e9;
        for (int other = 0; other < m_riders.size(); ++other) {
            const Rider &rider = m_riders.at(other);
            const double gap = roadGapM(me, rider);
            if (ignored(other) || gap < 0.0 || gap >= kBikeLengthM
                || !isFree(rider.lateralM, gap - kWheelGapM - kBikeLengthM, gap - 0.1))
                continue;
            if (const double sideways = std::abs(rider.lateralM - me.lateralM); sideways < bestSideways) {
                bestSideways = sideways;
                target = rider.lateralM;
            }
        }
    }
    int blocking = -1;
    for (int other = 0; other < m_riders.size(); ++other) {
        const double gap = roadGapM(me, m_riders.at(other));
        if (!ignored(other) && gap > 0.0 && gap <= kHoldRangeM && inLine(riderIndex, other)
            && (blocking < 0 || gap < roadGapM(me, m_riders.at(blocking))))
            blocking = other;
    }
    if (heldBehind >= 0) {
        // On the wheel, to your lane's side of it as far as its full shelter goes.
        const double wheelLateral = m_riders.at(heldBehind).lateralM;
        target = me.isYou ? wheelLateral
                          : wheelLateral + std::clamp(groupLaneOf(riderIndex) - wheelLateral, -RacePhysics::kFullShelterSidewaysM,
                                                      RacePhysics::kFullShelterSidewaysM);
    } else if (m_tuckingIn.at(riderIndex)) {
        // target set above
    } else if (blocking >= 0) {
        if (const std::optional<double> room = nearestFree(-kBikeLengthM, kPassRoomM))
            target = *room;
    } else {
        // Nobody in front in your line: a rider ahead with an empty wheel, for
        // a bot the nearer its lane the better, sitting to that side of it
        // within its shelter. No wheel worth it: a bot rides its place in the bunch,
        // or alone holds its line.
        const double lane = me.isYou ? me.lateralM : groupLaneOf(riderIndex);
        const double laneWeight = me.isYou ? 0.0 : kLaneWeight;
        const double leanM = me.isYou ? 0.0 : RacePhysics::kFullShelterSidewaysM;
        if (!me.isYou && groupCentreFor(riderIndex))
            target = lane;   // at the front: its place in the bunch
        double bestScore = kShelterSeekM;
        for (int other = 0; other < m_riders.size(); ++other) {
            const Rider &ahead = m_riders.at(other);
            const double gap = roadGapM(me, ahead);
            if (other == riderIndex || outOfRace(ahead) || gap <= kBikeLengthM || gap >= kShelterSeekM)
                continue;
            const double score = gap + laneWeight * std::abs(ahead.lateralM - lane);
            if (score >= bestScore || !isFree(ahead.lateralM, 0.0, gap - 0.1))
                continue;
            bestScore = score;
            target = ahead.lateralM + std::clamp(lane - ahead.lateralM, -leanM, leanM);
        }
    }
    target = std::clamp(target, -kRoadHalfWidthM, kRoadHalfWidthM);

    const double eased = (target - me.lateralM) * (1.0 - std::exp(-dtSec / kSteerEaseSec));
    double next = me.lateralM + std::clamp(eased, -kSteerMps * dtSec, kSteerMps * dtSec);
    // Riders beside you (overlapping wheels) block the way across; a bot drops
    // back a little to get round behind them.
    for (int other = 0; other < m_riders.size(); ++other) {
        const Rider &beside = m_riders.at(other);
        if (ignored(other) || std::abs(roadGapM(me, beside)) >= kBikeLengthM)
            continue;
        const double before = me.lateralM - beside.lateralM;
        const double after = next - beside.lateralM;
        const bool crossing = std::abs(before) >= kAbreastM && std::abs(after) < kAbreastM;
        if (crossing || (std::abs(before) < kAbreastM && std::abs(after) < std::abs(before))) {
            next = crossing ? beside.lateralM + std::copysign(kAbreastM, before) : me.lateralM;
            if (!me.isYou && roadGapM(me, beside) >= 0.0 && std::abs(target - beside.lateralM) > kAbreastM)
                m_tuckingIn[riderIndex] = true;
        }
    }
    me.lateralM = std::clamp(next, -kRoadHalfWidthM, kRoadHalfWidthM);
}

void RaceSimulation::step(double dtSec)
{
    if (dtSec <= 0.0)
        return;
    updateDrafting();
    m_smoothedPowerW.resize(m_riders.size());
    m_tuckingIn.resize(m_riders.size());
    m_strongForSec.resize(m_riders.size());
    if (m_smoothedSpeedMps.size() != m_riders.size()) {
        m_smoothedSpeedMps.resize(m_riders.size());
        for (int index = 0; index < m_riders.size(); ++index)
            m_smoothedSpeedMps[index] = m_riders.at(index).speedMps;
    }
    if (m_neverEnds || m_rollingOn)
        growRoad();
    const double yourDistanceBefore = you().distanceM;
    const double yourSpeedBefore = you().speedMps;
    const double frontBefore = m_front ? m_front->distanceM : 0.0;
    const double total = m_finishLineM;
    // Past the line a bot rides easy; you ride as you like.
    constexpr double kEasyShareOfFtp = 0.55;
    for (int index = 0; index < m_riders.size(); ++index) {
        Rider &rider = m_riders[index];
        if (!rider.away && isCarried(index)) {
            moveCarried(index, dtSec);
            continue;
        }
        if (rider.away || (m_keepTogether && rider.isRemote) || (outOfRace(rider) && !rollsPastLine(rider)))
            continue;
        if (rider.isYou && m_keepTogether && m_front) {
            moveWithGroup(*m_front, dtSec);
            continue;
        }
        const bool pastLine = rider.finishTimeSec.has_value();
        const bool onRoadOn = m_roadOn && !m_course.isLoop() && rider.distanceM > total;
        const double grade = onRoadOn ? m_roadOn->gradeAt(rider.distanceM) : m_course.gradeAt(std::max(0.0, rider.distanceM));
        const double crr = rollingResistanceOf(rider);
        double watts = rider.isYou ? m_yourPowerW
            : rider.isRemote       ? m_remote.value(index).watts
            : pastLine             ? kEasyShareOfFtp * rider.ftpWattsPerKg * rider.riderKg
            : rider.isPaceRider    ? paceRiderWatts(rider)
                                   : m_bots[index - 1].nextPower(grade, dtSec, total - rider.distanceM) * m_botEffort;
        // What the rider is willing to push for long: digging in to get back on does not count.
        m_smoothedPowerW[index] += (watts - m_smoothedPowerW.at(index)) * std::min(1.0, dtSec / kPowerSmoothingSec);
        if (!m_course.onWater() && !rider.isYou && !rider.isRemote && !rider.isPaceRider && !pastLine && rider.draftReduction < kBridgeBelowDraft && grade > -0.02 && total - rider.distanceM > 1000.0) {
            // Just off the back of a group, on its own: a bot digs in to get back on.
            // (Not while others ride with it or on its wheel: that is a group of its own.)
            bool alone = true;
            bool groupAhead = false;
            for (const Rider &other : std::as_const(m_riders)) {
                const double gap = other.distanceM - rider.distanceM;
                if (&other == &rider || outOfRace(other))
                    continue;
                if (gap > -RacePhysics::kDraftRangeM && gap <= kBikeLengthM)
                    alone = false;
                else if (gap > kBikeLengthM && gap < kBridgeRangeM && other.speedMps < rider.speedMps + 1.0)
                    groupAhead = true;
            }
            if (alone && groupAhead)
                watts *= kBridgeEffort;
        }
        int heldBehind = -1;
        bool strongEnough = false;
        double nextSpeed = speedAfter(index, watts, dtSec, grade, &heldBehind, &strongEnough);
        if (rider.isYou && heldForSec() > 0.0 && !m_riders.at(m_heldBehind).away) {
            // Never slower than that wheel; with the watts for more you ride on through.
            constexpr double kPullPerSec = 0.5;
            const Rider &wheel = m_riders.at(m_heldBehind);
            const double openedM = wheel.distanceM - rider.distanceM - m_heldGapM;
            nextSpeed = std::max(nextSpeed, wheel.speedMps + std::clamp(kPullPerSec * openedM, -1.0, 1.0));
        }
        m_strongForSec[index] = strongEnough ? m_strongForSec.at(index) + dtSec : 0.0;
        if (m_tuckingIn.at(index) && heldBehind < 0)
            nextSpeed = std::min(nextSpeed, std::max(0.0, rider.speedMps - kTuckEase * dtSec));
        // Stopped and not pedalling, you have a foot down: a start or a stop
        // on a slope does not roll you off down it.
        constexpr double kFootDownMps = 0.5;
        if (rider.isYou && watts <= 0.0 && rider.speedMps < kFootDownMps && nextSpeed < kFootDownMps)
            nextSpeed = 0.0;
        const double pushedW = m_course.onWater()
            ? RowingPhysics::powerForStep(rider.speedMps, nextSpeed, rider.massKg, dtSec)
            : RacePhysics::powerForStep(rider.speedMps, nextSpeed, rider.massKg, rider.cda, grade, rider.draftReduction, dtSec, crr);
        rider.powerW = rider.isYou || rider.isRemote ? watts : std::min(watts, pushedW);
        rider.speedMps = nextSpeed;
        m_smoothedSpeedMps[index] += (nextSpeed - m_smoothedSpeedMps.at(index)) * std::min(1.0, dtSec / kPowerSmoothingSec);
        rider.powerSaving = m_course.onWater() ? 0.0
                                               : RacePhysics::powerSaving(rider.speedMps, rider.massKg, rider.cda,
                                                                          grade, rider.draftReduction, crr);
        const double before = rider.distanceM;
        if (RemoteReport *const report = rider.isRemote ? &m_remote[index] : nullptr; report && report->speedOffsetMps) {
            // As they ride it themselves, not as these watts would take a rider of some other weight.
            const Moving moved = movedOn({rider.distanceM, report->theirMps, report->theirMps2}, dtSec);
            rider.distanceM = moved.distanceM;
            rider.speedMps = report->theirMps = moved.speedMps;
            report->theirMps2 = moved.accelMps2;
            report->speedOffsetMps = 0.0;
        } else {
            rider.distanceM += rider.speedMps * dtSec;
        }
        if (rider.isRemote) {
            // Where they said they are, made up over a moment: no jumps.
            RemoteReport &report = m_remote[index];
            const double moveM = catchUpM(report.offsetM, dtSec);
            rider.distanceM += moveM;
            report.offsetM -= moveM;
        }
        double after = rider.distanceM;
        double endSec = m_elapsedSec + dtSec;
        // Your finish counts once: riding on, you cross the line again on the next lap.
        const bool crossesLine = !pastLine && before < total && rider.distanceM >= total && !(rider.isYou && m_yourResultSec);
        if (crossesLine) {
            const double share = rider.speedMps > 0.0 ? (total - before) / (rider.speedMps * dtSec) : 1.0;
            rider.finishTimeSec = m_elapsedSec + std::clamp(share, 0.0, 1.0) * dtSec;
            if (!rollsPastLine(rider)) {
                rider.distanceM = total;
                after = total;
                endSec = *rider.finishTimeSec;
            }
        }
        if (rider.isYou)
            noteYourProgress(before, after, m_elapsedSec, endSec);
        if (!outOfRace(rider) && !m_course.onWater() && !m_keepTogether) {   // a boat keeps to its lane, a group each to their place
            if (const std::optional<double> theirs = rider.isRemote ? m_remote.value(index).lateralM : std::nullopt) {
                constexpr double kAcrossSec = 0.5;
                rider.lateralM += (*theirs - rider.lateralM) * (1.0 - std::exp(-dtSec / kAcrossSec));
            } else {
                steer(index, heldBehind, dtSec);
            }
        }
    }
    // Relative to where you were before this step, they moved with you.
    if (m_keepTogether) {
        const double movedM = m_front ? m_front->distanceM - frontBefore : you().distanceM - yourDistanceBefore;
        for (int index = 1; index < m_riders.size(); ++index)
            if (m_riders.at(index).isRemote && !isCarried(index))
                m_riders[index].distanceM += movedM;
        placeGroup(dtSec);
    }
    if (dtSec > 0.0) {
        constexpr double kAccelerationSec = 0.5;
        Rider &me = m_riders.first();
        me.accelMps2 += ((me.speedMps - yourSpeedBefore) / dtSec - me.accelMps2) * std::min(1.0, dtSec / kAccelerationSec);
    }
    m_sharedSec += dtSec;
    m_elapsedSec += dtSec;
}

void RaceSimulation::growRoad()
{
    constexpr double kAheadM = 5000.0;
    double furthestM = 0.0;
    for (const Rider &rider : std::as_const(m_riders))
        furthestM = std::max(furthestM, rider.distanceM);
    if (!m_course.isLoop() || furthestM + kAheadM < m_course.totalDistanceM())
        return;
    const int moreLaps = static_cast<int>(std::ceil((furthestM + kAheadM) / m_course.lapDistanceM()));
    m_course = m_course.withLaps(std::max(2 * m_course.laps(), moreLaps));
    if (m_neverEnds)   // riding on, the finish stays where it was
        m_finishLineM = m_course.totalDistanceM();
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
        if (fromM < climb.startM && toM >= climb.startM && heldForSec() <= 0.0)   // on your own watts from the foot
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

std::optional<double> RaceSimulation::rideGhostDistanceM(double aheadSec) const
{
    if (!m_bestRide || !m_timeTrial || m_elapsedSec >= m_bestRide->finishSec())
        return std::nullopt;
    return m_bestRide->distanceAt(m_elapsedSec + aheadSec);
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
        const std::optional<double> a = resultSec(left);
        const std::optional<double> b = resultSec(right);
        if (a && b)
            return *a < *b;
        if (a.has_value() != b.has_value())
            return a.has_value();
        if (m_riders.at(left).away != m_riders.at(right).away)
            return m_riders.at(right).away;
        return m_riders.at(left).distanceM > m_riders.at(right).distanceM;
    });
    return order;
}

int RaceSimulation::fieldSize() const
{
    return static_cast<int>(std::count_if(m_riders.cbegin(), m_riders.cend(),
                                          [this](const Rider &rider) { return (!rider.away || rider.finishTimeSec) && !isOnlyYours(rider) && !rider.joinedLate; }));
}

int RaceSimulation::yourPosition() const
{
    const QVector<int> order = standings();
    const auto you = std::find(order.cbegin(), order.cend(), 0);
    return 1 + static_cast<int>(std::count_if(order.cbegin(), you, [this](int index) { return !isOnlyYours(m_riders.at(index)) && !m_riders.at(index).joinedLate; }));
}

int RaceSimulation::lapsToYou(int riderIndex) const
{
    if (!m_course.isLoop() || (resultSec(riderIndex) && resultSec(0)))
        return 0;
    const double apartM = you().distanceM - m_riders.at(riderIndex).distanceM;
    const auto laps = static_cast<int>(std::floor(std::abs(apartM) / m_course.lapDistanceM()));
    return apartM < 0.0 ? -laps : laps;
}

double RaceSimulation::gapToYouSec(int riderIndex) const
{
    const Rider &other = m_riders.at(riderIndex);
    const Rider &me = you();
    if (const std::optional<double> theirs = resultSec(riderIndex), mine = resultSec(0); theirs && mine)
        return *theirs - *mine;
    const double speed = std::max(kMinGapSpeedMps, me.finishTimeSec ? other.speedMps : me.speedMps);
    return (me.distanceM - other.distanceM) / speed;
}
