#ifndef DELEGATEROWHOVER_H
#define DELEGATEROWHOVER_H

#include <QStyledItemDelegate>

/// The workout list's rows: selection is painted across the whole row here, the
/// same on every platform (native styles paint it cell by cell, which left
/// half-selected rows on Windows), and the Graph column shows the workout as
/// zone-coloured blocks.
class delegateRowHover : public QStyledItemDelegate
{
    Q_OBJECT

public:
    static constexpr int kGraphColumn = 10;

    explicit delegateRowHover(QObject *parent = nullptr);
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
};

#endif // DELEGATEROWHOVER_H
