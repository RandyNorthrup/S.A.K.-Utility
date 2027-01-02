// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/linux_iso_downloader.h"

#include <QComboBox>
#include <QDialog>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QProgressBar>
#include <QPushButton>
#include <QString>

class QVBoxLayout;
class LinuxISODownloader;

/**
 * @brief Dialog for downloading boot images from the download library
 *
 *   1. Filter by category (optional) and pick an image. Each row shows the release the vendor
 *      publishes now, and its date, looked up when the dialog opens; a row whose vendor listing
 *      could not be read says so and names the pinned release it would offer instead.
 *   2. The details show what the image is for, its release, how its integrity is proved, and how
 *      it boots (BIOS, UEFI, Secure Boot).
 *   3. Choose where to save it (the program's own data\downloads folder by default) and start.
 *
 * Progress, speed, verification and every mirror's failure are reported as the download runs.
 */
class LinuxISODownloadDialog : public QDialog {
    Q_OBJECT

public:
    explicit LinuxISODownloadDialog(LinuxISODownloader* downloader, QWidget* parent = nullptr);
    ~LinuxISODownloadDialog() override;

    LinuxISODownloadDialog(const LinuxISODownloadDialog&) = delete;
    LinuxISODownloadDialog& operator=(const LinuxISODownloadDialog&) = delete;

    /**
     * @brief Get the downloaded ISO file path
     * @return Path to downloaded ISO, empty if not complete
     */
    QString downloadedFilePath() const { return m_downloadedFilePath; }

Q_SIGNALS:
    void downloadCompleted(const QString& filePath);

protected:
    void showEvent(QShowEvent* event) override;

private:
    /// The status line while the vendors are asked for their current releases.
    [[nodiscard]] static QString lookingUpText();
    /// The status line with nothing selected yet.
    [[nodiscard]] static QString selectAnImageText();

private Q_SLOTS:
    // UI action handlers
    void onCategoryChanged(int index);
    void onDistroSelected();
    void onReleaseResolved(const QString& entry_id);
    void onReleaseResolutionFailed(const QString& entry_id, const QString& error);
    void onBrowseSaveLocation();
    void onStartDownload();
    void onCancelDownload();

    // Downloader progress handlers
    void onPhaseChanged(LinuxISODownloader::Phase phase, const QString& description);
    void onProgressUpdated(int percent, const QString& detail, const QString& percent_text);
    void onSpeedUpdated(double speed_m_bps);
    void onDownloadComplete(const QString& iso_path, qint64 file_size);
    void onDownloadError(const QString& error);
    void onStatusMessage(const QString& message);

private:
    void setupUi();
    void setupUi_selectionGroup(QVBoxLayout* main_layout);
    /// The image's description, release, boot, integrity, notes and homepage.
    QWidget* setupUiDetailsPanel(QWidget* parent);
    void setupUi_progressAndButtons(QVBoxLayout* main_layout);
    void connectSignals();
    void populateDistroList();
    void updateDistroDetails();
    /// The list row's text for @p entry_id: its name, and its release once looked up.
    [[nodiscard]] QString rowText(const QString& entry_id) const;
    void refreshRow(const QString& entry_id);
    void updateDefaultSavePath();
    void updateReleaseDetails();
    [[nodiscard]] static QString bootText(const sak::image_catalog::Entry& entry);
    void updateStartButton();
    void setInputsEnabled(bool enabled);
    /// The progress bar, its text and the detail and speed beside it, as before a download.
    void resetProgressDisplay();
    static QString formatSize(qint64 bytes);

    LinuxISODownloader* m_downloader;

    // ---- Category & Distro Selection ----
    QComboBox* m_category_combo{nullptr};
    QListWidget* m_distro_list_widget{nullptr};
    QLabel* m_distro_description_label{nullptr};
    QLabel* m_distro_version_label{nullptr};
    QLabel* m_distro_size_label{nullptr};
    QLabel* m_distro_homepage_label{nullptr};
    QLabel* m_distro_notes_label{nullptr};
    QLabel* m_distro_integrity_label{nullptr};
    QLabel* m_distro_boot_label{nullptr};

    // ---- Save Location ----
    QLineEdit* m_save_location_edit{nullptr};
    QPushButton* m_browse_save_button{nullptr};

    // ---- Progress ----
    QLabel* m_status_label{nullptr};
    QLabel* m_phase_label{nullptr};
    QProgressBar* m_progress_bar{nullptr};
    QLabel* m_speed_label{nullptr};
    QLabel* m_detail_label{nullptr};

    // ---- Action Buttons ----
    QPushButton* m_start_button{nullptr};
    QPushButton* m_cancel_button{nullptr};
    QPushButton* m_close_button{nullptr};

    // ---- State ----
    QStringList m_current_ids;
    QHash<QString, QString> m_resolution_errors;
    QString m_selectedDistroId;
    /// The default path last put in the save box; a path the user typed is left alone.
    QString m_default_path_shown;
    /// The vendors have been asked for their current releases (the first time the dialog showed).
    bool m_looked_up = false;
    QString m_downloadedFilePath;
    bool m_isDownloading = false;
};
