#ifndef USAGE_STATS_H
#define USAGE_STATS_H

#include <QString>
#include <QStringList>
#include <QUrl>

class QNetworkAccessManager;

///
/// Counts which features are used, to decide what to work on or remove. Only
/// totals leave the computer: an event's name, its day and the system. No
/// identifier, account, workout or sensor data (workers/usage-stats/).
///
/// Events queue in the settings, so rides done offline are counted later.
/// Nothing is sent until start(), which only a released app calls once signed in.
///
namespace UsageStats {

/// Sent at most once a day per computer, so its daily total is a number of people.
namespace Daily {
inline constexpr const char *AppOpen          = "app_open";
inline constexpr const char *SignedIn         = "open_signed_in";   // opened it with an Intervals.icu account
inline constexpr const char *Offline          = "open_offline";     // or without one
inline constexpr const char *PageCourses      = "page_courses";
inline constexpr const char *PageCalendar     = "page_calendar";
inline constexpr const char *PageStats        = "page_stats";
inline constexpr const char *PageAchievements = "page_achievements";
inline constexpr const char *RiderRating      = "rider_rating";   // looked at one their rides confirm
inline constexpr const char *PageDevices      = "page_devices";
inline constexpr const char *PageSettings     = "page_settings";
inline constexpr const char *WorkoutEditor    = "workout_editor";
inline constexpr const char *WorkoutImport    = "workout_import";
inline constexpr const char *RiderLook        = "rider_look";       // changed their rider in Settings
inline constexpr const char *GetDesktop       = "get_desktop";      // from the browser version's Courses page
inline constexpr const char *GroupRider       = "group_rider";      // was in a room, whichever and however often
inline constexpr const char *GroupEmote       = "group_emote";      // encouraged the others or said bye
} // namespace Daily

/// Sent each time.
namespace Each {
inline constexpr const char *WorkoutGraph   = "workout_graph";
inline constexpr const char *WorkoutCourse  = "workout_course";
inline constexpr const char *CourseRide     = "course_ride";
inline constexpr const char *EndedEarly     = "ride_ended_early";
inline constexpr const char *Simulated      = "ride_simulated";
inline constexpr const char *Rowing         = "ride_rowing";
inline constexpr const char *Group          = "ride_group";
inline constexpr const char *GroupLate      = "ride_group_late";   // joined under way, beside the others
inline constexpr const char *GroupFree      = "ride_group_free";   // a group ride without a workout
inline constexpr const char *Test           = "ride_test";
inline constexpr const char *Gears          = "ride_gears";
inline constexpr const char *ZwiftClick     = "ride_zwift_click";
inline constexpr const char *VideoWeb       = "ride_video_web";
inline constexpr const char *VideoFile      = "ride_video_file";
inline constexpr const char *Radio          = "ride_radio";
inline constexpr const char *Camera         = "ride_camera";    // changed the course's camera
inline constexpr const char *CourseSound    = "ride_course_sound";
inline constexpr const char *PaceRider      = "ride_pace_rider";
inline constexpr const char *TimeTrial      = "ride_time_trial";
inline constexpr const char *UploadStrava   = "upload_strava";
inline constexpr const char *UploadIntervals = "upload_intervals";
inline constexpr const char *UploadConcept2 = "upload_concept2";
inline constexpr const char *GroupHost      = "group_host";
inline constexpr const char *GroupHostFree  = "group_host_free";
inline constexpr const char *GroupJoin      = "group_join";
inline constexpr const char *GroupDaily     = "group_daily";
inline constexpr const char *GroupRideOn = "group_ride_on";          // past the workout's end, with the others
inline constexpr const char *GroupDailyFree = "group_daily_free";   // without a workout
inline constexpr const char *GroupFailed    = "group_failed";   // the relay did not answer or refused
inline constexpr const char *GroupLost      = "group_lost";     // no connection by the end of the ride
inline constexpr const char *GoalWeek       = "goal_week";      // one of the three goals of the week reached
inline constexpr const char *GoalMonth      = "goal_month";
inline constexpr const char *AchievementsReceived = "achievements_received";   // from another computer
inline constexpr const char *SettingsReceived     = "settings_received";
inline constexpr const char *RecordsReceived      = "records_received";
// The choice at the first launch
inline constexpr const char *FirstPair      = "first_pair";
inline constexpr const char *FirstTry       = "first_try";      // a ride without a trainer
inline constexpr const char *FirstLook      = "first_look";
} // namespace Each

/// A finished or saved ride, for rideEvents().
struct Ride {
    bool completed = false;
    bool simulated = false;
    bool course = false;            // on a course without a workout
    bool workoutOnCourse = false;
    bool rowing = false;
    bool group = false;
    bool groupFree = false;
    bool groupLate = false;
    bool groupLost = false;
    bool test = false;
    bool gears = false;
    bool zwiftClick = false;
    bool videoWeb = false;
    bool videoFile = false;
    bool radio = false;
    bool camera = false;
    bool courseSound = false;
    bool timeTrial = false;
    bool paceRider = false;
};
QStringList rideEvents(const Ride &ride);

/// Where to count: MT_USAGE_URL, else the live worker for a released app; empty: nowhere.
QUrl countUrl();

/// From here on events are counted and sent; without it every call below does nothing.
/// \a account: Daily::SignedIn or Daily::Offline.
void start(QNetworkAccessManager *network, const QUrl &url, const char *account = nullptr);
void stop();

void noteDaily(const char *event);
void note(const char *event);
void noteRide(const Ride &ride);

} // namespace UsageStats

#endif // USAGE_STATS_H
