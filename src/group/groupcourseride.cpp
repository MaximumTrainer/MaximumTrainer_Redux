#include "groupcourseride.h"

#include "groupridersmodel.h"
#include "groupsession.h"
#include "sharedroad.h"
#include "racesimulation.h"
#include "raceview.h"
#include "usage_stats.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QKeyEvent>
#include <QLineEdit>

#include <algorithm>
#include <limits>
#include <utility>
#include <cmath>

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

} // namespace

GroupCourseRide::GroupCourseRide(GroupSession *session, RaceSimulation *race, RaceView *view, bool keepTogether)
    : QObject(view), m_session(session), m_race(race), m_view(view), m_riders(new GroupRidersModel(this)),
      m_keepTogether(keepTogether), m_chatEdit(new QLineEdit(view))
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
        connect(m_session, &GroupSession::stateChanged, this, &GroupCourseRide::refresh);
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
                           riding ? telemetry.speedMps : std::nullopt, telemetry.lateralM);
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
            shown = (m_keepTogether || isDaily()) && nowMs() - rider.lastTelemetryLocalMs < GroupRidersModel::kGoneAfterMs;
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
    if (sharesRoad())
        placeOnSharedRoad();
}

// Free riders and a workout group on one road: on a bike only.
bool GroupCourseRide::sharesRoad() const
{
    return isDaily() && !m_race->course().onWater();
}

double GroupCourseRide::placeNowM(const RiderTelemetry &telemetry) const
{
    return telemetry.distanceM.value_or(0.0) + telemetry.speedMps.value_or(0.0) * static_cast<double>(reportAgeMs(telemetry)) / 1000.0;
}

// The one in the workout group who has been in the room the longest: every app finds the same.
int GroupCourseRide::bunchLeaderRow() const
{
    int leader = -1;
    qsizetype first = m_joinOrder.size();
    for (int row = 0; row < m_riders->rowCount(); ++row) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        const RowState state = m_riders->stateOf(rider, nowMs());
        if (!rider.telemetry || rider.telemetry->freeRide || !rider.telemetry->distanceM || (state != RowState::OnTarget && state != RowState::OffTarget))
            continue;
        if (const qsizetype at = m_joinOrder.indexOf(rider.riderId); at >= 0 && at < first) {
            first = at;
            leader = row;
        }
    }
    return leader;
}

// The group moves as its leader does. When they leave, the next one takes it on from where it is.
void GroupCourseRide::followBunch()
{
    const RaceSimulation::Rider &you = m_race->you();
    const double movedM = you.distanceM - std::exchange(m_bunchMovedAtM, you.distanceM);
    const int leader = bunchLeaderRow();
    if (leader < 0) {
        if (!m_keepTogether)
            m_bunchM.reset();
        return;
    }
    if (m_riders->rowAt(leader).isYou) {
        m_bunchM = m_bunchM ? *m_bunchM + movedM : you.distanceM;
        m_bunchMps = you.speedMps;
        return;
    }
    const std::optional<RiderTelemetry> &telemetry = m_riders->rowAt(leader).telemetry;
    if (!telemetry || !telemetry->distanceM)
        return;
    const RiderTelemetry &told = *telemetry;
    // An older app does not say where the group is: then it is where they are.
    m_bunchM = placeNowM(told) + told.bunchM.value_or(*telemetry->distanceM) - *telemetry->distanceM;
    m_bunchMps = told.speedMps.value_or(0.0);
}

void GroupCourseRide::placeOnSharedRoad()
{
    followBunch();
    const RaceSimulation::Rider &you = m_race->you();
    const double lapM = m_race->course().lapDistanceM();
    int place = 0;
    for (const QString &riderId : std::as_const(m_joinOrder)) {
        const auto index = m_onRoad.constFind(riderId);
        if (index == m_onRoad.cend() || m_race->riders().at(*index).away)
            continue;
        const GroupRidersModel::RiderRow *rider = nullptr;
        for (int row = 0; row < m_riders->rowCount() && !rider; ++row)
            if (m_riders->rowAt(row).riderId == riderId)
                rider = &m_riders->rowAt(row);
        if (!rider || !rider->telemetry)
            continue;
        const RiderTelemetry &told = *rider->telemetry;
        const double watts = told.powerWatts.value_or(0);
        const double mps = told.speedMps.value_or(0.0);
        if (m_keepTogether) {
            // On a workout you are at the group's place, wherever your own ride has got to.
            m_race->setRemoteCarried(*index, told.freeRide);
            if (told.freeRide && m_bunchM)
                m_race->setRemoteRider(*index, watts, you.distanceM + SharedRoad::onLap(placeNowM(told) - *m_bunchM, lapM), 0.0,
                                       std::max(0.0, you.speedMps + mps - m_bunchMps), told.lateralM);
        } else if (told.freeRide || !m_bunchM) {
            m_race->setRemoteCarried(*index, false);
            m_race->setRemoteRider(*index, watts, you.distanceM + SharedRoad::onLap(placeNowM(told) - you.distanceM, lapM), 0.0,
                                   told.speedMps, told.lateralM);
        } else {
            m_race->setRemoteCarried(*index, true);
            m_race->setRemoteRider(*index, watts, you.distanceM + SharedRoad::onLap(*m_bunchM - you.distanceM, lapM) + RaceSimulation::groupAheadM(place),
                                   0.0, m_bunchMps, RaceSimulation::groupLateralM(place));
            ++place;
        }
    }
}

void GroupCourseRide::startAmongOthers()
{
    if (!isFreeRide() || !sharesRoad())
        return;
    followBunch();
    const double lapM = m_race->course().lapDistanceM();
    QList<double> others;
    if (m_bunchM)
        others.append(*m_bunchM);
    for (int row = 0; row < m_riders->rowCount(); ++row) {
        const GroupRidersModel::RiderRow &rider = m_riders->rowAt(row);
        const RowState state = m_riders->stateOf(rider, nowMs());
        if (!rider.isYou && rider.telemetry && rider.telemetry->freeRide && rider.telemetry->distanceM && (state == RowState::OnTarget || state == RowState::OffTarget))
            others.append(placeNowM(*rider.telemetry));
    }
    const std::optional<double> fromM = SharedRoad::startM(others, lapM);
    if (!fromM)
        return;
    m_race->joinLate(*fromM, m_race->you().lateralM, 0.0, -1);
    placeRiders();
    showNote(tr("You start at %1 km, %2 m behind the nearest rider.").arg(*fromM / 1000.0, 0, 'f', 1).arg(qRound(SharedRoad::kChaseM)));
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
        return tr("Free ride: catch the others");
    if (isDaily())
        return m_rideStarted ? tr("Everyone on their own workout") : tr("Start when you are ready");
    if (!m_rideStarted)
        return tr("Click the code to copy it");
    return m_keepTogether ? tr("Kept together · T to chat") : tr("Own pace · T to chat");
}

void GroupCourseRide::refresh()
{
    placeRiders();
    const qint64 now = nowMs();
    RaceView::GroupCard card = m_view->groupCard();
    card.shown = true;
    card.code = isDaily() ? tr("Today's ride") : m_session ? m_session->roomCode() : m_previewCode;
    card.status = statusLine();
    card.rows.clear();
    QList<std::pair<int, RaceView::GroupCard::Row>> rows;   // with how far off each is
    std::optional<double> groupOffM;
    for (int row = 0; row < m_riders->rowCount(); ++row) {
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
        shown.colour = stateColour(state);
        shown.isYou = rider.isYou;
        shown.dimmed = state == RowState::Connecting || state == RowState::Stale || state == RowState::Paused;
        int farOff = rider.isYou ? -1 : 0;
        if (sharesRoad() && !rider.isYou) {
            constexpr double kStepM = 10.0;   // so that two riders side by side do not keep swapping rows
            if (index == m_onRoad.cend() || m_race->riders().at(*index).away)
                farOff = std::numeric_limits<int>::max();
            else if (apart) {
                double offM = std::abs(m_race->riders().at(*index).distanceM - m_race->you().distanceM);
                if (rider.telemetry && !rider.telemetry->freeRide) {
                    offM = groupOffM.value_or(offM);   // the group's rows stay in one block
                    groupOffM = offM;
                }
                farOff = 2 * static_cast<int>(offM / kStepM) + (rider.telemetry && rider.telemetry->freeRide ? 1 : 0);   // as far: the group first
            }
        }
        rows.append({farOff, shown});
    }
    // A full road has more riders than the card has rows: the nearest are the ones to show.
    if (sharesRoad())
        std::ranges::stable_sort(rows, {}, [](const auto &row) { return row.first; });
    for (const auto &[farOff, shown] : std::as_const(rows))
        card.rows.append(shown);
    m_view->setGroupCard(card);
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
