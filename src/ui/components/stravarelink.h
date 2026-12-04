#ifndef STRAVARELINK_H
#define STRAVARELINK_H

#include <functional>

class QWidget;

/// When Strava stops accepting the saved link (it was unlinked on another
/// computer or on strava.com, or Strava changed how apps connect).
namespace StravaRelink {

/// Strava refused the link: forget it, and the first time tell the user why,
/// how to link again (\a linkAgain) and where to report a problem.
void linkLost(QWidget *parent, const std::function<void()> &linkAgain);

/// Linked again: the next lost link is explained again.
void linked();

/// The GitHub page for a new issue.
inline constexpr const char *kReportIssueUrl = "https://github.com/MaximumTrainer/MaximumTrainer_Redux/issues/new";

} // namespace StravaRelink

#endif // STRAVARELINK_H
