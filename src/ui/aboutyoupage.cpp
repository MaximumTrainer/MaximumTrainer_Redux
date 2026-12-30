#include "aboutyoupage.h"

#include "config_defaults.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>

namespace {
constexpr double kPoundsPerKg = 2.20462;
constexpr int kKnowsFtp = -1;
} // namespace

int AboutYouPage::guessedFtp(Riding riding, double weightKg)
{
    double wattsPerKg = 0.0;
    switch (riding) {
    case Riding::New:       wattsPerKg = 1.5; break;
    case Riding::Sometimes: wattsPerKg = 2.0; break;
    case Riding::EveryWeek: wattsPerKg = 2.6; break;
    case Riding::Often:     wattsPerKg = 3.2; break;
    }
    return static_cast<int>(std::lround(wattsPerKg * weightKg / 5.0)) * 5;
}

AboutYouPage::AboutYouPage(QWidget *parent)
    : QWidget(parent), m_weight(new QDoubleSpinBox(this)), m_unit(new QComboBox(this)), m_riding(new QComboBox(this)),
      m_ftp(new QSpinBox(this)), m_note(new QLabel(this))
{
    setObjectName(QStringLiteral("aboutYou"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(48, 24, 48, 24);
    layout->setSpacing(12);
    layout->addStretch(1);

    auto *heading = new QLabel(tr("About you"), this);
    heading->setStyleSheet(QStringLiteral("font-size: 22px; font-weight: bold;"));
    heading->setAlignment(Qt::AlignHCenter);
    layout->addWidget(heading);
    auto *what = new QLabel(tr("<b>FTP</b> is the most power you can hold for about an hour, in watts. "
                               "It sets how hard your workouts are, so they fit you."),
                            this);
    what->setWordWrap(true);
    what->setAlignment(Qt::AlignHCenter);
    layout->addWidget(what);
    layout->addSpacing(8);

    m_weight->setObjectName(QStringLiteral("aboutYouWeight"));
    m_weight->setAccessibleName(tr("Weight"));
    m_weight->setDecimals(0);
    m_weight->setRange(30, 250);
    m_weight->setValue(ConfigDefaults::WeightKg);
    m_unit->setObjectName(QStringLiteral("aboutYouUnit"));
    m_unit->setAccessibleName(tr("Weight unit"));
    m_unit->addItems({tr("kg"), tr("lb")});
    auto *weightRow = new QHBoxLayout();
    weightRow->addWidget(m_weight, 1);
    weightRow->addWidget(m_unit);

    m_riding->setObjectName(QStringLiteral("aboutYouRiding"));
    m_riding->setAccessibleName(tr("Your FTP"));
    m_riding->addItem(tr("I don't know: I'm new to cycling"), static_cast<int>(Riding::New));
    m_riding->addItem(tr("I don't know: I ride now and then"), static_cast<int>(Riding::Sometimes));
    m_riding->addItem(tr("I don't know: I ride every week"), static_cast<int>(Riding::EveryWeek));
    m_riding->addItem(tr("I don't know: I train often, or race"), static_cast<int>(Riding::Often));
    m_riding->addItem(tr("I know my FTP"), kKnowsFtp);
    m_riding->setCurrentIndex(1);
    m_ftp->setObjectName(QStringLiteral("aboutYouFtp"));
    m_ftp->setAccessibleName(tr("FTP in watts"));
    m_ftp->setRange(40, 600);
    m_ftp->setSuffix(tr(" W"));

    auto *form = new QFormLayout();
    form->setVerticalSpacing(12);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->addRow(tr("Weight"), weightRow);
    form->addRow(tr("Your FTP"), m_riding);
    form->addRow(QString(), m_ftp);
    layout->addLayout(form);
    m_note->setWordWrap(true);
    m_note->setAlignment(Qt::AlignHCenter);
    // Two lines whichever note shows: the fields above must not move.
    m_note->setMinimumHeight(2 * m_note->fontMetrics().lineSpacing() + 4);
    layout->addWidget(m_note);

    auto *go = new QPushButton(tr("Continue"), this);
    go->setObjectName(QStringLiteral("aboutYouContinue"));
    go->setDefault(true);
    go->setStyleSheet(QStringLiteral("QPushButton { background-color: #e87722; color: white; border-radius: 4px; padding: 12px 24px;"
                                     " font-weight: bold; font-size: 13px; }"
                                     "QPushButton:hover { background-color: #cf5e0c; } QPushButton:pressed { background-color: #a84a09; }"));
    layout->addWidget(go);
    auto *later = new QLabel(tr("You can change this any time in Settings > Profile."), this);
    later->setAlignment(Qt::AlignHCenter);
    later->setWordWrap(true);
    layout->addWidget(later);
    layout->addStretch(1);

    connect(m_unit, &QComboBox::currentIndexChanged, this, [this](int unit) { setPounds(unit == 1); });
    connect(m_riding, &QComboBox::currentIndexChanged, this, [this]() { showFtp(); });
    connect(m_weight, &QDoubleSpinBox::valueChanged, this, [this]() { showFtp(); });
    connect(go, &QPushButton::clicked, this, &AboutYouPage::done);
    showFtp();
}

double AboutYouPage::weightKg() const
{
    return m_pounds ? m_weight->value() / kPoundsPerKg : m_weight->value();
}

int AboutYouPage::ftpWatts() const
{
    return m_ftp->value();
}

void AboutYouPage::setPounds(bool pounds)
{
    if (pounds == m_pounds)
        return;
    const double weight = weightKg();
    m_pounds = pounds;
    const double scale = pounds ? kPoundsPerKg : 1.0;
    m_weight->setRange(std::round(30 * scale), std::round(250 * scale));
    m_weight->setValue(std::round(weight * scale));
}

void AboutYouPage::showFtp()
{
    const int riding = m_riding->currentData().toInt();
    const bool known = riding == kKnowsFtp;
    m_ftp->setEnabled(known);
    if (!known)
        m_ftp->setValue(guessedFtp(static_cast<Riding>(riding), weightKg()));
    m_note->setText(known ? tr("The app tells you when your rides show a higher FTP.")
                          : tr("A first guess. The app tells you when your rides show a higher FTP, "
                               "or take the FTP Test in the workout list."));
}
