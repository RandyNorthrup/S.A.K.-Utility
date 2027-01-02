// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/file_explorer_details_view.h"

#include "sak/file_explorer_item_model.h"
#include "sak/file_explorer_style_constants.h"
#include "sak/multi_select_menu.h"
#include "sak/path_view_policy.h"
#include "sak/portable_settings.h"
#include "sak/widget_helpers.h"

#include <QAbstractItemView>
#include <QHeaderView>
#include <QList>
#include <QMenu>
#include <QResizeEvent>
#include <QSettings>

#include <algorithm>
#include <array>

namespace {

constexpr const char* kExplorerDetailsViewGroup = "FileExplorerDetailsView";
constexpr const char* kHeaderStateKey = "HeaderState";
constexpr const char* kColumnWidthsKey = "ColumnWidths";
constexpr const char* kDroppedForRoomKey = "DroppedForRoom";

// The order columns leave a pane too narrow for them: the least needed first. Name never leaves.
constexpr std::array kRoomDropOrder = {
    static_cast<int>(sak::FileExplorerItemModel::PathColumn),
    static_cast<int>(sak::FileExplorerItemModel::AttributesColumn),
    static_cast<int>(sak::FileExplorerItemModel::IdentifierColumn),
    static_cast<int>(sak::FileExplorerItemModel::CreatedColumn),
    static_cast<int>(sak::FileExplorerItemModel::TagsColumn),
    static_cast<int>(sak::FileExplorerItemModel::ModifiedColumn),
    static_cast<int>(sak::FileExplorerItemModel::SizeColumn),
    static_cast<int>(sak::FileExplorerItemModel::TypeColumn),
};

// Files-style default column set: Name/Type/Size/Modified/Tags visible, the
// power columns opt-in through the header context menu.
constexpr std::array kDefaultHiddenColumns = {
    static_cast<int>(sak::FileExplorerItemModel::CreatedColumn),
    static_cast<int>(sak::FileExplorerItemModel::IdentifierColumn),
    static_cast<int>(sak::FileExplorerItemModel::AttributesColumn),
    static_cast<int>(sak::FileExplorerItemModel::PathColumn),
};

/// The narrowest the Name column is made to fit the view.
constexpr int kNameMinWidthPx = 160;

constexpr std::array<std::pair<int, int>, 4> kDefaultColumnWidths = {
    {
        {static_cast<int>(sak::FileExplorerItemModel::NameColumn), 280},
        {static_cast<int>(sak::FileExplorerItemModel::TypeColumn), 110},
        {static_cast<int>(sak::FileExplorerItemModel::SizeColumn), 90},
        {static_cast<int>(sak::FileExplorerItemModel::ModifiedColumn), 140},
    },
};

}  // namespace

namespace sak {

FileExplorerDetailsView::FileExplorerDetailsView(QWidget* parent) : QTableView(parent) {
    setObjectName(QStringLiteral("fileExplorerTable"));
    configureStandardTable(this, QAbstractItemView::ExtendedSelection);
    setSortingEnabled(true);
    setAccessibleName(tr("File explorer directory listing"));
    setContextMenuPolicy(Qt::CustomContextMenu);
    setShowGrid(false);
    // Paths whole, shortened in the middle (UI standard, path columns). Not showWholePaths: its
    // Ctrl+C would take the explorer's own copy of the files; Copy path is the explorer's command,
    // and the model gives every cell its whole path as the tooltip.
    showWholePathsInColumns(this, {FileExplorerItemModel::PathColumn});
    horizontalHeader()->setSectionsMovable(true);
    horizontalHeader()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(horizontalHeader(),
            &QWidget::customContextMenuRequested,
            this,
            &FileExplorerDetailsView::showColumnMenu);
}

void FileExplorerDetailsView::showColumnMenu(const QPoint& position) {
    if (model() == nullptr) {
        return;
    }
    QMenu menu(this);
    // A column chooser: check boxes, open while several are toggled (sak::MultiSelectMenu).
    MultiSelectMenu::attach(&menu);
    for (int column = 0; column < model()->columnCount(); ++column) {
        if (column == FileExplorerItemModel::NameColumn) {
            continue;  // Name always stays visible.
        }
        const QString title = model()->headerData(column, Qt::Horizontal).toString();
        QAction* action = menu.addAction(title);
        action->setCheckable(true);
        // A column dropped for room is still one the technician chose: it comes back with room.
        action->setChecked(!isColumnHidden(column) || m_dropped_for_room.contains(column));
        connect(action, &QAction::toggled, this, [this, column](const bool visible) {
            m_dropped_for_room.remove(column);
            setColumnHidden(column, !visible);
            saveColumnState();
            fitNameColumn();
        });
    }
    // Files DetailsLayoutPage header menu ends with the auto-fit command
    // (SizeAllColumnsToFit -> AutoFitColumnsAction).
    menu.addSeparator();
    QAction* fit = menu.addAction(tr("Size All Columns to Fit"));
    fit->setObjectName(QStringLiteral("fileExplorerSizeColumnsToFitAction"));
    connect(fit, &QAction::triggered, this, &FileExplorerDetailsView::autoFitAllColumns);
    menu.exec(horizontalHeader()->mapToGlobal(position));
}

void FileExplorerDetailsView::autoFitAllColumns() {
    if (model() == nullptr) {
        return;
    }
    // Files ResizeColumnToFit per column; the name column gets extra
    // headroom for the sort indicator and padding (+20/+36 in Files).
    constexpr int kNameHeadroomPx = 20;
    for (int column = 0; column < model()->columnCount(); ++column) {
        if (isColumnHidden(column) ||
            horizontalHeader()->sectionResizeMode(column) == QHeaderView::Stretch) {
            continue;
        }
        resizeColumnToContents(column);
        if (column == FileExplorerItemModel::NameColumn) {
            setColumnWidth(column, columnWidth(column) + kNameHeadroomPx);
        }
    }
    saveColumnState();
}

void FileExplorerDetailsView::setModel(QAbstractItemModel* model) {
    QTableView::setModel(model);
    configureExplorerColumns();
    restoreColumnState();
}

void FileExplorerDetailsView::resizeEvent(QResizeEvent* event) {
    QTableView::resizeEvent(event);
    fitNameColumn();
}

void FileExplorerDetailsView::fitNameColumn() {
    // Name takes what Type, Size and Modified leave, never under kNameMinWidthPx. At the default
    // widths a dual pane ran past its view, Type read "Dire" and Size and Modified sat off behind a
    // scroll bar; in one wide pane Name was cut while room went spare (review 5, Z9).
    if (model() == nullptr || m_fitting_name || isColumnHidden(FileExplorerItemModel::NameColumn)) {
        return;
    }
    // Side by side with the details pane open, a pane is about 320 px: Type, Size and Modified sat
    // past its edge behind a scroll bar. It drops Tags, then Modified, then Size, as Name needs.
    m_fitting_name = true;
    const int room = viewport()->width();
    const int others = dropColumnsForRoom(room);
    setColumnWidth(FileExplorerItemModel::NameColumn, std::max(kNameMinWidthPx, room - others));
    m_fitting_name = false;
}

void FileExplorerDetailsView::scheduleFitNameColumn() {
    // The header emits sectionResized from inside its layout pass (QHeaderViewPrivate::
    // resizeSections), which has already queued one width per column then shown. A column shown
    // or hidden there leaves the pass a column it queued nothing for: QList::takeFirst on an empty
    // list, an assert in Debug and undefined behavior in Release (the first nightly's ASan job).
    // So the refit runs once, after the pass has returned.
    if (m_fit_name_queued) {
        return;
    }
    m_fit_name_queued = true;
    QMetaObject::invokeMethod(
        this,
        [this] {
            m_fit_name_queued = false;
            fitNameColumn();
        },
        Qt::QueuedConnection);
}

int FileExplorerDetailsView::lastShownColumn() const {
    const QHeaderView* header = horizontalHeader();
    for (int visual = header->count() - 1; visual >= 0; --visual) {
        const int column = header->logicalIndex(visual);
        if (!isColumnHidden(column)) {
            return column;
        }
    }
    return -1;
}

int FileExplorerDetailsView::roomTakenBy(int column) const {
    // The header stretches the last column over whatever the row leaves, so its width says nothing
    // about what it needs. Counted at that width, Tags kept every pixel a wider window gave and
    // Name stayed cut beside an empty column. It is counted at what its title and its rows need.
    const bool stretched = column == lastShownColumn();
    // A path shortens in its middle, so its column needs its least width and no more: counted at
    // its longest path it never fitted, and the technician who asked for it saw no Path at all.
    if (column == FileExplorerItemModel::PathColumn) {
        return std::max(stretched ? 0 : columnWidth(column), ui::kExplorerPathColumnMinWidthPx);
    }
    if (!stretched) {
        return columnWidth(column);
    }
    const QHeaderView* header = horizontalHeader();
    return std::max({header->defaultSectionSize(),
                     header->sectionSizeHint(column),
                     isVisible() ? sizeHintForColumn(column) : 0});
}

int FileExplorerDetailsView::dropColumnsForRoom(int room) {
    for (const int column : std::as_const(m_dropped_for_room)) {
        setColumnHidden(column, false);
    }
    m_dropped_for_room.clear();
    // Read once, with every column shown: hiding one makes another the last, and so counted anew.
    QList<int> taken(model()->columnCount(), 0);
    int others = 0;
    for (int column = 0; column < model()->columnCount(); ++column) {
        if (column != FileExplorerItemModel::NameColumn && !isColumnHidden(column)) {
            taken[column] = roomTakenBy(column);
            others += taken.at(column);
        }
    }
    for (const int column : kRoomDropOrder) {
        if (room - others >= kNameMinWidthPx) {
            break;
        }
        if (column < model()->columnCount() && !isColumnHidden(column)) {
            others -= taken.at(column);
            setColumnHidden(column, true);
            m_dropped_for_room.insert(column);
        }
    }
    return others;
}

void FileExplorerDetailsView::showEvent(QShowEvent* event) {
    QTableView::showEvent(event);
    restoreColumnState();
    fitNameColumn();
    if (!m_save_connections_installed) {
        connect(horizontalHeader(),
                &QHeaderView::sectionResized,
                this,
                [this](int section, int /*old_size*/, int /*new_size*/) {
                    if (section != FileExplorerItemModel::NameColumn) {
                        scheduleFitNameColumn();
                    }
                });
        connect(horizontalHeader(), &QHeaderView::sectionResized, this, [this] {
            if (!m_fitting_name) {
                saveColumnState();
            }
        });
        connect(horizontalHeader(), &QHeaderView::sectionMoved, this, [this] {
            saveColumnState();
        });
        m_save_connections_installed = true;
    }
}

void FileExplorerDetailsView::configureExplorerColumns() {
    if (model() == nullptr) {
        return;
    }
    horizontalHeader()->setSectionResizeMode(FileExplorerItemModel::NameColumn,
                                             QHeaderView::Interactive);
    horizontalHeader()->setSectionResizeMode(FileExplorerItemModel::TypeColumn,
                                             QHeaderView::Interactive);
    horizontalHeader()->setSectionResizeMode(FileExplorerItemModel::SizeColumn,
                                             QHeaderView::Interactive);
    horizontalHeader()->setSectionResizeMode(FileExplorerItemModel::ModifiedColumn,
                                             QHeaderView::Interactive);
    horizontalHeader()->setSectionResizeMode(FileExplorerItemModel::CreatedColumn,
                                             QHeaderView::Interactive);
    horizontalHeader()->setSectionResizeMode(FileExplorerItemModel::IdentifierColumn,
                                             QHeaderView::Interactive);
    horizontalHeader()->setSectionResizeMode(FileExplorerItemModel::AttributesColumn,
                                             QHeaderView::Interactive);
    horizontalHeader()->setSectionResizeMode(FileExplorerItemModel::PathColumn,
                                             QHeaderView::Interactive);
}

void FileExplorerDetailsView::saveColumnState() const {
    if (model() == nullptr) {
        return;
    }
    PortableSettings settings;
    settings.beginGroup(QString::fromLatin1(kExplorerDetailsViewGroup));
    settings.setValue(QString::fromLatin1(kHeaderStateKey), horizontalHeader()->saveState());
    QVariantList widths;
    for (int column = 0; column < model()->columnCount(); ++column) {
        widths.append(columnWidth(column));
    }
    settings.setValue(QString::fromLatin1(kColumnWidthsKey), widths);
    // Hidden only while the view was narrow: restored, they show again.
    QVariantList dropped;
    for (const int column : m_dropped_for_room) {
        dropped.append(column);
    }
    settings.setValue(QString::fromLatin1(kDroppedForRoomKey), dropped);
    settings.endGroup();
    settings.sync();
}

void FileExplorerDetailsView::restoreColumnState() {
    if (model() == nullptr) {
        return;
    }
    PortableSettings settings;
    settings.beginGroup(QString::fromLatin1(kExplorerDetailsViewGroup));
    const QByteArray state = settings.value(QString::fromLatin1(kHeaderStateKey)).toByteArray();
    const QVariantList widths = settings.value(QString::fromLatin1(kColumnWidthsKey)).toList();
    const QVariantList dropped = settings.value(QString::fromLatin1(kDroppedForRoomKey)).toList();
    settings.endGroup();
    if (state.isEmpty()) {
        // First run (no saved layout): apply the Files-style default set.
        for (const int column : kDefaultHiddenColumns) {
            setColumnHidden(column, true);
        }
        for (const auto& [column, width] : kDefaultColumnWidths) {
            setColumnWidth(column, width);
        }
    } else {
        horizontalHeader()->restoreState(state);
        for (const QVariant& column : dropped) {
            setColumnHidden(column.toInt(), false);
        }
        // A saved layout says what shows. A column it still hides, after its own dropped list is
        // shown again, was hidden by the technician, here or in another pane that saved it since,
        // and is no longer this view's to bring back for room: in dual pane a column hidden in one
        // pane came back on the other's next refit. The first-run defaults above hide only the
        // opt-in columns, so with no saved layout what this view dropped for room stays its own.
        m_dropped_for_room.removeIf([this](const int column) { return isColumnHidden(column); });
    }
    // Every column is the user's to resize and the last fills the row (UI standard, column
    // sizing). A saved header state carries its own resize modes and stretch setting, and an older
    // one said Stretch on Path and no stretch at all, so every restore sets them again: set only
    // in setModel, the restore on show took them away, and the gate's "last column does not fill
    // the row" and "Path is not user-resizable (mode 1)" came and went with whatever the shared
    // settings file held (EMAIL's chain8 and INTDRY round 3, 2026-11-24).
    configureExplorerColumns();
    horizontalHeader()->setStretchLastSection(true);
    for (int column = 0; column < widths.size() && column < model()->columnCount(); ++column) {
        const int width = widths.at(column).toInt();
        if (width > 0) {
            setColumnWidth(column, width);
        }
    }
}

}  // namespace sak
