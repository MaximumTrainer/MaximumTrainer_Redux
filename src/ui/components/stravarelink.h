#ifndef STRAVARELINK_H
#define STRAVARELINK_H

class Account;
class QWidget;

/// Strava changes that need everyone who uses it to link the app again.
namespace StravaRelink {

/// Once per change, at startup, a rider linked to Strava is asked to unlink
/// and link again, with where to report a problem. Returns whether it showed.
bool showOnceAtStartup(QWidget *parent, const Account &account);

/// The GitHub page for a new issue.
inline constexpr const char *kReportIssueUrl = "https://github.com/MaximumTrainer/MaximumTrainer_Redux/issues/new";

} // namespace StravaRelink

#endif // STRAVARELINK_H
