#ifndef ABOUTYOUPAGE_H
#define ABOUTYOUPAGE_H

#include <QWidget>

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QSpinBox;

///
/// First launch without an account: the rider's weight and FTP, with a guess
/// at the FTP for a rider who doesn't know it.
///
class AboutYouPage : public QWidget
{
    Q_OBJECT

public:
    explicit AboutYouPage(QWidget *parent = nullptr);

    /// How much a rider rides, for the guess.
    enum class Riding { New, Sometimes, EveryWeek, Often };
    static int guessedFtp(Riding riding, double weightKg);

    double weightKg() const;
    int ftpWatts() const;

signals:
    void done();

private:
    void setPounds(bool pounds);
    void showFtp();

    QDoubleSpinBox *m_weight;
    QComboBox *m_unit;
    QComboBox *m_riding;
    QSpinBox *m_ftp;
    QLabel *m_note;
    bool m_pounds = false;
};

#endif // ABOUTYOUPAGE_H
