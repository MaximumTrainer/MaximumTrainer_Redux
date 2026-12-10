#include "workouttablemodel.h"
#include "sortfilterproxymodel.h"

#include <QCoreApplication>
#include <QLocale>
#include <QIcon>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>

#include <cmath>

#include <QFont>
#include <QBrush>

#include "util.h"
#include "apptheme.h"


WorkoutTableModel::WorkoutTableModel(QObject *parent) : QAbstractTableModel(parent) {

    this->account = QCoreApplication::instance()->property("Account").value<Account*>();

    rowHovered = -2;
}


void WorkoutTableModel::changeRowHovered(int row) {
    this->rowHovered = row;
}


void WorkoutTableModel::addListWorkout(QList<Workout> lstWorkout) {

    beginResetModel();
    this->lstWorkout.append(lstWorkout);
    endResetModel();

    emit dataChanged();
}


void WorkoutTableModel::updateWorkoutsMetrics() {


    for (int i=0; i<lstWorkout.size(); i++) {

        Workout workout = lstWorkout.at(i);
        workout.calculateWorkoutMetrics();

        QModelIndex idx = index(i, 0, QModelIndex());
        QVariant stored;
        stored.setValue(workout);
        setData(idx, stored, Qt::UserRole);
    }
    emit dataChanged();
}


Workout WorkoutTableModel::getWorkoutAtRow(const QModelIndex &index) {

    return (lstWorkout.at(index.row()));
}


int WorkoutTableModel::rowCount(const QModelIndex &parent) const {

    Q_UNUSED(parent);
    return lstWorkout.size();
}


namespace {
QIcon favouriteStar()
{
    static const QIcon star = [] {
        constexpr int kSidePx = 32;
        QPixmap picture(kSidePx, kSidePx);
        picture.fill(Qt::transparent);
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath path;
        for (int point = 0; point < 10; ++point) {
            const double radius = (point % 2 == 0 ? 0.48 : 0.2) * kSidePx;
            const double angle = -M_PI / 2.0 + point * M_PI / 5.0;
            const QPointF at(kSidePx / 2.0 + radius * std::cos(angle), kSidePx / 2.0 + 1.5 + radius * std::sin(angle));
            point == 0 ? path.moveTo(at) : path.lineTo(at);
        }
        path.closeSubpath();
        painter.fillPath(path, QColor(0xf2, 0xb5, 0x2c));
        return QIcon(picture);
    }();
    return star;
}
}

void WorkoutTableModel::setFavourites(const QSet<QString> &names)
{
    m_favourites = names;
    if (!lstWorkout.isEmpty())
        emit QAbstractTableModel::dataChanged(index(0, 0), index(static_cast<int>(lstWorkout.size()) - 1, 0));
}

void WorkoutTableModel::setLastRidden(const QHash<QString, QDate> &days)
{
    if (days == m_lastRidden)
        return;
    m_lastRidden = days;
    if (!lstWorkout.isEmpty())
        emit QAbstractTableModel::dataChanged(index(0, 11), index(static_cast<int>(lstWorkout.size()) - 1, 11));
}

int WorkoutTableModel::columnCount(const QModelIndex &parent) const {

    Q_UNUSED(parent);
    return 12;   // 0-9 metrics, 10 Graph, 11 last ridden
}


bool WorkoutTableModel::setData(const QModelIndex &index, const QVariant &value, int role) {


    if (role == Qt::UserRole) {
        Workout workout = value.value<Workout>();
        lstWorkout.replace(index.row(), workout);
    }

    return true;
}


QVariant WorkoutTableModel::data(const QModelIndex &index, int role) const {


    if (!index.isValid())
        return QVariant();

    if (index.row() >= lstWorkout.size() || index.row() < 0)
        return QVariant();


    Workout work = lstWorkout.at(index.row());


    /// TOOLTIP
    if (role == Qt::ToolTipRole) {
        if (account->rowing_mode && work.getActivity() == Workout::Activity::Rowing)
            return "<qt/><b>" + tr("Rowing workout") + "</b> - " + tr("cadence targets are stroke rates (spm)")
                   + "<br>" + work.getDescription();
        return "<qt/>"+work.getDescription();
    }


    ///Highlight colour for user-created workout names
    if (role == Qt::ForegroundRole && index.column() == 0 && work.getWorkoutNameEnum() == Workout::USER_MADE) {
        // Pick a blue that stays legible on both themes: plain Qt::blue is too
        // dark to read on the dark-mode background, so use a lighter azure there
        // and a deeper blue on the light background.
        const bool dark = AppTheme::resolveMode(
                              static_cast<AppTheme::Mode>(account->app_theme)) == AppTheme::Dark;
        return QVariant::fromValue(dark ? QColor(0x5C, 0x9C, 0xFF)   // #5C9CFF
                                        : QColor(0x15, 0x4F, 0xC2)); // #154FC2
    }
    ///Highlight colour for the FTP-calculating tests (FTP / FTP 8min / MAP) so
    ///they stand out as the entry point of the training plans — amber, legible
    ///on both themes.
    else if (role == Qt::ForegroundRole && index.column() == 0
             && (work.getWorkoutNameEnum() == Workout::FTP_TEST
                 || work.getWorkoutNameEnum() == Workout::FTP8min_TEST
                 || work.getWorkoutNameEnum() == Workout::MAP_TEST)) {
        const bool dark = AppTheme::resolveMode(
                              static_cast<AppTheme::Mode>(account->app_theme)) == AppTheme::Dark;
        return QVariant::fromValue(dark ? QColor(0xFF, 0xB4, 0x54)   // #FFB454
                                        : QColor(0xB2, 0x6A, 0x00)); // #B26A00
    }

    if (index.column() == 0 && role == SortFilterProxyModel::kFavouriteRole)
        return m_favourites.contains(work.getName());
    if (index.column() == 0 && role == Qt::DecorationRole && m_favourites.contains(work.getName()))
        return favouriteStar();

    // When you last rode it: green while recent.
    if (index.column() == 11) {
        const QDate lastDay = m_lastRidden.value(work.getName());
        if (role == Qt::TextAlignmentRole)
            return QVariant(Qt::AlignCenter);
        if (role == Qt::ForegroundRole && lastDay.isValid() && lastDay.daysTo(QDate::currentDate()) < 14)
            return QVariant::fromValue(QColor(0x2F, 0xAF, 0x5A)); // #2FAF5A
        if (role == Qt::ToolTipRole && lastDay.isValid())
            return tr("Last ridden %1").arg(QLocale().toString(lastDay, QLocale::LongFormat));
    }


    if (role == Qt::DisplayRole) {


        if (index.column() == 0)  {
            return work.getName();
        }
        else if(index.column() == 1) {
            return work.getPlan();
        }
        else if(index.column() == 2) {
            return work.getCreatedBy();
        }
        else if(index.column() == 3) {
            if (account->rowing_mode && work.getActivity() == Workout::Activity::Rowing)
                return tr("Rowing - %1").arg(work.getTypeToString());
            return work.getTypeToString();
        }
        else if(index.column() == 4) {
            if (work.getWorkoutNameEnum() == Workout::MAP_TEST)
                return ("-");
            return work.getDurationQTime().toString("h:mm");
        }
        else if(index.column() == 5) {
            if (work.getWorkoutNameEnum() == Workout::MAP_TEST)
                return ("-");
            return work.getMaxPowerPourcent()*100;
        }
        else if(index.column() == 6) {  //AP
            if (work.getWorkoutNameEnum() == Workout::MAP_TEST)
                return ("-");
            return qRound(work.getAveragePower());
        }
        else if(index.column() == 7) {  //NP
            if (work.getWorkoutNameEnum() == Workout::MAP_TEST)
                return ("-");
            return qRound(work.getNormalizedPower());
        }
        else if(index.column() == 8) {  //IF
            if (work.getWorkoutNameEnum() == Workout::MAP_TEST)
                return ("-");
            return QString::number( work.getIntensityFactor(), 'f', 2);
        }
        else if(index.column() == 9) {  //TSS
            if (work.getWorkoutNameEnum() == Workout::MAP_TEST)
                return ("-");
            return qRound(work.getTrainingStressScore());
        }
        else if(index.column() == 11) {
            return sinceText(m_lastRidden.value(work.getName()), QDate::currentDate());
        }

        else if(index.column() == 20) {
            return work.getWorkoutNameEnum();
        }

        /// custom paint in delegate
        //        else {
        //            return tr("column not defined");
        //        }
    }

    /// Graph
    //    if (index.column() == 6) {
    //        return QVariant();
    //    }

    /// Graph
    if (role == Qt::UserRole) {
        QVariant stored;
        stored.setValue(work);
        return stored;
    }

    return QVariant();
}


void WorkoutTableModel::deleteWorkoutWithName(QString name) {

    for (int i=0; i<lstWorkout.size(); i++)
    {
        Workout workout = lstWorkout.at(i);
        if (workout.getName() == name) {
            lstWorkout.removeAt(i);
            break;
        }
    }
    emit dataChanged();
}

void WorkoutTableModel::deleteAllUserMadeWorkouts() {

    beginResetModel();
    QMutableListIterator<Workout> i(lstWorkout);
    while (i.hasNext()) {
        if (i.next().getWorkoutNameEnum() == Workout::USER_MADE) {
            i.remove();
        }
    }
    endResetModel();
}
void WorkoutTableModel::deleleteMapWorkout() {


    beginResetModel();
    QMutableListIterator<Workout> i(lstWorkout);
    while (i.hasNext()) {
        if (i.next().getWorkoutNameEnum() == Workout::MAP_TEST) {
            i.remove();
        }
    }
    endResetModel();
}


void WorkoutTableModel::addWorkout(Workout w) {

    beginResetModel();
    lstWorkout.append(w);
    endResetModel();

    emit dataChanged();
}


bool WorkoutTableModel::removeRows(int position, int rows, const QModelIndex &index)
{
    Q_UNUSED(index);
    beginRemoveRows(QModelIndex(), position, position+rows-1);

    for (int row=0; row < rows; ++row) {
        lstWorkout.removeAt(position);
    }
    endRemoveRows();
    emit dataChanged();
    return true;

}


QVariant WorkoutTableModel::headerData(int section, Qt::Orientation  orientation, int role) const {


    if (role == Qt::ToolTipRole && orientation == Qt::Horizontal) {
        if (section == 0) {
            return tr("Name");
        }
        else if (section == 1) {
            return tr("Plan");
        }
        else if (section == 2) {
            return tr("Creator");
        }
        else if (section == 3) {
            return tr("Type");
        }
        else if (section == 4) {
            return tr("Duration (h:mm)");
        }
        else if (section == 5) {
            return tr("Maximum %FTP");
        }
        else if (section == 6) {
            return tr("Average power");
        }
        else if (section == 7) {
            return tr("Normalized power®");
        }
        else if (section == 8) {
            return tr("Intensity Factor®");
        }
        else if (section == 9) {
            return tr("Training Stress Score®");
        }
        else if (section == 10) {
            return tr("Graph");
        }
        else if (section == 11) {
            return tr("When you last rode it");
        }
        else {
            return tr("colum not defined");
        }
    }

    if (role != Qt::DisplayRole)
        return QVariant();

    if (orientation == Qt::Vertical) {
        return QString::number(section);
    }
    else {
        if (section == 0) {
            return tr("Name");
        }
        else if (section == 1) {
            return tr("Plan");
        }
        else if (section == 2) {
            return tr("Creator");
        }
        else if (section == 3) {
            return tr("Type");
        }
        else if (section == 4) {
            return tr("Duration");
        }
        else if (section == 5) {
            return tr("Max FTP");
        }
        else if (section == 6) {
            return tr("AP");
        }
        else if (section == 7) {
            return tr("NP");
        }
        else if (section == 8) {
            return tr("IF");
        }
        else if (section == 9) {
            return tr("TSS");
        }
        else if (section == 10) {
            return tr("Graph");
        }
        else if (section == 11) {
            return tr("Ridden");
        }
        else {
            return tr("colum not defined");
        }
    }

}

