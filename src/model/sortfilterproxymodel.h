#ifndef SORTFILTERPROXYMODEL_H
#define SORTFILTERPROXYMODEL_H

#include <QSortFilterProxyModel>
#include "workout.h"


class SortFilterProxyModel : public QSortFilterProxyModel
{
    Q_OBJECT
public:
    explicit SortFilterProxyModel(QObject *parent = nullptr);
    void setFilterKeyColumns(const QList<qint32> &filterColumns);
    void addFilterColumn(qint32 column);
    void addFilterFixedString(qint32 column, const QString &pattern);

    void addFilterWorkoutType(Workout::WORKOUT_NAME workoutType);
    /// Only workouts from \a fromMinutes up to (not including) \a belowMinutes; below 0: no upper end.
    void setLengthRange(int fromMinutes, int belowMinutes);
    void setFavouritesOnly(bool only);
    /// Every word of \a text must appear in the name, plan, creator, type or description (case and accents ignored).
    void setSearchText(const QString &text);
    /// Rowing (Beta): rowing workouts, bundled or your own, are listed only in Rowing mode.
    void setShowRowingWorkouts(bool show);
    /// The role the source model answers on column 0 with whether a workout is starred.
    static constexpr int kFavouriteRole = Qt::UserRole + 1;

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    QMap<qint32, QString> m_columnPatterns;


    bool showWorkoutIncluded;
    int m_fromMinutes = 0;
    int m_belowMinutes = -1;
    bool m_favouritesOnly = false;
    QStringList m_searchWords;
    bool m_showRowingWorkouts = false;
    // not used yet, only using bool for filter (Included workout/All workouts)
    Workout::WORKOUT_NAME workoutType;

};


#endif // SORTFILTERPROXYMODEL_H
