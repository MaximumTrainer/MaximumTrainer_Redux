#ifndef BOTTOMBAR_H
#define BOTTOMBAR_H

#include <QWidget>

namespace Ui {
class BottomBar;
}

class BottomBar : public QWidget
{
    Q_OBJECT

public:
    explicit BottomBar(QWidget *parent = nullptr);
    ~BottomBar() override;

    /// Places \a widget at the left end of the bar (the device status).
    void setStatusWidget(QWidget *widget);

protected:
    /// A strip of its own, a shade off the page, with a line along its top:
    /// it reads as the app's status bar, not as part of the page above.
    void paintEvent(QPaintEvent *event) override;




public slots:
    void setGeneralMessage(const QString& text);
    void setGeneralMessage(const QString& text, int timeToDisplay);
    void removeGeneralMessage();



private:
    Ui::BottomBar *ui;
};

#endif // BOTTOMBAR_H
