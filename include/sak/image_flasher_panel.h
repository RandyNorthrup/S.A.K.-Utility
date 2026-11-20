// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QCheckBox>
#include <QDateTime>
#include <QGridLayout>
#include <QGroupBox>
#include <QHash>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

// Forward declarations
class ImageFlasherPanelTests;
class DriveScanner;
class FlashCoordinator;
class WindowsISODownloader;
class LinuxISODownloader;
class QVBoxLayout;
class QThread;
class QSystemTrayIcon;
class WindowsUSBCreator;

namespace sak {
class VentoyDriveWriter;
struct FlashResult;
struct FlashProgress;
enum class FlashState;
class LogToggleSwitch;

/**
 * @brief Image Flasher Panel
 *
 * Provides comprehensive UI for flashing disk images to USB drives and SD cards.
 * Based on balena.io Etcher functionality with Windows-specific optimizations.
 *
 * Features:
 * - Select image files (ISO, IMG, WIC, GZ, BZ2, XZ, DSK)
 * - Automatic image decompression
 * - Multi-drive selection with safety checks
 * - Parallel writing to multiple drives
 * - SHA-512 verification
 * - Download Windows 11 ISOs directly
 * - Download Linux distribution ISOs
 * - Real-time progress tracking
 * - System drive protection
 *
 * Workflow:
 * 1. Select Image - Choose file or download Windows 11, then Flash to Disk
 * 2. Select Target(s) - Choose one or more drives, then Flash
 * 3. Write with progress and verification
 *
 * Thread-Safety: UI updates occur on main thread.
 * Flash operations use separate threads with signal/slot communication.
 */
class ImageFlasherPanel : public QWidget {
    Q_OBJECT
    friend class ::ImageFlasherPanelTests;

public:
    explicit ImageFlasherPanel(QWidget* parent = nullptr);
    ~ImageFlasherPanel() override;

    // Disable copy and move
    ImageFlasherPanel(const ImageFlasherPanel&) = delete;
    ImageFlasherPanel& operator=(const ImageFlasherPanel&) = delete;
    ImageFlasherPanel(ImageFlasherPanel&&) = delete;
    ImageFlasherPanel& operator=(ImageFlasherPanel&&) = delete;

    /**
     * @brief Load an image file directly (for drag-drop or command line)
     * @param file_path Path to image file
     * @return true if image loaded successfully
     */
    bool loadImageFile(const QString& file_path);

    /** @brief Access the log toggle switch for MainWindow connection */
    [[nodiscard]] LogToggleSwitch* logToggle() const { return m_log_toggle; }

Q_SIGNALS:
    void flashCompleted(int driveCount, qint64 totalBytes);
    void flashFailed(const QString& error);
    void flashCancelled();
    void statusMessage(const QString& message, int timeout_ms);
    void progressUpdate(int current, int maximum);
    /// The operation ended without running to its end (refused, failed or cancelled): the
    /// status bar hides its progress bar at once, as when idle (MainWindow::resetProgress).
    void progressReset();
    void logOutput(const QString& message);

private Q_SLOTS:
    // Step 1: Image Selection
    /** @brief Open a file dialog to choose a local image file */
    void onSelectImageClicked();
    /** @brief Launch the Windows 11 ISO download dialog */
    void onDownloadWindowsClicked();
    /** @brief Open the Microsoft Windows download page in a browser */
    void onOpenMicrosoftWindowsDownloadClicked();
    /** @brief Launch the Linux distribution ISO download dialog */
    void onDownloadLinuxClicked();
    /** @brief Handle a successfully chosen image path; returns false when the image fails
     *         validation (missing/empty/directory/declined-unknown-format) so no selection is made
     *         and navigation stays disabled (fail closed). */
    bool onImageSelected(const QString& image_path);
    /** @brief Select a finished download and ask, in the one box it gets, whether to flash it */
    void offerToFlashDownloadedImage(const QString& file_path,
                                     const QString& title,
                                     const QString& headline);
    /** @brief Handle a completed Windows ISO download */

    // Step 2: Drive Selection
    /** @brief Refresh the drive list after a scan completes */
    void onDriveListUpdated();
    /** @brief Update UI state when drive selection changes */
    void onDriveSelectionChanged();

    // Step 3: Flash
    /** @brief Start writing the selected image to the selected drives */
    void onFlashClicked();
    /** @brief Update progress indicators from the flash coordinator */
    void onFlashProgress(const FlashProgress& progress);
    /** @brief Update the UI when the flash state machine transitions */
    void onFlashStateChanged(FlashState new_state, const QString& message);
    /** @brief Handle final flash result (success or failure details) */
    void onFlashCompleted(const FlashResult& result);
    /** @brief Display a flash error and transition to error state */
    void onFlashError(const QString& error);
    /** @brief Request cancellation of the in-progress flash operation */
    void onCancelClicked();

private:
    /** @brief Build the panel layout and stacked-widget pages */
    void setupUi();
    /** @brief Make the Log footer row and put Settings, Back, Flash to Disk and Flash in it */
    void setupNavigationButtons(QVBoxLayout* page_layout);
    /// Sizes the page stack to the page at @p current, not the tallest page.
    void fitStackToPage(int current);
    void setupBackButton();
    /** @brief Build the image-selection wizard page */
    void createImageSelectionPage();
    /** @brief Create download cards and select-file button */
    void createDownloadCards(QVBoxLayout* page_layout);
    void addMicrosoftDownloadCard(QHBoxLayout* card_row);
    void addUupDownloadCard(QHBoxLayout* card_row);
    void addLinuxDownloadCard(QHBoxLayout* card_row);
    void createSelectImageButton(QVBoxLayout* page_layout);
    /// @brief Configuration for an ISO download card
    struct IsoCardConfig {
        QString icon_path;
        QString title;
        QString description;
        QString button_text;
        QString access_name;
        QString tip;
    };

    /** @brief Build a single ISO download card */
    QFrame* buildIsoDownloadCard(QWidget* parent,
                                 const IsoCardConfig& config,
                                 QPushButton*& button_out);
    /** @brief Build the drive-selection wizard page */
    void createDriveSelectionPage();
    /** @brief Build the flash-progress wizard page */
    void createFlashProgressPage();
    /** @brief Build the completion/summary wizard page */
    void createCompletionPage();

    /** @brief Show or hide the footer's Back, Flash to Disk, Flash and Flash Another per page */
    void updateNavigationButtons();
    /// The drive count goes to the status bar while drive selection is shown.
    void updateDriveCountStatus(int current_index);
    /** @brief Flash on step 2 when nothing runs; Cancel on the progress page, spent once asked */
    void updateFlashAndCancelButtons(int current_index);
    /** @brief Validate the selected image file: returns true only when it exists, is a regular
     *         readable non-empty file and either has a known format or the user confirmed an
     *         unknown format. Fail closed: an invalid image returns false. */
    [[nodiscard]] bool validateImageFile(const QString& file_path);
    /** @brief Re-validate the selected image just before flashing: still exists as a regular file
     *         with the same size and modification time captured at selection (guards a source-file
     *         swap between selection and flash). */
    [[nodiscard]] bool selectedImageUnchanged() const;
    /** @brief Re-verify every selected drive still maps to the same physical device (identity
     *         signature captured at selection); guards a removable-drive swap / disk-number reuse
     *         between selection and the confirmed write. */
    [[nodiscard]] bool selectedDrivesIdentityUnchanged() const;
    /** @brief Fail-closed gate run at confirmation: image and every target drive must still match
     *         what was selected; warns and returns false otherwise. */
    [[nodiscard]] bool confirmSelectionStillValid();
    /// Which writer an image needs: raw imaging, the Windows USB creator (an install ISO), or a
    /// Ventoy drive (an image the download library says starts only from one).
    enum class ImageWriter : std::uint8_t {
        Raw,
        WindowsUsb,
        Ventoy,
    };
    /** @brief Ask the user to confirm before destructive write */
    void showConfirmationDialog();
    /** @brief Take the UI into the flashing state and hand off to the right writer. Called only
     *         after every refusal gate has passed and the user has confirmed. */
    void beginConfirmedFlash(ImageWriter writer, bool may_install = false);
    /// The raw-image write's start, run from the event loop once the progress page has painted.
    void startRawFlash();
    /** @brief Build a formatted list of selected drives and detect system drives */
    QStringList buildDriveDetailsList(bool& has_system_drive) const;
    /** @brief Selected drives at or above the configured large-drive threshold, formatted for
     *         display. A drive whose capacity cannot be read is included: an unreadable capacity
     *         is exactly what the warning guards against, so it is not silently passed. */
    [[nodiscard]] QStringList selectedDrivesOverThreshold(qint64 threshold_bytes) const;
    /** @brief Extra confirmation when a target exceeds the large-drive threshold and the warning
     *         is enabled. Returns true to continue; false when the user declined (or the setting
     *         is off but nothing is oversized). */
    [[nodiscard]] bool confirmLargeDrives();
    /** @brief Build the completion page's detail text, including the per-drive eject outcome when
     *         eject-on-completion was applied. */
    [[nodiscard]] static QString buildCompletionDetails(const FlashResult& result);
    /** @brief Show a desktop notification for a finished flash, when the setting is enabled and
     *         the system tray can actually display one. Logs and does nothing otherwise -- it never
     *         reports a notification it did not show. */
    void notifyFlashFinished(const FlashResult& result);
    /** @brief Build the destructive-operation confirmation message */
    QString buildFlashConfirmationMessage(const QStringList& drive_details,
                                          ImageWriter writer) const;
    /** @brief The erase confirmation for a raw or Windows USB write; true when confirmed */
    [[nodiscard]] bool confirmErase(const QStringList& drive_details, ImageWriter writer);
    /** @brief For an image that goes on a Ventoy drive: one drive, and either "add it to this
     *         Ventoy drive" or, for a drive without Ventoy, the erase confirmation and then the
     *         typed one. @p may_install says which was confirmed. */
    [[nodiscard]] bool confirmVentoyTarget(const QStringList& drive_details, bool* may_install);
    /** @brief The technician types ERASE to confirm erasing @p drive; true only for that */
    [[nodiscard]] bool typedEraseConfirmed(const QString& drive);
    /** @brief Add the selected image to the selected drive with VentoyDriveWriter */
    void createVentoyDrive(bool may_install);
    /** @brief Wire signal/slot connections for the Ventoy writer worker */
    void connectVentoyWriterSignals(sak::VentoyDriveWriter* writer, QThread* thread);
    /** @brief Track a drive tool (WindowsUSBCreator, VentoyDriveWriter) running on @p thread */
    void adoptDriveTool(QObject* tool, std::function<void()> cancel, QThread* thread);
    /** @brief A drive tool's run ended: forget it, and report a success like a raw write's */
    void onDriveToolCompleted();

    /** @brief Return true if the device path belongs to the OS drive */
    bool isSystemDrive(const QString& device_path) const;

    /// @brief Push the persisted Image Flasher settings into the flash coordinator.
    ///        Called immediately before each raw-image flash starts.
    void applyFlasherSettings();
    /** @brief Return true if the ISO is a Windows installer (needs special handling) */
    /** @brief Create a bootable Windows USB instead of raw flash */
    void createWindowsUSB();
    /** @brief Wire signal/slot connections for the Windows USB creator worker */
    void connectWindowsUSBCreatorSignals(WindowsUSBCreator* creator, QThread* thread);
    /// Destruction-only: cancels a running Windows USB creation and joins its thread within a
    /// bound, or reports the overrun and hands the thread and creator to ThreadCustody.
    void retireWindowsUsbCreationOnDestroy();
    /// Exit-flow cancel: signals both writers to stop, without the Cancel button's prompt.
    void cancelWritesForExit();
    /** @brief Parse disk number from PhysicalDrive device path; returns empty on failure */
    /// @brief Work out which writer the selected image needs, from what is inside it. Returns
    /// false,
    ///        having told the user, when that cannot be read.
    [[nodiscard]] std::optional<ImageWriter> decideImageWriter();
    /// @brief Tell the user a run failed and what state the drive is in, then return to step 2.
    void showFlashFailure(const QString& error, const QString& drive_state);
    /// What a cancelled run had done to its targets, as far as its writer reported.
    enum class CancelledWrite {
        NothingWritten,
        Written,
        Unknown
    };
    /// The sentence that says what a cancelled run left on its target drive or drives.
    [[nodiscard]] static QString cancelledDriveState(CancelledWrite written, qsizetype drive_count);
    /// @brief End a cancelled run on the completion page: "Flash cancelled", what the drive
    ///        holds now, and, when the coordinator reported one, the run's result.
    void showCancelledOutcome(const QString& drive_state, const FlashResult* result);
    /// True while either writer can still report how its run ended.
    [[nodiscard]] bool writerStillRunning() const;
    /// @brief The Windows USB writer stopped short: a cancelled outcome when the technician asked
    ///        for it, otherwise a failure that says whether the drive was changed.
    void onWindowsUsbFailed(const QString& error, bool target_written);
    QString parseDiskNumberFromDevicePath(const QString& device_path);
    /** @brief Find the display text for a drive by matching its device path in the list widget */
    QString findDriveDisplayText(const QString& device_path) const;
    /** @brief Format a byte count as a human-readable string */
    static QString formatFileSize(qint64 bytes);
    /// The last question before a flash erases its targets: Yes in the danger tone, No the
    /// default. It offered a blue Yes, while Batch Uninstall's destructive action is red (review
    /// 4, Y12).
    static std::unique_ptr<QMessageBox> eraseConfirmation(QWidget* parent, const QString& message);
    /** @brief Format a transfer speed in MB/s */
    QString formatSpeed(double mbps) const;
    /** @brief Run ISO analysis and populate the info group box */
    void populateIsoInfo(const QString& image_path);

    // UI Components
    QStackedWidget* m_stacked_widget{nullptr};

    // Step 1: Image Selection
    QWidget* m_image_selection_page{nullptr};
    QPushButton* m_select_image_button{nullptr};
    QPushButton* m_download_windows_button{nullptr};
    QPushButton* m_microsoft_windows_download_button{nullptr};
    QPushButton* m_download_linux_button{nullptr};
    QLabel* m_image_path_label{nullptr};
    QString m_detected_format;

    // ISO analysis info display
    QGroupBox* m_iso_info_group{nullptr};
    QGridLayout* m_iso_info_grid{nullptr};
    QLabel* m_info_os_label{nullptr};
    QLabel* m_info_arch_label{nullptr};
    QLabel* m_info_size_label{nullptr};
    QLabel* m_info_format_label{nullptr};
    QLabel* m_info_boot_label{nullptr};
    QLabel* m_info_filesys_label{nullptr};
    QLabel* m_info_vol_label{nullptr};
    QLabel* m_info_publisher_label{nullptr};
    QLabel* m_info_date_label{nullptr};
    QLabel* m_info_editions_label{nullptr};

    // Step 2: Drive Selection
    QWidget* m_drive_selection_page{nullptr};
    QListWidget* m_drive_list_widget{nullptr};
    QCheckBox* m_show_all_drives_check_box{nullptr};

    // Step 3: Flash Progress
    QWidget* m_flash_progress_page{nullptr};
    QLabel* m_flash_state_label{nullptr};
    QLabel* m_flash_details_label{nullptr};
    QLabel* m_flash_speed_label{nullptr};
    QPushButton* m_cancel_button{nullptr};

    // Step 4: Completion
    QWidget* m_completion_page{nullptr};
    QGroupBox* m_completion_group{nullptr};
    QLabel* m_completion_message_label{nullptr};
    QLabel* m_completion_details_label{nullptr};
    QPushButton* m_flash_another_button{nullptr};

    // Navigation: every step button is in the Log footer row (sak::PanelChrome)
    QPushButton* m_back_button{nullptr};
    // Step 1's one way on, shown once an image is selected
    QPushButton* m_flash_to_disk_button{nullptr};
    QPushButton* m_flash_button{nullptr};
    QPushButton* m_settings_button{nullptr};

    // Core components
    std::unique_ptr<DriveScanner> m_drive_scanner;
    std::unique_ptr<FlashCoordinator> m_flash_coordinator;
    std::unique_ptr<WindowsISODownloader> m_iso_downloader;
    std::unique_ptr<LinuxISODownloader> m_linux_iso_downloader;

    // State
    QString m_selected_image_path;
    qint64 m_image_size{0};
    // Modification time captured when the image was selected, so a source-file swap before flash
    // can be detected (size alone would miss a same-size replacement).
    QDateTime m_image_last_modified;
    QStringList m_selected_drives;
    // device_path -> identity signature (name|size|busType|blockSize) captured at selection, so a
    // removable-drive swap or disk-number reuse before the write can be detected and refused.
    QHash<QString, QString> m_selected_drive_signatures;
    bool m_is_flashing{false};
    // Cancel was confirmed and the writer told to stop; the run ends when it reports.
    bool m_cancel_requested{false};
    int m_current_page{0};
    LogToggleSwitch* m_log_toggle{nullptr};

    // In-flight drive tool (a Windows USB creation or a Ventoy drive), tracked so the destructor
    // can cancel and wait for the worker instead of destroying a still-running QThread child.
    QThread* m_drive_tool_thread{nullptr};
    QObject* m_drive_tool{nullptr};
    std::function<void()> m_cancel_drive_tool;

    // Tray icon used only to raise the flash-finished desktop notification. Created
    // on first use and kept hidden between notifications, so an install with
    // notifications turned off never puts an icon in the tray at all.
    QSystemTrayIcon* m_notification_tray{nullptr};
};

}  // namespace sak
