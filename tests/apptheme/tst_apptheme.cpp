#include <QtTest>
#include <cmath>
#include <QApplication>
#include <QRegularExpression>
#include <QStyleOptionButton>
#include <QRadioButton>
#include <QCheckBox>

#include "apptheme.h"

// Unit tests for the AppTheme dark/light theming helper (issue #151).
class TstAppTheme : public QObject
{
    Q_OBJECT

private slots:
    void resolveMode_explicitModesPassThrough();
    void apply_setsNonEmptyStylesheet();
    void apply_lightAndDarkDiffer();
    void darkStylesheet_hasDarkWindowBackground();
    void stylesheets_containNoInvalidColours();
    void links_readableInBothThemes();
    void emptyIndicators_visibleInBothThemes();
};

// Explicit Light/Dark must resolve to themselves (only System is OS-dependent).
void TstAppTheme::resolveMode_explicitModesPassThrough()
{
    QCOMPARE(AppTheme::resolveMode(AppTheme::Light), AppTheme::Light);
    QCOMPARE(AppTheme::resolveMode(AppTheme::Dark),  AppTheme::Dark);
}

void TstAppTheme::apply_setsNonEmptyStylesheet()
{
    AppTheme::apply(qApp, AppTheme::Dark);
    QVERIFY(!qApp->styleSheet().isEmpty());

    AppTheme::apply(qApp, AppTheme::Light);
    QVERIFY(!qApp->styleSheet().isEmpty());
}

void TstAppTheme::apply_lightAndDarkDiffer()
{
    AppTheme::apply(qApp, AppTheme::Light);
    const QString light = qApp->styleSheet();

    AppTheme::apply(qApp, AppTheme::Dark);
    const QString dark = qApp->styleSheet();

    QVERIFY2(light != dark, "Light and Dark stylesheets should not be identical");
}

void TstAppTheme::darkStylesheet_hasDarkWindowBackground()
{
    // The dark theme sets a dark default widget background (#2b2b2b).
    const QString dark = AppTheme::darkStylesheet();
    QVERIFY(dark.contains(QStringLiteral("#2b2b2b")));
}

// Every #rrggbb / rgb()/rgba() literal in both stylesheets must parse to a
// valid QColor — guards against typos that would render as invalid/transparent.
void TstAppTheme::stylesheets_containNoInvalidColours()
{
    const QStringList sheets{ AppTheme::lightStylesheet(), AppTheme::darkStylesheet() };

    QRegularExpression hexRe(QStringLiteral("#[0-9a-fA-F]{6}\\b"));
    QRegularExpression rgbRe(QStringLiteral("rgba?\\(([^)]*)\\)"));

    for (const QString &sheet : sheets) {
        auto hexIt = hexRe.globalMatch(sheet);
        while (hexIt.hasNext()) {
            const QString hex = hexIt.next().captured(0);
            QVERIFY2(QColor(hex).isValid(), qPrintable("Invalid hex colour: " + hex));
        }

        auto rgbIt = rgbRe.globalMatch(sheet);
        while (rgbIt.hasNext()) {
            const QStringList parts = rgbIt.next().captured(1).split(QLatin1Char(','), Qt::SkipEmptyParts);
            QVERIFY2(parts.size() == 3 || parts.size() == 4,
                     "rgb()/rgba() must have 3 or 4 components");
            for (int i = 0; i < parts.size(); ++i) {
                bool ok = false;
                const int v = parts.at(i).trimmed().toInt(&ok);
                QVERIFY(ok);
                QVERIFY(v >= 0 && v <= 255);
            }
        }
    }
}


namespace {
double luminance(const QColor &colour)
{
    auto channel = [](double value) { return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4); };
    return 0.2126 * channel(colour.redF()) + 0.7152 * channel(colour.greenF()) + 0.0722 * channel(colour.blueF());
}
double contrast(const QColor &a, const QColor &b)
{
    const double lighter = std::max(luminance(a), luminance(b));
    const double darker = std::min(luminance(a), luminance(b));
    return (lighter + 0.05) / (darker + 0.05);
}
} // namespace

// Links (Intervals.icu settings, Register here...) must stand out from the
// window in both themes: WCAG AA asks 4.5:1 for text.
void TstAppTheme::links_readableInBothThemes()
{
    for (const AppTheme::Mode mode : {AppTheme::Light, AppTheme::Dark}) {
        AppTheme::apply(qApp, mode);
        const QPalette palette = qApp->palette();
        for (const QPalette::ColorRole role : {QPalette::Link, QPalette::LinkVisited})
            QVERIFY2(contrast(palette.color(role), palette.color(QPalette::Window)) >= 4.5,
                     qPrintable(QStringLiteral("mode %1 role %2: %3 on %4").arg(int(mode)).arg(int(role))
                                    .arg(palette.color(role).name(), palette.color(QPalette::Window).name())));
    }
}


// An empty checkbox or radio button must show its edge against the window in
// both themes, with the style the platform draws (Fusion on Linux,
// Windows 11): WCAG asks 3:1 for the parts of a control. Switching
// theme after the style exists, as Preferences does.
void TstAppTheme::emptyIndicators_visibleInBothThemes()
{
#ifdef Q_OS_MACOS
    // The native macOS style draws Apple's own faint dark-mode box (about 1.4:1),
    // left as the platform draws it.
    QSKIP("macOS draws its own native checkboxes");
#endif
    for (const AppTheme::Mode mode : {AppTheme::Dark, AppTheme::Light, AppTheme::Dark}) {
        AppTheme::apply(qApp, mode);
        const QColor window = qApp->palette().color(QPalette::Window);
        QCheckBox checkBox(QStringLiteral("Force window to stay on top"));
        QRadioButton radio(QStringLiteral("Radio"));
        for (QAbstractButton *button : {static_cast<QAbstractButton *>(&checkBox), static_cast<QAbstractButton *>(&radio)}) {
            button->setAutoFillBackground(true);
            button->resize(button->sizeHint());
            button->ensurePolished();
            QStyleOptionButton option;
            option.initFrom(button);
            const bool isRadio = button == &radio;
            const QRect indicator = button->style()->subElementRect(isRadio ? QStyle::SE_RadioButtonIndicator
                                                                            : QStyle::SE_CheckBoxIndicator,
                                                                    &option, button);
            const QImage image = button->grab().toImage();
            const qreal ratio = image.devicePixelRatio();
            const QRect pixels(QPoint(qFloor(indicator.left() * ratio), qFloor(indicator.top() * ratio)),
                               QPoint(qCeil(indicator.right() * ratio), qCeil(indicator.bottom() * ratio)));
            double best = 1.0;
            for (int y = std::max(0, pixels.top()); y <= std::min(image.height() - 1, pixels.bottom()); ++y)
                for (int x = std::max(0, pixels.left()); x <= std::min(image.width() - 1, pixels.right()); ++x)
                    best = std::max(best, contrast(image.pixelColor(x, y), window));
            QVERIFY2(best >= 3.0, qPrintable(QStringLiteral("%1 %2 with %3: edge contrast %4 on %5")
                                                 .arg(mode == AppTheme::Dark ? QStringLiteral("dark") : QStringLiteral("light"),
                                                      isRadio ? QStringLiteral("radio") : QStringLiteral("checkbox"),
                                                      qApp->style()->name())
                                                 .arg(best, 0, 'f', 2)
                                                 .arg(window.name())));
        }
    }
}

QTEST_MAIN(TstAppTheme)
#include "tst_apptheme.moc"
