#ifndef RACESIMULATION_H
#define RACESIMULATION_H

#include "racebot.h"
#include "racecourse.h"
#include "raceghost.h"

#include <QHash>
#include <QString>
#include <QVector>

#include <algorithm>
#include <optional>

/// You and a field of bots on a course. The app feeds your live power and
/// steps the race; every rider's speed comes from RacePhysics with drafting
/// worked out from everyone's position.
class RaceSimulation
{
public:
    /// Everyone lines up behind the start line in rows, as at a real start;
    /// as bots are added you sit in the row behind them, until lineUp().
    static constexpr int kGridAcross = 5;
    static constexpr double kGridFrontM = 3.0;
    static constexpr double kGridRowM = 2.0;
    static constexpr double kGridLaneM = 1.1;
    static double gridDistanceM(int slot)
    {
        const int row = slot / kGridAcross;
        return -(kGridFrontM + row * kGridRowM);
    }
    static double gridLateralM(int slot)
    {
        return (slot % kGridAcross - (kGridAcross - 1) / 2.0) * kGridLaneM;
    }
    /// On water every boat starts on the line in a lane of its own: yours
    /// in the middle (slot 0), the others either side, out to kMaxLanes.
    static constexpr int kMaxLanes = 7;
    static constexpr double kLaneWidthM = 12.5;
    static double laneLateralM(int slot)
    {
        const int out = (slot + 1) / 2;
        return (slot % 2 == 1 ? 1.0 : -1.0) * out * kLaneWidthM;
    }
    /// The most bots a course takes: on water one a lane.
    static int maxBots(const RaceCourse &course) { return course.onWater() ? kMaxLanes - 1 : RaceBot::kMaxBots; }
    /// Riders keep to the road between -kRoadHalfWidthM and +kRoadHalfWidthM.
    static constexpr double kRoadHalfWidthM = 2.5;

    struct Rider {
        QString name;
        bool isYou = false;
        bool isPaceRider = false;      // RaceBot::isPaceRider(): shelters others, takes no shelter, so its speed is its watts
        RiderShape shape;              // the body it is drawn with
        bool isRemote = false;         // another person, over the network (addRemoteRider())
        bool away = false;             // a remote rider not on the road now (setRemoteAway()): not drawn, shelters nobody
        double riderKg = 75.0;         // body weight, for W/kg
        double ftpWattsPerKg = 0.0;    // a bot's steady W/kg; yours comes from your profile
        double massKg = 83.0;          // rider plus bike, for the physics
        double cda = 0.30;
        double distanceM = 0.0;
        double lateralM = 0.0;         // across the road, 0 in the middle, + to the right
        double speedMps = 0.0;
        double accelMps2 = 0.0;        // yours, over half a second: the others move you on by it
        double powerW = 0.0;           // bots push less while sheltered
        double draftReduction = 0.0;   // share of air drag saved
        double powerSaving = 0.0;      // share of power saved ("saving 24 %")
        int draftingBehind = -1;       // rider index of the wheel being followed
        int ridersSheltering = 0;      // riders within draft range ahead
        double shelterToYou = 0.0;     // share of a full wheel's draft this rider gives you
        std::optional<double> finishTimeSec;
        bool joinedLate = false;       // not from the start line: rides along, but has no place or time in the results
    };

    /// \a referenceCda is the CdA of a 75 kg rider in your position; every
    /// rider's own, yours included, follows their weight (RacePhysics::cdaForWeight).
    /// Fitted to your height (RacePhysics::cdaForHeight()) it fits the bots too: they are your size.
    RaceSimulation(RaceCourse course, QString yourName, double yourRiderKg, double yourBikeKg, double referenceCda);

    static constexpr double kBotBikeMassKg = 8.0;

    /// Somebody on the road between two reports. Every screen moves them on with movedOn(), so all have them at the same place.
    struct Moving {
        double distanceM = 0.0;
        double speedMps = 0.0;
        double accelMps2 = 0.0;
    };
    static Moving movedOn(const Moving &from, double seconds);

    /// Bots ride your bike in your position (same bike mass), their CdA set by
    /// their own weight.
    void addBot(const RaceBot &bot);
    /// Another person in the same event, riding at the power their client
    /// reports (setRemoteRider()). Simulated here between reports like a
    /// bot, so they move smoothly and shelter whoever is on their wheel; the
    /// positions they report pull them back into place. Returns their index
    /// in riders().
    int addRemoteRider(const QString &name, double riderKg, const RiderShape &shape = {});
    /// A report from \a index's client: their power now and where they are.
    /// A position \a ageSec old is moved on first.
    void setRemoteRider(int index, double watts, double distanceM, double ageSec = 0.0,
                        std::optional<double> speedMps = std::nullopt, std::optional<double> lateralM = std::nullopt,
                        double accelMps2 = 0.0);
    /// \a index goes exactly as setRemoteRider() says, at that speed whatever the road does under
    /// them, also in a group kept together: their own road is not where you see them.
    void setRemoteCarried(int index, bool carried);
    /// \a index finished in \a seconds, by their own clock (the simulation's guess
    /// stands until then). They ride on past the line, where they say they are.
    void setRemoteFinish(int index, double seconds) { m_riders[index].finishTimeSec = seconds; }
    void setRemoteJoinedLate(int index) { m_riders[index].joinedLate = true; }
    /// You join a ride under way: on the road there, at that speed, before your first step. No finish
    /// time, place or best of yours counts then; a climb ridden from its foot does.
    /// For kHoldSec the wheel of rider \a behind carries you at its speed, while you get up to yours.
    void joinLate(double distanceM, double lateralM, double speedMps, int behind = -1);
    static constexpr double kHoldSec = 20.0;
    /// How much longer you are held there; 0 once on your own watts.
    double heldForSec() const { return m_heldBehind > 0 ? std::max(0.0, kHoldSec - m_elapsedSec) : 0.0; }
    bool joinedLate() const { return you().joinedLate; }
    /// Where your ride began: 0 from the start line.
    double joinedAtM() const { return m_joinedAtM; }
    /// Not heard from, or gone: off the road until they are back.
    void setRemoteAway(int index, bool away);
    /// The other people ride as one group with you whatever anyone's watts:
    /// each in their place in it, moving with you, and nobody drafts.
    void setKeepTogether(bool together) { m_keepTogether = together; }
    bool keepsTogether() const { return m_keepTogether; }
    /// The group from front to back, by rider index (0: you). Until told, you are at the back.
    void setGroupOrder(const QVector<int> &order) { m_groupOrder = order; }
    const QVector<int> &groupOrder() const { return m_groupOrder; }
    /// In a group kept together: you go where it goes, at its speed, instead of on your own watts.
    /// \a front is whoever is at the front now; yours is the place setGroupOrder() gives you behind them.
    /// From far off you are put there, and that is not road you rode.
    /// A climb ridden this way is not timed. nullopt: on your own watts, as whoever sets the pace is.
    void followGroup(const std::optional<Moving> &front) { m_front = front; }
    /// The \a place-th rider of the group (0: the front): metres behind the front, and across the road.
    static double groupBehindM(int place);
    static double groupLateralM(int place);
    /// The same with everyone swaying a little, alike on every screen: by a clock they share, in seconds.
    void setSharedClock(double seconds) { m_sharedSec = seconds; }
    double groupBehindNowM(int place) const;
    double groupLateralNowM(int place) const;
    /// Puts you on grid slot \a yourSlot (0 is the front row) and the bots,
    /// in the order they were added, on the others. Call before the start.
    void lineUp(int yourSlot);
    /// Your live power. Shown at once (warming up before the start too); it
    /// only moves you when the race steps.
    void setYourPower(double watts);
    /// Every bot rides at \a share of its own power (1 = its usual pace).
    void setBotEffort(double share) { m_botEffort = share; }
    /// In a workout the pace rider rides its target, \a watts, a little more or less to stay just
    /// ahead of you; 0: no target now, back to its own steady watts.
    void setPaceRiderTarget(double watts);
    int paceRiderShownWatts(int riderIndex) const;

    /// After your finish: everyone rides on along \a road (the course's
    /// endless road: more laps, or back the way you came). Bots who finished
    /// before you are ahead by their lead and ride easy; the results stand
    /// (resultSec()). Every ghost stays behind.
    void rideOn(RaceCourse road);

    /// No finish: a workout's endless road, which grows as anyone nears its end, as it does riding on after one.
    void setNeverEnds() { m_neverEnds = true; }

    /// Advance the race by \a dtSec of riding.
    void step(double dtSec);

    const RaceCourse &course() const { return m_course; }
    const QVector<Rider> &riders() const { return m_riders; }
    const Rider &you() const { return m_riders.constFirst(); }
    double elapsedSec() const { return m_elapsedSec; }
    bool youFinished() const { return you().finishTimeSec.has_value(); }
    /// The time a rider finished in, if they have; yours too once you ride on.
    std::optional<double> resultSec(int riderIndex) const;
    /// Where the course finishes, also once the road goes on past it.
    double finishLineM() const { return m_finishLineM; }

    /// Rider indexes in race order: finishers by time, then by distance.
    QVector<int> standings() const;
    /// How many are in the ride: whoever left before finishing is not.
    int fieldSize() const;
    /// Your position in the race, 1-based; among people only when there are others
    /// (your pace rider is on no one else's road).
    int yourPosition() const;
    /// Time gap from you to \a riderIndex in seconds: negative = ahead of you.
    double gapToYouSec(int riderIndex) const;
    /// Whole laps between you and a rider on a loop: positive when they are
    /// behind you (you lapped them), negative when they lapped you.
    int lapsToYou(int riderIndex) const;

    /// Your ride so far: race distance at each whole second.
    const QVector<float> &yourTrack() const { return m_yourTrack; }

    /// Your best finish on the course, for the gap to it.
    void setBestRide(const RaceGhost &ride) { m_bestRide = ride; }
    /// In a time trial that best rides the road too, as a ghost (it drafts and shelters nobody).
    void setTimeTrial(bool timeTrial) { m_timeTrial = timeTrial; }
    bool isTimeTrial() const { return m_timeTrial; }
    /// Where the ghost is \a aheadSec from now; nothing once it has finished.
    std::optional<double> rideGhostDistanceM(double aheadSec = 0.0) const;
    const std::optional<RaceGhost> &bestRide() const { return m_bestRide; }
    /// How far behind your best ride you are, in seconds (negative: ahead),
    /// at the point you have reached.
    std::optional<double> bestRideGapSec() const;

    /// Your best ride up the climb \a key (metres from its foot each second).
    /// It sets off from the foot with you and races you to the top; it does
    /// not draft or shelter anyone.
    void setClimbGhost(const QString &key, const RaceGhost &ghost) { m_climbGhosts.insert(key, ghost); }
    bool hasClimbGhost(const QString &key) const { return m_climbGhosts.contains(key); }
    /// Where the climb's ghost is \a aheadSec from now; nothing off the climbs.
    std::optional<double> ghostDistanceM(double aheadSec = 0.0) const;
    /// How far behind the climb's ghost you are, in seconds (negative: ahead of it).
    std::optional<double> climbGhostGapSec() const;

    /// A climb you rode from foot to top: its index in course().climbs(), and
    /// the metres from its foot at each second.
    struct ClimbEffort {
        int climb = 0;
        double seconds = 0.0;
        QVector<float> track;
    };
    const QVector<ClimbEffort> &climbEfforts() const { return m_climbEfforts; }
    /// The climb you are on now (index in course().climbs()) and the race
    /// time you started it.
    struct OnClimb {
        int climb = 0;
        double startedAtSec = 0.0;
    };
    std::optional<OnClimb> onClimb() const;

    /// How far \a to is ahead of \a from on the road, laps aside.
    double roadGapM(const Rider &from, const Rider &to) const;

private:
    void updateDrafting();
    double paceRiderWatts(const Rider &rider) const;
    bool isOnlyYours(const Rider &rider) const { return rider.isPaceRider && !m_remote.isEmpty(); }
    void placeGroup(double dtSec);
    void moveWithGroup(Moving &front, double dtSec);
    static double catchUpM(double offM, double dtSec);
    static double settleM(double gapM, double movedM, double dtSec);
    /// Of the road under \a rider: more on cobbles.
    double rollingResistanceOf(const Rider &rider) const;
    double speedAfter(int riderIndex, double watts, double dtSec, double grade, int *heldBehind,
                      bool *strongEnough) const;
    void steer(int riderIndex, int heldBehind, double dtSec);
    bool inLine(int riderIndex, int otherIndex) const;
    void noteYourProgress(double fromM, double toM, double fromSec, double toSec);
    const RaceGhost *activeClimbGhost(double *footM, double *startedAtSec) const;

    RaceCourse m_course;
    // A point-to-point road's way on past the line (round the turn and back
    // down), for the bots that finish before you: they ride on down it.
    std::optional<RaceCourse> m_roadOn;
    QVector<Rider> m_riders;          // index 0 is you
    QVector<RaceBot> m_bots;          // m_bots[i] drives m_riders[i + 1]
    struct RemoteReport {
        double watts = 0.0;
        double offsetM = 0.0;   // reported minus simulated, still to make up
        // What their own race says, or nothing from an older app: then they ride and steer like a bot.
        std::optional<double> speedOffsetMps;
        std::optional<double> lateralM;
        bool carried = false;
        bool justBack = false;   // on the road again: the next report puts them in place at once
        double theirMps = 0.0;   // moved on from the report
        double theirMps2 = 0.0;
    };
    QHash<int, RemoteReport> m_remote;   // by rider index
    void putInPlace(Rider &rider, RemoteReport &report) const;
    bool isCarried(int index) const { return m_remote.value(index).carried; }
    void moveCarried(int index, double dtSec);
    bool m_keepTogether = false;
    QVector<int> m_groupOrder;
    std::optional<Moving> m_front;   // of the group, while you follow it
    double m_sharedSec = 0.0;
    double m_joinedAtM = 0.0;
    int m_heldBehind = -1;      // the wheel you joined late on
    double m_heldGapM = 0.0;
    double m_referenceCda = 0.30;
    double m_yourPowerW = 0.0;
    double m_botEffort = 1.0;
    double m_paceTargetW = 0.0;
    QVector<double> m_smoothedPowerW;   // per rider, of what they are willing to push
    QVector<double> m_smoothedSpeedMps; // per rider, over a few seconds
    QVector<double> m_strongForSec;     // per rider: how long they could have ridden past their wheel
    static double laneOf(int riderIndex);
    double startDistanceM(int slot) const;
    double startLateralM(int slot) const;
    double groupLaneOf(int riderIndex) const;
    std::optional<double> groupCentreFor(int riderIndex) const;
    QVector<bool> m_tuckingIn;          // per bot: easing back to slot in behind a rider beside it
    int m_yourWheel = -1;               // the wheel you steer in behind (steerYou())
    void steerYou(double dtSec);
    std::optional<double> lineRoundOthers(int riderIndex, double wantedM) const;
    double m_elapsedSec = 0.0;
    QVector<float> m_yourTrack;
    // Out of the race: finished, until everyone rides on past the line.
    bool outOfRace(const Rider &rider) const { return rider.away || (rider.finishTimeSec && !m_rollingOn); }
    // Whoever has finished rides on (out of the race) while you are still racing: round the loop, or back down the road.
    bool rollsPastLine(const Rider &rider) const
    {
        return m_rollingOn || (!rider.isYou && (m_course.isLoop() || m_roadOn));
    }
    std::optional<RaceGhost> m_bestRide;
    bool m_timeTrial = false;
    double m_finishLineM = 0.0;               // the course's finish, kept when the road goes on past it
    std::optional<double> m_yourResultSec;   // your finish time, once you ride on past the line
    bool m_neverEnds = false;
    void growRoad();
    bool m_rollingOn = false;                // past your finish: everyone rides on, the results stand
    QHash<QString, RaceGhost> m_climbGhosts;
    QVector<ClimbEffort> m_climbEfforts;
    QVector<std::optional<double>> m_climbStartSec;   // per climb, once you pass its foot
};

#endif // RACESIMULATION_H
