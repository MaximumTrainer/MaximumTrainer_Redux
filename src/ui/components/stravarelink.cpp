#include "stravarelink.h"

#include "account.h"
#include "app_settings.h"
#include "logger.h"
#include "setting_keys.h"

#include <QDir>
#include <QLabel>
#include <QMessageBox>
#include <QSettings>

namespace StravaRelink {

bool showOnceAtStartup(QWidget *parent, const Account &account)
{
    QSettings settings;
    if (AppSettings::read(settings, SettingKeys::Account::StravaRelinkNoticeShown))
        return false;
    AppSettings::write(settings, SettingKeys::Account::StravaRelinkNoticeShown, true);
    if (account.strava_access_token.isEmpty() && account.strava_refresh_token.isEmpty())
        return false;   // not using Strava: linking later gets the new link anyway

    auto *box = new QMessageBox(QMessageBox::Information, QObject::tr("Strava: please link again"),
                                QObject::tr("If you upload your rides to Strava, please unlink and link it again."),
                                QMessageBox::Ok, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::RichText);
    box->setInformativeText(
        QObject::tr("<p>Strava changed how apps connect. In <b>Settings &gt; Accounts</b>, click <b>Unlink</b> "
                    "next to Strava, then link it again. Unlinking on one computer ends the link on your other "
                    "computers too, so link again on each of them.</p>"
                    "<p>Still not working? Please <a href=\"%1\">report it on GitHub</a> and attach your log "
                    "file:<br><code>%2</code></p>"
                    "<p>Thanks for helping this open-source project!</p>")
            .arg(QString::fromLatin1(kReportIssueUrl),
                 QDir::toNativeSeparators(Logger::instance().logFilePath()).toHtmlEscaped()));
    if (auto *label = box->findChild<QLabel *>(QStringLiteral("qt_msgbox_informativelabel"))) {
        label->setTextInteractionFlags(Qt::TextBrowserInteraction);
        label->setOpenExternalLinks(true);
    }
    box->open();
    return true;
}

} // namespace StravaRelink
