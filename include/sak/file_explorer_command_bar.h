// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file file_explorer_command_bar.h
/// @brief File Explorer command toolbar (clone of Files' Toolbar.xaml row).

#pragma once

#include <QHash>
#include <QList>
#include <QPushButton>
#include <QToolButton>
#include <QWidget>

class QFrame;
class QHBoxLayout;
class QMenu;

namespace sak {

/// Command toolbar inside the content column, mirroring Files
/// (src/Files.App/UserControls/Toolbar.xaml + ToolbarSections.cs):
/// left = New group + icon-only item commands; right = selection options,
/// sort, layout, and info-pane toggle. Flyout menus are owned here but
/// populated by the panel on aboutToShow so entries always reflect the
/// current command context.
///
/// UI standard s15: when the bar is narrower than its commands need, the
/// trailing commands leave the row, strictly from its end (the details-pane
/// toggle, View, Sort, Selection, then Properties back to Cut), for the text
/// "More" menu button at its end; New always stays. No button is squeezed
/// below its size hint.
class FileExplorerCommandBar : public QWidget {
    Q_OBJECT

public:
    explicit FileExplorerCommandBar(QWidget* parent = nullptr);

    [[nodiscard]] QToolButton* newButton() const;
    [[nodiscard]] QMenu* newMenu() const;
    [[nodiscard]] QPushButton* cutButton() const;
    [[nodiscard]] QPushButton* copyButton() const;
    [[nodiscard]] QPushButton* pasteButton() const;
    [[nodiscard]] QPushButton* renameButton() const;
    [[nodiscard]] QPushButton* deleteButton() const;
    [[nodiscard]] QPushButton* propertiesButton() const;
    [[nodiscard]] QToolButton* selectionButton() const;
    [[nodiscard]] QMenu* selectionMenu() const;
    [[nodiscard]] QToolButton* sortButton() const;
    [[nodiscard]] QMenu* sortMenu() const;
    [[nodiscard]] QToolButton* viewButton() const;
    [[nodiscard]] QPushButton* detailsToggleButton() const;
    /// The "More" menu button, shown only while commands overflow the row.
    [[nodiscard]] QToolButton* moreButton() const;
    /// Built as it opens: one entry per command hidden from the row, in row order.
    [[nodiscard]] QMenu* moreMenu() const;

    /// Every command in the row (wide enough for all of them, More hidden).
    [[nodiscard]] QSize sizeHint() const override;
    /// New and More alone: everything else can overflow.
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    bool event(QEvent* event) override;

private:
    void createLeftCommands(QHBoxLayout* command_row);
    void createRightCommands(QHBoxLayout* command_row);
    void createMoreButton(QHBoxLayout* command_row);
    /// Hides as many trailing commands as the bar's width needs and shows More for them.
    void updateOverflow();
    void rebuildMoreMenu();
    void addMoreEntry(QAbstractButton* button);
    [[nodiscard]] bool isOverflowed(const QWidget* widget, int hidden_count) const;
    [[nodiscard]] bool anyItemCommandShown(int hidden_count) const;
    /// The row's width with the first @p hidden_count commands of the overflow order hidden.
    [[nodiscard]] int rowWidthPx(int hidden_count, bool with_more) const;

    QToolButton* m_new_button{nullptr};
    QMenu* m_new_menu{nullptr};
    QPushButton* m_cut_button{nullptr};
    QPushButton* m_copy_button{nullptr};
    QPushButton* m_paste_button{nullptr};
    QPushButton* m_rename_button{nullptr};
    QPushButton* m_delete_button{nullptr};
    QPushButton* m_properties_button{nullptr};
    QToolButton* m_selection_button{nullptr};
    QMenu* m_selection_menu{nullptr};
    QToolButton* m_sort_button{nullptr};
    QMenu* m_sort_menu{nullptr};
    QToolButton* m_view_button{nullptr};
    QPushButton* m_details_toggle_button{nullptr};
    QFrame* m_separator{nullptr};
    QToolButton* m_more_button{nullptr};
    QMenu* m_more_menu{nullptr};
    /// The commands that can leave the row, first to go first.
    QList<QWidget*> m_overflow_order;
    /// Each overflowing command's entry text in the More menu.
    QHash<const QWidget*, QString> m_overflow_labels;
    /// An item command's shortcut, shown beside its More entry.
    QHash<const QWidget*, QString> m_overflow_shortcuts;
    int m_hidden_count{0};
    bool m_updating_overflow{false};
};

}  // namespace sak
