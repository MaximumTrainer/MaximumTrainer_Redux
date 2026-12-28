#include "usage_stats.h"

#include "setting_keys.h"

#include <QCoreApplication>
#include <QMessageBox>
#include <QPushButton>

namespace UsageStats {

void showNoticeOnce(QWidget *parent)
{
    if (countUrl().isEmpty() || !enabled() || AppSettings::read(SettingKeys::Usage::NoticeShown))
        return;
    auto *box = new QMessageBox(QMessageBox::Information, QCoreApplication::translate("UsageStats", "Anonymous usage counts"),
                                QCoreApplication::translate("UsageStats", "MaximumTrainer now counts which features are used."),
                                QMessageBox::NoButton, parent);
    box->setObjectName(QStringLiteral("usageNotice"));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setInformativeText(QCoreApplication::translate(
        "UsageStats", "It helps us choose what to improve. Only daily totals are kept, such as \"workouts completed on Windows\": "
                      "nothing about you, your rides or your computer.\n\nYou can change this any time in Settings > General."));
    QPushButton *fine = box->addButton(QCoreApplication::translate("UsageStats", "OK"), QMessageBox::AcceptRole);
    QPushButton *off = box->addButton(QCoreApplication::translate("UsageStats", "Turn it off"), QMessageBox::RejectRole);
    box->setDefaultButton(fine);
    QObject::connect(box, &QMessageBox::buttonClicked, box, [off](const QAbstractButton *button) {
        if (button == off)
            setEnabled(false);
        noticeSeen();
    });
    box->open();
}

} // namespace UsageStats
