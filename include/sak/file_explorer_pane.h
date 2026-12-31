// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file file_explorer_pane.h
/// @brief File Explorer main item pane widget.

#pragma once

#include "sak/file_explorer_details_view.h"
#include "sak/file_explorer_group_proxy_model.h"
#include "sak/file_explorer_item_model.h"
#include "sak/file_explorer_sort_filter_model.h"
#include "sak/file_explorer_types.h"
#include "sak/layout_constants.h"

#include <QAbstractItemView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListView>
#include <QStackedWidget>
#include <QWidget>

class QVBoxLayout;

namespace sak {

class FileExplorerPane : public QWidget {
    Q_OBJECT

public:
    explicit FileExplorerPane(QWidget* parent = nullptr);

    [[nodiscard]] FileExplorerItemModel* itemModel() const;
    [[nodiscard]] FileExplorerItemModel* columnsPreviewModel() const;
    [[nodiscard]] FileExplorerSortFilterModel* sortFilterModel() const;
    [[nodiscard]] FileExplorerGroupProxyModel* groupProxyModel() const;
    [[nodiscard]] QTableView* tableView() const;
    [[nodiscard]] QListView* listView() const;
    [[nodiscard]] QListView* gridView() const;
    [[nodiscard]] QListView* cardsView() const;
    [[nodiscard]] QListView* columnsView() const;
    [[nodiscard]] QListView* columnsPreviewView() const;
    [[nodiscard]] QVector<QAbstractItemView*> itemViews() const;
    [[nodiscard]] QAbstractItemView* activeItemView() const;
    [[nodiscard]] QItemSelectionModel* sharedSelectionModel() const;
    /// What this pane shows (target, provider and access); the panel puts the active pane's in
    /// the main window's status bar, so a pane keeps its own while the other one is active.
    [[nodiscard]] QString statusText() const;
    [[nodiscard]] QLabel* stateLabel() const;
    [[nodiscard]] FileManagementEntry entryAtViewRow(int row) const;
    [[nodiscard]] bool hasViewEntry(int row) const;
    [[nodiscard]] FileExplorerViewMode viewMode() const;
    [[nodiscard]] const FileExplorerLayoutSizes& layoutSizes() const;
    [[nodiscard]] bool showHiddenItems() const;
    [[nodiscard]] bool showFileExtensions() const;

    void setViewMode(FileExplorerViewMode mode);
    void setLayoutSizes(const FileExplorerLayoutSizes& sizes);
    void setGrouping(FileExplorerGroupOption option,
                     FileExplorerGroupDateUnit date_unit,
                     Qt::SortOrder direction);
    void setShowHiddenItems(bool show);
    void setShowFileExtensions(bool show);
    void setColumnsPreviewEntries(const QString& path, QVector<FileManagementEntry> entries);
    void clearColumnsPreview();
    void showReadyState();
    void showLoadingState(const QString& message);
    void showEmptyState(const QString& message);
    void showErrorState(const QString& message);
    void setStatusText(const QString& text);

private:
    void buildStateLabel(QVBoxLayout* layout);
    void buildModels();
    void buildItemViews();
    void connectSignals();
    void setStateMessage(const QString& message, bool visible);
    void configureListView(QListView* view, const QString& object_name, QListView::ViewMode mode);
    void configureColumnsPreviewView(QListView* view);
    void applyLayoutSizes();
    void applyGroupHeaderSpans();
    void updateColumnsPreviewRequest();
    [[nodiscard]] FileManagementEntry columnsPreviewEntryAtRow(int row) const;

Q_SIGNALS:
    void columnsDirectoryPreviewRequested(const QString& path);
    void columnsChildActivated(const QString& path);
    void statusTextChanged(const QString& text);

private:
    FileExplorerItemModel* m_item_model{nullptr};
    FileExplorerSortFilterModel* m_sort_filter_model{nullptr};
    FileExplorerGroupProxyModel* m_group_proxy{nullptr};
    FileExplorerItemModel* m_columns_preview_model{nullptr};
    FileExplorerSortFilterModel* m_columns_preview_proxy{nullptr};
    QItemSelectionModel* m_selection_model{nullptr};
    QStackedWidget* m_view_stack{nullptr};
    FileExplorerDetailsView* m_details_view{nullptr};
    QListView* m_list_view{nullptr};
    QListView* m_grid_view{nullptr};
    QListView* m_cards_view{nullptr};
    QListView* m_columns_view{nullptr};
    QListView* m_columns_preview_view{nullptr};
    QWidget* m_columns_container{nullptr};
    QLabel* m_state_label{nullptr};
    QString m_status_text;
    QString m_columns_preview_path;
    FileExplorerViewMode m_view_mode{FileExplorerViewMode::Details};
    FileExplorerLayoutSizes m_layout_sizes;
};

}  // namespace sak
