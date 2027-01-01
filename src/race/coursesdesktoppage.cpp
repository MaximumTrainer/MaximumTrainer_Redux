#include "coursesdesktoppage.h"

#include "usage_stats.h"

#include <QDesktopServices>
#include <QLabel>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

CoursesDesktopPage::CoursesDesktopPage(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("coursesDesktopPage"));
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(14);
    layout->addStretch(1);

    auto *title = new QLabel(tr("Courses are in the desktop app"), this);
    title->setStyleSheet(QStringLiteral("font-size: 22px; font-weight: bold;"));
    layout->addWidget(title, 0, Qt::AlignHCenter);

    auto *picture = new QLabel(this);
    picture->setPixmap(QPixmap(QStringLiteral(":/image/icon/courses_desktop")));
    layout->addWidget(picture, 0, Qt::AlignHCenter);

    auto *text = new QLabel(tr("Ride your workouts on real roads, from Lake Minnewanka to Alpe d'Huez, alone or with others online.\n"
                               "Free, for Windows, macOS and Linux."), this);
    text->setAlignment(Qt::AlignHCenter);
    layout->addWidget(text, 0, Qt::AlignHCenter);

    auto *download = new QPushButton(tr("Get the desktop app"), this);
    download->setObjectName(QStringLiteral("getDesktopApp"));
    download->setCursor(Qt::PointingHandCursor);
    download->setStyleSheet(QStringLiteral("QPushButton { background: #3f86d0; color: white; border: none; border-radius: 4px; padding: 9px 22px; font-weight: bold; }"
                                           "QPushButton:hover { background: #4d95e0; }"));
    layout->addWidget(download, 0, Qt::AlignHCenter);
    layout->addStretch(2);

    connect(download, &QPushButton::clicked, this, []() {
        UsageStats::noteDaily(UsageStats::Daily::GetDesktop);
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://maximumtrainer.github.io/MaximumTrainer_Redux/#download")));
    });
}
