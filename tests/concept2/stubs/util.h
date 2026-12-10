// Test-only util.h: the real one pulls in QWT. FitActivityCreator only needs
// the History folder and the file-name cleaner.
#ifndef UTIL_H
#define UTIL_H

#include <QDir>
#include <QRegularExpression>
#include <QString>

class Util
{
public:
    static QString getSystemPathHistory()
    {
        const QString path = QDir::temp().absoluteFilePath(QStringLiteral("mt_concept2_tests_history"));
        QDir().mkpath(path);
        return path;
    }
    static QString cleanForOsSaving(QString toClean)
    {
        toClean.remove(QRegularExpression(QStringLiteral("[^\\w ]")));
        return toClean;
    }
};

#endif // UTIL_H
