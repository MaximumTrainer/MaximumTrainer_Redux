#include "topmenuworkout.h"
#include "ui_topmenuworkout.h"

#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QKeyEvent>
#include <QPainter>
#include <QStyle>
#include <QHBoxLayout>
#include <QToolButton>
#include <QTimer>
#include "util.h"

namespace {
// Proportional digits ("1" narrower than "0") made the ticking timers resize
// every second and push the rest of the bar around. Tabular figures keep each
// digit the same width where the font supports them; the reserved width
// (widest digit in every slot) covers fonts that don't.
void enableTabularDigits(QLabel *timerLabel)
{
    timerLabel->ensurePolished();
    QFont timerFont = timerLabel->font();
    timerFont.setFeature(QFont::Tag("tnum"), 1);
    timerLabel->setFont(timerFont);
}

void setTimerText(QLabel *timerLabel, const QString &text)
{
    const QFontMetrics metrics = timerLabel->fontMetrics();
    QChar widestDigit = QLatin1Char('0');
    for (char digit = '1'; digit <= '9'; ++digit)
        if (metrics.horizontalAdvance(QLatin1Char(digit)) > metrics.horizontalAdvance(widestDigit))
            widestDigit = QLatin1Char(digit);
    QString widestLayout = text;
    for (QChar &character : widestLayout)
        if (character.isDigit())
            character = widestDigit;
    const int reservedWidth = metrics.horizontalAdvance(widestLayout) + 2;
    if (timerLabel->minimumWidth() != reservedWidth)
        timerLabel->setMinimumWidth(reservedWidth);
    timerLabel->setText(text);
}
}

namespace {
QIcon tintedStandardIcon(QStyle *style, QStyle::StandardPixmap sp,
                         const QSize& size, const QColor& color) {
    // Qt's title-bar standard pixmaps have differing native sizes (e.g. min and
    // close are ~11x13 while max is 16x16) and pixmap(size) does not upscale.
    // Scale the source up to the requested size so the toolbar icons render at
    // a uniform visual size. Composite in real device pixels (size * DPR) and
    // tag the result with the DPR, or the glyph is rasterised at 1x and upscaled
    // by the compositor - blurry on HiDPI / fractional-scale (Windows 150%).
    const qreal dpr = qApp->devicePixelRatio();
    const QSize physical(qRound(size.width() * dpr), qRound(size.height() * dpr));
    QPixmap source = style->standardIcon(sp).pixmap(size, dpr);
    source.setDevicePixelRatio(1.0);   // composite below in raw device pixels
    if (source.size() != physical)
        source = source.scaled(physical, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPixmap out(physical);
    out.fill(Qt::transparent);
    QPainter p(&out);
    // Centre the (aspect-preserved) glyph within the target canvas.
    const int x = (physical.width()  - source.width())  / 2;
    const int y = (physical.height() - source.height()) / 2;
    p.drawPixmap(x, y, source);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(out.rect(), color);
    p.end();
    out.setDevicePixelRatio(dpr);
    return QIcon(out);
}

// Recolour an alpha-shaped resource glyph to @color. Use only for icons that
// carry their shape in the alpha channel (not opaque-background PNGs).
QIcon tintedPixmapIcon(const QString& resourcePath, const QColor& color) {
    QPixmap source(resourcePath);
    if (source.isNull())
        return QIcon();
    QPixmap out(source.size());
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.drawPixmap(0, 0, source);
    p.setCompositionMode(QPainter::CompositionMode_SourceIn);
    p.fillRect(out.rect(), color);
    p.end();
    return QIcon(out);
}
}


TopMenuWorkout::~TopMenuWorkout()
{
    delete ui;

}


TopMenuWorkout::TopMenuWorkout(QWidget *parent) : QWidget(parent), ui(new Ui::TopMenuWorkout)
{
    ui->setupUi(this);

    dontShowRemainingTime = false;
    hasTargetPower = false;
    hasTargetCad = false;
    hasTargetHr= false;


    int size = 25;
    const qreal dpr = devicePixelRatioF();
    QPixmap pixmapPower   = Util::loadIconForDpr(":/image/icon/power2", size, dpr);
    QPixmap pixmapCadence = Util::loadIconForDpr(":/image/icon/crank2", size, dpr);
    QPixmap pixmapHr      = Util::loadIconForDpr(":/image/icon/heart2", size, dpr);
    QPixmap pixmapRadio   = Util::loadIconForDpr(":/image/icon/radio",  size, dpr);


    ui->label_imagePower->setPixmap(pixmapPower);
    ui->label_imageCad->setPixmap(pixmapCadence);
    ui->label_imageHr->setPixmap(pixmapHr);

    ui->label_imageCad->setToolTip(tr("Power - %FTP"));
    ui->label_imagePower->setVisible(false);
    ui->label_dash4->setVisible(false);   // drop the dangling "-" before the target
    ui->label_targetPower->setToolTip(tr("Power - %FTP"));
    ui->label_targetPower->setText("");
    ui->label_rangePower->setText("");

    ui->label_imageCad->setToolTip(tr("Cadence - rpm"));
    ui->label_imageCad->setVisible(false);
    ui->label_targetCad->setToolTip(tr("Cadence - rpm"));
    ui->label_targetCad->setText("");
    ui->label_rangeCad->setText("");

    ui->label_imageHr->setToolTip(tr("Heart Rate - %LTHR"));
    ui->label_imageHr->setVisible(false);
    ui->label_targetHr->setToolTip(tr("Heart Rate - %LTHR"));
    ui->label_targetHr->setText("");
    ui->label_rangeHr->setText("");

    ui->label_intervalTime->setToolTip(tr("Interval Remaining"));
    ui->label_timeElapsed->setToolTip(tr("Elapsed time"));
    ui->label_remainingTime->setToolTip(tr("Workout Remaining"));
    for (QLabel *timerLabel : {ui->label_timeElapsed, ui->label_remainingTime, ui->label_intervalTime}) {
        enableTabularDigits(timerLabel);
        timerLabel->setAlignment(Qt::AlignCenter);
        setTimerText(timerLabel, timerLabel->text());
    }


    ui->label_radioIcon->setPixmap(pixmapRadio);

    const QSize iconSize(20, 20);
    const QColor iconColor(230, 230, 230);
    ui->pushButton_prevRadio->setIcon(tintedStandardIcon(style(), QStyle::SP_MediaSkipBackward, iconSize, iconColor));
    ui->pushButton_prevRadio->setIconSize(iconSize);
    ui->pushButton_playPauseRadio->setIcon(tintedStandardIcon(style(), QStyle::SP_MediaPlay, iconSize, iconColor));
    ui->pushButton_playPauseRadio->setIconSize(iconSize);
    ui->pushButton_nextRadio->setIcon(tintedStandardIcon(style(), QStyle::SP_MediaSkipForward, iconSize, iconColor));
    ui->pushButton_nextRadio->setIconSize(iconSize);
    ui->label_radioVolumeIcon->setPixmap(
        tintedStandardIcon(style(), QStyle::SP_MediaVolume, iconSize, iconColor)
            .pixmap(iconSize, devicePixelRatioF()));

    // Window/config controls: render light icons on the always-dark toolbar,
    // instead of the legacy opaque-black PNGs that the dark theme broke.
    // Config uses the alpha-shaped fa-gear glyph; the window controls use Qt's
    // standard title-bar pixmaps. All tinted light to match the media buttons.
    const QSize ctrlIconSize(20, 20);
    ui->pushButton_config->setIcon(tintedPixmapIcon(":/image/icon/crank2", iconColor));
    ui->pushButton_config->setIconSize(ctrlIconSize);
    ui->pushButton_expand->setIcon(tintedStandardIcon(style(), QStyle::SP_TitleBarMaxButton, ctrlIconSize, iconColor));
    ui->pushButton_expand->setIconSize(ctrlIconSize);
    ui->pushButton_exit->setIcon(tintedStandardIcon(style(), QStyle::SP_TitleBarCloseButton, ctrlIconSize, iconColor));
    ui->pushButton_exit->setIconSize(ctrlIconSize);

    // Start/Pause uses the same tinted standard media glyphs as the radio
    // controls rather than the legacy coloured PNG, for a native, consistent
    // look on the dark toolbar.
    const QSize startIconSize(16, 16);
    ui->pushButton_start->setIcon(tintedStandardIcon(style(), QStyle::SP_MediaPlay, startIconSize, iconColor));
    ui->pushButton_start->setIconSize(startIconSize);


    ui->pushButton_config->setFocusPolicy(Qt::NoFocus);
    ui->pushButton_expand->setFocusPolicy(Qt::NoFocus);
    ui->pushButton_start->setFocusPolicy(Qt::NoFocus);
    ui->pushButton_exit->setFocusPolicy(Qt::NoFocus);


#ifdef Q_OS_WIN32
    ui->pushButton_expand->installEventFilter(this);
    ui->pushButton_expand->setStyleSheet("QPushButton#pushButton_expand{image: url(:/image/icon/exp1);border-radius: 1px;}");
    isMacMenu = false;
#endif
#ifdef Q_OS_MAC
    ui->pushButton_expand->setVisible(false);
    ui->pushButton_exit->setVisible(false);
    isMacMenu = true;

    this->setMaximumHeight(35); //PushButton bigger on OSX, need more space
    ui->pushButton_start->setMinimumWidth(130);

#endif


    timeUpdateTime = new QTimer(this);
    timeUpdateTime->start(60000);
    connect (timeUpdateTime, &QTimer::timeout, this, &TopMenuWorkout::setCurrentTime);
    setCurrentTime();

    // ── Virtual-shifting gear indicator (centre of the top bar, #293) ─────────
    m_gearWidget = new QWidget(this);
    auto *gearLayout = new QHBoxLayout(m_gearWidget);
    gearLayout->setContentsMargins(0, 0, 0, 0);
    gearLayout->setSpacing(4);

    m_gearDownBtn = new QToolButton(m_gearWidget);
    m_gearDownBtn->setText(QStringLiteral("▼"));
    m_gearDownBtn->setAutoRaise(true);
    m_gearDownBtn->setToolTip(tr("Easier gear (Down arrow)"));

    m_gearLabel = new QLabel(QStringLiteral("Gear –"), m_gearWidget);
    m_gearLabel->setAlignment(Qt::AlignCenter);
    m_gearLabel->setMinimumWidth(92);
    m_gearLabel->setToolTip(tr("Virtual gear — shift with the ▼/▲ arrows or the "
                               "Up/Down keys"));

    m_gearUpBtn = new QToolButton(m_gearWidget);
    m_gearUpBtn->setText(QStringLiteral("▲"));
    m_gearUpBtn->setAutoRaise(true);
    m_gearUpBtn->setToolTip(tr("Harder gear (Up arrow)"));

    gearLayout->addWidget(m_gearDownBtn);
    gearLayout->addWidget(m_gearLabel);
    gearLayout->addWidget(m_gearUpBtn);

    connect(m_gearDownBtn, &QToolButton::clicked, this, &TopMenuWorkout::gearDown);
    connect(m_gearUpBtn,   &QToolButton::clicked, this, &TopMenuWorkout::gearUp);

    m_gearWidget->setMinimumWidth(118);   // don't let the bar squeeze it to nothing
    // The top bar is a fixed dark strip with white text; match it (the scoped
    // .ui stylesheet doesn't reach these dynamically-created widgets).
    m_gearWidget->setStyleSheet(QStringLiteral("color: white;"));
    m_gearWidget->setVisible(false);
    // Anchor it on the LEFT, right after the timer. Don't centre it with a
    // floating stretch — the radio status label changes width as stations change
    // and that was shoving the gear indicator around.
    const int timerIdx = ui->horizontalLayout->indexOf(ui->frame_timer);
    if (timerIdx >= 0)
        ui->horizontalLayout->insertWidget(timerIdx + 1, m_gearWidget);
    else
        ui->horizontalLayout->addWidget(m_gearWidget);
}

void TopMenuWorkout::setGearVisible(bool visible)
{
    if (m_gearWidget)
        m_gearWidget->setVisible(visible);
}

void TopMenuWorkout::updateGear(int gear, int count)
{
    if (!m_gearLabel)
        return;
    // Only shown when gears actually drive resistance (the dialog hides the whole
    // indicator under ERG), so there's no ERG state to render here.
    m_gearLabel->setText(QStringLiteral("Gear %1/%2").arg(gear).arg(count));
}

void TopMenuWorkout::flashWidget(QWidget *w)
{
    if (!w || !w->isEnabled())
        return;
    // Remember the resting style once (so rapid re-flashes don't latch green as
    // the base), pulse green, then restore.
    if (!w->property("flashBaseStyle").isValid())
        w->setProperty("flashBaseStyle", w->styleSheet());
    const QString base = w->property("flashBaseStyle").toString();
    w->setStyleSheet(base + QStringLiteral(" background:#4caf50; border-radius:4px;"));
    QTimer::singleShot(180, w, [w, base]() { w->setStyleSheet(base); });
}

void TopMenuWorkout::flashShift(int direction)
{
    flashWidget(direction > 0 ? m_gearUpBtn : m_gearDownBtn);
}

void TopMenuWorkout::flashRadioPrev()      { flashWidget(ui->pushButton_prevRadio); }
void TopMenuWorkout::flashRadioNext()      { flashWidget(ui->pushButton_nextRadio); }
void TopMenuWorkout::flashRadioPlayPause() { flashWidget(ui->pushButton_playPauseRadio); }


void TopMenuWorkout::radioStartedPlaying() {
    m_radioPlaying = true;
    emit courseStateChanged();
    ui->pushButton_playPauseRadio->setIcon(
        tintedStandardIcon(style(), QStyle::SP_MediaPause, QSize(20, 20), QColor(230, 230, 230)));
}

void TopMenuWorkout::radioStoppedPlaying() {
    m_radioPlaying = false;
    emit courseStateChanged();
    ui->pushButton_playPauseRadio->setIcon(
        tintedStandardIcon(style(), QStyle::SP_MediaPlay, QSize(20, 20), QColor(230, 230, 230)));
}


void TopMenuWorkout::setCurrentTime() {

    QTime time = QTime::currentTime();
    QString timeTxt = Util::showCurrentTimeAsString(time);
    ui->label_currentTime->setText(timeTxt);
}

bool TopMenuWorkout::eventFilter(QObject *watched, QEvent *event) {


    Q_UNUSED(watched);


    if(event->type() == QEvent::HoverEnter)
    {
        ui->pushButton_expand->setStyleSheet("QPushButton#pushButton_expand{image: url(:/image/icon/exp2);border-radius: 1px;}");
    }
    else if(event->type() == QEvent::HoverLeave)
    {
        ui->pushButton_expand->setStyleSheet("QPushButton#pushButton_expand{image: url(:/image/icon/exp1);border-radius: 1px;}");
    }
    return false;

}


////-----------------------------------------------------------------------------------------------------------------------------------
//void TopMenuWorkout::setFreeRideMode() {


void TopMenuWorkout::setMinExpandExitVisible(bool visible) {


    if (isMacMenu)
        return;

    ui->pushButton_expand->setVisible(visible);
    ui->pushButton_exit->setVisible(visible);
}


void TopMenuWorkout::on_pushButton_expand_clicked()
{
    emit expand();
}
void TopMenuWorkout::on_pushButton_config_clicked()
{
    emit config();
}

void TopMenuWorkout::on_pushButton_exit_clicked()
{
    emit exit();
}


void TopMenuWorkout::updateRadioStatus(QString status) {

    ui->label_radioStatus->setText(status);
    ui->label_radioStatus->fadeIn(400);


}

void TopMenuWorkout::updateRadioVolume(int percent) {
    ui->label_radioVolume->setText(QString::number(percent) + QStringLiteral("%"));
    // Flash the sound icon only on a real volume change — not when a station
    // change re-applies the same volume (and not on the initial set).
    if (m_lastRadioVolumePct >= 0 && percent != m_lastRadioVolumePct)
        flashWidget(ui->label_radioVolumeIcon);
    m_lastRadioVolumePct = percent;
}


void TopMenuWorkout::updateExpandIcon() {

    ui->pushButton_expand->setIcon(
        tintedStandardIcon(style(), QStyle::SP_TitleBarMaxButton, QSize(20, 20), QColor(230, 230, 230)));
    ui->pushButton_expand->setIconSize(QSize(20, 20));
}

void TopMenuWorkout::changeConfigIcon(bool insideConfig) {

    // Tinted gear glyph (see constructor). Brighten when the config dialog is
    // open to signal the active state, instead of swapping PNGs.
    const QColor color = insideConfig ? QColor(255, 255, 255) : QColor(230, 230, 230);
    ui->pushButton_config->setIcon(tintedPixmapIcon(":/image/icon/crank2", color));
    ui->pushButton_config->setIconSize(QSize(20, 20));
}


void TopMenuWorkout::setButtonStartReady(bool ready) {
    ui->pushButton_start->setVisible(ready);
    emit courseStateChanged();
}

void TopMenuWorkout::setButtonEndRide() {
    setButtonFinishExit();
    ui->pushButton_start->setText(tr("End ride"));
    ui->pushButton_start->setToolTip(tr("Save the ride with everything ridden since the finish, upload it and see the summary (Esc)"));
    emit courseStateChanged();
}

void TopMenuWorkout::setButtonFinishExit() {
    m_startButtonExits = true;
    const QSize iconSize(16, 16);
    ui->pushButton_start->setText(tr("Close"));
    ui->pushButton_start->setIcon(tintedStandardIcon(style(), QStyle::SP_MediaStop, iconSize, QColor(230, 230, 230)));
    ui->pushButton_start->setIconSize(iconSize);
    ui->pushButton_start->setToolTip(tr("Close this window (Esc)"));
    ui->pushButton_start->setVisible(true);
    m_startKind = CourseState::Start::FinishExit;
    emit courseStateChanged();
}

void TopMenuWorkout::setWorkoutNameLabel(QString label) {
    ui->label_nameWorkout->setText(label);
    emit courseStateChanged();
}

TopMenuWorkout::CourseState TopMenuWorkout::courseState() const {
    CourseState state;
    state.start = ui->pushButton_start->isHidden() || (m_startKind == CourseState::Start::Pause && !m_pauseOffered) ? CourseState::Start::Hidden : m_startKind;
    state.startText = ui->pushButton_start->text().replace(QStringLiteral("&&"), QStringLiteral("&"));
    state.workoutName = ui->label_nameWorkout->text();
    state.elapsed = ui->label_timeElapsed->text();
    state.radioPlaying = m_radioPlaying;
    return state;
}


void TopMenuWorkout::setCourseMode() {
    for (QWidget *widget : {static_cast<QWidget *>(ui->label_dash2), static_cast<QWidget *>(ui->label_remainingTime),
                            static_cast<QWidget *>(ui->label_dash3), static_cast<QWidget *>(ui->label_intervalTime)})
        widget->setVisible(false);
    dontShowRemainingTime = true;
}


void TopMenuWorkout::setStartLabel(const QString &label) {
    ui->pushButton_start->setText(label);
    emit courseStateChanged();
}


void TopMenuWorkout::setPauseOffered(bool offered) {
    m_pauseOffered = offered;
    emit courseStateChanged();
}

void TopMenuWorkout::setButtonStartPaused(bool showPause) {


    const QSize startIconSize(16, 16);
    const QColor startIconColor(230, 230, 230);
    if (showPause) {
        ui->pushButton_start->setText(tr("Pause"));
        ui->pushButton_start->setIcon(tintedStandardIcon(style(), QStyle::SP_MediaPause, startIconSize, startIconColor));
    }
    else {
        ui->pushButton_start->setText(tr("Resume"));
        ui->pushButton_start->setIcon(tintedStandardIcon(style(), QStyle::SP_MediaPlay, startIconSize, startIconColor));
    }
    ui->pushButton_start->setIconSize(startIconSize);


    m_startKind = showPause ? CourseState::Start::Pause : CourseState::Start::Resume;
    emit courseStateChanged();
}

void TopMenuWorkout::on_pushButton_start_clicked()
{
    if (m_startButtonExits) {
        emit exit();
        return;
    }
    emit startOrPause();


}


void TopMenuWorkout::setTimersVisible(bool visible) {


    ui->frame_timer->setVisible(visible);


}

void TopMenuWorkout::setFreeRideMode() {

    ui->label_intervalTime->setToolTip(tr("Elapsed Interval"));
    ui->label_remainingTime->setVisible(false);
    ui->label_dash2->setVisible(false);


    dontShowRemainingTime = true;

}

void TopMenuWorkout::setMAPMode() {


    ui->label_remainingTime->setVisible(false);
    ui->label_dash2->setVisible(false);

    dontShowRemainingTime = true;
}


void TopMenuWorkout::setIntervalTime(QTime time) {

    setTimerText(ui->label_intervalTime, Util::showQTimeAsString(time));
}

void TopMenuWorkout::setWorkoutRemainingTime(QTime time) {

    setTimerText(ui->label_remainingTime, Util::showQTimeAsString(time));
}

void TopMenuWorkout::setWorkoutTime(QTime time) {

    setTimerText(ui->label_timeElapsed, Util::showQTimeAsString(time));
    emit courseStateChanged();
}


void TopMenuWorkout::showIntervalRemaining(bool show) {

    ui->label_intervalTime->setVisible(show);
    ui->label_dash3->setVisible(show);
}
void TopMenuWorkout::showWorkoutRemaining(bool show) {

    // Not allowed on certain Workouts
    if (dontShowRemainingTime) {
        return;
    }


    ui->label_remainingTime->setVisible(show);
    ui->label_dash2->setVisible(show);
}

void TopMenuWorkout::showWorkoutElapsed(bool show) {

    ui->label_timeElapsed->setVisible(show);
}

void TopMenuWorkout::showCurrentTarget(bool show) {

    showTargetEnabled = show;
    ui->label_imagePower->setVisible(show && hasTargetPower);
    ui->label_targetPower->setVisible(show && hasTargetPower);
    ui->label_rangePower->setVisible(show && hasTargetPower);
    ui->label_imageCad->setVisible(show && hasTargetCad);
    ui->label_targetCad->setVisible(show && hasTargetCad);
    ui->label_rangeCad->setVisible(show && hasTargetCad);
    ui->label_imageHr->setVisible(show && hasTargetHr);
    ui->label_targetHr->setVisible(show && hasTargetHr);
    ui->label_rangeHr->setVisible(show && hasTargetHr);
}

void TopMenuWorkout::setTargetPower(double percentageFTP, int range) {


    if (percentageFTP > 0) {
        ui->label_targetPower->setText(QString::number(percentageFTP*100, 'f', 1) + "%");
        ui->label_rangePower->setText(" ±" + QString::number(range));
        ui->label_imagePower->setVisible(showTargetEnabled);
        ui->label_targetPower->setVisible(showTargetEnabled);
        ui->label_rangePower->setVisible(showTargetEnabled);
        hasTargetPower = true;
    }
    else {
        ui->label_imagePower->setVisible(false);
        ui->label_targetPower->setVisible(false);
        ui->label_rangePower->setVisible(false);
        hasTargetPower = false;
    }

}


void TopMenuWorkout::setTargetCadence(int cadence, int range) {


    if (cadence > 0) {
        ui->label_targetCad->setText(QString::number(cadence));
        ui->label_rangeCad->setText(" ±" + QString::number(range));
        ui->label_imageCad->setVisible(showTargetEnabled);
        ui->label_targetCad->setVisible(showTargetEnabled);
        ui->label_rangeCad->setVisible(showTargetEnabled);
        hasTargetCad = true;
    }
    else {
        ui->label_imageCad->setVisible(false);
        ui->label_targetCad->setVisible(false);
        ui->label_rangeCad->setVisible(false);
        hasTargetCad = false;
    }

}


void TopMenuWorkout::setTargetHeartRate(double percentageLTHR, int range) {


    if (percentageLTHR > 0) {
        ui->label_targetHr->setText(QString::number(percentageLTHR*100, 'f', 1) + "%");
        ui->label_rangeHr->setText(" ±" + QString::number(range));
        ui->label_imageHr->setVisible(showTargetEnabled);
        ui->label_targetHr->setVisible(showTargetEnabled);
        ui->label_rangeHr->setVisible(showTargetEnabled);
        hasTargetHr = true;

    }
    else {
        ui->label_imageHr->setVisible(false);
        ui->label_targetHr->setVisible(false);
        ui->label_rangeHr->setVisible(false);
        hasTargetHr = false;
    }

}

void TopMenuWorkout::on_pushButton_prevRadio_clicked()
{
    flashWidget(ui->pushButton_prevRadio);
    emit prevRadio();
}

void TopMenuWorkout::on_pushButton_playPauseRadio_clicked()
{
    flashWidget(ui->pushButton_playPauseRadio);
    emit playPauseRadio();
}

void TopMenuWorkout::on_pushButton_nextRadio_clicked()
{
    flashWidget(ui->pushButton_nextRadio);
    emit nextRadio();
}
