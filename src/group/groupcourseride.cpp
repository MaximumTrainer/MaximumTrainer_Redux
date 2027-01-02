#include "groupcourseride.h"

#include "groupsession.h"
#include "sharedroad.h"
#include "raceview.h"
#include "usage_stats.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QKeyEvent>
#include <QLineEdit>

#include <algorithm>
#include <cmath>
#include <utility>

using namespace GroupProtocol;
using RowState = GroupRidersModel::RowState;

namespace {

constexpr int kRefreshMs = 500;
// Another rider's weight is theirs to keep: it only smooths them between two reports.
constexpr double kAssumedRiderKg = 75.0;

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QColor stateColour(RowState state)
{
    switch (state) {
    case RowState::OnTarget:  return {0x5f, 0xd0, 0x8a};
    case RowState::OffTarget: return {0xff, 0xd1, 0x66};
    case RowState::Finished:  return {0x6c, 0xa8, 0xff};
    default:                  return {0x9a, 0x9a, 0xa6};
    }
}

/// Their last numbers; before the first, none.
const RiderTelemetry &told(const GroupRidersModel::RiderRow &rider)
{
    static const RiderTelemetry kNone;
    return rider.telemetry ? *rider.telemetry : kNone;
}

} // namespace

GroupCourseRide::GroupCourseRide(GroupSession *session, RaceSimulation *race, RaceView *view, bool keepTogether)
    : QObject(view), m_session(session), m_race(race), m_view(view), m_riders(new GroupRidersModel(this)),
      m_keepTogether(keepTogether), m_roomTogether(keepTogether), m_chatEdit(new QLineEdit(view))
{
    m_race->setKeepTogether(keepTogether);

    m_chatEdit->setObjectName(QStringLiteral("groupChatEdit"));
    m_chatEdit->setPlaceholderText(tr("Message the group, Enter to send"));
    m_chatEdit->setMaxLength(kMaxChatLength);
    m_chatEdit->installEventFilter(this);
    m_chatEdit->hide();

    if (!isDaily())
        connect(m_view, &RaceView::groupCodeClicked, this, &GroupCourseRide::copyRoomCode);
    m_refreshTimer.setInterval(kRefreshMs);
    connect(&m_refreshTimer, &QTimer::timeout, this, &GroupCourseRide::refresh);
    m_refreshTimer.start();

    if (m_session) {
        connect(m_session, &GroupSession::rosterChanged, this, [this](const QList<RosterEntry> &roster) {
            setRoster(roster, m_session->riderId());
        });
        connect(m_session, &GroupSession::telemetryReceived, this, &GroupCourseRide::setTelemetry);
        connect(m_session, &GroupSession::stateChanged, this, [this]() {
            if (m_session->state() == GroupSession::State::Reconnecting)
                m_sinceBack.start();
            refresh();
        });
        connect(m_session, &GroupSession::chatReceived, this, &GroupCourseRide::showChat);
        connect(m_session, &GroupSession::emoteReceived, this, &GroupCourseRide::showEmote);
        connect(m_session, &GroupSession::relayError, this, [this](const QString &code) {
            if (code == QLatin1String("chat_too_fast"))
                showNote(tr("One message every 2 seconds."));
            else if (code == QLatin1String("chat_hourly_limit"))
                showNote(tr("Message limit reached (60 an hour)."));
        });
        setRoster(m_session->roster(), m_session->riderId());
    }
    refresh();
}

void GroupCourseRide::setRoster(const QList<RosterEntry> &roster, const QString &yourRiderId)
{
    m_riders->setRoster(roster, yourRiderId);
    for (const RosterEntry &entry : roster)
        if (entry.riderId != yourRiderId && !m_onRoad.contains(entry.riderId))
            m_onRoad.insert(entry.riderId, m_race->addRemoteRider(entry.name, kAssumedRiderKg, RiderShape::fromWire(entry.look)));
    m_joinOrder.clear();
    for (const RosterEntry &entry : roster)
        m_joinOrder.append(entry.riderId);
    m_flags.clear();
    QHash<int, QString> onTags;
    for (const RosterEntry &entry : roster) {
        m_flags.insert(entry.riderId, entry.flag);
        if (const auto index = m_onRoad.constFind(entry.riderId); index != m_onRoad.cend())
            onTags.insert(*index, entry.flag);
    }
    m_view->setRiderFlags(onTags);
    refresh();
}

void GroupCourseRide::setTelemetry(const RiderTelemetry &telemetry)
{
    m_riders->updateTelemetry(telemetry, nowMs());
    if (!sharesRoad())
        putOnRoad(telemetry);
    placeRiders();
}

void GroupCourseRide::putOnRoad(const RiderTelemetry &telemetry)
{
    const auto index = m_onRoad.constFind(telemetry.riderId);
    if (index == m_onRoad.cend())
        return;
    // Until a rider without a distance (an older app) says otherwise, they are where they are drawn.
    const double drawnAtM = m_race->riders().at(*index).distanceM;
    const qint64 ageMs = reportAgeMs(telemetry);
    const bool finished = hasFinished(telemetry);
    const bool riding = telemetry.status == RiderStatus::Riding || finished;
    if (telemetry.joinedLate)
        m_race->setRemoteJoinedLate(*index);
    if (finished && !telemetry.joinedLate)
        m_race->setRemoteFinish(*index, telemetry.elapsedWorkoutSeconds - m_yourStartLagSec);
    m_race->setRemoteRider(*index, riding ? telemetry.powerWatts.value_or(0) : 0.0, telemetry.distanceM.value_or(drawnAtM),
                           riding && telemetry.distanceM ? static_cast<double>(ageMs) / 1000.0 : 0.0,
                           riding ? telemetry.speedMps : std::nullopt, telemetry.lateralM, telemetry.accelMps2);
}

// How old their place is. Guessed from your own connection it would be wrong both ways between
// a fast and a slow one, and each of the two would sit in the other's draft.
qint64 GroupCourseRide::reportAgeMs(const RiderTelemetry &telemetry) const
{
    constexpr qint64 kOldestMs = 5000;
    return m_session && telemetry.sentServerMs
        ? std::clamp<qint64>(m_session->localToServerMs(nowMs()) - *telemetry.sentServerMs, 0, kOldestMs) : 0;
}

bool GroupCourseRide::joinFriends()
{
    constexpr double kBunchM = 30.0;
    constexpr double kOnTheWheelM = 2.5;
    struct Friend { int index; double distanceM; double lateralM; double speedMps; bool riding; };
    QList<Friend> outThere;
    for (int row = 0; row < m_riders->rowCount(); ++row) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        const RowState state = m_riders->stateOf(rider, nowMs());
        const bool riding = state == RowState::OnTarget || state == RowState::OffTarget;
        if (rider.isYou || !(riding || state == RowState::Paused) || !rider.telemetry)
            continue;
        const RiderTelemetry &told = *rider.telemetry;
        if (!told.distanceM)
            continue;
        putOnRoad(told);   // again: their last report is a moment older now
        const double ageSec = riding ? static_cast<double>(reportAgeMs(told)) / 1000.0 : 0.0;
        const double speedMps = riding ? told.speedMps.value_or(0.0) : 0.0;
        outThere.append({m_onRoad.value(rider.riderId, -1), *told.distanceM + speedMps * ageSec, told.lateralM.value_or(0.0), speedMps, riding});
    }
    const Friend *wheel = nullptr;
    int mostAround = 0;
    for (const Friend &at : std::as_const(outThere)) {
        const auto around = static_cast<int>(std::count_if(outThere.cbegin(), outThere.cend(), [&at](const Friend &other) {
            return other.riding == at.riding && std::abs(other.distanceM - at.distanceM) <= kBunchM;
        }));
        const bool better = !wheel || (at.riding != wheel->riding ? at.riding
                                       : around != mostAround     ? around > mostAround
                                                                  : at.distanceM < wheel->distanceM);
        if (better) {
            wheel = &at;
            mostAround = around;
        }
    }
    if (!wheel || wheel->distanceM <= kOnTheWheelM)
        return false;
    m_race->joinLate(wheel->distanceM - kOnTheWheelM, wheel->lateralM, wheel->speedMps, wheel->riding ? wheel->index : -1);
    showNote(m_race->course().onWater() ? tr("You join at %1 km, level with the others.").arg(m_race->joinedAtM() / 1000.0, 0, 'f', 1)
                                        : tr("You join at %1 km, on the last wheel.").arg(m_race->joinedAtM() / 1000.0, 0, 'f', 1));
    return true;
}

void GroupCourseRide::setOwnTelemetry(const RiderTelemetry &telemetry)
{
    m_riders->updateOwnTelemetry(telemetry, nowMs());
    averageYourEffort(telemetry);
}

void GroupCourseRide::setRideStarted()
{
    m_rideStarted = true;
    m_sinceStart.start();
    refresh();
}

// Done at the finish line, not a ride cut short on the way or a workout's end (its road has no finish).
bool GroupCourseRide::hasFinished(const RiderTelemetry &telemetry) const
{
    constexpr double kAtTheLineM = 1.0;
    return telemetry.status == RiderStatus::Done && !m_keepTogether && telemetry.distanceM
        && *telemetry.distanceM >= m_race->finishLineM() - kAtTheLineM;
}

void GroupCourseRide::placeRiders()
{
    QHash<QString, bool> onRoad;
    for (int row = 0; row < m_riders->rowCount(); ++row) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        bool shown = false;
        switch (m_riders->stateOf(rider, nowMs())) {
        case RowState::OnTarget:
        case RowState::OffTarget:
            shown = m_keepTogether || (rider.telemetry && rider.telemetry->distanceM);
            break;
        case RowState::Stale:   // a short gap in their connection: still beside you
            shown = (m_keepTogether || sharesRoad()) && nowMs() - rider.lastTelemetryLocalMs < GroupRidersModel::kGoneAfterMs;
            break;
        case RowState::Waiting:   // on the start line with you, and off it until their first numbers are in
            shown = !isDaily() && (!m_rideStarted || m_sinceStart.elapsed() < GroupRidersModel::kStaleAfterMs);
            break;
        case RowState::Finished:   // across a course's line: riding on, for as long as they are heard from
            shown = !rider.isYou && rider.telemetry && hasFinished(*rider.telemetry)
                && nowMs() - rider.lastTelemetryLocalMs < GroupRidersModel::kPausedStaleAfterMs;
            break;
        case RowState::Connecting:
        case RowState::Paused:   // only alone in the room: out of the group until they go on
            break;
        }
        onRoad.insert(rider.riderId, shown);
    }
    for (auto rider = m_onRoad.cbegin(); rider != m_onRoad.cend(); ++rider)
        m_race->setRemoteAway(rider.value(), !onRoad.value(rider.key(), false));   // left the room: gone
    if (sharesRoad() || m_keepTogether)
        placeOnSharedRoad();
}

// A workout group and free riders on one road: on a bike only.
bool GroupCourseRide::sharesRoad() const
{
    return (isDaily() || m_roomTogether) && !m_race->course().onWater();
}

RaceSimulation::Moving GroupCourseRide::placeNow(const RiderTelemetry &telemetry) const
{
    return RaceSimulation::movedOn({telemetry.distanceM.value_or(0.0), telemetry.speedMps.value_or(0.0), telemetry.accelMps2},
                                   static_cast<double>(reportAgeMs(telemetry)) / 1000.0);
}

bool GroupCourseRide::isInBunch(int row) const
{
    const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
    const RowState state = m_riders->stateOf(rider, nowMs());
    return rider.telemetry && !told(rider).freeRide && (!rider.isYou || m_keepTogether)
        && (state == RowState::OnTarget || state == RowState::OffTarget);
}

void GroupCourseRide::averageYourEffort(const RiderTelemetry &telemetry)
{
    constexpr double kAverageSec = 10.0;   // an interval's start shows, a surge does not
    const double effort = telemetry.powerWatts.value_or(0) / std::max(1.0, m_race->you().riderKg);
    const double sinceSec = telemetry.elapsedWorkoutSeconds - m_averagedToSec;
    m_yourAverage = m_averagedToSec < 0.0 || sinceSec < 0.0 ? effort : m_yourAverage + (effort - m_yourAverage) * std::min(1.0, sinceSec / kAverageSec);
    m_averagedToSec = telemetry.elapsedWorkoutSeconds;
}

// As the others get it: to the tenth.
double GroupCourseRide::yourAverage() const
{
    constexpr double kTenths = 10.0;
    return std::round(m_yourAverage * kTenths) / kTenths;
}

// 0: does not say they set the pace. 1: does, but has only just set off, perhaps before hearing of anyone: gives way to 2.
int GroupCourseRide::paceClaim(const GroupRidersModel::RiderRow &rider) const
{
    constexpr double kJustStartedSec = 10.0;
    const bool sets = rider.isYou ? m_setsPace : told(rider).setsPace;
    return !sets ? 0 : told(rider).elapsedWorkoutSeconds < kJustStartedSec ? 1 : 2;
}

// The group follows its strongest, by W/kg. Only you say that it is you; the others see it in your numbers,
// and of two who say so the stronger stays, so every app soon has the same one.
void GroupCourseRide::takeOrLeaveThePace()
{
    constexpr double kClearlyStronger = 1.08;
    constexpr double kForSec = 4.0;
    int you = -1;
    for (int row = 0; row < m_riders->rowCount(); ++row)
        if (m_riders->rowAt(row).isYou && isInBunch(row))
            you = row;
    constexpr qint64 kHearFirstMs = 5000;
    const bool deaf = m_session && (m_session->state() == GroupSession::State::Reconnecting || (m_sinceBack.isValid() && m_sinceBack.elapsed() < kHearFirstMs));
    if (!m_keepTogether || m_workoutDone || !m_rideStarted || you < 0 || deaf) {
        m_setsPace = false;
        m_strongerSinceSec = -1.0;
        return;
    }
    const auto stronger = [this](int row, double effort, const QString &riderId) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        const double theirs = told(rider).averageWattsPerKg.value_or(0);
        return theirs != effort ? theirs > effort : rider.riderId < riderId;
    };
    const double yours = yourAverage();
    const QString &yourId = m_riders->rowAt(you).riderId;
    const int pace = bunchLeaderRow();
    const bool someoneElse = pace >= 0 && pace != you && told(m_riders->rowAt(pace)).setsPace;
    if (m_setsPace) {
        m_setsPace = !someoneElse;
        return;
    }
    if (!someoneElse) {   // the one who did has gone: the strongest takes it on
        m_setsPace = true;
        for (int row = 0; row < m_riders->rowCount(); ++row)
            if (row != you && isInBunch(row) && told(m_riders->rowAt(row)).averageWattsPerKg && stronger(row, yours, yourId))
                m_setsPace = false;
        return;
    }
    if (yours <= kClearlyStronger * told(m_riders->rowAt(pace)).averageWattsPerKg.value_or(0)) {
        m_strongerSinceSec = -1.0;
    } else if (m_strongerSinceSec < 0.0) {
        m_strongerSinceSec = m_averagedToSec;
    } else if (m_averagedToSec - m_strongerSinceSec >= kForSec) {
        m_setsPace = true;
        m_strongerSinceSec = -1.0;
    }
}

// Whoever says they set the pace, the strongest of them. Nobody does (older apps): the one in the room the longest.
int GroupCourseRide::bunchLeaderRow() const
{
    int leader = -1;
    for (int row = 0; row < m_riders->rowCount(); ++row) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        if (!isInBunch(row) || !told(rider).distanceM)
            continue;
        if (leader < 0) {
            leader = row;
            continue;
        }
        const auto rank = [this](const GroupRidersModel::RiderRow &of) {
            const int claim = paceClaim(of);
            const double effort = of.isYou ? yourAverage() : told(of).averageWattsPerKg.value_or(0);
            return std::pair(claim, claim > 0 ? effort : -static_cast<double>(m_joinOrder.indexOf(of.riderId)));
        };
        const GroupRidersModel::RiderRow &best = m_riders->rowAt(leader);
        if (rank(rider) > rank(best) || (rank(rider) == rank(best) && rider.riderId < best.riderId))
            leader = row;
    }
    return leader;
}

void GroupCourseRide::followBunch()
{
    takeOrLeaveThePace();
    const int leader = bunchLeaderRow();
    if (leader < 0) {
        m_bunch.reset();
        return;
    }
    const GroupRidersModel::RiderRow &pace = m_riders->rowAt(leader);
    const RaceSimulation::Rider &you = m_race->you();
    m_bunch = pace.isYou ? RaceSimulation::Moving{you.distanceM, you.speedMps, you.accelMps2} : placeNow(told(pace));
}

// Whoever sets the pace at the front, then by W/kg: a light rider is not always last. Two alike keep their places.
void GroupCourseRide::orderBunch()
{
    constexpr double kClearlyMore = 1.05;
    constexpr double kMore = 0.05;
    QHash<QString, double> efforts;
    for (int row = 0; row < m_riders->rowCount(); ++row)
        if (const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row); isInBunch(row))
            efforts.insert(rider.riderId, rider.isYou ? yourAverage() : told(rider).averageWattsPerKg.value_or(told(rider).powerWatts.value_or(0) / kAssumedRiderKg));
    const int leader = bunchLeaderRow();
    const QString front = leader >= 0 ? m_riders->rowAt(leader).riderId : QString();
    m_bunchOrder.removeIf([&](const QString &riderId) { return !efforts.contains(riderId) || riderId == front; });
    for (const QString &riderId : std::as_const(m_joinOrder))
        if (efforts.contains(riderId) && riderId != front && !m_bunchOrder.contains(riderId))
            m_bunchOrder.append(riderId);
    for (qsizetype pass = 1; pass < m_bunchOrder.size(); ++pass)
        for (qsizetype at = pass; at > 0 && efforts.value(m_bunchOrder.at(at)) > kClearlyMore * efforts.value(m_bunchOrder.at(at - 1)) + kMore; --at)
            m_bunchOrder.swapItemsAt(at, at - 1);
    // The one in front says it for everyone; whoever they have not heard of yet comes last.
    if (leader >= 0 && !m_riders->rowAt(leader).isYou && !told(m_riders->rowAt(leader)).groupOrder.isEmpty()) {
        QStringList theirs;
        for (const QString &riderId : told(m_riders->rowAt(leader)).groupOrder)
            if (m_bunchOrder.removeOne(riderId))
                theirs.append(riderId);
        m_bunchOrder = theirs + m_bunchOrder;
    }
    if (!front.isEmpty())
        m_bunchOrder.prepend(front);
}

void GroupCourseRide::followPace()
{
    QVector<int> order;
    int yourPlace = -1;
    for (const QString &riderId : std::as_const(m_bunchOrder)) {
        const auto index = m_onRoad.constFind(riderId);
        if (index == m_onRoad.cend())
            yourPlace = static_cast<int>(order.size());
        order.append(index == m_onRoad.cend() ? 0 : *index);
    }
    m_race->setGroupOrder(yourPlace < 0 ? QVector<int>() : order);
    const int leader = bunchLeaderRow();
    const bool follows = yourPlace >= 0 && m_rideStarted && !m_workoutDone && !m_setsPace && leader >= 0 && told(m_riders->rowAt(leader)).setsPace;
    m_race->followGroup(follows ? m_bunch : std::nullopt);
}

void GroupCourseRide::placeOnSharedRoad()
{
    followBunch();
    orderBunch();
    constexpr qint64 kDayMs = 86400000;
    if (m_session)
        m_race->setSharedClock(static_cast<double>(m_session->localToServerMs(nowMs()) % kDayMs) / 1000.0);
    if (m_keepTogether)
        followPace();
    if (!sharesRoad())
        return;
    const RaceSimulation::Rider &you = m_race->you();
    const double lapM = m_race->course().lapDistanceM();
    for (int row = 0; row < m_riders->rowCount(); ++row) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        const auto index = m_onRoad.constFind(rider.riderId);
        if (index == m_onRoad.cend() || !rider.telemetry || m_race->riders().at(*index).away)
            continue;
        const RiderTelemetry &numbers = told(rider);
        const double watts = numbers.powerWatts.value_or(0);
        const bool inGroup = !numbers.freeRide && m_bunch;
        m_race->setRemoteCarried(*index, m_keepTogether ? numbers.freeRide : inGroup);
        if (inGroup) {   // on a workout they are at the group's place, whatever their app is
            const int place = std::max(0, static_cast<int>(m_bunchOrder.indexOf(rider.riderId)));
            m_race->setRemoteRider(*index, watts, you.distanceM + SharedRoad::onLap(m_bunch->distanceM - you.distanceM, lapM) - m_race->groupBehindNowM(place),
                                   0.0, m_bunch->speedMps, m_race->groupLateralNowM(place), m_bunch->accelMps2);
        } else {
            const RaceSimulation::Moving now = placeNow(numbers);
            m_race->setRemoteRider(*index, watts, you.distanceM + SharedRoad::onLap(now.distanceM - you.distanceM, lapM), 0.0,
                                   numbers.speedMps ? std::optional(now.speedMps) : std::nullopt, numbers.lateralM, now.accelMps2);
        }
    }
}

void GroupCourseRide::startAmongOthers()
{
    followBunch();
    if (m_keepTogether) {
        if (!m_bunch || bunchLeaderRow() < 0 || m_riders->rowAt(bunchLeaderRow()).isYou || !told(m_riders->rowAt(bunchLeaderRow())).setsPace)
            return;
        const double atM = m_bunch->distanceM - RaceSimulation::groupBehindM(static_cast<int>(m_bunchOrder.size()));
        constexpr double kFromTheLineM = 10.0;
        if (atM < kFromTheLineM)
            return;
        m_race->joinLate(atM, m_race->you().lateralM, m_bunch->speedMps, -1);
        placeRiders();
        showNote(tr("You join the group at %1 km.").arg(atM / 1000.0, 0, 'f', 1));
        return;
    }
    if (!isFreeRide())
        return;
    const double lapM = m_race->course().lapDistanceM();
    QList<double> others;
    if (m_bunch)
        others.append(m_bunch->distanceM);
    for (int row = 0; row < m_riders->rowCount(); ++row) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        const RowState state = m_riders->stateOf(rider, nowMs());
        if (!rider.isYou && rider.telemetry && rider.telemetry->freeRide && rider.telemetry->distanceM && (state == RowState::OnTarget || state == RowState::OffTarget))
            others.append(placeNow(*rider.telemetry).distanceM);
    }
    const std::optional<double> fromM = SharedRoad::startM(others, lapM);
    if (!fromM)
        return;
    m_race->joinLate(*fromM, m_race->you().lateralM, 0.0, -1);
    placeRiders();
    showNote(tr("You start at %1 km, %2 m behind the nearest rider.").arg(*fromM / 1000.0, 0, 'f', 1).arg(qRound(SharedRoad::kChaseM)));
}

void GroupCourseRide::workoutDone()
{
    if (!m_keepTogether || m_workoutDone)
        return;
    m_workoutDone = true;
    m_setsPace = false;
    m_race->followGroup(std::nullopt);
    if (!sharesRoad())   // rowing: in your lane beside them, on your own watts
        return;
    m_keepTogether = false;
    m_race->setKeepTogether(false);
    if (m_onRoad.size() > 0)
        showNote(tr("Workout done. Stay with the group or ride away: you are free."));
    refresh();
}

QString GroupCourseRide::statusLine() const
{
    if (m_codeCopied)
        return tr("Code copied");
    if (m_session) {
        switch (m_session->state()) {
        case GroupSession::State::Reconnecting: return tr("Connection lost, reconnecting…");
        case GroupSession::State::Closed:       return tr("Disconnected. Your ride goes on.");
        default: break;
        }
    }
    if (isFreeRide() && m_rideStarted)
        return m_workoutDone ? tr("Workout done: free ride") : tr("Free ride");
    if (isDaily())
        return m_rideStarted ? tr("Everyone on their own workout") : tr("Start when you are ready");
    if (!m_rideStarted)
        return tr("Click the code to copy it");
    return m_keepTogether ? tr("Kept together · T to chat") : tr("Own pace · T to chat");
}

// Whose ride the group is on, and at what effort.
QString GroupCourseRide::paceText() const
{
    const int leader = m_keepTogether && !m_workoutDone && m_bunchOrder.size() > 1 ? bunchLeaderRow() : -1;
    if (leader < 0 || paceClaim(m_riders->rowAt(leader)) == 0)
        return tr("Kept together");
    const GroupRidersModel::RiderRow &pace = m_riders->rowAt(leader);
    return pace.isYou ? tr("Kept together \u00b7 you set the pace")
                      : tr("Kept together \u00b7 following %1, %2 W/kg").arg(pace.name).arg(told(pace).averageWattsPerKg.value_or(0.0), 0, 'f', 1);
}

void GroupCourseRide::refresh()
{
    placeRiders();
    const qint64 now = nowMs();
    RaceView::GroupCard card = m_view->groupCard();
    card.shown = true;
    card.code = isDaily() ? tr("Today's ride") : m_session ? m_session->roomCode() : m_previewCode;
    card.status = statusLine();
    card.pace = paceText();
    card.rows.clear();
    const QList<int> order = listOrder();
    for (const int row : order) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        const RowState state = m_riders->stateOf(rider, now);
        RaceView::GroupCard::Row shown;
        shown.name = rider.name;
        shown.flag = m_flags.value(rider.riderId);
        shown.numbers = m_riders->powerText(rider, now);
        if (shown.numbers.isEmpty())
            shown.numbers = state == RowState::Waiting ? tr("ready")
                : state == RowState::Paused            ? tr("paused")
                                                       : m_riders->detailLine(rider, now);
        if (rider.telemetry && hasFinished(*rider.telemetry)) {
            shown.numbers = tr("finished");
            shown.gap = rider.telemetry->joinedLate ? tr("joined late") : RaceView::clockText(rider.telemetry->elapsedWorkoutSeconds);
        }
        // Everyone started when they liked: how long each has been riding, or how far off a free rider is.
        constexpr double kMinuteSec = 60.0;
        const bool apart = !m_keepTogether || (sharesRoad() && !rider.isYou && rider.telemetry && rider.telemetry->freeRide);
        if (isDaily() && !apart && rider.telemetry && rider.telemetry->elapsedWorkoutSeconds >= kMinuteSec && state != RowState::Waiting)
            shown.gap = tr("%1 min").arg(static_cast<int>(rider.telemetry->elapsedWorkoutSeconds / kMinuteSec));
        const auto index = m_onRoad.constFind(rider.riderId);
        if (shown.gap.isEmpty() && apart && m_rideStarted && index != m_onRoad.cend() && !m_race->riders().at(*index).away) {
            // Once you have finished: how far they still have to the line.
            const bool toTheLine = m_race->resultSec(0).has_value();
            const double aheadM = m_race->riders().at(*index).distanceM - (toTheLine ? m_race->finishLineM() : m_race->you().distanceM);
            const int laps = toTheLine ? 0 : -m_race->lapsToYou(*index);
            const QString sign = aheadM >= 0.0 ? QStringLiteral("+") : QStringLiteral("\u2212");
            shown.gap = laps != 0 ? (std::abs(laps) == 1 ? tr("%1%2 lap") : tr("%1%2 laps")).arg(sign).arg(std::abs(laps))
                : std::abs(aheadM) < 1000.0 ? tr("%1%2 m").arg(sign).arg(qRound(std::abs(aheadM)))
                                                  : tr("%1%2 km").arg(sign).arg(std::abs(aheadM) / 1000.0, 0, 'f', 1);
        }
        // On a road shared with free riders: who is on a workout.
        shown.onWorkout = sharesRoad() && rider.telemetry && !told(rider).freeRide
            && (state == RowState::OnTarget || state == RowState::OffTarget || state == RowState::Paused);
        shown.colour = stateColour(state);
        shown.isYou = rider.isYou;
        shown.dimmed = state == RowState::Connecting || state == RowState::Stale || state == RowState::Paused;
        card.rows.append(shown);
    }
    m_view->setGroupCard(card);
}

// As on the road, the front first: finishers in their order, and the workout group in one block by
// W/kg. Two side by side do not keep swapping rows; whoever is not on the road comes last.
QList<int> GroupCourseRide::listOrder()
{
    constexpr double kClearlyAheadM = 2.0;
    constexpr double kFinishedM = 1e9;
    struct Place { int row; int kind; double atM; qsizetype inBunch; };   // kind: 0 on the road, 1 not
    QHash<QString, Place> places;
    const double yourM = m_race->you().distanceM;
    for (int row = 0; row < m_riders->rowCount(); ++row) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        const int index = m_onRoad.value(rider.riderId, 0);
        const qsizetype inBunch = m_bunchOrder.indexOf(rider.riderId);
        const std::optional<double> finished = m_race->resultSec(index);
        const double atM = finished && !m_race->riders().at(index).joinedLate ? kFinishedM - *finished
            : inBunch < 0 || !m_bunch ? m_race->riders().at(index).distanceM
            : m_keepTogether           ? yourM + RaceSimulation::groupBehindM(std::max(0, static_cast<int>(m_race->groupOrder().indexOf(0))))
                                       : yourM + SharedRoad::onLap(m_bunch->distanceM - yourM, m_race->course().lapDistanceM());
        places.insert(rider.riderId, {row, !rider.isYou && m_race->riders().at(index).away && !finished ? 1 : 0, atM, inBunch});
    }
    const auto before = [&](const QString &left, const QString &right) {
        const Place &a = places[left];
        const Place &b = places[right];
        if (a.kind != b.kind)
            return a.kind < b.kind;
        if (a.kind == 1)
            return false;
        return a.inBunch >= 0 && b.inBunch >= 0 ? a.inBunch < b.inBunch : a.atM > b.atM + kClearlyAheadM;
    };
    m_listed.removeIf([&](const QString &riderId) { return !places.contains(riderId); });
    for (int row = 0; row < m_riders->rowCount(); ++row)
        if (!m_listed.contains(m_riders->rowAt(row).riderId))
            m_listed.append(m_riders->rowAt(row).riderId);
    for (qsizetype pass = 1; pass < m_listed.size(); ++pass)
        for (qsizetype at = pass; at > 0 && before(m_listed.at(at), m_listed.at(at - 1)); --at)
            m_listed.swapItemsAt(at, at - 1);
    QList<int> rows;
    for (const QString &riderId : std::as_const(m_listed))
        rows.append(places.value(riderId).row);
    return rows;
}

bool GroupCourseRide::isDaily() const
{
    return m_session && m_session->isDaily();
}

void GroupCourseRide::showChat(const ChatMessage &message)
{
    const bool mine = m_session && message.riderId == m_session->riderId();
    m_view->addGroupMessage(message.name, message.text);
    if (!mine)
        m_view->say(m_onRoad.value(message.riderId, -1), message.text);
}

qint64 GroupCourseRide::emoteWaitMs()
{
    constexpr qint64 kHourMs = 3600000;
    const qint64 now = nowMs();
    m_emotesSentMs.removeIf([now](qint64 sent) { return now - sent >= kHourMs; });
    if (m_emotesSentMs.isEmpty())
        return 0;
    const qint64 wait = m_emotesSentMs.size() >= kMaxEmotesPerHour ? m_emotesSentMs.constFirst() + kHourMs - now
                                                                 : m_emotesSentMs.constLast() + kMinEmoteIntervalMs - now;
    return std::max<qint64>(0, wait);
}

void GroupCourseRide::sendEmote(Emote emote)
{
    if (m_race->course().onWater() || emoteWaitMs() > 0 || (m_session && m_session->state() != GroupSession::State::Connected))
        return;
    m_emotesSentMs.append(nowMs());
    UsageStats::noteDaily(UsageStats::Daily::GroupEmote);
    if (m_session)
        m_session->sendEmote(emote);   // shown when the relay echoes it back
}

void GroupCourseRide::showEmote(const EmoteMessage &message)
{
    int onRoad = m_onRoad.value(message.riderId, -1);
    for (int row = 0; row < m_riders->rowCount(); ++row)
        if (m_riders->rowAt(row).isYou && m_riders->rowAt(row).riderId == message.riderId)
            onRoad = 0;
    m_view->gesture(onRoad, message.emote == Emote::Bye ? RacePose::Gesture::Wave : RacePose::Gesture::Fist);
}

void GroupCourseRide::showNote(const QString &note)
{
    m_view->addGroupMessage(QString(), note);
}

void GroupCourseRide::copyRoomCode()
{
    QApplication::clipboard()->setText(m_view->groupCard().code);
    m_codeCopied = true;
    refresh();
    constexpr int kCopiedShownMs = 2000;
    QTimer::singleShot(kCopiedShownMs, this, [this]() {
        m_codeCopied = false;
        refresh();
    });
}

void GroupCourseRide::openChat()
{
    if (isDaily())
        return;
    constexpr int kWidth = 440;
    constexpr int kHeight = 36;
    constexpr int kFromBottom = 140;   // clear of the prompts under it
    const int width = std::min(kWidth, m_view->width() - 40);
    m_chatEdit->setGeometry((m_view->width() - width) / 2, m_view->height() - kFromBottom, width, kHeight);
    m_chatEdit->show();
    m_chatEdit->raise();
    m_chatEdit->setFocus(Qt::ShortcutFocusReason);
}

void GroupCourseRide::closeChat()
{
    m_chatEdit->clear();
    m_chatEdit->hide();
    // Back to the workout so Space, the arrows and Enter work again.
    m_view->window()->setFocus(Qt::OtherFocusReason);
}

bool GroupCourseRide::eventFilter(QObject *watched, QEvent *event)
{
    if (watched != m_chatEdit)
        return QObject::eventFilter(watched, event);
    // Enter and Esc must not reach the workout window (pause / close).
    if (event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent *>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            const QString text = m_chatEdit->text().trimmed();
            if (!text.isEmpty() && m_session)
                m_session->sendChat(text);   // shown when the relay echoes it back
            closeChat();
            return true;
        }
        if (key == Qt::Key_Escape) {
            closeChat();
            return true;
        }
    } else if (event->type() == QEvent::FocusOut && m_chatEdit->text().trimmed().isEmpty()) {
        m_chatEdit->hide();
    }
    return QObject::eventFilter(watched, event);
}
