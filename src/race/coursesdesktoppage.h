#ifndef COURSESDESKTOPPAGE_H
#define COURSESDESKTOPPAGE_H

#include <QWidget>

/// The Courses page of the browser version, which cannot draw the road: what
/// the desktop app adds, and where to get it.
class CoursesDesktopPage : public QWidget
{
    Q_OBJECT

public:
    explicit CoursesDesktopPage(QWidget *parent = nullptr);
};

#endif // COURSESDESKTOPPAGE_H
