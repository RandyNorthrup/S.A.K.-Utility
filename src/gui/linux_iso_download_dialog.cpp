// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/**
 * @file linux_iso_download_dialog.cpp
 * @brief Dialog for browsing and downloading the download library's boot images
 *
 * Presents the library by category with each image's current release and date, shows how the
 * selected image is verified and how it boots, and manages the download with progress.
 */

#include "sak/linux_iso_download_dialog.h"

#include "sak/format_utils.h"
#include "sak/image_catalog.h"
#include "sak/layout_constants.h"
#include "sak/linux_iso_downloader.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/process_runner.h"
#include "sak/style_constants.h"

#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QSplitter>
#include <QUrl>
#include <QVBoxLayout>

namespace {

constexpr int kDistroListMinWidth = 280;
constexpr int kDistroListMinHeight = 200;
constexpr int kDistroListStretch = 3;
constexpr int kDistroDetailsStretch = 2;
constexpr double kDownloadSpeedVisibleThresholdMBps = 0.01;
constexpr int kDownloadSpeedDisplayPrecision = 1;

}  // namespace

// ============================================================================
// Construction
// ============================================================================

LinuxISODownloadDialog::LinuxISODownloadDialog(LinuxISODownloader* downloader, QWidget* parent)
    : QDialog(parent), m_downloader(downloader) {
    setWindowTitle("Download Boot Image");
    setModal(true);
    resize(sak::kIsoDialogWidthLin, sak::kIsoDialogHeightLin);

    setupUi();
    connectSignals();
    populateDistroList();

    m_status_label->setText(
        m_downloader->catalog() == nullptr
            ? tr("The download library could not be loaded: %1").arg(m_downloader->catalogError())
            : selectAnImageText());
}

QString LinuxISODownloadDialog::lookingUpText() {
    return tr("Checking each vendor for its current release...");
}

QString LinuxISODownloadDialog::selectAnImageText() {
    return tr("Select an image to download.");
}

// The look-up is network work, so it waits for the dialog to be shown: constructing it (the
// accessibility audit, the panel's tests) reaches no network.
void LinuxISODownloadDialog::showEvent(QShowEvent* event) {
    QDialog::showEvent(event);
    if (m_looked_up || m_downloader->catalog() == nullptr) {
        return;
    }
    m_looked_up = true;
    m_status_label->setText(lookingUpText());
    m_downloader->resolveAll();
}

LinuxISODownloadDialog::~LinuxISODownloadDialog() = default;

// ============================================================================
// UI Setup
// ============================================================================

void LinuxISODownloadDialog::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* main_layout = new QVBoxLayout(this);
    // A dialog's margin is 16 (UI standard section 2).
    main_layout->setContentsMargins(
        sak::ui::kMarginLarge, sak::ui::kMarginLarge, sak::ui::kMarginLarge, sak::ui::kMarginLarge);
    setupUi_selectionGroup(main_layout);
    setupUi_progressAndButtons(main_layout);
}

void LinuxISODownloadDialog::setupUi_selectionGroup(QVBoxLayout* main_layout) {
    // ---- Distribution Selection ----
    auto* selection_group = new QGroupBox("Select Image", this);
    auto* selection_layout = new QVBoxLayout(selection_group);
    // The theme pads a group box (UI standard section 2).
    selection_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    // Category filter
    auto* filter_row = new QHBoxLayout();
    filter_row->addWidget(new QLabel("Category:", selection_group));
    m_category_combo = new QComboBox(selection_group);
    m_category_combo->setAccessibleName(tr("Category"));
    m_category_combo->addItem("All Images", -1);
    for (const auto category : sak::image_catalog::allCategories()) {
        m_category_combo->addItem(sak::image_catalog::categoryName(category),
                                  static_cast<int>(category));
    }
    filter_row->addWidget(m_category_combo, 1);
    selection_layout->addLayout(filter_row);

    // Distro list + details side by side
    auto* content_layout = new QHBoxLayout();

    // Left: List
    m_distro_list_widget = new QListWidget(selection_group);
    m_distro_list_widget->setAccessibleName(tr("Images"));
    m_distro_list_widget->setMinimumWidth(kDistroListMinWidth);
    m_distro_list_widget->setMinimumHeight(kDistroListMinHeight);
    content_layout->addWidget(m_distro_list_widget, kDistroListStretch);

    // Right: Details panel
    content_layout->addWidget(setupUiDetailsPanel(selection_group), kDistroDetailsStretch);

    selection_layout->addLayout(content_layout);
    main_layout->addWidget(selection_group);
}

QWidget* LinuxISODownloadDialog::setupUiDetailsPanel(QWidget* parent) {
    auto* details_widget = new QWidget(parent);
    auto* details_layout = new QVBoxLayout(details_widget);
    details_layout->setContentsMargins(
        sak::ui::kMarginSmall, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_distro_description_label = new QLabel(details_widget);  // populateDistroList fills it
    m_distro_description_label->setWordWrap(true);
    m_distro_description_label->setStyleSheet(sak::ui::fontSizeStyle(sak::ui::kFontSizeBody));
    details_layout->addWidget(m_distro_description_label);

    details_layout->addSpacing(sak::ui::kSpacingMedium);

    m_distro_version_label = new QLabel("", details_widget);
    m_distro_version_label->setWordWrap(true);
    m_distro_version_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    details_layout->addWidget(m_distro_version_label);

    m_distro_size_label = new QLabel("", details_widget);
    m_distro_size_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    details_layout->addWidget(m_distro_size_label);

    m_distro_boot_label = new QLabel("", details_widget);
    m_distro_boot_label->setWordWrap(true);
    m_distro_boot_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    details_layout->addWidget(m_distro_boot_label);

    m_distro_integrity_label = new QLabel("", details_widget);
    m_distro_integrity_label->setWordWrap(true);
    m_distro_integrity_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    details_layout->addWidget(m_distro_integrity_label);

    m_distro_notes_label = new QLabel("", details_widget);
    m_distro_notes_label->setWordWrap(true);
    m_distro_notes_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kStatusColorWarning));
    details_layout->addWidget(m_distro_notes_label);

    m_distro_homepage_label = new QLabel("", details_widget);
    // The homepage opens through openWebUrlInShell, which gives the browser the child working
    // directory (W-D9); a label that opens its own links uses QDesktopServices::openUrl.
    m_distro_homepage_label->setOpenExternalLinks(false);
    connect(m_distro_homepage_label, &QLabel::linkActivated, this, [this](const QString& link) {
        if (auto opened = sak::openWebUrlInShell(QUrl(link)); !opened) {
            sak::showOpenFailureLogged(this, opened.error());
        }
    });
    m_distro_homepage_label->setTextFormat(Qt::RichText);
    details_layout->addWidget(m_distro_homepage_label);

    details_layout->addStretch();
    return details_widget;
}

void LinuxISODownloadDialog::setupUi_progressAndButtons(QVBoxLayout* main_layout) {
    // ---- Save Location ----
    auto* save_group = new QGroupBox("Save Location", this);
    auto* save_layout = new QHBoxLayout(save_group);
    // The theme pads a group box (UI standard section 2).
    save_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_save_location_edit = new QLineEdit(save_group);
    m_save_location_edit->setAccessibleName(tr("Save location"));
    m_save_location_edit->setPlaceholderText("Select an image first...");
    save_layout->addWidget(m_save_location_edit);

    m_browse_save_button = new QPushButton("Browse...", save_group);
    // Download is the dialog's work; Browse is its tool, as in the Windows dialog (review 6).
    m_browse_save_button->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    save_layout->addWidget(m_browse_save_button);

    main_layout->addWidget(save_group);

    // ---- Progress ----
    auto* progress_group = new QGroupBox("Progress", this);
    auto* progress_layout = new QVBoxLayout(progress_group);
    // The theme pads a group box (UI standard section 2).
    progress_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_status_label = new QLabel("Ready", progress_group);
    progress_layout->addWidget(m_status_label);

    m_phase_label = new QLabel("", progress_group);
    m_phase_label->setStyleSheet(sak::ui::kFontWeightBoldStyle);
    progress_layout->addWidget(m_phase_label);

    m_progress_bar = new QProgressBar(progress_group);
    m_progress_bar->setMinimum(0);
    m_progress_bar->setMaximum(sak::kPercentMax);
    m_progress_bar->setValue(0);
    progress_layout->addWidget(m_progress_bar);

    auto* detail_row = new QHBoxLayout();
    m_detail_label = new QLabel("", progress_group);
    detail_row->addWidget(m_detail_label, 1);
    m_speed_label = new QLabel("", progress_group);
    detail_row->addWidget(m_speed_label);
    progress_layout->addLayout(detail_row);

    main_layout->addWidget(progress_group);

    // ---- Action Buttons ----
    auto* button_layout = new QHBoxLayout();
    button_layout->addStretch();

    m_start_button = new QPushButton("Download", this);
    m_start_button->setEnabled(false);
    m_start_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    button_layout->addWidget(m_start_button);

    m_cancel_button = new QPushButton("Cancel", this);
    m_cancel_button->setEnabled(false);
    m_cancel_button->setStyleSheet(sak::ui::kDangerButtonStyle);
    button_layout->addWidget(m_cancel_button);

    m_close_button = new QPushButton("Close", this);
    m_close_button->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    button_layout->addWidget(m_close_button);

    main_layout->addLayout(button_layout);
}

// ============================================================================
// Signal Connections
// ============================================================================

void LinuxISODownloadDialog::connectSignals() {
    // UI actions
    connect(m_category_combo,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            &LinuxISODownloadDialog::onCategoryChanged);
    connect(m_distro_list_widget, &QListWidget::currentRowChanged, this, [this](int) {
        onDistroSelected();
    });
    connect(m_browse_save_button,
            &QPushButton::clicked,
            this,
            &LinuxISODownloadDialog::onBrowseSaveLocation,
            Qt::QueuedConnection);
    connect(m_start_button,
            &QPushButton::clicked,
            this,
            &LinuxISODownloadDialog::onStartDownload,
            Qt::QueuedConnection);
    connect(m_cancel_button,
            &QPushButton::clicked,
            this,
            &LinuxISODownloadDialog::onCancelDownload,
            Qt::QueuedConnection);
    connect(m_close_button, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_save_location_edit, &QLineEdit::textChanged, this, [this](const QString&) {
        updateStartButton();
    });

    // Downloader signals
    connect(m_downloader,
            &LinuxISODownloader::phaseChanged,
            this,
            &LinuxISODownloadDialog::onPhaseChanged);
    connect(m_downloader,
            &LinuxISODownloader::progressUpdated,
            this,
            &LinuxISODownloadDialog::onProgressUpdated);
    connect(m_downloader,
            &LinuxISODownloader::speedUpdated,
            this,
            &LinuxISODownloadDialog::onSpeedUpdated);
    connect(m_downloader,
            &LinuxISODownloader::downloadComplete,
            this,
            &LinuxISODownloadDialog::onDownloadComplete);
    connect(m_downloader,
            &LinuxISODownloader::downloadError,
            this,
            &LinuxISODownloadDialog::onDownloadError);
    connect(m_downloader,
            &LinuxISODownloader::statusMessage,
            this,
            &LinuxISODownloadDialog::onStatusMessage);
    connect(m_downloader,
            &LinuxISODownloader::releaseResolved,
            this,
            &LinuxISODownloadDialog::onReleaseResolved);
    connect(m_downloader,
            &LinuxISODownloader::releaseResolutionFailed,
            this,
            &LinuxISODownloadDialog::onReleaseResolutionFailed);
    // Only the look-up's own line is replaced: an image picked or a download begun meanwhile has
    // put its own there.
    connect(m_downloader, &LinuxISODownloader::releasesLookedUp, this, [this] {
        if (m_status_label->text() == lookingUpText()) {
            m_status_label->setText(selectAnImageText());
        }
    });
}

// ============================================================================
// Category & Distro Selection
// ============================================================================

void LinuxISODownloadDialog::onCategoryChanged(int /*index*/) {
    populateDistroList();
}

void LinuxISODownloadDialog::populateDistroList() {
    Q_ASSERT(m_downloader);
    Q_ASSERT(m_distro_list_widget);
    Q_ASSERT(m_category_combo);
    m_distro_list_widget->clear();
    m_current_ids.clear();
    const auto* catalog = m_downloader->catalog();
    const int category_value = m_category_combo->currentData().toInt();
    if (catalog != nullptr) {
        for (const auto& entry : catalog->entries) {
            if (entry.sak_tool) {
                continue;  // a program S.A.K. runs (Ventoy for Windows), not an image to offer
            }
            if (category_value < 0 || static_cast<int>(entry.category) == category_value) {
                m_current_ids.append(entry.id);
                m_distro_list_widget->addItem(rowText(entry.id));
            }
        }
    }
    m_distro_description_label->setText(
        tr("Select an image to see what it is for and what it needs."));
    for (QLabel* label : {
             m_distro_version_label,
             m_distro_size_label,
             m_distro_homepage_label,
             m_distro_notes_label,
             m_distro_integrity_label,
             m_distro_boot_label,
         }) {
        label->clear();
    }
    m_selectedDistroId.clear();
    m_save_location_edit->clear();
    m_default_path_shown.clear();
    m_save_location_edit->setPlaceholderText("Select an image first...");
    updateStartButton();
}

QString LinuxISODownloadDialog::rowText(const QString& entry_id) const {
    const auto* entry = m_downloader->catalog()->find(entry_id);
    Q_ASSERT(entry);
    if (const auto release = m_downloader->cachedRelease(entry_id)) {
        if (release->source == sak::image_catalog::ReleaseSource::PinnedFallback) {
            return tr("%1 (%2, latest not checked)").arg(entry->name, release->versionText());
        }
        return tr("%1 (%2)").arg(entry->name, release->versionText());
    }
    if (m_resolution_errors.contains(entry_id)) {
        return tr("%1 (could not be checked)").arg(entry->name);
    }
    return tr("%1 (checking...)").arg(entry->name);
}

void LinuxISODownloadDialog::refreshRow(const QString& entry_id) {
    const auto row = m_current_ids.indexOf(entry_id);
    if (row >= 0 && row < m_distro_list_widget->count()) {
        m_distro_list_widget->item(static_cast<int>(row))->setText(rowText(entry_id));
    }
    if (entry_id == m_selectedDistroId) {
        updateDistroDetails();
        updateDefaultSavePath();
    }
}

void LinuxISODownloadDialog::onReleaseResolved(const QString& entry_id) {
    m_resolution_errors.remove(entry_id);
    refreshRow(entry_id);
}

void LinuxISODownloadDialog::onReleaseResolutionFailed(const QString& entry_id,
                                                       const QString& error) {
    m_resolution_errors.insert(entry_id, error);
    refreshRow(entry_id);
}

void LinuxISODownloadDialog::onDistroSelected() {
    Q_ASSERT(m_distro_list_widget);
    const int row = m_distro_list_widget->currentRow();
    if (row < 0 || row >= m_current_ids.size()) {
        m_selectedDistroId.clear();
        updateStartButton();
        return;
    }
    m_selectedDistroId = m_current_ids.at(row);
    updateDistroDetails();
    updateDefaultSavePath();
    const auto* entry = m_downloader->catalog()->find(m_selectedDistroId);
    m_status_label->setText(tr("Ready to download %1.").arg(entry->name));
    updateStartButton();
}

void LinuxISODownloadDialog::updateDefaultSavePath() {
    // Backslashes, as Windows writes a path (UI review S21). A path the user chose stays.
    const QString current = m_save_location_edit->text().trimmed();
    if (!current.isEmpty() && current != m_default_path_shown) {
        return;
    }
    const QString path =
        QDir::toNativeSeparators(m_downloader->defaultSavePath(m_selectedDistroId));
    m_default_path_shown = path;
    m_save_location_edit->setText(path);
}

QString LinuxISODownloadDialog::bootText(const sak::image_catalog::Entry& entry) {
    if (entry.boot_firmware == QStringLiteral("arm")) {
        return tr("Boots on a Raspberry Pi, not a PC");
    }
    return tr("Boots on: %1; Secure Boot: %2")
        .arg(entry.boot_firmware.toUpper(),
             entry.secure_boot ? tr("supported") : tr("turn it off"));
}

void LinuxISODownloadDialog::updateReleaseDetails() {
    const auto release = m_downloader->cachedRelease(m_selectedDistroId);
    if (release) {
        const QString version = release->source == sak::image_catalog::ReleaseSource::PinnedFallback
                                    ? tr("Latest could not be checked (%1); offering %2.")
                                          .arg(release->fallback_reason, release->versionText())
                                    : tr("Version: %1").arg(release->versionText());
        m_distro_version_label->setText(version);
        m_distro_integrity_label->setText(tr("Verified by: %1").arg(release->integrity));
        m_distro_size_label->setText(tr("Size: about %1").arg(formatSize(release->size_bytes)));
        return;
    }
    m_distro_version_label->setText(
        m_resolution_errors.contains(m_selectedDistroId)
            ? tr("Could not be checked: %1").arg(m_resolution_errors.value(m_selectedDistroId))
            : tr("Checking the vendor for the current release..."));
    m_distro_integrity_label->clear();
}

void LinuxISODownloadDialog::updateDistroDetails() {
    Q_ASSERT(m_downloader);
    const auto* entry =
        m_selectedDistroId.isEmpty() ? nullptr : m_downloader->catalog()->find(m_selectedDistroId);
    if (entry == nullptr) {
        return;
    }
    m_distro_description_label->setText(entry->description);
    m_distro_notes_label->setText(entry->notes);
    m_distro_boot_label->setText(bootText(*entry));
    m_distro_size_label->setText(
        tr("Size: about %1").arg(formatSize(entry->approximate_size_bytes)));
    updateReleaseDetails();
    if (!entry->homepage.isEmpty()) {
        m_distro_homepage_label->setText(QString("<a href=\"%1\">%1</a>").arg(entry->homepage));
    } else {
        m_distro_homepage_label->clear();
    }
}

// ============================================================================
// Save Location
// ============================================================================

void LinuxISODownloadDialog::onBrowseSaveLocation() {
    Q_ASSERT(m_save_location_edit);
    const QString current = m_save_location_edit->text();
    const QString filter = "Disk Images (*.iso *.img *.img.xz *.img.bz2 *.bin);;All Files (*.*)";
    const QString file_path =
        QFileDialog::getSaveFileName(this, "Save Boot Image", current, filter);

    if (!file_path.isEmpty()) {
        Q_ASSERT(m_save_location_edit);
        m_save_location_edit->setText(QDir::toNativeSeparators(file_path));
    }
}

// ============================================================================
// Start Download
// ============================================================================

void LinuxISODownloadDialog::onStartDownload() {
    Q_ASSERT(m_save_location_edit);
    Q_ASSERT(m_start_button);
    if (m_selectedDistroId.isEmpty()) {
        sak::logWarning("Image download attempted with no image selected");
        sak::showWarningLogged(this, "No Image Selected", "Please select an image to download.");
        return;
    }

    const QString save_path = m_save_location_edit->text().trimmed();
    if (save_path.isEmpty()) {
        sak::logWarning("Image download attempted with no save path specified");
        sak::showWarningLogged(this, "No Save Path", "Please specify where to save the image.");
        return;
    }

    // Ensure parent directory exists
    const QString save_dir = QFileInfo(save_path).absolutePath();
    if (!QDir().mkpath(save_dir)) {
        sak::logWarning("Failed to create download directory: {}", save_dir.toStdString());
    }

    // Check for existing file
    if (QFile::exists(save_path)) {
        auto reply = sak::showQuestionLogged(this,
                                             "File Exists",
                                             QString("The file already exists:\n\n%1\n\n"
                                                     "Do you want to overwrite it?")
                                                 .arg(save_path),
                                             QMessageBox::Yes | QMessageBox::No);

        if (reply != QMessageBox::Yes) {
            return;
        }
        // Replaced, as the question says: aria2 would otherwise resume into whatever is there.
        QString error;
        if (!LinuxISODownloader::discardDownload(save_path, &error)) {
            sak::showWarningLogged(this, "File Exists", error);
            return;
        }
    }

    m_isDownloading = true;
    setInputsEnabled(false);
    m_start_button->setEnabled(false);
    m_cancel_button->setEnabled(true);
    resetProgressDisplay();

    m_downloader->startDownload(m_selectedDistroId, save_path);
}

// ============================================================================
// Progress Handlers
// ============================================================================

void LinuxISODownloadDialog::onPhaseChanged(LinuxISODownloader::Phase phase,
                                            const QString& description) {
    // A11Y: prefix phase text so status is conveyed without relying on color alone
    switch (phase) {
    case LinuxISODownloader::Phase::ResolvingVersion:
        m_phase_label->setStyleSheet(sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold,
                                                                      sak::ui::kColorAccentPurple));
        m_phase_label->setText(QStringLiteral("\u2699 ") + description);  // [*]
        break;
    case LinuxISODownloader::Phase::Downloading:
        m_phase_label->setStyleSheet(sak::ui::fontWeightAndColorStyle(
            sak::ui::kFontWeightBold, sak::ui::kStatusColorSuccess));
        m_phase_label->setText(QStringLiteral("\u2B07 ") + description);  // v
        break;
    case LinuxISODownloader::Phase::VerifyingChecksum:
        m_phase_label->setStyleSheet(sak::ui::fontWeightAndColorStyle(
            sak::ui::kFontWeightBold, sak::ui::kStatusColorWarning));
        m_phase_label->setText(QStringLiteral("\u23F3 ") + description);  // [...]
        break;
    case LinuxISODownloader::Phase::Completed:
        m_phase_label->setStyleSheet(sak::ui::fontWeightAndColorStyle(
            sak::ui::kFontWeightBold, sak::ui::kStatusColorSuccess));
        m_phase_label->setText(QStringLiteral("\u2714 ") + description);  // [x]
        break;
    case LinuxISODownloader::Phase::Failed:
        m_phase_label->setStyleSheet(
            sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold, sak::ui::kStatusColorError));
        m_phase_label->setText(QStringLiteral("\u2718 ") + description);  // [X]
        break;
    default:
        m_phase_label->setStyleSheet(sak::ui::kFontWeightBoldStyle);
        break;
    }
}

void LinuxISODownloadDialog::onProgressUpdated(int percent,
                                               const QString& detail,
                                               const QString& percent_text) {
    m_progress_bar->setValue(percent);
    // "0.3%" while the first percent comes down, not "0%" with 17.6 MB already in (review 2).
    m_progress_bar->setFormat(percent_text.isEmpty() ? QStringLiteral("%p%") : percent_text);
    m_detail_label->setText(detail);
}

void LinuxISODownloadDialog::onSpeedUpdated(double speed_m_bps) {
    if (speed_m_bps > kDownloadSpeedVisibleThresholdMBps) {
        m_speed_label->setText(
            QString("%1 MB/s").arg(speed_m_bps, 0, 'f', kDownloadSpeedDisplayPrecision));
    }
}

void LinuxISODownloadDialog::onDownloadComplete(const QString& iso_path, qint64 file_size) {
    Q_ASSERT(m_progress_bar);
    Q_ASSERT(m_speed_label);
    m_downloadedFilePath = iso_path;
    m_isDownloading = false;

    m_progress_bar->setValue(sak::kPercentMax);
    m_speed_label->clear();
    m_detail_label->clear();
    m_cancel_button->setEnabled(false);

    const QString size_str = formatSize(file_size);
    m_status_label->setText(QString("Download complete! (%1)").arg(size_str));
    m_phase_label->setText("Complete!");
    m_phase_label->setStyleSheet(
        sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold, sak::ui::kStatusColorSuccess));

    // No box here: the Image Flasher announces the finished image once, with the offer to flash it.

    Q_EMIT downloadCompleted(iso_path);
    accept();
}

void LinuxISODownloadDialog::onDownloadError(const QString& error) {
    Q_ASSERT(m_status_label);
    Q_ASSERT(m_cancel_button);
    m_isDownloading = false;

    m_status_label->setText(QString("Error: %1").arg(error));
    resetProgressDisplay();
    m_cancel_button->setEnabled(false);
    setInputsEnabled(true);
    updateStartButton();

    sak::logError("Boot image dialog: the download failed: {}", error.toStdString());
    sak::showCriticalLogged(this,
                            "Download Error",
                            QString("The image could not be downloaded:\n\n%1").arg(error));
}

void LinuxISODownloadDialog::onStatusMessage(const QString& message) {
    Q_ASSERT(m_status_label);
    m_status_label->setText(message);
}

// ============================================================================
// Cancel
// ============================================================================

void LinuxISODownloadDialog::onCancelDownload() {
    Q_ASSERT(m_downloader);
    Q_ASSERT(m_status_label);
    auto reply = sak::showQuestionLogged(this,
                                         "Cancel Download",
                                         "Are you sure you want to cancel the download? "
                                         "Its partial files will be removed.",
                                         QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        // The downloader's status says it was canceled, and names a file that could not go.
        m_downloader->cancel();
        m_isDownloading = false;
        m_phase_label->clear();
        resetProgressDisplay();
        m_cancel_button->setEnabled(false);
        setInputsEnabled(true);
        updateStartButton();
    }
}

// ============================================================================
// Helpers
// ============================================================================

void LinuxISODownloadDialog::updateStartButton() {
    const bool ready = !m_isDownloading && !m_selectedDistroId.isEmpty() &&
                       !m_save_location_edit->text().trimmed().isEmpty();
    m_start_button->setEnabled(ready);
}

// Fix batch 5 (F): the bar's text is set from each update ("0.3%"), and a failed or canceled
// download kept it, "37%" over an empty bar, which a refused retry showed as it was.
void LinuxISODownloadDialog::resetProgressDisplay() {
    m_progress_bar->setValue(0);
    m_progress_bar->setFormat(QStringLiteral("%p%"));
    m_speed_label->clear();
    m_detail_label->clear();
}

void LinuxISODownloadDialog::setInputsEnabled(bool enabled) {
    m_category_combo->setEnabled(enabled);
    m_distro_list_widget->setEnabled(enabled);
    m_save_location_edit->setEnabled(enabled);
    m_browse_save_button->setEnabled(enabled);
}

QString LinuxISODownloadDialog::formatSize(qint64 bytes) {
    if (bytes <= 0) {
        return QStringLiteral("Unknown");
    }
    return sak::formatBytes(bytes);
}
