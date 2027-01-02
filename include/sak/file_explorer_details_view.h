// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file file_explorer_details_view.h
/// @brief Details table view for File Explorer rows.

#pragma once

#include <QSet>
#include <QTableView>

namespace sak {

class FileExplorerDetailsView : public QTableView {
    Q_OBJECT

public:
    explicit FileExplorerDetailsView(QWidget* parent = nullptr);

    void setModel(QAbstractItemModel* model) override;
    void configureExplorerColumns();
    void saveColumnState() const;
    void restoreColumnState();
    /// Files AutoFitColumns: size every visible column to its content.
    void autoFitAllColumns();

    /// Name takes the room the other columns leave, never less than a readable minimum; when the
    /// view is too narrow for that, the least needed columns are dropped until it is wide again.
    void fitNameColumn();
    /// The columns dropped for room, shown again as soon as the view can hold them.
    [[nodiscard]] QSet<int> columnsDroppedForRoom() const { return m_dropped_for_room; }

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    /// Header context menu with one checkable action per optional column.
    void showColumnMenu(const QPoint& position);

    /// Shows the columns dropped for room, then drops again, least needed first, what does not fit
    /// beside a readable Name. Returns the width the kept columns other than Name take.
    int dropColumnsForRoom(int room);
    /// The shown column furthest right, which the header stretches; -1 with none shown.
    [[nodiscard]] int lastShownColumn() const;
    /// The width @p column takes from Name's room: its own; for the stretched last column what its
    /// title and rows need; and Path's never under kExplorerPathColumnMinWidthPx, since Path
    /// stretches into what Name leaves.
    [[nodiscard]] int roomTakenBy(int column) const;

    /// fitNameColumn, once, after the current header layout pass has returned: never inside it.
    void scheduleFitNameColumn();

    bool m_save_connections_installed{false};
    bool m_fitting_name{false};
    bool m_fit_name_queued{false};
    QSet<int> m_dropped_for_room;
};

}  // namespace sak
