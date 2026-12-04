#include "stravarelink.h"

#include "account.h"
#include "app_settings.h"
#include "logger.h"
#include "setting_keys.h"

#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>

namespace StravaRelink {

void linkLost(QWidget *parent, const std::function<void()> &linkAgain)
{
    Account *account = qApp->property("Account").value<Account *>();
    if (account) {
        account->strava_access_token.clear();
        account->strava_refresh_token.clear();
        account->strava_token_expires_at = 0;
        account->saveStravaCredentials();
    }
    LOG_WARN("Strava", QStringLiteral("Strava refused the saved link; it was cleared, the user needs to link again"));

    QSettings settings;
    if (AppSettings::read(settings, SettingKeys::Account::StravaRelinkNoticeShown))
        return;
    AppSettings::write(settings, SettingKeys::Account::StravaRelinkNoticeShown, true);

    auto *box = new QMessageBox(QMessageBox::Information, QObject::tr("Link Strava again"),
                                QObject::tr("Strava no longer accepts this computer's link to your account."),
                                QMessageBox::NoButton, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::RichText);
    box->setInformativeText(
        QObject::tr("<p>This happens when Strava is unlinked on another computer or on strava.com, or when Strava "
                    "changes how apps connect. Link it again to keep uploading your rides; this ride goes up "
                    "right after.</p>"
                    "<p>Still not working? Please <a href=\"%1\">report it on GitHub</a> and attach your log "
                    "file:<br><code>%2</code></p>"
                    "<p>Thanks for helping this open-source project!</p>")
            .arg(QString::fromLatin1(kReportIssueUrl),
                 QDir::toNativeSeparators(Logger::instance().logFilePath()).toHtmlEscaped()));
    box->setTextInteractionFlags(Qt::TextBrowserInteraction);
    if (auto *label = box->findChild<QLabel *>(QStringLiteral("qt_msgbox_informativelabel")))
        label->setOpenExternalLinks(true);
    QPushButton *link = box->addButton(QObject::tr("Link Strava"), QMessageBox::AcceptRole);
    box->addButton(QObject::tr("Later"), QMessageBox::RejectRole);
    box->setDefaultButton(link);
    QObject::connect(box, &QMessageBox::buttonClicked, box, [link, linkAgain](QAbstractButton *button) {
        if (button == link && linkAgain)
            linkAgain();
    });
    box->open();
}

void linked()
{
    QSettings settings;
    AppSettings::write(settings, SettingKeys::Account::StravaRelinkNoticeShown, false);
}

} // namespace StravaRelink
