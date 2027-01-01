#include "courserecords.h"
#include "account_scope.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <cmath>

namespace {
QString s_directoryOverride;
constexpr double kSameRoadM = 5.0;

QVector<float> readTrack(const QJsonValue &value)
{
    const QJsonArray array = value.toArray();
    QVector<float> track;
    track.reserve(array.size());
    for (const auto &distance : array)
        track.append(static_cast<float>(distance.toDouble()));
    return track;
}

QJsonArray writeTrack(const QVector<float> &track)
{
    QJsonArray array;
    for (const float distance : track)
        array.append(std::round(static_cast<double>(distance) * 10.0) / 10.0);
    return array;
}

// An older record kept no laps: its track's end says how far it went.
int lapsOf(const CourseRecords::Ride &ride)
{
    if (ride.laps > 0)
        return ride.laps;
    if (ride.track.isEmpty() || ride.lapDistanceM <= 0.0)
        return 1;
    return std::max(1, static_cast<int>(std::lround(static_cast<double>(ride.track.constLast()) / ride.lapDistanceM)));
}

CourseRecords::Ride readRide(const QJsonObject &object)
{
    CourseRecords::Ride ride;
    ride.seconds = object.value(QStringLiteral("seconds")).toDouble();
    ride.date = QDateTime::fromString(object.value(QStringLiteral("date")).toString(), Qt::ISODate);
    ride.lapDistanceM = object.value(QStringLiteral("lapDistanceM")).toDouble();
    ride.track = readTrack(object.value(QStringLiteral("track")));
    ride.laps = lapsOf({ride.seconds, ride.date, ride.lapDistanceM, ride.track, object.value(QStringLiteral("laps")).toInt()});
    return ride;
}

QHash<int, CourseRecords::Ride> readRides(const QJsonArray &array)
{
    QHash<int, CourseRecords::Ride> rides;
    for (const auto &value : array)
        if (const CourseRecords::Ride ride = readRide(value.toObject()); ride.seconds > 0.0)
            rides.insert(ride.laps, ride);
    return rides;
}

QJsonArray writeRides(const QHash<int, CourseRecords::Ride> &rides)
{
    QJsonArray array;
    for (const CourseRecords::Ride &ride : rides)
        array.append(QJsonObject{
            {QStringLiteral("seconds"), ride.seconds},
            {QStringLiteral("date"), ride.date.toString(Qt::ISODate)},
            {QStringLiteral("lapDistanceM"), ride.lapDistanceM},
            {QStringLiteral("laps"), ride.laps},
            {QStringLiteral("track"), writeTrack(ride.track)},
        });
    return array;
}

std::optional<CourseRecords::Ride> bestIn(const QHash<int, CourseRecords::Ride> &rides, double lapDistanceM, int laps)
{
    const auto found = rides.constFind(laps);
    if (found == rides.constEnd() || std::abs(found->lapDistanceM - lapDistanceM) > kSameRoadM)
        return std::nullopt;
    return *found;
}

bool offerTo(QHash<int, CourseRecords::Ride> &rides, const CourseRecords::Ride &ride)
{
    if (ride.seconds <= 0.0)
        return false;
    CourseRecords::Ride kept = ride;
    kept.laps = lapsOf(ride);
    if (const auto current = bestIn(rides, kept.lapDistanceM, kept.laps); current && current->seconds <= kept.seconds)
        return false;
    // A ride on a new version of the road: the old one's bests are gone.
    rides.removeIf([&kept](const QHash<int, CourseRecords::Ride>::iterator &it) {
        return std::abs(it->lapDistanceM - kept.lapDistanceM) > kSameRoadM;
    });
    rides.insert(kept.laps, kept);
    return true;
}

bool mergeInto(QHash<int, CourseRecords::Ride> &rides, const CourseRecords::Ride &ride)
{
    if (ride.seconds <= 0.0 || ride.laps <= 0)
        return false;
    if (const auto ours = rides.constFind(ride.laps); ours != rides.constEnd() && !CourseRecords::isBetter(ride, *ours))
        return false;
    rides.insert(ride.laps, ride);
    return true;
}

struct Mark {
    double seconds;
    double roadM;
    QDateTime date;
};

bool better(const Mark &a, const Mark &b)
{
    constexpr double kSameTimeSec = 0.005;
    if (std::abs(a.roadM - b.roadM) > kSameRoadM)
        return a.date > b.date;
    return a.seconds < b.seconds - kSameTimeSec;
}

QString filePath(const QString &courseId)
{
    return CourseRecords::directory() + QLatin1Char('/') + courseId + QStringLiteral(".json");
}
}

QString CourseRecords::directory()
{
    if (!s_directoryOverride.isEmpty())
        return s_directoryOverride;
    return AccountScope::folder(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)) + QStringLiteral("/course-records");
}

QStringList CourseRecords::courses()
{
    QStringList ids = QDir(directory()).entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (QString &id : ids)
        id.chop(5);
    return ids;
}

bool CourseRecords::isBetter(const Ride &a, const Ride &b)
{
    return better({a.seconds, a.lapDistanceM, a.date}, {b.seconds, b.lapDistanceM, b.date});
}

bool CourseRecords::isBetter(const Climb &a, const Climb &b)
{
    return better({a.seconds, a.lengthM, a.date}, {b.seconds, b.lengthM, b.date});
}

void CourseRecords::setDirectoryForTesting(const QString &directory)
{
    s_directoryOverride = directory;
}

CourseRecords CourseRecords::load(const QString &courseId)
{
    CourseRecords records;
    records.m_courseId = courseId;
    QFile file(filePath(courseId));
    if (!file.open(QIODevice::ReadOnly))
        return records;
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    records.m_bests = readRides(root.value(QStringLiteral("bests")).toArray());
    records.m_timeTrials = readRides(root.value(QStringLiteral("timeTrials")).toArray());
    // Before a best was kept for each number of laps.
    if (const Ride ride = readRide(root.value(QStringLiteral("best")).toObject());
        ride.seconds > 0.0 && !records.m_bests.contains(ride.laps))
        records.m_bests.insert(ride.laps, ride);
    const QJsonObject climbs = root.value(QStringLiteral("climbs")).toObject();
    for (auto it = climbs.constBegin(); it != climbs.constEnd(); ++it) {
        const QJsonObject climb = it.value().toObject();
        const double seconds = climb.value(QStringLiteral("seconds")).toDouble();
        if (seconds > 0.0)
            records.m_climbs.insert(it.key(), {seconds,
                                               QDateTime::fromString(climb.value(QStringLiteral("date")).toString(), Qt::ISODate),
                                               climb.value(QStringLiteral("lengthM")).toDouble(),
                                               readTrack(climb.value(QStringLiteral("track")))});
    }
    return records;
}

bool CourseRecords::save() const
{
    if (m_courseId.isEmpty() || !QDir().mkpath(directory()))
        return false;
    QJsonObject root;
    root.insert(QStringLiteral("version"), 2);
    root.insert(QStringLiteral("bests"), writeRides(m_bests));
    root.insert(QStringLiteral("timeTrials"), writeRides(m_timeTrials));
    QJsonObject climbs;
    for (auto it = m_climbs.constBegin(); it != m_climbs.constEnd(); ++it)
        climbs.insert(it.key(), QJsonObject{{QStringLiteral("seconds"), it->seconds},
                                            {QStringLiteral("date"), it->date.toString(Qt::ISODate)},
                                            {QStringLiteral("lengthM"), it->lengthM},
                                            {QStringLiteral("track"), writeTrack(it->track)}});
    root.insert(QStringLiteral("climbs"), climbs);
    QSaveFile file(filePath(m_courseId));
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    return file.commit();
}

std::optional<CourseRecords::Ride> CourseRecords::bestOn(double lapDistanceM, int laps) const
{
    return bestIn(m_bests, lapDistanceM, laps);
}

std::optional<CourseRecords::Ride> CourseRecords::bestTimeTrialOn(double lapDistanceM, int laps) const
{
    return bestIn(m_timeTrials, lapDistanceM, laps);
}

std::optional<CourseRecords::Climb> CourseRecords::climb(const QString &key) const
{
    const auto found = m_climbs.constFind(key);
    return found == m_climbs.constEnd() ? std::nullopt : std::optional<Climb>(*found);
}

std::optional<CourseRecords::Climb> CourseRecords::climbOn(const QString &key, double lengthM) const
{
    std::optional<Climb> best = climb(key);
    if (!best || std::abs(best->lengthM - lengthM) > kSameRoadM)
        return std::nullopt;
    return best;
}

bool CourseRecords::offerRide(const Ride &ride)
{
    return offerTo(m_bests, ride);
}

bool CourseRecords::offerTimeTrial(const Ride &ride)
{
    return offerTo(m_timeTrials, ride);
}

bool CourseRecords::offerClimb(const QString &key, const Climb &climb)
{
    if (climb.seconds <= 0.0)
        return false;
    if (const auto current = climbOn(key, climb.lengthM); current && current->seconds <= climb.seconds)
        return false;
    m_climbs.insert(key, climb);
    return true;
}

bool CourseRecords::mergeRide(const Ride &ride)
{
    return mergeInto(m_bests, ride);
}

bool CourseRecords::mergeTimeTrial(const Ride &ride)
{
    return mergeInto(m_timeTrials, ride);
}

bool CourseRecords::mergeClimb(const QString &key, const Climb &climb)
{
    if (climb.seconds <= 0.0 || key.isEmpty())
        return false;
    if (const auto ours = m_climbs.constFind(key); ours != m_climbs.constEnd() && !isBetter(climb, *ours))
        return false;
    m_climbs.insert(key, climb);
    return true;
}
