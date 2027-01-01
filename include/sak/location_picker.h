// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file location_picker.h
/// @brief One row to choose where a file tool works: an editable location box listing the
///        file-system targets, and Browse beside it.
///
/// Owner ruling (2026-11-20): File Organizer, Duplicate Finder and Advanced Search each had a row
/// of a target list with Refresh, Scan Disks and Add Raw/Image beside it, and (File Organizer) a
/// second row of a path and Browse. One row replaces both: the box lists the targets under its two
/// actions, "+ Add raw disk or image..." and "Scan disks...", and a separator, put there by
/// sak::ui::ComboAddEntry, the one drop-down action mechanism (UI standard section 10: the Add on
/// top, a further action under it). Choosing an action runs it and leaves the location as it was.
/// The quick targets (Home and the mounted volumes) are
/// read again, off the UI thread, each time the list opens, so there is no Refresh button; the
/// slow disk and partition scan stays behind "Scan disks...". A typed path names the target it is
/// on, or is a plain local folder.

#pragma once

#include "sak/file_management_file_system.h"

#include <QPointer>
#include <QString>
#include <QVector>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <optional>

class QComboBox;
class QPushButton;

namespace sak::ui {
class ComboAddEntry;
}  // namespace sak::ui

namespace sak {

/// What "Scan disks..." found: every target, and whether the scan saw every disk.
struct LocationScanResult {
    QVector<FileManagementTarget> targets;
    /// False when a disk's partitions could not be listed or the scan noted warnings, so the list
    /// may be missing some.
    bool complete{true};
};

/// Where the picker's targets come from. The application uses system(); a test passes its own.
struct LocationPickerSources {
    /// The quick targets (Home and the mounted volumes), read again each time the list opens. Run
    /// off the UI thread: a volume that is slow to answer must not hold the window.
    std::function<QVector<FileManagementTarget>()> fast_targets;
    /// "Scan disks...": every disk and partition. Takes seconds; run off the UI thread.
    std::function<LocationScanResult()> scan_targets;
    /// "Add raw disk or image...": asks for a raw device or image file and its file system, on
    /// the UI thread; nullopt when the technician cancels.
    std::function<std::optional<FileManagementTarget>(QWidget* parent)> add_manual_target;

    /// The real sources: FileManagementFileSystemBridge::mountedTargets, a full storage
    /// inventory, and the "Add Raw or Image Target" dialog.
    [[nodiscard]] static LocationPickerSources system();
};

/// The location row: the editable box with its drop-down list, and Browse.
class LocationPicker final : public QWidget {
    Q_OBJECT

public:
    /// What one row of the box's list is.
    enum class Entry : std::uint8_t {
        None,           ///< No row, or the separator
        ScanDisks,      ///< "Scan disks..."
        AddRawOrImage,  ///< "+ Add raw disk or image..."
        Target,         ///< One of targets()
    };

    explicit LocationPicker(QWidget* parent = nullptr);
    explicit LocationPicker(LocationPickerSources sources, QWidget* parent = nullptr);
    ~LocationPicker() override;

    LocationPicker(const LocationPicker&) = delete;
    LocationPicker& operator=(const LocationPicker&) = delete;
    LocationPicker(LocationPicker&&) = delete;
    LocationPicker& operator=(LocationPicker&&) = delete;

    /// Sets the quick targets now. With no location yet, the first target is chosen, as a page
    /// opens on its first target.
    void setFastTargets(const QVector<FileManagementTarget>& targets);
    /// Reads the quick targets now, on this thread (a page's first list), as setFastTargets.
    void reloadFastTargets();

    /// Every target listed: the quick ones, then what a scan added, then raw or image targets.
    [[nodiscard]] QVector<FileManagementTarget> targets() const;
    /// The target the location names, whole (blockers and capabilities included): a target
    /// chosen from the list; for a typed path, the target it is on or a plain local folder; and
    /// an empty target (no root path) when the box is empty or names nothing listed.
    [[nodiscard]] const FileManagementTarget& currentTarget() const;
    /// The box's text, trimmed.
    [[nodiscard]] QString location() const;
    /// The folder to work in: the location on a local file system, "/" (the target's root) on a
    /// target that is not, and the location as typed when it names nothing.
    [[nodiscard]] QString workingPath() const;

    /// Puts @p text in the box, as if typed.
    void setLocation(const QString& text);
    /// Chooses targets().at(@p target_index), as the list does; out of range does nothing.
    void chooseTarget(int target_index);

    /// The accessible name and description of the box.
    void setAccessibleNames(const QString& name, const QString& description = {});
    /// The title of Browse's folder dialog.
    void setBrowseCaption(const QString& caption);

    /// The row of the box's list that holds @p entry's first instance, or -1.
    [[nodiscard]] int rowOf(Entry entry) const;
    /// What row @p row of the box's list is.
    [[nodiscard]] Entry entryAt(int row) const;

    /// True while the quick targets are being read again.
    [[nodiscard]] bool isRefreshing() const;
    /// True while "Scan disks..." runs.
    [[nodiscard]] bool isScanning() const;

    [[nodiscard]] QComboBox* box() const;
    [[nodiscard]] QPushButton* browseButton() const;

    /// The target @p text names among @p targets: one whose label it is; one whose root it is;
    /// for a local path, the local target with the longest root it lies under, or else a plain
    /// local folder; and an empty target when it is empty or names none of these.
    [[nodiscard]] static FileManagementTarget resolve(const QString& text,
                                                      const QVector<FileManagementTarget>& targets);
    /// What the box shows for @p target: a local target's root as Windows writes it ("C:\"),
    /// another target's label.
    [[nodiscard]] static QString displayText(const FileManagementTarget& target);

    /// "Scan disks...": lists every disk and partition off the UI thread, then adds what it found.
    void scanDisks();
    /// "+ Add raw disk or image...": asks for one, adds it and chooses it.
    void addRawOrImage();
    /// Reads the quick targets again off the UI thread (each time the list opens).
    void refreshFastTargets();

Q_SIGNALS:
    /// The location changed: typed, browsed or chosen.
    void locationChanged();
    /// The target the location names changed (another target, or none).
    void targetChanged();
    /// Browse chose @p path.
    void locationBrowsed(const QString& path);
    /// A scan started or ended, for the status bar.
    void statusMessage(const QString& message, int timeout_ms);

private:
    void buildUi();
    void rebuildList();
    void onEditTextChanged(const QString& text);
    void onIndexChanged(int row);
    void onActivated(int row);
    void onBrowseClicked();
    /// Resolves @p text, keeping a target chosen from the list while the box still shows it.
    void applyText(const QString& raw);
    /// Puts the location back after the box passed through an action or the separator.
    void restoreBox();
    void showTarget(const FileManagementTarget& target);
    void setScanEntryBusy(bool busy);
    [[nodiscard]] int rowOfTarget(const QString& target_id) const;
    [[nodiscard]] bool isActionText(const QString& text) const;

    LocationPickerSources m_sources;
    QComboBox* m_box{nullptr};
    /// The box's actions and the separator under them (owned by the box).
    ui::ComboAddEntry* m_actions{nullptr};
    QPushButton* m_browse{nullptr};
    QString m_browse_caption;

    QVector<FileManagementTarget> m_fast;
    QVector<FileManagementTarget> m_scanned;
    QVector<FileManagementTarget> m_manual;

    FileManagementTarget m_current;
    /// The id of the target last chosen from the list, kept while the box still shows it: two
    /// targets can share a root (a mounted volume and its partition from a scan).
    QString m_chosen_id;
    QString m_location;
    /// Set while the picker changes the box itself, so its own changes are not read as typing.
    bool m_updating{false};
    bool m_refreshing{false};
    bool m_scanning{false};
};

}  // namespace sak
