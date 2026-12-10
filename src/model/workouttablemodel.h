#ifndef MYTABLEMODEL_H
#define MYTABLEMODEL_H

#include <QAbstractTableModel>
#include <QPersistentModelIndex>
#include <QCoreApplication>
#include <QDate>
#include <algorithm>
#include <QHash>
#include <QSet>

#include "workout.h"
#include "account.h"


class WorkoutTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    WorkoutTableModel(QObject *parent = nullptr);
    void addListWorkout(QList<Workout> lstWorkout);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    QVariant data(const QModelIndex &index, int role) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;

    Workout getWorkoutAtRow(const QModelIndex &index);
    void deleteWorkoutWithName(QString name);
    void deleteAllUserMadeWorkouts();
    void deleleteMapWorkout();
    void addWorkout(Workout workout);

    bool removeRows(int row, int count, const QModelIndex & parent) override;

    void setFavourites(const QSet<QString> &names);
    const QSet<QString> &favourites() const { return m_favourites; }
    /// The day each workout was last ridden, by name (from History).
    void setLastRidden(const QHash<QString, QDate> &days);
    /// "today", "3 d", "2 wk", "5 mo", "1 yr"; empty for never.
    static QString sinceText(const QDate &day, const QDate &today)
    {
        if (!day.isValid())
            return {};
        const qint64 days = std::max<qint64>(0, day.daysTo(today));
        auto text = [](const char *format, qint64 count) {
            return QCoreApplication::translate("WorkoutTableModel", format).arg(count);
        };
        if (days == 0)
            return QCoreApplication::translate("WorkoutTableModel", "today");
        if (days < 14)
            return text("%1 d", days);
        if (days < 60)
            return text("%1 wk", days / 7);
        if (days < 365)
            return text("%1 mo", days / 30);
        return text("%1 yr", days / 365);
    }

signals :
    void dataChanged();

public slots :
    void changeRowHovered(int row);
    void updateWorkoutsMetrics();


private:
    QList<Workout> lstWorkout;
    int rowHovered;
    QSet<QString> m_favourites;
    QHash<QString, QDate> m_lastRidden;

    Account *account; //to keep reference of QSet workout done



};

#endif // MYTABLEMODEL_H
