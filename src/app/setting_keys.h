#ifndef SETTING_KEYS_H
#define SETTING_KEYS_H

#include "app_settings.h"
#include "config_defaults.h"

#include <QByteArray>
#include <QPoint>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QVariantMap>

///
/// Every persisted setting, by QSettings group. Paths are on-disk names: never
/// rename one without a migration, or existing users lose the stored value.
///
namespace SettingKeys {

namespace Account {
inline constexpr SettingKey<int>    Ftp                      {"account/FTP",                         ConfigDefaults::FTP};
inline constexpr SettingKey<int>    Lthr                     {"account/LTHR",                        ConfigDefaults::LTHR};
inline constexpr SettingKey<double> WeightKg                 {"account/weight_kg",                   ConfigDefaults::WeightKg};
/// Weight and FTP were asked at a first launch without an account.
inline constexpr SettingKey<bool>   ProfileAsked             {"account/profile_asked",               false};
/// Pair, try or look around was asked at the first launch.
inline constexpr SettingKey<bool>   FirstRideAsked           {"account/first_ride_asked",            false};
/// 0: not known.
inline constexpr SettingKey<double> HeightCm                 {"account/height_cm",                   0.0};
/// "M" or "F" as on Intervals.icu; empty: not said there, Courses::Avatar decides.
inline const SettingKey<QString>    Sex                      {"account/sex",                         QString()};
/// The country of the Intervals.icu profile, as written there; empty: not said.
inline const SettingKey<QString> Country {"account/country", QString()};
inline constexpr SettingKey<int>    NbSecShowInterval        {"account/nb_sec_show_interval",        ConfigDefaults::NbSecShowInterval};
inline constexpr SettingKey<int>    NbSecShowIntervalBefore  {"account/nb_sec_show_interval_before", ConfigDefaults::NbSecShowIntervalBefore};
inline constexpr SettingKey<int>    ErgSmoothingDurationS    {"account/erg_smoothing_duration_s",    ConfigDefaults::ErgSmoothingDurationS};
inline constexpr SettingKey<bool>   SensorDropoutEnabled     {"account/sensor_dropout_enabled",      ConfigDefaults::SensorDropoutEnabled};
/// Retired (always 5 s); removed at load.
inline constexpr SettingKey<int>    SensorDropoutTimeoutS    {"account/sensor_dropout_timeout_s",    5};
/// Retired (always 20 %); removed at load.
inline constexpr SettingKey<int>    BatteryWarningThreshold  {"account/battery_warning_threshold",   20};
inline constexpr SettingKey<bool>   IntervalSummaryEnabled   {"account/interval_summary_enabled",    true};
/// Retired (always 6 s); removed at load.
inline constexpr SettingKey<int>    IntervalSummaryDurationS {"account/interval_summary_duration_s", 6};
inline constexpr SettingKey<int>    AppTheme                 {"account/app_theme",                   2}; // AppTheme::Mode::System
inline constexpr SettingKey<bool>   ForcedDarkDefaultApplied {"account/forced_dark_default_applied", false};
inline constexpr SettingKey<bool>   IntervalsIcuAutoUpload   {"account/intervals_icu_auto_upload",   false};
inline constexpr SettingKey<qlonglong> StravaTokenExpiresAt  {"account/strava_token_expires_at",     0};
/// The one-time "unlink and link Strava again" notice was shown.
inline constexpr SettingKey<bool>   StravaRelinkNoticeShown  {"account/strava_relink_notice_shown",  false};
/// Retired manual API key (sign-in uses OAuth); removed at load.
inline const SettingKey<QString>    IntervalsIcuApiKey       {"account/intervals_icu_api_key",       QString()};
inline const SettingKey<QString>    IntervalsIcuAthleteId    {"account/intervals_icu_athlete_id",    QString()};
/// Plain-text token from versions before the credential store; read once to migrate, then removed.
inline const SettingKey<QString>    LegacyIntervalsIcuAccessToken {"account/intervals_icu_access_token", QString()};
} // namespace Account

namespace DisplayPrefs {
inline constexpr SettingKey<bool> ShowHrWidget                   {"displayPrefs/show_hr_widget",                      true};
inline constexpr SettingKey<bool> ShowPowerWidget                {"displayPrefs/show_power_widget",                   true};
inline constexpr SettingKey<bool> ShowPowerBalanceWidget         {"displayPrefs/show_power_balance_widget",           true};
inline constexpr SettingKey<bool> ShowCadenceWidget              {"displayPrefs/show_cadence_widget",                 true};
/// Retired (speed moved to the workout stats card, which it turns on); removed at load.
inline constexpr SettingKey<bool> ShowSpeedWidget                {"displayPrefs/show_speed_widget",                   false};
inline constexpr SettingKey<bool> ShowCaloriesWidget             {"displayPrefs/show_calories_widget",                false};
inline constexpr SettingKey<bool> ShowOxygenWidget               {"displayPrefs/show_oxygen_widget",                  false};
/// Retired (sensor speed is no longer shown); removed at load.
inline constexpr SettingKey<bool> ShowTrainerSpeed               {"displayPrefs/show_trainer_speed",                  false};
inline constexpr SettingKey<int>  DisplayHr                      {"displayPrefs/display_hr",                          1};
inline constexpr SettingKey<int>  DisplayPower                   {"displayPrefs/display_power",                       2};
inline constexpr SettingKey<int>  DisplayPowerBalance            {"displayPrefs/display_power_balance",               1}; // 0: when balance data is available, 1: only for intervals with a balance target
inline constexpr SettingKey<int>  DisplayCadence                 {"displayPrefs/display_cadence",                     1};
inline constexpr SettingKey<int>  DisplayVideo                   {"displayPrefs/display_video",                       0};
/// Retired power offset; removed at load.
inline constexpr SettingKey<int>  OffsetPower                    {"displayPrefs/offset_power",                        0};
inline constexpr SettingKey<int>  StartTrigger                   {"displayPrefs/start_trigger",                       4};
/// Retired (pedalling starts the ride); removed at load.
inline constexpr SettingKey<int>  ValueCadenceStart              {"displayPrefs/value_cadence_start",                 40};
inline constexpr SettingKey<int>  ValuePowerStart                {"displayPrefs/value_power_start",                   120};
/// Retired (no speed start trigger); removed at load.
inline constexpr SettingKey<int>  ValueSpeedStart                {"displayPrefs/value_speed_start",                   20};
inline constexpr SettingKey<int>  LastIndexSelectedConfigWorkout {"displayPrefs/last_index_selected_config_workout",  0};
/// Retired (no sub-tabs); removed at load.
inline constexpr SettingKey<int>  LastTabSubConfigSelected       {"displayPrefs/last_tab_sub_config_selected",        0};
inline constexpr SettingKey<bool> ControlTrainerResistance       {"displayPrefs/control_trainer_resistance",          true};
inline constexpr SettingKey<bool> VirtualShifting                {"displayPrefs/virtual_shifting",                    true};
inline constexpr SettingKey<bool> UseZwiftClick                  {"displayPrefs/use_zwift_click",                     false};
inline constexpr SettingKey<bool> UseSimulatedSensors            {"displayPrefs/use_simulated_sensors",               false};
inline constexpr SettingKey<bool> DistanceInKm                   {"displayPrefs/distance_in_km",                      true};
inline constexpr SettingKey<bool> ForceWorkoutWindowOnTop        {"displayPrefs/force_workout_window_on_top",         false};
/// Retired (never read); removed at load.
inline constexpr SettingKey<bool> UsePmForCadence                {"displayPrefs/use_pm_for_cadence",                  false};
/// Retired (never read); removed at load.
inline constexpr SettingKey<bool> UsePmForSpeed                  {"displayPrefs/use_pm_for_speed",                    false};
inline constexpr SettingKey<bool> ShowIncludedWorkout            {"displayPrefs/show_included_workout",               true};
inline constexpr SettingKey<bool> RowingMode                     {"displayPrefs/rowing_mode",                         false};
/// Retired (timers are always on the top bar); removed at load.
inline constexpr SettingKey<bool> ShowTimerOnTop                 {"displayPrefs/show_timer_on_top",                   false};
inline constexpr SettingKey<bool> ShowIntervalRemaining          {"displayPrefs/show_interval_remaining",             true};
inline constexpr SettingKey<bool> ShowWorkoutRemaining           {"displayPrefs/show_workout_remaining",              false};
inline constexpr SettingKey<bool> ShowElapsed                    {"displayPrefs/show_elapsed",                        true};
inline constexpr SettingKey<bool> ShowCurrentTarget              {"displayPrefs/show_current_target",                 false};
inline constexpr SettingKey<bool> ShowSeperatorInterval          {"displayPrefs/show_seperator_interval",             true};
inline constexpr SettingKey<bool> ShowGrid                       {"displayPrefs/show_grid",                           false};
inline constexpr SettingKey<bool> ShowHrTarget                   {"displayPrefs/show_hr_target",                      true};
inline constexpr SettingKey<bool> ShowPowerTarget                {"displayPrefs/show_power_target",                   true};
inline constexpr SettingKey<bool> ShowCadenceTarget              {"displayPrefs/show_cadence_target",                 true};
/// Retired (never read); removed at load.
inline constexpr SettingKey<bool> ShowSpeedTarget                {"displayPrefs/show_speed_target",                   true};
inline constexpr SettingKey<bool> ShowHrCurve                    {"displayPrefs/show_hr_curve",                       true};
inline constexpr SettingKey<bool> ShowPowerCurve                 {"displayPrefs/show_power_curve",                    true};
inline constexpr SettingKey<bool> ShowCadenceCurve               {"displayPrefs/show_cadence_curve",                  true};
/// Retired (no speed curve on the graph); removed at load.
inline constexpr SettingKey<bool> ShowSpeedCurve                 {"displayPrefs/show_speed_curve",                    false};
inline constexpr SettingKey<int>  SoundPlayerVol                 {"displayPrefs/sound_player_vol",                    100};
inline constexpr SettingKey<bool> EnableSound                    {"displayPrefs/enable_sound",                        true};
inline constexpr SettingKey<bool> SoundInterval                  {"displayPrefs/sound_interval",                      true};
inline constexpr SettingKey<bool> SoundPauseResumeWorkout        {"displayPrefs/sound_pause_resume_workout",          true};
inline constexpr SettingKey<bool> SoundAchievement               {"displayPrefs/sound_achievement",                   true};
inline constexpr SettingKey<bool> SoundEndWorkout                {"displayPrefs/sound_end_workout",                   true};
inline constexpr SettingKey<bool> SoundAlertPowerUnderTarget     {"displayPrefs/sound_alert_power_under_target",      false};
inline constexpr SettingKey<bool> SoundAlertPowerAboveTarget     {"displayPrefs/sound_alert_power_above_target",      false};
inline constexpr SettingKey<bool> SoundAlertCadenceUnderTarget   {"displayPrefs/sound_alert_cadence_under_target",    false};
inline constexpr SettingKey<bool> SoundAlertCadenceAboveTarget   {"displayPrefs/sound_alert_cadence_above_target",    false};
} // namespace DisplayPrefs

namespace MainWindow {
inline constexpr SettingKey<QSize> Size      {"MainWindow/size",      QSize(1200, 780)};
inline constexpr SettingKey<QPoint> Pos      {"MainWindow/pos",       QPoint(200, 200)};
inline constexpr SettingKey<bool> Maximized  {"MainWindow/maximized", false};
inline constexpr SettingKey<int> Page       {"MainWindow/page",      0};   // the left bar's tab
} // namespace MainWindow

namespace WorkoutDialog {
inline constexpr SettingKey<QSize> Size      {"WorkoutDialog/size",       QSize(1350, 800)};
inline constexpr SettingKey<QPoint> Pos      {"WorkoutDialog/pos",        QPoint(100, 100)};
inline constexpr SettingKey<int>  Splitter0  {"WorkoutDialog/splitter0",  2};
inline constexpr SettingKey<int>  Splitter1  {"WorkoutDialog/splitter1",  35};
inline constexpr SettingKey<int>  Splitter2  {"WorkoutDialog/splitter2",  39};
inline constexpr SettingKey<int>  Splitter3  {"WorkoutDialog/splitter3",  24};
inline constexpr SettingKey<bool> Fullscreen {"WorkoutDialog/fullscreen", false};
/// A workout on a course: the workout card under the map is folded to one line.
inline constexpr SettingKey<bool> CourseWorkoutCardHidden {"WorkoutDialog/courseWorkoutCardHidden", false};
/// Avg / Max rows in the metric cards (they also fold away when the pane is short).
inline constexpr SettingKey<bool> ShowMetricStats {"WorkoutDialog/showMetricStats", true};
} // namespace WorkoutDialog

namespace ActivityDetailDialog {
inline const SettingKey<QByteArray> Geometry {"activityDetailDialog/geometry", QByteArray()};
} // namespace ActivityDetailDialog

namespace WorkoutFilter {
/// The one search field: every word must match the name, plan, creator, type or description.
inline const SettingKey<QString> Search  {"Filter/search",        QString()};
/// Retired per-field filters (folded into Search once) and type filter (the search matches the type); removed at load.
inline const SettingKey<QString> Name    {"Filter/nameFilter",    QString()};
inline const SettingKey<QString> Plan    {"Filter/planFilter",    QString()};
inline const SettingKey<QString> Creator {"Filter/creatorFilter", QString()};
inline constexpr SettingKey<int> Type    {"Filter/typeFilter",    -1};
/// The length bucket picked (Main_WorkoutPage::LengthFilter), 0: any.
inline constexpr SettingKey<int> Length  {"Filter/lengthFilter",  0};
inline constexpr SettingKey<bool> FavouritesOnly {"Filter/favouritesOnly", false};
/// Workout names starred in the list.
inline const SettingKey<QStringList> Favourites {"Filter/favourites", QStringList()};
} // namespace WorkoutFilter

namespace WorkoutQueue {
/// Retired (the workout queue was removed); the whole group is removed at load.
inline const SettingKey<QStringList> RetiredGroup {"workoutQueue", QStringList()};
} // namespace WorkoutQueue

namespace PlanAdherence {
/// Retired (the Plan Adherence tab was removed); the whole group is removed at load.
inline const SettingKey<QString> RetiredGroup {"planAdherence", QString()};
} // namespace PlanAdherence

/// Last directory used by a file dialog; read with the home directory as default.
namespace LastPath {
inline const SettingKey<QString> WorkoutImport {"Importer/loadPath",        QString()};
inline const SettingKey<QString> Video         {"videoPlayer/loadPath",     QString()};
inline const SettingKey<QString> ReportExport  {"reports/savePathExport",   QString()};
} // namespace LastPath

namespace Media {
inline constexpr SettingKey<int> VideoVolume  {"videoPlayer/soundVolume", 100};
inline constexpr SettingKey<int> RadioVolume  {"radioPlayer/volume",      100};
inline const SettingKey<QString> LastRadioStation {"radioPlayer/lastStation", QString()};
/// Hash of the bundled radio list last seen, to pick up a changed default list.
inline const SettingKey<QString> RadioDefaultsHash {"radios/defaultsHash", QString()};
inline const SettingKey<QString> WorkoutBrowserHomePage {"webBrowserWorkout/defaultUrl", QStringLiteral("https://www.youtube.com")};
/// One-time reset of the home page away from DRM services (see readWorkoutBrowserHomePage).
inline constexpr SettingKey<bool> WorkoutBrowserYoutubeResetDone {"webBrowserWorkout/youtubeResetDone", false};
} // namespace Media

namespace Login {
inline const SettingKey<QString> LastLoggedUsername {"SettingsGeneral/lastLoggedUsername", QString()};
inline const SettingKey<QString> LastLoggedKey      {"SettingsGeneral/lastLoggedKey",      QString()};
/// ISO-8601 time of the last FTP/LTHR/weight sync from intervals.icu.
inline const SettingKey<QString> IntervalsIcuProfileSyncedAt {"intervalsIcu/profileSyncedAt", QString()};
} // namespace Login

/// The rider's preferences on their other computers (settingssync.h), as JSON.
namespace Online {
/// What they were when last in step with the online ones.
inline const SettingKey<QString> SettingsAgreed    {"intervalsIcu/settingsAgreed",    QString()};
/// When those changed here since were, by path.
inline const SettingKey<QString> SettingsChangedAt {"intervalsIcu/settingsChangedAt", QString()};
} // namespace Online

namespace Training {
/// Highest FTP estimate the rider dismissed after a workout; only a higher
/// estimate is suggested again.
inline constexpr SettingKey<int> FtpSuggestionDismissedW {"training/ftpSuggestionDismissedW", 0};
/// Riding hours per week the rider aims for; 0 = no goal.
inline constexpr SettingKey<double> WeeklyGoalHours {"training/weeklyGoalHours", 0.0};
} // namespace Training

namespace Group {
/// Overrides the default group-workout relay (MT_GROUP_RELAY_URL wins over it).
inline const SettingKey<QString> RelayUrl {"group_relay_url", QString()};
} // namespace Group

namespace Concept2 {
inline constexpr SettingKey<qlonglong> TokenExpiresAt {"concept2/token_expires_at", 0};
inline const SettingKey<QString>       UserName       {"concept2/user_name",        QString()};
inline constexpr SettingKey<bool>      AutoUpload     {"concept2/auto_upload",      false};
/// Activity file name -> Logbook result id, so a workout is never sent twice.
inline const SettingKey<QVariantMap>   UploadedResults {"concept2/uploaded_results", QVariantMap()};
} // namespace Concept2

namespace Calendar {
/// The calendar shows a month (else a week).
inline constexpr SettingKey<bool> MonthView {"calendar/month_view", false};
} // namespace Calendar

namespace Courses {
/// The bot field last chosen on the Courses page.
inline constexpr SettingKey<int>    Bots          {"courses/bots",            20};
inline constexpr SettingKey<bool>   BotsOn        {"courses/bots_on",         true};
/// The boats beside you on a rowing course (one a lane).
inline constexpr SettingKey<int>    BoatsOnWater  {"courses/boats_on_water",  5};
inline constexpr SettingKey<double> MinWattsPerKg {"courses/min_watts_per_kg", 1.0};
inline constexpr SettingKey<double> MaxWattsPerKg {"courses/max_watts_per_kg", 3.0};
inline constexpr SettingKey<bool>   BotsFollowWorkout {"courses/bots_follow_workout", false};
/// The field's strength: level (round your FTP), stronger, easier or custom (the W/kg range above).
inline const SettingKey<QString> Field {"courses/field", QStringLiteral("level")};
/// A pace rider holds steady watts for you to follow; 0 W: not picked, an easy pace from your FTP.
inline constexpr SettingKey<bool>   PaceRider      {"courses/pace_rider",       false};
inline constexpr SettingKey<int>    PaceRiderWatts {"courses/pace_rider_watts", 0};
/// Alone against your best time trial of the course.
inline constexpr SettingKey<bool>   TimeTrial     {"courses/time_trial",      false};
/// The name friends see, typed by a rider who is not signed in.
inline const SettingKey<QString> GroupName {"courses/group_name", QString()};
/// Starting a workout opens the Courses page to pick a road for it; off, it starts on its graph.
inline constexpr SettingKey<bool>   WorkoutsOnCourse {"courses/workouts_on_course", true};
/// The course last started, selected again next time.
inline const SettingKey<QString> LastCourse {"courses/last_course", QString()};
/// random (each course its own each day), fair, grey or rain.
inline const SettingKey<QString> Weather {"courses/weather", QStringLiteral("random")};
/// The course view's graphics: low, medium or high; empty until first guessed from the card.
inline const SettingKey<QString> Graphics {"courses/graphics", QString()};
/// Where a course is watched from: behind, side, front, wheel, helicopter or tv.
inline const SettingKey<QString> Camera {"courses/camera", QStringLiteral("behind")};
/// How loud the road is, 0 (off) to 100.
inline constexpr SettingKey<int> SoundVolume {"courses/sound_volume", 50};
// Which of a course's sounds you want to hear.
inline constexpr SettingKey<bool> SoundBike    {"courses/sound_bike",    true};
inline constexpr SettingKey<bool> SoundWeather {"courses/sound_weather", true};
inline constexpr SettingKey<bool> SoundNature  {"courses/sound_nature",  true};
/// Your rider's body on a course: man or woman.
inline const SettingKey<QString> Avatar {"courses/avatar", QStringLiteral("man")};
/// Your rider's looks (RiderShape), by number; -1: not picked.
inline constexpr SettingKey<int> Skin       {"courses/skin",        -1};
inline constexpr SettingKey<int> HairColour {"courses/hair_colour", -1};
inline constexpr SettingKey<int> Hair       {"courses/hair",        0};
inline constexpr SettingKey<int> Glasses    {"courses/glasses",     0};
inline constexpr SettingKey<int> Helmet     {"courses/helmet",      0};
/// The flag beside your name in a group ride: a country's code, "none", or empty for where you are.
inline const SettingKey<QString> Flag {"courses/flag", QString()};
/// The laps picked for each loop course, as "id:laps,id:laps"; the course's own otherwise.
inline const SettingKey<QString> Laps {"courses/laps", QString()};
} // namespace Courses

/// The anonymous usage counts (usage_stats.h), one set per computer.
namespace Usage {
/// Not sent yet: "yyyy-MM-dd event".
inline const SettingKey<QStringList> Queue      {"usage/queue",       QStringList()};
/// The day, then the once-a-day events counted that day.
inline const SettingKey<QStringList> NotedToday {"usage/noted_today", QStringList()};
} // namespace Usage

namespace Legacy {
/// Strava token expiry was also written under displayPrefs/ (and only read from
/// there); read as a fallback so the value survives the move to account/.
inline constexpr SettingKey<qlonglong> DisplayPrefsStravaTokenExpiresAt {"displayPrefs/strava_token_expires_at", 0};
} // namespace Legacy

namespace Logging {
inline constexpr SettingKey<int>  Level       {"logging/level",        ConfigDefaults::LogLevelValue};
inline constexpr SettingKey<bool> FileEnabled {"logging/file_enabled", ConfigDefaults::LogFileEnabled};
/// Default resolved at runtime (per-platform log directory).
inline const SettingKey<QString>  FilePath    {"logging/file_path",    QString()};
} // namespace Logging

} // namespace SettingKeys

namespace AppSettings {
/// The workout web browser's home page. The old Netflix default needs Widevine
/// DRM, which the embedded view cannot bundle, so it never played; it is reset
/// to YouTube once, after which the user's own choice is kept.
inline QString readWorkoutBrowserHomePage()
{
    QSettings settings;
    if (!read(settings, SettingKeys::Media::WorkoutBrowserYoutubeResetDone)) {
        write(settings, SettingKeys::Media::WorkoutBrowserHomePage, SettingKeys::Media::WorkoutBrowserHomePage.defaultValue);
        write(settings, SettingKeys::Media::WorkoutBrowserYoutubeResetDone, true);
    }
    return read(settings, SettingKeys::Media::WorkoutBrowserHomePage);
}
} // namespace AppSettings

#endif // SETTING_KEYS_H
