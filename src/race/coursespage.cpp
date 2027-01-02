#include "coursespage.h"

#ifndef GC_WASM_BUILD
#include <QtConcurrent/QtConcurrentMap>
#endif

#include "coursepreview.h"
#include "courserecords.h"
#include "racesimulation.h"
#include "raceview.h"
#include "workoutprofile.h"

#include <QCheckBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFormLayout>
#include <QFrame>
#include <QSettings>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QHBoxLayout>
#include <QComboBox>
#include <QLabel>
#include <QToolButton>
#include <QLineEdit>
#include <QHeaderView>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QButtonGroup>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include "setting_keys.h"
#include "startbutton.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace {

constexpr QSize kProfileThumb(200, 48);

const QString kLitButton = QStringLiteral("QPushButton:checked { background: #3f86d0; color: white; border: none; border-radius: 4px; padding: 5px 12px; }");

enum Column { ProfileColumn, NameColumn, LapsColumn, LengthColumn, ClimbColumn, TimeColumn, BestColumn, PlaceColumn };
constexpr int kMostLaps = 20;
constexpr double kEstimateShareOfFtp = 0.70;
constexpr int kCourseIndexRole = Qt::UserRole;
constexpr int kSortValueRole = Qt::UserRole + 1;

QString durationText(int minutes)
{
    return minutes >= 60 ? CoursesPage::tr("%1h%2min").arg(minutes / 60).arg(minutes % 60, 2, 10, QLatin1Char('0'))
                         : CoursesPage::tr("%1 min").arg(minutes);
}

/// Sorts the number columns by value, not by their text.
class CourseItem : public QTreeWidgetItem
{
public:
    using QTreeWidgetItem::QTreeWidgetItem;
    bool operator<(const QTreeWidgetItem &other) const override
    {
        const int column = treeWidget() ? treeWidget()->sortColumn() : NameColumn;
        if (column == LapsColumn || column == LengthColumn || column == ClimbColumn || column == TimeColumn || column == BestColumn)
            return data(column, kSortValueRole).toDouble() < other.data(column, kSortValueRole).toDouble();
        return QTreeWidgetItem::operator<(other);
    }
};

QColor gradeColor(double grade)
{
    if (grade < 0.03) return {0x7c, 0xc4, 0x7f};
    if (grade < 0.06) return {0xe0, 0xc3, 0x41};
    if (grade < 0.09) return {0xe8, 0xa2, 0x3a};
    return {0xd6, 0x55, 0x3d};
}

/// One lap's elevation profile, coloured by gradient, for the course list.
QPixmap profileThumbnail(const RaceCourse &course, QSize size, qreal devicePixelRatio)
{
    QPixmap pixmap(size * devicePixelRatio);
    pixmap.setDevicePixelRatio(devicePixelRatio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);

    double low = 1e9;
    double high = -1e9;
    for (const RaceCourse::Point &point : course.points()) {
        low = std::min(low, point.elevationM);
        high = std::max(high, point.elevationM);
    }
    if (course.onWater()) {
        CoursePreview::paintWater(painter, QRectF(QPointF(0, size.height() * 0.4), QSizeF(size.width(), size.height() * 0.6 - 2)));
        return pixmap;
    }
    const double span = std::max(60.0, high - low);
    const double lap = course.lapDistanceM();
    constexpr int kBands = 50;
    for (int band = 0; band < kBands; ++band) {
        const double from = lap * band / kBands;
        const double to = lap * (band + 1) / kBands;
        const double fromElevation = course.elevationAt(from);
        const double toElevation = course.elevationAt(to);
        const double w = size.width();
        const double h = size.height() - 2;
        QPolygonF shape;
        shape << QPointF(w * band / kBands, h)
              << QPointF(w * band / kBands, h - h * (fromElevation - low) / span)
              << QPointF(w * (band + 1) / kBands, h - h * (toElevation - low) / span)
              << QPointF(w * (band + 1) / kBands, h);
        painter.setPen(Qt::NoPen);
        painter.setBrush(gradeColor((toElevation - fromElevation) / (to - from)));
        painter.drawPolygon(shape);
    }
    return pixmap;
}

/// Draws each course's profile across its cell, however wide the column is.
class ProfileDelegate : public QStyledItemDelegate
{
public:
    ProfileDelegate(const QVector<RaceCourse> &courses, QObject *parent) : QStyledItemDelegate(parent), m_courses(courses) {}
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyledItemDelegate::paint(painter, option, index);
        const int course = index.data(kCourseIndexRole).toInt();
        if (course < 0 || course >= m_courses.size())
            return;
        const QRect cell = option.rect.adjusted(6, 0, -6, 0);
        const QSize size(std::max(1, cell.width()), kProfileThumb.height());
        const qreal ratio = option.widget ? option.widget->devicePixelRatioF() : 1.0;
        const quint64 key = (static_cast<quint64>(course) << 32) | static_cast<quint32>(size.width());
        auto cached = m_thumbnails.constFind(key);
        if (cached == m_thumbnails.cend())
            cached = m_thumbnails.insert(key, profileThumbnail(m_courses.at(course), size, ratio));
        painter->drawPixmap(cell.left(), cell.top() + (cell.height() - size.height()) / 2, *cached);
    }

private:
    const QVector<RaceCourse> &m_courses;
    mutable QHash<quint64, QPixmap> m_thumbnails;
};

// The weather buttons' pictures, drawn so they look the same on every
// system: a die for random, a sun, a cloud, a cloud with rain.
QIcon weatherIcon(const QString &kind, qreal ratio)
{
    constexpr int kSide = 28;
    QPixmap pixmap(QSize(kSide, kSide) * ratio);
    pixmap.setDevicePixelRatio(ratio);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor sun(0xf5, 0xb8, 0x2e);
    const QColor cloud(0xa9, 0xb4, 0xc2);   // mid grey: clear on a dark or a light page
    auto drawCloud = [&](double dy, const QColor &colour) {
        QPainterPath shape;
        shape.setFillRule(Qt::WindingFill);
        shape.addEllipse(QRectF(4, 12 + dy, 10, 9));
        shape.addEllipse(QRectF(9, 7 + dy, 12, 12));
        shape.addEllipse(QRectF(15, 11 + dy, 9, 10));
        shape.addRoundedRect(QRectF(6, 14 + dy, 16, 7), 3, 3);
        painter.setPen(Qt::NoPen);
        painter.setBrush(colour);
        painter.drawPath(shape);
    };
    if (kind == QLatin1String("random")) {
        painter.setPen(QPen(cloud, 1.6));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(5, 5, 18, 18), 4, 4);
        painter.setPen(Qt::NoPen);
        painter.setBrush(cloud);
        for (const QPointF &pip : {QPointF(10, 10), QPointF(14, 14), QPointF(18, 18), QPointF(18, 10), QPointF(10, 18)})
            painter.drawEllipse(pip, 1.7, 1.7);
    } else if (kind == QLatin1String("fair")) {
        painter.setPen(QPen(sun, 2.0, Qt::SolidLine, Qt::RoundCap));
        for (int ray = 0; ray < 8; ++ray) {
            const double angle = ray * M_PI / 4.0;
            painter.drawLine(QPointF(14 + 8.5 * std::cos(angle), 14 + 8.5 * std::sin(angle)),
                             QPointF(14 + 12 * std::cos(angle), 14 + 12 * std::sin(angle)));
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(sun);
        painter.drawEllipse(QPointF(14, 14), 6, 6);
    } else if (kind == QLatin1String("grey")) {
        drawCloud(0.0, cloud);
    } else {
        drawCloud(-4.0, QColor(0x8a, 0x97, 0xa8));
        painter.setPen(QPen(QColor(0x6c, 0xb4, 0xf0), 1.8, Qt::SolidLine, Qt::RoundCap));
        for (const double x : {9.0, 14.0, 19.0})
            painter.drawLine(QPointF(x, 20), QPointF(x - 2, 25));
    }
    return QIcon(pixmap);
}

} // namespace

QIcon CoursesPage::tabIcon()
{
    constexpr int kSize = 128;
    QPixmap pixmap(kSize, kSize);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    // A climb that steepens towards the top, one colour per section.
    const QPointF ridge[] = {{4, 112}, {30, 98}, {54, 80}, {78, 56}, {100, 30}, {124, 14}};
    const QColor colours[] = {gradeColor(0.02), gradeColor(0.04), gradeColor(0.07), gradeColor(0.10), gradeColor(0.10)};
    for (int section = 0; section < 5; ++section) {
        QPolygonF shape;
        shape << QPointF(ridge[section].x(), 124) << ridge[section] << ridge[section + 1]
              << QPointF(ridge[section + 1].x(), 124);
        painter.setPen(Qt::NoPen);
        painter.setBrush(colours[section]);
        painter.drawPolygon(shape);
    }
    painter.setPen(QPen(QColor(0x30, 0x30, 0x30), 5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPolyline(ridge, 6);
    // The flag at the top.
    painter.setPen(QPen(QColor(0x30, 0x30, 0x30), 4));
    painter.drawLine(QPointF(118, 16), QPointF(118, 0 + 2));
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(0xf0, 0x8a, 0x44));
    painter.drawPolygon(QPolygonF({QPointF(118, 2), QPointF(98, 8), QPointF(118, 14)}));
    return QIcon(pixmap);
}

double CoursesPage::climbM(const RaceCourse &course)
{
    double climb = 0.0;
    const QVector<RaceCourse::Point> &points = course.points();
    for (qsizetype index = 1; index < points.size(); ++index)
        climb += std::max(0.0, points.at(index).elevationM - points.at(index - 1).elevationM);
    return climb * course.laps();
}

QVector<RaceCourse> CoursesPage::bundledCourses()
{
    QVector<RaceCourse> courses;
    const QDir dir(QStringLiteral(":/courses"));
    QStringList paths;
    for (const QString &file : dir.entryList({QStringLiteral("*.json")}, QDir::Files))
        paths << dir.filePath(file);
#ifndef GC_WASM_BUILD
    // Each course is read on its own core: together they held the window up a second.
    const QList<std::optional<RaceCourse>> read = QtConcurrent::blockingMapped(paths, &RaceCourse::fromFile);
#else
    QList<std::optional<RaceCourse>> read;
    for (const QString &path : std::as_const(paths))
        read << RaceCourse::fromFile(path);
#endif
    for (const std::optional<RaceCourse> &course : read)
        if (course)
            courses.append(*course);
    std::sort(courses.begin(), courses.end(), [](const RaceCourse &a, const RaceCourse &b) {
        return climbM(a) / a.totalDistanceM() < climbM(b) / b.totalDistanceM();
    });
    return courses;
}

CoursesPage::CoursesPage(QWidget *parent)
    : QWidget(parent), m_courses(bundledCourses())
{
    setObjectName(QStringLiteral("coursesPage"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(10);

    m_title = new QLabel(this);
    m_title->setObjectName(QStringLiteral("coursesTitle"));
    QFont titleFont = m_title->font();
    titleFont.setPointSizeF(titleFont.pointSizeF() + 3);
    titleFont.setBold(true);
    m_title->setFont(titleFont);
    layout->addWidget(m_title);

    auto *introRow = new QHBoxLayout();
    m_intro = new QLabel(this);
    introRow->addWidget(m_intro, 1);
    layout->addLayout(introRow);

    // A workout to ride on the course: lit, with its graph, while one is picked.
    m_workoutBanner = new QWidget(this);
    m_workoutBanner->setObjectName(QStringLiteral("coursesWorkoutBanner"));
    m_workoutBanner->setAttribute(Qt::WA_StyledBackground);
    auto *workoutRow = new QHBoxLayout(m_workoutBanner);
    m_workoutLabel = new QLabel(m_workoutBanner);
    QFont workoutLabelFont = m_workoutLabel->font();
    workoutLabelFont.setBold(true);
    m_workoutLabel->setFont(workoutLabelFont);
    m_workout = new QComboBox(m_workoutBanner);
    m_workout->setObjectName(QStringLiteral("coursesWorkout"));
    m_workout->setMinimumWidth(320);
    m_workout->setMaxVisibleItems(20);
    m_workout->addItem(tr("None - ride the course"), -1);
    m_workoutNote = new QLabel(m_workoutBanner);
    m_workoutNote->setObjectName(QStringLiteral("coursesWorkoutNote"));
    m_workoutGraph = new QLabel(m_workoutBanner);
    m_workoutGraph->setObjectName(QStringLiteral("coursesWorkoutGraph"));
    m_clearWorkout = new QToolButton(m_workoutBanner);
    m_clearWorkout->setObjectName(QStringLiteral("coursesClearWorkout"));
    m_clearWorkout->setText(QStringLiteral("\u2715"));
    m_clearWorkout->setToolTip(tr("No workout: ride the course"));
    m_clearWorkout->setAutoRaise(true);
    connect(m_clearWorkout, &QToolButton::clicked, this, [this]() { selectWorkout(-1); });
    workoutRow->addWidget(m_workoutLabel);
    workoutRow->addWidget(m_workout);
    workoutRow->addWidget(m_workoutNote);
    workoutRow->addWidget(m_workoutGraph);
    workoutRow->addStretch(1);
    workoutRow->addWidget(m_clearWorkout);
    layout->addWidget(m_workoutBanner);
    connect(m_workout, &QComboBox::currentIndexChanged, this, [this](int) { showWorkoutChoice(); });

    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("coursesSearch"));
    m_search->setAccessibleName(tr("Search courses"));
    m_search->setPlaceholderText(tr("Search courses"));
    m_search->setClearButtonEnabled(true);
    m_search->setFixedWidth(200);
    introRow->addWidget(m_search);

    m_courseList = new QTreeWidget(this);
    m_courseList->setObjectName(QStringLiteral("coursesList"));
    m_courseList->setAccessibleName(tr("Courses"));
    m_courseList->setRootIsDecorated(false);
    m_courseList->setUniformRowHeights(true);
    m_courseList->setItemDelegateForColumn(ProfileColumn, new ProfileDelegate(m_courses, m_courseList));
    m_courseList->setHeaderLabels({tr("Profile"), tr("Course"), tr("Laps"), tr("Length (km)"), tr("Climbing (m)"),
                                   tr("Est. time"), tr("Your best"), tr("Where")});
    // The laps last picked for each loop.
    QHash<QString, int> pickedLaps;
    for (const QString &entry : AppSettings::read(QSettings(), SettingKeys::Courses::Laps).split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QStringList parts = entry.split(QLatin1Char(':'));
        if (parts.size() == 2 && parts.at(1).toInt() >= 1)
            pickedLaps.insert(parts.at(0), std::min(kMostLaps, parts.at(1).toInt()));
    }
    for (int index = 0; index < m_courses.size(); ++index) {
        if (m_courses.at(index).isLoop() && pickedLaps.contains(m_courses.at(index).id()))
            m_courses[index] = m_courses.at(index).withLaps(pickedLaps.value(m_courses.at(index).id()));
        const RaceCourse &course = m_courses.at(index);
        auto *item = new CourseItem(m_courseList);
        item->setData(ProfileColumn, kCourseIndexRole, index);
        item->setText(NameColumn, course.name());
        item->setText(PlaceColumn, course.place());
        if (course.isLoop()) {
            // At its own height, in the middle of the tall row.
            auto *lapsCell = new QWidget(m_courseList);
            auto *lapsLayout = new QVBoxLayout(lapsCell);
            lapsLayout->setContentsMargins(4, 0, 4, 0);
            auto *laps = new QComboBox(lapsCell);
            lapsLayout->addWidget(laps, 0, Qt::AlignVCenter);
            laps->setObjectName(QStringLiteral("coursesLaps_") + course.id());
            for (int count = 1; count <= kMostLaps; ++count)
                laps->addItem(QString::number(count), count);
            laps->setCurrentIndex(std::clamp(course.laps(), 1, kMostLaps) - 1);
            laps->setToolTip(tr("Laps of %1 km").arg(course.lapDistanceM() / 1000.0, 0, 'f', 1));
            m_courseList->setItemWidget(item, LapsColumn, lapsCell);
            connect(laps, &QComboBox::currentIndexChanged, this, [this, item, laps](int) { setLaps(item, laps->currentData().toInt()); });
        } else {
            item->setText(LapsColumn, QStringLiteral("-"));
            item->setTextAlignment(LapsColumn, Qt::AlignCenter);
        }
        showCourseRow(item);
        item->setTextAlignment(LengthColumn, Qt::AlignRight | Qt::AlignVCenter);
        item->setTextAlignment(ClimbColumn, Qt::AlignRight | Qt::AlignVCenter);
        item->setTextAlignment(TimeColumn, Qt::AlignRight | Qt::AlignVCenter);
        item->setTextAlignment(BestColumn, Qt::AlignCenter);
        item->setSizeHint(ProfileColumn, kProfileThumb + QSize(8, 8));
    }
    QHeaderView *header = m_courseList->header();
    header->setStretchLastSection(false);
    header->setSectionResizeMode(ProfileColumn, QHeaderView::Fixed);
    header->resizeSection(ProfileColumn, kProfileThumb.width() + 12);
    // Fitted once with room to spare: fitted exactly, the longest name ran
    // straight into its place.
    m_courseList->resizeColumnToContents(NameColumn);
    header->setSectionResizeMode(NameColumn, QHeaderView::Interactive);
    header->resizeSection(NameColumn, header->sectionSize(NameColumn) + 24);
    header->setSectionResizeMode(LapsColumn, QHeaderView::ResizeToContents);
    m_courseList->resizeColumnToContents(PlaceColumn);
    header->setSectionResizeMode(PlaceColumn, QHeaderView::Interactive);
    constexpr int kWidestPlace = 280;
    header->resizeSection(PlaceColumn, std::min(kWidestPlace, header->sectionSize(PlaceColumn) + 16));
    header->setSectionResizeMode(LengthColumn, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(ClimbColumn, QHeaderView::ResizeToContents);
    header->setSectionResizeMode(TimeColumn, QHeaderView::ResizeToContents);
    // Wide enough to centre a best in, clear of the place after it.
    header->setSectionResizeMode(BestColumn, QHeaderView::Interactive);
    header->resizeSection(BestColumn, QFontMetrics(header->font()).horizontalAdvance(tr("Your best")) + 48);
    m_courseList->setSortingEnabled(true);
    m_courseList->sortByColumn(ClimbColumn, Qt::AscendingOrder);
    layout->addWidget(m_courseList, 3);
    m_preview = new CoursePreview(this);
    layout->addWidget(m_preview, 1);
    connect(m_courseList, &QTreeWidget::currentItemChanged, this, [this]() { showPreview(); });
    m_courseList->setCurrentItem(m_courseList->topLevelItem(0));
    for (int row = 0; row < m_courseList->topLevelItemCount(); ++row)
        if (m_courses.at(m_courseList->topLevelItem(row)->data(ProfileColumn, kCourseIndexRole).toInt()).id()
            == AppSettings::read(SettingKeys::Courses::LastCourse))
            m_courseList->setCurrentItem(m_courseList->topLevelItem(row));

    namespace Keys = SettingKeys::Courses;
    const QSettings settings;
    auto makePanel = [this]() {
        auto *panel = new QFrame(this, Qt::Popup);
        panel->setFrameShape(QFrame::StyledPanel);
        panel->setAttribute(Qt::WA_NoMouseReplay);   // a click on its button closes it, and does not open it again
        return panel;
    };
    QFrame *botsPanel = makePanel();
    m_botsOn = new QCheckBox(tr("Ride with bots"), botsPanel);
    m_botsOn->setObjectName(QStringLiteral("coursesBotsOn"));
    m_botsOn->setChecked(AppSettings::read(settings, Keys::BotsOn));
    m_botCount = new QSpinBox(this);
    m_botCount->setObjectName(QStringLiteral("coursesBotCount"));
    m_botCount->setRange(1, RaceBot::kMaxBots);
    m_botCount->setValue(AppSettings::read(settings, Keys::Bots));
    m_botCount->setMinimumWidth(120);
    auto wattsPerKgBox = [this](const QString &objectName, double value) {
        auto *box = new QDoubleSpinBox(this);
        box->setObjectName(objectName);
        box->setRange(1.0, 7.0);
        box->setDecimals(1);
        box->setSingleStep(0.1);
        box->setSuffix(tr(" W/kg"));
        box->setValue(value);
        box->setMinimumWidth(120);
        return box;
    };
    m_minWattsPerKg = wattsPerKgBox(QStringLiteral("coursesMinWkg"), AppSettings::read(settings, Keys::MinWattsPerKg));
    m_maxWattsPerKg = wattsPerKgBox(QStringLiteral("coursesMaxWkg"), AppSettings::read(settings, Keys::MaxWattsPerKg));
    m_customRange = new QWidget(this);
    auto *customRow = new QHBoxLayout(m_customRange);
    customRow->setContentsMargins(0, 0, 0, 0);
    customRow->addWidget(m_minWattsPerKg);
    customRow->addWidget(new QLabel(tr("to"), this));
    customRow->addWidget(m_maxWattsPerKg);
    m_field = new QComboBox(this);
    m_field->setObjectName(QStringLiteral("coursesField"));
    m_field->addItem(tr("Around my level"), QStringLiteral("level"));
    m_field->addItem(tr("Stronger than me"), QStringLiteral("stronger"));
    m_field->addItem(tr("Easier than me"), QStringLiteral("easier"));
    m_field->addItem(tr("Custom"), QStringLiteral("custom"));
    m_field->setToolTip(tr("How strong the bots are, from your FTP and weight."));
    m_field->setCurrentIndex(std::max(0, m_field->findData(AppSettings::read(settings, Keys::Field))));
    m_fieldRange = new QLabel(this);
    m_fieldRange->setObjectName(QStringLiteral("coursesFieldRange"));
    auto *rangeRow = new QHBoxLayout();
    rangeRow->addWidget(m_field);
    rangeRow->addWidget(m_fieldRange);
    rangeRow->addWidget(m_customRange);
    QFrame *robotPanel = makePanel();
    m_paceRider = new QCheckBox(tr("Follow a robot"), robotPanel);
    m_paceRider->setObjectName(QStringLiteral("coursesPaceRider"));
    m_paceRider->setChecked(AppSettings::read(settings, Keys::PaceRider));
    m_paceWatts = new QSpinBox(this);
    m_paceWatts->setObjectName(QStringLiteral("coursesPaceWatts"));
    m_paceWatts->setRange(RaceBot::kMinPaceWatts, RaceBot::kMaxPaceWatts);
    m_paceWatts->setSingleStep(5);
    m_paceWatts->setSuffix(tr(" W"));
    m_paceWatts->setMinimumWidth(100);
    m_paceWatts->setEnabled(m_paceRider->isChecked());
    const int paceWatts = AppSettings::read(settings, Keys::PaceRiderWatts);
    m_paceWattsPicked = paceWatts > 0;
    if (m_paceWattsPicked)
        m_paceWatts->setValue(paceWatts);
    else
        suggestPaceWatts();
    connect(m_paceWatts, &QSpinBox::valueChanged, this, [this]() {
        m_paceWattsPicked = true;
        showRiders();
    });
    m_paceNote = new QLabel(robotPanel);
    m_paceNote->setObjectName(QStringLiteral("coursesPaceNote"));
    m_botsFollowWorkout = new QCheckBox(tr("Bots ride the workout too"), this);
    m_botsFollowWorkout->setObjectName(QStringLiteral("coursesBotsFollowWorkout"));
    m_botsFollowWorkout->setToolTip(tr("Each bot rides the workout's targets as a share of its strength: "
                                       "at 60 % of FTP a 3.0 W/kg bot rides 1.8 W/kg. "
                                       "Off, the bots ride their own steady pace."));
    m_botsFollowWorkout->setChecked(AppSettings::read(settings, Keys::BotsFollowWorkout));
    m_botOptions = new QWidget(botsPanel);
    auto *botsForm = new QFormLayout(m_botOptions);
    botsForm->setContentsMargins(0, 0, 0, 0);
    botsForm->addRow(tr("How many"), m_botCount);
    botsForm->addRow(tr("How strong"), rangeRow);
    botsForm->addRow(m_botsFollowWorkout);
    auto *botsLayout = new QVBoxLayout(botsPanel);
    botsLayout->addWidget(m_botsOn);
    botsLayout->addWidget(m_botOptions);
    auto *paceRow = new QHBoxLayout();
    paceRow->addWidget(m_paceWatts);
    paceRow->addWidget(m_paceNote, 1);
    auto *robotLayout = new QVBoxLayout(robotPanel);
    robotLayout->addWidget(m_paceRider);
    robotLayout->addLayout(paceRow);

    // Solo or with friends, then what goes with that, on one line.
    m_friends = new QPushButton(tr("With friends"), this);
    m_friends->setObjectName(QStringLiteral("coursesFriends"));
    m_friends->setToolTip(tr("Ride this course with friends over the internet: the workout, each at your own targets, or a free ride. "
                             "Just you and your friends, no bots."));
    m_solo = new QPushButton(tr("Solo"), this);
    m_solo->setObjectName(QStringLiteral("coursesSolo"));
    m_daily = new QPushButton(tr("Today's ride"), this);
    m_daily->setObjectName(QStringLiteral("coursesDaily"));
    m_daily->setToolTip(tr("One course for everyone, a new one each day. Do your workout on it beside whoever is riding now."));
    for (QPushButton *button : {m_daily, m_friends, m_solo}) {
        connect(button, &QPushButton::clicked, this, [this]() { m_companyPicked = true; });
        button->setCheckable(true);
        button->setAutoExclusive(true);
        button->setStyleSheet(kLitButton);
        constexpr int kLitPaddingPx = 28;   // kLitButton's, which an unlit button's width does not count
        button->setMinimumWidth(button->fontMetrics().horizontalAdvance(button->text()) + kLitPaddingPx);
    }
    m_solo->setChecked(true);   // until the page is shown: showEvent()
    m_botsButton = panelButton(QStringLiteral("coursesBots"), tr("Other riders on the road: how many and how strong"), botsPanel);
    m_robotButton = panelButton(QStringLiteral("coursesRobot"), QString(), robotPanel);
    m_timeTrial = new QPushButton(this);
    m_timeTrial->setObjectName(QStringLiteral("coursesTimeTrial"));
    m_timeTrial->setCheckable(true);
    m_timeTrial->setStyleSheet(kLitButton);
    m_timeTrial->setChecked(AppSettings::read(settings, Keys::TimeTrial));
    auto *ridersRow = new QHBoxLayout();
    auto *companyRow = new QHBoxLayout();
    companyRow->setSpacing(0);
    companyRow->addWidget(m_daily);
    companyRow->addWidget(m_friends);
    companyRow->addWidget(m_solo);
    ridersRow->addLayout(companyRow);
    ridersRow->addSpacing(20);
    ridersRow->addWidget(m_botsButton);
    ridersRow->addWidget(m_robotButton);
    ridersRow->addWidget(m_timeTrial);
    m_dailyNote = new QLabel(this);
    m_dailyNote->setObjectName(QStringLiteral("coursesDailyNote"));
    ridersRow->addWidget(m_dailyNote);
    ridersRow->addStretch(1);
#ifdef GC_WASM_BUILD
    m_solo->hide();
    m_friends->hide();
    m_daily->hide();
#endif
    connect(m_daily, &QPushButton::toggled, this, [this]() { showDailyRoom(); });
    for (QAbstractButton *button : std::initializer_list<QAbstractButton *>{m_friends, m_timeTrial, m_botsOn, m_paceRider})
        connect(button, &QAbstractButton::toggled, this, [this]() { showRiders(); });
    connect(m_botCount, &QSpinBox::valueChanged, this, [this]() { showRiders(); });
    auto *settingsForm = new QFormLayout();
    // Who with comes first: it decides the course for today's ride.
    auto *whoRow = new QHBoxLayout();
    whoRow->addWidget(new QLabel(tr("Ride"), this));
    whoRow->addSpacing(8);
    whoRow->addLayout(ridersRow, 1);
    layout->insertLayout(layout->indexOf(m_workoutBanner), whoRow);
    connect(m_field, &QComboBox::currentIndexChanged, this, [this]() { showField(); });
    showField();
    // Kept as soon as it is picked, for every ride after, restarts included.
    auto *weatherGroup = new QButtonGroup(this);
    auto *weatherRow = new QHBoxLayout();
    weatherRow->setSpacing(4);
    const QString savedWeather = AppSettings::read(settings, Keys::Weather);
    const std::array<std::pair<QString, QString>, 4> weathers{{
        {QStringLiteral("random"), tr("Random: changes each day, sometimes with a passing shower")},
        {QStringLiteral("fair"), tr("Sunny")},
        {QStringLiteral("grey"), tr("Overcast")},
        {QStringLiteral("rain"), tr("Rain")},
    }};
    for (const auto &[kind, tip] : weathers) {
        auto *button = new QToolButton(this);
        button->setObjectName(QStringLiteral("coursesWeather_") + kind);
        button->setCheckable(true);
        button->setAutoRaise(true);
        button->setIcon(weatherIcon(kind, devicePixelRatioF()));
        button->setIconSize(QSize(28, 28));
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        button->setChecked(kind == savedWeather || (kind == QLatin1String("random") && savedWeather.isEmpty()));
        weatherGroup->addButton(button);
        weatherRow->addWidget(button);
        connect(button, &QToolButton::toggled, this, [kind](bool on) {
            if (!on)
                return;
            QSettings settings;
            AppSettings::write(settings, SettingKeys::Courses::Weather, kind);
        });
    }
    if (!weatherGroup->checkedButton())
        weatherGroup->buttons().constFirst()->setChecked(true);
    weatherRow->addStretch(1);
    settingsForm->addRow(tr("Weather"), weatherRow);
    // The bottom row: the weather, and the button that starts the picked course.
    auto *bottomRow = new QHBoxLayout();
    bottomRow->addLayout(settingsForm, 1);
    m_start = makeStartButton(tr("Start course"), this);
    m_start->setObjectName(QStringLiteral("coursesStart"));
    m_join = new QPushButton(tr("Join with a code…"), this);
    m_join->setObjectName(QStringLiteral("coursesJoinRoom"));
    m_join->setFocusPolicy(Qt::NoFocus);   // as the Start button beside it
    m_join->setMinimumHeight(m_start->minimumHeight());
    connect(m_join, &QPushButton::clicked, this, [this]() {
        saveRiders();
        emit joinRequested();
    });
    bottomRow->addWidget(m_join, 0, Qt::AlignBottom);
    bottomRow->addSpacing(8);
    bottomRow->addWidget(m_start, 0, Qt::AlignBottom);
    layout->addLayout(bottomRow);
    connect(m_start, &QPushButton::clicked, this, [this]() {
        if (needsWorkout()) {
            m_workout->setFocus();
            m_workout->showPopup();
        } else if (inDailyRoom()) {
            saveRiders();
            emit dailyRoomRequested();
        } else if (QTreeWidgetItem *item = m_courseList->currentItem(); item && !item->isHidden())
            startCourse(item);
    });
    connect(m_courseList, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        m_start->setEnabled(inDailyRoom() ? !m_dailyCourseId.isEmpty() : item && !item->isHidden());
    });
    m_start->setEnabled(m_courseList->currentItem() != nullptr);
    showWorkoutChoice();
    // Keep the range the right way round as either end is edited.
    connect(m_minWattsPerKg, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_maxWattsPerKg->value() < value) m_maxWattsPerKg->setValue(value);
    });
    connect(m_maxWattsPerKg, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_minWattsPerKg->value() > value) m_minWattsPerKg->setValue(value);
    });

    connect(m_search, &QLineEdit::textChanged, this, [this]() { filterCourses(); });
    // Double-click or Enter starts the course, as the Start button does.
    connect(m_courseList, &QTreeWidget::itemActivated, this, &CoursesPage::startCourse);
    m_courseList->viewport()->installEventFilter(this);
    connect(header, &QHeaderView::sectionResized, this, [this](int column) {
        if (!m_fittingColumns && column != ProfileColumn)
            fitProfileColumn();
    });
    filterCourses();
}

void CoursesPage::startCourse(QTreeWidgetItem *item)
{
    const int row = item->data(ProfileColumn, kCourseIndexRole).toInt();
    if (row < 0 || row >= m_courses.size())
        return;
    saveRiders();
    AppSettings::write(SettingKeys::Courses::LastCourse, m_courses.at(row).id());
    if (withFriends()) {
        emit hostRequested(m_courses.at(row));
        return;
    }
    emit rideRequested(m_courses.at(row), fieldSettings());
}

void CoursesPage::saveRiders()
{
    namespace Keys = SettingKeys::Courses;
    QSettings settings;
    AppSettings::write(settings, Keys::BotsOn, m_botsOn->isChecked());
    AppSettings::write(settings, m_sport == RaceCourse::Sport::Rowing ? Keys::BoatsOnWater : Keys::Bots, m_botCount->value());
    AppSettings::write(settings, Keys::Field, m_field->currentData().toString());
    AppSettings::write(settings, Keys::MinWattsPerKg, m_minWattsPerKg->value());
    AppSettings::write(settings, Keys::MaxWattsPerKg, m_maxWattsPerKg->value());
    AppSettings::write(settings, Keys::BotsFollowWorkout, m_botsFollowWorkout->isChecked());
    AppSettings::write(settings, Keys::PaceRider, m_paceRider->isChecked());
    if (m_paceWattsPicked)
        AppSettings::write(settings, Keys::PaceRiderWatts, m_paceWatts->value());
    AppSettings::write(settings, Keys::TimeTrial, m_timeTrial->isChecked());
}

bool CoursesPage::withFriends() const
{
    return m_friends && m_friends->isChecked();
}

bool CoursesPage::isTimeTrial() const
{
    return m_timeTrial && m_timeTrial->isChecked() && !withFriends() && !inDailyRoom() && selectedWorkout() < 0;
}

bool CoursesPage::inDailyRoom() const
{
    return m_daily && m_daily->isChecked();
}

bool CoursesPage::needsWorkout() const
{
    return inDailyRoom() && m_sport == RaceCourse::Sport::Rowing && selectedWorkout() < 0;
}

bool CoursesPage::selectCourse(const QString &courseId)
{
    for (QTreeWidgetItemIterator item(m_courseList); *item; ++item) {
        const int row = (*item)->data(ProfileColumn, kCourseIndexRole).toInt();
        if (row >= 0 && row < m_courses.size() && m_courses.at(row).id() == courseId) {
            m_courseList->setCurrentItem(*item);
            m_courseList->scrollToItem(*item);
            return true;
        }
    }
    return false;
}

// Only the day's course on the page, and the whole list back after.
void CoursesPage::showDailyRoom()
{
    const bool daily = inDailyRoom();
    m_courseList->setEnabled(!daily);
    m_search->setVisible(!daily);
    m_dailyCourseId.clear();
    if (daily) {
        m_search->clear();
        const QTreeWidgetItem *item = m_courseList->currentItem();
        const int row = item ? item->data(ProfileColumn, kCourseIndexRole).toInt() : -1;
        m_ownCourseId = row >= 0 && row < m_courses.size() ? m_courses.at(row).id() : QString();
        const int frame = 2 * m_courseList->frameWidth();
        m_courseList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);   // it would cover the only row
        m_courseList->setMaximumHeight(m_courseList->header()->sizeHint().height() + std::max(m_courseList->visualItemRect(item).height(), kProfileThumb.height()) + frame);
        showWorkoutChoice();
        lookUpDailyRoom();
    } else {
        m_courseList->setMaximumHeight(QWIDGETSIZE_MAX);
        m_courseList->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        filterCourses();
        selectCourse(m_ownCourseId);
        m_start->setEnabled(m_courseList->currentItem() && !m_courseList->currentItem()->isHidden());
        showWorkoutChoice();
    }
}

void CoursesPage::lookUpDailyRoom()
{
    m_dailyCourseId.clear();
    m_dailyNote->setText(tr("Looking up today's course…"));
    filterCourses();
    showRiders();
    emit dailyRoomShown();
}

void CoursesPage::setDailyRoom(const QString &courseId, const QString &note)
{
    if (!inDailyRoom())
        return;
    if (courseId.isEmpty() && !m_companyPicked) {   // signed out or no connection: not what you asked for
        m_solo->setChecked(true);
        return;
    }
    m_dailyCourseId = courseId;
    m_dailyNote->setText(note);
    filterCourses();
    showRiders();
}

QPushButton *CoursesPage::panelButton(const QString &objectName, const QString &toolTip, QWidget *panel)
{
    auto *button = new QPushButton(this);
    button->setObjectName(objectName);
    button->setToolTip(toolTip);
    button->setStyleSheet(kLitButton);
    button->setCheckable(true);   // lit when on: showRiders() decides, not the click
    panel->setObjectName(objectName + QStringLiteral("Panel"));
    panel->setStyleSheet(QStringLiteral("#%1 { border: 1px solid #3f86d0; }").arg(panel->objectName()));
    connect(button, &QPushButton::clicked, this, [this, button, panel]() {
        showRiders();
        panel->adjustSize();
        panel->move(button->mapToGlobal(QPoint(0, button->height() + 4)));
        panel->show();
    });
    return button;
}

void CoursesPage::showRiders()
{
    if (!m_join)   // still being built
        return;
    const bool workout = selectedWorkout() >= 0;
    const bool friends = withFriends();
    const bool daily = inDailyRoom();
    const bool timeTrial = isTimeTrial();

    if (daily)
        m_start->setEnabled(!m_dailyCourseId.isEmpty());
    m_dailyNote->setVisible(daily);
    m_robotButton->setVisible(!daily);
    m_botsButton->setVisible(!friends && !daily);
    m_botsButton->setEnabled(!timeTrial);
    const bool bots = m_botsOn->isChecked();
    m_botsButton->setText(bots ? tr("Bots: %1 ▾").arg(m_botCount->value()) : tr("Bots: Off ▾"));
    m_botsButton->setChecked(bots && !timeTrial);
    m_botOptions->setEnabled(bots);
    m_botsFollowWorkout->setVisible(workout);

    const bool robotRides = !timeTrial && !(friends && workout);
    const bool robot = m_paceRider->isChecked();
    m_robotButton->setEnabled(robotRides);
    m_robotButton->setChecked(robot && robotRides);
    m_robotButton->setText(!robot    ? tr("Robot: Off ▾")
                           : workout ? tr("Robot: On ▾")
                                     : tr("Robot: %1 W ▾").arg(m_paceWatts->value()));
    m_robotButton->setToolTip(!friends  ? tr("A robot that holds the watts you choose the whole way, uphill and down. "
                                             "In a workout it rides the workout's targets with you.")
                              : workout ? tr("No robot in a workout with friends.")
                                        : tr("A robot that holds the watts you choose. Only you see it, when the group doesn't stay together."));
    m_paceWatts->setVisible(!workout);
    m_paceWatts->setEnabled(robot);
    m_paceNote->setEnabled(robot);
    m_paceNote->setText(workout              ? tr("It rides the workout's targets with you.")
                        : m_weightKg > 0.0 ? tr("%1 W/kg").arg(m_paceWatts->value() / m_weightKg, 0, 'f', 1)
                                             : QString());

    m_timeTrial->setVisible(!friends && !daily);
    m_timeTrial->setEnabled(!workout);
    m_timeTrial->setText(m_timeTrial->isChecked() && !workout ? tr("Time trial: On") : tr("Time trial: Off"));
    m_timeTrial->setToolTip(workout ? tr("No time trial in a workout.")
                                    : tr("Alone on the road: no bots, no draft. Your best time trial of the course rides with you as a purple ghost."));

    m_join->setVisible(friends);
    m_start->setText(needsWorkout() ? tr("Pick a workout to join") : daily ? tr("Join today's ride") : friends ? tr("Open a room…") : workout ? tr("Start workout") : tr("Start course"));
    m_start->setToolTip(needsWorkout() ? tr("Everyone in today's ride does a workout of their own")
                        : daily ? (workout ? tr("Start when you like, beside whoever is there") : tr("Start when you like and catch the others"))
                        : friends ? tr("Ride the selected course with friends: they join with the room's code")
                                : tr("Start the selected course (or double-click it)"));
    showBests();
}

bool CoursesPage::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_courseList->viewport() && event->type() == QEvent::Resize)
        fitProfileColumn();
    return QWidget::eventFilter(watched, event);
}

void CoursesPage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
#ifndef GC_WASM_BUILD
    // Riding with others comes first, until you pick something else.
    if (inDailyRoom())
        emit dailyRoomShown();   // who is there now
    else if (!m_companyPicked)
        m_daily->setChecked(true);
#endif
    m_courseList->scrollToItem(m_courseList->currentItem());
}

void CoursesPage::fitProfileColumn()
{
    QHeaderView *header = m_courseList->header();
    int othersWidth = 0;
    for (int column = 0; column < header->count(); ++column)
        if (column != ProfileColumn && !header->isSectionHidden(column))
            othersWidth += header->sectionSize(column);
    m_fittingColumns = true;
    header->resizeSection(ProfileColumn, std::max(kProfileThumb.width() + 12, m_courseList->viewport()->width() - othersWidth));
    m_fittingColumns = false;
}

void CoursesPage::setSport(RaceCourse::Sport sport)
{
    const bool rowing = sport == RaceCourse::Sport::Rowing;
    const bool changed = sport != m_sport;
    m_sport = sport;
    if (changed) {
        const QSignalBlocker quiet(m_botCount);
        const QSettings settings;
        m_botCount->setMaximum(rowing ? RaceSimulation::kMaxLanes - 1 : RaceBot::kMaxBots);
        m_botCount->setValue(rowing ? AppSettings::read(settings, SettingKeys::Courses::BoatsOnWater)
                                    : AppSettings::read(settings, SettingKeys::Courses::Bots));
        showRiders();
        setProfile(m_ftpWatts, m_weightKg, m_bikeKg, m_cda);
        if (inDailyRoom())   // each sport has its own
            lookUpDailyRoom();
    }
    showWorkoutChoice();
    filterCourses();
}

void CoursesPage::filterCourses()
{
    const QString needle = m_search->text().trimmed();
    const bool daily = inDailyRoom();
    QTreeWidgetItem *firstShown = nullptr;
    for (int row = 0; row < m_courseList->topLevelItemCount(); ++row) {
        QTreeWidgetItem *item = m_courseList->topLevelItem(row);
        const RaceCourse &course = m_courses.at(item->data(ProfileColumn, kCourseIndexRole).toInt());
        const bool match = daily ? course.id() == m_dailyCourseId
            : course.sport() == m_sport
            && (needle.isEmpty() || course.name().contains(needle, Qt::CaseInsensitive)
                || course.place().contains(needle, Qt::CaseInsensitive));
        item->setHidden(!match);
        if (match && !firstShown)
            firstShown = item;
    }
    QTreeWidgetItem *current = m_courseList->currentItem();
    if ((!current || current->isHidden()) && firstShown)
        m_courseList->setCurrentItem(firstShown);
}

double CoursesPage::yourWattsPerKg() const
{
    return m_ftpWatts > 0 && m_weightKg > 0.0 ? m_ftpWatts / m_weightKg : 0.0;
}

RaceBot::FieldSettings CoursesPage::fieldSettings() const
{
    RaceBot::FieldSettings field = RaceBot::fieldFor(m_field->currentData().toString(), yourWattsPerKg(), m_minWattsPerKg->value(),
                                            m_maxWattsPerKg->value());
    field.count = m_botsOn->isChecked() ? m_botCount->value() : 0;
    field.followWorkout = m_botsFollowWorkout->isChecked();
    field.paceRiderWatts = m_paceRider->isChecked() ? m_paceWatts->value() : 0;
    field.timeTrial = isTimeTrial();
    if (field.timeTrial) {
        field.count = 0;
        field.paceRiderWatts = 0;
    }
    if (m_sport == RaceCourse::Sport::Rowing)   // a lane each
        field.count = std::min(field.count, RaceSimulation::kMaxLanes - 1 - (field.paceRiderWatts > 0 ? 1 : 0));
    return field;
}

// An easy pace to hold for the whole course.
void CoursesPage::suggestPaceWatts()
{
    constexpr double kShareOfFtp = 0.7;
    constexpr int kWithoutFtpWatts = 150;
    const QSignalBlocker quiet(m_paceWatts);
    m_paceWatts->setValue(m_ftpWatts > 0 ? qRound(m_ftpWatts * kShareOfFtp / 5.0) * 5 : kWithoutFtpWatts);
}

void CoursesPage::showField()
{
    const bool custom = m_field->currentData().toString() == QLatin1String("custom");
    m_customRange->setVisible(custom);
    m_fieldRange->setVisible(!custom);
    const RaceBot::FieldSettings field = fieldSettings();
    m_fieldRange->setText(tr("%1 to %2 W/kg").arg(field.minWattsPerKg, 0, 'f', 1).arg(field.maxWattsPerKg, 0, 'f', 1));
}

double CoursesPage::estimatedSeconds(const RaceCourse &course, double watts, double riderKg, double bikeKg, double cda)
{
    constexpr double kStepSec = 1.0;
    constexpr double kGiveUpSec = 12 * 3600.0;
    RaceSimulation solo(course, QString(), riderKg, bikeKg, cda);
    solo.setYourPower(watts);
    while (!solo.youFinished() && solo.elapsedSec() < kGiveUpSec)
        solo.step(kStepSec);
    return solo.you().finishTimeSec.value_or(kGiveUpSec);
}

void CoursesPage::setProfile(int ftpWatts, double weightKg, double bikeKg, double cda)
{
    m_ftpWatts = ftpWatts;
    m_weightKg = weightKg;
    m_bikeKg = bikeKg;
    m_cda = cda;
    if (m_field) {
        showField();
        if (!m_paceWattsPicked)
            suggestPaceWatts();
        showRiders();   // the robot's W/kg
    }
    const double watts = kEstimateShareOfFtp * ftpWatts;
    const QString how = m_sport == RaceCourse::Sport::Rowing
        ? tr("Your time rowing alone at 70 % of your FTP (%1 W) in a single scull.").arg(qRound(watts))
        : tr("Your time riding alone at 70 % of your FTP (%1 W), with your weight (%2 kg) and "
             "your bike. Bots and drafting are not counted.")
              .arg(qRound(watts)).arg(weightKg, 0, 'f', 1);
    m_courseList->headerItem()->setToolTip(TimeColumn, how);
    showBests();
    for (int row = 0; row < m_courseList->topLevelItemCount(); ++row) {
        QTreeWidgetItem *item = m_courseList->topLevelItem(row);
        showEstimate(item);
        item->setToolTip(TimeColumn, how);
    }
}

void CoursesPage::showEstimate(QTreeWidgetItem *item)
{
    const RaceCourse &course = m_courses.at(item->data(ProfileColumn, kCourseIndexRole).toInt());
    if (m_ftpWatts <= 0 || m_weightKg <= 0.0) {
        item->setText(TimeColumn, QStringLiteral("-"));
        return;
    }
    const int minutes = qRound(estimatedSeconds(course, kEstimateShareOfFtp * m_ftpWatts, m_weightKg, m_bikeKg, m_cda) / 60.0);
    item->setText(TimeColumn, durationText(minutes));
    item->setData(TimeColumn, kSortValueRole, minutes);
}

void CoursesPage::showCourseRow(QTreeWidgetItem *item)
{
    const RaceCourse &course = m_courses.at(item->data(ProfileColumn, kCourseIndexRole).toInt());
    item->setData(LapsColumn, kSortValueRole, course.isLoop() ? course.laps() : 0);
    item->setText(LengthColumn, QString::number(course.totalDistanceM() / 1000.0, 'f', 1));
    item->setData(LengthColumn, kSortValueRole, course.totalDistanceM());
    item->setText(ClimbColumn, QString::number(qRound(climbM(course))));
    item->setData(ClimbColumn, kSortValueRole, climbM(course));
}

void CoursesPage::setLaps(QTreeWidgetItem *item, int laps)
{
    const int index = item->data(ProfileColumn, kCourseIndexRole).toInt();
    if (index < 0 || index >= m_courses.size() || !m_courses.at(index).isLoop())
        return;
    m_courses[index] = m_courses.at(index).withLaps(laps);
    QStringList picked;
    for (const RaceCourse &course : std::as_const(m_courses))
        if (course.isLoop())
            picked.append(QStringLiteral("%1:%2").arg(course.id()).arg(course.laps()));
    QSettings settings;
    AppSettings::write(settings, SettingKeys::Courses::Laps, picked.join(QLatin1Char(',')));
    showCourseRow(item);
    showEstimate(item);
    showBests();
    if (m_courseList->currentItem() == item)
        showPreview();
}

void CoursesPage::refreshBests()
{
    showBests();
    showPreview();
}

void CoursesPage::showBests()
{
    const bool timeTrial = isTimeTrial();
    m_courseList->headerItem()->setToolTip(BestColumn, timeTrial ? tr("Your fastest time trial") : tr("Your fastest finish"));
    for (int row = 0; row < m_courseList->topLevelItemCount(); ++row) {
        QTreeWidgetItem *item = m_courseList->topLevelItem(row);
        const RaceCourse &course = m_courses.at(item->data(ProfileColumn, kCourseIndexRole).toInt());
        const CourseRecords records = CourseRecords::load(course.id());
        const auto best = timeTrial ? records.bestTimeTrialOn(course.lapDistanceM(), course.laps())
                                    : records.bestOn(course.lapDistanceM(), course.laps());
        item->setText(BestColumn, best ? RaceView::clockText(best->seconds) : QStringLiteral("-"));
        item->setData(BestColumn, kSortValueRole, best ? best->seconds : 1e9);
    }
}


void CoursesPage::setWorkouts(const QVector<Workout> &workouts, const QVector<int> &zoneBoundsPct)
{
    const int selected = selectedWorkout();
    m_workouts = workouts;
    m_zoneBoundsPct = zoneBoundsPct;
    const QSignalBlocker blocker(m_workout);
    while (m_workout->count() > 1)
        m_workout->removeItem(1);
    for (int index = 0; index < workouts.size(); ++index)
        m_workout->addItem(workouts.at(index).getName(), index);
    m_workout->setCurrentIndex(selected >= 0 && selected < workouts.size() ? selected + 1 : 0);
    showWorkoutChoice();
}

void CoursesPage::selectWorkout(int index)
{
    m_workout->setCurrentIndex(index >= 0 && index + 1 < m_workout->count() ? index + 1 : 0);
    showWorkoutChoice();
}

int CoursesPage::selectedWorkout() const
{
    return m_workout->currentData().toInt();
}

void CoursesPage::showWorkoutChoice()
{
    const bool workout = selectedWorkout() >= 0;
    m_clearWorkout->setVisible(workout);
    const bool rowing = m_sport == RaceCourse::Sport::Rowing;
    m_title->setText(workout ? tr("Ride your workout on a course") : tr("Courses"));
    m_intro->setText(inDailyRoom() ? (workout ? tr("Everyone rides the same course today. Start when you like: you ride beside whoever is there, each on their own workout.")
                                     : rowing  ? tr("Everyone rides the same course today, each on their own workout. Pick yours to join them.")
                                               : tr("Everyone rides the same course today. Ride freely and catch the others, or pick a workout and do it beside them."))
                     : workout ? tr("Click Start workout, or pick another course first.")
                     : rowing ? tr("Row a real course against other boats, or with friends.")
                              : tr("Ride a real road against bots, or with friends."));
    const bool needed = needsWorkout();
    m_workout->setItemText(0, needed ? tr("Pick a workout…") : rowing ? tr("None - row the course") : inDailyRoom() ? tr("None - free ride") : tr("None - ride the course"));
    m_workoutLabel->setText(workout || needed ? tr("Your workout") : tr("Workout"));
    m_workoutBanner->setStyleSheet(workout  ? QStringLiteral("#coursesWorkoutBanner { background: rgba(63, 134, 208, 60); border: 1px solid #3f86d0; border-radius: 6px; }")
                                   : needed ? QStringLiteral("#coursesWorkoutBanner { background: rgba(240, 140, 40, 50); border: 1px solid #f08c28; border-radius: 6px; }")
                                            : QString());
    const bool lit = workout || needed;
    m_workoutBanner->layout()->setContentsMargins(lit ? 12 : 0, lit ? 8 : 0, lit ? 8 : 0, lit ? 8 : 0);
    m_workoutNote->setVisible(workout);
    m_workoutGraph->setVisible(workout);
    if (workout) {
        constexpr QSize kGraphSize(260, 34);
        const Workout &picked = m_workouts.at(selectedWorkout());
        m_workoutNote->setText(durationText(qRound(QTime(0, 0).secsTo(picked.getDurationQTime()) / 60.0)));
        m_workoutGraph->setPixmap(WorkoutProfile::pixmap(picked, m_zoneBoundsPct, kGraphSize, devicePixelRatioF()));
    }
    showRiders();
}


void CoursesPage::showPreview()
{
    const QTreeWidgetItem *item = m_courseList->currentItem();
    if (!item)
        return;
    const int row = item->data(ProfileColumn, kCourseIndexRole).toInt();
    if (row < 0 || row >= m_courses.size())
        return;
    const RaceCourse &course = m_courses.at(row);
    const CourseRecords records = CourseRecords::load(course.id());
    QHash<QString, double> bests;
    for (const RaceCourse::NamedClimb &climb : course.climbs())
        if (const auto best = records.climbOn(climb.key, climb.lengthM))
            bests.insert(climb.key, best->seconds);
    m_preview->setCourse(course, bests);
}

