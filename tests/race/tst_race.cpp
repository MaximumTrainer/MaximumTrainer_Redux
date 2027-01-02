#include <array>
#include <memory>
#include <QSet>
#include <random>
#include <QtTest>
#include <QMap>
#include <QTemporaryDir>

#include "graphicsquality.h"
#include "courseterrainmesh.h"
#include "rockfaces.h"
#include "racebot.h"
#include "coursesound.h"
#include "racecamera.h"
#include "racecourse.h"
#include "racephysics.h"
#include "gearshifts.h"
#include "racepose.h"
#include "racescenery.h"
#include "racesimulation.h"
#include "rowingphysics.h"
#include "raceghost.h"
#include "climbsplits.h"
#include "courserecords.h"
#include "courseridesummary.h"
#include "virtual_gear.h"

#include "raceweather.h"

#include <algorithm>
#include <cmath>

namespace {

RaceCourse loadCourse(const QString &id)
{
    const auto course = RaceCourse::fromFile(QStringLiteral(MT_COURSES_DIR "/%1.json").arg(id));
    if (!course)
        qFatal("cannot load course %s", qPrintable(id));
    return *course;
}

double steadySpeedKphFor(double watts, double massKg, double cda)
{
    double speed = 0.0;
    for (int tick = 0; tick < 4000; ++tick)
        speed = RacePhysics::stepSpeed(speed, watts, massKg, cda, 0.0, 0.0, 0.1);
    return speed * 3.6;
}

double steadySpeedKph(double watts, double massKg, double grade, double draft = 0.0)
{
    double speed = 0.0;
    for (int tick = 0; tick < 4000; ++tick)
        speed = RacePhysics::stepSpeed(speed, watts, massKg, 0.30, grade, draft, 0.1);
    return speed * 3.6;
}

} // namespace

class TstRace : public QObject
{
    Q_OBJECT

private slots:
    // The road's sounds: each place its own, never clipping, and silence when paused or off.
    void courseSound_followsTheRide()
    {
        constexpr int kRate = 48000;
        struct Heard { double loudness; double peak; double left; double right; };
        auto stones = std::make_shared<CourseSound::Clip>();
        stones->rate = 22050.0f;
        for (int index = 0; index < 22050; ++index)
            stones->samples.push_back(static_cast<float>((index * 7919) % 101 - 50) / 250.0f);
        auto hear = [&stones](const CourseSound::Scene &scene, int volume) {
            CourseSound::Mixer mixer(kRate);
            mixer.setCobbles(stones);
            mixer.setVolume(volume);
            mixer.setScene(scene);
            std::vector<float> samples(static_cast<std::size_t>(kRate) * 2 * 24);
            constexpr std::size_t kBlock = 480;
            for (std::size_t frame = 0; frame < samples.size() / 2; frame += kBlock)
                mixer.render(&samples.at(2 * frame), kBlock);
            Heard heard{0.0, 0.0, 0.0, 0.0};
            for (std::size_t index = samples.size() / 2; index < samples.size(); ++index) {
                const double sample = static_cast<double>(samples.at(index));
                heard.loudness += sample * sample;
                (index % 2 == 0 ? heard.left : heard.right) += sample * sample;
                heard.peak = std::max(heard.peak, std::isfinite(sample) ? std::abs(sample) : 1e9);
            }
            heard.loudness = std::sqrt(heard.loudness / static_cast<double>(samples.size() / 2));
            return heard;
        };
        CourseSound::Scene road;
        road.riding = true;
        road.speedMps = 8.0;
        road.cadenceRpm = 85.0;
        const Heard plain = hear(road, 100);
        QVERIFY(plain.loudness > 0.01);
        QVERIFY(hear(road, 30).loudness < plain.loudness * 0.3);
        QCOMPARE(hear(road, 0).peak, 0.0);
        CourseSound::Scene paused = road;
        paused.riding = false;
        QCOMPARE(hear(paused, 100).peak, 0.0);
        CourseSound::Scene slow = road;
        slow.speedMps = 2.5;
        QVERIFY(hear(slow, 100).loudness < plain.loudness * 0.7);
        for (double CourseSound::Scene::*more : {&CourseSound::Scene::cobbles, &CourseSound::Scene::rain}) {
            CourseSound::Scene busier = road;
            busier.*more = 1.0;
            const Heard busy = hear(busier, 100);
            QVERIFY(busy.loudness > plain.loudness * 1.03);
            QVERIFY(busy.left < busy.right * 1.6 && busy.right < busy.left * 1.6);   // on both sides alike
        }
        // Without the bike and the wind an empty road is silent.
        CourseSound::Scene hushed = road;
        hushed.bike = hushed.wind = false;
        QVERIFY(hear(hushed, 100).loudness < plain.loudness * 0.01);
        CourseSound::Scene all{true, false, 20.0, 110.0, 1.0, 1.0, 1.0, 1.0, 0.0};
        // On the water each stroke stands out of the hull's wash.
        CourseSound::Scene gliding{true, true, 4.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        CourseSound::Scene rowing = gliding;
        rowing.cadenceRpm = 26.0;
        QVERIFY(hear(rowing, 100).peak > hear(gliding, 100).peak * 1.5);
        QVERIFY(hear(all, 100).peak < 0.97);   // not driven flat against the limit
    }

    // An animal is louder the nearer it stands, and heard from its side; the others stay silent.
    void courseSound_hearsAnimalsFromWhereTheyStand()
    {
        using CourseSound::Animal;
        constexpr int kRate = 48000;
        auto clips = std::make_shared<CourseSound::Clips>();
        CourseSound::Clip moo{Animal::Cow, 22050.0f, std::vector<float>(22050)};
        for (std::size_t index = 0; index < moo.samples.size(); ++index)
            moo.samples.at(index) = 0.3f * std::sin(0.06f * static_cast<float>(index));
        clips->push_back(moo);
        auto hear = [&clips](Animal animal, double level, double pan) {
            CourseSound::Mixer mixer(kRate);
            mixer.setVolume(100);
            mixer.setClips(clips);
            CourseSound::Scene quiet;
            quiet.riding = true;
            quiet.bike = quiet.wind = false;
            quiet.animals.at(static_cast<std::size_t>(animal)) = {level, pan};
            mixer.setScene(quiet);
            std::vector<float> samples(static_cast<std::size_t>(kRate) * 2 * 20);
            mixer.render(samples.data(), samples.size() / 2);
            std::pair<double, double> ears{0.0, 0.0};
            for (std::size_t index = 0; index < samples.size(); ++index) {
                const double sample = static_cast<double>(samples.at(index));
                (index % 2 == 0 ? ears.first : ears.second) += sample * sample;
            }
            return ears;
        };
        const auto [nearLeft, nearRight] = hear(Animal::Cow, 0.8, -0.8);
        QVERIFY(nearLeft > 1.0);
        QVERIFY(nearLeft > nearRight * 4.0);
        const auto [farLeft, farRight] = hear(Animal::Cow, 0.2, 0.8);
        QVERIFY(farRight > farLeft * 4.0);
        QVERIFY(farRight > 0.0 && farRight < nearLeft * 0.2);
        QCOMPARE(hear(Animal::Cow, 0.0, 0.0), std::pair(0.0, 0.0));
        QCOMPARE(hear(Animal::Goose, 0.8, 0.0), std::pair(0.0, 0.0));   // no recording of one here
    }

    // The splash comes as the blades drawn on screen go in, wherever in the stroke the sound began.
    void courseSound_splashesAsTheBladesGoIn()
    {
        constexpr int kRate = 48000;
        constexpr double kStrokesPerSec = 24.0 / 60.0;
        constexpr std::size_t kFrameSamples = kRate / 60;
        for (const double startAt : {0.0, 0.3, 0.55, 0.9}) {
            CourseSound::Mixer mixer(kRate);
            mixer.setVolume(100);
            CourseSound::Scene rowing;
            rowing.riding = rowing.onWater = true;
            rowing.speedMps = 4.0;
            rowing.cadenceRpm = 24.0;
            std::vector<float> samples(kFrameSamples * 2);
            double justAfterCatch = 0.0;
            double restOfStroke = 0.0;
            for (int frame = 0; frame < 60 * 30; ++frame) {
                const double sec = frame / 60.0;
                rowing.stroke = std::fmod(startAt + sec * kStrokesPerSec, 1.0);
                mixer.setScene(rowing);
                mixer.render(samples.data(), kFrameSamples);
                if (sec < 6.0)
                    continue;
                const double peak = std::abs(static_cast<double>(*std::max_element(samples.cbegin(), samples.cend(), [](float a, float b) { return std::abs(a) < std::abs(b); })));
                double &heard = rowing.stroke < 0.08 || rowing.stroke > 0.98 ? justAfterCatch : restOfStroke;
                heard = std::max(heard, rowing.stroke > 0.2 || rowing.stroke < 0.08 || rowing.stroke > 0.98 ? peak : 0.0);
            }
            QVERIFY2(justAfterCatch > restOfStroke * 1.8, qPrintable(QStringLiteral("%1 %2 %3").arg(startAt).arg(justAfterCatch).arg(restOfStroke)));
        }
    }

    void crowd_isWhereTheRaceIs()
    {
        const auto alpe = RaceCourse::fromFile(QStringLiteral(MT_COURSES_DIR "/alpe-dhuez.json"));
        QVERIFY(alpe);
        QVERIFY(alpe->crowdAt(alpe->totalDistanceM() - 30.0) > 0.8);
        QVERIFY(alpe->crowdAt(10.0) >= 0.5);
        QVERIFY(alpe->crowdAt(6000.0) < 0.2);
    }

    void crowd_comesOntoTheRoadOnlyOnBigClimbs()
    {
        const QHash<QString, int> parties{{QStringLiteral("alpe-dhuez"), 2}, {QStringLiteral("mont-ventoux"), 2}, {QStringLiteral("milan-sanremo"), 1},
                                          {QStringLiteral("central-park"), 0}, {QStringLiteral("longchamp"), 0}, {QStringLiteral("flanders"), 0}, {QStringLiteral("cap-de-formentor"), 2}};
        for (auto expected = parties.cbegin(); expected != parties.cend(); ++expected) {
            const auto course = RaceCourse::fromFile(QStringLiteral(MT_COURSES_DIR "/%1.json").arg(expected.key()));
            QVERIFY(course);
            QVERIFY2(course->climbParties().size() == expected.value(), qPrintable(QStringLiteral("%1 %2").arg(expected.key()).arg(course->climbParties().size())));
            for (const RaceCourse::ClimbParty &party : course->climbParties()) {
                QVERIFY(course->elevationAt(party.toM) - course->elevationAt(party.fromM) > 0.04 * (party.toM - party.fromM));
                QVERIFY(party.fromM >= 60.0);
                QVERIFY(party.toM <= course->totalDistanceM() - 160.0);
                QVERIFY(course->crowdAt((party.fromM + party.toM) / 2.0) >= 0.7);
            }
        }
        const auto royal = RaceCourse::fromFile(QStringLiteral(MT_COURSES_DIR "/mont-royal.json"));
        QVERIFY(royal);
        QVERIFY(royal->climbParties().size() <= 1);
    }

    void camera_goesRoundEveryViewAndIsRemembered()
    {
        RaceCamera::View view = RaceCamera::View::Behind;
        QSet<QString> seen;
        for (std::size_t press = 0; press < RaceCamera::kChoices.size(); ++press) {
            seen.insert(RaceCamera::key(view));
            QCOMPARE(RaceCamera::fromKey(RaceCamera::key(view)), view);
            view = RaceCamera::next(view, false);
        }
        QCOMPARE(view, RaceCamera::View::Behind);
        QCOMPARE(seen.size(), static_cast<qsizetype>(RaceCamera::kChoices.size()));
        // No longer offered, and never known.
        for (const char *gone : {"side", "wheel", "nonsense"})
            QCOMPARE(RaceCamera::fromKey(QLatin1String(gone)), RaceCamera::View::Behind);
        // A rower looks at the stern: every view but their own.
        int presses = 0;
        do {
            view = RaceCamera::next(view, true);
            QVERIFY(view != RaceCamera::View::FirstPerson);
            ++presses;
        } while (view != RaceCamera::View::Behind);
        QCOMPARE(presses, static_cast<int>(RaceCamera::kChoices.size()) - 1);
    }

    // Weaving over the road's middle leaves the camera where it is; staying over there moves it once.
    void camera_doesNotJumpAboutAsYouWeave()
    {
        RaceCamera::SideOfYou side;
        side.follow(1.2, 0.0, 1, false);
        QCOMPARE(side.cut(), -1.0);
        double sec = 0.0;
        for (int weave = 0; weave < 20; ++weave)
            for (int frame = 0; frame < 60; ++frame)
                side.follow(weave % 2 == 0 ? -1.2 : 1.2, sec += 1.0 / 30.0, 1, false);
        QCOMPARE(side.cut(), -1.0);
        int cuts = 0;
        for (int frame = 0; frame < 600; ++frame) {
            const double before = side.cut();
            const double easedBefore = side.eased();
            side.follow(-1.2, sec += 1.0 / 30.0, 1, false);
            cuts += side.cut() != before;
            QVERIFY(std::abs(side.eased() - easedBefore) < 0.1);
        }
        QCOMPARE(cuts, 1);
        QCOMPARE(side.cut(), 1.0);
        // TV holds its side for the whole shot; the next shot picks again.
        side.follow(1.2, sec, 2, true);
        QCOMPARE(side.cut(), -1.0);
        for (int frame = 0; frame < 600; ++frame)
            side.follow(-1.2, sec += 1.0 / 30.0, 2, true);
        QCOMPARE(side.cut(), -1.0);
        side.follow(-1.2, sec, 3, true);
        QCOMPARE(side.cut(), 1.0);
    }

    // TV cuts to another view each time, holds each a while, and shows you from behind at the start.
    void tvCamera_changesEveryFewSeconds()
    {
        QCOMPARE(RaceCamera::tvShot(0.0).view, RaceCamera::View::Behind);
        RaceCamera::TvShot last = RaceCamera::tvShot(0.0);
        for (int tenth = 1; tenth < 3000; ++tenth) {
            const double sec = tenth / 10.0;
            const RaceCamera::TvShot shot = RaceCamera::tvShot(sec);
            QVERIFY(shot.view != RaceCamera::View::Tv);
            QVERIFY(shot.startSec <= sec);
            if (shot.number == last.number)
                continue;
            QCOMPARE(shot.number, last.number + 1);
            QVERIFY(shot.view != last.view);
            QVERIFY(shot.startSec - last.startSec >= 8.0);
            QVERIFY(shot.startSec - last.startSec <= 15.0);
            last = shot;
        }
    }

    // A weather picked by name holds for the whole ride: no shower.
    void weather_pickedHoldsTheWholeRide()
    {
        qunsetenv("MT_RACE_WEATHER");
        const QDate day(2026, 12, 13);
        for (const char *choice : {"fair", "grey", "rain"}) {
            for (int offset = 0; offset < 60; ++offset)
                QVERIFY(!RaceWeather::showerOn(QStringLiteral("alpe-dhuez"), QLatin1String(choice), 14000.0, true, day.addDays(offset)));
        }
        QCOMPARE(RaceWeather::kindOn(QStringLiteral("alpe-dhuez"), QStringLiteral("grey"), day), RaceWeather::Kind::Grey);
    }

    // Grey sky before the rain, the drops for the shower, the road soaked
    // and then drying for a while after.
    void weather_showerComesAndGoes()
    {
        const RaceWeather::Shower shower{5000.0, 8000.0};
        auto at = [&](double metres) { return RaceWeather::stateAt(RaceWeather::Kind::Fair, shower, metres); };
        QCOMPARE(at(1000.0).grey, 0.0);
        QCOMPARE(at(1000.0).rain, 0.0);
        QCOMPARE(at(1000.0).wet, 0.0);
        QVERIFY(at(4600.0).grey > 0.3);
        QCOMPARE(at(4600.0).rain, 0.0);
        QCOMPARE(at(6500.0).rain, 1.0);
        QCOMPARE(at(6500.0).wet, 1.0);
        QCOMPARE(at(6500.0).grey, 1.0);
        QCOMPARE(at(8500.0).rain, 0.0);
        QVERIFY(at(8500.0).wet > 0.5);
        QVERIFY(at(8500.0).grey > 0.3);
        QCOMPARE(at(11000.0).wet, 0.0);
        QCOMPARE(at(11000.0).grey, 0.0);
        // A grey day keeps its cloud cover after the shower.
        QCOMPARE(RaceWeather::stateAt(RaceWeather::Kind::Grey, shower, 11000.0).grey, 0.85);
    }

    // On Random some days bring a shower, not most; the mountains more often;
    // never on a day of rain; always well inside the ride.
    void weather_showersOnSomeRandomDays()
    {
        qunsetenv("MT_RACE_WEATHER");
        const QDate first(2026, 1, 1);
        constexpr int kDays = 730;
        constexpr double kRideM = 30000.0;
        int mountainShowers = 0;
        int flatShowers = 0;
        for (int offset = 0; offset < kDays; ++offset) {
            const QDate day = first.addDays(offset);
            for (const bool mountains : {true, false}) {
                const auto shower = RaceWeather::showerOn(QStringLiteral("milan-sanremo"), QStringLiteral("random"), kRideM, mountains, day);
                if (!shower)
                    continue;
                (mountains ? mountainShowers : flatShowers) += 1;
                QVERIFY(RaceWeather::kindOn(QStringLiteral("milan-sanremo"), QStringLiteral("random"), day) != RaceWeather::Kind::Rain);
                QVERIFY(shower->startM >= 0.2 * kRideM);
                QVERIFY(shower->endM <= 0.8 * kRideM + 1.0);
                QVERIFY(shower->endM - shower->startM >= 1500.0);
            }
        }
        QVERIFY2(flatShowers > kDays / 10 && flatShowers < kDays * 3 / 10, qPrintable(QString::number(flatShowers)));
        QVERIFY2(mountainShowers > flatShowers, qPrintable(QStringLiteral("%1 vs %2").arg(mountainShowers).arg(flatShowers)));
        QVERIFY(!RaceWeather::showerOn(QStringLiteral("milan-sanremo"), QStringLiteral("random"), 2000.0, true, first));
    }

    void graphicsQuality_levelsDrawLessAndKeepTheirNames()
    {
        using GraphicsQuality::Level;
        const auto low = GraphicsQuality::budget(Level::Low);
        const auto medium = GraphicsQuality::budget(Level::Medium);
        const auto high = GraphicsQuality::budget(Level::High);
        QCOMPARE(high.renderScale, 1.0);
        QVERIFY(low.renderScale < medium.renderScale && medium.renderScale < high.renderScale);
        QVERIFY(low.sampleCount <= medium.sampleCount && medium.sampleCount <= high.sampleCount);
        QVERIFY(low.shadowMapPx <= medium.shadowMapPx && medium.shadowMapPx <= high.shadowMapPx);
        QVERIFY(low.detailTreeM < medium.detailTreeM && medium.detailTreeM < high.detailTreeM);
        QVERIFY(low.distantTreeM < medium.distantTreeM && medium.distantTreeM < high.distantTreeM);
        // treeoutline.vert inks only the detailed shape, out to 90 m.
        QVERIFY(low.detailTreeM >= 90.0f);
        for (const Level level : {Level::Low, Level::Medium, Level::High})
            QCOMPARE(GraphicsQuality::fromKey(GraphicsQuality::key(level)), level);
        QVERIFY(!GraphicsQuality::fromKey(QString()));
        QVERIFY(!GraphicsQuality::fromKey(QStringLiteral("ultra")));
    }

    void graphicsQuality_firstGuessAndTarget()
    {
        using GraphicsQuality::Device;
        using GraphicsQuality::Level;
        QCOMPARE(GraphicsQuality::guess(Device::Software, "llvmpipe (LLVM 19)"), Level::Low);
        QCOMPARE(GraphicsQuality::guess(Device::Unknown, "llvmpipe (LLVM 19)"), Level::Low);
        QCOMPARE(GraphicsQuality::guess(Device::Discrete, "NVIDIA GeForce GTX 1650"), Level::High);
        QCOMPARE(GraphicsQuality::guess(Device::Integrated, "AMD Radeon 780M (radeonsi, gfx1103)"), Level::High);
        // Direct3D names the card but not its kind.
        QCOMPARE(GraphicsQuality::guess(Device::Unknown, "NVIDIA GeForce RTX 2070"), Level::High);
        QCOMPARE(GraphicsQuality::guess(Device::Unknown, "AMD Radeon RX 6600"), Level::High);
        QCOMPARE(GraphicsQuality::guess(Device::Unknown, "AMD Radeon(TM) RX Vega 11 Graphics"), Level::Medium);
        QCOMPARE(GraphicsQuality::guess(Device::Unknown, "Intel(R) UHD Graphics 620"), Level::Low);
        QCOMPARE(GraphicsQuality::guess(Device::Integrated, "Apple M2"), Level::High);
        QCOMPARE(GraphicsQuality::guess(Device::Integrated, "Intel(R) UHD Graphics 620"), Level::Low);
        QCOMPARE(GraphicsQuality::guess(Device::Integrated, "Intel(R) Iris(R) Xe Graphics"), Level::Medium);
        QCOMPARE(GraphicsQuality::targetFps(60.0), 45.0);
        QCOMPARE(GraphicsQuality::targetFps(144.0), 45.0);   // never more than 60's
        QCOMPARE(GraphicsQuality::targetFps(0.0), 45.0);     // the screen did not say
        QCOMPARE(GraphicsQuality::targetFps(30.0), 22.5);
        QVERIFY(GraphicsQuality::holdsFrameRate(50.8, 45.0));
        QVERIFY(!GraphicsQuality::holdsFrameRate(40.0, 45.0));
        // The processor sets the pace: less graphics would not be faster.
        QCOMPARE(GraphicsQuality::suggest({{Level::High, 30.0}, {Level::Medium, 31.0}, {Level::Low, 33.0}}, 45.0), Level::High);
        QCOMPARE(GraphicsQuality::suggest({{Level::High, 20.0}, {Level::Medium, 34.0}, {Level::Low, 38.0}}, 45.0), Level::Medium);
        QCOMPARE(GraphicsQuality::suggest({{Level::High, 12.0}, {Level::Medium, 20.0}, {Level::Low, 34.0}}, 45.0), Level::Low);
        // None holds 45: all ride at 30, so the best that holds 30 (an RTX 2070
        // held back by the processor, 12 Dec).
        QCOMPARE(GraphicsQuality::suggest({{Level::High, 33.0}, {Level::Medium, 39.7}, {Level::Low, 38.3}}, 45.0), Level::High);
        // One that does hold 45 still wins: 60 frames a second in the ride.
        QCOMPARE(GraphicsQuality::suggest({{Level::High, 33.0}, {Level::Medium, 40.0}, {Level::Low, 80.0}}, 45.0), Level::Low);
        QCOMPARE(GraphicsQuality::suggest({{Level::High, 22.0}, {Level::Medium, 48.0}}, 45.0), Level::Medium);
    }

    void bundledCourses_loadWithSaneShape_data();
    void bundledCourses_loadWithSaneShape();
    void loopCourse_wrapsLapsAndGoesOnPastTheFinish();
    void flatCourse_staysFlat();
    void climbs_areFoundOncePerLapAndNamed();
    void endless_loopAddsLapsAndClimbsUpAndBack();
    void endless_ridingOnTurnsStraightRound();
    void start_noPowerStaysOnTheLineDownhill();
    void course_roadGoesOnPastTheEnd();
    void finish_aBotThatFinishesFirstRidesOnBackDown();
    void rideSummary_survivesASaveAndSitsBesideTheRide();
    void climbs_aLongSteadyClimbIsMarkedFootToTop();
    void ghost_replaysARideAndGivesTheGap();
    void records_keepOnlyTheBestAndSurviveAReload();
    void records_keepABestForEachNumberOfLaps();
    void loopCourse_withLapsSetsItsLength();
    void race_recordsYourTrackAndClimbTimes();
    void climb_gradeAndNextClimbMatchTheProfile();
    void malformedCourse_isRejected();

    void physics_speedsMatchKnownNumbers();
    void drafting_fadesWithGapAndIsCapped();
    void drafting_savesMoreOnTheFlatThanOnAClimb();

    void defaultField_hasAPaceGroupAndASpread();
    void customField_followsCountAndRange();
    void bots_atTheSameWattsPerKgRideTogether();
    void bots_fieldAroundYourLevel();
    void paceRider_holdsItsWattsWhateverIsAround();
    void paceRider_isEasierToFollowThanToLead();
    void paceRider_ridesAWorkoutsTargetsWithYou();
    void paceRider_isOnlyYoursAmongFriends();
    void remoteRider_ridesAtTheirReportedPower();
    void remoteRider_isPulledSmoothlyToWhereTheySay();
    void remoteRider_sheltersYouLikeABot();
    void wholeRoom_everyoneSeesTheSameRide_data();
    void wholeRoom_everyoneSeesTheSameRide();
    void keepTogether_theGroupStaysTogetherAndYourRideIsYours();
    void keepTogether_offPutsRidersWhereTheirDistanceSays();
    void remoteRider_joiningLaterDoesNotMoveYou();
    void remoteRider_awaySheltersNobody();
    void drafting_endsAsYouPassAndTheFrontRiderGainsALittle();
    void twoComputers_theWheelHoldsForFewerWatts();
    void twoComputers_offTheWheelFewerWattsFallBehind();
    void twoComputers_sideBySideNobodyIsPulledAlong();
    void twoComputers_anAttackGetsAway();
    void joiningLate_onlyWhatYouRodeInFullCounts();
    void endlessRoad_neverEnds();
    void friendsLevel_rideBesideNotInsideEachOther();
    void muchFasterFriend_goesRoundNotThrough();
    void joiningLate_theGroupCarriesYouFor20Seconds();
    void bots_followTheWorkoutsEffort();
    void youAtThreeWattsPerKg_canFollowThePaceGroupAndDraft();
    void youAtThreeWattsPerKg_climbWithThePaceGroup();
    void race_finishersAreRankedByTime();
    void race_everyoneRidesOnPastTheLine();
    void loopRace_botsWhoFinishFirstRideOnRound();
    void loopRace_aLappedRiderIsOnYourRoad();
    void bots_sprintForTheLine();
    void bots_rideYourBikeAtAboutYourWeight();
    void youAtTheirPace_holdTheWheelsOnCentralPark();
    void slightlyStrongerWheel_isCaughtOnTheDraftAlone();
    void onAClimb_theDraftIsNotEnoughToHoldAStrongerWheel();
    void nobodyIsGivenMoreThanTheirWatts();
    void shelteredBots_pushLess();
    void bots_atTheSameStrengthStayInOneBunch();
    void bunch_isNoFasterThanItsFrontRow();
    void ridersSideBySide_shelterNobody();
    void wheelYouRideInto_holdsItsLineAndKeepsSheltering();
    void youStoppedWithAFootDown_stayPut();
    void youFarStronger_rideThroughTheStartGrid();
    void sprinters_comePastYouAtTheLine();
    void bunch_spreadsAcrossTheRoad();
    void bunch_movesTogetherLikeASchool();
    void strongBots_rideAwayFromTheBunch();
    void fasterWheelLeaving_isFollowedPastASlowerOne();
    void bunch_shelterCountsForHoldingItsWheels();
    void muchStronger_rideAwayFromAWheel();
    void muchWeaker_areDropped();
    void scenery_staysOffEveryLegOfAHairpin();
    void surroundings_bundledCoursesHaveTheirGround_data();
    void surroundings_bundledCoursesHaveTheirGround();
    void surroundings_roadSitsOnTheGround();
    void surroundings_roadEdgesClearOfTheGround();
    void course_hairpinsRoundedForTheRoadsWidth();
    void surroundings_roadRaisesNoPeaks();
    void surroundings_housesStandOutOfTheHill();
    void surroundings_ventouxIsBareAboveChaletReynard();
    void course_cornersBesideAHouseRoundedToo();
    void surroundings_hairpinBankTakesTheLowerRoad();
    void surroundings_hillGoesOnFromTheTopOfACutting();
    void surroundings_kwaremontIsASunkenLane();
    void surroundings_seaCliffsHaveEvenCrests();
    void rock_runsFromTheRoadsEdgeUnderTheHill();
    void ground_hasNoGapRoundTheDetailedPart();
    void surroundings_lakeStaysLevelUpToItsShore();
    void surroundings_alpeSeesTheEcrinsOnItsHorizon();
    void surroundings_vinesGrowInWineCountryOnly();
    void surroundings_ventouxSummitIsBareLimestone();
    void surroundings_alpeHairpinsCountDownUpTheClimb();
    void surroundings_longchampSeesTheEiffelTower();
    void surroundings_longchampsHorsesRunOnLevelOpenTurf();
    void surroundings_centralParksAvenuesArePavedAndEven();
    void montRoyal_followsTheOfficialProfile();
    void montRoyal_bothPassesMeetAtOneHeight();
    void surroundings_groundStaysUnderTheRoadBehindTheStart();
    void surroundings_courseWithoutSceneryStillLoads();
    void pose_youStandBelow65AndAlwaysSitAgain();
    void pose_aShiftPushesTheLeverOnce();
    void shifts_theHandAnswersAtOnce();
    void shifts_quickOnesFollowOn();
    void pose_cobblesShakeTheBikeMoreThanTheHead();
    void pose_theBodyMovesWithTheEffort();
    void pose_tucksOnlyCoastingDownFast();
    void pose_dropsTakeTurnsWithTheHoods();
    void pose_drinkTakesTheBottleFromItsCage();
    void pose_armGoesUpAndComesBack();
    void pose_botsPedalAtARealCadence();
    void start_ridersLineUpInRowsBehindTheLine();
    void surroundings_treesKnowWhereTheHousesAre();
    void surroundings_parisStreetTreesStandBesideTheRoad();
    void surroundings_buildingPiecesAreSoundShapes_data();
    void surroundings_buildingPiecesAreSoundShapes();
    void surroundings_mountainRoadsHaveRailsSignsAndChurches();
    void surroundings_buildingsTakeTheLocalLook();
    void surroundings_buildingsStayOffTheRoad_data();
    void surroundings_buildingsStayOffTheRoad();
    void wheel_holdsUpToTheDraftSavingOnTheFlat();
    void bunch_holdsWeakerRidersThanOneWheelDoes();
    void wheel_youSprintPastAtOnce();
    void heavierRider_atLowerWattsPerKg_holdsTheFlatButNotTheClimb();
    void mixedWeights_holdingAWheelCostsWhatThePhysicsSays_data();
    void mixedWeights_holdingAWheelCostsWhatThePhysicsSays();
    void mixedWeights_nobodyIsGivenMoreThanTheirWatts();
    void cda_followsWeight();
    void riderShape_followsHeightAndWeight();
    void lightRider_atTheSameWattsPerKg_holdsAHeavyWheelOnTheFlat();
    void gears_easyEndHasManySmallSteps();
    void gears_climbingMakesTheSameGearHarder();
    void rowing_paceMatchesAConcept2Monitor();
    void rowing_basinIsFlatWaterWideEnoughForTheLanes();
    void climbSplits_cutsAKilometreAtATime();
    void surface_cobblesAreSlowerOnEveryLap();
    void surface_followsTheRoadUpAndBack();
    void tunnel_runsUnderTheMountain();
    void roadWear_variesAlongEveryCourse_data();
    void roadWear_variesAlongEveryCourse();
    void roadWear_isTheSameRoadBackDown();
    void climbSplits_timesEachKilometreAgainstYourBest();
    void surroundings_waterLiesLevelOnEveryCourse_data();
    void surroundings_waterLiesLevelOnEveryCourse();
    void surroundings_aLakeKeepsItsWater();
    void rowing_boatsKeepTheirLanesWithNoDraft();
};

void TstRace::bundledCourses_loadWithSaneShape_data()
{
    QTest::addColumn<QString>("id");
    QTest::addColumn<bool>("loop");
    QTest::addColumn<double>("minLapKm");
    QTest::addColumn<double>("maxLapKm");
    QTest::newRow("longchamp") << "longchamp" << true << 4.0 << 7.0;
    QTest::newRow("alpe-dhuez") << "alpe-dhuez" << false << 13.0 << 16.0;
    QTest::newRow("mont-ventoux") << "mont-ventoux" << false << 20.5 << 22.5;
    QTest::newRow("mont-royal") << "mont-royal" << true << 13.0 << 14.2;
    QTest::newRow("milan-sanremo") << "milan-sanremo" << false << 30.5 << 32.5;
    QTest::newRow("flanders") << "flanders" << true << 10.5 << 11.5;
    QTest::newRow("lake-minnewanka") << "lake-minnewanka" << true << 12.5 << 13.6;
    QTest::newRow("cap-de-formentor") << "cap-de-formentor" << false << 19.0 << 20.0;
}

void TstRace::bundledCourses_loadWithSaneShape()
{
    QFETCH(QString, id);
    QFETCH(bool, loop);
    QFETCH(double, minLapKm);
    QFETCH(double, maxLapKm);
    const RaceCourse course = loadCourse(id);
    QCOMPARE(course.id(), id);
    QCOMPARE(course.isLoop(), loop);
    QVERIFY(!course.name().isEmpty());
    QVERIFY(!course.place().isEmpty());
    QVERIFY(course.attribution().contains(QStringLiteral("OpenStreetMap")));
    QVERIFY2(course.lapDistanceM() > minLapKm * 1000 && course.lapDistanceM() < maxLapKm * 1000,
             qPrintable(QString::number(course.lapDistanceM())));
    QVERIFY(course.points().size() > 100);
}

// A workout's road never runs out: a loop gets laps, and a climb becomes up
// to the top and back down, with no jump in the GPS at the turn or the lap.
void TstRace::endless_loopAddsLapsAndClimbsUpAndBack()
{
    const RaceCourse loop = loadCourse(QStringLiteral("mont-royal"));
    const RaceCourse longLoop = loop.endless(200000.0);
    QVERIFY(longLoop.totalDistanceM() >= 200000.0);
    QCOMPARE(longLoop.lapDistanceM(), loop.lapDistanceM());
    QCOMPARE(longLoop.climbs().size(), loop.climbs().size() / loop.laps() * longLoop.laps());
    QCOMPARE(longLoop.climbs().constFirst().name, loop.climbs().constFirst().name);

    const RaceCourse alpe = loadCourse(QStringLiteral("alpe-dhuez"));
    const double upM = alpe.lapDistanceM();
    const RaceCourse upAndBack = alpe.endless(100000.0);
    QVERIFY(upAndBack.isLoop());
    QVERIFY(qAbs(upAndBack.lapDistanceM() - 2.0 * upM) < 1.0);
    QVERIFY(upAndBack.totalDistanceM() >= 100000.0);
    // At the top, then the same road on the way down.
    QVERIFY(qAbs(upAndBack.elevationAt(upM) - alpe.elevationAt(upM)) < 0.5);
    for (double fromTopM : {500.0, 4000.0, 10000.0}) {
        const RaceCourse::Point down = upAndBack.pointAt(upM + fromTopM);
        const RaceCourse::Point up = alpe.pointAt(upM - fromTopM);
        QVERIFY(qAbs(down.latitude - up.latitude) < 1e-6);
        QVERIFY(qAbs(down.longitude - up.longitude) < 1e-6);
        QVERIFY(upAndBack.gradeAt(upM + fromTopM) < 0.0);
    }
    // Back at the foot the next lap starts where the last one ended.
    const RaceCourse::Point end = upAndBack.pointAt(2.0 * upM - 1.0);
    const RaceCourse::Point start = upAndBack.pointAt(2.0 * upM + 1.0);
    QVERIFY(qAbs(end.latitude - start.latitude) < 1e-4 && qAbs(end.longitude - start.longitude) < 1e-4);
    // Only the way up is a climb, once a lap, with its name.
    QCOMPARE(upAndBack.climbs().size(), upAndBack.laps());
    QCOMPARE(upAndBack.climbs().constFirst().name, alpe.climbs().constFirst().name);
}

// Milan-San Remo and Ventoux start on a descent: without pedalling you stay
// on the line (a foot down), not rolling off down it; moving, you coast on.
void TstRace::start_noPowerStaysOnTheLineDownhill()
{
    const RaceCourse milan = loadCourse(QStringLiteral("milan-sanremo"));
    QVERIFY(milan.gradeAt(0.0) < -0.01);
    RaceSimulation race(milan, QStringLiteral("You"), 73, RaceSimulation::kBotBikeMassKg, 0.30);
    for (const RaceBot &bot : RaceBot::field(RaceBot::FieldSettings{}, 42))
        race.addBot(bot);
    race.lineUp(0);
    const double startM = race.you().distanceM;
    for (int step = 0; step < 15 * 30; ++step) {
        race.setYourPower(0.0);
        race.step(1.0 / 30.0);
    }
    QCOMPARE(race.you().speedMps, 0.0);
    QCOMPARE(race.you().distanceM, startM);
    for (int step = 0; step < 10 * 30; ++step) {
        race.setYourPower(200.0);
        race.step(1.0 / 30.0);
    }
    const double movingMps = race.you().speedMps;
    QVERIFY(movingMps > 5.0);
    race.setYourPower(0.0);
    race.step(1.0 / 30.0);
    QVERIFY(race.you().speedMps > 0.9 * movingMps);
}

// Past the end of a point-to-point road the way on is straight back down:
// a race distance folds onto the road, and riding on starts you down it.
void TstRace::endless_ridingOnTurnsStraightRound()
{
    const RaceCourse alpe = loadCourse(QStringLiteral("alpe-dhuez"));
    const double upM = alpe.lapDistanceM();
    const RaceCourse upAndBack = alpe.endless(100000.0);
    const RaceCourse::RoadPlace down = upAndBack.placeOnRoad(upM + 500.0);
    QVERIFY(down.downward && qAbs(down.alongM - (upM - 500.0)) < 0.01);
    const RaceCourse::RoadPlace upAgain = upAndBack.placeOnRoad(upAndBack.lapDistanceM() + 100.0);
    QVERIFY(!upAgain.downward && qAbs(upAgain.alongM - 100.0) < 0.01);
    const RaceCourse::RoadPlace pastLine = alpe.placeOnRoad(upM + 500.0);
    QVERIFY(pastLine.downward && qAbs(pastLine.alongM - (upM - 500.0)) < 0.01);

    RaceSimulation race(alpe, QStringLiteral("You"), 70, RaceSimulation::kBotBikeMassKg, 0.30);
    race.lineUp(0);
    race.setYourPower(400.0);
    while (!race.youFinished() && race.elapsedSec() < 4.0 * 3600.0)
        race.step(1.0);
    QVERIFY(race.youFinished());
    race.rideOn(alpe.endless(100000.0));
    QVERIFY(race.course().placeOnRoad(race.you().distanceM).downward);
    QVERIFY(race.you().distanceM >= upM && race.you().distanceM < upM + 15.0);   // the turn itself is still to come
}

// The road is seen going on past a point-to-point course's end, from the end
// itself and at its height, without making the course any longer.
void TstRace::course_roadGoesOnPastTheEnd()
{
    for (const char *id : {"alpe-dhuez", "mont-ventoux", "milan-sanremo"}) {
        const auto course = RaceCourse::fromFile(QStringLiteral(MT_COURSES_DIR "/%1.json").arg(QLatin1String(id)));
        QVERIFY(course.has_value());
        QVERIFY2(course->onwardM() > 200.0, id);
        const RaceCourse::Point end = course->points().constLast();
        QCOMPARE(course->totalDistanceM(), end.distanceM);
        const RaceCourse::Point from = course->onwardAt(0.0);
        QVERIFY(qAbs(from.latitude - end.latitude) < 1e-9 && qAbs(from.longitude - end.longitude) < 1e-9);
        for (double pastM = 10.0; pastM <= course->onwardM(); pastM += 10.0) {
            const double climbM = course->onwardAt(pastM).elevationM - course->onwardAt(pastM - 10.0).elevationM;
            QVERIFY2(qAbs(climbM) < 1.5, qPrintable(QStringLiteral("%1 at %2 m: %3 m").arg(QLatin1String(id)).arg(pastM).arg(climbM)));
        }
        QCOMPARE(course->endless(100000.0).onwardM(), course->onwardM());
    }
    const auto loop = RaceCourse::fromFile(QStringLiteral(MT_COURSES_DIR "/central-park.json"));
    QVERIFY(loop.has_value() && loop->onward().isEmpty());
}




// A bot that wins on a point-to-point road does not wait at the line: it
// turns and rides back down, and its result stands.
void TstRace::finish_aBotThatFinishesFirstRidesOnBackDown()
{
    const QByteArray json = R"({"id": "test-hill", "name": "Test hill", "place": "A -> B", "loop": false,
        "points": [[0, 45.50000, -73.60000, 50], [200, 45.50180, -73.60000, 52], [400, 45.50360, -73.60000, 54]]})";
    const auto course = RaceCourse::fromJson(json);
    QVERIFY(course.has_value());
    RaceSimulation race(*course, QStringLiteral("You"), 70, RaceSimulation::kBotBikeMassKg, 0.30);
    RaceBot::FieldSettings field;
    field.count = 1;
    field.paceWattsPerKg = 5.0;
    for (const RaceBot &bot : RaceBot::field(field, 3, 70.0))
        race.addBot(bot);
    race.lineUp(0);
    race.setYourPower(40.0);
    const double finishM = course->totalDistanceM();
    int ticks = 0;
    while (!race.resultSec(1) && ticks++ < 4 * 600)
        race.step(0.25);
    QVERIFY2(race.resultSec(1).has_value(), "the bot never finished");
    QVERIFY(!race.youFinished());
    const double resultSec = *race.resultSec(1);
    for (int tick = 0; tick < 4 * 30; ++tick)
        race.step(0.25);
    const double botM = race.riders().at(1).distanceM;
    QVERIFY2(botM > finishM + 50.0, qPrintable(QString::number(botM - finishM)));
    QVERIFY(course->placeOnRoad(botM).downward);
    QCOMPARE(*race.resultSec(1), resultSec);
}

// The Cipressa and the Poggio stay under 5 %, the grade the scan looks for:
// the course gives each climb's foot and top, so each is one whole climb.
void TstRace::climbs_aLongSteadyClimbIsMarkedFootToTop()
{
    const RaceCourse course = loadCourse(QStringLiteral("milan-sanremo"));
    QCOMPARE(course.climbs().size(), 2);
    const RaceCourse::NamedClimb &cipressa = course.climbs().at(0);
    const RaceCourse::NamedClimb &poggio = course.climbs().at(1);
    QCOMPARE(cipressa.name, QStringLiteral("Cipressa"));
    QVERIFY2(cipressa.lengthM > 5000.0 && cipressa.lengthM < 5800.0, qPrintable(QString::number(cipressa.lengthM)));
    QVERIFY(cipressa.grade > 0.035 && cipressa.grade < 0.045);
    QCOMPARE(poggio.name, QStringLiteral("Poggio"));
    QVERIFY2(poggio.lengthM > 3400.0 && poggio.lengthM < 4000.0, qPrintable(QString::number(poggio.lengthM)));
    QVERIFY(poggio.grade > 0.03 && poggio.grade < 0.045);

    // The other courses' climbs, foot to top, against the real roads.
    struct Real { const char *course; int index; double minKm, maxKm, minGrade, maxGrade; };
    for (const Real &real : {Real{"alpe-dhuez", 0, 12.5, 14.0, 0.075, 0.09},
                             Real{"mont-ventoux", 0, 20.5, 22.0, 0.07, 0.08},
                             Real{"mont-royal", 0, 1.6, 2.0, 0.065, 0.085},
                             Real{"mont-royal", 1, 0.6, 1.0, 0.04, 0.07},
                             Real{"mont-royal", 2, 0.4, 0.8, 0.045, 0.08},
                             Real{"flanders", 0, 1.8, 2.4, 0.035, 0.05},
                             Real{"flanders", 1, 0.34, 0.4, 0.12, 0.14},
                             Real{"cap-de-formentor", 0, 2.7, 3.3, 0.055, 0.07},
                             Real{"cap-de-formentor", 1, 0.5, 1.0, 0.06, 0.1}}) {
        const RaceCourse other = loadCourse(QString::fromLatin1(real.course));
        QVERIFY(real.index < other.climbs().size());
        const RaceCourse::NamedClimb &climb = other.climbs().at(real.index);
        const QString what = QStringLiteral("%1: %2 km at %3 %").arg(climb.name).arg(climb.lengthM / 1000.0).arg(climb.grade * 100.0);
        QVERIFY2(climb.lengthM >= real.minKm * 1000.0 && climb.lengthM <= real.maxKm * 1000.0, qPrintable(what));
        QVERIFY2(climb.grade >= real.minGrade && climb.grade <= real.maxGrade, qPrintable(what));
        QVERIFY2(!climb.name.startsWith(QStringLiteral("Climb at")), qPrintable(what));
    }
    QCOMPARE(loadCourse(QStringLiteral("mont-ventoux")).climbs().size(), 1);
}

void TstRace::rideSummary_survivesASaveAndSitsBesideTheRide()
{
    QCOMPARE(CourseRideSummary::pathFor(QStringLiteral("/h/2026-12-03(10-00-00)-MT-me-Mont-Royal circuit.fit")),
             QStringLiteral("/h/2026-12-03(10-00-00)-MT-me-Mont-Royal circuit.course.json"));
    CourseRideSummary summary;
    summary.courseId = QStringLiteral("mont-royal");
    summary.courseName = QStringLiteral("Mont-Royal circuit");
    summary.laps = 3;
    summary.lapSeconds = {1830.5, 1802.0, 1817.25};
    summary.climbs = {{QStringLiteral("Camillien-Houde"), 1, 542.0, 553.0},
                      {QStringLiteral("Camillien-Houde"), 2, 560.0, 542.0},
                      {QStringLiteral("Côte Pagnuelo"), 1, 110.0, std::nullopt}};
    summary.finishSec = 5449.75;
    summary.previousBestFinishSec = 5600.0;
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("ride.course.json"));
    QVERIFY(summary.save(path));
    const auto loaded = CourseRideSummary::load(path);
    QVERIFY(loaded.has_value());
    QCOMPARE(loaded->courseId, summary.courseId);
    QCOMPARE(loaded->courseName, summary.courseName);
    QCOMPARE(loaded->laps, 3);
    QCOMPARE(loaded->lapSeconds, summary.lapSeconds);
    QCOMPARE(loaded->climbs.size(), 3);
    QCOMPARE(loaded->climbs.at(1).lap, 2);
    QCOMPARE(loaded->climbs.at(1).previousBestSec, std::optional<double>(542.0));
    QVERIFY(!loaded->climbs.at(2).previousBestSec);
    QCOMPARE(loaded->climbs.at(2).name, QStringLiteral("Côte Pagnuelo"));
    QCOMPARE(loaded->finishSec, summary.finishSec);
    QCOMPARE(loaded->previousBestFinishSec, summary.previousBestFinishSec);
    QVERIFY(!CourseRideSummary::load(dir.filePath(QStringLiteral("missing.course.json"))));
}

void TstRace::loopCourse_wrapsLapsAndGoesOnPastTheFinish()
{
    const RaceCourse course = loadCourse(QStringLiteral("longchamp"));
    QVERIFY(course.laps() > 1);
    QCOMPARE(course.totalDistanceM(), course.lapDistanceM() * course.laps());

    const RaceCourse::Point first = course.pointAt(250.0);
    const RaceCourse::Point third = course.pointAt(2 * course.lapDistanceM() + 250.0);
    QCOMPARE(third.latitude, first.latitude);
    QCOMPARE(third.longitude, first.longitude);
    QCOMPARE(third.elevationM, first.elevationM);

    // The line is the lap's end; past it the road goes on round.
    QCOMPARE(course.pointAt(course.totalDistanceM()).latitude, course.points().constLast().latitude);
    const RaceCourse::Point past = course.pointAt(course.totalDistanceM() + 500.0);
    QCOMPARE(past.latitude, course.pointAt(500.0).latitude);
    QCOMPARE(past.longitude, course.pointAt(500.0).longitude);
}

void TstRace::flatCourse_staysFlat()
{
    const RaceCourse course = loadCourse(QStringLiteral("longchamp"));
    for (double distance = 0.0; distance < course.lapDistanceM(); distance += 20.0)
        QVERIFY2(std::abs(course.gradeAt(distance)) < 0.05,
                 qPrintable(QStringLiteral("%1 %% at %2 m").arg(course.gradeAt(distance) * 100).arg(distance)));
    const double seam = course.lapDistanceM();
    QVERIFY(std::abs(course.elevationAt(seam - 1.0) - course.elevationAt(seam + 1.0)) < 1.0);
}

void TstRace::climb_gradeAndNextClimbMatchTheProfile()
{
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    const double rise = course.points().constLast().elevationM - course.points().constFirst().elevationM;
    QVERIFY2(rise > 1000.0 && rise < 1200.0, qPrintable(QString::number(rise)));

    const double middle = course.lapDistanceM() / 2;
    QVERIFY2(course.gradeAt(middle) > 0.04, qPrintable(QString::number(course.gradeAt(middle))));

    const auto climb = course.nextClimb(0.0);
    QVERIFY(climb.has_value());
    QVERIFY(climb->startsInM < 3000.0);
    QVERIFY(climb->lengthM >= 200.0);
    QVERIFY(climb->averageGrade >= 0.06);

    const RaceCourse flat = loadCourse(QStringLiteral("longchamp"));
    QVERIFY(!flat.nextClimb(0.0).has_value());
}

void TstRace::malformedCourse_isRejected()
{
    QVERIFY(!RaceCourse::fromJson("{}").has_value());
    QVERIFY(!RaceCourse::fromJson(R"({"points":[[0,1,2,3]]})").has_value());
    QVERIFY(!RaceCourse::fromJson(R"({"points":[[0,1,2,3],[0,1,2,3]]})").has_value());
    QVERIFY(RaceCourse::fromJson(R"({"points":[[0,1,2,3],[20,1,2,4]]})").has_value());
}

void TstRace::physics_speedsMatchKnownNumbers()
{
    const double flat = steadySpeedKph(250, 75, 0.0);
    QVERIFY2(flat > 37.0 && flat < 42.0, qPrintable(QString::number(flat)));
    const double climb = steadySpeedKph(250, 75, 0.08);
    QVERIFY2(climb > 12.5 && climb < 15.5, qPrintable(QString::number(climb)));
    const double heavier = steadySpeedKph(250, 90, 0.08);
    QVERIFY(heavier < climb);
    QVERIFY(steadySpeedKph(250, 75, 0.0, 0.30) > flat + 3.0);
}

void TstRace::drafting_fadesWithGapAndIsCapped()
{
    using RacePhysics::draftReduction;
    QCOMPARE(draftReduction({}), 0.0);
    using RacePhysics::kExtraRiderBonus;
    using RacePhysics::kWheelDraftReduction;
    QCOMPARE(draftReduction({0.8}), kWheelDraftReduction);
    QCOMPARE(draftReduction({1.0}), kWheelDraftReduction);
    QVERIFY(std::abs(draftReduction({5.5}) - kWheelDraftReduction / 2) < 1e-9);
    QCOMPARE(draftReduction({10.0}), 0.0);
    QCOMPARE(draftReduction({12.0}), 0.0);

    // Closer to the wheel: more draft, all the way out to 10 m.
    for (double gap = 1.0; gap < 10.0; gap += 0.5)
        QVERIFY2(draftReduction({gap}) > draftReduction({gap + 0.5}), qPrintable(QString::number(gap)));

    // A second rider ahead adds shelter, more when it is close.
    QVERIFY(std::abs(draftReduction({1.0, 2.0}) - (kWheelDraftReduction + kExtraRiderBonus * (1.0 - 1.0 / 9.0))) < 1e-9);
    QVERIFY(draftReduction({1.0, 2.0}) > draftReduction({1.0}));
    QVERIFY(draftReduction({1.0, 2.0}) > draftReduction({1.0, 9.0}));
    QVERIFY(draftReduction({1.0, 9.5}) - draftReduction({1.0}) < 0.005);
    // More riders in the line, more shelter, up to the cap.
    QVERIFY(draftReduction({1.0, 2.0, 3.0}) > draftReduction({1.0, 2.0}));
    QCOMPARE(draftReduction({1, 1, 2, 2, 3, 3, 4, 4, 5, 5}), RacePhysics::kMaxDraftReduction);
    // The order the gaps come in doesn't matter.
    QCOMPARE(draftReduction({6.0, 1.0}), draftReduction({1.0, 6.0}));
}

void TstRace::drafting_savesMoreOnTheFlatThanOnAClimb()
{
    const double onFlat = RacePhysics::powerSaving(11.0, 75, 0.30, 0.0, 0.30);
    const double onClimb = RacePhysics::powerSaving(3.9, 75, 0.30, 0.08, 0.30);
    QVERIFY2(onFlat > 0.25 && onFlat < 0.30, qPrintable(QString::number(onFlat)));
    QVERIFY2(onClimb < 0.03, qPrintable(QString::number(onClimb)));
    for (double grade = -0.10; grade <= 0.12; grade += 0.01)
        for (double speed = 1.0; speed <= 20.0; speed += 1.0)
            QVERIFY(RacePhysics::powerSaving(speed, 75, 0.30, grade, 0.30) <= 0.30 + 1e-12);
}

void TstRace::defaultField_hasAPaceGroupAndASpread()
{
    const QVector<RaceBot> field = RaceBot::defaultField(7);
    QCOMPARE(field.size(), 20);
    int paceGroup = 0;
    double lowest = 10.0;
    double highest = 0.0;
    for (const RaceBot &bot : field) {
        if (bot.wattsPerKg() == RaceBot::kPaceWattsPerKg) {
            ++paceGroup;
            QCOMPARE(bot.wattsPerKg(), 3.0);
        }
        lowest = std::min(lowest, bot.wattsPerKg());
        highest = std::max(highest, bot.wattsPerKg());
        QVERIFY(bot.massKg() >= 62.0 && bot.massKg() <= 82.0);
    }
    QVERIFY(paceGroup >= 6);   // the top of the spread rides at 3.0 too
    QCOMPARE(lowest, 1.0);
    QCOMPARE(highest, 3.0);
}

void TstRace::customField_followsCountAndRange()
{
    const QVector<RaceBot> forty = RaceBot::field({40, 1.5, 5.0}, 1);
    QCOMPARE(forty.size(), 40);
    QCOMPARE(std::count_if(forty.cbegin(), forty.cend(), [](const RaceBot &bot) {
        return bot.wattsPerKg() == RaceBot::kPaceWattsPerKg; }), 12);
    QSet<QString> names;
    for (const RaceBot &bot : forty) {
        QVERIFY(bot.wattsPerKg() >= 1.5 && bot.wattsPerKg() <= 5.0);
        names.insert(bot.name());
    }
    QCOMPARE(names.size(), 40);   // every bot is told apart in the standings
    for (const QString &name : std::as_const(names))
        QVERIFY2(!name.startsWith(QStringLiteral("Pace")), qPrintable(name));

    // A range above 3.0 W/kg moves the pace group to the bottom of it.
    const QVector<RaceBot> strong = RaceBot::field({10, 3.5, 4.5}, 2);
    QCOMPARE(strong.constFirst().wattsPerKg(), 3.5);

    // Reversed limits are read the right way round; tiny fields have no pace group.
    for (const RaceBot &bot : RaceBot::field({2, 4.0, 2.0}, 3)) {
        QVERIFY(bot.wattsPerKg() != RaceBot::kPaceWattsPerKg);
        QVERIFY(bot.wattsPerKg() >= 2.0 && bot.wattsPerKg() <= 4.0);
    }
    // Every name is one bot's here: half of them women's.
    const QVector<RaceBot> everyone = RaceBot::field({RaceBot::kMaxBots, 1.0, 3.0}, 4);
    QCOMPARE(std::count_if(everyone.cbegin(), everyone.cend(), [](const RaceBot &bot) { return bot.isWoman(); }), 25);
    QCOMPARE(RaceBot::field({0, 2.0, 4.0}, 4).size(), 0);
    QCOMPARE(RaceBot::field({500, 2.0, 4.0}, 4).size(), RaceBot::kMaxBots);
}

void TstRace::bots_fieldAroundYourLevel()
{
    const RaceBot::FieldSettings level = RaceBot::fieldFor(QStringLiteral("level"), 3.5, 1.0, 2.0);
    QCOMPARE(level.paceWattsPerKg, 3.5);
    QVERIFY(level.minWattsPerKg < 3.5 && level.maxWattsPerKg > 3.5);
    const RaceBot::FieldSettings stronger = RaceBot::fieldFor(QStringLiteral("stronger"), 3.5, 1.0, 2.0);
    QVERIFY(stronger.minWattsPerKg > level.minWattsPerKg && stronger.maxWattsPerKg > level.maxWattsPerKg);
    const RaceBot::FieldSettings easier = RaceBot::fieldFor(QStringLiteral("easier"), 3.5, 1.0, 2.0);
    QVERIFY(easier.maxWattsPerKg <= 3.5 && easier.minWattsPerKg < level.minWattsPerKg);
    const RaceBot::FieldSettings custom = RaceBot::fieldFor(QStringLiteral("custom"), 3.5, 1.0, 2.0);
    QCOMPARE(custom.minWattsPerKg, 1.0);
    QCOMPARE(custom.maxWattsPerKg, 2.0);
    // FTP not known: the old 3.0 W/kg pace.
    QCOMPARE(RaceBot::fieldFor(QStringLiteral("level"), 0.0, 1.0, 2.0).paceWattsPerKg, RaceBot::kPaceWattsPerKg);

    // The pace group rides at your level, three in ten of the field.
    RaceBot::FieldSettings ten = level;
    ten.count = 10;
    const QVector<RaceBot> bots = RaceBot::field(ten, 5, 70.0);
    QCOMPARE(bots.size(), 10);
    QCOMPARE(std::count_if(bots.cbegin(), bots.cend(), [](const RaceBot &bot) { return bot.wattsPerKg() == 3.5; }), 3);
}

// Alone or through a whole field, up a hill and down it, the pace rider does the
// time its watts give: no shelter, no holding up, no sprint.
void TstRace::paceRider_holdsItsWattsWhateverIsAround()
{
    const RaceCourse course = loadCourse(QStringLiteral("mont-royal")).withLaps(1);
    auto ride = [&](int bots) {
        RaceBot::FieldSettings field;
        field.count = bots;
        field.paceRiderWatts = 200;
        RaceSimulation race(course, QStringLiteral("You"), 72.0, 8.0, 0.30);
        for (const RaceBot &bot : RaceBot::field(field, 42, 72.0))
            race.addBot(bot);
        race.setBotEffort(0.5);   // bots riding a workout's targets; the pace rider doesn't
        race.setYourPower(150.0);
        const int pace = static_cast<int>(race.riders().size()) - 1;
        if (!race.riders().at(pace).isPaceRider)
            return 0.0;
        while (!race.riders().at(pace).finishTimeSec && race.elapsedSec() < 7200.0)
            race.step(0.25);
        return *race.riders().at(pace).finishTimeSec;
    };
    const double alone = ride(0);
    const double inTheField = ride(20);
    QVERIFY(alone > 0.0);
    QVERIFY2(std::abs(alone - inTheField) < 5.0, qPrintable(QStringLiteral("%1 s alone, %2 s in the field").arg(alone).arg(inTheField)));
    RaceSimulation you(course, QStringLiteral("You"), 72.0, 8.0, 0.30);
    you.setYourPower(200.0);
    while (!you.youFinished())
        you.step(0.25);
    QVERIFY2(std::abs(alone - *you.you().finishTimeSec) < 5.0, qPrintable(QStringLiteral("%1 s, you alone %2 s").arg(alone).arg(*you.you().finishTimeSec)));
}

// On a flat road a little less than its watts holds its wheel.
void TstRace::paceRider_isEasierToFollowThanToLead()
{
    RaceBot::FieldSettings field;
    field.count = 0;
    field.paceRiderWatts = 200;
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 72.0, 8.0, 0.30);
    for (const RaceBot &bot : RaceBot::field(field, 42, 72.0))
        race.addBot(bot);
    for (int step = 0; step < 4 * 300; ++step) {
        race.setYourPower(race.elapsedSec() < 20.0 ? 220.0 : 180.0);
        race.step(0.25);
    }
    const double gapM = race.riders().at(1).distanceM - race.you().distanceM;
    QVERIFY2(gapM < 10.0, qPrintable(QStringLiteral("dropped by %1 m").arg(gapM)));
}

// Through intervals, a few watts under the targets, it is still there.
void TstRace::paceRider_ridesAWorkoutsTargetsWithYou()
{
    RaceBot::FieldSettings field;
    field.count = 0;
    field.paceRiderWatts = 120;
    RaceSimulation race(loadCourse(QStringLiteral("mont-royal")), QStringLiteral("You"), 72.0, 8.0, 0.30);
    for (const RaceBot &bot : RaceBot::field(field, 42, 72.0))
        race.addBot(bot);
    for (int minute = 0; minute < 20; ++minute) {
        const double target = minute % 2 == 0 ? 280.0 : 130.0;
        race.setPaceRiderTarget(target);
        QCOMPARE(race.paceRiderShownWatts(1), qRound(target));
        race.setYourPower(target - 8.0);
        for (int step = 0; step < 4 * 60; ++step)
            race.step(0.25);
        const double gapM = race.riders().at(1).distanceM - race.you().distanceM;
        QVERIFY2(std::abs(gapM) < 20.0, qPrintable(QStringLiteral("%1 m after minute %2").arg(gapM).arg(minute)));
    }
    race.setPaceRiderTarget(0.0);
    QCOMPARE(race.paceRiderShownWatts(1), 120);
}

// With friends it gives no draft and takes no place.
void TstRace::paceRider_isOnlyYoursAmongFriends()
{
    RaceBot::FieldSettings field;
    field.count = 0;
    field.paceRiderWatts = 205;
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 72.0, 8.0, 0.30);
    for (const RaceBot &bot : RaceBot::field(field, 42, 72.0))
        race.addBot(bot);
    const int friendIndex = race.addRemoteRider(QStringLiteral("Friend"), 72.0);
    race.setYourPower(200.0);
    for (int step = 0; step < 4 * 60; ++step) {
        race.setRemoteRider(friendIndex, 50.0, race.riders().at(friendIndex).distanceM);
        race.step(0.25);
        if (step > 40)
            QCOMPARE(race.you().draftReduction, 0.0);
    }
    QVERIFY(race.riders().at(1).distanceM > race.you().distanceM);
    QCOMPARE(race.fieldSize(), 2);
    QCOMPARE(race.yourPosition(), 1);
}

void TstRace::remoteRider_ridesAtTheirReportedPower()
{
    // Another person at 300 W against your 200 W: they ride away, the bot logic left out.
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 70, RaceSimulation::kBotBikeMassKg, 0.30);
    const int friendIndex = race.addRemoteRider(QStringLiteral("Friend"), 70.0);
    race.lineUp(0);
    QVERIFY(race.riders().at(friendIndex).isRemote);
    race.setYourPower(200.0);
    for (int tick = 0; tick < 2 * 60 * 4; ++tick) {
        race.setRemoteRider(friendIndex, 300.0, race.riders().at(friendIndex).distanceM);
        race.step(0.25);
    }
    QCOMPARE(race.riders().at(friendIndex).powerW, 300.0);
    const double aheadM = race.riders().at(friendIndex).distanceM - race.you().distanceM;
    QVERIFY2(aheadM > 50.0, qPrintable(QStringLiteral("only %1 m ahead").arg(aheadM)));
}

void TstRace::remoteRider_isPulledSmoothlyToWhereTheySay()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 70, RaceSimulation::kBotBikeMassKg, 0.30);
    const int friendIndex = race.addRemoteRider(QStringLiteral("Friend"), 70.0);
    race.lineUp(0);
    race.setYourPower(200.0);
    for (int tick = 0; tick < 40; ++tick) {
        race.setRemoteRider(friendIndex, 200.0, race.riders().at(friendIndex).distanceM);
        race.step(0.25);
    }
    // Their client says they are 30 m further on (half a second ago).
    const RaceSimulation::Rider before = race.riders().at(friendIndex);
    const double reportedM = before.distanceM + 30.0;
    race.setRemoteRider(friendIndex, 200.0, reportedM - before.speedMps * 0.5, 0.5);
    race.step(0.25);
    const double firstStepM = race.riders().at(friendIndex).distanceM - before.distanceM;
    QVERIFY2(firstStepM < 0.25 * before.speedMps + 10.0, qPrintable(QStringLiteral("jumped %1 m").arg(firstStepM)));
    for (int tick = 0; tick < 12; ++tick)
        race.step(0.25);
    // Three seconds on, where they said plus what they rode since.
    const double expectedM = reportedM + 13 * 0.25 * race.riders().at(friendIndex).speedMps;
    QVERIFY2(std::abs(race.riders().at(friendIndex).distanceM - expectedM) < 3.0,
             qPrintable(QStringLiteral("%1 m off").arg(race.riders().at(friendIndex).distanceM - expectedM)));
}

// Three friends at very different watts: drawn as one group to the end, your own ride unchanged.
void TstRace::keepTogether_theGroupStaysTogetherAndYourRideIsYours()
{
    const auto ride = [](bool withFriends) {
        RaceSimulation race(loadCourse(QStringLiteral("mont-royal")).endless(250000.0), QStringLiteral("You"), 70,
                            RaceSimulation::kBotBikeMassKg, 0.30);
        if (withFriends) {
            race.setKeepTogether(true);
            for (int index = 0; index < 3; ++index)
                race.addRemoteRider(QStringLiteral("Friend"), 75.0);
        }
        race.lineUp(0);
        for (int second = 0; second < 3600; ++second) {
            race.setYourPower(second / 300 % 2 == 0 ? 120.0 : 240.0);
            for (int index = 1; index < race.riders().size(); ++index)
                race.setRemoteRider(index, 100.0 * index, 4.0 * index * second);
            for (int tick = 0; tick < 4; ++tick)
                race.step(0.25);
            if (second < 20)
                continue;
            for (int index = 1; index < race.riders().size(); ++index) {
                const double aheadM = race.riders().at(index).distanceM - race.you().distanceM;
                if (aheadM < 1.0 || aheadM > 10.0)
                    return -1.0;
                if (std::abs(race.riders().at(index).lateralM) > RaceSimulation::kRoadHalfWidthM)
                    return -2.0;
            }
            if (race.you().draftReduction > 0.0)
                return -3.0;
        }
        return race.you().distanceM;
    };
    const double alone = ride(false);
    QVERIFY(alone > 10000.0);
    QCOMPARE(ride(true), alone);
}

void TstRace::keepTogether_offPutsRidersWhereTheirDistanceSays()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 70, RaceSimulation::kBotBikeMassKg, 0.30);
    const int friendIndex = race.addRemoteRider(QStringLiteral("Friend"), 75.0);
    race.setYourPower(120.0);
    for (int second = 0; second < 120; ++second) {
        race.setRemoteRider(friendIndex, 260.0, 10.5 * second);
        for (int tick = 0; tick < 4; ++tick)
            race.step(0.25);
    }
    QVERIFY(std::abs(race.riders().at(friendIndex).distanceM - 10.5 * 120) < 12.0);
    QVERIFY2(race.riders().at(friendIndex).distanceM > race.you().distanceM + 50.0,
             qPrintable(QStringLiteral("only %1 m ahead").arg(race.riders().at(friendIndex).distanceM - race.you().distanceM)));
    // Back after a while: there at once.
    race.setRemoteRider(friendIndex, 260.0, 5000.0);
    QCOMPARE(race.riders().at(friendIndex).distanceM, 5000.0);
}

void TstRace::remoteRider_joiningLaterDoesNotMoveYou()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 70, RaceSimulation::kBotBikeMassKg, 0.30);
    race.setYourPower(200.0);
    for (int tick = 0; tick < 240; ++tick)
        race.step(0.25);
    const double before = race.you().distanceM;
    race.addRemoteRider(QStringLiteral("Late"), 75.0);
    QCOMPARE(race.you().distanceM, before);
}

void TstRace::remoteRider_awaySheltersNobody()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 70, RaceSimulation::kBotBikeMassKg, 0.30);
    const int friendIndex = race.addRemoteRider(QStringLiteral("Friend"), 75.0);
    auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
    const auto draftBehindThem = [&]() {
        riders[friendIndex].distanceM = 500.0;
        riders[0].distanceM = 498.0;
        riders[0].lateralM = riders.at(friendIndex).lateralM;
        riders[0].speedMps = riders[friendIndex].speedMps = 11.0;
        race.setRemoteRider(friendIndex, 250.0, 500.0);
        race.step(0.04);
        return race.you().draftReduction;
    };
    QVERIFY(draftBehindThem() > 0.1);
    race.setRemoteAway(friendIndex, true);
    QCOMPARE(draftBehindThem(), 0.0);
}

namespace {

// People racing each other: each on their own computer, whose race knows the others only by their
// watts and place once a second, late by the network. Every rider's place is what their own says.
class RoomOfTwo
{
public:
    RoomOfTwo(double firstAtM, double secondAtM, double delaySec) : m_delaySec(delaySec)
    {
        const std::array<double, 2> startM{firstAtM, secondAtM};
        for (std::size_t me = 0; me < 2; ++me) {
            m_races.at(me) = std::make_unique<RaceSimulation>(loadCourse(QStringLiteral("longchamp")).endless(250000.0),
                                                             QStringLiteral("You"), 75.0, RaceSimulation::kBotBikeMassKg, 0.30);
            RaceSimulation &race = *m_races.at(me);
            race.addRemoteRider(QStringLiteral("Other"), 75.0);
            auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
            riders[0].distanceM = startM.at(me);
            riders[1].distanceM = startM.at(1 - me);
            riders[0].lateralM = riders[1].lateralM = 0.0;
            riders[0].speedMps = riders[1].speedMps = 10.0;
        }
    }
    void ride(double firstW, double secondW, double seconds)
    {
        constexpr double kStepSec = 0.04;
        const std::array<double, 2> watts{firstW, secondW};
        for (const double endSec = m_sec + seconds; m_sec < endSec; m_sec += kStepSec) {
            for (std::size_t me = 0; me < 2; ++me) {
                if (m_sec >= m_nextReportSec.at(me)) {
                    m_nextReportSec.at(me) += 1.0;
                    m_onTheWay.at(1 - me).append({m_sec + m_delaySec, watts.at(me), m_races.at(me)->you().distanceM, m_races.at(me)->you().speedMps, m_races.at(me)->you().lateralM});
                }
                RaceSimulation &race = *m_races.at(me);
                while (!m_onTheWay.at(me).isEmpty() && m_onTheWay.at(me).constFirst().dueSec <= m_sec) {
                    const Report report = m_onTheWay.at(me).takeFirst();
                    race.setRemoteRider(1, report.watts, report.distanceM, m_delaySec, report.speedMps, report.lateralM);
                }
                race.setYourPower(watts.at(me));
                race.step(kStepSec);
            }
            m_widestM = std::max(m_widestM, gapM());
        }
    }
    const RaceSimulation::Rider &rider(std::size_t which) const { return m_races.at(which)->you(); }
    /// How far the first is ahead of the second.
    double gapM() const { return rider(0).distanceM - rider(1).distanceM; }
    double widestM() const { return m_widestM; }

private:
    struct Report { double dueSec; double watts; double distanceM; double speedMps; double lateralM; };
    std::array<std::unique_ptr<RaceSimulation>, 2> m_races;
    std::array<QList<Report>, 2> m_onTheWay;
    std::array<double, 2> m_nextReportSec{0.0, 0.5};
    double m_delaySec;
    double m_sec = 0.0;
    double m_widestM = 0.0;
};

constexpr std::array<double, 2> kDelaysSec{0.04, 0.35};   // a good connection, a poor one

} // namespace

void TstRace::drafting_endsAsYouPassAndTheFrontRiderGainsALittle()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 75.0, RaceSimulation::kBotBikeMassKg, 0.30);
    const int other = race.addRemoteRider(QStringLiteral("Other"), 75.0);
    auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
    const auto yourDraftAt = [&](double gapAheadM) {   // they are that far ahead of you
        riders[0].distanceM = 500.0;
        riders[other].distanceM = 500.0 + gapAheadM;
        riders[0].lateralM = riders[other].lateralM = 0.0;
        riders[0].speedMps = riders[other].speedMps = 11.0;
        race.step(0.001);
        return race.you().draftReduction;
    };
    QVERIFY(yourDraftAt(2.0) > 0.3);
    QCOMPARE(yourDraftAt(0.1), 0.0);    // level with them
    QCOMPARE(yourDraftAt(-0.1), 0.0);   // just past
    const double withThemOnYourWheel = yourDraftAt(-1.9);
    QVERIFY(withThemOnYourWheel > 0.015 && withThemOnYourWheel < 0.03);
    QCOMPARE(race.you().draftingBehind, -1);
    QCOMPARE(yourDraftAt(-3.0), 0.0);
}

void TstRace::twoComputers_theWheelHoldsForFewerWatts()
{
    for (const double delaySec : kDelaysSec) {
        RoomOfTwo room(100.0, 98.0, delaySec);
        room.ride(250.0, 200.0, 240.0);
        QVERIFY2(room.widestM() < 5.0, qPrintable(QStringLiteral("lost the wheel by %1 m, %2 s late").arg(room.widestM()).arg(delaySec)));
        QVERIFY(std::abs(room.rider(0).speedMps - room.rider(1).speedMps) < 0.5);
        QVERIFY(room.rider(0).draftReduction <= RacePhysics::kFrontRiderReduction + 1e-9);   // the one in front works nearly alone
    }
}

void TstRace::twoComputers_offTheWheelFewerWattsFallBehind()
{
    RoomOfTwo room(100.0, 80.0, 0.04);   // out of the draft
    room.ride(250.0, 200.0, 240.0);
    QVERIFY2(room.gapM() > 120.0, qPrintable(QStringLiteral("only %1 m").arg(room.gapM())));
}

// Late news must not have each computer put its rider in the other's shelter.
void TstRace::twoComputers_sideBySideNobodyIsPulledAlong()
{
    RaceSimulation alone(loadCourse(QStringLiteral("longchamp")).endless(250000.0), QStringLiteral("You"), 75.0,
                         RaceSimulation::kBotBikeMassKg, 0.30);
    auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(alone.riders());
    riders[0].distanceM = 100.0;
    riders[0].speedMps = 10.0;
    alone.setYourPower(220.0);
    for (int tick = 0; tick < 300 * 25; ++tick)
        alone.step(0.04);
    for (const double delaySec : kDelaysSec) {
        RoomOfTwo room(100.0, 100.0, delaySec);
        room.ride(220.0, 220.0, 300.0);
        for (const std::size_t which : {std::size_t{0}, std::size_t{1}})
            QVERIFY2(std::abs(room.rider(which).distanceM - alone.you().distanceM) < 30.0,
                     qPrintable(QStringLiteral("%1 m from riding alone").arg(room.rider(which).distanceM - alone.you().distanceM)));
    }
}

void TstRace::twoComputers_anAttackGetsAway()
{
    for (const double delaySec : kDelaysSec) {
        RoomOfTwo room(100.0, 98.0, delaySec);
        room.ride(230.0, 200.0, 60.0);
        QVERIFY(room.gapM() < 5.0);
        room.ride(450.0, 200.0, 30.0);
        QVERIFY2(room.gapM() > 20.0, qPrintable(QStringLiteral("only %1 m").arg(room.gapM())));
        const double afterAttackM = room.gapM();
        room.ride(230.0, 200.0, 60.0);   // out of reach: the wheel is gone
        QVERIFY(room.gapM() > afterAttackM);
    }
}

namespace {

// A whole room, a computer each, with an uneven network: what each computer shows against where each rider says they are.
struct RoomReport
{
    double typicalOffM = 0.0, worstOffM = 0.0;       // along the road
    double typicalAcrossM = 0.0, worstAcrossM = 0.0;
    double ordersAgree = 0.0;                        // pairs over 2 m apart shown in their real order
    double worstJumpM = 0.0;                         // in one picture, beyond what their speed explains
    double meanDraft = 0.0;
    double wheelDraftOff = 0.0;      // behind a wheel, nobody level: the draft got against the one where everyone really is
    double wheelDraftLost = 0.0;     // ...and how often only one of the two was none
    double insideEachOther = 0.0;    // share of the time two level riders are in the same place across the road
};

RoomReport rideRoom(const QString &courseId, int people, double fromDelaySec, double toDelaySec, double clockErrorSec, bool spikes, bool attacks, double seconds)
{
    struct Report { double dueSec; int who; double watts; double distanceM; double sentSec; double speedMps; double lateralM; };
    std::vector<std::unique_ptr<RaceSimulation>> races;
    std::vector<QList<Report>> inbox(static_cast<std::size_t>(people));
    std::vector<double> nextSec(static_cast<std::size_t>(people)), clock(static_cast<std::size_t>(people)), lastDue(static_cast<std::size_t>(people * people));
    std::mt19937 random(7);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    const auto remoteIndex = [](int me, int who) { return who < me ? who + 1 : who; };   // the others in their order, after you
    std::vector<double> baseW;
    for (int me = 0; me < people; ++me) {
        const double kg = 60.0 + 25.0 * unit(random);
        baseW.push_back(3.0 * 75.0 * (0.97 + 0.06 * unit(random)) * std::pow(kg / 75.0, 0.7));
        races.push_back(std::make_unique<RaceSimulation>(loadCourse(courseId).endless(250000.0), QStringLiteral("You"), kg, RaceSimulation::kBotBikeMassKg, 0.30));
        clock.at(static_cast<std::size_t>(me)) = clockErrorSec * (2.0 * unit(random) - 1.0);
        nextSec.at(static_cast<std::size_t>(me)) = unit(random);
        for (int who = 0; who < people; ++who)
            if (who != me)
                races.back()->addRemoteRider(QStringLiteral("Other"), 75.0);
        auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(races.back()->riders());
        for (int who = 0; who < people; ++who) {
            RaceSimulation::Rider &rider = riders[who == me ? 0 : remoteIndex(me, who)];
            rider.distanceM = 200.0 - 1.5 * who;
            rider.speedMps = 7.0;
        }
    }
    constexpr double kStepSec = 0.04;
    RoomReport out;
    QVector<double> offs, across;
    qint64 wheels = 0, lost = 0;
    double wheelOff = 0.0;
    std::vector<std::unique_ptr<RaceSimulation>> referees;   // each rider's road with the others where they really are
    for (const auto &race : races)
        referees.push_back(std::make_unique<RaceSimulation>(*race));
    int tick = 0;
    qint64 level = 0, inside = 0;
    qint64 pairs = 0, agreeing = 0;
    std::vector<double> shownBefore(static_cast<std::size_t>(people * people), -1.0);
    double spikeUntil = -1.0;
    for (double sec = 0.0; sec < seconds; sec += kStepSec) {
        if (spikes && std::fmod(sec, 30.0) < kStepSec)
            spikeUntil = sec + 2.0;   // two seconds of nothing getting through, every half minute
        for (int me = 0; me < people; ++me) {
            const auto mine = static_cast<std::size_t>(me);
            double watts = baseW.at(mine) * (1.0 + 0.08 * std::sin(sec * 0.3 + me));
            if (attacks && me == static_cast<int>(sec / 40.0) % people && std::fmod(sec, 40.0) < 12.0)
                watts *= 2.0;
            RaceSimulation &race = *races.at(mine);
            if (sec >= nextSec.at(mine)) {
                nextSec.at(mine) += 1.0;
                for (int to = 0; to < people; ++to) {
                    if (to == me) continue;
                    double due = std::max(sec, spikeUntil) + fromDelaySec + (toDelaySec - fromDelaySec) * unit(random);
                    double &last = lastDue.at(static_cast<std::size_t>(to * people + me));
                    due = last = std::max(last, due);   // never out of order
                    inbox.at(static_cast<std::size_t>(to)).append({due, me, watts, race.you().distanceM, sec + clock.at(mine), race.you().speedMps, race.you().lateralM});
                }
            }
            auto &box = inbox.at(mine);
            for (qsizetype at = 0; at < box.size();) {
                if (box.at(at).dueSec > sec) { ++at; continue; }
                const Report report = box.takeAt(at);
                race.setRemoteRider(remoteIndex(me, report.who), report.watts, report.distanceM,
                                    std::clamp(sec + clock.at(mine) - report.sentSec, 0.0, 5.0), report.speedMps, report.lateralM);
            }
            race.setYourPower(watts);
            race.step(kStepSec);
        }
        constexpr int kJudgeEveryTicks = 5;
        if (++tick % kJudgeEveryTicks == 0 && sec > 20.0) {
            for (int me = 0; me < people; ++me) {
                RaceSimulation &referee = *referees.at(static_cast<std::size_t>(me));
                auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(referee.riders());
                riders[0] = races.at(static_cast<std::size_t>(me))->you();
                for (int who = 0; who < people; ++who) {
                    if (who == me) continue;
                    const RaceSimulation::Rider &real = races.at(static_cast<std::size_t>(who))->you();
                    RaceSimulation::Rider &placed = riders[remoteIndex(me, who)];
                    placed.distanceM = real.distanceM; placed.lateralM = real.lateralM; placed.speedMps = real.speedMps;
                }
                referee.step(1e-6);
                const double fair = referee.you().draftReduction;
                const double got = races.at(static_cast<std::size_t>(me))->you().draftReduction;
                // Wheels overlapping, the draft comes and goes within half a metre: no fair test.
                constexpr double kBehindM = 1.0;
                double nearestM = 1e9;
                for (int other = 1; other < riders.size(); ++other)
                    if (const double gap = riders.at(other).distanceM - riders.at(0).distanceM; gap > -kBehindM)
                        nearestM = std::min(nearestM, gap);
                if (nearestM < kBehindM || fair < 0.1)
                    continue;
                ++wheels;
                wheelOff += std::abs(got - fair);
                lost += got < 0.02 ? 1 : 0;
            }
        }
        for (int who = 0; who < people; ++who) {
            const RaceSimulation::Rider &real = races.at(static_cast<std::size_t>(who))->you();
            for (int me = 0; me < people; ++me) {
                if (me == who) continue;
                const RaceSimulation &race = *races.at(static_cast<std::size_t>(me));
                const RaceSimulation::Rider &shown = race.riders().at(remoteIndex(me, who));
                double &before = shownBefore.at(static_cast<std::size_t>(me * people + who));
                if (sec > 20.0) {
                    offs.append(std::abs(shown.distanceM - real.distanceM));
                    across.append(std::abs(shown.lateralM - real.lateralM));
                    out.worstJumpM = std::max(out.worstJumpM, std::abs(shown.distanceM - before - shown.speedMps * kStepSec));
                    const double realGap = real.distanceM - race.you().distanceM;
                    if (std::abs(realGap) < 1.2) { ++level; inside += std::abs(real.lateralM - race.you().lateralM) < 0.35 ? 1 : 0; }
                    if (std::abs(realGap) > 2.0) { ++pairs; agreeing += (realGap > 0.0) == (shown.distanceM > race.you().distanceM) ? 1 : 0; }
                }
                before = shown.distanceM;
            }
            if (sec > 20.0) out.meanDraft += real.draftReduction;
        }
    }
    out.meanDraft /= static_cast<double>(offs.size()) / (people - 1);
    std::sort(offs.begin(), offs.end()); std::sort(across.begin(), across.end());
    out.typicalOffM = offs.at(offs.size() / 2); out.worstOffM = offs.constLast();
    out.typicalAcrossM = across.at(across.size() / 2); out.worstAcrossM = across.constLast();
    out.wheelDraftOff = wheels ? wheelOff / static_cast<double>(wheels) : 0.0;
    out.wheelDraftLost = wheels ? static_cast<double>(lost) / static_cast<double>(wheels) : 0.0;
    out.insideEachOther = level ? static_cast<double>(inside) / static_cast<double>(level) : 0.0;
    out.ordersAgree = pairs ? static_cast<double>(agreeing) / static_cast<double>(pairs) : 1.0;
    return out;
}

} // namespace

// Beside friends part way round: no place, no best and no half climb, but a climb from its foot counts.
void TstRace::joiningLate_onlyWhatYouRodeInFullCounts()
{
    const RaceCourse course = loadCourse(QStringLiteral("mont-royal"));
    const RaceCourse::NamedClimb first = course.climbs().constFirst();
    const auto raceWithJulie = [&course](double julieAtM) {
        auto race = std::make_unique<RaceSimulation>(course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        race->setBestRide(RaceGhost({0.0f, 5.0f, 10.0f}, 4000.0, course.totalDistanceM()));
        const int julie = race->addRemoteRider(QStringLiteral("Julie"), 75.0);
        race->setRemoteRider(julie, 250.0, julieAtM, 0.0, 8.0, 1.0);
        race->joinLate(julieAtM - 2.5, 1.0, 8.0);
        return race;
    };
    for (const bool halfWayUp : {true, false}) {
        const double julieAtM = halfWayUp ? first.startM + first.lengthM / 2.0 : first.startM - 50.0;
        const auto race = raceWithJulie(julieAtM);
        QCOMPARE(race->joinedAtM(), julieAtM - 2.5);
        QCOMPARE(race->riders().at(1).distanceM, julieAtM);   // there, not on the way there
        race->addRemoteRider(QStringLiteral("Marc"), 75.0);   // another one in before you move: you stay put
        QCOMPARE(race->you().distanceM, julieAtM - 2.5);
        race->setRemoteAway(2, true);
        QVERIFY(race->joinedLate() && !race->bestRide());
        QCOMPARE(race->fieldSize(), 1);                       // Julie's ride is still a whole one
        race->setYourPower(300.0);
        race->step(0.04);
        QVERIFY(race->you().draftReduction > 0.1);            // on her wheel from the first moment
        while (race->you().distanceM < first.endM() + 20.0)
            race->step(0.25);
        QCOMPARE(race->climbEfforts().size(), halfWayUp ? 0 : 1);
    }

    // On a friend's screen: the one who joined late takes nobody's place.
    RaceSimulation theirs(course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
    const int late = theirs.addRemoteRider(QStringLiteral("Late"), 75.0);
    theirs.setRemoteJoinedLate(late);
    theirs.setRemoteRider(late, 250.0, 500.0, 0.0, 8.0, 0.0);
    QCOMPARE(theirs.fieldSize(), 1);
    QCOMPARE(theirs.yourPosition(), 1);
}

// Every copy steers its own rider behind a wheel: level with a friend, they make room for each other.
void TstRace::muchFasterFriend_goesRoundNotThrough() {
    constexpr double kStepSec = 0.05;
    constexpr double kSlowMps = 6.5;
    constexpr double kFastMps = 12.0;
    constexpr double kShoulderM = 0.75;
    const RaceCourse course = loadCourse(QStringLiteral("longchamp"));
    const auto narrowest = [](const RaceSimulation &race, int from, double soFarM) {
        const RaceSimulation::Rider &me = race.riders().at(from);
        for (int other = 0; other < race.riders().size(); ++other)
            if (const RaceSimulation::Rider &rider = race.riders().at(other); other != from && std::abs(rider.distanceM - me.distanceM) < 1.6)
                soFarM = std::min(soFarM, std::abs(rider.lateralM - me.lateralM));
        return soFarM;
    };
    for (const double yourLineM : {-1.0, -0.3, 0.0, 0.45, 1.2}) {
        // Your screen: two friends side by side, carried along slowly, and you come past.
        RaceSimulation yours(course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        const int one = yours.addRemoteRider(QStringLiteral("One"), 72.0);
        const int two = yours.addRemoteRider(QStringLiteral("Two"), 72.0);
        yours.joinLate(400.0, yourLineM, kFastMps, one);
        for (const int index : {one, two})
            yours.setRemoteCarried(index, true);
        double narrowestM = 9.0;
        for (double sec = 0.0; sec < 40.0; sec += kStepSec) {
            yours.setRemoteRider(one, 120.0, 460.0 + kSlowMps * sec, 0.0, kSlowMps, -0.45);
            yours.setRemoteRider(two, 120.0, 460.0 + kSlowMps * sec, 0.0, kSlowMps, 0.45);
            yours.setYourPower(450.0);
            yours.step(kStepSec);
            narrowestM = narrowest(yours, 0, narrowestM);
        }
        QVERIFY(yours.you().distanceM > yours.riders().at(one).distanceM + 20.0);
        QVERIFY2(narrowestM > kShoulderM && narrowestM < 9.0, qPrintable(QStringLiteral("from %1 m: %2 m").arg(yourLineM).arg(narrowestM)));

        // Theirs: kept together with another friend, a free rider comes past on a line that runs into someone.
        RaceSimulation theirs(course, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        theirs.setKeepTogether(true);
        theirs.addRemoteRider(QStringLiteral("Beside"), 72.0);
        const int passing = theirs.addRemoteRider(QStringLiteral("Passing"), 72.0);
        theirs.setRemoteCarried(passing, true);
        narrowestM = 9.0;
        double behindM = -60.0;
        for (double sec = 0.0; sec < 40.0; sec += kStepSec) {
            theirs.setYourPower(150.0);
            constexpr double kFasterMps = 4.0;
            behindM += kFasterMps * kStepSec;
            theirs.setRemoteRider(passing, 400.0, theirs.you().distanceM + behindM, 0.0, theirs.you().speedMps + kFasterMps, yourLineM);
            theirs.step(kStepSec);
            narrowestM = narrowest(theirs, passing, narrowestM);
        }
        QVERIFY2(narrowestM > kShoulderM && narrowestM < 9.0, qPrintable(QStringLiteral("theirs, on %1 m: %2 m").arg(yourLineM).arg(narrowestM)));
    }
}

void TstRace::friendsLevel_rideBesideNotInsideEachOther()
{
    for (const int people : {2, 4, 8}) {
        const RoomReport room = rideRoom(QStringLiteral("longchamp"), people, 0.05, 0.15, 0.03, false, false, 120.0);
        qInfo("%d friends: inside each other %.1f %% of the time level, mean draft %.0f %%", people,
              100.0 * room.insideEachOther, 100.0 * room.meanDraft);
        QVERIFY2(room.insideEachOther < 0.25, qPrintable(QStringLiteral("%1 friends: %2").arg(people).arg(room.insideEachOther)));
        QVERIFY(people == 2 || room.meanDraft > 0.1);   // two as strong ride side by side
    }
}

// A workout's road grows before anyone reaches its end, whatever the length of the ride.
void TstRace::endlessRoad_neverEnds()
{
    for (const QString &courseId : {QStringLiteral("alpe-dhuez"), QStringLiteral("longchamp")}) {
        const RaceCourse road = loadCourse(courseId).endless(30000.0);
        const double firstEndM = road.totalDistanceM();
        RaceSimulation race(road, QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        race.setNeverEnds();
        race.setYourPower(400.0);
        double slowestMps = 100.0;
        for (int tick = 0; tick < 200000 && race.you().distanceM < 3.0 * firstEndM; ++tick) {
            race.step(0.25);
            if (race.elapsedSec() > 60.0)
                slowestMps = std::min(slowestMps, race.you().speedMps);
        }
        QVERIFY2(race.you().distanceM >= 3.0 * firstEndM, qPrintable(courseId));
        QVERIFY(!race.youFinished() && slowestMps > 1.0);
        QVERIFY(race.course().totalDistanceM() > race.you().distanceM);
        if (!road.climbs().isEmpty())
            QVERIFY(race.climbEfforts().size() > road.climbs().size());   // the climb again each time up
    }
}

void TstRace::joiningLate_theGroupCarriesYouFor20Seconds()
{
    const auto joinBehindJulie = [](const QString &courseId, double atM, double speedMps) {
        auto race = std::make_unique<RaceSimulation>(loadCourse(courseId), QStringLiteral("You"), 72.0, RaceSimulation::kBotBikeMassKg, 0.30);
        const int julie = race->addRemoteRider(QStringLiteral("Julie"), 75.0);
        race->setRemoteRider(julie, 250.0, atM, 0.0, speedMps, 0.0);
        race->joinLate(atM - 2.5, 0.0, speedMps, julie);
        return race;
    };
    const auto ride = [](RaceSimulation &race, double watts, double seconds, double julieMps) {
        race.setYourPower(watts);
        double nextReportSec = 0.0;
        double widestM = 0.0;
        const int ticks = qRound(seconds / 0.04);
        for (int tick = 0; tick < ticks; ++tick) {
            if (tick * 0.04 >= nextReportSec) {
                nextReportSec += 1.0;
                race.setRemoteRider(1, 250.0, race.riders().at(1).distanceM, 0.0, julieMps, 0.0);
            }
            race.step(0.04);
            widestM = std::max(widestM, race.riders().at(1).distanceM - race.you().distanceM - 2.5);   // rolling past her is fine
        }
        return widestM;
    };
    // Barely turning the pedals, on the flat and up the Alpe: on the wheel until the 20 s are over.
    for (const auto &[courseId, atM, speedMps] : {std::tuple{QStringLiteral("longchamp"), 1000.0, 10.0}, std::tuple{QStringLiteral("alpe-dhuez"), 3000.0, 4.5}}) {
        const auto race = joinBehindJulie(courseId, atM, speedMps);
        QCOMPARE(race->heldForSec(), RaceSimulation::kHoldSec);
        const double widestM = ride(*race, 40.0, 19.0, speedMps);
        QVERIFY2(widestM < 1.5, qPrintable(QStringLiteral("%1: %2 m off the wheel").arg(courseId).arg(widestM)));
        QVERIFY(race->heldForSec() > 0.0);
        ride(*race, 40.0, 21.0, speedMps);
        QCOMPARE(race->heldForSec(), 0.0);
        QVERIFY(race->riders().at(1).distanceM - race->you().distanceM > 10.0);   // then on your own watts
    }
    // Strong legs are not held back.
    const auto strong = joinBehindJulie(QStringLiteral("longchamp"), 1000.0, 10.0);
    ride(*strong, 600.0, 15.0, 10.0);
    QVERIFY(strong->you().distanceM > strong->riders().at(1).distanceM);
    // Carried over its foot, a climb is no time of yours.
    const RaceCourse::NamedClimb climb = loadCourse(QStringLiteral("mont-royal")).climbs().constFirst();
    const auto carried = joinBehindJulie(QStringLiteral("mont-royal"), climb.startM - 50.0, 8.0);
    carried->setYourPower(300.0);
    while (carried->you().distanceM < climb.endM() + 20.0)
        carried->step(0.25);
    QVERIFY(carried->climbEfforts().isEmpty());
}

void TstRace::wholeRoom_everyoneSeesTheSameRide_data()
{
    QTest::addColumn<QString>("course");
    QTest::addColumn<int>("people");
    QTest::addColumn<bool>("poorNetwork");
    QTest::addColumn<bool>("attacks");
    QTest::addRow("5") << "longchamp" << 5 << false << false;
    QTest::addRow("20") << "longchamp" << 20 << false << false;
    QTest::addRow("5, poor network") << "longchamp" << 5 << true << false;
    QTest::addRow("10, poor network, attacks") << "longchamp" << 10 << true << true;
    QTest::addRow("5 up Alpe d'Huez, attacks") << "alpe-dhuez" << 5 << false << true;
}

void TstRace::wholeRoom_everyoneSeesTheSameRide()
{
    QFETCH(QString, course);
    QFETCH(int, people);
    QFETCH(bool, poorNetwork);
    QFETCH(bool, attacks);
    const double slowestSec = poorNetwork ? 0.35 : 0.1;
    const RoomReport room = rideRoom(course, people, 0.03, slowestSec, slowestSec / 4.0, poorNetwork, attacks, 120.0);
    const QString found = QStringLiteral("off %1 m typically, %2 m at worst; %3 m across; %4 % in order; jumps of %5 m; draft %6 %, off by %7 points behind a wheel, lost %8 % of the time")
                              .arg(room.typicalOffM, 0, 'f', 2).arg(room.worstOffM, 0, 'f', 2).arg(room.worstAcrossM, 0, 'f', 2)
                              .arg(100.0 * room.ordersAgree, 0, 'f', 2).arg(room.worstJumpM, 0, 'f', 3).arg(100.0 * room.meanDraft, 0, 'f', 0)
                              .arg(100.0 * room.wheelDraftOff, 0, 'f', 1).arg(100.0 * room.wheelDraftLost, 0, 'f', 2);
    QVERIFY2(room.wheelDraftOff < (poorNetwork ? 0.15 : 0.05) && room.wheelDraftLost < 0.01, qPrintable(found));
    qInfo().noquote() << found;
    QVERIFY2(room.typicalOffM < (poorNetwork ? 1.5 : 0.5) && room.worstOffM < (poorNetwork ? 4.0 : 1.5), qPrintable(found));
    QVERIFY2(room.worstAcrossM < 0.7, qPrintable(found));
    QVERIFY2(room.ordersAgree > (poorNetwork ? 0.97 : 0.995), qPrintable(found));
    QVERIFY2(room.worstJumpM < (poorNetwork ? 0.15 : 0.05), qPrintable(found));
    QVERIFY2(room.meanDraft > 0.07, qPrintable(found));
}

void TstRace::remoteRider_sheltersYouLikeABot()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 70, RaceSimulation::kBotBikeMassKg, 0.30);
    const int friendIndex = race.addRemoteRider(QStringLiteral("Friend"), 70.0);
    race.lineUp(1);
    race.setYourPower(250.0);
    for (int tick = 0; tick < 60 * 4; ++tick) {
        race.setRemoteRider(friendIndex, 250.0, race.riders().at(friendIndex).distanceM);
        race.step(0.25);
    }
    // On their wheel, in line.
    auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
    riders[0].distanceM = riders.at(friendIndex).distanceM - 1.5;
    riders[0].lateralM = riders.at(friendIndex).lateralM;
    riders[0].speedMps = riders.at(friendIndex).speedMps;
    race.setRemoteRider(friendIndex, 250.0, riders.at(friendIndex).distanceM);
    race.step(0.04);
    QVERIFY2(race.you().draftReduction > 0.1, qPrintable(QStringLiteral("draft %1").arg(race.you().draftReduction)));
}

void TstRace::bots_atTheSameWattsPerKgRideTogether()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 75, 0, 0.30);
    for (const RaceBot &bot : RaceBot::defaultField(11))
        if (bot.wattsPerKg() == RaceBot::kPaceWattsPerKg)
            race.addBot(bot);
    race.setYourPower(0.0);
    for (int tick = 0; tick < 10 * 60 * 4; ++tick)
        race.step(0.25);

    double front = 0.0;
    double back = 1e9;
    for (const RaceSimulation::Rider &rider : race.riders()) {
        if (rider.isYou)
            continue;
        front = std::max(front, rider.distanceM);
        back = std::min(back, rider.distanceM);
    }
    QVERIFY2(front - back < 150.0, qPrintable(QStringLiteral("pace group spread %1 m").arg(front - back)));
    QVERIFY(back > 5000.0);   // ten minutes at ~35 km/h
}

void TstRace::bots_followTheWorkoutsEffort()
{
    // A bot doing the workout too rides each target as a share of its strength.
    // Uphill all the way, so it never soft-pedals a descent.
    RaceSimulation race(loadCourse(QStringLiteral("alpe-dhuez")), QStringLiteral("You"), 75, 0, 0.30);
    const RaceBot bot(QStringLiteral("Ana"), 3.0, 70.0, 7);
    race.addBot(bot);
    auto averageWatts = [&race](double effort) {
        race.setBotEffort(effort);
        double sum = 0.0;
        constexpr int kTicks = 2 * 60 * 4;
        for (int tick = 0; tick < kTicks; ++tick) {
            race.step(0.25);
            sum += race.riders().at(1).powerW;
        }
        return sum / kTicks;
    };
    const double easy = averageWatts(0.6);
    const double hard = averageWatts(1.2);
    QVERIFY2(std::abs(easy - 0.6 * 210.0) < 0.12 * 0.6 * 210.0, qPrintable(QString::number(easy)));
    QVERIFY2(std::abs(hard - 1.2 * 210.0) < 0.12 * 1.2 * 210.0, qPrintable(QString::number(hard)));
}

void TstRace::youAtThreeWattsPerKg_canFollowThePaceGroupAndDraft()
{
    constexpr double kYourMassKg = 75.0;
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), kYourMassKg, 0, 0.30);
    for (const RaceBot &bot : RaceBot::defaultField(3))
        if (bot.wattsPerKg() == RaceBot::kPaceWattsPerKg)
            race.addBot(bot);

    int ticksDrafting = 0;
    double bestSaving = 0.0;
    for (int tick = 0; tick < 10 * 60 * 4; ++tick) {
        race.setYourPower(3.0 * kYourMassKg);
        race.step(0.25);
        if (race.you().draftReduction > 0.0) {
            ++ticksDrafting;
            bestSaving = std::max(bestSaving, race.you().powerSaving);
        }
    }
    QVERIFY2(ticksDrafting > 0, "never drafted");
    QVERIFY2(bestSaving > 0.10, qPrintable(QString::number(bestSaving)));
    QVERIFY(race.you().draftingBehind != 0);

    double groupBack = 1e9;
    for (int index = 1; index < race.riders().size(); ++index)
        groupBack = std::min(groupBack, race.riders().at(index).distanceM);
    QVERIFY2(race.you().distanceM > groupBack - 100.0,
             qPrintable(QStringLiteral("dropped: %1 m behind the group")
                            .arg(groupBack - race.you().distanceM)));
}

void TstRace::youAtThreeWattsPerKg_climbWithThePaceGroup()
{
    constexpr double kRiderKg = 72.0;
    RaceSimulation race(loadCourse(QStringLiteral("alpe-dhuez")), QStringLiteral("You"), kRiderKg, RaceSimulation::kBotBikeMassKg, 0.30);
    for (const RaceBot &bot : RaceBot::defaultField(5))
        if (bot.wattsPerKg() == RaceBot::kPaceWattsPerKg)
            race.addBot(bot);
    while (!race.youFinished() && race.elapsedSec() < 3 * 3600) {
        race.setYourPower(3.0 * kRiderKg);
        race.step(0.5);
    }
    QVERIFY(race.youFinished());
    for (int index = 1; index < race.riders().size(); ++index) {
        const double gap = std::abs(race.gapToYouSec(index));
        QVERIFY2(gap < 120.0, qPrintable(QStringLiteral("%1 finished %2 s from you")
                                             .arg(race.riders().at(index).name).arg(gap)));
    }
}

void TstRace::race_finishersAreRankedByTime()
{
    RaceSimulation race(loadCourse(QStringLiteral("alpe-dhuez")), QStringLiteral("You"), 70, 0, 0.30);
    race.addBot(RaceBot(QStringLiteral("Slow"), 2.2, 70, 1));
    race.addBot(RaceBot(QStringLiteral("Fast"), 4.0, 70, 2));
    race.setYourPower(3.0 * 70);
    for (int tick = 0; tick < 3 * 3600 * 2 && !race.riders().at(1).finishTimeSec; ++tick)
        race.step(0.5);

    QVERIFY(race.youFinished());
    const QVector<int> order = race.standings();
    QCOMPARE(race.riders().at(order.at(0)).name, QStringLiteral("Fast"));
    QCOMPARE(race.riders().at(order.at(1)).name, QStringLiteral("You"));
    QCOMPARE(race.riders().at(order.at(2)).name, QStringLiteral("Slow"));
    QCOMPARE(race.yourPosition(), 2);
    QVERIFY(race.gapToYouSec(order.at(0)) < 0.0);
    QVERIFY(race.gapToYouSec(order.at(2)) > 0.0);

    const double minutes = *race.you().finishTimeSec / 60.0;
    QVERIFY2(minutes > 50.0 && minutes < 90.0, qPrintable(QString::number(minutes)));
}

// Past your finish nobody stops at the line: the bots ahead roll on ahead of
// you, those behind still race to the line and then roll on, and the results stand.
void TstRace::loopRace_botsWhoFinishFirstRideOnRound()
{
    // On a loop a bot that beats you over the line rides on round the road,
    // easy, its result kept, instead of standing on the line.
    const RaceCourse course = loadCourse(QStringLiteral("longchamp"));
    RaceSimulation race(course, QStringLiteral("You"), 70, 0, 0.30);
    race.addBot(RaceBot(QStringLiteral("Fast"), 4.5, 70, 1));
    race.setYourPower(1.5 * 70);
    const double finishM = race.finishLineM();
    while (!race.riders().at(1).finishTimeSec && race.elapsedSec() < 3 * 3600)
        race.step(0.25);
    QVERIFY(race.riders().at(1).finishTimeSec.has_value());
    const double resultSec = *race.riders().at(1).finishTimeSec;
    for (int tick = 0; tick < 240; ++tick)
        race.step(0.25);
    QVERIFY(!race.youFinished());
    QVERIFY2(race.riders().at(1).distanceM > finishM + 200.0, qPrintable(QString::number(race.riders().at(1).distanceM - finishM)));
    QCOMPARE(*race.resultSec(1), resultSec);
}

void TstRace::loopRace_aLappedRiderIsOnYourRoad()
{
    // 400 m a lap: you, far stronger, catch the bot a lap down. On the road
    // it is a wheel like any other (its draft is yours), and the standings
    // say you lapped it.
    const QByteArray json = R"({"id": "test-square", "name": "Test square", "place": "Montreal", "loop": true,
        "laps": 10, "points": [[0, 45.50000, -73.60000, 50], [100, 45.50090, -73.60000, 50],
        [200, 45.50090, -73.59873, 50], [300, 45.50000, -73.59873, 50], [400, 45.50000, -73.60000, 50]]})";
    const auto course = RaceCourse::fromJson(json);
    QVERIFY(course.has_value());
    RaceSimulation race(*course, QStringLiteral("You"), 70, 0, 0.30);
    race.addBot(RaceBot(QStringLiteral("Slow"), 1.0, 70, 1));
    race.setYourPower(6.0 * 70);
    bool shelteredByTheLappedBot = false;
    while (!race.youFinished() && race.elapsedSec() < 3600) {
        race.step(0.25);
        const double apartM = race.you().distanceM - race.riders().at(1).distanceM;
        if (apartM > 0.5 * course->lapDistanceM() && race.you().draftingBehind == 1)
            shelteredByTheLappedBot = true;
        if (race.lapsToYou(1) >= 1 && shelteredByTheLappedBot)
            break;
    }
    QVERIFY(shelteredByTheLappedBot);
    QCOMPARE(race.lapsToYou(1), 1);
    QVERIFY(race.you().distanceM - race.riders().at(1).distanceM >= course->lapDistanceM());
}

void TstRace::race_everyoneRidesOnPastTheLine()
{
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    RaceSimulation race(course, QStringLiteral("You"), 70, 0, 0.30);
    race.addBot(RaceBot(QStringLiteral("Slow"), 2.2, 70, 1));
    race.addBot(RaceBot(QStringLiteral("Fast"), 4.0, 70, 2));
    race.setYourPower(3.0 * 70);
    while (!race.youFinished() && race.elapsedSec() < 3 * 3600)
        race.step(0.5);
    QVERIFY(race.youFinished());
    const double finishM = course.totalDistanceM();
    const double yourSec = *race.you().finishTimeSec;
    QCOMPARE(race.yourPosition(), 2);

    race.rideOn(course.endless(250000.0));
    QVERIFY(!race.youFinished());
    QCOMPARE(race.resultSec(0), std::optional<double>(yourSec));
    QCOMPARE(race.finishLineM(), finishM);
    const RaceSimulation::Rider &fast = race.riders().at(2);
    QVERIFY2(fast.distanceM > finishM + 20.0, qPrintable(QString::number(fast.distanceM - finishM)));   // as far ahead as their lead
    const double fastAt = fast.distanceM;
    const double slowAt = race.riders().at(1).distanceM;
    const double youAt = race.you().distanceM;
    for (int tick = 0; tick < 120; ++tick) {
        race.setYourPower(1.5 * 70);
        race.step(0.5);
    }
    QVERIFY(race.riders().at(2).distanceM > fastAt + 100.0);   // the winner rides on, easy
    QVERIFY(race.riders().at(1).distanceM > slowAt + 100.0);   // the last still racing
    QVERIFY(race.you().distanceM > youAt + 100.0);
    QCOMPARE(race.yourPosition(), 2);                           // the results stand
    QCOMPARE(race.riders().at(race.standings().constFirst()).name, QStringLiteral("Fast"));
    // The last bot finishes after you and rides on past the line.
    for (int tick = 0; tick < 3600 * 2 && !race.riders().at(1).finishTimeSec; ++tick) {
        race.setYourPower(1.5 * 70);
        race.step(0.5);
    }
    QVERIFY(race.riders().at(1).finishTimeSec);
    QVERIFY(*race.riders().at(1).finishTimeSec > yourSec);
    QCOMPARE(race.yourPosition(), 2);
    const double slowFinishedAt = race.riders().at(1).distanceM;
    race.step(1.0);
    QVERIFY(race.riders().at(1).distanceM > slowFinishedAt);
}

void TstRace::bots_sprintForTheLine()
{
    RaceBot bot(QStringLiteral("Ana"), 3.0, 70.0, 3);
    double cruising = 0.0;
    for (int tick = 0; tick < 20; ++tick)
        cruising = std::max(cruising, bot.nextPower(0.0, 1.0, 5000.0));
    QVERIFY(cruising < 3.0 * 70.0 * 1.06);
    const double sprint = bot.nextPower(0.0, 1.0, 150.0);   // inside the last 200 m
    QVERIFY2(sprint / 70.0 >= 6.0 && sprint / 70.0 <= 7.8, qPrintable(QString::number(sprint / 70.0)));
    QCOMPARE(bot.nextPower(0.0, 1.0, 0.0) < sprint, true);   // over the line: done
    RaceBot strong(QStringLiteral("Ben"), 7.0, 70.0, 4);
    QVERIFY(strong.nextPower(0.0, 1.0, 100.0) / 70.0 <= RaceBot::kMaxSprintWattsPerKg);
}

void TstRace::bots_rideYourBikeAtAboutYourWeight()
{
    RaceSimulation race(loadCourse(QStringLiteral("central-park")), QStringLiteral("You"), 74, 9, 0.35);
    for (const RaceBot &bot : RaceBot::field({20, 2.2, 4.0}, 2026, 74))
        race.addBot(bot);
    for (const RaceSimulation::Rider &rider : race.riders()) {
        QCOMPARE(rider.cda, RacePhysics::cdaForWeight(0.35, rider.riderKg));
        QCOMPARE(rider.massKg - rider.riderKg, 9.0);
        QVERIFY(std::abs(rider.riderKg - 74.0) <= 3.0);
    }
}

// Reported 24 Nov: at the bots' own W/kg the wheels could not be held
// (7 % of the ride spent in the draft). One ride is chaotic (a single gap
// lost changes the rest), so the share is taken over eleven steady efforts.
// Nobody brakes to hold a wheel, so at a fixed power one ride can lose the
// bunch; on average the wheels still hold.
void TstRace::youAtTheirPace_holdTheWheelsOnCentralPark()
{
    double sharesTotal = 0.0;
    int efforts = 0;
    for (const double wattsPerKg : {2.85, 2.9, 2.95, 3.0, 3.05, 3.1, 3.15, 3.2, 3.25, 3.3, 3.35}) {
        RaceSimulation race(loadCourse(QStringLiteral("central-park")), QStringLiteral("You"), 74, 9, 0.35);
        for (const RaceBot &bot : RaceBot::field({20, 2.2, 4.0}, 2026, 74))
            race.addBot(bot);
        race.setYourPower(wattsPerKg * 74);
        int ticks = 0;
        int drafting = 0;
        // Downhill the bots soft-pedal: at a steady 3 W/kg you ride past them there.
        // At their pace you also share the front row of the bunch, where nobody
        // is sheltered, so you are on a wheel for a good part of the time, not all of it.
        while (!race.youFinished() && race.elapsedSec() < 3600) {
            race.step(0.04);
            if (race.course().gradeAt(race.you().distanceM) < -0.01)
                continue;
            ++ticks;
            drafting += race.you().draftingBehind >= 0 ? 1 : 0;
        }
        const double share = static_cast<double>(drafting) / ticks;
        QVERIFY2(share > 0.1, qPrintable(QStringLiteral("%1 W/kg: %2 %").arg(wattsPerKg).arg(100.0 * share)));
        sharesTotal += share;
        ++efforts;
    }
    QVERIFY2(sharesTotal / efforts > 0.35, qPrintable(QStringLiteral("average %1 %").arg(100.0 * sharesTotal / efforts)));
}

namespace {
// Warm up, then put every rider on the road relative to the last bot, at its
// speed (gapsBehindM[0] is you), and ride on.
void lineUp(RaceSimulation &race, double yourWatts, const QVector<double> &gapsBehindM)
{
    race.setYourPower(yourWatts);
    while (race.elapsedSec() < 120)
        race.step(0.04);
    auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
    const RaceSimulation::Rider front = riders.constLast();
    for (int index = 0; index < gapsBehindM.size(); ++index) {
        riders[index].distanceM = front.distanceM - gapsBehindM.at(index);
        riders[index].lateralM = 0.0;   // in one line
        riders[index].speedMps = front.speedMps;
    }
}
}

namespace {
RaceCourse steadyRoad(double grade)
{
    const QByteArray json = QStringLiteral(R"({"points":[[0,45,2,100],[20000,45,2,%1]]})")
                                .arg(100.0 + 20000.0 * grade).toUtf8();
    const auto course = RaceCourse::fromJson(json);
    if (!course)
        qFatal("no course");
    return *course;
}

int timesWithTheWheelAfterFiveMinutes(double grade, double gapM)
{
    int held = 0;
    for (quint32 seed = 1; seed <= 10; ++seed) {
        RaceSimulation race(steadyRoad(grade), QStringLiteral("You"), 74, 9, 0.35);
        race.addBot(RaceBot(QStringLiteral("Ana"), 2.5, 74, seed));
        lineUp(race, 2.3 * 74, {gapM});
        const double startSec = race.elapsedSec();
        while (race.elapsedSec() < startSec + 300)
            race.step(0.04);
        held += race.riders().at(1).distanceM - race.you().distanceM < 10.0 ? 1 : 0;
    }
    return held;
}
}

void TstRace::slightlyStrongerWheel_isCaughtOnTheDraftAlone()
{
    for (const double gapM : {1.5, 4.0, 6.0})
        QCOMPARE(timesWithTheWheelAfterFiveMinutes(0.0, gapM), 10);
    QCOMPARE(timesWithTheWheelAfterFiveMinutes(0.01, 1.5), 10);
    QCOMPARE(timesWithTheWheelAfterFiveMinutes(0.0, 12.0), 0);   // out of the draft: no magic
}

void TstRace::onAClimb_theDraftIsNotEnoughToHoldAStrongerWheel()
{
    QCOMPARE(timesWithTheWheelAfterFiveMinutes(0.06, 1.5), 0);
}

void TstRace::nobodyIsGivenMoreThanTheirWatts()
{
    for (const double grade : {0.0, 0.02, 0.06}) {
        RaceSimulation race(steadyRoad(grade), QStringLiteral("You"), 74, 9, 0.35);
        for (const RaceBot &bot : RaceBot::field({20, 2.2, 4.0}, 4, 74))
            race.addBot(bot);
        race.setYourPower(2.5 * 74);
        while (race.elapsedSec() < 300) {
            const double before = race.you().speedMps;
            race.step(0.04);
            const RaceSimulation::Rider &you = race.you();
            const double worth = RacePhysics::powerForStep(before, you.speedMps, you.massKg, you.cda, grade,
                                                           you.draftReduction, 0.04);
            QVERIFY2(before < 0.5 || worth <= 2.5 * 74 + 0.1, qPrintable(QString::number(worth)));
        }
    }
}

void TstRace::shelteredBots_pushLess()
{
    RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    for (quint32 seed = 1; seed <= 6; ++seed)
        race.addBot(RaceBot(QStringLiteral("Bot"), 3.0, 74, seed));
    double front = 0.0;
    double sheltered = 0.0;
    while (race.elapsedSec() < 600) {
        race.step(0.04);
        const QVector<int> order = race.standings();
        if (race.elapsedSec() > 120) {
            front += race.riders().at(order.at(0)).powerW;
            sheltered += race.riders().at(order.at(5)).powerW;
        }
    }
    QVERIFY2(sheltered < 0.85 * front, qPrintable(QString::number(sheltered / front)));
}

void TstRace::bots_atTheSameStrengthStayInOneBunch()
{
    for (const double grade : {0.0, 0.01}) {
        RaceSimulation race(steadyRoad(grade), QStringLiteral("You"), 74, 9, 0.35);
        for (quint32 seed = 1; seed <= 6; ++seed)
            race.addBot(RaceBot(QStringLiteral("Bot"), 3.0, 74, seed));
        while (race.elapsedSec() < 900)
            race.step(0.04);
        const QVector<int> order = race.standings();
        const double spread = race.riders().at(order.at(0)).distanceM - race.riders().at(order.at(5)).distanceM;
        QVERIFY2(spread < 25.0, qPrintable(QString::number(spread)));
    }
}

// Someone rides at the front in the wind: a bunch of equal riders goes about as
// fast as one of them alone, not the speed of a rider fully sheltered (the old
// blob where everyone drafted everyone rode 45 km/h at 2.7 W/kg).
void TstRace::bunch_isNoFasterThanItsFrontRow()
{
    RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    for (quint32 seed = 1; seed <= 20; ++seed)
        race.addBot(RaceBot(QStringLiteral("Bot"), 2.7, 74, seed));
    while (race.elapsedSec() < 600)
        race.step(0.04);
    double front = 0.0;
    for (int index = 1; index < race.riders().size(); ++index)
        front = std::max(front, race.riders().at(index).distanceM);
    const double aloneKph = steadySpeedKphFor(2.7 * 74, 74 + 9, RacePhysics::cdaForWeight(0.35, 74));
    const double bunchKph = front / 600.0 * 3.6;
    QVERIFY2(bunchKph < aloneKph * 1.05, qPrintable(QStringLiteral("bunch %1 km/h, alone %2 km/h").arg(bunchKph).arg(aloneKph)));
}

// Pushing far more than the bunch from the start grid: you work your way to
// the front, never stuck easing back onto a wheel beside you.
void TstRace::youFarStronger_rideThroughTheStartGrid()
{
    RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    for (quint32 seed = 1; seed <= 20; ++seed)
        race.addBot(RaceBot(QStringLiteral("Bot"), 3.0, 74, seed));
    RaceSimulation alone(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    race.setYourPower(1500);
    alone.setYourPower(1500);
    double frontAtSec = -1.0;
    while (race.elapsedSec() < 30) {
        race.step(0.04);
        alone.step(0.04);
        if (frontAtSec < 0 && race.standings().constFirst() == 0)
            frontAtSec = race.elapsedSec();
    }
    QVERIFY2(frontAtSec >= 0 && frontAtSec < 6.0, qPrintable(QString::number(frontAtSec)));
    QVERIFY2(race.you().distanceM > 0.95 * alone.you().distanceM,
             qPrintable(QStringLiteral("%1 m, alone %2 m").arg(race.you().distanceM).arg(alone.you().distanceM)));
}

// In a bunch of riders as strong as you, steady to the line: they sprint the
// last 200-300 m and most of them come round you, whether you sat at the front
// or on a wheel.
void TstRace::sprinters_comePastYouAtTheLine()
{
    const auto course = RaceCourse::fromJson(QByteArrayLiteral(R"({"points":[[0,45,2,100],[5000,45,2.0635,100]]})"));
    QVERIFY(course);
    RaceSimulation race(*course, QStringLiteral("You"), 74, 9, 0.35);
    for (quint32 seed = 1; seed <= 10; ++seed)
        race.addBot(RaceBot(QStringLiteral("Bot%1").arg(seed), 3.0, 74, seed));
    while (!race.youFinished()) {
        race.setYourPower(3.0 * 74);
        race.step(1.0 / 30.0);
    }
    while (race.elapsedSec() < *race.you().finishTimeSec + 30.0)
        race.step(0.1);
    int beatYou = 0;
    for (const RaceSimulation::Rider &rider : race.riders())
        if (!rider.isYou && rider.finishTimeSec && *rider.finishTimeSec < *race.you().finishTimeSec)
            ++beatYou;
    QVERIFY2(beatYou >= 6, qPrintable(QStringLiteral("%1 of 10 came past").arg(beatYou)));
}

// A bunch of equal riders rides a few abreast across the road, like a real
// (or Zwift) bunch, not in single file along one edge, and packed tight.
void TstRace::bunch_spreadsAcrossTheRoad()
{
    for (const quint32 bots : {10U, 15U}) {
        RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
        for (quint32 seed = 1; seed <= bots; ++seed)
            race.addBot(RaceBot(QStringLiteral("Bot"), 3.0, 74, seed));
        race.setYourPower(3.0 * 74);
        double spreadTotal = 0.0;
        double atTheEdge = 0.0;
        double sheltered = 0.0;
        int samples = 0;
        while (race.elapsedSec() < 600) {
            race.step(0.04);
            if (race.elapsedSec() < 180 || static_cast<int>(race.elapsedSec() * 25) % 25 != 0)
                continue;
            double mean = 0.0;
            for (const RaceSimulation::Rider &rider : race.riders())
                mean += rider.lateralM;
            mean /= race.riders().size();
            double variance = 0.0;
            for (const RaceSimulation::Rider &rider : race.riders()) {
                variance += (rider.lateralM - mean) * (rider.lateralM - mean);
                atTheEdge += std::abs(rider.lateralM) > RaceSimulation::kRoadHalfWidthM - 0.4 ? 1.0 : 0.0;
                sheltered += rider.draftReduction;
            }
            spreadTotal += std::sqrt(variance / race.riders().size());
            ++samples;
        }
        const double spreadM = spreadTotal / samples;
        const double edgeShare = atTheEdge / samples / race.riders().size();
        const double meanDraft = sheltered / samples / race.riders().size();
        const QString what = QStringLiteral("%1 bots: spread %2 m, %3 % at the edge, draft %4 %")
                                 .arg(bots).arg(spreadM, 0, 'f', 2).arg(100.0 * edgeShare, 0, 'f', 0).arg(100.0 * meanDraft, 0, 'f', 0);
        QVERIFY2(spreadM > 0.35, qPrintable(what));
        QVERIFY2(edgeShare < 0.2, qPrintable(what));
        QVERIFY2(meanDraft > 0.25, qPrintable(what));
    }
}

// Riders close together keep together, as a school of fish: the bunch stays
// packed round its own middle and drifts across the road as one, rather than
// each rider holding a line of their own.
void TstRace::bunch_movesTogetherLikeASchool()
{
    RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    for (quint32 seed = 1; seed <= 12; ++seed)
        race.addBot(RaceBot(QStringLiteral("Bot"), 3.0, 74, seed));
    race.setYourPower(3.0 * 74);
    double lowest = 1e9;
    double highest = -1e9;
    double spreadTotal = 0.0;
    int samples = 0;
    while (race.elapsedSec() < 600) {
        race.step(0.04);
        if (race.elapsedSec() < 120 || static_cast<int>(race.elapsedSec() * 25) % 25 != 0)
            continue;
        double mean = 0.0;
        for (const RaceSimulation::Rider &rider : race.riders())
            mean += rider.lateralM;
        mean /= race.riders().size();
        double variance = 0.0;
        for (const RaceSimulation::Rider &rider : race.riders())
            variance += (rider.lateralM - mean) * (rider.lateralM - mean);
        spreadTotal += std::sqrt(variance / race.riders().size());
        lowest = std::min(lowest, mean);
        highest = std::max(highest, mean);
        ++samples;
    }
    const double spreadM = spreadTotal / samples;
    const QString what = QStringLiteral("spread %1 m, the bunch's middle moved %2 m across").arg(spreadM, 0, 'f', 2).arg(highest - lowest, 0, 'f', 2);
    QVERIFY2(spreadM < 0.6, qPrintable(what));
    QVERIFY2(highest - lowest > 0.2, qPrintable(what));
}

void TstRace::ridersSideBySide_shelterNobody()
{
    RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    race.addBot(RaceBot(QStringLiteral("Ana"), 3.0, 74, 1));
    race.setYourPower(3.0 * 74);
    auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
    riders[0].distanceM = 100.0;
    riders[1].distanceM = 100.3;
    riders[0].lateralM = -0.5;
    riders[1].lateralM = 0.5;
    race.step(0.04);
    QCOMPARE(race.you().draftReduction, 0.0);
    riders[1].distanceM = race.you().distanceM + 2.0;
    riders[1].lateralM = race.you().lateralM;
    race.step(0.04);
    QVERIFY(race.you().draftReduction > 0.3);
}

// You and the bots ride through each other: the wheel you close on does not
// swerve away, and it shelters you until you are nearly level with it.
void TstRace::wheelYouRideInto_holdsItsLineAndKeepsSheltering()
{
    RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    race.addBot(RaceBot(QStringLiteral("Ana"), 3.0, 74, 1));
    race.setYourPower(3.0 * 74);
    auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
    riders[0].distanceM = 100.0;
    riders[1].distanceM = 100.8;
    riders[0].lateralM = 0.0;
    riders[1].lateralM = 0.0;
    race.step(0.04);
    QVERIFY(race.you().draftReduction > 0.25);
    for (int tick = 0; tick < 50; ++tick) {
        riders[0].distanceM = riders[1].distanceM - 0.5;
        race.step(0.04);
    }
    QVERIFY2(std::abs(race.riders().at(1).lateralM) < 0.05,
             qPrintable(QStringLiteral("moved %1 m").arg(race.riders().at(1).lateralM)));
}

// Not pedalling at the start, foot down: you neither roll on nor slide across
// the road to the wheel or bunch beside you.
void TstRace::youStoppedWithAFootDown_stayPut()
{
    RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    race.addBot(RaceBot(QStringLiteral("Ana"), 3.0, 74, 1));
    race.addBot(RaceBot(QStringLiteral("Ben"), 3.0, 74, 2));
    race.setYourPower(0.0);
    auto &riders = const_cast<QVector<RaceSimulation::Rider> &>(race.riders());
    riders[0].distanceM = 100.0;
    riders[0].lateralM = -1.5;
    riders[1].distanceM = 103.0;
    riders[1].lateralM = 1.5;
    riders[2].distanceM = 104.0;
    riders[2].lateralM = 1.0;
    for (int tick = 0; tick < 100; ++tick)
        race.step(0.04);
    QCOMPARE(race.you().speedMps, 0.0);
    QCOMPARE(race.you().distanceM, 100.0);
    QVERIFY2(std::abs(race.you().lateralM + 1.5) < 1e-9,
             qPrintable(QStringLiteral("slid %1 m across").arg(race.you().lateralM + 1.5)));
}

void TstRace::strongBots_rideAwayFromTheBunch()
{
    RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, 9, 0.35);
    for (quint32 seed = 1; seed <= 5; ++seed)
        race.addBot(RaceBot(QStringLiteral("Bot"), 2.8, 74, seed));
    race.addBot(RaceBot(QStringLiteral("Strong"), 3.9, 74, 9));
    while (race.elapsedSec() < 600)
        race.step(0.04);
    const QVector<int> order = race.standings();
    QCOMPARE(race.riders().at(order.at(0)).name, QStringLiteral("Strong"));
    QVERIFY(race.riders().at(order.at(0)).distanceM > race.riders().at(order.at(1)).distanceM + 50.0);
}

// A slower rider right in front must not cost you the faster wheel past it.
void TstRace::fasterWheelLeaving_isFollowedPastASlowerOne()
{
    for (quint32 seed = 1; seed <= 10; ++seed) {
        RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 74, 9, 0.35);
        race.addBot(RaceBot(QStringLiteral("Slow"), 2.2, 74, seed));
        race.addBot(RaceBot(QStringLiteral("Ana"), 2.5, 74, seed + 50));
        lineUp(race, 2.3 * 74, {5.5, 2.0});
        const double startSec = race.elapsedSec();
        while (race.elapsedSec() < startSec + 300)
            race.step(0.04);
        const double endGapM = race.riders().at(2).distanceM - race.you().distanceM;
        QVERIFY2(endGapM < 10.0, qPrintable(QStringLiteral("dropped: %1 m").arg(endGapM)));
    }
}

// A bunch shelters you more than one wheel does, so on the flat you stay in
// with watts that could not hold a lone rider at its speed.
void TstRace::bunch_shelterCountsForHoldingItsWheels()
{
    const auto flat = RaceCourse::fromJson(R"({"points":[[0,45,2,100],[20000,45,2,100]]})");
    QVERIFY(flat.has_value());
    int stayedIn = 0;
    for (quint32 seed = 1; seed <= 10; ++seed) {
        RaceSimulation race(*flat, QStringLiteral("You"), 74, 9, 0.35);
        for (quint32 bot = 0; bot < 6; ++bot)
            race.addBot(RaceBot(QStringLiteral("Bot"), 2.7, 74, seed * 10 + bot));
        lineUp(race, 2.3 * 74, {9.5, 7.5, 6.0, 4.5, 3.0, 1.5});
        const double startSec = race.elapsedSec();
        while (race.elapsedSec() < startSec + 60)
            race.step(0.04);
        double nearestM = 1e9;
        for (int index = 1; index < race.riders().size(); ++index)
            nearestM = std::min(nearestM, race.riders().at(index).distanceM - race.you().distanceM);
        stayedIn += nearestM < 10.0 ? 1 : 0;
    }
    QVERIFY2(stayedIn >= 8, qPrintable(QStringLiteral("stayed in %1 of 10").arg(stayedIn)));
}

void TstRace::muchStronger_rideAwayFromAWheel()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 74, 9, 0.35);
    race.addBot(RaceBot(QStringLiteral("Ana"), 3.0, 74, 1));
    race.setYourPower(3.6 * 74);
    while (race.elapsedSec() < 300)
        race.step(0.04);
    QVERIFY2(race.you().distanceM > race.riders().at(1).distanceM + 50.0, qPrintable(QString::number(race.gapToYouSec(1))));
}

void TstRace::muchWeaker_areDropped()
{
    RaceSimulation race(loadCourse(QStringLiteral("longchamp")), QStringLiteral("You"), 74, 9, 0.35);
    race.addBot(RaceBot(QStringLiteral("Ana"), 4.0, 74, 1));
    race.setYourPower(2.2 * 74);
    while (race.elapsedSec() < 300)
        race.step(0.04);
    QVERIFY(race.you().distanceM < race.riders().at(1).distanceM - 100.0);
}

// Up one side and back down 10 m over: beside the first leg, the inside of
// the bend is the second leg's road.
void TstRace::scenery_staysOffEveryLegOfAHairpin()
{
    const QVector<QPointF> hairpin{{0, 0}, {0, 100}, {10, 100}, {10, 0}};
    using RaceScenery::distanceToRoute;
    QCOMPARE(distanceToRoute(hairpin, {10, 50}), 0.0);
    QCOMPARE(distanceToRoute(hairpin, {5, 50}), 5.0);
    QCOMPARE(distanceToRoute(hairpin, {-6.6, 50}), 6.6);    // outside: clear
    QCOMPARE(distanceToRoute(hairpin, {6.6, 50}), 3.4);     // inside: on the other leg's verge
    QCOMPARE(distanceToRoute(hairpin, {5, 110}), 10.0);     // beyond the bend
    QCOMPARE(distanceToRoute({{3, 4}}, {0, 0}), std::numeric_limits<double>::max());   // no road at all
}

void TstRace::surroundings_bundledCoursesHaveTheirGround_data()
{
    QTest::addColumn<QString>("id");
    QTest::addColumn<int>("minBuildings");
    QTest::newRow("central-park") << "central-park" << 500;
    QTest::newRow("longchamp") << "longchamp" << 300;
    QTest::newRow("alpe-dhuez") << "alpe-dhuez" << 300;
    QTest::newRow("mont-ventoux") << "mont-ventoux" << 300;
    QTest::newRow("mont-royal") << "mont-royal" << 500;
    QTest::newRow("milan-sanremo") << "milan-sanremo" << 300;
    QTest::newRow("flanders") << "flanders" << 300;
    QTest::newRow("cap-de-formentor") << "cap-de-formentor" << 300;
}

void TstRace::surroundings_bundledCoursesHaveTheirGround()
{
    QFETCH(QString, id);
    QFETCH(int, minBuildings);
    const RaceCourse course = loadCourse(id);
    const RaceScenery::Surroundings *land = course.surroundings();
    QVERIFY(land);
    QVERIFY(land->buildings().size() >= minBuildings);
    for (const RaceScenery::Surroundings::Building &building : land->buildings()) {
        QVERIFY(building.footprint.size() >= 3);
        QVERIFY(building.heightM > 0.0 && building.heightM < 600.0);
    }
    // The ground reaches well past the road on every side.
    for (const QPointF &away : {QPointF(3000, 0), QPointF(-3000, 0), QPointF(0, 3000), QPointF(0, -3000)})
        QVERIFY(land->contains(away));
}

// The ground never rises over the road; mostly it is right under it (not
// between a hairpin's legs, where it stays down at the lower one).
void TstRace::surroundings_roadSitsOnTheGround()
{
    for (const QString id : {QStringLiteral("alpe-dhuez"), QStringLiteral("mont-ventoux"), QStringLiteral("mont-royal"), QStringLiteral("flanders"), QStringLiteral("lake-minnewanka"), QStringLiteral("cap-de-formentor")}) {
        const RaceCourse course = loadCourse(id);
        const RaceCourse::Point origin = course.points().constFirst();
        const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
        QVector<double> belowM;
        double overM = 0.0;
        for (const RaceCourse::Point &point : course.points()) {
            const QPointF map((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
            const double ground = course.surroundings()->heightAt(map) - point.elevationM;
            overM = std::max(overM, ground);
            belowM.append(std::max(0.0, -ground));
        }
        std::sort(belowM.begin(), belowM.end());
        QVERIFY2(overM < 0.5, qPrintable(QStringLiteral("%1: ground %2 m over the road").arg(id).arg(overM)));
        const double typicalM = belowM.at(belowM.size() * 3 / 4);
        QVERIFY2(typicalM < 2.0, qPrintable(QStringLiteral("%1: %2 m under the road").arg(id).arg(typicalM)));
    }
}

void TstRace::surroundings_roadEdgesClearOfTheGround()
{
    // The ground between grid corners as drawn never rises over the asphalt
    // anywhere across it: on the switchbacks a cut slope's triangles did.
    constexpr double kHalfWidthM = 3.5;
    for (const QString id : {QStringLiteral("alpe-dhuez"), QStringLiteral("mont-ventoux"), QStringLiteral("mont-royal"), QStringLiteral("milan-sanremo"),
                             QStringLiteral("longchamp"), QStringLiteral("central-park"), QStringLiteral("flanders"), QStringLiteral("lake-minnewanka"), QStringLiteral("cap-de-formentor")}) {
        const RaceCourse course = loadCourse(id);
        const RaceCourse::Point origin = course.points().constFirst();
        const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
        auto mapAt = [&](double distanceM) {
            const RaceCourse::Point point = course.pointAt(distanceM);
            return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
        };
        double worstM = 0.0;
        double worstAtM = 0.0;
        for (double distanceM = 2.0; distanceM < course.lapDistanceM() - 2.0; distanceM += 1.0) {
            const QPointF way = mapAt(distanceM + 1.0) - mapAt(distanceM - 1.0);
            const double length = std::hypot(way.x(), way.y());
            if (length < 0.1)
                continue;
            const QPointF right(way.y() / length, -way.x() / length);
            for (const double lateralM : {-kHalfWidthM, -kHalfWidthM / 2.0, kHalfWidthM / 2.0, kHalfWidthM}) {
                const double overM = course.surroundings()->heightAt(mapAt(distanceM) + right * lateralM) - course.elevationAt(distanceM);
                if (overM > worstM) {
                    worstM = overM;
                    worstAtM = distanceM;
                }
            }
        }
        QVERIFY2(worstM < 0.2, qPrintable(QStringLiteral("%1: ground %2 m over the road at %3 m").arg(id).arg(worstM).arg(worstAtM)));
    }
}

void TstRace::surroundings_roadRaisesNoPeaks()
{
    // Raising the ground to a road above it pushed a grid corner that hardly
    // counted under the road up pass after pass: a lone pyramid 16 m tall
    // stood beside the Cipressa.
    constexpr double kRingM = 30.0;
    constexpr double kTallestM = 3.0;
    for (const QString id : {QStringLiteral("alpe-dhuez"), QStringLiteral("milan-sanremo"), QStringLiteral("flanders"), QStringLiteral("longchamp"), QStringLiteral("central-park")}) {
        const RaceCourse course = loadCourse(id);
        const RaceScenery::Surroundings *land = course.surroundings();
        const RaceCourse::Point origin = course.points().constFirst();
        const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
        for (double distanceM = 0.0; distanceM < course.lapDistanceM(); distanceM += 20.0) {
            const RaceCourse::Point point = course.pointAt(distanceM);
            const QPointF road((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
            for (int east = -8; east <= 8; ++east)
                for (int north = -8; north <= 8; ++north) {
                    const QPointF at = road + QPointF(east, north) * 5.0;
                    const double hereM = land->heightAt(at);
                    double overM = std::numeric_limits<double>::max();
                    for (int way = 0; way < 12 && overM > kTallestM; ++way)
                        overM = std::min(overM, hereM - land->heightAt(at + QPointF(std::cos(way * M_PI / 6.0), std::sin(way * M_PI / 6.0)) * kRingM));
                    QVERIFY2(overM <= kTallestM, qPrintable(QStringLiteral("%1: a peak %2 m over all the ground round it by %3 m").arg(id).arg(overM).arg(distanceM)));
                }
        }
    }
}

void TstRace::surroundings_ventouxIsBareAboveChaletReynard()
{
    const RaceCourse course = loadCourse(QStringLiteral("mont-ventoux"));
    const RaceScenery::Surroundings *land = course.surroundings();
    // The share of bare ground around the road there: woods below the chalet, scree
    // between the pines just above it, only stones from a kilometre further on.
    auto bareShare = [land](const QPointF &middle) {
        int bare = 0;
        int all = 0;
        for (int east = -8; east <= 8; ++east)
            for (int north = -8; north <= 8; ++north, ++all) {
                const RaceScenery::Cover cover = land->coverAt(middle + QPointF(east, north) * 20.0);
                bare += cover == RaceScenery::Cover::Rock || cover == RaceScenery::Cover::Limestone ? 1 : 0;
            }
        return static_cast<double>(bare) / all;
    };
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    auto roadAt = [&](double distanceM) {
        const RaceCourse::Point point = course.pointAt(distanceM);
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
    };
    QVERIFY(bareShare(roadAt(12000.0)) < 0.05);
    const double atTheChalet = bareShare(roadAt(15400.0));
    QVERIFY2(atTheChalet > 0.2 && atTheChalet < 0.9, qPrintable(QString::number(atTheChalet)));
    QVERIFY(bareShare(roadAt(18500.0)) > 0.95);
}

void TstRace::surroundings_housesStandOutOfTheHill()
{
    for (const QString id : {QStringLiteral("milan-sanremo"), QStringLiteral("alpe-dhuez"), QStringLiteral("flanders")}) {
        const RaceCourse course = loadCourse(id);
        const RaceScenery::Surroundings *land = course.surroundings();
        for (const auto &building : land->buildings()) {
            if (land->replacedByLandmark(building) || building.footprint.isEmpty())
                continue;
            double highestM = -std::numeric_limits<double>::max();
            for (const QPointF &corner : building.footprint)
                highestM = std::max(highestM, land->heightAt(corner));
            const double topM = building.baseM + building.heightM / CourseTerrainMesh::kElevationScale;
            QVERIFY2(topM > highestM, qPrintable(QStringLiteral("%1: a house at %2, %3 is under the hill by %4 m").arg(id).arg(building.centre.x()).arg(building.centre.y()).arg(highestM - topM)));
        }
    }
}

void TstRace::course_hairpinsRoundedForTheRoadsWidth()
{
    // The mapped Alpe d'Huez hairpins were a point or two turning 100
    // degrees and more: the road's inside edge folded back over itself, the
    // ground stood over the asphalt and riders sank into it. Rounded on
    // loading, each is a bend the 7.2 m road can follow.
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    auto mapAt = [&](double distanceM) {
        const RaceCourse::Point point = course.pointAt(distanceM);
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
    };
    for (const double hairpinM : {3050.0, 3180.0, 3390.0, 3730.0}) {
        double tightestM = std::numeric_limits<double>::infinity();
        double turnedDeg = 0.0;
        for (double distanceM = hairpinM - 40.0; distanceM <= hairpinM + 40.0; distanceM += 1.0) {
            const QPointF a = mapAt(distanceM - 3.0);
            const QPointF b = mapAt(distanceM);
            const QPointF c = mapAt(distanceM + 3.0);
            const double twiceArea = std::abs((b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x()));
            if (twiceArea > 1e-9)
                tightestM = std::min(tightestM, QLineF(b, c).length() * QLineF(a, c).length() * QLineF(a, b).length() / (2.0 * twiceArea));
            const QPointF in = b - a;
            const QPointF out = c - b;
            turnedDeg += qRadiansToDegrees(std::atan2(in.x() * out.y() - in.y() * out.x(), QPointF::dotProduct(in, out))) / 3.0;
        }
        QVERIFY2(std::abs(turnedDeg) > 140.0, qPrintable(QStringLiteral("%1 m: turns %2 degrees").arg(hairpinM).arg(turnedDeg)));
        QVERIFY2(tightestM > 5.0, qPrintable(QStringLiteral("%1 m: bends at %2 m").arg(hairpinM).arg(tightestM)));
    }
}

void TstRace::course_cornersBesideAHouseRoundedToo()
{
    // Milan-San Remo at 7.1 km: a 113 degree corner by a house, its next point only 6 m on. Bent at 3 m, the verge lay over the road.
    const RaceCourse course = loadCourse(QStringLiteral("milan-sanremo"));
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    auto mapAt = [&](double distanceM) {
        const RaceCourse::Point point = course.pointAt(distanceM);
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
    };
    double tightestM = std::numeric_limits<double>::infinity();
    for (double distanceM = 7070.0; distanceM <= 7130.0; distanceM += 1.0) {
        const QPointF a = mapAt(distanceM - 3.0);
        const QPointF b = mapAt(distanceM);
        const QPointF c = mapAt(distanceM + 3.0);
        const double twiceArea = std::abs((b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x()));
        if (twiceArea > 1e-9)
            tightestM = std::min(tightestM, QLineF(b, c).length() * QLineF(a, c).length() * QLineF(a, b).length() / (2.0 * twiceArea));
    }
    QVERIFY2(tightestM > 8.0, qPrintable(QStringLiteral("bends at %1 m").arg(tightestM)));
}

void TstRace::surroundings_hairpinBankTakesTheLowerRoad()
{
    // Between two legs of an Alpe d'Huez hairpin the bank rises from the
    // lower leg to the upper one's shoulder. Each corner of it stands over
    // the lower road, so only its foot is low enough to be a retaining wall
    // (2.2 m, terrain.frag) and the rest stays a grassy bank, right up to
    // the upper road.
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    const RaceScenery::Surroundings *land = course.surroundings();
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    auto mapAt = [&](double distanceM) {
        const RaceCourse::Point point = course.pointAt(distanceM);
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
    };
    int highCorners = 0;
    for (double distanceM = 2880.0; distanceM <= 3000.0; distanceM += 5.0) {
        const QPointF way = mapAt(distanceM + 1.0) - mapAt(distanceM - 1.0);
        const QPointF right = QPointF(way.y(), -way.x()) / std::hypot(way.x(), way.y());
        for (double lateralM = -30.0; lateralM <= 30.0; lateralM += 2.5) {   // within both legs' reach
            const QPointF map = mapAt(distanceM) + right * lateralM;
            const double overRoadM = land->heightAt(map) - course.elevationAt(distanceM);
            const std::optional<double> levelM = land->benchRoadLevelAt(map);
            if (overRoadM < 8.0 || !levelM)
                continue;
            ++highCorners;
            QVERIFY2(std::abs(land->heightAt(map) - *levelM) > 2.2,
                     qPrintable(QStringLiteral("%1 m up the bank at %2 m, %3 m out, reads %4 m over its road")
                                    .arg(overRoadM).arg(distanceM).arg(lateralM).arg(land->heightAt(map) - *levelM)));
        }
    }
    QVERIFY(highCorners > 10);
}

void TstRace::surroundings_hillGoesOnFromTheTopOfACutting()
{
    // Behind the rock the road is cut into, the ground is at least as high as the rock and keeps rising; the road itself stays clear.
    for (const QString &id : {QStringLiteral("cap-de-formentor"), QStringLiteral("alpe-dhuez")}) {
        const RaceCourse course = loadCourse(id);
        const RaceScenery::Surroundings *land = course.surroundings();
        const RaceCourse::Point origin = course.points().constFirst();
        const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
        auto mapAt = [&](double distanceM) {
            const RaceCourse::Point point = course.pointAt(distanceM);
            return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
        };
        int cut = 0;
        int hills = 0;
        for (double distanceM = 30.0; distanceM < course.lapDistanceM() - 30.0; distanceM += 5.0)
            for (const bool right : {false, true}) {
                bool within = true;
                for (const double aheadM : {-20.0, 0.0, 20.0})
                    within = within && land->barrierAt(distanceM + aheadM, right) == RaceScenery::Surroundings::Barrier::RockCutting;
                if (!within)
                    continue;
                const QPointF way = mapAt(distanceM + 1.0) - mapAt(distanceM - 1.0);
                const QPointF out = QPointF(way.y(), -way.x()) / std::hypot(way.x(), way.y()) * (right ? 1.0 : -1.0);
                auto overRoadM = [&](double outM) { return land->heightAt(mapAt(distanceM) + out * outM) - course.elevationAt(distanceM); };
                ++cut;
                hills += overRoadM(17.0) > 1.9 && overRoadM(24.0) > 3.0 ? 1 : 0;
                QVERIFY2(overRoadM(3.0) < 0.3, qPrintable(QStringLiteral("%1: %2 m over the road at %3 m").arg(id).arg(overRoadM(3.0)).arg(distanceM)));
            }
        QVERIFY(cut > 40);
        QVERIFY2(hills > 0.95 * cut, qPrintable(QStringLiteral("%1: a hill behind %2 of %3").arg(id).arg(hills).arg(cut)));
    }
}

void TstRace::surroundings_kwaremontIsASunkenLane()
{
    // Earth banks on both sides of the lower Kwaremont, and fields over them, not hills.
    const RaceCourse course = loadCourse(QStringLiteral("flanders"));
    const RaceScenery::Surroundings *land = course.surroundings();
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    auto mapAt = [&](double distanceM) {
        const RaceCourse::Point point = course.pointAt(distanceM);
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
    };
    for (double distanceM = 1960.0; distanceM < 2230.0; distanceM += 10.0)
        for (const bool right : {false, true}) {
            QVERIFY(land->cutTopAt(distanceM, right) > 0.3 && land->cutTopAt(distanceM, right) < 2.2);
            const QPointF way = mapAt(distanceM + 1.0) - mapAt(distanceM - 1.0);
            const QPointF out = QPointF(way.y(), -way.x()) / std::hypot(way.x(), way.y()) * (right ? 1.0 : -1.0);
            for (const double outM : {17.0, 24.0, 40.0}) {
                const double overRoadM = land->heightAt(mapAt(distanceM) + out * outM) - course.elevationAt(distanceM);
                QVERIFY2(overRoadM > -2.0 && overRoadM < 4.0, qPrintable(QStringLiteral("%1 m over the road, %2 m out at %3 m").arg(overRoadM).arg(outM).arg(distanceM)));
            }
        }
    QVERIFY(land->whiteFenceAt(6600.0) && !land->whiteFenceAt(7000.0));
}

void TstRace::surroundings_seaCliffsHaveEvenCrests()
{
    // Cap de Formentor's cliffs step along the grid: cells stood alone over those on every side, like teeth.
    const RaceCourse course = loadCourse(QStringLiteral("cap-de-formentor"));
    const RaceScenery::Surroundings *land = course.surroundings();
    const RaceScenery::Surroundings::GridExtent grid = land->roadsideGrid();
    int teeth = 0;
    double highestM = 0.0;
    for (int row = 1; row + 1 < grid.rows; ++row)
        for (int col = 1; col + 1 < grid.cols; ++col) {
            auto heightM = [&](int east, int north) {
                return land->unbenchedHeightAt(QPointF(grid.x0 + (col + east + 0.5) * grid.step, grid.y0 + (row + north + 0.5) * grid.step));
            };
            const double roundM = std::max({heightM(-1, 0), heightM(1, 0), heightM(0, -1), heightM(0, 1)});
            highestM = std::max(highestM, heightM(0, 0));
            teeth += heightM(0, 0) - roundM > 0.3 * grid.step ? 1 : 0;
        }
    QVERIFY2(teeth < 10, qPrintable(QStringLiteral("%1 teeth").arg(teeth)));
    QVERIFY2(highestM > 300.0, qPrintable(QStringLiteral("only %1 m high").arg(highestM)));
}

void TstRace::rock_runsFromTheRoadsEdgeUnderTheHill()
{
    // A straight road, a hill to its right behind the rock, open ground to its left.
    RockFaces::Site site;
    site.lengthM = 200.0;
    site.mapPoint = [](double distanceM, double lateralM) { return QPointF(lateralM, distanceM); };
    site.roadLevelM = [](double) { return 50.0; };
    site.topM = [](double distanceM, bool right) { return right && distanceM > 40.0 && distanceM < 160.0 ? 2.5 : 0.0; };
    site.clearOfRoad = [](const QPointF &map, double clearanceM) { return std::abs(map.x()) >= clearanceM; };
    site.open = [](const QPointF &) { return true; };
    site.groundM = [](const QPointF &map) { return 50.0 + std::clamp(map.x() - 11.0, 0.0, 4.0); };
    site.groundColour = [](const QPointF &) { return qRgb(90, 120, 60); };
    site.mountainM = site.groundM;
    RockFaces rock;
    rock.build(site);
    QVERIFY(!rock.vertices().isEmpty());
    for (const RockFaces::Vertex &vertex : rock.vertices())
        QVERIFY2(vertex.eastM > 4.0f && vertex.northM > 38.0f && vertex.northM < 162.0f, qPrintable(QStringLiteral("%1, %2").arg(vertex.eastM).arg(vertex.northM)));
    QVERIFY(!rock.heightAt(100.0, false, 6.0));
    QVERIFY(!rock.heightAt(20.0, true, 6.0));
    // Never one even wall, and its back is under the hill.
    double lowestM = 1e9, highestM = 0.0;
    for (double distanceM = 60.0; distanceM < 140.0; distanceM += 2.0) {
        const std::optional<double> top = rock.heightAt(distanceM, true, 8.0);
        QVERIFY(top.has_value());
        lowestM = std::min(lowestM, top.value_or(0.0));
        highestM = std::max(highestM, top.value_or(0.0));
        for (double outM = 13.0; outM < 20.0; outM += 0.5)
            if (const std::optional<double> back = rock.heightAt(distanceM, true, outM); back && !rock.heightAt(distanceM, true, outM + 0.5))
                QVERIFY(*back < site.groundM(QPointF(outM, distanceM)) + 0.6);
    }
    QVERIFY(lowestM > 51.0);
    QVERIFY(highestM - lowestM > 0.4);
    // Where it stops it is down in the ground, so nobody sees behind it.
    for (const double distanceM : {41.4, 158.4})
        for (double outM = 6.0; outM < 10.0; outM += 1.0)
            if (const std::optional<double> end = rock.heightAt(distanceM, true, outM))
                QVERIFY2(*end < 50.6, qPrintable(QStringLiteral("%1 at %2 out").arg(*end).arg(outM)));
}

void TstRace::ground_hasNoGapRoundTheDetailedPart()
{
    // The sky showed through as a white line on the sea off Cap de Formentor, where the fine ground stops short of the coarse.
    for (const QString &id : {QStringLiteral("cap-de-formentor"), QStringLiteral("milan-sanremo")}) {
        const RaceCourse course = loadCourse(id);
        const RaceScenery::Surroundings &land = *course.surroundings();
        const CourseTerrainMesh mesh = CourseTerrainMesh::build(land);
        const RaceScenery::Surroundings::GridExtent fine = land.roadsideGrid();
        const double westM = fine.x0 + 0.5 * fine.step, southM = fine.y0 + 0.5 * fine.step;
        const double eastM = westM + (fine.cols - 1) * fine.step, northM = southM + (fine.rows - 1) * fine.step;
        QVector<QPointF> wanted;
        for (const double outM : {-3.0, 3.0, 20.0, 45.0})
            for (double share = 0.013; share < 1.0; share += 0.031) {
                wanted.append({westM - outM, southM + (northM - southM) * share});
                wanted.append({eastM + outM, southM + (northM - southM) * share});
                wanted.append({westM + (eastM - westM) * share, southM - outM});
                wanted.append({westM + (eastM - westM) * share, northM + outM});
            }
        QVector<bool> covered(wanted.size(), false);
        for (const CourseTerrainMesh::Tile &tile : mesh.tiles)
            for (qsizetype spot = 0; spot < wanted.size(); ++spot) {
                const QPointF at = wanted.at(spot);
                if (covered.at(spot) || at.x() < tile.minEastM || at.x() > tile.maxEastM || at.y() < tile.minNorthM || at.y() > tile.maxNorthM)
                    continue;
                for (quint32 index = tile.firstIndex.front(); index < tile.firstIndex.front() + tile.indexCount.front() && !covered.at(spot); index += 3) {
                    auto corner = [&](quint32 which) { const auto &vertex = mesh.vertices.at(mesh.indices.at(index + which)); return QPointF(vertex.eastM, vertex.northM); };
                    auto turn = [&](const QPointF &a, const QPointF &b) { return (b.x() - a.x()) * (at.y() - a.y()) - (b.y() - a.y()) * (at.x() - a.x()); };
                    const double one = turn(corner(0), corner(1)), two = turn(corner(1), corner(2)), three = turn(corner(2), corner(0));
                    covered[spot] = (one >= -1e-3 && two >= -1e-3 && three >= -1e-3) || (one <= 1e-3 && two <= 1e-3 && three <= 1e-3);
                }
            }
        // The coarse ground itself may end near the fine part: only what lies within it counts.
        const RaceScenery::Surroundings::GridExtent coarse = land.terrainGrid();
        for (qsizetype spot = 0; spot < wanted.size(); ++spot) {
            const QPointF at = wanted.at(spot);
            if (at.x() < coarse.x0 + coarse.step || at.y() < coarse.y0 + coarse.step || at.x() > coarse.x0 + (coarse.cols - 1) * coarse.step || at.y() > coarse.y0 + (coarse.rows - 1) * coarse.step)
                continue;
            QVERIFY2(covered.at(spot), qPrintable(QStringLiteral("%1: a hole at %2, %3").arg(id).arg(at.x()).arg(at.y())));
        }
    }
}

void TstRace::surroundings_lakeStaysLevelUpToItsShore()
{
    // Central Park's reservoir beside the drive at 2.5 km: the bank the road stands on drew the water's edge up it.
    const RaceCourse course = loadCourse(QStringLiteral("central-park"));
    const RaceScenery::Surroundings *land = course.surroundings();
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    auto mapAt = [&](double distanceM) {
        const RaceCourse::Point point = course.pointAt(distanceM);
        return QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
    };
    int shores = 0;
    for (double distanceM = 2500.0; distanceM <= 2640.0; distanceM += 5.0) {
        const QPointF way = mapAt(distanceM + 1.0) - mapAt(distanceM - 1.0);
        const QPointF left = QPointF(-way.y(), way.x()) / std::hypot(way.x(), way.y());
        const double lakeM = land->heightAt(mapAt(distanceM) + left * 70.0);
        for (double outM = 10.0; outM < 70.0; outM += 1.0) {
            const QPointF map = mapAt(distanceM) + left * outM;
            if (land->coverAt(map) != RaceScenery::Cover::Water)
                continue;
            ++shores;
            QVERIFY2(land->heightAt(map) - lakeM < 0.4,
                     qPrintable(QStringLiteral("water %1 m over the lake at %2 m, %3 m out").arg(land->heightAt(map) - lakeM).arg(distanceM).arg(outM)));
            break;
        }
    }
    QVERIFY(shores > 20);
}

void TstRace::surroundings_alpeSeesTheEcrinsOnItsHorizon()
{
    // The Barre des Ecrins (4102 m), 30 km off, past the terrain: on the far
    // grid, snowy, near its real height on 400 m cells.
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    const RaceScenery::Surroundings *land = course.surroundings();
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    const QPointF ecrins((6.3600 - origin.longitude) * lonScale, (44.9222 - origin.latitude) * 110540.0);
    QVERIFY(land->horizonGrid().cols > 100);
    QVERIFY(!land->contains(ecrins));
    double highestM = 0.0;
    for (double eastM = -800.0; eastM <= 800.0; eastM += 200.0)
        for (double northM = -800.0; northM <= 800.0; northM += 200.0)
            highestM = std::max(highestM, land->horizonHeightAt(ecrins + QPointF(eastM, northM)));
    QVERIFY2(highestM > 3700.0 && highestM < 4200.0, qPrintable(QString::number(highestM)));
    // Under the terrain the far ground keeps below it.
    const QPointF start(0.0, 0.0);
    QVERIFY(land->horizonHeightAt(start) < land->heightAt(start) - 10.0);
}

void TstRace::climbSplits_cutsAKilometreAtATime()
{
    // A short last bit joins the kilometre before it.
    QCOMPARE(ClimbSplits::boundaries(3200.0), QVector<double>({0.0, 1000.0, 2000.0, 3200.0}));
    QCOMPARE(ClimbSplits::boundaries(3400.0), QVector<double>({0.0, 1000.0, 2000.0, 3000.0, 3400.0}));
    // When a ride at 4 m/s passed a point, and its top after the last whole second.
    const QVector<float> track{0.0f, 4.0f, 8.0f, 12.0f};
    QCOMPARE(ClimbSplits::secondsAt(track, 3.5, 14.0, 6.0).value(), 1.5);
    QCOMPARE(ClimbSplits::secondsAt(track, 3.5, 14.0, 13.0).value(), 3.25);
    QCOMPARE(ClimbSplits::secondsAt(track, 3.5, 14.0, 14.0).value(), 3.5);
}

void TstRace::climbSplits_timesEachKilometreAgainstYourBest()
{
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    QVERIFY(!course.climbs().isEmpty());
    const RaceCourse::NamedClimb climb = course.climbs().constFirst();
    // A best at an even 4 m/s: 250 s for each whole kilometre.
    CourseRecords records;
    CourseRecords::Climb best;
    best.lengthM = climb.lengthM;
    best.seconds = climb.lengthM / 4.0;
    for (double atM = 0.0; atM < climb.lengthM; atM += 4.0)
        best.track.append(static_cast<float>(atM));
    records.offerClimb(climb.key, best);

    RaceSimulation race(course, QStringLiteral("You"), 75.0, 8.0, 0.30);
    ClimbSplits splits;
    constexpr int kBpm = 150;
    constexpr double kFtpWatts = 250.0;
    while (!race.youFinished() && race.climbEfforts().isEmpty()) {
        race.setYourPower(kFtpWatts);
        race.step(0.5);
        splits.step(race, &records, kBpm);
    }
    QCOMPARE(race.climbEfforts().size(), 1);
    QCOMPARE(splits.splits().size(), ClimbSplits::boundaries(climb.lengthM).size() - 1);
    QCOMPARE(splits.current(), -1);
    double sumSec = 0.0;
    for (const ClimbSplits::Split &split : splits.splits()) {
        QVERIFY(split.done);
        QCOMPARE(split.averageBpm(), kBpm);
        QVERIFY2(std::abs(split.averageWatts() - kFtpWatts) < 5.0, qPrintable(QString::number(split.averageWatts())));
        QVERIFY(split.bestSeconds);
        QVERIFY(std::abs(*split.bestSeconds - (split.toM - split.fromM) / 4.0) < 0.1);
        sumSec += split.seconds;
    }
    // The kilometres add up to the climb's own time.
    QVERIFY2(std::abs(sumSec - race.climbEfforts().constFirst().seconds) < 0.1, qPrintable(QString::number(sumSec)));
}

// Levelling must not drain a real lake: the elevation data lifts the shores
// of Central Park's by up to 9 m, yet its arm beside the road is water, and flat.
void TstRace::surroundings_aLakeKeepsItsWater()
{
    const RaceCourse course = loadCourse(QStringLiteral("central-park"));
    const RaceScenery::Surroundings *land = course.surroundings();
    QVERIFY(land);
    const std::array<QPointF, 5> arm{{{210, 1350}, {190, 1310}, {170, 1270}, {130, 1210}, {90, 1170}}};
    for (const QPointF &spot : arm) {
        const QByteArray where = QStringLiteral("%1, %2").arg(spot.x()).arg(spot.y()).toUtf8();
        QVERIFY2(land->coverAt(spot) == RaceScenery::Cover::Water, where.constData());
        QVERIFY2(qAbs(land->heightAt(spot) - land->heightAt(arm.back())) < 0.5, where.constData());
    }
}

void TstRace::surroundings_waterLiesLevelOnEveryCourse_data()
{
    QTest::addColumn<QString>("courseId");
    for (const char *id : {"alpe-dhuez", "central-park", "longchamp", "milan-sanremo", "mont-royal", "mont-ventoux", "flanders", "lake-minnewanka", "cap-de-formentor"})
        QTest::newRow(id) << QString::fromLatin1(id);
}

// No pond up a hillside, nor tipped by the road beside it: wherever there is
// water for 20 m all round, its surface is as flat as a river's at most.
void TstRace::surroundings_waterLiesLevelOnEveryCourse()
{
    QFETCH(QString, courseId);
    const RaceCourse course = loadCourse(courseId);
    const RaceScenery::Surroundings *land = course.surroundings();
    QVERIFY(land);
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    constexpr double kReachM = 600.0;
    constexpr double kProbeM = 20.0;
    constexpr double kAroundM = 10.0;
    constexpr double kClearM = 20.0;   // a cell of the ground: no bank in the slope measured
    constexpr double kFlattest = 0.035;
    QSet<std::pair<int, int>> probes;
    for (const RaceCourse::Point &point : course.points()) {
        const QPointF map((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
        for (double eastM = -kReachM; eastM <= kReachM; eastM += kProbeM)
            for (double northM = -kReachM; northM <= kReachM; northM += kProbeM)
                probes.insert({qRound((map.x() + eastM) / kProbeM), qRound((map.y() + northM) / kProbeM)});
    }
    int wet = 0;
    int tipped = 0;
    double worst = 0.0;
    QPointF worstAt;
    for (const auto &[col, row] : std::as_const(probes)) {
        const QPointF at(col * kProbeM, row * kProbeM);
        const QPointF east(kAroundM, 0.0);
        const QPointF north(0.0, kAroundM);
        bool inTheWater = true;
        for (const double eastM : {-kClearM, 0.0, kClearM})
            for (const double northM : {-kClearM, 0.0, kClearM})
                inTheWater = inTheWater && land->coverAt(at + QPointF(eastM, northM)) == RaceScenery::Cover::Water;
        if (!inTheWater)
            continue;
        ++wet;
        const double slope = std::hypot(land->heightAt(at + east) - land->heightAt(at - east),
                                        land->heightAt(at + north) - land->heightAt(at - north)) / (2.0 * kAroundM);
        tipped += slope > kFlattest;
        if (slope > worst) {
            worst = slope;
            worstAt = at;
        }
    }
    QVERIFY2(tipped == 0, qPrintable(QStringLiteral("%1 of %2 wet spots, the worst %3 % at %4, %5 m").arg(tipped).arg(wet).arg(100.0 * worst, 0, 'f', 1).arg(worstAt.x()).arg(worstAt.y())));
}

// The map has a vineyard of one hectare beside the Flanders course; its rows
// looked like odd hedges among the fields. The Ventoux keeps its own.
void TstRace::surroundings_vinesGrowInWineCountryOnly()
{
    auto hasVines = [](const RaceCourse &course) {
        const RaceScenery::Surroundings *land = course.surroundings();
        const RaceCourse::Point &origin = course.points().constFirst();
        for (const RaceCourse::Point &point : course.points()) {
            const QPointF at((point.longitude - origin.longitude) * 111320.0 * std::cos(qDegreesToRadians(origin.latitude)),
                             (point.latitude - origin.latitude) * 110540.0);
            for (double eastM = -60.0; eastM <= 60.0; eastM += 20.0)
                for (double northM = -60.0; northM <= 60.0; northM += 20.0)
                    if (land->coverAt(at + QPointF(eastM, northM)) == RaceScenery::Cover::Vineyard)
                        return true;
        }
        return false;
    };
    QVERIFY(!hasVines(loadCourse(QStringLiteral("flanders"))));
    QVERIFY(hasVines(loadCourse(QStringLiteral("mont-ventoux"))));
}

void TstRace::surroundings_ventouxSummitIsBareLimestone()
{
    const RaceCourse course = loadCourse(QStringLiteral("mont-ventoux"));
    const RaceScenery::Surroundings *land = course.surroundings();
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    auto mapOf = [&](double lat, double lon) {
        return QPointF((lon - origin.longitude) * lonScale, (lat - origin.latitude) * 110540.0);
    };
    // Just below the summit, and the forest lower down by Les Bruns.
    const RaceScenery::Cover summit = land->coverAt(mapOf(44.1710, 5.2735));
    QVERIFY(summit == RaceScenery::Cover::Limestone || summit == RaceScenery::Cover::Rock);
    const RaceScenery::Cover forest = land->coverAt(mapOf(44.1500, 5.2300));
    QVERIFY(forest == RaceScenery::Cover::Forest || forest == RaceScenery::Cover::Conifer);
    const auto mast = std::find_if(land->landmarks().cbegin(), land->landmarks().cend(),
                                   [](const auto &landmark) { return landmark.kind == QLatin1String("mast"); });
    QVERIFY(mast != land->landmarks().cend());
    QVERIFY(mast->baseM > 1850.0);
}

void TstRace::surroundings_alpeHairpinsCountDownUpTheClimb()
{
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    QVector<RaceScenery::Surroundings::Landmark> hairpins;
    for (const auto &landmark : course.surroundings()->landmarks())
        if (landmark.kind == QLatin1String("hairpin"))
            hairpins.append(landmark);
    QCOMPARE(hairpins.size(), 21);
    for (qsizetype index = 0; index < hairpins.size(); ++index) {
        QCOMPARE(hairpins.at(index).number, 21 - static_cast<int>(index));
        if (index > 0)
            QVERIFY(hairpins.at(index).elevationM > hairpins.at(index - 1).elevationM);
    }
}

// The Grand Prix de Montréal / 2026 Worlds circuit as published: the line on
// Avenue du Parc at 79 m, Camillien-Houde topping out at 212 m around km 2,
// Polytechnique at 158 m, Pagnuelo at 126 m, then the drag up Parc.
void TstRace::montRoyal_followsTheOfficialProfile()
{
    const RaceCourse course = loadCourse(QStringLiteral("mont-royal"));
    QCOMPARE(course.laps(), 3);
    const auto highestBetween = [&course](double fromM, double toM) {
        RaceCourse::Point highest;
        highest.elevationM = -1.0;
        for (const RaceCourse::Point &point : course.points())
            if (point.distanceM >= fromM && point.distanceM < toM && point.elevationM > highest.elevationM)
                highest = point;
        return highest;
    };
    QVERIFY(std::abs(course.points().constFirst().elevationM - 79.0) < 8.0);
    const RaceCourse::Point camillienHoude = highestBetween(0.0, 4000.0);
    QVERIFY2(std::abs(camillienHoude.elevationM - 212.0) < 10.0, qPrintable(QString::number(camillienHoude.elevationM)));
    QVERIFY(camillienHoude.distanceM > 1500.0 && camillienHoude.distanceM < 3000.0);
    QVERIFY(std::abs(highestBetween(4000.0, 8000.0).elevationM - 158.0) < 10.0);
    QVERIFY(std::abs(highestBetween(8000.0, 11000.0).elevationM - 126.0) < 10.0);
    // A finish uphill: the last 600 m climb to the line.
    const double lapM = course.lapDistanceM();
    const double finishRiseM = course.points().constLast().elevationM - course.elevationAt(lapM - 600.0);
    QVERIFY2(finishRiseM > 12.0, qPrintable(QString::number(finishRiseM)));
}

void TstRace::montRoyal_bothPassesMeetAtOneHeight()
{
    // The lap crosses its own road at 0.5 km and again at 11.06 km, 6 m
    // apart: two heights there drew one road floating over the other.
    const RaceCourse course = loadCourse(QStringLiteral("mont-royal"));
    const double gapM = std::abs(course.elevationAt(500.0) - course.elevationAt(11060.0));
    QVERIFY2(gapM < 0.5, qPrintable(QString::number(gapM)));
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    for (const double atM : {480.0, 500.0, 11060.0}) {
        const RaceCourse::Point point = course.pointAt(atM);
        const QPointF map((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0);
        const double underM = point.elevationM - course.surroundings()->heightAt(map);
        QVERIFY2(underM < 1.5, qPrintable(QStringLiteral("%1 m: road %2 m over the ground").arg(atM).arg(underM)));
    }
}

void TstRace::surroundings_groundStaysUnderTheRoadBehindTheStart()
{
    // The grid lines up on a level road running straight back from the
    // line; Mont Ventoux starts in Bedoin on a slope that buried it.
    for (const QString id : {QStringLiteral("mont-ventoux"), QStringLiteral("alpe-dhuez"), QStringLiteral("milan-sanremo")}) {
        const RaceCourse course = loadCourse(id);
        const RaceCourse::Point origin = course.points().constFirst();
        const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
        const RaceCourse::Point ahead = course.pointAt(30.0);
        const QPointF direction((ahead.longitude - origin.longitude) * lonScale, (ahead.latitude - origin.latitude) * 110540.0);
        const QPointF back = -direction / std::hypot(direction.x(), direction.y());
        double overM = -1e9;
        for (double behindM = 2.0; behindM <= RaceCourse::kRoadBehindStartM; behindM += 2.0)
            overM = std::max(overM, course.surroundings()->heightAt(back * behindM) - origin.elevationM);
        QVERIFY2(overM < 0.3, qPrintable(QStringLiteral("%1: ground %2 m over the road behind the start").arg(id).arg(overM)));
    }
}

void TstRace::surroundings_centralParksAvenuesArePavedAndEven()
{
    using Surroundings = RaceScenery::Surroundings;
    const RaceCourse course = loadCourse(QStringLiteral("central-park"));
    const Surroundings &land = *course.surroundings();
    int avenues = 0;
    for (const Surroundings::Landmark &mark : land.landmarks()) {
        if (mark.kind != QLatin1String("avenue"))
            continue;
        ++avenues;
        QVERIFY(mark.bearingDeg.has_value());
        const double bearing = qDegreesToRadians(*mark.bearingDeg);
        const QPointF along(std::sin(bearing), std::cos(bearing));
        constexpr double kEndM = Surroundings::kAvenueHalfLengthM - 5.0;
        const double startM = land.heightAt(mark.position - along * kEndM);
        const double endM = land.heightAt(mark.position + along * kEndM);
        for (int alongM = -80; alongM <= 80; alongM += 10) {
            const QPointF at = mark.position + along * alongM;
            const double evenM = startM + (endM - startM) * (0.5 + 0.5 * alongM / kEndM);
            QVERIFY2(std::abs(land.heightAt(at) - evenM) < 0.6, qPrintable(QStringLiteral("%1 m off at %2").arg(land.heightAt(at) - evenM).arg(alongM)));
            QCOMPARE(land.coverAt(at), RaceScenery::Cover::Town);
            QVERIFY(land.nearBuilding(at, 0.0));   // so no tree grows on it
        }
    }
    QCOMPARE(avenues, 8);
}

void TstRace::surroundings_longchampsHorsesRunOnLevelOpenTurf()
{
    using Surroundings = RaceScenery::Surroundings;
    const RaceCourse course = loadCourse(QStringLiteral("longchamp"));
    const Surroundings &land = *course.surroundings();
    const auto track = std::find_if(land.landmarks().cbegin(), land.landmarks().cend(),
                                    [](const Surroundings::Landmark &mark) { return mark.kind == QLatin1String("racetrack"); });
    QVERIFY(track != land.landmarks().cend());
    QVERIFY(track->bearingDeg.has_value());
    const double bearing = qDegreesToRadians(*track->bearingDeg);
    const QPointF along(std::sin(bearing), std::cos(bearing));
    const QPointF right(along.y(), -along.x());
    for (int alongM = -70; alongM <= 70; alongM += 10)
        for (const double rightM : {-Surroundings::kTrackBendM, Surroundings::kTrackBendM}) {
            const QPointF at = track->position + along * alongM + right * rightM;
            const QPointF back = track->alongAndRight(at);
            QVERIFY(std::abs(back.x() - alongM) < 0.01 && std::abs(back.y() - rightM) < 0.01);
            QVERIFY2(std::abs(land.heightAt(at) - land.heightAt(track->position)) < 0.45, qPrintable(QString::number(land.heightAt(at) - land.heightAt(track->position))));
            QVERIFY(land.nearBuilding(at, 0.0));   // so no tree grows on it
            QVERIFY(land.coverAt(at) == RaceScenery::Cover::Park || land.coverAt(at) == RaceScenery::Cover::Meadow);
        }
}

void TstRace::surroundings_longchampSeesTheEiffelTower()
{
    const RaceCourse course = loadCourse(QStringLiteral("longchamp"));
    const auto &landmarks = course.surroundings()->landmarks();
    const auto tower = std::find_if(landmarks.cbegin(), landmarks.cend(),
                                    [](const auto &landmark) { return landmark.kind == QLatin1String("eiffel"); });
    QVERIFY(tower != landmarks.cend());
    QCOMPARE(tower->heightM, 330.0);
    // About 4 km east of the start.
    QVERIFY(tower->position.x() > 3500.0 && tower->position.x() < 4500.0);
}

void TstRace::surroundings_mountainRoadsHaveRailsSignsAndChurches()
{
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    const RaceScenery::Surroundings *land = course.surroundings();
    int railed = 0;
    for (double distance = 0.0; distance < course.lapDistanceM(); distance += 20.0)
        for (const bool right : {false, true})
            railed += land->barrierAt(distance, right) != RaceScenery::Surroundings::Barrier::None ? 1 : 0;
    QVERIFY(railed > 20);
    QCOMPARE(land->barrierAt(-500.0, true), RaceScenery::Surroundings::Barrier::None);
    QCOMPARE(land->barrierAt(1e7, true), RaceScenery::Surroundings::Barrier::None);
    QStringList signs;
    int churches = 0;
    for (const auto &landmark : land->landmarks()) {
        if (landmark.kind == QLatin1String("placesign"))
            signs.append(landmark.text);
        churches += landmark.kind == QLatin1String("steeple") ? 1 : 0;
    }
    QVERIFY2(signs.contains(QStringLiteral("Huez")), qPrintable(signs.join(QLatin1String(", "))));
    QVERIFY(churches >= 1);
}

void TstRace::surroundings_buildingsTakeTheLocalLook()
{
    // Provence: terracotta roofs, and most small houses have a pitched one.
    const RaceCourse course = loadCourse(QStringLiteral("mont-ventoux"));
    int small = 0;
    int pitched = 0;
    int terracotta = 0;
    for (const auto &building : course.surroundings()->buildings()) {
        if (building.heightM > 12.0)
            continue;
        ++small;
        pitched += building.pitched ? 1 : 0;
        const int red = static_cast<int>((building.roofRgb >> 16) & 0xff);
        const int blue = static_cast<int>(building.roofRgb & 0xff);
        terracotta += red > blue + 60 ? 1 : 0;
    }
    QVERIFY(small > 100);
    QVERIFY(pitched > small * 3 / 4);
    QVERIFY(terracotta > small / 2);
}

void TstRace::surroundings_buildingsStayOffTheRoad_data()
{
    QTest::addColumn<QString>("id");
    for (const char *id : {"central-park", "longchamp", "alpe-dhuez", "mont-ventoux", "mont-royal", "milan-sanremo", "flanders", "lake-minnewanka", "cap-de-formentor"})
        QTest::newRow(id) << QString::fromLatin1(id);
}

// No wall stands on the road or its verge, even where the routed road and
// the mapped buildings disagree by a few metres (village streets).
void TstRace::surroundings_buildingsStayOffTheRoad()
{
    QFETCH(QString, id);
    const RaceCourse course = loadCourse(id);
    const RaceCourse::Point origin = course.points().constFirst();
    const double lonScale = 111320.0 * std::cos(qDegreesToRadians(origin.latitude));
    QVector<QPointF> route;
    for (const RaceCourse::Point &point : course.points())
        route.append(QPointF((point.longitude - origin.longitude) * lonScale, (point.latitude - origin.latitude) * 110540.0));
    for (const auto &building : course.surroundings()->buildings()) {
        for (qsizetype index = 0; index < building.footprint.size(); ++index) {
            const QPointF a = building.footprint.at(index);
            const QPointF b = building.footprint.at((index + 1) % building.footprint.size());
            for (int step = 0; step <= 4; ++step) {
                const QPointF wall = a + (b - a) * (step / 4.0);
                const double clearM = RaceScenery::distanceToRoute(route, wall);
                QVERIFY2(clearM > 5.5, qPrintable(QStringLiteral("wall %1 m from the road").arg(clearM)));
            }
        }
    }
}

// Out of the saddle below 65 rpm, back down above 70, and never stuck up
// there: no cadence, a sensor gone quiet, stopping or finishing all sit you down.
void TstRace::pose_youStandBelow65AndAlwaysSitAgain()
{
    using RacePose::youStanding;
    bool standing = false;
    standing = youStanding(standing, 90, 0.5, true, false, 0.06);
    QVERIFY(!standing);
    standing = youStanding(standing, 60, 0.5, true, false, 0.06);
    QVERIFY(standing);
    standing = youStanding(standing, 68, 0.5, true, false, 0.06);   // in between: stays up
    QVERIFY(standing);
    standing = youStanding(standing, 72, 0.5, true, false, 0.06);
    QVERIFY(!standing);
    standing = youStanding(standing, 68, 0.5, true, false, 0.06);   // in between: stays down
    QVERIFY(!standing);

    QVERIFY(!youStanding(true, 0, 0.5, true, false, 0.06));      // no cadence
    QVERIFY(!youStanding(true, 60, 6.0, true, false, 0.06));     // the sensor stopped sending
    QVERIFY(!youStanding(true, 60, 0.5, false, false, 0.06));    // stopped pedalling
    QVERIFY(!youStanding(true, 60, 0.5, true, true, 0.06));      // finished
    QVERIFY(!youStanding(false, 60, 0.5, true, false, 0.01));   // slow cadence on the flat: easing off
    QVERIFY(!youStanding(true, 60, 0.5, true, false, -0.05));   // downhill: coasting
    // On the flat with real power behind a slow cadence: pushing a big gear, out of the saddle.
    QVERIFY(youStanding(false, 60, 0.5, true, false, 0.0, 1.2));
    QVERIFY(!youStanding(false, 60, 0.5, true, false, 0.0, 0.5));
    QVERIFY(!youStanding(false, 60, 0.5, true, false, -0.07, 1.2));   // a fast descent: seated
}

void TstRace::pose_aShiftPushesTheLeverOnce()
{
    using namespace RacePose;
    QCOMPARE(shiftPushAt(-1.0), 0.0);
    QVERIFY(shiftPushAt(0.0) > 0.3);           // the first frame already shows it
    QVERIFY(shiftPushAt(0.016) > 0.5);
    QCOMPARE(shiftPushAt(0.12), 1.0);
    QVERIFY(shiftPushAt(0.3) > 0.0 && shiftPushAt(0.3) < 1.0);
    QCOMPARE(shiftPushAt(kShiftSec), 0.0);
}

void TstRace::shifts_theHandAnswersAtOnce()
{
    GearShifts shifts;
    QVERIFY(!shifts.calloutAt(GearShifts::Right, 5000));
    QVERIFY(!shifts.sinceMs(1, 5000));
    shifts.shift(1, 5000);   // harder: the right hand
    QVERIFY(shifts.pushesAt(5000)[GearShifts::Right] > 0.3);
    QCOMPARE(shifts.pushesAt(5000)[GearShifts::Left], 0.0);
    QVERIFY(shifts.calloutAt(GearShifts::Right, 5000));
    QVERIFY(!shifts.calloutAt(GearShifts::Left, 5000));

    // The other way: the other hand, and the first number leaves at once.
    shifts.shift(-1, 5100);
    QCOMPARE(shifts.lastHand(), GearShifts::Left);
    QVERIFY(shifts.pushesAt(5100)[GearShifts::Left] > 0.3);
    QVERIFY(shifts.pushesAt(5101)[GearShifts::Right] > 0.9);   // still letting go, not snapped back
    QVERIFY(shifts.calloutAt(GearShifts::Left, 5100)->leavingMs < 0.0);
    QCOMPARE(shifts.calloutAt(GearShifts::Right, 5150)->leavingMs, 50.0);
    QVERIFY(!shifts.calloutAt(GearShifts::Right, 5300));

    const qint64 goneMs = 5100 + GearShifts::kCalloutMs + GearShifts::kCalloutLeaveMs;
    QVERIFY(shifts.calloutAt(GearShifts::Left, goneMs - 1));
    QVERIFY(!shifts.calloutAt(GearShifts::Left, goneMs));
}

void TstRace::shifts_quickOnesFollowOn()
{
    GearShifts shifts;
    shifts.shift(1, 1000);
    double before = shifts.pushesAt(1149)[GearShifts::Right];
    double least = 1.0;
    for (qint64 atMs = 1150; atMs < 1500; ++atMs) {
        if (atMs == 1150 || atMs == 1300)
            shifts.shift(1, atMs);
        const double push = shifts.pushesAt(atMs)[GearShifts::Right];
        QVERIFY2(std::abs(push - before) < 0.05, qPrintable(QString::number(atMs)));   // no jump
        before = push;
        if (atMs < 1240)
            least = std::min(least, push);
        QVERIFY(shifts.calloutAt(GearShifts::Right, atMs)->leavingMs < 0.0);
    }
    QVERIFY(least < 0.6);   // each press is seen
    // One cloud all along, up from the last shift.
    QCOMPARE(shifts.calloutAt(GearShifts::Right, 1400)->ageMs, 400.0);
    QCOMPARE(shifts.calloutAt(GearShifts::Right, 1400)->sinceShiftMs, 100.0);
}

// On cobbles the bike rattles, the body soaks it up: the head bobs slowly.
void TstRace::pose_cobblesShakeTheBikeMoreThanTheHead()
{
    constexpr double kFrameSec = 1.0 / 60.0;
    double bikeTravelM = 0.0, shoulderTravelM = 0.0, headTravelM = 0.0, headLowM = 0.0, headHighM = 0.0;
    RacePose::CobbleJolt before = RacePose::cobbleJolt(0.0, 9.0, 0);
    for (int frame = 1; frame < 600; ++frame) {
        const RacePose::CobbleJolt jolt = RacePose::cobbleJolt(frame * kFrameSec, 9.0, 0);
        QVERIFY(jolt.backWheelM >= 0.0 && jolt.frontWheelM >= 0.0);   // no tyre in the road
        bikeTravelM += std::abs(jolt.frontWheelM - before.frontWheelM);
        shoulderTravelM += std::abs(jolt.shouldersM - before.shouldersM);
        headTravelM += std::abs(jolt.headM - before.headM);
        headLowM = std::min(headLowM, jolt.headM);
        headHighM = std::max(headHighM, jolt.headM);
        before = jolt;
    }
    QVERIFY2(headTravelM < 0.6 * bikeTravelM, qPrintable(QStringLiteral("%1 of %2").arg(headTravelM).arg(bikeTravelM)));
    QVERIFY(headTravelM < shoulderTravelM);
    QVERIFY(headHighM - headLowM > 0.01);   // but not frozen
    for (int frame = 0; frame < 600; ++frame) {
        const RacePose::CobbleJolt jolt = RacePose::cobbleJolt(frame * kFrameSec, 9.0, 0);
        QVERIFY(std::abs(jolt.headM - jolt.shouldersM) < 0.003);   // together with the shoulders
    }
    QCOMPARE(RacePose::cobbleJolt(3.0, 0.0, 0).headM, 0.0);
}

void TstRace::pose_theBodyMovesWithTheEffort()
{
    QCOMPARE(RacePose::effortFor(0.4), 0.0);
    QCOMPARE(RacePose::effortFor(1.3), 1.0);
    const RacePose::PedalSway easy = RacePose::pedalSway(1.0, 0.0);
    const RacePose::PedalSway hard = RacePose::pedalSway(1.0, 1.0);
    QVERIFY(easy.shouldersAcrossM > 0.0);
    QVERIFY(hard.shouldersAcrossM > 2.0 * easy.shouldersAcrossM);
    // The neck doesn't bend with every stroke: the head stays over the shoulders.
    QVERIFY(std::abs(hard.headAcrossM - hard.shouldersAcrossM) < 0.005);
    QCOMPARE(RacePose::pedalSway(-1.0, 1.0).shouldersAcrossM, -hard.shouldersAcrossM);
}

void TstRace::pose_tucksOnlyCoastingDownFast()
{
    using RacePose::tucking;
    QVERIFY(tucking(false, false, 15.0, -0.06, 0.0));
    QVERIFY(!tucking(false, false, 15.0, -0.06, 0.8));   // still pushing
    // Soft pedalling is pedalling too, and brings a tucked rider back up.
    QVERIFY(!tucking(false, true, 15.0, -0.06, 0.1));
    QVERIFY(!tucking(true, true, 15.0, -0.06, 0.1));
    QVERIFY(!tucking(false, false, 8.0, -0.06, 0.0));    // slow
    QVERIFY(!tucking(false, false, 15.0, 0.0, 0.0));     // flat
    // Once down it stays down over small changes, and not once the hill is over.
    QVERIFY(tucking(true, false, 11.5, -0.02, 0.35));
    QVERIFY(!tucking(true, false, 15.0, 0.0, 0.0));
}

void TstRace::pose_dropsTakeTurnsWithTheHoods()
{
    int inDrops = 0;
    for (int sec = 0; sec < 900; ++sec)
        inDrops += RacePose::inTheDrops(false, 11.0, 0.0, 1.0, sec, 3) ? 1 : 0;
    QCOMPARE(inDrops, 400);
    QVERIFY(!RacePose::inTheDrops(false, 11.0, 0.0, 0.5, 0.0, 0));   // easy: on the hoods
    QVERIFY(!RacePose::inTheDrops(false, 11.0, 0.06, 1.0, 0.0, 0));  // climbing
}

// The bottle leaves its cage and comes back to it with the hand there, and is up while the head is tipped back.
void TstRace::pose_drinkTakesTheBottleFromItsCage()
{
    using RacePose::drinkAt;
    QCOMPARE(drinkAt(0.0).toCage, 0.0);
    QCOMPARE(drinkAt(RacePose::kDrinkSec).toCage, 0.0);
    bool before = false;
    int changes = 0;
    for (double sec = 0.0; sec <= RacePose::kDrinkSec; sec += 0.01) {
        const RacePose::Drink drink = drinkAt(sec);
        if (drink.holding != before) {
            QVERIFY(drink.toCage > 0.99 && drink.toMouth < 0.01);
            before = drink.holding;
            ++changes;
        }
        if (drink.tipBack > 0.5)
            QVERIFY(drink.toMouth > 0.95);
    }
    QCOMPARE(changes, 2);
}

// An emote's arm leaves the bar and is back on it, without a jump on the way.
void TstRace::pose_armGoesUpAndComesBack()
{
    using namespace RacePose;
    for (const Gesture gesture : {Gesture::Fist, Gesture::Wave}) {
        const double lasts = gesture == Gesture::Wave ? kWaveSec : kFistSec;
        ArmUp before = armUpAt(gesture, 0.0);
        QVERIFY(before.raised < 1e-9);
        double most = 0.0;
        for (int frame = 1; frame * 0.01 <= lasts; ++frame) {
            const ArmUp now = armUpAt(gesture, frame * 0.01);
            QVERIFY(std::abs(now.raised - before.raised) < 0.06 && std::abs(now.pump - before.pump) < 0.12 && std::abs(now.swing - before.swing) < 0.12);
            most = std::max(most, now.raised);
            before = now;
        }
        QVERIFY(most > 0.99);
        QVERIFY(before.raised < 0.02);
        QCOMPARE(armUpAt(gesture, lasts + 1.0).raised, 0.0);
    }
}

// Bots used to turn the cranks once every 2.7 m, near 200 rpm at speed.
void TstRace::pose_botsPedalAtARealCadence()
{
    using RacePose::Effort;
    for (int index = 0; index < 60; ++index) {
        const int rpm = RacePose::botCadenceRpm(index, true, Effort::Seated);
        QVERIFY2(rpm >= 80 && rpm <= 95, qPrintable(QString::number(rpm)));
    }
    QCOMPARE(RacePose::botCadenceRpm(3, false, Effort::Sprinting), 0);
    QVERIFY(RacePose::botCadenceRpm(3, true, Effort::Climbing) < 75);
    QVERIFY(RacePose::botCadenceRpm(3, true, Effort::Sprinting) > 100);
}

// Like a real start: rows of five behind the line, you at the back of the grid.
void TstRace::start_ridersLineUpInRowsBehindTheLine()
{
    RaceSimulation race(loadCourse(QStringLiteral("mont-ventoux")), QStringLiteral("You"), 74, 9, 0.35);
    for (const RaceBot &bot : RaceBot::field({20, 2.2, 4.0}, 2026, 74))
        race.addBot(bot);
    QMap<double, int> perRow;
    for (const RaceSimulation::Rider &rider : race.riders()) {
        QVERIFY(rider.distanceM < 0.0);
        ++perRow[rider.distanceM];
    }
    QCOMPARE(perRow.size(), 5);
    for (auto row = perRow.cbegin(); row != perRow.cend(); ++row)
        QVERIFY(row.value() <= RaceSimulation::kGridAcross);
    QCOMPARE(race.you().distanceM, perRow.firstKey());   // the back row
    QCOMPARE(perRow.first(), 1);

    // Any slot can be yours; the bots fill the rest, one rider per slot.
    for (const int slot : {0, 7, 20}) {
        race.lineUp(slot);
        QCOMPARE(race.you().distanceM, RaceSimulation::gridDistanceM(slot));
        QMap<double, int> rows;
        for (const RaceSimulation::Rider &rider : race.riders())
            ++rows[rider.distanceM];
        int total = 0;
        for (auto row = rows.cbegin(); row != rows.cend(); ++row) {
            QVERIFY(row.value() <= RaceSimulation::kGridAcross);
            total += row.value();
        }
        QCOMPARE(total, 21);
        QCOMPARE(rows.size(), 5);
    }
}

// Trees come from the land cover; houses tell them where not to grow.
void TstRace::surroundings_treesKnowWhereTheHousesAre()
{
    const RaceCourse course = loadCourse(QStringLiteral("mont-ventoux"));
    const RaceScenery::Surroundings *land = course.surroundings();
    QVERIFY(land && !land->buildings().isEmpty());
    for (const auto &building : land->buildings().mid(0, 50))
        QVERIFY(land->nearBuilding(building.centre, 0.5));
    QVERIFY(!land->nearBuilding(QPointF(0.0, 0.0), 3.5));   // the start line, on the road
}

// Paris maps its street trees with species and height; they stand off the
// road, never on it.
void TstRace::surroundings_parisStreetTreesStandBesideTheRoad()
{
    const RaceCourse course = loadCourse(QStringLiteral("longchamp"));
    const RaceScenery::Surroundings *land = course.surroundings();
    QVERIFY(land);
    const auto &trees = land->mappedTrees();
    QVERIFY(trees.size() > 300);
    QVERIFY(std::any_of(trees.cbegin(), trees.cend(), [](const auto &tree) { return tree.plane; }));
    QVERIFY(std::any_of(trees.cbegin(), trees.cend(), [](const auto &tree) { return tree.heightM > 5.0; }));
    QVERIFY(land->nearMappedTree(trees.first().position, 0.5));
    QVERIFY(!land->nearMappedTree(QPointF(0.0, 0.0), 4.0));   // the start line, on the road
}

void TstRace::surroundings_buildingPiecesAreSoundShapes_data()
{
    QTest::addColumn<QString>("id");
    for (const char *id : {"mont-ventoux", "alpe-dhuez", "longchamp", "central-park", "mont-royal", "milan-sanremo", "flanders", "lake-minnewanka", "cap-de-formentor"})
        QTest::newRow(id) << QString::fromLatin1(id);
}

// The renderer draws convex anticlockwise pieces; a broken cut once left a
// corner 10^16 m away.
void TstRace::surroundings_buildingPiecesAreSoundShapes()
{
    QFETCH(QString, id);
    const RaceCourse course = loadCourse(id);
    for (const auto &building : course.surroundings()->buildings()) {
        const QVector<QPointF> &corners = building.footprint;
        for (qsizetype index = 0; index < corners.size(); ++index) {
            const QPointF a = corners.at(index);
            const QPointF b = corners.at((index + 1) % corners.size());
            const QPointF c = corners.at((index + 2) % corners.size());
            QVERIFY(std::hypot(b.x() - a.x(), b.y() - a.y()) < 400.0);
            // Corners are stored to 0.1 m, so allow a degree or so of right turn.
            const double lengths = std::hypot(b.x() - a.x(), b.y() - a.y()) * std::hypot(c.x() - b.x(), c.y() - b.y());
            const double turn = (b.x() - a.x()) * (c.y() - b.y()) - (b.y() - a.y()) * (c.x() - b.x());
            QVERIFY2(lengths < 1.0 || turn / lengths > -0.02,
                     qPrintable(QStringLiteral("%1: turns right, sine %2").arg(id).arg(turn / lengths)));
        }
    }
}

void TstRace::surroundings_courseWithoutSceneryStillLoads()
{
    const auto course = RaceCourse::fromJson(R"({"id":"t","laps":1,"points":[[0,45,6,100],[20,45.0002,6,101]]})");
    QVERIFY(course);
    QVERIFY(!course->surroundings());
    const auto broken = RaceCourse::fromJson(
        R"({"id":"t","laps":1,"points":[[0,45,6,100],[20,45.0002,6,101]],"scenery":{"terrain":{"cols":3}}})");
    QVERIFY(broken);
    QVERIFY(!broken->surroundings());
}

namespace {
constexpr double kBikeKg = 9.0;
constexpr double kCda = 0.35;   // a 75 kg rider's; each rider's follows their weight

double cdaOf(double riderKg)
{
    return RacePhysics::cdaForWeight(kCda, riderKg);
}

// You ride \a yourWatts 2 m behind a line of \a botCount bots (2 m apart: on the wheel);
// how many of 10 seeds still have a wheel within 10 m after five minutes.
int seedsHoldingTheWheel(double grade, double yourKg, double yourWatts, double botKg, double botWattsPerKg,
                         int botCount = 1)
{
    int held = 0;
    for (quint32 seed = 1; seed <= 10; ++seed) {
        RaceSimulation race(steadyRoad(grade), QStringLiteral("You"), yourKg, kBikeKg, kCda);
        for (int bot = 0; bot < botCount; ++bot)
            race.addBot(RaceBot(QStringLiteral("Bot"), botWattsPerKg, botKg, seed * 10 + static_cast<quint32>(bot)));
        QVector<double> gapsBehindM{2.0 * botCount};
        for (int bot = 0; bot < botCount; ++bot)
            gapsBehindM.append(2.0 * (botCount - 1 - bot));
        lineUp(race, yourWatts, gapsBehindM);
        const double startSec = race.elapsedSec();
        while (race.elapsedSec() < startSec + 300)
            race.step(0.04);
        double nearestM = 1e9;
        for (int index = 1; index < race.riders().size(); ++index)
            nearestM = std::min(nearestM, race.riders().at(index).distanceM - race.you().distanceM);
        held += nearestM < 10.0 ? 1 : 0;
    }
    return held;
}

double soloSpeedMps(double watts, double riderKg, double grade)
{
    double speed = 0.0;
    for (int tick = 0; tick < 20000; ++tick)
        speed = RacePhysics::stepSpeed(speed, watts, riderKg + kBikeKg, cdaOf(riderKg), grade, 0.0, 0.05);
    return speed;
}
}

// One wheel saves about 31 % of the power on the flat at 1.5 m, so about a
// fifth weaker holds on and a third weaker does not.
void TstRace::wheel_holdsUpToTheDraftSavingOnTheFlat()
{
    QCOMPARE(seedsHoldingTheWheel(0.0, 74, 2.4 * 74, 74, 3.0), 10);
    QCOMPARE(seedsHoldingTheWheel(0.0, 74, 2.0 * 74, 74, 3.0), 0);
}

// Nobody holds you back (Dec 6 ride: stuck behind a wheel in the sprint):
// on a wheel, a sprint takes you past it within a few seconds.
void TstRace::wheel_youSprintPastAtOnce()
{
    for (quint32 seed = 1; seed <= 5; ++seed) {
        RaceSimulation race(steadyRoad(0.0), QStringLiteral("You"), 74, kBikeKg, kCda);
        race.addBot(RaceBot(QStringLiteral("Bot"), 3.0, 74, seed));
        lineUp(race, 2.6 * 74, {2.0, 0.0});
        const double startSec = race.elapsedSec();
        while (race.elapsedSec() < startSec + 20)
            race.step(0.04);
        QVERIFY2(race.riders().at(1).distanceM - race.you().distanceM < 6.0, "kept the wheel");
        race.setYourPower(9.0 * 74);
        const double jumpSec = race.elapsedSec();
        while (race.elapsedSec() < jumpSec + 5)
            race.step(0.04);
        QVERIFY2(race.you().distanceM > race.riders().at(1).distanceM, qPrintable(QStringLiteral("seed %1: still behind").arg(seed)));
    }
}

void TstRace::bunch_holdsWeakerRidersThanOneWheelDoes()
{
    QCOMPARE(seedsHoldingTheWheel(0.0, 74, 2.2 * 74, 74, 3.0, 6), 10);
    QCOMPARE(seedsHoldingTheWheel(0.0, 74, 1.6 * 74, 74, 3.0, 6), 0);
}

// On the flat air drag sets the pace, so absolute watts count: a heavy rider at
// 2.2 W/kg (209 W) sits on a light rider at 3.0 W/kg (180 W). Uphill W/kg wins.
void TstRace::heavierRider_atLowerWattsPerKg_holdsTheFlatButNotTheClimb()
{
    QCOMPARE(seedsHoldingTheWheel(0.0, 95, 2.2 * 95, 60, 3.0), 10);
    QCOMPARE(seedsHoldingTheWheel(0.06, 95, 2.2 * 95, 60, 3.0), 0);
}

void TstRace::mixedWeights_holdingAWheelCostsWhatThePhysicsSays_data()
{
    QTest::addColumn<double>("yourKg");
    QTest::addColumn<double>("botKg");
    QTest::addColumn<double>("grade");
    QTest::newRow("light behind heavy, flat") << 55.0 << 90.0 << 0.0;
    QTest::newRow("heavy behind light, flat") << 90.0 << 55.0 << 0.0;
    QTest::newRow("same weight, flat") << 74.0 << 74.0 << 0.0;
    QTest::newRow("very heavy behind light, flat") << 105.0 << 58.0 << 0.0;
    QTest::newRow("light behind heavy, 3 %") << 55.0 << 90.0 << 0.03;
    QTest::newRow("heavy behind light, 3 %") << 90.0 << 55.0 << 0.03;
}

// Whatever the two riders weigh, 10 % over the watts the wheel's speed takes in
// its draft holds it, and 10 % under does not.
void TstRace::mixedWeights_holdingAWheelCostsWhatThePhysicsSays()
{
    QFETCH(double, yourKg);
    QFETCH(double, botKg);
    QFETCH(double, grade);
    constexpr double kBotWattsPerKg = 3.0;
    const double wheelMps = soloSpeedMps(kBotWattsPerKg * botKg, botKg, grade);
    const double neededW = RacePhysics::steadyPower(wheelMps, yourKg + kBikeKg, cdaOf(yourKg), grade,
                                                    RacePhysics::draftReduction({1.0}));
    const QString context = QStringLiteral("needs %1 W").arg(neededW, 0, 'f', 0);
    QVERIFY2(seedsHoldingTheWheel(grade, yourKg, 1.1 * neededW, botKg, kBotWattsPerKg) == 10, qPrintable(context));
    QVERIFY2(seedsHoldingTheWheel(grade, yourKg, 0.9 * neededW, botKg, kBotWattsPerKg) == 0, qPrintable(context));
}

namespace {
// Two straight flat kilometres.
RaceCourse flatRoad(const QByteArray &surfaces)
{
    QByteArray points;
    for (int metre = 0; metre <= 2000; metre += 20)
        points += (metre ? "," : "") + QByteArray("[") + QByteArray::number(metre) + ",50.8,"
            + QByteArray::number(3.5 + metre / 70000.0, 'f', 6) + ",20]";
    const auto course = RaceCourse::fromJson("{\"id\":\"flat\",\"name\":\"Flat\",\"place\":\"-\",\"attribution\":\"-\",\"loop\":false,\"laps\":1,\"surfaces\":" + surfaces
                                             + ",\"points\":[" + points + "]}");
    if (!course)
        qFatal("the test road doesn't load");
    return *course;
}
}

// Same watts, slower on the stones, by what the physics says; the next lap's
// stones are the same ones.
void TstRace::surface_cobblesAreSlowerOnEveryLap()
{
    const RaceCourse flanders = loadCourse(QStringLiteral("flanders"));
    QCOMPARE(flanders.surfaces().size(), 2);
    for (const RaceCourse::SurfaceStretch &stretch : flanders.surfaces()) {
        const double middleM = (stretch.fromM + stretch.toM) / 2.0;
        for (const double atM : {middleM, middleM + flanders.lapDistanceM()}) {
            QVERIFY(flanders.surfaceAt(atM) == RaceCourse::Surface::Cobbles);
            QCOMPARE(flanders.rollingResistanceAt(atM), RacePhysics::kCobblesCrr);
        }
        QVERIFY(flanders.surfaceAt(stretch.toM + 5.0) == RaceCourse::Surface::Asphalt);
    }
    QVERIFY(loadCourse(QStringLiteral("alpe-dhuez")).surfaces().isEmpty());

    auto speedAfterAMinute = [](const RaceCourse &course) {
        RaceSimulation race(course, QStringLiteral("You"), 75.0, kBikeKg, 0.32);
        race.setYourPower(200.0);
        for (int step = 0; step < 60 * 20; ++step)
            race.step(0.05);
        return race.you().speedMps;
    };
    const double asphaltMps = speedAfterAMinute(flatRoad("[]"));
    const double cobblesMps = speedAfterAMinute(flatRoad(R"([{"type":"cobbles","fromM":0,"toM":2000}])"));
    QVERIFY2(cobblesMps < asphaltMps - 0.3 && cobblesMps > asphaltMps - 1.5,
             qPrintable(QStringLiteral("%1 and %2 m/s").arg(cobblesMps).arg(asphaltMps)));
}

// The mountain stays whole over the road: high above it inside, down to it
// at the mouths, and nobody stands inside. The same on the way back.
void TstRace::tunnel_runsUnderTheMountain()
{
    const RaceCourse course = loadCourse(QStringLiteral("cap-de-formentor"));
    const RaceScenery::Surroundings *land = course.surroundings();
    QCOMPARE(land->tunnels().size(), 1);
    const RaceScenery::Surroundings::Tunnel &tunnel = land->tunnels().constFirst();
    const qsizetype middle = tunnel.line.size() / 2;
    QVERIFY(land->underMountain(tunnel.line.at(middle)));
    QVERIFY(land->unbenchedHeightAt(tunnel.line.at(middle)) > tunnel.levelM.at(middle) + 10.0);
    QVERIFY(land->heightAt(tunnel.line.at(middle)) < tunnel.levelM.at(middle) + 0.2);
    constexpr double kInsideM = 13800.0;
    QVERIFY(course.inTunnel(kInsideM));
    QVERIFY(!course.inTunnel(kInsideM - 200.0));
    QCOMPARE(course.crowdAt(kInsideM), 0.0);
    const RaceCourse upAndBack = course.endless(60000.0);
    QVERIFY(upAndBack.inTunnel(2.0 * course.lapDistanceM() - kInsideM));
    QVERIFY(!upAndBack.inTunnel(2.0 * course.lapDistanceM() - kInsideM + 200.0));
    QVERIFY(!loadCourse(QStringLiteral("alpe-dhuez")).inTunnel(5000.0));
}

void TstRace::surface_followsTheRoadUpAndBack()
{
    const RaceCourse upAndBack = flatRoad(R"([{"type":"cobbles","fromM":200,"toM":600}])").endless(8000.0);
    const double lengthM = 2000.0;
    for (const double atM : {400.0, 2.0 * lengthM - 400.0})
        QVERIFY2(upAndBack.surfaceAt(atM) == RaceCourse::Surface::Cobbles, qPrintable(QString::number(atM)));
    for (const double atM : {100.0, 1000.0, 2.0 * lengthM - 1000.0, 2.0 * lengthM - 100.0})
        QVERIFY2(upAndBack.surfaceAt(atM) == RaceCourse::Surface::Asphalt, qPrintable(QString::number(atM)));
}

void TstRace::roadWear_variesAlongEveryCourse_data()
{
    QTest::addColumn<QString>("id");
    for (const char *id : {"alpe-dhuez", "central-park", "flanders", "lake-minnewanka", "longchamp", "milan-sanremo", "mont-royal", "mont-ventoux", "cap-de-formentor"})
        QTest::newRow(id) << QString::fromLatin1(id);
}

void TstRace::roadWear_variesAlongEveryCourse()
{
    QFETCH(QString, id);
    using Wear = RaceCourse::Wear;
    const RaceCourse course = loadCourse(id);
    const QVector<RaceCourse::RoadSection> &sections = course.roadSections();
    QCOMPARE(sections.constFirst().fromM, 0.0);
    QCOMPARE(sections.constLast().toM, course.lapDistanceM());
    QMap<Wear, double> lengthM;
    for (qsizetype index = 0; index < sections.size(); ++index) {
        const RaceCourse::RoadSection &section = sections.at(index);
        const double lengthHereM = section.toM - section.fromM;
        QVERIFY(lengthHereM > (course.surfaces().isEmpty() ? 149.0 : 0.0) && lengthHereM <= (course.surfaces().isEmpty() ? 1151.0 : 1451.0));
        for (const RaceCourse::SurfaceStretch &cobbles : course.surfaces())   // no joint just before or after cobbles
            QVERIFY2(section.fromM < cobbles.fromM - 139.0 || section.fromM > cobbles.toM + 139.0
                         || (section.fromM > cobbles.fromM && section.fromM < cobbles.toM), qPrintable(QString::number(section.fromM)));
        if (index > 0)
            QCOMPARE(section.fromM, sections.at(index - 1).toM);
        lengthM[section.wear] += section.toM - section.fromM;
        const double middleM = (section.fromM + section.toM) / 2.0;
        QVERIFY(course.roadSectionAt(middleM).sameAs(section));
        if (course.isLoop())
            QVERIFY(course.roadSectionAt(middleM + course.lapDistanceM()).sameAs(section));
    }
    const double lapM = course.lapDistanceM();
    qInfo().noquote() << QStringLiteral("%1: %2 % new, %3 % good, %4 % old, %5 repairs").arg(id)
                             .arg(100.0 * lengthM.value(Wear::New) / lapM, 0, 'f', 0).arg(100.0 * lengthM.value(Wear::Good) / lapM, 0, 'f', 0)
                             .arg(100.0 * lengthM.value(Wear::Old) / lapM, 0, 'f', 0).arg(course.roadRepairs().size());
    QVERIFY(lengthM.value(Wear::New) > 0.1 * lapM);
    QVERIFY(lengthM.value(Wear::Old) > 0.1 * lapM);
    QVERIFY(lengthM.value(Wear::Good) > 0.35 * lapM);
    if (course.isLoop())   // no joint at the start line
        QVERIFY(sections.constFirst().sameAs(sections.constLast()));
    for (const RaceCourse::RoadRepair &repair : course.roadRepairs()) {
        QVERIFY(course.roadSectionAt(repair.fromM).wear != Wear::New);
        for (const double atM : {repair.fromM, repair.toM})
            QVERIFY(course.surfaceAt(atM) == RaceCourse::Surface::Asphalt);
    }
}

void TstRace::roadWear_isTheSameRoadBackDown()
{
    const RaceCourse up = loadCourse(QStringLiteral("alpe-dhuez"));
    const RaceCourse upAndBack = up.endless(100000.0);
    const double outM = up.lapDistanceM();
    for (double atM = 5.0; atM < outM; atM += 100.0)
        QVERIFY2(upAndBack.roadSectionAt(2.0 * outM - atM).sameAs(up.roadSectionAt(atM)), qPrintable(QString::number(atM)));
    QCOMPARE(upAndBack.roadRepairs().size(), 2 * up.roadRepairs().size());
    const RaceCourse::RoadRepair &first = upAndBack.roadRepairs().constFirst();
    const RaceCourse::RoadRepair &last = upAndBack.roadRepairs().constLast();
    QCOMPARE(last.fromM, 2.0 * outM - first.toM);
    QCOMPARE(last.leftM, -first.rightM);
}

void TstRace::cda_followsWeight()
{
    using RacePhysics::cdaForWeight;
    QCOMPARE(cdaForWeight(0.35, 75.0), 0.35);
    QVERIFY(std::abs(cdaForWeight(0.35, 55.0) - 0.31) < 0.01);
    QVERIFY(std::abs(cdaForWeight(0.35, 90.0) - 0.38) < 0.01);
    for (double kg = 41.0; kg < 150.0; kg += 1.0)
        QVERIFY(cdaForWeight(0.35, kg) > cdaForWeight(0.35, kg - 1.0));
    QCOMPARE(cdaForWeight(0.35, 10.0), cdaForWeight(0.35, 40.0));   // nonsense weights are held to a range
    QCOMPARE(cdaForWeight(0.35, 400.0), cdaForWeight(0.35, 150.0));

    // At one weight a small rider pushes less air than a tall one.
    using RacePhysics::cdaForHeight;
    QCOMPARE(cdaForHeight(0.35, 0.0), 0.35);   // not known
    QCOMPARE(cdaForHeight(0.35, 175.0), 0.35);
    const double shortRider = cdaForWeight(cdaForHeight(0.35, 150.0), 80.0), tallRider = cdaForWeight(cdaForHeight(0.35, 200.0), 80.0);
    QVERIFY2(std::abs(shortRider / tallRider - 0.81) < 0.01, qPrintable(QString::number(shortRider / tallRider)));
}

void TstRace::riderShape_followsHeightAndWeight()
{
    const RiderShape usual = RiderShape::of(false, 0.0, 0.0);
    QCOMPARE(usual.size, 1.0);
    QCOMPARE(usual.girth, 1.0);
    QVERIFY(RiderShape::of(true, 0.0, 0.0).size < 1.0);
    const RiderShape small = RiderShape::of(false, 150.0, 80.0), tall = RiderShape::of(false, 200.0, 80.0);
    QVERIFY(small.size < usual.size && usual.size < tall.size);
    QVERIFY(small.girth > usual.girth && usual.girth > tall.girth);
    for (const RiderShape &shape : {small, tall, RiderShape::of(true, 90.0, 300.0), RiderShape::of(false, 250.0, 20.0)}) {
        QVERIFY(shape.size >= RiderShape::kMinSize && shape.size <= RiderShape::kMaxSize);
        QVERIFY(shape.girth >= RiderShape::kMinGirth && shape.girth <= RiderShape::kMaxGirth);
        const RiderShape seen = RiderShape::fromWire(shape.toWire());   // by a friend
        QCOMPARE(seen.woman, shape.woman);
        QVERIFY(std::abs(seen.size - shape.size) < 0.03 && std::abs(seen.girth - shape.girth) < 0.05);
    }
    for (const char *wire : {"", "w", "x11", "m", "mab", "m99"}) {   // an older app, or nonsense
        const RiderShape seen = RiderShape::fromWire(QLatin1String(wire));
        QVERIFY(seen.size <= RiderShape::kMaxSize && seen.girth <= RiderShape::kMaxGirth);
    }
    RiderShape bareheaded;
    bareheaded.helmet = false;
    QVERIFY(!RiderShape::fromWire(bareheaded.toWire()).helmet);
    QVERIFY(RiderShape::fromWire(QStringLiteral("m32")).helmet);   // an app from before the pick
    // Bots come in all sizes, each the same every time.
    QSet<QString> shapes;
    const QVector<RaceBot> field = RaceBot::field({RaceBot::kMaxBots, 1.0, 3.0}, 4);
    for (const RaceBot &bot : field) {
        QCOMPARE(bot.shape().toWire(), RaceBot(bot.name(), 2.0, 90.0, 7).shape().toWire());
        shapes.insert(bot.shape().toWire());
    }
    QVERIFY2(shapes.size() >= 10, qPrintable(QString::number(shapes.size())));
}

// The case a shared CdA got wrong: 55 kg at 3.0 W/kg (165 W) on the wheel of
// 90 kg at 3.0 W/kg (270 W). The light rider pushes less air and holds on.
void TstRace::lightRider_atTheSameWattsPerKg_holdsAHeavyWheelOnTheFlat()
{
    QCOMPARE(seedsHoldingTheWheel(0.0, 55, 3.0 * 55, 90, 3.0), 10);
}

void TstRace::mixedWeights_nobodyIsGivenMoreThanTheirWatts()
{
    for (const double grade : {0.0, 0.04}) {
        RaceSimulation race(steadyRoad(grade), QStringLiteral("You"), 58, kBikeKg, kCda);
        quint32 seed = 1;
        for (const double botKg : {52.0, 64.0, 75.0, 88.0, 101.0, 115.0})
            race.addBot(RaceBot(QStringLiteral("Bot"), 3.0, botKg, seed++));
        race.setYourPower(2.8 * 58);
        while (race.elapsedSec() < 300) {
            const double before = race.you().speedMps;
            race.step(0.04);
            const RaceSimulation::Rider &you = race.you();
            const double worth = RacePhysics::powerForStep(before, you.speedMps, you.massKg, you.cda, grade,
                                                           you.draftReduction, 0.04);
            QVERIFY2(before < 0.5 || worth <= 2.8 * 58 + 0.1, qPrintable(QString::number(worth)));
        }
    }
}

void TstRace::gears_easyEndHasManySmallSteps()
{
    using namespace VirtualGear;
    int upToLevel20 = 0;
    for (int gear = 1; gear <= Count; ++gear) {
        if (gear > 1)
            QVERIFY2(resistanceLevel(gear) > resistanceLevel(gear - 1), qPrintable(QString::number(gear)));
        upToLevel20 += resistanceLevel(gear) <= 20 ? 1 : 0;
    }
    QVERIFY2(upToLevel20 >= 10, qPrintable(QString::number(upToLevel20)));
    QCOMPARE(resistanceLevel(1), 2);
    QCOMPARE(resistanceLevel(Count), 95);
}

void TstRace::gears_climbingMakesTheSameGearHarder()
{
    using namespace VirtualGear;
    QCOMPARE(gradeFactor(0.0, 83), 1.0);
    const double climb = gradeFactor(4.0, 83);   // an 8 % road at 50 % difficulty
    QVERIFY2(climb > 2.2 && climb < 3.2, qPrintable(QString::number(climb)));
    QVERIFY(gradeFactor(-2.0, 83) < 1.0);
    QVERIFY(resistanceLevel(10, climb) > 2 * resistanceLevel(10));
    QVERIFY(targetWatts(10, 85, 280, climb) > targetWatts(10, 85, 280));
    // Shifting down brings it back.
    QVERIFY(resistanceLevel(4, climb) < resistanceLevel(10));
}

void TstRace::climbs_areFoundOncePerLapAndNamed()
{
    const RaceCourse montRoyal = loadCourse(QStringLiteral("mont-royal"));
    QStringList firstLap;
    for (const RaceCourse::NamedClimb &climb : montRoyal.climbs())
        if (climb.lap == 1)
            firstLap.append(climb.name);
    QCOMPARE(firstLap, (QStringList{QStringLiteral("Camillien-Houde"), QStringLiteral("Côte de la Polytechnique"),
                                    QStringLiteral("Côte Pagnuelo")}));
    QCOMPARE(montRoyal.climbs().size(), 3 * montRoyal.laps());
    const RaceCourse::NamedClimb &third = montRoyal.climbs().at(6);
    QCOMPARE(third.lap, 3);
    // The same key every lap, and it names the stretch of road: moving the
    // foot or the top makes a new key, so an old best cannot match.
    QCOMPARE(third.key, montRoyal.climbs().at(0).key);
    QCOMPARE(third.key, QStringLiteral("Camillien-Houde@400-2200"));
    QVERIFY(qAbs(third.startM - montRoyal.climbs().at(0).startM - 2 * montRoyal.lapDistanceM()) < 0.01);

    const RaceCourse alpe = loadCourse(QStringLiteral("alpe-dhuez"));
    QCOMPARE(alpe.climbs().size(), 1);
    QCOMPARE(alpe.climbs().constFirst().name, QStringLiteral("Alpe d'Huez"));
    QVERIFY(alpe.climbs().constFirst().lengthM > 10000.0);
}

void TstRace::ghost_replaysARideAndGivesTheGap()
{
    // 10 m/s from the line, finishing 1000 m at 100 s.
    QVector<float> track;
    for (int second = 0; second <= 99; ++second)
        track.append(static_cast<float>(second * 10.0));
    const RaceGhost ghost(track, 100.0, 1000.0);
    QVERIFY(ghost.isValid());
    QCOMPARE(ghost.distanceAt(0.0), 0.0);
    QVERIFY(qAbs(ghost.distanceAt(12.5) - 125.0) < 1e-6);
    QVERIFY(qAbs(ghost.distanceAt(99.5) - 995.0) < 1e-6);
    QCOMPARE(ghost.distanceAt(150.0), 1000.0);
    QVERIFY(qAbs(*ghost.timeAt(125.0) - 12.5) < 1e-6);
    QVERIFY(qAbs(*ghost.timeAt(995.0) - 99.5) < 1e-6);
    QCOMPARE(*ghost.timeAt(1000.0), 100.0);
    QVERIFY(!ghost.timeAt(-5.0));
}

void TstRace::records_keepOnlyTheBestAndSurviveAReload()
{
    QTemporaryDir directory;
    CourseRecords::setDirectoryForTesting(directory.path());
    CourseRecords records = CourseRecords::load(QStringLiteral("mont-royal"));
    QVERIFY(!records.hasRides());
    const QDateTime when(QDate(2026, 12, 3), QTime(18, 0));
    QVERIFY(records.offerRide({3600.0, when, 13600.0, {0.0f, 5.0f, 11.0f}}));
    QVERIFY(!records.offerRide({3700.0, when, 13600.0, {0.0f}}));
    QVERIFY(records.offerClimb(QStringLiteral("Camillien-Houde"), {300.0, when, 1680.0, {0.0f, 4.0f}}));
    QVERIFY(!records.offerClimb(QStringLiteral("Camillien-Houde"), {310.0, when, 1680.0, {0.0f}}));
    QVERIFY(records.offerClimb(QStringLiteral("Camillien-Houde"), {290.0, when, 1680.0, {0.0f, 5.0f, 9.5f}}));
    QVERIFY(records.save());

    const CourseRecords reloaded = CourseRecords::load(QStringLiteral("mont-royal"));
    QVERIFY(reloaded.bestOn(13600.0));
    QCOMPARE(reloaded.bestOn(13600.0)->seconds, 3600.0);
    QCOMPARE(reloaded.bestOn(13600.0)->track, (QVector<float>{0.0f, 5.0f, 11.0f}));
    QCOMPARE(reloaded.bestOn(13600.0)->date, when);
    QCOMPARE(reloaded.climb(QStringLiteral("Camillien-Houde"))->seconds, 290.0);
    QCOMPARE(reloaded.climb(QStringLiteral("Camillien-Houde"))->track, (QVector<float>{0.0f, 5.0f, 9.5f}));
    QVERIFY(reloaded.climbOn(QStringLiteral("Camillien-Houde"), 1680.0));
    QVERIFY(!reloaded.climbOn(QStringLiteral("Camillien-Houde"), 1720.0));
    // A ride on an older version of the road is no ghost for the new one.
    QVERIFY(reloaded.bestOn(13600.0));
    QVERIFY(!reloaded.bestOn(13700.0));
    CourseRecords::setDirectoryForTesting(QString());
}

void TstRace::records_keepABestForEachNumberOfLaps()
{
    QTemporaryDir directory;
    CourseRecords::setDirectoryForTesting(directory.path());
    const QDateTime when(QDate(2026, 12, 10), QTime(18, 0));
    // An older file: one best, no laps, its track ending after two 5 km laps.
    {
        QFile file(directory.filePath(QStringLiteral("loop.json")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(R"({"version":1,"best":{"seconds":1800,"date":"2026-12-01T10:00:00","lapDistanceM":5000,"track":[0,5000,10000]}})");
    }
    CourseRecords records = CourseRecords::load(QStringLiteral("loop"));
    QVERIFY(records.bestOn(5000.0, 2));
    QVERIFY(!records.bestOn(5000.0, 3));
    // Three laps is its own best, slower or not; two laps keeps its own.
    QVERIFY(records.offerRide({2700.0, when, 5000.0, {0.0f}, 3}));
    QVERIFY(!records.offerRide({1900.0, when, 5000.0, {0.0f}, 2}));
    QVERIFY(records.save());
    CourseRecords reloaded = CourseRecords::load(QStringLiteral("loop"));
    QCOMPARE(reloaded.bestOn(5000.0, 2)->seconds, 1800.0);
    QCOMPARE(reloaded.bestOn(5000.0, 3)->seconds, 2700.0);

    // Time trials have their own bests.
    QVERIFY(!records.bestTimeTrialOn(5000.0, 2));
    QVERIFY(records.offerTimeTrial({1950.0, when, 5000.0, {0.0f, 2.5f}, 2}));
    QVERIFY(!records.offerTimeTrial({1960.0, when, 5000.0, {0.0f}, 2}));
    QVERIFY(records.save());
    reloaded = CourseRecords::load(records.courseId());
    QCOMPARE(reloaded.bestOn(5000.0, 2)->seconds, 1800.0);
    QCOMPARE(reloaded.bestTimeTrialOn(5000.0, 2)->seconds, 1950.0);
    QCOMPARE(reloaded.bestTimeTrialOn(5000.0, 2)->track, (QVector<float>{0.0f, 2.5f}));
    CourseRecords::setDirectoryForTesting(QString());
}

void TstRace::loopCourse_withLapsSetsItsLength()
{
    const RaceCourse course = loadCourse(QStringLiteral("central-park"));
    QVERIFY(course.isLoop());
    const RaceCourse five = course.withLaps(5);
    QCOMPARE(five.laps(), 5);
    QCOMPARE(five.totalDistanceM(), 5 * course.lapDistanceM());
    QCOMPARE(five.id(), course.id());
    QCOMPARE(course.withLaps(0).laps(), 1);
    const RaceCourse alpe = loadCourse(QStringLiteral("alpe-dhuez"));
    QCOMPARE(alpe.withLaps(4).laps(), 1);
}

void TstRace::race_recordsYourTrackAndClimbTimes()
{
    const RaceCourse course = loadCourse(QStringLiteral("alpe-dhuez"));
    const RaceCourse::NamedClimb &alpe = course.climbs().constFirst();
    RaceSimulation race(course, QStringLiteral("You"), 72.0, 8.0, 0.30);
    race.setYourPower(300.0);
    while (!race.youFinished() && race.elapsedSec() < 4 * 3600.0)
        race.step(0.25);
    QVERIFY(race.youFinished());
    const double finish = *race.you().finishTimeSec;
    QCOMPARE(race.yourTrack().size(), static_cast<qsizetype>(std::floor(finish)) + 1);
    QVERIFY(race.yourTrack().constLast() <= course.totalDistanceM());
    QCOMPARE(race.climbEfforts().size(), 1);
    const RaceSimulation::ClimbEffort effort = race.climbEfforts().constFirst();
    QVERIFY2(effort.seconds > 0.5 * finish && effort.seconds < finish, qPrintable(QString::number(effort.seconds)));
    QCOMPARE(effort.track.size(), static_cast<qsizetype>(effort.seconds) + 1);
    QCOMPARE(effort.track.constFirst(), 0.0f);
    QVERIFY(std::is_sorted(effort.track.cbegin(), effort.track.cend()));
    QVERIFY(alpe.lengthM - effort.track.constLast() < 10.0);

    // The same ride again: level with the climb's ghost all the way up, and
    // with the best ride; the ghost only comes out at the foot.
    RaceSimulation again(course, QStringLiteral("You"), 72.0, 8.0, 0.30);
    again.setBestRide(RaceGhost(race.yourTrack(), finish, course.totalDistanceM()));
    again.setClimbGhost(alpe.key, RaceGhost(effort.track, effort.seconds, alpe.lengthM));
    again.setTimeTrial(true);
    again.setYourPower(300.0);
    for (int step = 0; step < 4 * 60; ++step)
        again.step(0.25);
    QVERIFY(again.you().distanceM < alpe.startM);
    QVERIFY(!again.ghostDistanceM());
    QVERIFY(qAbs(*again.bestRideGapSec()) < 0.5);
    // The ride's own ghost is out from the start, in a time trial only.
    QVERIFY(qAbs(*again.rideGhostDistanceM() - again.you().distanceM) < 3.0);
    again.setTimeTrial(false);
    QVERIFY(!again.rideGhostDistanceM());
    QVERIFY(again.bestRideGapSec());
    again.setTimeTrial(true);
    for (int step = 0; step < 4 * 600; ++step)
        again.step(0.25);
    QVERIFY(again.onClimb());
    QVERIFY(again.climbGhostGapSec());
    QVERIFY2(qAbs(*again.climbGhostGapSec()) < 0.5, qPrintable(QString::number(*again.climbGhostGapSec())));
    QVERIFY(qAbs(*again.ghostDistanceM() - again.you().distanceM) < 3.0);
    // Harder than the ghost: ahead of it.
    again.setYourPower(400.0);
    for (int step = 0; step < 4 * 300; ++step)
        again.step(0.25);
    QVERIFY(*again.climbGhostGapSec() < -5.0);
    QVERIFY(*again.bestRideGapSec() < -5.0);
    QVERIFY(again.you().distanceM - *again.rideGhostDistanceM() > 10.0);
    // Slower than the ghost: it finishes and leaves the road.
    again.setYourPower(100.0);
    while (again.elapsedSec() < finish + 1.0)
        again.step(0.25);
    QVERIFY(!again.youFinished());
    QVERIFY(!again.rideGhostDistanceM());
}

QTEST_GUILESS_MAIN(TstRace)
#include "tst_race.moc"

// A boat's pace is the pace the rower's Concept2 shows for the same watts
// (P = 2.80 v^3): 2:00 /500m at about 203 W.
void TstRace::rowing_paceMatchesAConcept2Monitor()
{
    QVERIFY(std::abs(RowingPhysics::paceSecPer500(RowingPhysics::steadySpeed(202.5)) - 120.0) < 0.5);
    QCOMPARE(RowingPhysics::paceSecPer500(0.0), 0.0);
    double speed = 0.0;
    for (int tick = 0; tick < 3000; ++tick)
        speed = RowingPhysics::stepSpeed(speed, 202.5, 75.0 + RowingPhysics::kSingleScullKg, 0.1);
    QVERIFY2(std::abs(speed - RowingPhysics::steadySpeed(202.5)) < 0.01, qPrintable(QString::number(speed)));
    // The watts behind a step give that step back.
    const double next = RowingPhysics::stepSpeed(3.0, 300.0, 89.0, 0.5);
    QVERIFY(std::abs(RowingPhysics::powerForStep(3.0, next, 89.0, 0.5) - 300.0) < 1.0);
    // Without power the boat glides on, slowing.
    const double gliding = RowingPhysics::stepSpeed(4.0, 0.0, 89.0, 1.0);
    QVERIFY(gliding > 3.0 && gliding < 4.0);
}

// The Olympic Basin: a 2 km rowing course, all on the water, at one level,
// with room for every lane between its banks.
void TstRace::rowing_basinIsFlatWaterWideEnoughForTheLanes()
{
    const RaceCourse basin = loadCourse(QStringLiteral("montreal-olympic-basin"));
    QCOMPARE(basin.sport(), RaceCourse::Sport::Rowing);
    QVERIFY(basin.onWater());
    QVERIFY(!basin.isLoop());
    QVERIFY(std::abs(basin.totalDistanceM() - 2000.0) < 10.0);
    QVERIFY(loadCourse(QStringLiteral("mont-royal")).sport() == RaceCourse::Sport::Cycling);
    const RaceScenery::Surroundings *land = basin.surroundings();
    QVERIFY(land);
    const double level = basin.points().constFirst().elevationM;
    const double outerLaneM = (RaceSimulation::kMaxLanes / 2) * RaceSimulation::kLaneWidthM + RaceSimulation::kLaneWidthM / 2.0;
    // The scenery's map: metres east and north of the first point.
    const RaceCourse::Point &origin = basin.points().constFirst();
    auto toMap = [&origin](const RaceCourse::Point &point) {
        return QPointF((point.longitude - origin.longitude) * 111320.0 * std::cos(qDegreesToRadians(origin.latitude)),
                       (point.latitude - origin.latitude) * 110540.0);
    };
    const QPointF along = toMap(basin.points().constLast()) / std::hypot(toMap(basin.points().constLast()).x(), toMap(basin.points().constLast()).y());
    const QPointF right(along.y(), -along.x());
    for (const RaceCourse::Point &point : basin.points()) {
        QCOMPARE(point.elevationM, level);
        for (const double lateral : {-outerLaneM, 0.0, outerLaneM}) {
            const QPointF probe = toMap(point) + right * lateral;
            QVERIFY2(land->coverAt(probe) == RaceScenery::Cover::Water,
                     qPrintable(QStringLiteral("dry at %1 m, %2 m across").arg(point.distanceM).arg(lateral)));
            // The outer boats' water is the course's level (its edge may meet the bank's slope).
            const double outerBoatM = outerLaneM - RaceSimulation::kLaneWidthM / 2.0;
            const QPointF boat = toMap(point) + right * std::clamp(lateral, -outerBoatM, outerBoatM);
            QVERIFY2(std::abs(land->heightAt(boat) - level) < 0.2, qPrintable(QStringLiteral("%1 m at %2, %3 across").arg(land->heightAt(boat)).arg(point.distanceM).arg(lateral)));
        }
    }
}

// On water each boat rows its own lane from the line: nobody shelters
// anybody, nobody steers, and equal boats at equal watts finish together.
void TstRace::rowing_boatsKeepTheirLanesWithNoDraft()
{
    RaceSimulation race(loadCourse(QStringLiteral("montreal-olympic-basin")), QStringLiteral("You"), 75.0, 8.0, 0.3);
    for (int bot = 0; bot < RaceSimulation::maxBots(race.course()); ++bot)
        race.addBot(RaceBot(QStringLiteral("Bot %1").arg(bot), 3.0, 75.0, static_cast<quint32>(bot)));
    QCOMPARE(race.riders().size(), RaceSimulation::kMaxLanes);
    QVector<double> lanes;
    for (const RaceSimulation::Rider &boat : race.riders()) {
        QCOMPARE(boat.distanceM, 0.0);
        QVERIFY(!lanes.contains(boat.lateralM));
        lanes.append(boat.lateralM);
    }
    QCOMPARE(race.you().lateralM, 0.0);
    QCOMPARE(race.you().massKg, 75.0 + RowingPhysics::kSingleScullKg);
    race.setYourPower(225.0);
    for (int tick = 0; tick < 1200; ++tick) {
        race.step(0.25);
        for (int index = 0; index < race.riders().size(); ++index) {
            const RaceSimulation::Rider &boat = race.riders().at(index);
            QCOMPARE(boat.draftReduction, 0.0);
            QCOMPARE(boat.lateralM, lanes.at(index));
        }
    }
    // 300 s at 225 W: about 2:00 /500m from a standing start, well short of 2 km.
    QVERIFY2(race.you().distanceM > 1150.0 && race.you().distanceM < 1300.0, qPrintable(QString::number(race.you().distanceM)));
}
