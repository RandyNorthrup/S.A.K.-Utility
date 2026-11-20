// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file multi_select_menu.h
/// @brief A menu of check-box toggles that stays open while they are toggled, and the count of
///        what is checked on the button that opens it.
///
/// Owner ruling (2026-11-20): a menu whose checkable entries choose several things at once (the
/// Regex Patterns menu, a column or section chooser) shows each entry as a check box, empty when
/// off, and stays open while entries are toggled; Esc, a click outside it or its button closes it.
/// The button that opens it reads "Regex Patterns (2)" while two are checked, "Regex Patterns"
/// while none are. An exclusive choice (a radio group, a sort order) is not one of these.

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>

class QAbstractButton;
class QAction;
class QEvent;
class QMenu;

namespace sak {

/// Set to true on a multi-select menu. The theme draws a check box at every checkable entry of a
/// menu that carries it (empty when off), as a QCheckBox's.
inline constexpr const char* kMultiSelectMenuProperty = "sakMultiSelectMenu";

/// Makes a QMenu a multi-select menu: a click, Return, Enter or Space on a checkable entry toggles
/// it and leaves the menu open; any other entry (a command such as "Clear All", a submenu) works as
/// in any menu. A child of the menu, so it goes with it.
class MultiSelectMenu final : public QObject {
    Q_OBJECT

public:
    /// The helper of @p menu, created on first use (nullptr for a null menu).
    static MultiSelectMenu* attach(QMenu* menu);
    /// The helper of @p menu if it has one, else nullptr.
    [[nodiscard]] static MultiSelectMenu* find(const QMenu* menu);

    /// Binds @p button to the menu: a click opens the menu under it, or closes it while it is
    /// open, and its text is @p label followed by " (N)" while N entries are checked.
    void bindButton(QAbstractButton* button, const QString& label);

    /// The checkable entries of the menu that are checked.
    [[nodiscard]] int checkedCount() const;
    /// "@p label (N)" for N checked entries, or @p label alone for none.
    [[nodiscard]] static QString countedLabel(const QString& label, int checked);

    /// Opens the menu under the bound button, or closes it when it is open.
    void toggleMenu();

    [[nodiscard]] QMenu* menu() const;

    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    explicit MultiSelectMenu(QMenu* menu);
    /// True for an entry a click toggles in place: checkable, enabled, not a submenu, and not in an
    /// exclusive group.
    [[nodiscard]] static bool isToggle(const QAction* action);
    [[nodiscard]] bool pressIsOnButton(const QEvent* event) const;
    /// The toggle a left-button release or a Return, Enter or Space press acts on, or nullptr.
    [[nodiscard]] QAction* toggleFor(const QEvent* event) const;
    void refreshButton();

    QPointer<QMenu> m_menu;
    QPointer<QAbstractButton> m_button;
    QString m_label;
};

}  // namespace sak
