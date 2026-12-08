#include "tableviewhover.h"

#include <QPainter>
#include <QScrollBar>
#include <QEvent>

TableViewHover::TableViewHover(QWidget *parent) :
    QTableView(parent)
{

    curr_row_selected = -1;
    curr_row_hovered = -1;

    this->setMouseTracking(true);
}


bool TableViewHover::eventFilter(QObject *watched, QEvent *event) {


    ///Check if mouse is on the scroll bar, remove hover effect on the rows
    QScrollBar *ptrScroll = qobject_cast<QScrollBar*>(watched);

    if (ptrScroll != nullptr && (event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverMove) )
        setHoveredRow(-1);

    return false;
}


void TableViewHover::selectionChanged (const QItemSelection & selected, const QItemSelection & deselected ) {


    QModelIndexList lstSelected = selected.indexes();

    if (lstSelected.size() < 1) {
        this->selectionModel()->clearSelection();
        curr_row_selected = -1;
        this->repaint();
    }
    else {
        QModelIndex modelIndex = lstSelected.at(0);
        curr_row_selected = modelIndex.row();
        QTableView::selectionChanged(selected, deselected);
    }


}


// The hovered row is painted under the cells across the whole row, the same on
// every platform.
void TableViewHover::paintEvent(QPaintEvent *event) {

    if (curr_row_hovered >= 0 && curr_row_hovered != curr_row_selected && model()) {
        const int top = rowViewportPosition(curr_row_hovered);
        QPainter painter(viewport());
        painter.fillRect(QRect(0, top, viewport()->width(), rowHeight(curr_row_hovered)),
                         palette().color(QPalette::Midlight));
    }
    QTableView::paintEvent(event);
}


void TableViewHover::setHoveredRow(int row) {

    if (row == curr_row_hovered)
        return;
    curr_row_hovered = row;
    viewport()->update();
}


void TableViewHover::mouseMoveEvent(QMouseEvent* event) {

    setHoveredRow(indexAt(event->pos()).row());
    QTableView::mouseMoveEvent(event);
}


/// leaveEvent - Fire when mouse leave the widget
void TableViewHover::leaveEvent(QEvent *event) {

    setHoveredRow(-1);
    QTableView::leaveEvent(event);
}


void TableViewHover::focusOutEvent(QFocusEvent* event) {


    //avoid right clicking lost focus on row
    if (event->reason() == Qt::PopupFocusReason )
        return;


    if (curr_row_selected != -1) {
        this->selectionModel()->clearSelection();
        curr_row_selected = -1;
    }
    setHoveredRow(-1);


    QTableView::focusOutEvent(event);

}
