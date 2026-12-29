#ifndef APPTHEME_H
#define APPTHEME_H

#include <QApplication>
#include <QGuiApplication>
#include <QStyleHints>
#include <QString>
#include <QColor>
#include <QPainter>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleFactory>
#include <QStyleOption>

#ifdef Q_OS_WASM
#include <emscripten.h>
#endif

/// Manages the two built-in application stylesheets (Light / Dark)
/// and the automatic "System" mode that tracks the OS colour scheme.
///
/// Usage:
///   AppTheme::apply(qApp, static_cast<AppTheme::Mode>(account->app_theme));
/// Fusion (the style on Linux) draws a checkbox's and a radio button's edge a
/// shade darker than the window: on the dark theme an empty box all but
/// vanished, and on the light one it reached 1.65:1. This draws an edge over
/// Fusion's that stands out 3:1 from either window (WCAG, for controls).
class FusionEdgeStyle : public QProxyStyle
{
public:
    using QProxyStyle::QProxyStyle;

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget = nullptr) const override
    {
        QProxyStyle::drawPrimitive(element, option, painter, widget);
        if ((element != PE_IndicatorCheckBox && element != PE_IndicatorRadioButton) || !option || !painter)
            return;
        const bool dark = option->palette.color(QPalette::Window).lightness() < 128;
        const bool enabled = option->state.testFlag(State_Enabled);
        const QColor edgeColour = dark ? (enabled ? QColor(150, 150, 150) : QColor(88, 88, 88))
                                       : (enabled ? QColor(133, 133, 133) : QColor(192, 192, 192));
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setPen(QPen(edgeColour, 1.0));
        painter->setBrush(Qt::NoBrush);
        const QRectF edge = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        if (element == PE_IndicatorRadioButton)
            painter->drawEllipse(edge);
        else
            painter->drawRoundedRect(edge, 2.0, 2.0);
        painter->restore();
    }
};

class AppTheme : public QObject
{
    Q_OBJECT
public:
    enum Mode { Light = 0, Dark = 1, System = 2 };

    /// Resolve System mode to the actual Light/Dark mode based on the OS.
    static Mode resolveMode(Mode mode)
    {
        if (mode != System)
            return mode;
#if defined(Q_OS_WASM)
        // In the browser, read the CSS prefers-color-scheme media query.
        // Returns 1 when the user's browser/OS prefers dark, 0 otherwise.
        const int prefersDark = emscripten_run_script_int(
            "(window.matchMedia && "
            "window.matchMedia('(prefers-color-scheme: dark)').matches) ? 1 : 0");
        return prefersDark ? Dark : Light;
#elif QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        return (QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark)
               ? Dark : Light;
#else
        // Qt < 6.5 has no QStyleHints::colorScheme(). This palette-lightness
        // heuristic does NOT read the GNOME/KDE color-scheme preference under
        // xcb (the palette is the generic light Fusion palette regardless of
        // the desktop's dark-mode setting), so "System" will usually resolve
        // to Light here. Reliable detection requires Qt 6.5+; this is left
        // as-is pending the Qt 6 migration. Users can still pick Dark/Light
        // explicitly in Preferences.
        const QColor bg = QGuiApplication::palette().color(QPalette::Window);
        return (bg.lightness() < 128) ? Dark : Light;
#endif
    }

    /// Apply the stylesheet for the given mode to the application.
    static void apply(QApplication *app, Mode mode)
    {
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0) && !defined(Q_OS_WASM)
        // The native style (Windows 11 above all) draws its controls for the
        // scheme it is told, not for the palette: an empty checkbox drawn for
        // a light window was all but invisible on the dark one. Unknown
        // follows the system again (and must be set before resolving System).
        QGuiApplication::styleHints()->setColorScheme(mode == Dark    ? Qt::ColorScheme::Dark
                                                      : mode == Light ? Qt::ColorScheme::Light
                                                                      : Qt::ColorScheme::Unknown);
#endif
        // The scheme change reloads the desktop's fonts for labels and buttons.
        app->setFont(app->font());
        const Mode resolved = resolveMode(mode);
        installEdgeStyle(app);

        // Force an explicit palette for the chosen mode. Without this the app
        // inherits the OS palette: under an OS dark theme, "Light" mode would
        // render dark/light text from the dark palette (washed-out main window,
        // fully-dark dialogs that set no background of their own), because our
        // stylesheets only set backgrounds for a few named widgets and trust
        // the palette for everything else.
        app->setPalette(resolved == Dark ? darkPalette() : lightPalette());

        if (resolved == Dark) {
            app->setStyleSheet(darkStylesheet());
        } else {
            // Restore the original z_stylesheet-based light theme, plus a few
            // control rules the base sheet lacks (the unstyled native checkbox
            // indicator is nearly invisible against light backgrounds, and
            // menus need an explicit light look for good contrast).
            const QString base = qApp->property("lightStylesheet").toString();
            app->setStyleSheet((base.isEmpty() ? lightStylesheet() : base)
                               + lightControlsStylesheet());
        }
    }

    /// Extra light-mode rules for controls the base light sheet does not style.
    /// No checkbox/radio indicator rules here on purpose: with the explicit
    /// light palette set in apply(), Qt's native style draws proper checkboxes
    /// (real checkmark). We only restyle the menu for consistent contrast.
    static QString lightControlsStylesheet()
    {
        return QStringLiteral(
"QMenu { background-color: #ffffff; color: #202020; border: 1px solid #b0b0b0; }"
"QMenu::item:selected { background-color: #4a7ab5; color: white; }"
        );
    }

    /// Once, before the palette (a new style resets it): Fusion gets visible
    /// checkbox and radio edges. The style is read with no stylesheet
    /// on, since a stylesheet wraps it and hides its name.
    // NOLINTBEGIN(clang-analyzer-cplusplus.NewDeleteLeaks): the application owns its style
    static void installEdgeStyle(QApplication *app)
    {
        static bool done = false;
        if (done)
            return;
        done = true;
        const QString sheet = app->styleSheet();
        if (!sheet.isEmpty())
            app->setStyleSheet(QString());
        if (app->style()->name().compare(QStringLiteral("fusion"), Qt::CaseInsensitive) == 0)
            app->setStyle(new FusionEdgeStyle(QStyleFactory::create(QStringLiteral("fusion"))));
        if (!sheet.isEmpty())
            app->setStyleSheet(sheet);
    }
    // NOLINTEND(clang-analyzer-cplusplus.NewDeleteLeaks)

    /// Standard light palette (independent of the OS colour scheme).
    static QPalette lightPalette()
    {
        QPalette p;
        const QColor window(240, 240, 240);
        const QColor base(255, 255, 255);
        const QColor text(20, 20, 20);
        const QColor button(240, 240, 240);
        const QColor highlight(74, 122, 181);
        p.setColor(QPalette::Window, window);
        p.setColor(QPalette::WindowText, text);
        p.setColor(QPalette::Base, base);
        p.setColor(QPalette::AlternateBase, QColor(247, 247, 247));
        p.setColor(QPalette::Text, text);
        p.setColor(QPalette::Button, button);
        p.setColor(QPalette::ButtonText, text);
        p.setColor(QPalette::ToolTipBase, base);
        p.setColor(QPalette::ToolTipText, text);
        p.setColor(QPalette::PlaceholderText, QColor(120, 120, 120));
        p.setColor(QPalette::Link, QColor(0x0b, 0x57, 0xd0));
        p.setColor(QPalette::LinkVisited, QColor(0x6b, 0x3f, 0xa0));
        p.setColor(QPalette::Highlight, highlight);
        p.setColor(QPalette::HighlightedText, Qt::white);
        p.setColor(QPalette::Disabled, QPalette::Text, QColor(150, 150, 150));
        p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(150, 150, 150));
        p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(150, 150, 150));
        return p;
    }

    /// Standard dark palette (independent of the OS colour scheme), matched to
    /// the colours used in darkStylesheet().
    static QPalette darkPalette()
    {
        QPalette p;
        const QColor window(43, 43, 43);
        const QColor base(46, 46, 46);
        const QColor text(224, 224, 224);
        const QColor button(61, 61, 61);
        const QColor highlight(74, 122, 181);
        p.setColor(QPalette::Window, window);
        p.setColor(QPalette::WindowText, text);
        p.setColor(QPalette::Base, base);
        p.setColor(QPalette::AlternateBase, QColor(51, 51, 51));
        p.setColor(QPalette::Text, text);
        p.setColor(QPalette::Button, button);
        p.setColor(QPalette::ButtonText, text);
        p.setColor(QPalette::ToolTipBase, QColor(58, 58, 58));
        p.setColor(QPalette::ToolTipText, text);
        p.setColor(QPalette::PlaceholderText, QColor(140, 140, 140));
        p.setColor(QPalette::Link, QColor(0x6e, 0xa8, 0xfe));
        p.setColor(QPalette::LinkVisited, QColor(0xb3, 0x9d, 0xf5));
        p.setColor(QPalette::Highlight, highlight);
        p.setColor(QPalette::HighlightedText, Qt::white);
        p.setColor(QPalette::Disabled, QPalette::Text, QColor(119, 119, 119));
        p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(119, 119, 119));
        p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(119, 119, 119));
        return p;
    }

    /// The existing (unchanged) light stylesheet.
    static QString lightStylesheet()
    {
        return QStringLiteral(
"QMainWindow#MainWindow {"
"  background: qlineargradient(spread:pad, x1:0, y1:0, x2:1, y2:0, stop:0 #2a2a2a, stop:1.0 #4b4b4b);"
"}"
"QLabel#label_headerMain { color: white; }"
"QWidget#widget_fancyMenu {"
"  border: 1px solid #313131;"
"}"
"QWidget#tab_workout1, #tab_workout2, #tab_profile1, #tab_achiev1, #tableView_workout,"
"  #tab_create {"
"  background-color: #f0f0f0;"
"}"
"QTableView#tableView_workout {"
"  gridline-color: gray;"
"}"
"QSplitter::handle {"
"  background-color: qlineargradient(spread:pad, x1:0, y1:0, x2:1, y2:0,"
"    stop:0 rgba(101,104,113,255), stop:0.5 rgba(101,104,113,235), stop:1.0 rgba(101,104,113,255));"
"}"
"QPushButton.boutonLogin {"
"  font: bold; color: white; background-color: #5cb85c;"
"  border: 2px solid #4cae4c; border-radius: 3px; padding: 5px; min-width: 80px;"
"}"
"QPushButton.boutonLogin:hover { background-color: #47a447; border: 2px solid #398439; }"
"QPushButton.boutonLogin:pressed { border: 3px solid #398439; }"
"QLabel.labelImageHr      { image: url(:/image/icon/heart2); }"
"QLabel.labelImagePower   { image: url(:/image/icon/power2); }"
"QLabel.labelImageCadence { image: url(:/image/icon/crank2); }"
"QLabel.labelImageCalories{ image: url(:/image/icon/burn); }"
"QLabel.label_clockgreen  { image: url(:/image/icon/clock_green); }"
"QLabel.label_clockorange { image: url(:/image/icon/clock_orange); }"
        );
    }

    /// Dark variant: darkens the content-area tabs, dialogs, and standard
    /// controls while keeping the existing dark chrome untouched.
    static QString darkStylesheet()
    {
        return QStringLiteral(
// ── Main window chrome (same as light) ──────────────────────────────────
"QMainWindow#MainWindow {"
"  background: qlineargradient(spread:pad, x1:0, y1:0, x2:1, y2:0, stop:0 #1a1a1a, stop:1.0 #2e2e2e);"
"}"
"QLabel#label_headerMain { color: white; }"
"QWidget#widget_fancyMenu { border: 1px solid #313131; }"
// ── Content tab areas ────────────────────────────────────────────────────
"QWidget#tab_workout1, #tab_workout2, #tab_profile1, #tab_achiev1, #tableView_workout,"
"  #tab_create {"
"  background-color: #242424;"
"}"
// ── General widget defaults ──────────────────────────────────────────────
"QWidget { background-color: #2b2b2b; color: #e0e0e0; }"
"QDialog { background-color: #2b2b2b; color: #e0e0e0; }"
// ── Always-dark in-workout toolbar ────────────────────────────────────────
// TopMenuWorkout (#widget_topMenu) carries its own black chrome, but the
// blanket "QWidget { background-color:#2b2b2b }" above outranks that child
// widget's own stylesheet (an application-level stylesheet takes priority over
// a widget-level one), so the bar renders dark-grey in Dark mode while it is
// black in Light mode (which has no blanket rule). Re-assert black here, in
// the same stylesheet, where the id/descendant selectors win normally.
"#widget_topMenu, #widget_topMenu QFrame { background-color: #000000; }"
"QGroupBox { color: #e0e0e0; border: 1px solid #444; border-radius: 4px; margin-top: 8px; padding-top: 4px; }"
"QGroupBox::title { subcontrol-origin: margin; left: 8px; color: #ccc; }"
"QLabel { color: #e0e0e0; background-color: transparent; }"
"QLineEdit, QTextEdit, QPlainTextEdit {"
"  background-color: #3a3a3a; color: #e0e0e0; border: 1px solid #555; border-radius: 3px;"
"}"
"QLineEdit:focus, QTextEdit:focus { border: 1px solid #5a9fd4; }"
"QComboBox {"
"  background-color: #3a3a3a; color: #e0e0e0; border: 1px solid #555; border-radius: 3px; padding: 2px 4px;"
"}"
"QComboBox QAbstractItemView {"
"  background-color: #3a3a3a; color: #e0e0e0; selection-background-color: #4a7ab5;"
"}"
// No QSpinBox rule on purpose. Styling the base switches the spin box to CSS
// box rendering, and on the Windows style that collapses the down-button to ~0
// height (you can step up but not down). With the explicit dark palette set in
// apply(), Qt's native style already draws a correct dark spin box - with native,
// properly sized, clickable up/down arrows on every platform. (Same reasoning as
// the QCheckBox::indicator note below.)
"QPushButton {"
"  background-color: #3d3d3d; color: #e0e0e0; border: 1px solid #555; border-radius: 3px; padding: 4px 10px;"
"}"
"QPushButton:hover { background-color: #4a4a4a; }"
"QPushButton:pressed { background-color: #2a2a2a; }"
"QPushButton:disabled { color: #777; border-color: #444; }"
"QPushButton.boutonLogin {"
"  font: bold; color: white; background-color: #4a8f4a;"
"  border: 2px solid #3a7f3a; border-radius: 3px; padding: 5px; min-width: 80px;"
"}"
"QPushButton.boutonLogin:hover { background-color: #3a7f3a; }"
"QCheckBox { color: #e0e0e0; }"
// No QCheckBox::indicator rule on purpose: with the explicit dark palette set
// in apply(), Qt's native style draws a correct dark checkbox (real checkmark).
// Styling the indicator here would force CSS box rendering app-wide — which is
// what previously broke the light-mode checkbox.
"QTabWidget::pane { border: 1px solid #444; background: #2b2b2b; }"
"QTabBar::tab { background: #3a3a3a; color: #ccc; border: 1px solid #444; padding: 6px 12px; }"
"QTabBar::tab:selected { background: #2b2b2b; color: white; border-bottom: none; }"
"QTabBar::tab:hover { background: #444; }"
"QTableView, QListView, QTreeView {"
"  background-color: #2e2e2e; alternate-background-color: #333; color: #e0e0e0;"
"  gridline-color: #444; selection-background-color: #4a7ab5; selection-color: white;"
"}"
"QHeaderView::section {"
"  background-color: #3a3a3a; color: #ccc; border: 1px solid #444; padding: 4px;"
"}"
"QScrollBar:vertical, QScrollBar:horizontal {"
"  background: #2e2e2e; width: 10px; height: 10px; border: none;"
"}"
"QScrollBar::handle:vertical, QScrollBar::handle:horizontal {"
"  background: #555; border-radius: 5px; min-height: 20px;"
"}"
"QScrollBar::handle:hover { background: #777; }"
"QScrollBar::add-line, QScrollBar::sub-line { height: 0px; width: 0px; }"
"QToolTip { background-color: #3a3a3a; color: #e0e0e0; border: 1px solid #555; }"
"QMenuBar { background-color: #2b2b2b; color: #e0e0e0; }"
"QMenuBar::item:selected { background: #3d3d3d; }"
"QMenu { background-color: #2b2b2b; color: #e0e0e0; border: 1px solid #555; }"
"QMenu::item:selected { background: #4a7ab5; }"
"QStatusBar { background-color: #2b2b2b; color: #aaa; }"
"QSplitter::handle { background: #444; }"
"QTableView#tableView_workout { gridline-color: #444; }"
"QLabel.labelImageHr      { image: url(:/image/icon/heart2); }"
"QLabel.labelImagePower   { image: url(:/image/icon/power2); }"
"QLabel.labelImageCadence { image: url(:/image/icon/crank2); }"
"QLabel.labelImageCalories{ image: url(:/image/icon/burn); }"
"QLabel.label_clockgreen  { image: url(:/image/icon/clock_green); }"
"QLabel.label_clockorange { image: url(:/image/icon/clock_orange); }"
        );
    }
};

#endif // APPTHEME_H
