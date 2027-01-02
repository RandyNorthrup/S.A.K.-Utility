// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_inspector_panel.h
/// @brief UI panel for email & PST/OST/MBOX inspection

#pragma once

#include "sak/email_attachment_saver.h"
#include "sak/email_inspector_controller.h"
#include "sak/email_types.h"
#include "sak/panel_chrome.h"
#include "sak/widget_helpers.h"

#include <QHash>
#include <QIcon>
#include <QRegularExpression>
#include <QWidget>

#include <memory>
#include <optional>
#include <type_traits>

class EmailInspectorPanelTests;
class EmailToolsViewsTests;  // unit-test friend (global namespace)
class EmailPreviewPagesTests;
class QCheckBox;
class QComboBox;
class QDateEdit;
class QGroupBox;
class QHBoxLayout;
class QHeaderView;
class QLabel;
class QLineEdit;
class QMenu;
class QPushButton;
class QSplitter;
class QTabWidget;
class QTableWidget;
class QTextBrowser;
class QTimer;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

namespace sak::email_remote {
class RemoteImageFetcher;
}

namespace sak::ui {
class ViewEmptyState;
}

namespace sak {

class EmailPreviewPane;

/// @brief Email Tools panel providing offline email forensics
///        and data extraction.
///
/// Modern email client layout with a ribbon toolbar at the top,
/// folder tree (left), item list (top-right), and a tabbed detail
/// panel (Content/Headers/Properties/Attachments) on bottom-right.
class EmailInspectorPanel : public QWidget {
    Q_OBJECT

    friend class ::EmailInspectorPanelTests;
    friend class ::EmailToolsViewsTests;
    friend class ::EmailPreviewPagesTests;

public:
    explicit EmailInspectorPanel(QWidget* parent = nullptr);
    ~EmailInspectorPanel() override;

    // Non-copyable, non-movable
    EmailInspectorPanel(const EmailInspectorPanel&) = delete;
    EmailInspectorPanel& operator=(const EmailInspectorPanel&) = delete;
    EmailInspectorPanel(EmailInspectorPanel&&) = delete;
    EmailInspectorPanel& operator=(EmailInspectorPanel&&) = delete;

    /// Access the log toggle switch for MainWindow connection

Q_SIGNALS:
    void statusMessage(const QString& message, int timeout_ms);
    void progressUpdate(int current, int maximum);
    /// An operation ended without finishing (or its bar should go): the status bar's bar hides.
    void progressReset();
    void logOutput(const QString& message);

private Q_SLOTS:
    // -- File Operations -------------------------------------------------
    void onOpenFileClicked();
    void onCloseFileClicked();

    // -- Navigation ------------------------------------------------------
    void onFolderTreeItemClicked(QTreeWidgetItem* item, int column);
    void onItemListCellClicked(int row, int column);
    void onItemListContextMenu(const QPoint& pos);
    void onFolderTreeContextMenu(const QPoint& pos);

    // -- Search ----------------------------------------------------------
    void onSearchClicked();

    // -- Export ----------------------------------------------------------
    void onExportClicked();
    void onExportAttachmentsClicked();

    // -- Modals ----------------------------------------------------------
    void onScanForFilesClicked();
    void onContactsClicked();
    void onCalendarClicked();

    // -- Detail Tabs (Attachments) ---------------------------------------
    void onSaveAttachmentClicked();
    void onSaveAllAttachmentsClicked();

    // -- Controller Signals ----------------------------------------------
    void onStateChanged(EmailInspectorController::State state);
    void onFileOpened(sak::PstFileInfo info);
    void onFolderTreeLoaded(sak::PstFolderTree tree);
    void onFileClosed();
    void onFolderItemsLoaded(uint64_t folder_id, QVector<sak::PstItemSummary> items, int total);
    void onItemDetailLoaded(sak::PstItemDetail detail);
    void onItemPropertiesLoaded(uint64_t item_id, QVector<sak::MapiProperty> properties);
    void onAttachmentContentReady(uint64_t message_id,
                                  int index,
                                  QByteArray attachment_data,
                                  QString filename);
    void onAttachmentContentFailed(uint64_t message_id, int index, const QString& error);
    void onSearchHit(sak::EmailSearchHit hit);
    void onSearchComplete(int total_hits);
    void onSearchCancelled(int partial_hits);
    void onExportStarted(int total);
    void onExportProgress(int done, int total, qint64 bytes);
    void onExportComplete(sak::EmailExportResult result);
    void onErrorOccurred(QString message);

    // MBOX-specific
    void onMboxOpened(int message_count);
    void onMboxMessagesLoaded(QVector<sak::MboxMessage> messages, int total);
    void onMboxMessageDetailLoaded(sak::MboxMessageDetail detail);

private:
    // -- UI Setup --------------------------------------------------------
    void setupUi();
    void setupRedrawTimer();
    void connectController();
    void connectControllerFileSignals();
    void connectControllerNavigationSignals();
    void connectControllerSearchSignals();
    void connectControllerExportSignals();
    void connectControllerCommonSignals();
    void connectControllerMboxSignals();

    // -- Sub-Builders ----------------------------------------------------
    QWidget* createRibbon();
    void addRibbonFileGroup(QHBoxLayout* layout, QWidget* ribbon);
    void addRibbonSearchGroup(QHBoxLayout* layout, QWidget* ribbon);
    void addRibbonActionsGroup(QHBoxLayout* layout, QWidget* ribbon);
    void addRibbonPeopleGroup(QHBoxLayout* layout, QWidget* ribbon);
    QWidget* createSearchFilterRow();
    QWidget* createFolderTreePanel();
    QWidget* createContentArea();
    QWidget* createItemListPanel();
    QVBoxLayout* createItemPagingRow(QWidget* group);
    void configureItemListTable(QWidget* group);
    QWidget* createDetailPanel();
    QWidget* createContentTab();
    QWidget* createHeadersTab();
    QWidget* createPropertiesTab();
    QWidget* createAttachmentsTab();

    // -- Helpers ---------------------------------------------------------
    void disconnectDialogSignals();
    void reconnectDialogSignals();
    void setOperationRunning(bool running);
    void populateFolderTree(const sak::PstFolderTree& tree);
    void addFolderToTree(QTreeWidgetItem* parent, const sak::PstFolder& folder);
    /// Real emails outside the mail tree: reachable, and apart from it. Most stores have none.
    void addFoldersOutsideMailTree(const sak::PstFolderTree& tree);
    [[nodiscard]] static const sak::PstFolder* findIpmSubtree(
        const QVector<sak::PstFolder>& folders);
    [[nodiscard]] static int folderSortOrder(const QString& name, const QString& container_class);
    [[nodiscard]] static QIcon folderIcon(const QString& name);
    /// The folder tree's name for @p folder: its own name, or, when the mail file gives none, the
    /// store's display name (else its file name) for a top-level folder, which stands for the
    /// store (@p store; nullptr for a subfolder), and kNamelessFolderLabel for a subfolder. A blank
    /// name never shows.
    [[nodiscard]] static QString folderLabel(const sak::PstFolder& folder,
                                             const sak::PstFileInfo* store);
    /// Sets @p item's text and accessible text to folderLabel and @p folder's count, in italics
    /// when the folder has no name of its own.
    static void setFolderItemText(QTreeWidgetItem* item,
                                  const sak::PstFolder& folder,
                                  const sak::PstFileInfo* store);
    [[nodiscard]] static bool isHiddenFolder(const QString& name, const QString& container_class);
    /// Whether a folder appears in the tree: anything not hidden, and a hidden system folder that
    /// real emails were found in or under. Empty system folders stay out of the way.
    [[nodiscard]] static bool showsInTree(const sak::PstFolder& folder);
    /// The top-level folders to display, in tree order: hidden (non-mail) folders removed,
    /// the rest sorted by folder priority then case-insensitive name. Returned pointers
    /// alias into @p source, which must outlive them.
    [[nodiscard]] static QVector<const sak::PstFolder*> sortedVisibleFolders(
        const QVector<sak::PstFolder>& source);
    void collectSpecialFolderIds(const sak::PstFolder& folder);
    void populateItemList(const QVector<sak::PstItemSummary>& items);
    void setAllItemListChecks(bool checked);
    void updateItemListHeaderCheckState();
    [[nodiscard]] QVector<uint64_t> checkedItemIds() const;
    /// Item id stored on a row, or nullopt when the row carries none. Not 0-as-sentinel:
    /// an MBOX message_index of 0 is a valid first message.
    [[nodiscard]] std::optional<uint64_t> itemIdForRow(int row) const;
    /// Export the folder named by @p folder_id. The id is passed in rather than
    /// read from the selection, because the folder context menu must export the
    /// folder that was right-clicked and a right-click does not move the
    /// selection. A nullopt id fails visibly instead of exporting the previously
    /// selected folder.
    void exportFolderAs(sak::ExportFormat format, std::optional<uint64_t> folder_id);
    /// Export EVERY mail folder in the open store in a single pass. This is the
    /// whole-store export: the OST Converter writes full mailbox files (MBOX), and
    /// per-message formats belong here, so this is where a technician turns an entire
    /// store into EML/HTML/Text/PDF/CSV without walking the tree folder by folder.
    void exportAllMailFoldersAs(sak::ExportFormat format);
    /// The right-click export entries for a folder, by what it holds.
    void addFolderExportActions(QMenu& menu,
                                const sak::PstFolder* folder,
                                std::optional<uint64_t> folder_id);
    void displayItemDetail(const sak::PstItemDetail& detail);
    void displayNoteDetail(const sak::PstItemDetail& detail);
    /// Collect absolute http(s) image URLs referenced by the current body
    /// HTML and kick off asynchronous downloads for any not already cached.
    /// Re-renders the preview as each download completes.
    void fetchRemoteImages(const QString& body_html);
    /// Stops the Images switch's fetches for the message being left.
    void cancelRemoteFetches();
    void displayProperties(const QVector<sak::MapiProperty>& props);
    void displayAttachments(const QVector<sak::PstAttachmentInfo>& attachments);
    void updateFileInfoBar(const sak::PstFileInfo& info);
    /// @p tone keeps a warning or an error in its color in the status bar.
    void updateStatusBar(const QString& message, StatusTone tone = StatusTone::Normal);
    /// Opens @p path through the controller, saying so in the status at once.
    void openMailFile(const QString& path);
    /// The item list's count, a secondary in the panel's status section (empty removes it).
    void showItemCount(const QString& text);
    void logMessage(const QString& message);
    [[nodiscard]] static QIcon itemTypeQIcon(sak::EmailItemType type);
    [[nodiscard]] static QString itemTypeLabel(sak::EmailItemType type);
    [[nodiscard]] static bool isBlankItem(const sak::PstItemSummary& item);
    void applyPageSize();
    void reloadCurrentPage();
    void updatePageControls();

    /// @brief What a panel search asks for: every field the worker can look in, in one folder
    ///        (@p folder_scope is that folder's id; 0 searches the whole store).
    [[nodiscard]] static sak::EmailSearchCriteria searchCriteria(const QString& query,
                                                                 uint64_t folder_scope);
    /// @brief Search in This Folder: ask what to look for, then search that folder only. The scope
    ///        lasts for this one search, so the ribbon box always means the whole store.
    void searchInFolder(std::optional<uint64_t> folder_id, const QString& folder_name);
    /// @brief Start a search and turn the item list over to its results.
    void startSearch(const QString& query, uint64_t folder_scope, const QString& scope_name);
    void finishSearchResults(int total_hits);
    /// Add whatever the filter row has set. Nothing set leaves a plain search exactly as it was.
    void applySearchFilters(sak::EmailSearchCriteria& criteria) const;
    [[nodiscard]] bool searchFiltersActive() const;
    void updateFilterButton();
    void clearSearchFilters();
    void addFooterControls();
    [[nodiscard]] int currentPageSize() const;
    [[nodiscard]] static QString formatBytes(qint64 bytes);

    // -- Attachment Saving -----------------------------------------------
    /// Both attachment save controls move together; they are locked for the
    /// duration of a batch so a second batch cannot interleave with it.
    void setAttachmentSaveControlsEnabled(bool enabled);
    /// Message a new attachment save must be issued against, or nullopt with the
    /// refusal already surfaced (a batch is running, or no message identity has
    /// been committed).
    [[nodiscard]] std::optional<uint64_t> attachmentSaveSource();
    /// Begin a batch for @p refs into @p dir and issue the content requests.
    /// Surfaces its own refusal and issues nothing when the batch cannot start.
    void startAttachmentBatch(const QString& dir, const QVector<sak::AttachmentRef>& refs);
    /// Show the summary, clear the batch and unlock the controls once every
    /// expected attachment has been accounted for.
    void finishAttachmentBatchIfComplete();

    // -- Controller ------------------------------------------------------
    std::unique_ptr<EmailInspectorController> m_controller;

    // -- Layout ----------------------------------------------------------

    // -- Ribbon Buttons (QToolButton with icon + text below) -------------
    QToolButton* m_scan_files_button{nullptr};
    QToolButton* m_open_button{nullptr};
    QToolButton* m_close_button{nullptr};
    QPushButton* m_export_emails_button{nullptr};
    QToolButton* m_contacts_button{nullptr};
    QToolButton* m_calendar_button{nullptr};
    QToolButton* m_attachments_button{nullptr};
    QLineEdit* m_search_edit{nullptr};
    QPushButton* m_search_button{nullptr};

    // Search filters: a row under the ribbon, hidden until asked for
    QPushButton* m_filter_button{nullptr};
    QWidget* m_filter_row{nullptr};
    QCheckBox* m_filter_from_check{nullptr};
    QDateEdit* m_filter_from_date{nullptr};
    QCheckBox* m_filter_to_check{nullptr};
    QDateEdit* m_filter_to_date{nullptr};
    QCheckBox* m_filter_attachment_check{nullptr};
    QComboBox* m_filter_type_combo{nullptr};
    QLabel* m_filter_mbox_note{nullptr};
    QPushButton* m_filter_clear_button{nullptr};

    // Folder Tree
    QTreeWidget* m_folder_tree{nullptr};

    // Item List
    QTableWidget* m_item_list{nullptr};
    /// Empty/loading overlay for the item list. Shows a loading message while a folder
    /// page is being fetched, and an actionable empty message otherwise.
    ui::ViewEmptyState* m_item_empty_state{nullptr};
    ui::ViewEmptyState* m_attachments_empty_state{nullptr};
    QComboBox* m_page_size_combo{nullptr};
    QToolButton* m_prev_page_button{nullptr};
    QToolButton* m_next_page_button{nullptr};
    QLabel* m_page_label{nullptr};

    // Detail Panel
    QTabWidget* m_detail_tabs{nullptr};
    EmailPreviewPane* m_preview{nullptr};
    QCheckBox* m_html_check{nullptr};
    bool m_show_html{true};
    QCheckBox* m_images_check{nullptr};
    bool m_show_images{false};
    QTextBrowser* m_headers_browser{nullptr};
    QTableWidget* m_properties_table{nullptr};
    QTableWidget* m_attachments_table{nullptr};
    QPushButton* m_save_attachment_button{nullptr};
    QPushButton* m_save_all_attachments_button{nullptr};

    // Splitters
    QSplitter* m_main_splitter{nullptr};
    QSplitter* m_content_splitter{nullptr};

    // Status: the panel's status section and the main window's progress bar (PanelChrome)
    /// The key of the item count in the panel's status section.
    static constexpr const char* kItemCountStatusKey = "items";
    /// Stop control for the running long operation (open/load/export), in the footer row. Shown
    /// and enabled only while an operation is in flight (see setOperationRunning): its click asks
    /// the controller to cooperatively cancel every parser/worker, so a technician is never
    /// stranded watching an indeterminate progress bar with no way out.
    QPushButton* m_cancel_operation_button{nullptr};

    // Search results
    QTableWidget* m_search_results_table{nullptr};

    // -- Log Toggle ------------------------------------------------------

    // -- State -----------------------------------------------------------
    bool m_dialog_active{false};
    /// True while the item list shows search hits rather than a folder page.
    bool m_showing_search_results{false};
    QString m_search_scope_name;  ///< Folder the last search was limited to; empty = whole store
    /// True while an MBOX store is open. MBOX has a single synthetic root folder whose
    /// id is 0, and 0 is otherwise the "no folder selected" sentinel; this flag lets the
    /// paging path tell the two apart so clicking the MBOX Inbox actually loads messages.
    bool m_mbox_active{false};
    /// Remaining QTreeWidgetItem budget while building the folder tree from an untrusted
    /// PST/OST hierarchy. Reset per load; folders past it are not materialized (a hostile
    /// store cannot exhaust memory by declaring an unbounded folder breadth/depth).
    int m_folder_tree_budget{0};
    uint64_t m_current_folder_id{0};
    /// Identity of the message the detail view actually holds: committed from the
    /// id the detail response itself carried, never from the most recently clicked
    /// row. Not 0-as-sentinel -- an MBOX message_index of 0 is a valid message, so
    /// "nothing committed" is absence, not zero.
    std::optional<uint64_t> m_current_item_id;
    /// Identity of the message whose MAPI properties the properties tab shows.
    /// Kept separate because properties arrive in their own response.
    std::optional<uint64_t> m_properties_item_id;
    int m_current_page{0};
    int m_current_total{0};
    sak::PstItemDetail m_current_detail;
    QVector<sak::PstItemSummary> m_current_items;

    // Inline image cache keyed by Content-Id for the currently displayed
    // message.  Populated asynchronously as attachments arrive; consumed by
    // `displayItemDetail` to inline `cid:` references as `data:` URIs so the
    // preview renders correctly without relying on `QTextDocument`'s resource
    // cache (which `setHtml` clears on every call).
    QHash<QString, QByteArray> m_inline_images;

    // Remote (http/https) image cache keyed by absolute URL for the current
    // message.  Only populated when the Images toggle is on; consumed the
    // same way as `m_inline_images` -- inlined as `data:` URIs so that
    // `QTextBrowser` (which has no network stack) can render them.
    QHash<QString, QByteArray> m_remote_images;
    email_remote::RemoteImageFetcher* m_remote_fetch{nullptr};

    // Debounce timer that coalesces multiple asynchronous image-arrival
    // events (inline CID attachments + remote HTTP downloads) into a
    // single `displayItemDetail` repaint.  Without this, a message with
    // N remote images triggers N full `QTextBrowser::setHtml` parses.
    QTimer* m_redraw_timer{nullptr};

    // Save state -- shared batch saver
    sak::AttachmentBatchSave m_batch_save;

    // Cached folder IDs for modals
    QVector<uint64_t> m_contact_folder_ids;
    QVector<uint64_t> m_calendar_folder_ids;
    sak::PstFolderTree m_cached_folder_tree;
    /// The open store, for the folder tree's top-level names (folderLabel).
    sak::PstFileInfo m_store_info;

    // -- Item List Columns -----------------------------------------------
    enum ItemColumn {
        ColSelect = 0,
        ColSubject,
        ColFrom,
        ColDate,
        ColSize,
        ColType,
        ColCount,
    };
};

// -- Compile-Time Invariants --------------------------------------------------

static_assert(std::is_base_of_v<QWidget, EmailInspectorPanel>,
              "EmailInspectorPanel must inherit QWidget.");
static_assert(!std::is_copy_constructible_v<EmailInspectorPanel>,
              "EmailInspectorPanel must not be copy-constructible.");

}  // namespace sak
