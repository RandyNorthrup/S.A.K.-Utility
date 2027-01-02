// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/file_explorer_sidebar.h"

#include "sak/file_explorer_icon_registry.h"
#include "sak/file_explorer_style.h"
#include "sak/file_explorer_style_constants.h"
#include "sak/layout_constants.h"
#include "sak/rich_text_safety.h"
#include "sak/section_separator.h"
#include "sak/style_constants.h"

#include <QBoxLayout>
#include <QHBoxLayout>
#include <QVBoxLayout>

namespace sak {

namespace {

// Files SidebarStyles.xaml SidebarCompactOpenPaneLength.
constexpr int kSidebarCompactWidth = 56;
// Stashes a row's full text while the compact rail shows icons only.
constexpr int kSidebarCompactTextRole = Qt::UserRole + 97;

}  // namespace

FileExplorerSidebar::FileExplorerSidebar(QWidget* parent)
    : QWidget(parent), m_target_list(new QListWidget(this)) {
    setMinimumWidth(kFileExplorerSidebarMinW);
    setMaximumWidth(kFileExplorerSidebarMaxW);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingNone);

    m_target_list->setObjectName(QStringLiteral("fileExplorerTargetList"));
    m_target_list->setAccessibleName(tr("File explorer target navigation"));
    m_target_list->setToolTip(
        tr("Mounted volumes, scanned partitions, and manual raw/image targets"));
    // Headers, separator lines and badges are drawn by the shared sectioned-list delegate: every
    // place one height, every header another.
    ui::useSectionedRows(m_target_list,
                         ui::kExplorerSidebarItemHeightPx,
                         ui::kExplorerSidebarHeaderIndentPx);
    m_target_list->setContextMenuPolicy(Qt::CustomContextMenu);
    layout->addWidget(m_target_list, 1);

    auto* footer = new QWidget(this);
    footer->setObjectName(QStringLiteral("fileExplorerSidebarFooter"));
    auto* footer_layout = new QHBoxLayout(footer);
    footer_layout->setContentsMargins(
        ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall, ui::kMarginSmall);
    // A dense row of compact buttons, and in the compact rail a column of them: UI standard s1
    // puts those kSpacingSmall apart either way (owner, lane L14b); they were kSpacingTight.
    footer_layout->setSpacing(ui::kSpacingSmall);
    m_footer_layout = footer_layout;

    // The footer's buttons are icon-only compact squares, each named in full by its tooltip and
    // accessible name: as text, "Scan Disks" and "Add Raw/Image" were cut short ("Add
    // Raw/Ima...") in the sidebar's minimum width (owner: truncation is a finding app-wide). Each
    // has an icon of its own -- a drive under a magnifier, and the image-file glyph the sidebar's
    // raw-image places carry -- and the compact rail already showed them icon-only.
    m_scan_disks_button = new QPushButton(footer);
    m_scan_disks_button->setObjectName(QStringLiteral("fileExplorerScanDisksButton"));
    m_scan_disks_button->setAccessibleName(tr("Scan Disks"));
    m_scan_disks_button->setAccessibleDescription(tr("Scan disk and partition targets"));
    m_scan_disks_button->setToolTip(tr("Scan Disks: discover disk and partition targets"));
    m_scan_disks_button->setIcon(
        FileExplorerIconRegistry::iconForKey(QStringLiteral("scan-disks")));
    footer_layout->addWidget(m_scan_disks_button);

    m_add_manual_button = new QPushButton(footer);
    m_add_manual_button->setObjectName(QStringLiteral("fileExplorerAddRawImageButton"));
    m_add_manual_button->setAccessibleName(tr("Add Raw/Image"));
    m_add_manual_button->setAccessibleDescription(tr("Add manual raw or image target"));
    m_add_manual_button->setToolTip(
        tr("Add Raw/Image: add a raw device or image file as a target"));
    m_add_manual_button->setIcon(
        FileExplorerIconRegistry::iconForKey(QStringLiteral("image-file")));
    footer_layout->addWidget(m_add_manual_button);
    footer_layout->addStretch(1);

    // Files MainPage SettingsButton (SidebarView.Footer): opens the explorer settings. Not the
    // "more" dots, which are the command palette's beside the address box.
    m_settings_button = new QPushButton(footer);
    m_settings_button->setObjectName(QStringLiteral("fileExplorerSettingsButton"));
    m_settings_button->setAccessibleName(tr("Open File Explorer settings"));
    m_settings_button->setToolTip(tr("Explorer settings"));
    m_settings_button->setIcon(FileExplorerIconRegistry::iconForKey(QStringLiteral("settings")));
    footer_layout->addWidget(m_settings_button);
    ui::sizeExplorerIconOnlyButtons(footer);

    layout->addWidget(footer, 0);
}

void FileExplorerSidebar::setCompact(const bool compact) {
    if (m_compact == compact) {
        return;
    }
    m_compact = compact;
    setMinimumWidth(compact ? kSidebarCompactWidth : kFileExplorerSidebarMinW);
    setMaximumWidth(compact ? kSidebarCompactWidth : kFileExplorerSidebarMaxW);
    // The rail is too narrow for the footer's three compact buttons side by side, and clipped
    // them: in it they stack, one per row, centered; out of it they are one row again.
    m_footer_layout->setDirection(compact ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    for (QPushButton* button : {m_scan_disks_button, m_add_manual_button, m_settings_button}) {
        m_footer_layout->setAlignment(button, compact ? Qt::AlignHCenter : Qt::Alignment());
    }
    // The footer's height follows: three rows in the rail, the list above giving up the room, and
    // one row again out of it. Activated now, so the sidebar's layout has the new height on its
    // next pass rather than a pass later.
    m_footer_layout->activate();
    refreshCompactPresentation();
}

void FileExplorerSidebar::refreshCompactPresentation() {
    for (int row = 0; row < m_target_list->count(); ++row) {
        QListWidgetItem* item = m_target_list->item(row);
        if (item == nullptr) {
            continue;
        }
        if (m_compact && !item->text().isEmpty()) {
            item->setData(kSidebarCompactTextRole, item->text());
            if (item->toolTip().isEmpty()) {
                // Entry text is a target/volume label read off the medium; a tooltip has no
                // plain-text mode, so wrap it to be shown literally.
                item->setToolTip(ui::asLiteralRichText(item->text()));
            }
            item->setText(QString());
        } else if (!m_compact && item->text().isEmpty()) {
            const QString stored = item->data(kSidebarCompactTextRole).toString();
            if (!stored.isEmpty()) {
                item->setText(stored);
                item->setData(kSidebarCompactTextRole, QVariant());
            }
        }
    }
}

QListWidget* FileExplorerSidebar::targetList() const {
    return m_target_list;
}

QPushButton* FileExplorerSidebar::scanDisksButton() const {
    return m_scan_disks_button;
}

QPushButton* FileExplorerSidebar::addManualButton() const {
    return m_add_manual_button;
}

QPushButton* FileExplorerSidebar::settingsButton() const {
    return m_settings_button;
}

}  // namespace sak
