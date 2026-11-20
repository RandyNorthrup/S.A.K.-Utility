// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/profile_folder_listing.h"
#include "sak/user_profile_types.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>

#include <atomic>
#include <deque>
#include <memory>
#include <vector>

class QTimer;
class QTreeWidgetItem;
class QVBoxLayout;

namespace sak {

class BusyStrip;

/// What one background read hands the dialog: a profile folder's listing and, for a custom folder
/// being added, its size.
struct FolderReadResult {
    ProfileFolderListing listing;
    bool custom{false};
    CustomFolderTotals custom_totals;
};

/// How far one background read has got, written by the reading thread, read by the dialog's timer.
struct FolderReadProgress {
    std::atomic_int folder_index{0};
    std::atomic_int entries{0};
};

/**
 * @brief Dialog for customizing which folders/files to backup for a specific user
 *
 * Allows granular control over:
 * - Standard folders (Documents, Desktop, Pictures, etc.)
 * - Application data (selective AppData items)
 * - Custom folder additions
 * - Include/exclude patterns per folder
 */
class PerUserCustomizationDialog : public QDialog {
    Q_OBJECT

public:
    /**
     * @brief Constructor. Returns at once: the folders are read on a worker thread while the
     *        dialog shows a busy strip, and each folder's contents appear as it is read.
     * @param profile User profile to customize
     * @param parent Parent widget
     * @param reader Reads one profile folder (readProfileFolder when empty)
     */
    explicit PerUserCustomizationDialog(UserProfile& profile,
                                        QWidget* parent = nullptr,
                                        ProfileFolderReader reader = {});

    /// Stops any read still running, without waiting for it.
    ~PerUserCustomizationDialog() override;

    PerUserCustomizationDialog(const PerUserCustomizationDialog&) = delete;
    PerUserCustomizationDialog& operator=(const PerUserCustomizationDialog&) = delete;
    PerUserCustomizationDialog(PerUserCustomizationDialog&&) = delete;
    PerUserCustomizationDialog& operator=(PerUserCustomizationDialog&&) = delete;

    /// True while any folder is still being read.
    [[nodiscard]] bool isReadingFolders() const;

    /**
     * @brief Get updated folder selections
     * @return Modified folder selections
     */
    [[nodiscard]] QVector<FolderSelection> getFolderSelections() const;

    /// @brief Commit the working copy to the caller's profile (OK only)
    void accept() override;

    /// @brief Stop any read and discard the working copy
    void reject() override;

    /// @brief @p folder_path relative to @p profile_path, or empty when it is not inside it. A
    /// backup stores each file by where it sits in the profile, so anywhere else has no place.
    [[nodiscard]] static QString pathInsideProfile(const QString& profile_path,
                                                   const QString& folder_path);

Q_SIGNALS:
    /// Every read the dialog started has ended (finished, stopped or failed).
    void folderReadingFinished();

private Q_SLOTS:
    void onSelectAll();
    void onSelectNone();
    void onSelectRecommended();
    void onTreeItemChanged(QTreeWidgetItem* item, int column);
    void onAddCustomFolder();
    void onRemoveFolder();
    void onExpandAll();
    void onCollapseAll();
    void updateSummary();

private:
    void setupUi();
    void setupUi_foldersSection(QVBoxLayout* main_layout);
    void setupReadFeedback(QVBoxLayout* folders_layout);
    void setupUi_appDataSection(QVBoxLayout* main_layout);
    void setupUi_dialogButtons(QVBoxLayout* main_layout);
    void populateTree();
    QTreeWidgetItem* addPendingFolderItem(const FolderSelection& selection);
    void startRead(const QStringList& relative_paths, bool custom);
    void onFolderRead(const FolderReadResult& result);
    void onReadJobFinished(QFutureWatcher<FolderReadResult>* watcher);
    void stopReads();
    void stopCustomRead(const QString& relative_path) const;
    void showReadProgress();
    void finishReadFeedback();
    [[nodiscard]] QTreeWidgetItem* pendingItemFor(const QString& relative_path) const;
    [[nodiscard]] QString displayNameOf(const QString& relative_path) const;
    void fillFolderItem(QTreeWidgetItem* item, const ProfileFolderListing& listing);
    void fillNextSlice();
    [[nodiscard]] bool selectionOf(const QString& relative_path) const;
    [[nodiscard]] QTreeWidgetItem* fillingItemFor(const QString& relative_path) const;
    void finishReadsIfDone();
    void applyCustomTotals(const FolderReadResult& result);
    void dropUnfinishedCustomFolder(const QString& relative_path);
    void updateOkButton();
    void setChildrenCheckState(QTreeWidgetItem* item, Qt::CheckState state) const;
    void updateParentCheckState(QTreeWidgetItem* item);
    void updateFolderCheckStates(QTreeWidgetItem* item);
    [[nodiscard]] qint64 calculateTotalSize() const;
    /// @brief Set `selected` on every folder selection in the working copy
    void setAllFolderSelected(bool selected);
    /// @brief Reflect the working copy's folder selections into the tree
    void applyProfileSelectionsToTree();

    UserProfile& m_target;  // Caller's live profile; written only on accept()
    UserProfile m_profile;  // Working copy edited by the dialog
    ProfileFolderReader m_reader;

    /// A read running on a worker thread: the standard folders together, or one custom folder.
    struct ReadJob {
        QFutureWatcher<FolderReadResult>* watcher{nullptr};
        std::shared_ptr<FolderReadProgress> progress;
        QStringList display_names;
        QStringList relative_paths;
        bool custom{false};
    };
    std::vector<ReadJob> m_reads;

    /// A read folder whose rows are still being added, a slice per event-loop turn, so a folder
    /// with tens of thousands of entries never holds the GUI thread for long.
    struct PendingFill {
        QString relative_path;
        std::shared_ptr<const QVector<ProfileFolderEntry>> children;
        qsizetype next{0};
    };
    std::deque<PendingFill> m_fills;
    bool m_fill_scheduled{false};
    QStringList m_read_errors;
    QStringList m_stopped_notes;
    bool m_read_stopped{false};
    QTimer* m_progress_timer{nullptr};
    BusyStrip* m_busy_strip{nullptr};

    // UI Components
    QLabel* m_usernameLabel{nullptr};
    QLabel* m_profilePathLabel{nullptr};
    QLabel* m_summaryLabel{nullptr};

    QTreeWidget* m_folderTree{nullptr};
    QPushButton* m_selectAllButton{nullptr};
    QPushButton* m_selectNoneButton{nullptr};
    QPushButton* m_selectRecommendedButton{nullptr};
    QPushButton* m_addCustomButton{nullptr};
    QPushButton* m_removeButton{nullptr};
    QPushButton* m_customizeButton{nullptr};

    QPushButton* m_okButton{nullptr};
    QPushButton* m_cancelButton{nullptr};
};

}  // namespace sak
