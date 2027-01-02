// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file panel_chrome.h
/// @brief What a panel shows outside its own area: its status section in the main window's status
///        bar, and its actions in the Log footer row of the page that holds it.
///
/// Owner rulings (2026-11-19): a panel's persistent status, counts and color legends go in the
/// main window's status bar while that panel (or sub-tab) is shown; no panel draws a status bar,
/// status row or "Ready" label of its own. Every page has one footer row, the Log switch at its
/// left and the panel's actions right-aligned as [options and actions] [Back] [Next] [primary]
/// [Cancel]. A wrapper tab (Network Management, Application Management, Email, File Management)
/// shows its active sub-tab's footer actions and status.
///
/// A panel calls PanelChrome::of(this) and fills it; it never builds a footer row or a status
/// label itself. The chrome is active while its owner widget is visible; when several are visible
/// at once (a wrapper's and its sub-tab's), the deepest one wins. Separate-window dialogs and
/// wizards keep their own progress line and do not use this.

#pragma once

#include <QColor>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QWidget>

#include <cstdint>

class QHBoxLayout;
class QPainter;

namespace sak {

/// The dynamic property every footer widget carries: its FooterRole, as an int. The Log footer
/// gate (test_app_theme) reads it to check each row's order.
inline constexpr const char* kFooterRoleProperty = "sakFooterRole";

/// Set to true on a label whose count is part of a control (the "1 of 5" between a paging row's
/// arrows), the one count the status-bar rule lets a panel keep; the count gate in test_app_theme
/// passes a label that carries it, or that sits inside a widget that does.
inline constexpr const char* kCountInControlProperty = "sakCountInControl";

/// One color key in a status section: a dot in @p colour, then @p label.
struct StatusLegendEntry {
    QColor colour;
    QString label;
    QString tool_tip;
};

/// How a status item reads. A warning or an error keeps the color it had in the panel's own status
/// line, so a failed export never reads as a plain message; Normal is the bar's own text color.
enum class StatusTone : std::uint8_t {
    Normal,
    Success,
    Warning,
    Error,
};

/// The color a @p tone item is drawn in on the status bar in the current theme: the theme's
/// success, warning or error text color (each at least 4.5:1 on the bar in both themes), or
/// @p normal for StatusTone::Normal.
[[nodiscard]] QColor statusToneColour(StatusTone tone, const QColor& normal);

/// One compact secondary item in a status section ("Total: 12.4 GB"), shown at the section's
/// right end in the order set.
struct StatusSecondaryItem {
    QString key;
    QString text;
    QString tool_tip;
    StatusTone tone{StatusTone::Normal};
};

/// Where a footer widget sits in the Log footer row. The row orders its widgets by role, in this
/// order, after the stretch: options and panel actions, then Back, Next, the primary action and
/// Cancel (Windows puts Cancel after the primary). Within a role, widgets keep the order added.
enum class FooterRole : std::uint8_t {
    Option,   ///< A setting that applies to the panel's work (check box, "If a name exists" combo)
    Action,   ///< A panel action that is not the step's primary (Settings, View Report, Save)
    Back,     ///< "Back" in a step flow
    Next,     ///< "Next" in a step flow, only where a real next step exists
    Primary,  ///< The page's primary action (Convert All, Flash to Disk)
    Cancel,   ///< Cancel or Stop for the running job
};

/// The status section and footer actions of one panel or sub-tab page. A child of its owner
/// widget; created by of(), destroyed with the owner.
class PanelChrome final : public QObject {
    Q_OBJECT

public:
    /// The chrome of @p owner, created on first use.
    [[nodiscard]] static PanelChrome* of(QWidget* owner);
    /// The chrome of @p owner if it has one, else nullptr.
    [[nodiscard]] static PanelChrome* find(const QWidget* owner);

    /// Deletes the footer container wherever it is shown, so no row keeps a gone panel's buttons.
    ~PanelChrome() override;

    PanelChrome(const PanelChrome&) = delete;
    PanelChrome& operator=(const PanelChrome&) = delete;
    PanelChrome(PanelChrome&&) = delete;
    PanelChrome& operator=(PanelChrome&&) = delete;

    [[nodiscard]] QWidget* owner() const;

    // ---- Status section (the main window's status bar) ----

    /// The one primary item ("251 programs", "C: | 12 items | 3 selected"). It elides last when
    /// the bar is narrow, with the whole text in its tooltip (@p tool_tip, or the text), and is
    /// drawn in @p tone's color.
    void setPrimary(const QString& text,
                    const QString& tool_tip = {},
                    StatusTone tone = StatusTone::Normal);
    /// A compact secondary item, keyed so a panel can update or remove it; empty @p text removes
    /// it. Secondaries drop (all together) before the primary elides.
    void setSecondary(const QString& key,
                      const QString& text,
                      const QString& tool_tip = {},
                      StatusTone tone = StatusTone::Normal);
    /// The color legend: dots with labels, dropped first when the bar is narrow.
    void setLegend(const QList<StatusLegendEntry>& entries);
    /// Removes the primary, every secondary and the legend.
    void clearStatus();

    [[nodiscard]] QString primary() const;
    [[nodiscard]] QString primaryToolTip() const;
    [[nodiscard]] StatusTone primaryTone() const;
    [[nodiscard]] QList<StatusSecondaryItem> secondaries() const;
    [[nodiscard]] QList<StatusLegendEntry> legend() const;
    [[nodiscard]] bool hasStatus() const;

    // ---- Footer actions (the Log footer row of the page that holds the owner) ----

    /// Puts @p widget in the footer row under @p role (see FooterRole). The chrome takes the
    /// widget into its own container, which the nearest footer row above the owner shows while
    /// the owner is the deepest visible chrome under that row's page.
    void addFooterWidget(QWidget* widget, FooterRole role);
    /// The container holding the footer widgets in role order, or nullptr when none were added.
    [[nodiscard]] QWidget* footerActions() const;

    /// Tells the hub when the owner is shown, hidden or given another parent.
    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    /// The primary, a secondary or the legend changed.
    void statusChanged();
    /// A footer widget was added.
    void footerChanged();

private:
    explicit PanelChrome(QWidget* owner);
    void statusWasChanged();
    void createFooterContainer();

    QPointer<QWidget> m_owner;
    QString m_primary;
    QString m_primary_tool_tip;
    StatusTone m_primary_tone{StatusTone::Normal};
    QList<StatusSecondaryItem> m_secondaries;
    QList<StatusLegendEntry> m_legend;
    // A footer row holds the container while it shows it; the row's page may go first.
    QPointer<QWidget> m_footer_actions;
    QHBoxLayout* m_footer_layout{nullptr};
};

/// The chrome whose status the main window shows under @p root: of the chromes on visible widgets
/// at or under @p root, the deepest (one whose owner has no visible chrome owner below it).
/// nullptr when none is visible.
[[nodiscard]] PanelChrome* activePanelChrome(const QWidget* root);

/// Emits activeChromeMayHaveChanged() (coalesced to once per event-loop turn) whenever a chrome
/// is created or destroyed, its owner is shown or hidden, or its status or footer changes. The
/// main window's status strip and every footer row listen to it.
class PanelChromeHub final : public QObject {
    Q_OBJECT

public:
    [[nodiscard]] static PanelChromeHub* instance();
    void notify();

Q_SIGNALS:
    void activeChromeMayHaveChanged();

private:
    PanelChromeHub() = default;
    bool m_pending{false};
};

/// The main window's status-bar section for the active chrome: the primary (eliding), the legend
/// dots after it, and the secondaries at its right end. Budget: when narrow the legend drops
/// first, then the secondaries; the primary elides last, in its middle (a path keeps its drive
/// and its last folder, a summary its first and last counts). Every item's full text is in its
/// tooltip, and the section's tooltip holds all of it. Its accessible name is "Panel status".
class PanelStatusStrip final : public QWidget {
    Q_OBJECT

public:
    explicit PanelStatusStrip(QWidget* parent = nullptr);

    /// Shows @p chrome's status (nullptr: shows nothing).
    void showChrome(PanelChrome* chrome);
    [[nodiscard]] PanelChrome* chrome() const;

    [[nodiscard]] bool legendShown() const;
    [[nodiscard]] bool secondariesShown() const;
    /// The primary text as drawn (elided when narrow).
    [[nodiscard]] QString displayedPrimary() const;

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void resizeEvent(QResizeEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    bool event(QEvent* event) override;

private:
    void relayout();
    void refreshToolTip();
    /// The space between the primary and the legend: none when there is no primary.
    [[nodiscard]] int legendGap() const;
    [[nodiscard]] int legendWidth() const;
    [[nodiscard]] int secondariesWidth() const;
    [[nodiscard]] int stripHeight() const;
    void paintLegend(QPainter& painter, int left) const;
    void paintSecondaries(QPainter& painter) const;

    QPointer<PanelChrome> m_chrome;
    QMetaObject::Connection m_status_connection;
    bool m_legend_shown{true};
    bool m_secondaries_shown{true};
    QString m_displayed_primary;
    QRect m_primary_rect;
};

/// The right-hand part of a Log footer row (made by addLogFooter): shows the footer actions of
/// the deepest visible chrome whose nearest footer row is this one.
class PanelFooterHost final : public QWidget {
    Q_OBJECT

public:
    explicit PanelFooterHost(QWidget* parent = nullptr);
    /// Hands each container it holds back to its panel, which may outlive the row's page.
    ~PanelFooterHost() override;

    PanelFooterHost(const PanelFooterHost&) = delete;
    PanelFooterHost& operator=(const PanelFooterHost&) = delete;
    PanelFooterHost(PanelFooterHost&&) = delete;
    PanelFooterHost& operator=(PanelFooterHost&&) = delete;

    /// The chrome whose footer actions are shown, or nullptr.
    [[nodiscard]] PanelChrome* shownChrome() const;

private:
    void refresh();
    [[nodiscard]] PanelChrome* chooseChrome() const;
    void showContainer(QWidget* container);

    QPointer<PanelChrome> m_shown;
    QHBoxLayout* m_layout{nullptr};
};

}  // namespace sak
