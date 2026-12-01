#ifndef ACHIEVEMENT_H
#define ACHIEVEMENT_H

#include <QList>
#include <QMetaType>
#include <QString>


/// Used to encapsulate Achievement Name, Description and Icon
/// Check for completion is to be coded elswhere
///
class Achievement
{
public:
    ~Achievement();
    Achievement() {}
    Achievement(int idDB, QString name, QString description, QString iconUrl);



    int getId() const;
    QString getName() const;
    QString getDescription() const;
    QString getIconUrl() const;
    bool isCompleted() const;

    void setCompleted(bool completed);

    /// Achievements sharing a non-empty record key are successive values of one
    /// record (e.g. the 5 s power best); only the latest is worth listing.
    QString recordKey() const { return m_recordKey; }
    void setRecordKey(const QString &key) { m_recordKey = key; }





private:

    int idDB;
    QString name;
    QString description;
    // Icon url to load the pixmap later when we need to show it
    QString iconUrl;
    // true if achievement already completed (to save checks)
    bool completed;
    QString m_recordKey;
};
Q_DECLARE_METATYPE(Achievement)

/// Appends \a achievement, dropping an earlier entry of the same record.
void addOrReplaceRecord(QList<Achievement> &list, const Achievement &achievement);

#endif // ACHIEVEMENT_H
