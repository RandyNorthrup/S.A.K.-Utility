// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/file_explorer_command_bar.h"

#include "sak/file_explorer_command_registry.h"
#include "sak/file_explorer_icon_registry.h"
#include "sak/file_explorer_style.h"
#include "sak/file_explorer_style_constants.h"
#include "sak/style_constants.h"

#include <QAbstractButton>
#include <QAction>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QMargins>
#include <QMenu>
#include <QScopedValueRollback>

#include <algorithm>

namespace sak {

namespace {

// Files Toolbar.xaml: primary command buttons are icon-only with labels on
// flyout groups only; the toolbar card uses an 8px radius (styled via QSS).
QPushButton* makeItemCommandButton(QWidget* parent,
                                   const char* object_name,
                                   const FileExplorerCommandId command,
                                   const QString& accessible_name,
                                   const QString& tool_tip) {
    auto* button = new QPushButton(parent);
    button->setObjectName(QString::fromLatin1(object_name));
    button->setIcon(FileExplorerIconRegistry::iconForCommand(command));
    button->setAccessibleName(accessible_name);
    button->setToolTip(tool_tip);
    return button;
}

QToolButton* makeFlyoutButton(QWidget* parent,
                              const char* object_name,
                              const QIcon& icon,
                              const QString& accessible_name,
                              const QString& tool_tip) {
    auto* button = new QToolButton(parent);
    button->setObjectName(QString::fromLatin1(object_name));
    button->setIcon(icon);
    button->setPopupMode(QToolButton::InstantPopup);
    button->setAccessibleName(accessible_name);
    button->setToolTip(tool_tip);
    return button;
}

// The width the row's layout gives @p widget when there is room (QWidgetItem::sizeHint): its size
// hint, at least its minimum size hint, within its own minimum and maximum (a fixed button is its
// fixed width).
int preferredWidthPx(const QWidget& widget) {
    return widget.sizeHint()
        .expandedTo(widget.minimumSizeHint())
        .boundedTo(widget.maximumSize())
        .expandedTo(widget.minimumSize())
        .width();
}

QFrame* makeSeparator(QWidget* parent) {
    auto* separator = new QFrame(parent);
    separator->setObjectName(QStringLiteral("fileExplorerCommandSeparator"));
    separator->setFrameShape(QFrame::VLine);
    separator->setFrameShadow(QFrame::Plain);
    return separator;
}

}  // namespace

FileExplorerCommandBar::FileExplorerCommandBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("fileExplorerCommandBar"));
    auto* command_row = new QHBoxLayout(this);
    command_row->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    command_row->setSpacing(ui::kSpacingMedium);  // UI standard s15: 8 between command-bar items

    createLeftCommands(command_row);
    command_row->addStretch(1);
    createRightCommands(command_row);
    createMoreButton(command_row);
    // Every command with no text, the selection and sort flyouts among them, is the UI
    // standard's compact button.
    ui::sizeExplorerIconOnlyButtons(this);
}

void FileExplorerCommandBar::createLeftCommands(QHBoxLayout* command_row) {
    // Files ToolbarSections.cs AlwaysVisible order: New (labeled group
    // flyout), separator, then icon-only Cut/Copy/Paste/Rename/Share/
    // Delete/Properties. Share is a documented EXCLUDED deviation.
    m_new_button = makeFlyoutButton(this,
                                    "fileExplorerNewButton",
                                    FileExplorerIconRegistry::iconForKey(QStringLiteral("plus")),
                                    tr("New item"),
                                    tr("Create a folder or write a file into the current path"));
    m_new_button->setText(tr("New"));
    m_new_button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_new_menu = new QMenu(m_new_button);
    m_new_menu->setObjectName(QStringLiteral("fileExplorerNewMenu"));
    m_new_button->setMenu(m_new_menu);
    command_row->addWidget(m_new_button);

    m_separator = makeSeparator(this);
    command_row->addWidget(m_separator);

    m_cut_button = makeItemCommandButton(this,
                                         "fileExplorerCutButton",
                                         FileExplorerCommandId::CutItems,
                                         tr("Cut selected items"),
                                         tr("Cut the selected items; pasting moves them"));
    command_row->addWidget(m_cut_button);

    m_copy_button = makeItemCommandButton(this,
                                          "fileExplorerCopyButton",
                                          FileExplorerCommandId::CopyItems,
                                          tr("Copy selected items"),
                                          tr("Copy the selected items to the clipboard"));
    command_row->addWidget(m_copy_button);

    m_paste_button = makeItemCommandButton(this,
                                           "fileExplorerPasteButton",
                                           FileExplorerCommandId::Paste,
                                           tr("Paste"),
                                           tr("Paste clipboard files into the current path"));
    command_row->addWidget(m_paste_button);

    m_rename_button = makeItemCommandButton(this,
                                            "fileExplorerRenameButton",
                                            FileExplorerCommandId::Rename,
                                            tr("Rename selected explorer item"),
                                            tr("Rename or move the selected item"));
    command_row->addWidget(m_rename_button);

    m_delete_button = makeItemCommandButton(this,
                                            "fileExplorerDeleteButton",
                                            FileExplorerCommandId::Delete,
                                            tr("Delete selected explorer item"),
                                            tr("Delete the selected item from the target"));
    command_row->addWidget(m_delete_button);

    m_properties_button = makeItemCommandButton(this,
                                                "fileExplorerPropertiesButton",
                                                FileExplorerCommandId::Properties,
                                                tr("Item properties"),
                                                tr("Show properties for the selected item"));
    command_row->addWidget(m_properties_button);
}

void FileExplorerCommandBar::createRightCommands(QHBoxLayout* command_row) {
    // Files base command bar: selection options, sort (with group-by once
    // grouping lands in C5), layout, info-pane toggle - all icon-only.
    m_selection_button =
        makeFlyoutButton(this,
                         "fileExplorerSelectionButton",
                         FileExplorerIconRegistry::iconForKey(QStringLiteral("select-mode")),
                         tr("Selection options"),
                         tr("Select all, invert selection, or clear selection"));
    m_selection_menu = new QMenu(m_selection_button);
    m_selection_menu->setObjectName(QStringLiteral("fileExplorerSelectionMenu"));
    m_selection_button->setMenu(m_selection_menu);
    command_row->addWidget(m_selection_button);

    m_sort_button = makeFlyoutButton(this,
                                     "fileExplorerSortButton",
                                     FileExplorerIconRegistry::iconForKey(QStringLiteral("sort")),
                                     tr("Sort options"),
                                     tr("Sort the current folder"));
    m_sort_menu = new QMenu(m_sort_button);
    m_sort_menu->setObjectName(QStringLiteral("fileExplorerSortMenu"));
    m_sort_button->setMenu(m_sort_menu);
    command_row->addWidget(m_sort_button);

    m_view_button = new QToolButton(this);
    m_view_button->setObjectName(QStringLiteral("fileExplorerViewButton"));
    m_view_button->setText(tr("View"));
    m_view_button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_view_button->setPopupMode(QToolButton::InstantPopup);
    m_view_button->setIcon(
        FileExplorerIconRegistry::iconForCommand(FileExplorerCommandId::ViewDetails));
    m_view_button->setAccessibleName(tr("Change File Explorer view layout"));
    m_view_button->setToolTip(tr("Change layout, hidden items, extensions, and pane options"));
    command_row->addWidget(m_view_button);

    m_details_toggle_button =
        makeItemCommandButton(this,
                              "fileExplorerDetailsToggleButton",
                              FileExplorerCommandId::TogglePreviewPane,
                              tr("Toggle File Explorer details pane"),
                              tr("Show or hide preview, properties, safety, and evidence"));
    command_row->addWidget(m_details_toggle_button);
}

void FileExplorerCommandBar::createMoreButton(QHBoxLayout* command_row) {
    // UI standard s15: overflow goes to a "More" menu button with the chevron indicator, at the
    // row's end. A text button, as New and View are, sized with them in updateOverflow.
    m_more_button = new QToolButton(this);
    m_more_button->setObjectName(QStringLiteral("fileExplorerMoreButton"));
    m_more_button->setText(tr("More"));
    m_more_button->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_more_button->setPopupMode(QToolButton::InstantPopup);
    m_more_button->setAccessibleName(tr("More commands"));
    m_more_button->setToolTip(tr("Commands that do not fit the command bar"));
    // A text button: the height New and View have (the style sheet's, and the central text-button
    // policy's), not the compact icon-button square, so the row's text buttons are one height.
    m_more_menu = new QMenu(m_more_button);
    m_more_menu->setObjectName(QStringLiteral("fileExplorerMoreMenu"));
    // A disabled entry's tooltip is its blocker, as on the button it stands for.
    m_more_menu->setToolTipsVisible(true);
    m_more_button->setMenu(m_more_menu);
    m_more_button->setHidden(true);
    command_row->addWidget(m_more_button);
    connect(m_more_menu, &QMenu::aboutToShow, this, &FileExplorerCommandBar::rebuildMoreMenu);

    // Commands leave the row strictly from its end, so the row followed by the More menu still
    // lists every command in its order: the details-pane toggle, View, Sort and Selection, then
    // the item commands from Properties back to Cut. New never goes.
    m_overflow_order = {
        m_details_toggle_button,
        m_view_button,
        m_sort_button,
        m_selection_button,
        m_properties_button,
        m_delete_button,
        m_rename_button,
        m_paste_button,
        m_copy_button,
        m_cut_button,
    };
    // An item command's entry reads as it does in the context menus, with its shortcut.
    const auto add_command = [this](const QWidget* button, const FileExplorerCommandId id) {
        const FileExplorerCommand command = FileExplorerCommandRegistry::command(id);
        m_overflow_labels.insert(button, command.text);
        m_overflow_shortcuts.insert(button, command.shortcut);
    };
    add_command(m_cut_button, FileExplorerCommandId::CutItems);
    add_command(m_copy_button, FileExplorerCommandId::CopyItems);
    add_command(m_paste_button, FileExplorerCommandId::Paste);
    add_command(m_rename_button, FileExplorerCommandId::Rename);
    add_command(m_delete_button, FileExplorerCommandId::Delete);
    add_command(m_properties_button, FileExplorerCommandId::Properties);
    add_command(m_details_toggle_button, FileExplorerCommandId::TogglePreviewPane);
    m_overflow_labels.insert(m_selection_button, tr("Selection"));
    m_overflow_labels.insert(m_sort_button, tr("Sort"));
    m_overflow_labels.insert(m_view_button, m_view_button->text());
}

bool FileExplorerCommandBar::event(QEvent* event) {
    const bool handled = QWidget::event(event);
    // A resize changes the room; a layout request follows any change to a command's size hint
    // (text, style, font) or visibility. The row's layout has already handled either.
    if (event->type() == QEvent::Resize || event->type() == QEvent::LayoutRequest) {
        updateOverflow();
    }
    return handled;
}

QSize FileExplorerCommandBar::sizeHint() const {
    const QSize hint = QWidget::sizeHint();
    if (m_more_button == nullptr) {
        return hint;
    }
    return {rowWidthPx(0, false), hint.height()};
}

QSize FileExplorerCommandBar::minimumSizeHint() const {
    const QSize hint = QWidget::minimumSizeHint();
    if (m_more_button == nullptr) {
        return hint;
    }
    return {rowWidthPx(static_cast<int>(m_overflow_order.size()), true), hint.height()};
}

bool FileExplorerCommandBar::isOverflowed(const QWidget* widget, const int hidden_count) const {
    const qsizetype rank = m_overflow_order.indexOf(widget);
    return rank >= 0 && rank < hidden_count;
}

bool FileExplorerCommandBar::anyItemCommandShown(const int hidden_count) const {
    // The item commands are the row's buttons between the separator and the stretch.
    const QLayout* row = layout();
    bool after_separator = false;
    for (int index = 0; index < row->count(); ++index) {
        QLayoutItem* item = row->itemAt(index);
        if (item->spacerItem() != nullptr) {
            break;
        }
        const QWidget* widget = item->widget();
        if (widget == m_separator) {
            after_separator = true;
        } else if (after_separator && !isOverflowed(widget, hidden_count)) {
            return true;
        }
    }
    return false;
}

int FileExplorerCommandBar::rowWidthPx(const int hidden_count, const bool with_more) const {
    const QLayout* row = layout();
    // With no item command left beside it, the separator would only divide New from the stretch.
    const bool separator_shown = anyItemCommandShown(hidden_count);
    int total = 0;
    int shown = 0;
    for (int index = 0; index < row->count(); ++index) {
        const QWidget* widget = row->itemAt(index)->widget();
        if (widget == nullptr) {
            continue;  // The stretch: QBoxLayout puts no spacing beside an empty item.
        }
        bool show = !isOverflowed(widget, hidden_count);
        if (widget == m_more_button) {
            show = with_more;
        } else if (widget == m_separator) {
            show = separator_shown;
        }
        if (show) {
            total += preferredWidthPx(*widget);
            ++shown;
        }
    }
    const QMargins margins = row->contentsMargins();
    return total + ((std::max(shown, 1) - 1) * row->spacing()) + margins.left() + margins.right();
}

void FileExplorerCommandBar::updateOverflow() {
    if (m_more_button == nullptr || m_updating_overflow) {
        return;
    }
    const QScopedValueRollback guard(m_updating_overflow, true);
    // A button with text is never squeezed below its size hint: given less, "+ New" lost its left
    // edge and the New and View chevrons ran into their text.
    for (QToolButton* button : {m_new_button, m_view_button, m_more_button}) {
        button->setMinimumWidth(ui::explorerTextMenuButtonWidthPx(*button));
    }
    // More carries text but no icon, so the style sheet alone makes it shorter than New: it takes
    // New's height, and the row's text buttons stay one height (UI standard s15).
    m_more_button->setMinimumHeight(m_new_button->sizeHint().height());
    const int available = contentsRect().width();
    const auto command_count = static_cast<int>(m_overflow_order.size());
    int hidden_count = 0;
    if (rowWidthPx(0, false) > available) {
        hidden_count = 1;
        while (hidden_count < command_count && rowWidthPx(hidden_count, true) > available) {
            ++hidden_count;
        }
    }
    m_hidden_count = hidden_count;
    for (int rank = 0; rank < command_count; ++rank) {
        m_overflow_order.at(rank)->setHidden(rank < hidden_count);
    }
    m_separator->setHidden(!anyItemCommandShown(hidden_count));
    m_more_button->setHidden(hidden_count == 0);
}

void FileExplorerCommandBar::rebuildMoreMenu() {
    m_more_menu->clear();
    // Row order, with one separator where the row's stretch divides the item commands from the
    // view group, and only between two entries.
    bool separator_pending = false;
    const QLayout* row = layout();
    for (int index = 0; index < row->count(); ++index) {
        QLayoutItem* item = row->itemAt(index);
        if (item->spacerItem() != nullptr) {
            separator_pending = !m_more_menu->isEmpty();
            continue;
        }
        auto* button = qobject_cast<QAbstractButton*>(item->widget());
        if (button == nullptr || !isOverflowed(button, m_hidden_count)) {
            continue;
        }
        if (separator_pending) {
            m_more_menu->addSeparator();
            separator_pending = false;
        }
        addMoreEntry(button);
    }
}

void FileExplorerCommandBar::addMoreEntry(QAbstractButton* button) {
    const QString label = m_overflow_labels.value(button);
    QAction* entry = nullptr;
    const auto* flyout = qobject_cast<QToolButton*>(button);
    if (flyout != nullptr && flyout->menu() != nullptr) {
        // The flyout's own menu is the submenu, so the panel fills it as it opens, as it does
        // for the button. clear() above only removes it: its menu action belongs to it.
        QMenu* submenu = flyout->menu();
        submenu->setTitle(label);
        submenu->setIcon(button->icon());
        entry = m_more_menu->addMenu(submenu);
    } else {
        entry = m_more_menu->addAction(button->icon(), label);
        entry->setCheckable(button->isCheckable());
        entry->setChecked(button->isChecked());
        connect(entry, &QAction::triggered, button, &QAbstractButton::click);
        const QString shortcut = m_overflow_shortcuts.value(button);
        if (!shortcut.trimmed().isEmpty()) {
            entry->setShortcut(QKeySequence(shortcut));
            // Shown only: the panel's own QShortcut handles the key, and a second binding at
            // window scope would make it ambiguous, so Qt would fire neither.
            entry->setShortcutContext(Qt::WidgetShortcut);
        }
    }
    entry->setEnabled(button->isEnabled());
    entry->setToolTip(button->toolTip());
    // Which command the entry stands for, for its tests and accessibility tools.
    entry->setData(button->objectName());
}

QToolButton* FileExplorerCommandBar::newButton() const {
    return m_new_button;
}

QMenu* FileExplorerCommandBar::newMenu() const {
    return m_new_menu;
}

QPushButton* FileExplorerCommandBar::cutButton() const {
    return m_cut_button;
}

QPushButton* FileExplorerCommandBar::copyButton() const {
    return m_copy_button;
}

QPushButton* FileExplorerCommandBar::pasteButton() const {
    return m_paste_button;
}

QPushButton* FileExplorerCommandBar::renameButton() const {
    return m_rename_button;
}

QPushButton* FileExplorerCommandBar::deleteButton() const {
    return m_delete_button;
}

QPushButton* FileExplorerCommandBar::propertiesButton() const {
    return m_properties_button;
}

QToolButton* FileExplorerCommandBar::selectionButton() const {
    return m_selection_button;
}

QMenu* FileExplorerCommandBar::selectionMenu() const {
    return m_selection_menu;
}

QToolButton* FileExplorerCommandBar::sortButton() const {
    return m_sort_button;
}

QMenu* FileExplorerCommandBar::sortMenu() const {
    return m_sort_menu;
}

QToolButton* FileExplorerCommandBar::viewButton() const {
    return m_view_button;
}

QPushButton* FileExplorerCommandBar::detailsToggleButton() const {
    return m_details_toggle_button;
}

QToolButton* FileExplorerCommandBar::moreButton() const {
    return m_more_button;
}

QMenu* FileExplorerCommandBar::moreMenu() const {
    return m_more_menu;
}

}  // namespace sak
