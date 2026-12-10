// Rowing (Beta): a workout's activity (cycling / rowing) decides whether its
// cadence targets are rpm or stroke rate (spm), in the file, the editor and
// the player.
#include <QtTest>
#include <QApplication>
#include <QLabel>
#include <QSpinBox>
#include <QTemporaryDir>

#include "account.h"
#include "cadenceeditor.h"
#include "importerworkoutzwo.h"
#include "intervaltablemodel.h"
#include "workout.h"
#include "xmlutil.h"

class TstWorkoutActivity : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void legacyFile_withoutActivity_isCycling();
    void roundTrip_rowingKeepsActivityAndSpmTargets();
    void roundTrip_cyclingWritesCycling();

    void player_rowingMode_dropsCyclingRpmTargets();
    void player_rowingMode_keepsRowingSpmTargets();
    void player_cyclingMode_keepsTargets();
    void player_cyclingMode_dropsRowingSpmTargets();
    void player_rowingMode_cyclingWithoutCadence_notFlagged();

    void zwo_rowSportType_isRowing();
    void zwo_bikeOrMissingSportType_isCycling();

    void editorModel_switchesUnitsWithActivity();
    void cadenceEditor_rowingUsesSpmAndRange();

private:
    static Interval interval(int seconds, Interval::StepType cadenceStep, int cadenceStart, int cadenceEnd);
    static Workout workout(Workout::Activity activity, Interval::StepType cadenceStep, int cadence);

    QTemporaryDir m_dir;
    Account *m_account = nullptr;
};

void TstWorkoutActivity::initTestCase()
{
    QVERIFY(m_dir.isValid());
    m_account = new Account(this);
    m_account->FTP = 200;
    m_account->LTHR = 160;
    m_account->isOffline = true;
    qApp->setProperty("Account", QVariant::fromValue<Account *>(m_account));
}

void TstWorkoutActivity::cleanupTestCase()
{
    qApp->setProperty("Account", QVariant());
}

Interval TstWorkoutActivity::interval(int seconds, Interval::StepType cadenceStep, int cadenceStart, int cadenceEnd)
{
    return Interval(QTime(0, 0, 0).addSecs(seconds), QStringLiteral("step"),
                    Interval::FLAT, 0.7, 0.7, 20, -1,
                    cadenceStep, cadenceStart, cadenceEnd, 3,
                    Interval::NONE, 0.8, 0.8, 10,
                    false, 0, 0, 0);
}

Workout TstWorkoutActivity::workout(Workout::Activity activity, Interval::StepType cadenceStep, int cadence)
{
    Workout result(QString(), Workout::USER_MADE,
                   QList<Interval>{interval(300, cadenceStep, cadence, cadence),
                                   interval(600, Interval::NONE, cadence, cadence)},
                   QList<RepeatData>{}, QStringLiteral("Activity test"), QStringLiteral("CI"),
                   QStringLiteral("-"), QStringLiteral("Test plan"), Workout::T_ENDURANCE);
    result.setActivity(activity);
    return result;
}

void TstWorkoutActivity::legacyFile_withoutActivity_isCycling()
{
    const QString path = m_dir.filePath(QStringLiteral("legacy.workout"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(R"(<?xml version="1.0" encoding="UTF-8"?>
<Workout>
<Version>0.0.1</Version>
<Plan>Old</Plan>
<Author>CI</Author>
<Description>-</Description>
<Type>1</Type>
<Intervals>
<Interval>
<Duration>00:05:00</Duration>
<DisplayMessage>x</DisplayMessage>
<Power><StepType>1</StepType><Start>0.7</Start><End>0.7</End><Range>20</Range><RightTarget>-1</RightTarget></Power>
<Cadence><StepType>1</StepType><Start>90</Start><End>90</End><Range>5</Range></Cadence>
<HeartRate><StepType>0</StepType><Start>0.8</Start><End>0.8</End><Range>10</Range></HeartRate>
</Interval>
</Intervals>
</Workout>
)");
    file.close();

    XmlUtil util;
    const Workout parsed = util.parseSingleWorkoutXml(path);
    QCOMPARE(parsed.getNbInterval(), 1);
    QCOMPARE(parsed.getActivity(), Workout::Activity::Cycling);
    QCOMPARE(parsed.getInterval(0).getCadence_start(), 90);
}

void TstWorkoutActivity::roundTrip_rowingKeepsActivityAndSpmTargets()
{
    const QString path = m_dir.filePath(QStringLiteral("rowing.workout"));
    QVERIFY(XmlUtil::createWorkoutXml(workout(Workout::Activity::Rowing, Interval::FLAT, 24), path));

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY(file.readAll().contains("<Activity>rowing</Activity>"));
    file.close();

    XmlUtil util;
    const Workout parsed = util.parseSingleWorkoutXml(path);
    QCOMPARE(parsed.getActivity(), Workout::Activity::Rowing);
    QCOMPARE(parsed.getInterval(0).getCadenceStepType(), Interval::FLAT);
    QCOMPARE(parsed.getInterval(0).getCadence_start(), 24);
}

void TstWorkoutActivity::roundTrip_cyclingWritesCycling()
{
    const QString path = m_dir.filePath(QStringLiteral("cycling.workout"));
    QVERIFY(XmlUtil::createWorkoutXml(workout(Workout::Activity::Cycling, Interval::FLAT, 90), path));
    XmlUtil util;
    QCOMPARE(util.parseSingleWorkoutXml(path).getActivity(), Workout::Activity::Cycling);
}

void TstWorkoutActivity::player_rowingMode_dropsCyclingRpmTargets()
{
    bool dropped = false;
    const Workout played = workout(Workout::Activity::Cycling, Interval::FLAT, 90).forPlayerMode(true, &dropped);
    QVERIFY(dropped);
    QVERIFY(!played.hasCadenceTargets());
    for (const Interval &step : played.getLstInterval())
        QCOMPARE(step.getCadenceStepType(), Interval::NONE);
    for (const Interval &step : played.getLstIntervalSource())
        QCOMPARE(step.getCadenceStepType(), Interval::NONE);
    // Power targets still apply.
    QCOMPARE(played.getInterval(0).getPowerStepType(), Interval::FLAT);
    QCOMPARE(played.getInterval(0).getFTP_start(), 0.7);
}

void TstWorkoutActivity::player_rowingMode_keepsRowingSpmTargets()
{
    bool dropped = true;
    const Workout played = workout(Workout::Activity::Rowing, Interval::FLAT, 26).forPlayerMode(true, &dropped);
    QVERIFY(!dropped);
    QCOMPARE(played.getInterval(0).getCadenceStepType(), Interval::FLAT);
    QCOMPARE(played.getInterval(0).getCadence_start(), 26);
}

void TstWorkoutActivity::player_cyclingMode_keepsTargets()
{
    bool dropped = true;
    const Workout cycling = workout(Workout::Activity::Cycling, Interval::PROGRESSIVE, 90).forPlayerMode(false, &dropped);
    QVERIFY(!dropped);
    QCOMPARE(cycling.getInterval(0).getCadenceStepType(), Interval::PROGRESSIVE);
}

void TstWorkoutActivity::player_cyclingMode_dropsRowingSpmTargets()
{
    bool dropped = false;
    const Workout rowing = workout(Workout::Activity::Rowing, Interval::FLAT, 26).forPlayerMode(false, &dropped);
    QVERIFY(dropped);
    QVERIFY(!rowing.hasCadenceTargets());
}

void TstWorkoutActivity::player_rowingMode_cyclingWithoutCadence_notFlagged()
{
    bool dropped = true;
    workout(Workout::Activity::Cycling, Interval::NONE, 90).forPlayerMode(true, &dropped);
    QVERIFY(!dropped);
}

void TstWorkoutActivity::zwo_rowSportType_isRowing()
{
    const QByteArray zwo = R"(<workout_file>
  <name>Row 4x500</name>
  <sportType>row</sportType>
  <workout><SteadyState Duration="300" Power="0.7"/></workout>
</workout_file>)";
    const Workout imported = ImporterWorkoutZwo::importFromByteArray(zwo, QString());
    QCOMPARE(imported.getNbInterval(), 1);
    QCOMPARE(imported.getActivity(), Workout::Activity::Rowing);
}

void TstWorkoutActivity::zwo_bikeOrMissingSportType_isCycling()
{
    const QByteArray bike = R"(<workout_file><name>Bike</name><sportType>bike</sportType>
  <workout><SteadyState Duration="300" Power="0.7"/></workout></workout_file>)";
    const QByteArray none = R"(<workout_file><name>None</name>
  <workout><SteadyState Duration="300" Power="0.7"/></workout></workout_file>)";
    QCOMPARE(ImporterWorkoutZwo::importFromByteArray(bike, QString()).getActivity(), Workout::Activity::Cycling);
    QCOMPARE(ImporterWorkoutZwo::importFromByteArray(none, QString()).getActivity(), Workout::Activity::Cycling);
}

void TstWorkoutActivity::editorModel_switchesUnitsWithActivity()
{
    IntervalTableModel model;
    model.setListInterval(QList<Interval>{interval(300, Interval::FLAT, 24, 24)});
    const QModelIndex cadence = model.index(0, 3);
    QVERIFY(model.data(cadence, Qt::DisplayRole).toString().endsWith(QStringLiteral("rpm")));
    QVERIFY(model.headerData(3, Qt::Horizontal, Qt::ToolTipRole).toString().contains(QStringLiteral("rpm")));

    QSignalSpy headerChanged(&model, &QAbstractItemModel::headerDataChanged);
    model.setActivity(Workout::Activity::Rowing);
    QCOMPARE(headerChanged.size(), 1);
    QCOMPARE(model.data(cadence, Qt::DisplayRole).toString(), QStringLiteral("24 spm"));
    QVERIFY(model.headerData(3, Qt::Horizontal, Qt::ToolTipRole).toString().contains(QStringLiteral("spm")));

    model.setActivity(Workout::Activity::Cycling);
    QCOMPARE(model.data(cadence, Qt::DisplayRole).toString(), QStringLiteral("24 rpm"));
}

void TstWorkoutActivity::cadenceEditor_rowingUsesSpmAndRange()
{
    CadenceEditor editor;
    editor.setActivity(Workout::Activity::Rowing);
    editor.setInterval(interval(300, Interval::FLAT, 90, 90));   // a cycling value
    auto *start = editor.findChild<QSpinBox*>(QStringLiteral("spinBox_cadenceStart"));
    QVERIFY(start);
    QCOMPARE(start->minimum(), Workout::kRowingSpmMin);
    QCOMPARE(start->maximum(), Workout::kRowingSpmMax);
    QCOMPARE(editor.getInterval().getCadence_start(), Workout::kRowingSpmMax);   // clamped
    QCOMPARE(editor.findChild<QLabel*>(QStringLiteral("label_cadenceRpmTxt"))->text(), QStringLiteral("spm"));

    CadenceEditor cyclingEditor;
    cyclingEditor.setActivity(Workout::Activity::Cycling);
    cyclingEditor.setInterval(interval(300, Interval::FLAT, 90, 90));
    QCOMPARE(cyclingEditor.findChild<QLabel*>(QStringLiteral("label_cadenceRpmTxt"))->text(), QStringLiteral("rpm"));
    QCOMPARE(cyclingEditor.getInterval().getCadence_start(), 90);
}

QTEST_MAIN(TstWorkoutActivity)
#include "tst_workout_activity.moc"
