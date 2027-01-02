// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file image_flasher_panel.cpp
/// @brief Implements the USB image flasher panel UI with ISO downloading and flashing

#include "sak/image_flasher_panel.h"

#include "sak/busy_feedback.h"
#include "sak/config_manager.h"
#include "sak/detachable_log_window.h"
#include "sak/drive_scanner.h"
#include "sak/elevation_gate.h"
#include "sak/flash_coordinator.h"
// flash_worker.h, for ValidationMode and validationModeFromSetting. flash_coordinator.h
// only forward declares that enum so it does not drag <windows.h> into every GUI header;
// a translation unit that has to name the enumerators includes the real header itself.
#include "sak/flash_worker.h"
#include "sak/flasher_policy.h"
#include "sak/format_utils.h"
#include "sak/image_flash_rules.h"
#include "sak/image_flasher_settings_dialog.h"
#include "sak/iso_analyzer.h"
#include "sak/layout_constants.h"
#include "sak/linux_iso_download_dialog.h"
#include "sak/linux_iso_downloader.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/panel_chrome.h"
#include "sak/process_runner.h"
#include "sak/running_operations.h"
#include "sak/style_constants.h"
#include "sak/thread_custody.h"
#include "sak/ventoy_drive_writer.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"
#include "sak/windows_iso_download_dialog.h"
#include "sak/windows_iso_downloader.h"
#include "sak/windows_usb_creator.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QMessageBox>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSystemTrayIcon>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <utility>

namespace sak {

namespace {

constexpr int kImageSelectionPageIndex = 0;
constexpr int kDriveSelectionPageIndex = 1;
constexpr int kFlashProgressPageIndex = 2;
constexpr int kCompletionPageIndex = 3;
constexpr int kIsoInfoLabelColumnMinWidth = 100;
constexpr int kCompletionMessageFontSize = 14;
constexpr int kImageFlasherStatusTimeoutMs = kTimerStatusDefaultMs;
// How long the flash-finished toast stays up, and how long the tray icon that
// carries it is kept alive before being hidden again.
constexpr int kNotificationTimeoutMs = 10'000;
// How long closing the panel waits for a canceled Windows USB creation to reach a cancel point
// before handing its still-writing thread to custody.
constexpr int kWindowsUsbStopWaitMs = kTimeoutThreadShutdownMs;

// Stable identity signature for a physical drive. Binds the selection to the concrete device so a
// mid-flow swap (same PhysicalDriveN number, different hardware) or disk-number reuse is detected.
QString driveIdentitySignature(const DriveInfo& drive) {
    return QStringLiteral("%1|%2|%3|%4")
        .arg(drive.name,
             QString::number(drive.size),
             drive.busType,
             QString::number(drive.blockSize));
}

QString imageFormatLabel(ImageFormat format) {
    switch (format) {
    case ImageFormat::ISO:
        return QStringLiteral("ISO 9660");
    case ImageFormat::IMG:
        return QStringLiteral("Raw Image");
    case ImageFormat::WIC:
        return QStringLiteral("WIC Disk Image");
    case ImageFormat::GZIP:
        return QStringLiteral("GZIP Compressed");
    case ImageFormat::BZIP2:
        return QStringLiteral("BZIP2 Compressed");
    case ImageFormat::XZ:
        return QStringLiteral("XZ Compressed");
    case ImageFormat::ZIP:
        return QStringLiteral("ZIP Archive");
    case ImageFormat::DMG:
        return QStringLiteral("Apple Disk Image");
    case ImageFormat::DSK:
        return QStringLiteral("Disk Image");
    default:
        return QStringLiteral("Unknown");
    }
}

}  // namespace

ImageFlasherPanel::ImageFlasherPanel(QWidget* parent)
    : QWidget(parent)
    , m_stacked_widget(new QStackedWidget(this))
    , m_drive_scanner(std::make_unique<DriveScanner>(this))
    , m_flash_coordinator(std::make_unique<FlashCoordinator>(this))
    , m_iso_downloader(std::make_unique<WindowsISODownloader>(this))
    , m_linux_iso_downloader(std::make_unique<LinuxISODownloader>(this)) {
    setupUi();

    // Connect drive scanner signals
    connect(m_drive_scanner.get(),
            &DriveScanner::drivesUpdated,
            this,
            &ImageFlasherPanel::onDriveListUpdated);

    // Connect flash coordinator signals
    connect(m_flash_coordinator.get(),
            &FlashCoordinator::stateChanged,
            this,
            &ImageFlasherPanel::onFlashStateChanged);
    connect(m_flash_coordinator.get(),
            &FlashCoordinator::progressUpdated,
            this,
            &ImageFlasherPanel::onFlashProgress);
    connect(m_flash_coordinator.get(),
            &FlashCoordinator::flashCompleted,
            this,
            &ImageFlasherPanel::onFlashCompleted);
    connect(m_flash_coordinator.get(),
            &FlashCoordinator::flashError,
            this,
            &ImageFlasherPanel::onFlashError);

    // Started in every mode. Startup smoke and the accessibility audit exist to exercise the
    // start-up work users get, so they must not skip it. The scan is read-only and, with no
    // periodic timer, runs once here and then only when a disk or volume arrives or leaves.
    m_drive_scanner->start();

    // Closing the app mid-write used to cancel it silently. It now asks first, then cancels
    // both writers without this panel's own confirmation, and waits until they have stopped --
    // not just until the run reports canceled, since a writer can still be finishing a block.
    RunningOperations::add(
        this,
        tr("USB write"),
        [this]() {
            return m_flash_coordinator->isFlashing() || m_flash_coordinator->hasRunningWriters() ||
                   (m_drive_tool_thread != nullptr && m_drive_tool_thread->isRunning());
        },
        [this]() { cancelWritesForExit(); });

    logDebug("Image Flasher Panel initialized");
}

void ImageFlasherPanel::cancelWritesForExit() {
    logWarning("Image Flasher: canceling the running write so the application can close");
    if (m_cancel_drive_tool) {
        m_cancel_drive_tool();
    }
    m_flash_coordinator->cancel();
}

ImageFlasherPanel::~ImageFlasherPanel() {
    m_drive_scanner->stop();
    retireWindowsUsbCreationOnDestroy();
}

void ImageFlasherPanel::retireWindowsUsbCreationOnDestroy() {
    // A Windows USB creation may still be running on its worker thread (a child of this panel).
    // Destroying a running QThread aborts the process and terminate() would kill it mid raw-disk
    // write, so cancel the creator -- it polls an atomic flag -- and give it a bounded join.
    QThread* const thread = std::exchange(m_drive_tool_thread, nullptr);
    QObject* const creator = std::exchange(m_drive_tool, nullptr);
    const std::function<void()> cancel_tool = std::exchange(m_cancel_drive_tool, {});
    if (thread == nullptr || !thread->isRunning()) {
        return;
    }
    if (cancel_tool) {
        cancel_tool();
    }
    thread->quit();
    if (thread->wait(kWindowsUsbStopWaitMs)) {
        return;  // Finished: the QObject child teardown deletes it.
    }
    // Still inside a write that has not reached a cancel point: report it and retain the thread
    // and creator until the write ends, instead of an unbounded wait on the GUI thread. Custody
    // destroys both, so the finished() deleteLater wiring must not also delete them.
    QObject::disconnect(thread, &QThread::finished, nullptr, nullptr);
    thread->setParent(nullptr);
    struct RetainedUsbCreation {
        std::unique_ptr<QThread> thread;
        std::unique_ptr<QObject> creator;  // Destroyed first, once the thread is done.
    };
    auto retained = std::make_shared<RetainedUsbCreation>();
    retained->thread.reset(thread);
    retained->creator.reset(creator);
    ThreadCustody::retain(thread,
                          retained,
                          QStringLiteral("Windows USB creation still running %1 ms after its "
                                         "cancel request")
                              .arg(kWindowsUsbStopWaitMs));
}

void ImageFlasherPanel::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* scroll_area = new QScrollArea(this);
    scroll_area->setWidgetResizable(true);
    scroll_area->setFrameShape(QFrame::NoFrame);

    auto* content_widget = new QWidget(scroll_area);
    auto* main_layout = new QVBoxLayout(content_widget);
    main_layout->setContentsMargins(sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium,
                                    sak::ui::kMarginMedium);
    main_layout->setSpacing(sak::ui::kSpacingMedium);

    scroll_area->setWidget(content_widget);
    root_layout->addWidget(scroll_area);

    // Panel header -- consistent title + muted subtitle
    auto* title_row = new QHBoxLayout();
    auto* header_widget = new QWidget(this);
    auto* header_layout = new QVBoxLayout(header_widget);
    header_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    sak::createPanelHeader(header_widget,
                           QStringLiteral(":/icons/icons/panel_image_flasher.svg"),
                           tr("Image Flasher"),
                           tr("Flash disk images to USB drives and SD cards"),
                           header_layout);
    title_row->addWidget(header_widget);
    title_row->addStretch();
    main_layout->addLayout(title_row);

    main_layout->addSpacing(sak::ui::kSpacingDefault);

    // Create pages
    createImageSelectionPage();
    createDriveSelectionPage();
    createFlashProgressPage();
    createCompletionPage();

    main_layout->addWidget(m_stacked_widget);

    // The step buttons are in the page's Log footer row, below the scrolling content, so Flash
    // stays in view at any window height.
    setupNavigationButtons(root_layout);

    connect(m_stacked_widget,
            &QStackedWidget::currentChanged,
            this,
            &ImageFlasherPanel::fitStackToPage);

    // Show first page
    fitStackToPage(kImageSelectionPageIndex);
    m_stacked_widget->setCurrentIndex(kImageSelectionPageIndex);
    updateNavigationButtons();
}

void ImageFlasherPanel::fitStackToPage(int current) {
    // The stack is as tall as the page it shows. As tall as the tallest page, the target list's
    // page ran on below the window, the list with no bottom edge (review 4, Y13).
    for (int index = 0; index < m_stacked_widget->count(); ++index) {
        const QSizePolicy::Policy policy = index == current ? QSizePolicy::Preferred
                                                            : QSizePolicy::Ignored;
        m_stacked_widget->widget(index)->setSizePolicy(policy, policy);
    }
    m_stacked_widget->updateGeometry();
}

void ImageFlasherPanel::setupBackButton() {
    m_back_button = new QPushButton(tr("Back"), this);
    m_back_button->setEnabled(false);
    m_back_button->setAccessibleName(QStringLiteral("Back"));
    m_back_button->setAccessibleDescription(QStringLiteral("Previous Step"));
    m_back_button->setToolTip(QStringLiteral("Go back to the image"));
    // Back only goes back: secondary, beside the one primary step button (review 4, Y12).
    m_back_button->setStyleSheet(ui::kSecondaryButtonStyle);
    PanelChrome::of(this)->addFooterWidget(m_back_button, FooterRole::Back);
    connect(m_back_button, &QPushButton::clicked, this, [this] {
        if (m_is_flashing) {
            return;  // Never navigate away during flash
        }
        // Only drive selection offers Back: the image page is the first step, and the
        // completion page starts over with Flash Another.
        if (m_stacked_widget->currentIndex() == kDriveSelectionPageIndex) {
            m_stacked_widget->setCurrentIndex(kImageSelectionPageIndex);
        }
        updateNavigationButtons();
    });
}

void ImageFlasherPanel::setupNavigationButtons(QVBoxLayout* page_layout) {
    Q_ASSERT(page_layout);
    Q_ASSERT(m_stacked_widget);
    // Every step button is in the page's one Log footer row, outside the scrolling page, so Flash
    // is in view at any height. A row of their own above the footer was a second footer row
    // (owner, 2026-11-19); in the Log switch's row with nothing to order them, the target list
    // ran under them with no edge (review 4, Y13).
    m_log_toggle = new LogToggleSwitch(tr("Log"), this);
    addLogFooter(page_layout, m_log_toggle);
    PanelChrome* chrome = PanelChrome::of(this);

    m_settings_button = new QPushButton(tr("Settings"), this);
    m_settings_button->setAccessibleName(QStringLiteral("Flasher Settings"));
    m_settings_button->setToolTip(QStringLiteral("Configure image flasher settings"));
    m_settings_button->setStyleSheet(ui::kSecondaryButtonStyle);
    connect(
        m_settings_button,
        &QPushButton::clicked,
        this,
        [this]() {
            ImageFlasherSettingsDialog dialog(this);
            dialog.exec();
        },
        Qt::QueuedConnection);
    chrome->addFooterWidget(m_settings_button, FooterRole::Action);

    setupBackButton();

    // The image page's one way on, once an image is selected. There is no Next: no step follows
    // drive selection but the write itself, which Flash starts.
    m_flash_to_disk_button = new QPushButton(tr("Flash to Disk"), this);
    m_flash_to_disk_button->setEnabled(false);
    m_flash_to_disk_button->setAccessibleName(QStringLiteral("Flash to Disk"));
    m_flash_to_disk_button->setToolTip(QStringLiteral("Choose the drives to write the image to"));
    m_flash_to_disk_button->setStyleSheet(ui::kPrimaryButtonStyle);
    chrome->addFooterWidget(m_flash_to_disk_button, FooterRole::Primary);
    connect(m_flash_to_disk_button, &QPushButton::clicked, this, [this] {
        if (m_is_flashing || m_selected_image_path.isEmpty()) {
            return;
        }
        m_stacked_widget->setCurrentIndex(kDriveSelectionPageIndex);
        updateNavigationButtons();
    });

    m_flash_button = new QPushButton(tr("Flash"), this);
    m_flash_button->setEnabled(false);
    m_flash_button->setAccessibleName(QStringLiteral("Flash Drive"));
    m_flash_button->setToolTip(QStringLiteral("Write the selected image to the target drive"));
    m_flash_button->setStyleSheet(ui::kPrimaryButtonStyle);
    chrome->addFooterWidget(m_flash_button, FooterRole::Primary);
    connect(m_flash_button,
            &QPushButton::clicked,
            this,
            &ImageFlasherPanel::onFlashClicked,
            Qt::QueuedConnection);
}

void ImageFlasherPanel::createImageSelectionPage() {
    Q_ASSERT(m_stacked_widget);
    m_image_selection_page = new QWidget();
    auto* layout = new QVBoxLayout(m_image_selection_page);
    // A stacked page sits inside the panel's own margin (UI standard section 2).
    layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    layout->setSpacing(sak::ui::kSpacingLarge);

    auto* step_label = new QLabel("Step 1: Select Image", m_image_selection_page);
    step_label->setStyleSheet(sak::ui::fontSizeWeightColorStyle(
        sak::ui::kFontSizeSection, sak::ui::kFontWeightBold, sak::ui::kColorTextHeading));
    layout->addWidget(step_label);

    createDownloadCards(layout);

    // Selected file indicator (later filled with the chosen image's file name).
    m_image_path_label = sak::plainTextLabel("No image selected", m_image_selection_page);
    m_image_path_label->setWordWrap(true);
    layout->addWidget(m_image_path_label);

    // ISO detailed info group (hidden until an image is analyzed)
    // The theme's one group-box look: its own sheet drew a second legend style, and its bold title
    // weight cascaded into every label of the group.
    m_iso_info_group = new QGroupBox("Image Details", m_image_selection_page);
    m_iso_info_grid = new QGridLayout(m_iso_info_group);
    sak::useGroupBoxPadding(m_iso_info_grid);
    m_iso_info_grid->setSpacing(sak::ui::kSpacingSmall);
    m_iso_info_grid->setColumnMinimumWidth(0, kIsoInfoLabelColumnMinWidth);
    // The values take the spare width: shared equally, it put them ~590 px from their labels.
    m_iso_info_grid->setColumnStretch(1, 1);

    auto add_info_row = [this](int row, const QString& label_text, QLabel*& value_out) {
        auto* key = new QLabel(label_text, m_iso_info_group);
        key->setStyleSheet(sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightSemibold,
                                                            sak::ui::kColorTextSecondary));
        // Every value here is parsed out of the selected image (volume label, publisher, OS name,
        // edition list), so it is author-controlled and is shown verbatim, never as markup.
        value_out = sak::plainTextLabel("-", m_iso_info_group);
        value_out->setWordWrap(true);
        value_out->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_iso_info_grid->addWidget(key, row, 0, Qt::AlignTop);
        m_iso_info_grid->addWidget(value_out, row, 1);
    };

    int info_row = 0;
    add_info_row(info_row++, "OS:", m_info_os_label);
    add_info_row(info_row++, "Architecture:", m_info_arch_label);
    add_info_row(info_row++, "Size:", m_info_size_label);
    add_info_row(info_row++, "Format:", m_info_format_label);
    add_info_row(info_row++, "Boot Type:", m_info_boot_label);
    add_info_row(info_row++, "File System:", m_info_filesys_label);
    add_info_row(info_row++, "Volume Label:", m_info_vol_label);
    add_info_row(info_row++, "Publisher:", m_info_publisher_label);
    add_info_row(info_row++, "Created:", m_info_date_label);
    add_info_row(info_row++, "Editions:", m_info_editions_label);

    m_iso_info_group->hide();
    layout->addWidget(m_iso_info_group);

    layout->addStretch();

    Q_ASSERT(m_image_path_label);
    m_stacked_widget->addWidget(m_image_selection_page);
}

// ============================================================================
// Download Card Builder
// ============================================================================

namespace {

constexpr int kSelectImageButtonWidth = 260;

}  // anonymous namespace

QFrame* ImageFlasherPanel::buildIsoDownloadCard(QWidget* parent,
                                                const IsoCardConfig& config,
                                                QPushButton*& button_out) {
    button_out = new QPushButton(config.button_text, parent);
    button_out->setMinimumHeight(sak::kButtonHeightTall);
    button_out->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    button_out->setAccessibleName(config.access_name);
    button_out->setToolTip(config.tip);
    // The one card layout, as on Backup and Restore and Help (UI review F41).
    QFrame* card = sak::createActionCard(
                       parent, config.icon_path, config.title, config.description, button_out)
                       .card;
    card->setCursor(Qt::PointingHandCursor);
    return card;
}

void ImageFlasherPanel::addMicrosoftDownloadCard(QHBoxLayout* card_row) {
    auto* ms_card =
        buildIsoDownloadCard(m_image_selection_page,
                             {.icon_path = QStringLiteral(":/icons/icons/microsoft_logo.svg"),
                              .title = tr("Windows from Microsoft"),
                              .description = tr("Download an official Windows ISO directly"
                                                " from the Microsoft website."),
                              .button_text = tr("Open Microsoft Download"),
                              .access_name = QStringLiteral("Open Microsoft Download"),
                              .tip = QStringLiteral("Open the official Microsoft Windows ISO"
                                                    " download page")},
                             m_microsoft_windows_download_button);

    // Add a tip label to the MS card
    auto* ms_tip = new QLabel(tr("Tip: Downloading directly from Microsoft is often faster "
                                 "than building an ISO from UUP files."),
                              ms_card);
    ms_tip->setWordWrap(true);
    ms_tip->setAlignment(Qt::AlignCenter);
    ms_tip->setStyleSheet(sak::ui::cardDescriptionTextStyle());
    auto* ms_layout = ms_card->layout();
    ms_layout->removeWidget(m_microsoft_windows_download_button);
    ms_layout->addWidget(ms_tip);
    static_cast<QVBoxLayout*>(ms_layout)->addStretch();
    ms_layout->addWidget(m_microsoft_windows_download_button);

    connect(m_microsoft_windows_download_button,
            &QPushButton::clicked,
            this,
            &ImageFlasherPanel::onOpenMicrosoftWindowsDownloadClicked,
            Qt::QueuedConnection);
    card_row->addWidget(ms_card);
}

void ImageFlasherPanel::addUupDownloadCard(QHBoxLayout* card_row) {
    card_row->addWidget(
        buildIsoDownloadCard(m_image_selection_page,
                             {.icon_path = QStringLiteral(":/icons/icons/uup_logo.svg"),
                              .title = tr("Windows via UUP"),
                              .description = tr("Build a custom Windows ISO from UUP update"
                                                " packages with edition selection."),
                              .button_text = tr("Download and Build ISO"),
                              .access_name = QStringLiteral("Download and Build ISO"),
                              .tip = QStringLiteral("Download a Windows 11 ISO using UUP dump")},
                             m_download_windows_button));
    connect(m_download_windows_button,
            &QPushButton::clicked,
            this,
            &ImageFlasherPanel::onDownloadWindowsClicked,
            Qt::QueuedConnection);
}

void ImageFlasherPanel::addLinuxDownloadCard(QHBoxLayout* card_row) {
    card_row->addWidget(
        buildIsoDownloadCard(m_image_selection_page,
                             {
                                 .icon_path = QStringLiteral(":/icons/icons/tux_logo.svg"),
                                 .title = tr("Linux & Boot Tools"),
                                 .description = tr("Linux, rescue, disk, memory-test and server"
                                                   " images, each checked against its vendor's"
                                                   " checksum and signature."),
                                 .button_text = tr("Download Boot Image"),
                                 .access_name = QStringLiteral("Download Boot Image"),
                                 .tip = QStringLiteral("Download a verified boot image: Linux, "
                                                       "rescue, disk tools, memory tests, servers"),
                             },
                             m_download_linux_button));
    connect(m_download_linux_button,
            &QPushButton::clicked,
            this,
            &ImageFlasherPanel::onDownloadLinuxClicked,
            Qt::QueuedConnection);
}

void ImageFlasherPanel::createDownloadCards(QVBoxLayout* page_layout) {
    Q_ASSERT(page_layout);
    auto* card_row = new QHBoxLayout();
    card_row->setSpacing(sak::ui::kSpacingLarge);

    addMicrosoftDownloadCard(card_row);
    addUupDownloadCard(card_row);
    addLinuxDownloadCard(card_row);

    page_layout->addLayout(card_row);

    createSelectImageButton(page_layout);
}

void ImageFlasherPanel::createSelectImageButton(QVBoxLayout* page_layout) {
    Q_ASSERT(page_layout);
    auto* select_row = new QHBoxLayout();
    select_row->addStretch();

    // A text button below the download cards, not on one: the standard 32 px (owner, 2026-11-19),
    // which the field-height policy gives it; only an action card's buttons are 48.
    m_select_image_button = new QPushButton(tr("Select Image File"), m_image_selection_page);
    m_select_image_button->setMinimumWidth(kSelectImageButtonWidth);
    m_select_image_button->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    m_select_image_button->setAccessibleName(QStringLiteral("Select Image File"));
    m_select_image_button->setAccessibleDescription(QStringLiteral("Browse ISO File"));
    m_select_image_button->setToolTip(
        QStringLiteral("Browse for a local disk image file to flash"));
    connect(m_select_image_button,
            &QPushButton::clicked,
            this,
            &ImageFlasherPanel::onSelectImageClicked,
            Qt::QueuedConnection);

    select_row->addWidget(m_select_image_button);
    select_row->addStretch();

    page_layout->addLayout(select_row);
}

void ImageFlasherPanel::createDriveSelectionPage() {
    m_drive_selection_page = new QWidget();
    auto* layout = new QVBoxLayout(m_drive_selection_page);
    // A stacked page sits inside the panel's own margin (UI standard section 2).
    layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* group_box = new QGroupBox("Step 2: Select Target Drives", m_drive_selection_page);
    auto* group_layout = new QVBoxLayout(group_box);
    // The theme pads a group box (UI standard section 2).
    group_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    // The empty-state message lives in the list overlay below; the drive count is in the status
    // bar while this page is shown (updateDriveCountStatus), not in a label of its own.
    m_drive_list_widget = new QListWidget(group_box);
    m_drive_list_widget->setSelectionMode(QAbstractItemView::MultiSelection);
    m_drive_list_widget->setAccessibleName(QStringLiteral("Target Drive List"));
    m_drive_list_widget->setToolTip(QStringLiteral("Select one or more target drives to flash"));
    group_layout->addWidget(m_drive_list_widget);
    // Designed empty state over the drive-list body (R5-G20-7). DriveScanner exposes no
    // scan-start signal and emits drivesUpdated only on a change, so there is no reliable hook
    // to lift a loading overlay on a machine with zero drives; an empty-only overlay avoids a
    // stranded "loading" message. Parented to the list, it self-manages its lifetime.
    new sak::ui::ViewEmptyState(m_drive_list_widget,
                                tr("No removable drives detected - insert a USB drive or SD card"));
    connect(m_drive_list_widget,
            &QListWidget::itemSelectionChanged,
            this,
            &ImageFlasherPanel::onDriveSelectionChanged);

    m_show_all_drives_check_box = new QCheckBox("Show all drives (including system drive)",
                                                group_box);
    m_show_all_drives_check_box->setAccessibleName(m_show_all_drives_check_box->text());
    m_show_all_drives_check_box->setToolTip(
        QStringLiteral("Include non-removable and system drives in "
                       "the list"));
    group_layout->addWidget(m_show_all_drives_check_box);
    connect(m_show_all_drives_check_box, &QCheckBox::toggled, [this] { onDriveListUpdated(); });

    layout->addWidget(group_box);
    m_stacked_widget->addWidget(m_drive_selection_page);
}

void ImageFlasherPanel::createFlashProgressPage() {
    m_flash_progress_page = new QWidget();
    auto* layout = new QVBoxLayout(m_flash_progress_page);
    // A stacked page sits inside the panel's own margin (UI standard section 2).
    layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* group_box = new QGroupBox("Step 3: Flashing...", m_flash_progress_page);
    auto* group_layout = new QVBoxLayout(group_box);
    // The theme pads a group box (UI standard section 2).
    group_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_flash_state_label = new QLabel("Preparing...", group_box);
    QFont state_font = m_flash_state_label->font();
    state_font.setBold(true);
    m_flash_state_label->setFont(state_font);
    group_layout->addWidget(m_flash_state_label);

    m_flash_details_label = new QLabel("", group_box);
    group_layout->addWidget(m_flash_details_label);

    m_flash_speed_label = new QLabel("", group_box);
    group_layout->addWidget(m_flash_speed_label);

    group_layout->addStretch();

    // The running write's Cancel is the footer row's last button, as on every page with a job.
    m_cancel_button = new QPushButton(tr("Cancel"), this);
    m_cancel_button->setAccessibleName(QStringLiteral("Cancel Flash"));
    m_cancel_button->setToolTip(QStringLiteral("Cancel the current flash operation"));
    m_cancel_button->setStyleSheet(ui::kDangerButtonStyle);
    m_cancel_button->hide();
    PanelChrome::of(this)->addFooterWidget(m_cancel_button, FooterRole::Cancel);
    connect(m_cancel_button,
            &QPushButton::clicked,
            this,
            &ImageFlasherPanel::onCancelClicked,
            Qt::QueuedConnection);

    layout->addWidget(group_box);
    m_stacked_widget->addWidget(m_flash_progress_page);
}

void ImageFlasherPanel::createCompletionPage() {
    m_completion_page = new QWidget();
    auto* layout = new QVBoxLayout(m_completion_page);
    // A stacked page sits inside the panel's own margin (UI standard section 2).
    layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* group_box = new QGroupBox("Flash Complete", m_completion_page);
    m_completion_group = group_box;
    auto* group_layout = new QVBoxLayout(group_box);
    // The theme pads a group box (UI standard section 2).
    group_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_completion_message_label = new QLabel("", group_box);
    QFont msg_font = m_completion_message_label->font();
    msg_font.setPointSize(kCompletionMessageFontSize);
    msg_font.setBold(true);
    m_completion_message_label->setFont(msg_font);
    group_layout->addWidget(m_completion_message_label);

    m_completion_details_label = new QLabel("", group_box);
    m_completion_details_label->setWordWrap(true);
    group_layout->addWidget(m_completion_details_label);

    // The completion page's primary, in the footer row: at the foot of a page as tall as the
    // tallest page, the fixed footer cut it to a 9 px strip (dark re-check DN3, both themes).
    m_flash_another_button = new QPushButton(tr("Flash Another"), this);
    m_flash_another_button->setAccessibleName(QStringLiteral("Flash Another Drive"));
    m_flash_another_button->setToolTip(QStringLiteral("Start over and flash another drive"));
    m_flash_another_button->setStyleSheet(ui::kPrimaryButtonStyle);
    m_flash_another_button->hide();
    PanelChrome::of(this)->addFooterWidget(m_flash_another_button, FooterRole::Primary);
    connect(m_flash_another_button, &QPushButton::clicked, this, [this] {
        m_stacked_widget->setCurrentIndex(kImageSelectionPageIndex);
        m_current_page = kImageSelectionPageIndex;
        updateNavigationButtons();
    });

    layout->addWidget(group_box);
    layout->addStretch();
    m_stacked_widget->addWidget(m_completion_page);
}

bool ImageFlasherPanel::loadImageFile(const QString& file_path) {
    // Validation (existence, regular file, non-empty, format) lives in onImageSelected, which
    // returns false and makes no selection when the image is invalid.
    return onImageSelected(file_path);
}

void ImageFlasherPanel::onSelectImageClicked() {
    // Only what flashes: ZIP archives and Apple .dmg images are refused, so they are not offered.
    const QString filter =
        "Disk Images (*.iso *.img *.wic *.dsk *.bin *.gz *.bz2 *.xz);;All Files (*.*)";
    const QString file_path =
        QFileDialog::getOpenFileName(this, "Select Image File", QString(), filter);

    if (!file_path.isEmpty()) {
        onImageSelected(file_path);
    }
}

void ImageFlasherPanel::onDownloadWindowsClicked() {
    Q_ASSERT(m_iso_downloader);
    Q_ASSERT(m_stacked_widget);
    auto* dialog = new WindowsISODownloadDialog(m_iso_downloader.get(), this);

    connect(dialog,
            &WindowsISODownloadDialog::downloadCompleted,
            this,
            [this](const QString& file_path) {
                offerToFlashDownloadedImage(file_path,
                                            QStringLiteral("ISO Build Complete"),
                                            QStringLiteral(
                                                "The Windows ISO was built and checked."));
            });

    dialog->exec();
    dialog->deleteLater();
}

void ImageFlasherPanel::onOpenMicrosoftWindowsDownloadClicked() {
    const QUrl microsoft_windows_iso_url("https://www.microsoft.com/software-download/windows11");
    if (!sak::openWebUrlInShell(microsoft_windows_iso_url)) {
        logWarning("Could not open the Microsoft download page in your default browser.");
        // Tell the user what to do next: the URL is a fixed, author-controlled literal, so
        // handing it back for a manual copy/paste is safe and leaves them a way forward.
        sak::showWarningLogged(
            this,
            "Unable to Open Browser",
            QString("Could not open the Microsoft download page in your default browser.\n\n"
                    "Open this address manually in a browser:\n%1")
                .arg(microsoft_windows_iso_url.toString()));
    }
}

void ImageFlasherPanel::onDownloadLinuxClicked() {
    Q_ASSERT(m_linux_iso_downloader);
    Q_ASSERT(m_stacked_widget);
    auto* dialog = new LinuxISODownloadDialog(m_linux_iso_downloader.get(), this);

    connect(
        dialog, &LinuxISODownloadDialog::downloadCompleted, this, [this](const QString& file_path) {
            offerToFlashDownloadedImage(file_path,
                                        QStringLiteral("Image Downloaded"),
                                        QStringLiteral("The image was downloaded and verified."));
        });

    dialog->exec();
    dialog->deleteLater();
}

void ImageFlasherPanel::offerToFlashDownloadedImage(const QString& file_path,
                                                    const QString& title,
                                                    const QString& headline) {
    Q_ASSERT(m_stacked_widget);
    // The one box a finished download gets: the download dialogs close without one of their own.
    // onImageSelected returns false when the file fails validation, and has already said why;
    // offering to flash it then advertised an image that was never selected.
    if (!onImageSelected(file_path)) {
        return;
    }
    const auto reply =
        sak::showQuestionLogged(this,
                                title,
                                QString("%1\n\nSaved to: %2\nSize: %3\n\n"
                                        "Would you like to flash this image to a USB drive now?")
                                    .arg(headline,
                                         QDir::toNativeSeparators(file_path),
                                         sak::formatBytes(QFileInfo(file_path).size())),
                                QMessageBox::Yes | QMessageBox::No);
    if (reply == QMessageBox::Yes) {
        m_stacked_widget->setCurrentIndex(kDriveSelectionPageIndex);
        updateNavigationButtons();
    }
}

bool ImageFlasherPanel::onImageSelected(const QString& image_path) {
    Q_ASSERT(m_image_path_label);
    // Fail closed: never select (or enable navigation for) an image that fails validation.
    if (!validateImageFile(image_path)) {
        return false;
    }
    m_selected_image_path = image_path;

    const QFileInfo file_info(image_path);
    m_image_size = file_info.size();
    m_image_last_modified = file_info.lastModified();

    m_image_path_label->setText(QString("Selected: %1").arg(file_info.fileName()));

    m_detected_format = imageFormatLabel(FileImageSource::detectFormat(image_path));

    // Run ISO analyzer for detailed info
    populateIsoInfo(image_path);

    updateNavigationButtons();

    Q_EMIT statusMessage(QString("Image Flasher: %1 selected (%2)")
                             .arg(file_info.fileName(), formatFileSize(m_image_size)),
                         kImageFlasherStatusTimeoutMs);
    logInfo(QString("Image selected: %1").arg(image_path).toStdString());
    return true;
}

void ImageFlasherPanel::onDriveListUpdated() {
    Q_ASSERT(m_drive_list_widget);
    Q_ASSERT(m_drive_scanner);
    m_drive_list_widget->clear();

    QList<DriveInfo> drives;
    if (m_show_all_drives_check_box->isChecked()) {
        drives = m_drive_scanner->getDrives();
    } else {
        drives = m_drive_scanner->getRemovableDrives();
    }

    for (const auto& drive : drives) {
        QString text = QString("%1 - %2 (%3)")
                           .arg(drive.name)
                           .arg(formatFileSize(drive.size))
                           .arg(drive.devicePath);

        if (drive.isSystem) {
            text += " [SYSTEM DRIVE]";
        }

        auto* item = new QListWidgetItem(text, m_drive_list_widget);
        item->setData(Qt::UserRole, drive.devicePath);
        // Bind the concrete device identity to the row so a later swap can be detected.
        item->setData(Qt::UserRole + 1, driveIdentitySignature(drive));

        if (drive.isSystem) {
            item->setForeground(QBrush(Qt::red));
            item->setToolTip("WARNING: This is your system drive!");
        }
    }

    updateDriveCountStatus(m_stacked_widget->currentIndex());
}

void ImageFlasherPanel::updateDriveCountStatus(int current_index) {
    // In the status bar, not in a label on the page (owner, 2026-11-19); only while the drives
    // are shown, as nothing on the other pages is about them.
    PanelChrome::of(this)->setPrimary(
        current_index == kDriveSelectionPageIndex
            ? tr("%1 available")
                  .arg(sak::countOf(m_drive_list_widget->count(), tr("drive"), tr("drives")))
            : QString());
}

void ImageFlasherPanel::onDriveSelectionChanged() {
    m_selected_drives.clear();
    m_selected_drive_signatures.clear();

    const auto selected_items = m_drive_list_widget->selectedItems();
    for (auto* item : selected_items) {
        const QString path = item->data(Qt::UserRole).toString();
        m_selected_drives.append(path);
        m_selected_drive_signatures.insert(path, item->data(Qt::UserRole + 1).toString());
    }

    updateNavigationButtons();
}

void ImageFlasherPanel::onFlashClicked() {
    // Tier 2: raw disk I/O requires administrator privileges
    auto gate = sak::showElevationGate(this,
                                       tr("USB Flash"),
                                       tr("Writing an image goes to the drive's raw sectors."));
    if (gate != sak::ElevationGateResult::AlreadyElevated) {
        return;
    }

    // Show confirmation dialog
    showConfirmationDialog();
}

void ImageFlasherPanel::onFlashProgress(const FlashProgress& progress) {
    // percentage is computed inside FlashCoordinator from worker-thread byte counts
    // against a totalBytes it derives itself. A bad total yields a nonsense
    // percentage; showing it would be a fabricated number on a destructive write.
    if (progress.percentage < 0.0 || progress.percentage > kPercentMaxF) {
        logError("Image flasher: ignoring out-of-range flash progress {}%", progress.percentage);
        return;
    }
    Q_EMIT progressUpdate(static_cast<int>(progress.percentage), kPercentMax);
    if (progress.state == FlashState::Decompressing) {
        // Nothing is being written yet: these are bytes of the compressed file read so far.
        m_flash_details_label->setText(QString("Read: %1 / %2")
                                           .arg(formatFileSize(progress.bytesWritten))
                                           .arg(formatFileSize(progress.totalBytes)));
        m_flash_speed_label->clear();
        return;
    }
    m_flash_details_label->setText(QString("Written: %1 / %2")
                                       .arg(formatFileSize(progress.bytesWritten))
                                       .arg(formatFileSize(progress.totalBytes)));
    m_flash_speed_label->setText(QString("Speed: %1").arg(formatSpeed(progress.speedMBps)));
}

void ImageFlasherPanel::onFlashStateChanged(FlashState new_state, const QString& message) {
    (void)new_state;
    if (m_cancel_requested) {
        // "Stopping the write..." stays until the writer reports how it ended.
        logInfo(QString("Flash state: %1").arg(message).toStdString());
        return;
    }
    m_flash_state_label->setText(message);
    // In the status bar as well, as the Windows USB steps are: a raw flash read "Ready" beside its
    // bar at 95% (review 3, S22).
    Q_EMIT statusMessage(QString("Image Flasher: %1").arg(message), sak::kTimerStatusDefaultMs);
    logInfo(QString("Flash state: %1").arg(message).toStdString());
}

void ImageFlasherPanel::onFlashCompleted(const FlashResult& result) {
    Q_ASSERT(m_completion_details_label);
    Q_ASSERT(m_completion_message_label);
    if (m_cancel_requested && !result.success) {
        // Workers that had written report the bytes they wrote; a run stopped before its first
        // block (still reading a compressed image, or queued) reports none.
        showCancelledOutcome(cancelledDriveState(result.bytesWritten > 0
                                                     ? CancelledWrite::Written
                                                     : CancelledWrite::NothingWritten,
                                                 result.totalDrives()),
                             &result);
        return;
    }
    m_is_flashing = false;
    m_cancel_requested = false;
    m_settings_button->setEnabled(true);
    m_completion_group->setTitle(tr("Flash Complete"));

    if (result.success) {
        m_completion_message_label->setText(QString::fromUtf8(sak::ui::kStatusPrefixSuccess) +
                                            tr("Flash completed successfully"));
        m_completion_message_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorSuccess));
    } else {
        m_completion_message_label->setText(QString::fromUtf8(sak::ui::kStatusPrefixError) +
                                            tr("Flash completed with errors"));
        m_completion_message_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorError));
    }

    m_completion_details_label->setText(buildCompletionDetails(result));

    m_stacked_widget->setCurrentWidget(m_completion_page);
    updateNavigationButtons();

    notifyFlashFinished(result);

    // The run is over: its bar ends (a finished flash left it at 95%).
    Q_EMIT progressUpdate(kPercentMax, kPercentMax);
    Q_EMIT flashCompleted(result.totalDrives(), result.bytesWritten);
    Q_EMIT statusMessage(QString("Image Flasher: Flash %1 - %2 successful, %3 failed")
                             .arg(result.success ? "completed" : "completed with errors")
                             .arg(result.successfulDrives.size())
                             .arg(result.failedDrives.size()),
                         kImageFlasherStatusTimeoutMs);
}

QString ImageFlasherPanel::buildCompletionDetails(const FlashResult& result) {
    QString details = QString("Successful: %1\nFailed: %2")
                          .arg(result.successfulDrives.size())
                          .arg(result.failedDrives.size());

    if (!result.ejectedDrives.isEmpty()) {
        details += QString("\nEjected (safe to remove): %1").arg(result.ejectedDrives.size());
    }
    if (!result.ejectFailedDrives.isEmpty()) {
        // Never let a failed eject read as a successful one. The write is fine; the
        // drive is simply still mounted, and pulling it now can lose the last writes
        // Windows has cached.
        details += QString(
                       "\nCould NOT be ejected (%1) - use Safely Remove Hardware before "
                       "unplugging:\n%2")
                       .arg(result.ejectFailedDrives.size())
                       .arg(result.ejectFailedDrives.join("\n"));
    }
    if (!result.reonlineFailedDrives.isEmpty()) {
        // The write is done, but Windows still holds the drive offline and will show it with no
        // drive letter, here and on the next PC, until someone brings it back.
        details += QString(
                       "\nStill offline (%1) - in Disk Management right-click the disk and "
                       "choose Online, or run diskpart: select disk N, online disk:\n%2")
                       .arg(result.reonlineFailedDrives.size())
                       .arg(result.reonlineFailedDrives.join("\n"));
    }
    return details;
}

void ImageFlasherPanel::notifyFlashFinished(const FlashResult& result) {
    if (!sak::ConfigManager::instance().getImageFlasherEnableNotifications()) {
        return;
    }
    if (!QSystemTrayIcon::isSystemTrayAvailable() || !QSystemTrayIcon::supportsMessages()) {
        // Say so rather than silently doing nothing: the user turned notifications on
        // and is entitled to know why none arrived.
        logWarning(
            "Image flasher: desktop notifications are enabled but this session's system "
            "tray cannot display messages; no notification shown");
        return;
    }

    if (m_notification_tray == nullptr) {
        m_notification_tray = new QSystemTrayIcon(
            QIcon(QStringLiteral(":/icons/icons/panel_image_flasher.svg")), this);
    }
    m_notification_tray->show();
    m_notification_tray->showMessage(
        tr("Image Flasher"),
        QString("Flash %1: %2 successful, %3 failed.")
            .arg(result.success ? tr("completed") : tr("finished with errors"))
            .arg(result.successfulDrives.size())
            .arg(result.failedDrives.size()),
        result.success ? QSystemTrayIcon::Information : QSystemTrayIcon::Warning,
        kNotificationTimeoutMs);

    // Drop the tray icon again once the message has had its time on screen; it exists
    // only to carry the notification, not to give the app a permanent tray presence.
    QTimer::singleShot(kNotificationTimeoutMs, m_notification_tray, [this] {
        if (m_notification_tray) {
            m_notification_tray->hide();
        }
    });
}

void ImageFlasherPanel::onFlashError(const QString& error) {
    // Everything the coordinator reports this way happens before a writer starts: a write that
    // fails after that ends in flashCompleted, with the failed drives listed.
    showFlashFailure(error,
                     m_selected_drives.size() == 1
                         ? QStringLiteral("Nothing was written to the target drive.")
                         : QStringLiteral("Nothing was written to the target drives."));
}

void ImageFlasherPanel::showFlashFailure(const QString& error, const QString& drive_state) {
    Q_ASSERT(m_stacked_widget);
    m_is_flashing = false;
    m_cancel_requested = false;
    m_settings_button->setEnabled(true);

    // The message crosses a boundary from FlashCoordinator or from the Windows USB
    // creator's lastError(), which is default-empty. An empty reason must not turn
    // into a dialog with a blank gap where the cause should be -- name the missing
    // reason instead, the way FlashCoordinator::onWorkerFailed already does.
    const QString reported = error.isEmpty() ? tr("The writer reported no reason.") : error;

    logError(("Flash Error: " + reported).toStdString());
    sak::showCriticalLogged(
        this,
        "Flash Error",
        QString("The flash operation failed:\n\n%1\n\n%2").arg(reported, drive_state));

    // Return to drive selection so the user can see the state
    m_stacked_widget->setCurrentIndex(1);
    updateNavigationButtons();

    Q_EMIT flashFailed(reported);
    // Refused or failed before its end: the bar goes at once, as when idle; ended at its
    // maximum it read 100% though nothing was written (fix batch 5, F).
    Q_EMIT progressReset();
    Q_EMIT statusMessage("Image Flasher: Flash operation failed", sak::kTimerStatusDefaultMs);
}

void ImageFlasherPanel::onCancelClicked() {
    Q_ASSERT(m_flash_state_label);
    logWarning("Cancel Flash: User prompted to cancel flash operation.");
    auto reply = sak::showWarningLogged(
        this,
        "Cancel Flash",
        m_selected_drives.size() == 1
            ? "Are you sure you want to cancel the flash operation?\n\n"
              "WARNING: Canceling mid-write may leave the target drive in an \n"
              "unusable state. You may need to reformat it before it can be used again."
            : "Are you sure you want to cancel the flash operation?\n\n"
              "WARNING: Canceling mid-write may leave the target drives in an \n"
              "unusable state. You may need to reformat them before they can be used again.",
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);

    if (reply != QMessageBox::Yes || !m_is_flashing) {
        return;  // Declined, or the run ended while the question was open.
    }

    // Until the writer stops, the run is still on: the page says so, Cancel is spent, and
    // nothing else may start against the drive. The outcome comes from the writer's own
    // terminal report (onFlashCompleted, or the Windows USB creator's failed), which says
    // whether anything had been written. Set before signaling: a coordinator with nothing
    // left running reports its outcome inside cancel().
    m_cancel_requested = true;
    m_flash_state_label->setText(tr("Stopping the write..."));
    m_flash_speed_label->clear();
    updateNavigationButtons();
    Q_EMIT statusMessage(tr("Image Flasher: Stopping the write..."), sak::kTimerStatusDefaultMs);

    // This panel drives two independent destructive writers: FlashCoordinator for raw
    // image writes, and a separate WindowsUSBCreator worker for Windows ISO media.
    // Cancel previously signaled only the coordinator, so canceling a Windows USB
    // creation asked nothing to stop. Signal every writer that currently exists. Both
    // cancels set an atomic flag the worker polls.
    if (m_cancel_drive_tool) {
        m_cancel_drive_tool();
    }
    m_flash_coordinator->cancel();

    // Nothing left running will ever report, so say what is known now rather than leave the
    // page on "Stopping" for good.
    if (m_is_flashing && !writerStillRunning()) {
        logError("Cancel Flash: no writer was running to report the outcome");
        showCancelledOutcome(cancelledDriveState(CancelledWrite::Unknown, m_selected_drives.size()),
                             nullptr);
    }
}

bool ImageFlasherPanel::writerStillRunning() const {
    return m_flash_coordinator->isFlashing() || m_flash_coordinator->hasRunningWriters() ||
           (m_drive_tool_thread != nullptr && m_drive_tool_thread->isRunning());
}

QString ImageFlasherPanel::cancelledDriveState(CancelledWrite written, qsizetype drive_count) {
    const bool one = drive_count == 1;
    switch (written) {
    case CancelledWrite::NothingWritten:
        return one ? tr("Nothing was written: the target drive is as it was.")
                   : tr("Nothing was written: the target drives are as they were.");
    case CancelledWrite::Written:
        return one ? tr("Writing had started, so the target drive is not usable as it is. Flash "
                        "it again or reformat it before using it.")
                   : tr("Writing had started, so a target drive that did not finish is not "
                        "usable as it is. Flash it again or reformat it before using it.");
    case CancelledWrite::Unknown:
    default:
        return one ? tr("The target drive may have been partly written. Flash it again or "
                        "reformat it before using it.")
                   : tr("The target drives may have been partly written. Flash them again or "
                        "reformat them before using them.");
    }
}

void ImageFlasherPanel::showCancelledOutcome(const QString& drive_state,
                                             const FlashResult* result) {
    Q_ASSERT(m_completion_message_label);
    m_is_flashing = false;
    m_cancel_requested = false;
    m_settings_button->setEnabled(true);

    m_completion_group->setTitle(tr("Flash Canceled"));
    m_completion_message_label->setText(QString::fromUtf8(sak::ui::kStatusPrefixWarning) +
                                        tr("Flash canceled"));
    m_completion_message_label->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorWarning));
    m_completion_details_label->setText(
        result == nullptr
            ? drive_state
            : QStringLiteral("%1\n\n%2").arg(drive_state, buildCompletionDetails(*result)));

    m_stacked_widget->setCurrentWidget(m_completion_page);
    updateNavigationButtons();

    logWarning(("Flash canceled: " + drive_state).toStdString());
    Q_EMIT flashCancelled();
    Q_EMIT progressReset();
    Q_EMIT statusMessage(tr("Image Flasher: Flash canceled"), kImageFlasherStatusTimeoutMs);
}

void ImageFlasherPanel::updateNavigationButtons() {
    Q_ASSERT(m_stacked_widget);
    Q_ASSERT(m_back_button);
    const int current_index = m_stacked_widget->currentIndex();

    // Back only on drive selection, to the image. The image page is the first step, no write is
    // left mid-way, and the completion page starts over with Flash Another.
    const bool on_drives = current_index == kDriveSelectionPageIndex && !m_is_flashing;
    m_back_button->setEnabled(on_drives);
    m_back_button->setVisible(on_drives);

    // The image page has no Next: Flash to Disk appears once an image is selected.
    const bool has_image = !m_selected_image_path.isEmpty();
    m_flash_to_disk_button->setEnabled(has_image && !m_is_flashing);
    m_flash_to_disk_button->setVisible(current_index == kImageSelectionPageIndex && has_image);

    m_flash_another_button->setVisible(current_index == kCompletionPageIndex);

    updateFlashAndCancelButtons(current_index);
    updateDriveCountStatus(current_index);
}

void ImageFlasherPanel::updateFlashAndCancelButtons(int current_index) {
    // Flash button: only visible and enabled on drive selection page when not flashing
    m_flash_button->setVisible(current_index == kDriveSelectionPageIndex && !m_is_flashing);
    // An image is as necessary as a target. This used to gate on the drive list
    // alone, so a download whose image failed validation still left Flash enabled.
    m_flash_button->setEnabled(!m_selected_drives.isEmpty() && !m_selected_image_path.isEmpty() &&
                               !m_is_flashing);

    // Cancel button: visible during flashing, spent once asked while the writer stops
    m_cancel_button->setVisible(current_index == kFlashProgressPageIndex);
    m_cancel_button->setEnabled(m_is_flashing && !m_cancel_requested);
}

bool ImageFlasherPanel::validateImageFile(const QString& file_path) {
    const QFileInfo file_info(file_path);

    // A directory or a missing path is not a flashable image (fail closed).
    if (!file_info.exists() || !file_info.isFile()) {
        logWarning(QString("Invalid Image: not a file: %1").arg(file_path).toStdString());
        sak::showWarningLogged(this,
                               "Invalid Image",
                               QString("Not a readable image file: %1").arg(file_path));
        return false;
    }
    if (!file_info.isReadable()) {
        logWarning(QString("Invalid Image: File is not readable: %1").arg(file_path).toStdString());
        sak::showWarningLogged(this,
                               "Invalid Image",
                               QString("File is not readable: %1").arg(file_path));
        return false;
    }
    if (file_info.size() == 0) {
        logWarning("Invalid Image: Image file is empty");
        sak::showWarningLogged(this, "Invalid Image", "Image file is empty");
        return false;
    }

    // Say so at selection rather than after the technician has picked a drive and confirmed.
    const QString unsupported = FlashCoordinator::unsupportedImageReason(file_path);
    if (!unsupported.isEmpty()) {
        logWarning(QString("Invalid Image: %1: %2").arg(file_path, unsupported).toStdString());
        sak::showWarningLogged(this, "Invalid Image", unsupported);
        return false;
    }

    // Unknown format is not a hard error (raw .img images are legitimate), but require explicit
    // user confirmation instead of silently proceeding.
    if (FileImageSource::detectFormat(file_path) == ImageFormat::Unknown) {
        const auto reply =
            sak::showQuestionLogged(this,
                                    "Unknown Format",
                                    "Unable to detect image format. Continue anyway?",
                                    QMessageBox::Yes | QMessageBox::No);
        if (reply != QMessageBox::Yes) {
            return false;
        }
    }

    logInfo(QString("Image file validated: %1").arg(file_path).toStdString());
    return true;
}

bool ImageFlasherPanel::selectedImageUnchanged() const {
    const QFileInfo info(m_selected_image_path);
    // Refuse if the source was swapped/truncated/removed since selection (identity == size + mtime
    // captured at selection). A same-size, same-mtime replacement is not detectable without a full
    // rehash, which is infeasible for multi-GB images on the UI thread.
    return info.exists() && info.isFile() && info.size() == m_image_size && m_image_size > 0 &&
           info.lastModified() == m_image_last_modified;
}

bool ImageFlasherPanel::selectedDrivesIdentityUnchanged() const {
    const QList<DriveInfo> current = m_drive_scanner->getDrives();
    for (const QString& path : m_selected_drives) {
        const auto match =
            std::ranges::find_if(current, [&](const DriveInfo& d) { return d.devicePath == path; });
        if (match == current.cend() ||
            driveIdentitySignature(*match) != m_selected_drive_signatures.value(path)) {
            return false;
        }
    }
    return true;
}

bool ImageFlasherPanel::confirmSelectionStillValid() {
    if (!selectedImageUnchanged()) {
        sak::showCriticalLogged(this,
                                "Image Changed",
                                "The selected image changed or is no longer available. Reselect "
                                "the image before flashing.");
        return false;
    }
    if (!selectedDrivesIdentityUnchanged()) {
        sak::showCriticalLogged(this,
                                "Drive Changed",
                                "A selected drive changed or was removed since you selected it. "
                                "Reselect the target before flashing.");
        return false;
    }
    return true;
}

QStringList ImageFlasherPanel::buildDriveDetailsList(bool& has_system_drive) const {
    QStringList drive_details;
    has_system_drive = false;
    for (const auto& drive_path : m_selected_drives) {
        const QString label = findDriveDisplayText(drive_path);
        drive_details << QString("  \u2022 %1").arg(label);
        if (isSystemDrive(drive_path)) {
            has_system_drive = true;
        }
    }
    return drive_details;
}

QStringList ImageFlasherPanel::selectedDrivesOverThreshold(qint64 threshold_bytes) const {
    const QList<DriveInfo> current = m_drive_scanner->getDrives();
    QStringList oversized;
    for (const QString& drive_path : m_selected_drives) {
        const auto match = std::ranges::find_if(current, [&](const DriveInfo& d) {
            return d.devicePath == drive_path;
        });
        // A drive that is no longer in the scan has no readable capacity; -1 makes
        // driveExceedsLargeThreshold warn instead of quietly passing it.
        const qint64 drive_bytes = (match == current.cend()) ? -1 : match->size;
        if (driveExceedsLargeThreshold(drive_bytes, threshold_bytes)) {
            oversized << QString("  \u2022 %1").arg(findDriveDisplayText(drive_path));
        }
    }
    return oversized;
}

bool ImageFlasherPanel::confirmLargeDrives() {
    const auto& config = sak::ConfigManager::instance();
    if (!config.getImageFlasherShowLargeDriveWarning()) {
        return true;
    }

    const int threshold_gb = config.getImageFlasherLargeDriveThreshold();
    const qint64 threshold_bytes = largeDriveThresholdBytes(threshold_gb);
    if (threshold_bytes < 0) {
        // Name the unusable value instead of skipping the check the user asked for.
        // Every selected drive is then reported as oversized (fail closed), so the
        // prompt still appears rather than silently disappearing.
        logError(
            "Image flasher: unusable large-drive threshold {} GB; warning about every "
            "selected drive",
            threshold_gb);
    }

    const QStringList oversized = selectedDrivesOverThreshold(threshold_bytes);
    if (oversized.isEmpty()) {
        return true;
    }

    // Say which of the two situations this is. Claiming the listed drives exceed a
    // threshold that could not be applied would be a lie about why they are listed.
    const bool one = oversized.size() == 1;
    const QString lead =
        threshold_bytes < 0
            ? QString(
                  "The large-drive threshold (%1 GB) could not be applied, so every "
                  "selected target is listed:")
                  .arg(threshold_gb)
            : (one ? QString("The following target is larger than the %1 GB threshold:")
                   : QString("The following targets are larger than the %1 GB threshold:"))
                  .arg(threshold_gb);

    const auto reply = sak::showWarningLogged(
        this,
        "Large Drive Selected",
        QString("%1\n\n%2\n\n"
                "Drives this size are usually internal or external hard disks rather than "
                "USB sticks or SD cards. Flashing one ERASES ALL DATA on it.\n\n"
                "Continue with %3?")
            .arg(lead,
                 oversized.join("\n"),
                 one ? QStringLiteral("this target") : QStringLiteral("these targets")),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    return reply == QMessageBox::Yes;
}

QString ImageFlasherPanel::findDriveDisplayText(const QString& device_path) const {
    for (int i = 0; i < m_drive_list_widget->count(); ++i) {
        const auto* item = m_drive_list_widget->item(i);
        if (item->data(Qt::UserRole).toString() == device_path) {
            return item->text();
        }
    }
    return device_path;
}

QString ImageFlasherPanel::buildFlashConfirmationMessage(const QStringList& drive_details,
                                                         ImageWriter writer) const {
    QString method_info;
    if (writer == ImageWriter::Ventoy) {
        method_info =
            "\nMethod: Make it a Ventoy drive (Ventoy2Disk), then copy the image onto it\n"
            "(Ventoy shows a menu of the images on the drive when it starts)";
    } else if (writer == ImageWriter::WindowsUsb) {
        method_info =
            "\nMethod: Extract ISO to a FAT32 drive\n"
            "(Starts UEFI and BIOS PCs; a large install.wim is split into parts)";
    } else {
        method_info =
            "\nMethod: Raw disk imaging\n"
            "(Bootable for Linux, other ISOs)";
    }

    const bool one = drive_details.size() == 1;
    return QString(
               "Image: %1\n\n"
               "%2:\n%3\n"
               "%4\n\n"
               "ALL DATA on the %5 will be PERMANENTLY ERASED.\n"
               "This action CANNOT be undone.\n\n"
               "Are you absolutely sure you want to continue?")
        .arg(QFileInfo(m_selected_image_path).fileName(),
             one ? QStringLiteral("Target Drive") : QStringLiteral("Target Drives"),
             drive_details.join("\n"),
             method_info,
             one ? QStringLiteral("target drive") : QStringLiteral("target drives"));
}

std::optional<ImageFlasherPanel::ImageWriter> ImageFlasherPanel::decideImageWriter() {
    // An image the download library says starts only from a Ventoy drive (Hiren's BootCD PE)
    // goes on one, never raw (owner's ruling, v0.9.4).
    if (sak::image_catalog::needsVentoyDrive(m_selected_image_path)) {
        return ImageWriter::Ventoy;
    }
    // Which writer this image needs is decided from what is inside it. If that cannot be read,
    // stop here: guessing wrong erases the drive and then fails.
    // Looking inside runs the bundled 7-Zip over the image, which takes seconds on a large one:
    // it runs on a worker thread, and a busy dialog says so if it takes a while (L15).
    const QString image_path = m_selected_image_path;
    const std::optional<WindowsUSBCreator::InstallImageCheck> checked =
        sak::runWithBusyDialog<WindowsUSBCreator::InstallImageCheck>(
            this,
            tr("Flash"),
            tr("Looking inside the image to choose how to write it..."),
            [image_path] {
                return CompressedImageSource::isCompressed(image_path)
                           ? WindowsUSBCreator::InstallImageCheck::NotFound
                           : WindowsUSBCreator::checkInstallImage(image_path);
            });
    if (!checked.has_value()) {
        return std::nullopt;  // Canceled before anything was changed.
    }
    const WindowsUSBCreator::InstallImageCheck install_image = *checked;
    if (install_image == WindowsUSBCreator::InstallImageCheck::Failed) {
        sak::showCriticalLogged(this,
                                "Could Not Read Image",
                                "Could not look inside the image to tell how it has to be written, "
                                "so nothing was changed. The bundled 7-Zip tool may be missing "
                                "from the application folder.");
        return std::nullopt;
    }
    return install_image == WindowsUSBCreator::InstallImageCheck::Found ? ImageWriter::WindowsUsb
                                                                        : ImageWriter::Raw;
}

void ImageFlasherPanel::showConfirmationDialog() {
    Q_ASSERT(m_flash_button);
    // Reaching here with no image selected is a real state, not an impossible one:
    // the Flash button's enabled state is derived from the drive list, and the two
    // download flows navigate to drive selection after offering "flash this now?".
    // Refuse with the accurate reason rather than continuing into
    // confirmSelectionStillValid(), which would report the image as CHANGED when in
    // fact none was ever selected.
    if (m_selected_image_path.isEmpty()) {
        sak::showWarningLogged(this,
                               "No Image Selected",
                               "No image is selected. Go back to step 1 and choose an image "
                               "before flashing.");
        return;
    }

    const std::optional<ImageWriter> writer = decideImageWriter();
    if (!writer) {
        return;
    }

    // Build drive list for display
    bool has_system_drive = false;
    const QStringList drive_details = buildDriveDetailsList(has_system_drive);

    // Block system drive flashing with a hard error
    if (has_system_drive) {
        sak::logError("Operation blocked: user attempted to flash system drive");
        sak::showCriticalLogged(
            this,
            "Operation Blocked",
            "One or more selected drives is your SYSTEM DRIVE.\n\n"
            "Flashing to the system drive would destroy your Windows installation "
            "and render this computer unbootable.\n\n"
            "Please deselect the system drive and try again.");
        return;
    }

    // Fail closed on a mid-flow swap of the source image or any target drive.
    if (!confirmSelectionStillValid()) {
        return;
    }

    // Large-drive warning, if the user left it on. It runs BEFORE the destructive
    // confirmation, so declining here costs nothing: it is a chance to notice an
    // internal disk in the list, not a second copy of the same prompt.
    if (!confirmLargeDrives()) {
        return;
    }

    bool may_install = false;
    const bool confirmed = *writer == ImageWriter::Ventoy
                               ? confirmVentoyTarget(drive_details, &may_install)
                               : confirmErase(drive_details, *writer);
    if (!confirmed) {
        return;
    }

    // Re-validate after the modal: the image or a target drive could have been swapped
    // (file replaced, USB removed and re-enumerated) while the dialog was open. Fail closed.
    if (!confirmSelectionStillValid()) {
        return;
    }

    beginConfirmedFlash(*writer, may_install);
}

bool ImageFlasherPanel::confirmErase(const QStringList& drive_details, ImageWriter writer) {
    const QString message = buildFlashConfirmationMessage(drive_details, writer);
    const std::unique_ptr<QMessageBox> confirmation = eraseConfirmation(this, message);
    sak::logDialogWarning(confirmation->windowTitle(), message, {});
    return confirmation->exec() == QMessageBox::Yes;
}

bool ImageFlasherPanel::confirmVentoyTarget(const QStringList& drive_details, bool* may_install) {
    const QString disk = m_selected_drives.size() == 1
                             ? parseDiskNumberFromDevicePath(m_selected_drives.first())
                             : QString();
    if (disk.isEmpty()) {
        sak::showWarningLogged(this,
                               "Select One Drive",
                               "An image that starts from a Ventoy drive goes on one drive at a "
                               "time; select a single USB drive.");
        return false;
    }
    if (sak::VentoyDriveWriter::driveLayout(disk.toInt()).has_ventoy) {
        *may_install = false;
        const auto answer = sak::showQuestionLogged(
            this,
            "Add to Ventoy Drive",
            QString("Add %1 to this Ventoy drive?\n\n%2\n\nNothing on the drive is erased. A "
                    "file of the same name on it is replaced.")
                .arg(QFileInfo(m_selected_image_path).fileName(), drive_details.join("\n")),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        return answer == QMessageBox::Yes;
    }
    // Not a Ventoy drive yet: Ventoy2Disk erases it, so the erase is confirmed twice.
    *may_install = true;
    return confirmErase(drive_details, ImageWriter::Ventoy) &&
           typedEraseConfirmed(drive_details.join(QStringLiteral("; ")));
}

bool ImageFlasherPanel::typedEraseConfirmed(const QString& drive) {
    QInputDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Type ERASE to Confirm"));
    dialog.setLabelText(QString("Making this drive a Ventoy drive erases everything on it:\n\n"
                                "%1\n\nType ERASE to continue.")
                            .arg(drive));
    dialog.setTextValue(QString());
    sak::logDialogWarning(dialog.windowTitle(), dialog.labelText(), {});
    return dialog.exec() == QDialog::Accepted &&
           dialog.textValue().trimmed() == QStringLiteral("ERASE");
}

std::unique_ptr<QMessageBox> ImageFlasherPanel::eraseConfirmation(QWidget* parent,
                                                                  const QString& message) {
    auto box = std::make_unique<QMessageBox>(QMessageBox::Warning,
                                             QStringLiteral("Confirm Flash - Data Loss Warning"),
                                             message,
                                             QMessageBox::Yes | QMessageBox::No,
                                             parent);
    box->setDefaultButton(QMessageBox::No);
    box->button(QMessageBox::Yes)->setStyleSheet(sak::ui::kDangerButtonStyle);
    return box;
}

void ImageFlasherPanel::beginConfirmedFlash(ImageWriter writer, bool may_install) {
    // Disable UI immediately upon confirmation
    m_is_flashing = true;
    m_cancel_requested = false;
    m_flash_button->setEnabled(false);
    m_flash_button->setVisible(false);
    m_settings_button->setEnabled(false);

    // The progress page first, then its buttons: they are chosen by the page shown, and chosen
    // before the switch they were drive selection's, so a write had no Cancel (review 5, Z1).
    // The page shows this run only: a refusal before the first block left the last run's
    // "Written: 3.2 GB / 3.2 GB" and its speed on it, under the error box (fix batch 5, F).
    m_flash_state_label->setText("Preparing...");
    m_flash_details_label->clear();
    m_flash_speed_label->clear();
    m_stacked_widget->setCurrentWidget(m_flash_progress_page);
    updateNavigationButtons();

    // The bar shows the run from its start, so each step's message stays in the status bar
    // while the write runs: sent before the bar showed work, "Writing to 1 drive..." went after
    // 5 s and the bar read "Ready" beside 6% (review 5, Z3).
    Q_EMIT progressUpdate(0, kPercentMax);

    if (writer == ImageWriter::WindowsUsb) {
        createWindowsUSB();
        return;
    }
    if (writer == ImageWriter::Ventoy) {
        createVentoyDrive(may_install);
        return;
    }

    // The raw start validates the targets and takes their volumes offline before the workers
    // run, on this thread: start it from the event loop, so the "Preparing..." page above has
    // painted by then instead of the click looking dead (L15).
    QTimer::singleShot(0, this, &ImageFlasherPanel::startRawFlash);
}

void ImageFlasherPanel::startRawFlash() {
    // Apply the persisted Image Flasher settings before starting. Nothing read them back
    // before this: the settings dialog wrote validation mode and buffer size to
    // ConfigManager and no code ever asked for them, so every flash ran with the worker's
    // built-in defaults and the user's choice was silently discarded.
    applyFlasherSettings();

    // Use raw disk imaging for other ISOs
    // startFlash fails closed: every false-return path first emits flashError, wired to
    // onFlashError on this same thread, so the specific reason has already been shown and
    // m_is_flashing reset before startFlash returned. Only surface a generic last-resort error if
    // -- against that contract -- nothing did, so a refused start can never leave the panel stuck
    // on the progress page with no message. Naming the coordinator, as the old text did, leaked
    // an internal identifier and told the user nothing to act on.
    if (!m_flash_coordinator->startFlash(m_selected_image_path, m_selected_drives) &&
        m_is_flashing) {
        m_is_flashing = false;
        onFlashError("The flash could not be started, and no reason was reported.");
    }
}

void ImageFlasherPanel::connectWindowsUSBCreatorSignals(WindowsUSBCreator* creator,
                                                        QThread* thread) {
    Q_ASSERT(creator);
    Q_ASSERT(thread);
    connect(creator, &WindowsUSBCreator::statusChanged, this, [this](const QString& status) {
        if (m_cancel_requested) {
            return;  // "Stopping the write..." stays until the creator reports how it ended.
        }
        m_flash_state_label->setText(status);
        // testpc1: the status bar read "Ready" beside its progress bar for a whole Windows USB
        // run, because each step reached only this page.
        Q_EMIT statusMessage(QString("Image Flasher: %1").arg(status), sak::kTimerStatusDefaultMs);
    });

    connect(creator, &WindowsUSBCreator::progressUpdated, this, [this](int percentage) {
        Q_EMIT progressUpdate(percentage, kPercentMax);
    });

    connect(creator, &WindowsUSBCreator::completed, this, [this] { onDriveToolCompleted(); });

    const QPointer<WindowsUSBCreator> tracked(creator);
    connect(creator, &WindowsUSBCreator::failed, this, [this, tracked](const QString& error) {
        // With the creator gone, nothing says whether it had written, so assume it had.
        onWindowsUsbFailed(error, tracked.isNull() || tracked->targetWasWritten());
    });

    // Clean up thread and creator when thread finishes
    connect(creator, &WindowsUSBCreator::completed, thread, &QThread::quit);
    connect(creator, &WindowsUSBCreator::failed, thread, &QThread::quit);
    connect(thread, &QThread::finished, this, [this]() {
        // The operation ended; forget the tracked pointers so the destructor
        // does not touch objects that deleteLater is about to reclaim.
        adoptDriveTool(nullptr, {}, nullptr);
    });
    connect(thread, &QThread::finished, creator, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
}

void ImageFlasherPanel::onDriveToolCompleted() {
    m_is_flashing = false;
    FlashResult result;
    result.success = true;
    result.successfulDrives = m_selected_drives;
    result.bytesWritten = m_image_size * m_selected_drives.size();

    // Windows installation media and Ventoy drives are written by their own tools, not by
    // FlashCoordinator, so this path has to apply the eject-on-completion setting itself. Every
    // path runs the same coordinator routine, so each reports removal identically.
    if (sak::ConfigManager::instance().getImageFlasherUnmountOnCompletion()) {
        FlashCoordinator::ejectCompletedDrives(result);
    }

    onFlashCompleted(result);
}

void ImageFlasherPanel::adoptDriveTool(QObject* tool,
                                       std::function<void()> cancel,
                                       QThread* thread) {
    m_drive_tool = tool;
    m_cancel_drive_tool = std::move(cancel);
    m_drive_tool_thread = thread;
}

void ImageFlasherPanel::onWindowsUsbFailed(const QString& error, bool target_written) {
    if (m_cancel_requested) {
        // The technician stopped it: say what the drive holds now, not that the run failed.
        showCancelledOutcome(cancelledDriveState(target_written ? CancelledWrite::Written
                                                                : CancelledWrite::NothingWritten,
                                                 1),
                             nullptr);
        return;
    }
    m_is_flashing = false;
    m_flash_button->setEnabled(true);
    m_flash_button->setVisible(true);
    updateNavigationButtons();
    // This writer erases the drive first, so a failure after that may leave it with nothing
    // usable on it. One before it, a safety check that could not answer, left it as it was,
    // and the warning had a technician reformat a stick that was fine.
    showFlashFailure(error,
                     target_written
                         ? QStringLiteral("The target drive may be left unusable. You may "
                                          "need to reformat it before it can be used again.")
                         : QStringLiteral("The target drive was not changed."));
}

QString ImageFlasherPanel::parseDiskNumberFromDevicePath(const QString& device_path) {
    Q_ASSERT(!device_path.isEmpty());
    const QRegularExpression regex(R"(PhysicalDrive(\d+))");
    const QRegularExpressionMatch match = regex.match(device_path);
    if (match.hasMatch()) {
        logInfo(
            QString("Using disk number %1 (PhysicalDrive%1)").arg(match.captured(1)).toStdString());
        return match.captured(1);
    }
    return {};
}

void ImageFlasherPanel::createWindowsUSB() {
    Q_ASSERT(m_flash_state_label);
    Q_ASSERT(m_flash_button);
    if (m_selected_drives.isEmpty()) {
        sak::logError("Windows USB creation attempted with no target drives selected");
        m_is_flashing = false;
        Q_EMIT progressReset();
        sak::showCriticalLogged(this, "Error", "No target drives selected");
        return;
    }

    // Windows USB creation targets a single disk (diskpart). Extra drives were
    // silently dropped yet reported as written; reject instead of claiming
    // success for drives never touched.
    if (m_selected_drives.size() > 1) {
        m_is_flashing = false;
        m_flash_button->setEnabled(true);
        m_flash_button->setVisible(true);
        updateNavigationButtons();
        onFlashError("Windows USB creation writes one drive at a time; select a single drive.");
        return;
    }

    // Initialize progress display
    m_flash_state_label->setText("Initializing...");

    // Create Windows USB creator -- no parent, will be moved to worker thread
    auto* creator = new WindowsUSBCreator();
    auto* thread = new QThread(this);
    creator->moveToThread(thread);
    adoptDriveTool(creator, [creator] { creator->cancel(); }, thread);

    connectWindowsUSBCreatorSignals(creator, thread);

    // Extract disk number (hardware ID) from device path
    const QString device_path = m_selected_drives.first();
    const QString disk_number = parseDiskNumberFromDevicePath(device_path);

    if (disk_number.isEmpty()) {
        // Could not parse disk number - fail immediately
        m_is_flashing = false;
        m_flash_button->setEnabled(true);
        m_flash_button->setVisible(true);
        updateNavigationButtons();
        onFlashError(QString("Could not identify disk number from %1").arg(device_path));
        adoptDriveTool(nullptr, {}, nullptr);
        creator->deleteLater();
        thread->deleteLater();
        return;
    }

    // Start the creation on the worker thread
    const QString iso_path = m_selected_image_path;
    connect(thread, &QThread::started, creator, [creator, iso_path, disk_number]() {
        creator->createBootableUSB(iso_path, disk_number);
    });
    thread->start();
}

void ImageFlasherPanel::connectVentoyWriterSignals(sak::VentoyDriveWriter* writer,
                                                   QThread* thread) {
    Q_ASSERT(writer);
    Q_ASSERT(thread);
    connect(writer, &sak::VentoyDriveWriter::statusChanged, this, [this](const QString& status) {
        if (m_cancel_requested) {
            return;
        }
        m_flash_state_label->setText(status);
        Q_EMIT statusMessage(QString("Image Flasher: %1").arg(status), sak::kTimerStatusDefaultMs);
    });
    connect(writer, &sak::VentoyDriveWriter::progressUpdated, this, [this](int percentage) {
        Q_EMIT progressUpdate(percentage, kPercentMax);
    });
    connect(writer, &sak::VentoyDriveWriter::completed, this, [this](const QString& placed) {
        logInfo(QString("Image Flasher: the image is on the Ventoy drive as %1")
                    .arg(placed)
                    .toStdString());
        onDriveToolCompleted();
    });
    const QPointer<sak::VentoyDriveWriter> tracked(writer);
    connect(writer, &sak::VentoyDriveWriter::failed, this, [this, tracked](const QString& error) {
        onWindowsUsbFailed(error, tracked.isNull() || tracked->targetWasWritten());
    });
    connect(writer, &sak::VentoyDriveWriter::completed, thread, &QThread::quit);
    connect(writer, &sak::VentoyDriveWriter::failed, thread, &QThread::quit);
    connect(thread, &QThread::finished, this, [this] { adoptDriveTool(nullptr, {}, nullptr); });
    connect(thread, &QThread::finished, writer, &QObject::deleteLater);
    connect(thread, &QThread::finished, thread, &QObject::deleteLater);
}

void ImageFlasherPanel::createVentoyDrive(bool may_install) {
    Q_ASSERT(m_flash_state_label);
    const QString disk_number = m_selected_drives.size() == 1
                                    ? parseDiskNumberFromDevicePath(m_selected_drives.first())
                                    : QString();
    if (disk_number.isEmpty()) {
        m_is_flashing = false;
        m_flash_button->setEnabled(true);
        m_flash_button->setVisible(true);
        updateNavigationButtons();
        onFlashError("A Ventoy drive is made one drive at a time; select a single USB drive.");
        return;
    }
    m_flash_state_label->setText("Initializing...");
    auto* writer = new sak::VentoyDriveWriter();
    auto* thread = new QThread(this);
    writer->moveToThread(thread);
    adoptDriveTool(writer, [writer] { writer->cancel(); }, thread);
    connectVentoyWriterSignals(writer, thread);
    const sak::VentoyJob job{
        .image_path = m_selected_image_path,
        .disk_number = disk_number,
        .may_install = may_install,
    };
    connect(thread, &QThread::started, writer, [writer, job] { writer->run(job); });
    thread->start();
}

void ImageFlasherPanel::applyFlasherSettings() {
    const auto& config = sak::ConfigManager::instance();

    const QString mode_setting = config.getImageFlasherValidationMode();
    const auto mode = sak::validationModeFromSetting(mode_setting);
    if (mode.has_value()) {
        m_flash_coordinator->setValidationMode(*mode);
    } else {
        // Do not quietly pick one. Name the unrecognized value, then use the most thorough
        // mode rather than the least: a corrupted setting must not silently downgrade
        // verification on a destructive write.
        sak::logError("Image flasher: unrecognized validation mode '{}'; using full verification",
                      mode_setting.toStdString());
        m_flash_coordinator->setValidationMode(sak::ValidationMode::Full);
    }

    const int buffer_size_mb = config.getImageFlasherBufferSize();
    if (buffer_size_mb > 0) {
        m_flash_coordinator->setBufferSize(static_cast<qint64>(buffer_size_mb) * sak::kBytesPerMB);
    } else {
        sak::logError("Image flasher: non-positive buffer size {} MB in settings; keeping default",
                      buffer_size_mb);
    }

    // setMaxConcurrentWrites refuses a value below 1 and says so, so a corrupt
    // setting keeps the previous ceiling instead of stalling the run.
    const int max_concurrent = config.getImageFlasherMaxConcurrentWrites();
    m_flash_coordinator->setMaxConcurrentWrites(max_concurrent);

    const bool eject_on_completion = config.getImageFlasherUnmountOnCompletion();
    m_flash_coordinator->setEjectOnCompletion(eject_on_completion);

    sak::logInfo(
        "Image flasher settings applied: validation='{}', buffer={} MB, "
        "max concurrent writes={}, eject on completion={}",
        mode_setting.toStdString(),
        buffer_size_mb,
        m_flash_coordinator->maxConcurrentWrites(),
        eject_on_completion);
}

bool ImageFlasherPanel::isSystemDrive(const QString& device_path) const {
    return m_drive_scanner->isSystemDrive(device_path);
}

QString ImageFlasherPanel::formatFileSize(qint64 bytes) {
    return formatBytes(bytes);
}

QString ImageFlasherPanel::formatSpeed(double mbps) const {
    if (mbps < 1.0) {
        return QString("%1 KB/s").arg(mbps * sak::kBytesPerKBf, 0, 'f', 1);
    }
    return QString("%1 MB/s").arg(mbps, 0, 'f', 1);
}

// ============================================================================
// ISO Info Population
// ============================================================================

void ImageFlasherPanel::populateIsoInfo(const QString& image_path) {
    Q_ASSERT(!image_path.isEmpty());
    Q_ASSERT(m_iso_info_group);

    const sak::IsoInfo iso = sak::IsoAnalyzer::analyze(image_path);

    // Always show size and format
    m_info_size_label->setText(formatFileSize(m_image_size));
    m_info_format_label->setText(m_detected_format);

    // Populate all fields -- show dash for empty fields
    auto set_field = [](QLabel* label, const QString& value) {
        label->setText(value.isEmpty() ? QStringLiteral("-") : value);
    };

    set_field(m_info_os_label, iso.os_name);
    set_field(m_info_arch_label, iso.architecture);

    QString boot_text;
    if (iso.is_bootable) {
        boot_text = iso.boot_type.isEmpty() ? QStringLiteral("Yes") : iso.boot_type;
    }
    set_field(m_info_boot_label, boot_text);

    set_field(m_info_filesys_label, iso.filesystem);
    set_field(m_info_vol_label, iso.volume_label);
    set_field(m_info_publisher_label, iso.publisher);
    set_field(m_info_date_label, iso.creation_date);
    set_field(m_info_editions_label, iso.windows_editions.join(", "));

    m_iso_info_group->show();

    logInfo(QString("ISO analysis: %1 | Vol: %2 | Boot: %3")
                .arg(iso.os_name.isEmpty() ? "Unknown OS" : iso.os_name)
                .arg(iso.volume_label)
                .arg(iso.is_bootable ? iso.boot_type : "No")
                .toStdString());
}

}  // namespace sak
