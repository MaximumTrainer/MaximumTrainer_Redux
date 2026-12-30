#ifndef DIALOGCONFIG_H
#define DIALOGCONFIG_H

#include <array>
#include <utility>

#include <QDialog>
#include <QComboBox>
#include <QCheckBox>
#include <QSpinBox>
#include <QLabel>

#include "workoutdialog.h"
#include "account.h"
#include "setting_keys.h"
#include "soundplayer.h"
#include "radiotablemodel.h"


namespace Ui {
class DialogConfig;
}

class DialogConfig : public QDialog
{
    Q_OBJECT

public:
    DialogConfig(QList<Radio> lstRadio, QWidget *parent, WorkoutDialog *ptrParent);
    ~DialogConfig() override;

    /// The pages, in stack order.
    enum Page { GeneralPage, WidgetsPage, GraphPage, SoundsPage, VideoPage, RadioPage, PageCount };

    /// Hand the pages to the Settings tab (this object was built without a
    /// workout): they save on every change.
    QList<QWidget *> takePagesForSettings();
    /// Show the account's current values (a ride may have changed them).
    void reloadFromAccount();

    void accept() override;
    void reject() override;


    void saveSettings();


signals:
    void signal_connectToRadioUrl(QString url);
    void signal_volumeRadioChanged(int volume);
    void signal_stopPlayingRadio();


    void radioStatus(QString status);


public slots:
    void on_pushButton_prevRadio_clicked();
    void on_pushButton_nextRadio_clicked();
    void radioStartedPlaying();
    void radioStoppedPlaying();

    void playPauseRadio();
    /// Nudge radio volume. The slider's valueChanged already drives the
    /// player + persistence.
    void radioVolumeUp();
    void radioVolumeDown();
    /// Current radio volume (0-100), for the workout top-bar indicator.
    int radioVolume() const;


private slots:
    void currentListViewSelectionChanged(int section);

    void on_checkBox_targetPower_clicked(bool checked);
    void on_checkBox_targetCadence_clicked(bool checked);
    void on_checkBox_targetHr_clicked(bool checked);

    void on_comboBox_startTrigger_activated(int index);

    void on_checkBox_seperator_clicked(bool checked);
    void on_checkBox_showGrid_clicked(bool checked);


    void on_checkBox_enableHR_clicked(bool checked);
    void on_checkBox_enablePower_clicked(bool checked);
    void on_checkBox_enableCadence_clicked(bool checked);
    void on_checkBox_enableCalories_clicked(bool checked);
    void on_checkBox_enablePowerBalance_clicked(bool checked);

    void on_comboBox_displayHR_currentIndexChanged(int index);

    void on_comboBox_displayCadence_currentIndexChanged(int index);
    void on_comboBox_displayPower_currentIndexChanged(int index);
    void on_comboBox_displayPowerBalance_currentIndexChanged(int index);
    void on_checkBox_PowerCurve_clicked(bool checked);
    void on_checkBox_CadenceCurve_clicked(bool checked);
    void on_checkBox_HeartRateCurve_clicked(bool checked);

    void on_comboBox_displayVideo_activated(int index);

    void sliderValueMoved(int value);
    void sliderSoundPressed();
    void sliderSoundReleased();


    // Internet Radio
    void RadioDoubleClicked(QModelIndex);
    void playNextOrPreviousRadio(bool next);

    // Radio list editor (Add / Edit / Delete buttons under the table).
    // Each persists the full radio list to the local radios.json after the
    // model is updated, so changes survive restart.
    void on_pushButton_addRadio_clicked();
    void on_pushButton_editRadio_clicked();
    void on_pushButton_deleteRadio_clicked();
    void on_pushButton_moveRadioUp_clicked();
    void on_pushButton_moveRadioDown_clicked();


    ///timers
    void on_checkBox_showIntervalRemainingTime_clicked(bool checked);
    void on_checkBox_showWorkoutRemainingTime_clicked(bool checked);
    void on_checkBox_showElapsedTime_clicked(bool checked);
    void on_checkBox_showCurrentTarget_clicked(bool checked);
















    void on_checkBox_enableOxygen_clicked(bool checked);





    void on_spinBox_value_intervalmessage_duration_sec_valueChanged(int arg1);

    void on_spinBox_value_intervalmessage_before_valueChanged(int arg1);

private :
    void initUi();

    void playSoundTestEffect();
    void setUpSoundsPage();
    std::array<std::pair<QCheckBox *, const SettingKey<bool> *>, 4> courseSoundKinds() const;
    void selectLastStation();
    void moveSelectedRadio(int step);

    // Interval-summary overlay setting (lives at the bottom of the General tab)
    void buildIntervalSummaryGroup();

    void initIntervalSummary();

    void saveIntervalSummary();

private:
    RadioTableModel *tableModel;
    QString currentRadioName;
    QModelIndex currentRadioIndex;


    Ui::DialogConfig *ui;
    WorkoutDialog *parentDialog = nullptr;   // null in the Settings tab: no ride to update
public:
    /// A course has no intervals, graph or metric widgets: only the Sounds and
    /// Radio sections apply, the others are hidden.
    /// On a course only the sounds and the radio apply; off it, every page again.
    void setCourseMode(bool onCourse = true);
private:
    Account *account;
    SoundPlayer *soundPlayer;

    bool isHoldingSliderSound;
    bool playOnNextSliderRelease;

    bool isPlayingRadio;
    bool isConnecting = false;

    // Interval Summary overlay controls
    QCheckBox    *checkIntervalSummary = nullptr;
};

#endif // DIALOGCONFIG_H

