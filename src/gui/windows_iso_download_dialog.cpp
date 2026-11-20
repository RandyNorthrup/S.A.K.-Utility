// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/windows_iso_download_dialog.h"

#include "sak/app_paths.h"
#include "sak/elevation_gate.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/linux_iso_downloader.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/windows_iso_downloader.h"

#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMessageBox>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace {

constexpr int kFetchBuildsGridColumn = 2;
constexpr int kFetchBuildsRowSpan = 2;
constexpr int kFetchBuildsColumnSpan = 1;
constexpr int kPrepareWeight = 5;
constexpr int kDownloadWeight = 60;
constexpr int kConvertWeight = 35;
constexpr double kDownloadSpeedVisibleThresholdMBps = 0.01;
constexpr int kTransferSpeedDisplayPrecision = 1;

bool matchesAny(const QString& text, std::initializer_list<QLatin1String> keywords) {
    return std::ranges::any_of(keywords, [&text](const auto& kw) { return text.contains(kw); });
}

/// The object name the form's labels share, so the two groups can give them one width.
constexpr const char* kFormLabelName = "isoFormLabel";

QLabel* formLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QString::fromLatin1(kFormLabelName));
    return label;
}

constexpr int kBuildListRows = 4;

/// The height @p list needs to show @p rows whole rows, as the theme draws a row (its item
/// padding included), and its frame.
int listHeightForRows(QListWidget* list, int rows) {
    list->ensurePolished();
    list->addItem(QStringLiteral("Windows 11, version 25H2 (26200.1)"));
    const int row = list->sizeHintForRow(0);
    delete list->takeItem(0);
    return (rows * row) + list->frameWidth() + list->frameWidth();
}

/// The line under the build list while no build is chosen. Blank, it was an empty band under the
/// list's rows (round S, N3); taken out until a build is chosen, it would move the groups below it
/// down a line at the first click, as the list's growth did (review 4, Y9).
QString noBuildChosenText() {
    return WindowsISODownloadDialog::tr("No build selected.");
}

}  // namespace

// ============================================================================
// Construction
// ============================================================================

WindowsISODownloadDialog::WindowsISODownloadDialog(WindowsISODownloader* downloader,
                                                   QWidget* parent)
    : QDialog(parent), m_downloader(downloader) {
    setWindowTitle("Download Windows ISO");
    setModal(true);
    resize(sak::kIsoDialogWidthWin, sak::kIsoDialogHeightWin);

    setupUi();
    connectSignals();
    fitToScreen();

    m_statusLabel->setText("Select architecture and channel, then click Fetch Builds.");
}

WindowsISODownloadDialog::~WindowsISODownloadDialog() = default;

// ============================================================================
// UI Setup
// ============================================================================

void WindowsISODownloadDialog::setupUi() {
    Q_ASSERT(layout() == nullptr);  // setupUi not called twice
    auto* main_layout = new QVBoxLayout(this);
    // A dialog's margin is 16 (UI standard section 2).
    main_layout->setContentsMargins(
        sak::ui::kMarginLarge, sak::ui::kMarginLarge, sak::ui::kMarginLarge, sak::ui::kMarginLarge);
    // The groups scroll and the buttons stay below them. With four whole rows of builds the
    // dialog asked for 933 px, more than a 1600x900 or 1366x768 screen has, and its buttons ran
    // off the foot of the screen (review 5, RG9).
    m_formArea = new QScrollArea(this);
    m_formArea->setWidgetResizable(true);
    m_formArea->setFrameShape(QFrame::NoFrame);
    m_formArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* form = new QWidget(m_formArea);
    auto* form_layout = new QVBoxLayout(form);
    form_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    setupUi_formSections(form_layout);
    setupUi_progress(form_layout);
    m_formArea->setWidget(form);
    main_layout->addWidget(m_formArea, 1);
    setupUi_buttons(main_layout);
}

void WindowsISODownloadDialog::fitToScreen() {
    // As tall as the groups and the buttons need, unless the screen is shorter: then as tall as
    // the screen's free area, less a title bar, and the groups scroll. Sized before it is shown,
    // so QDialog places it inside the screen at this size.
    const QScreen* shown_on = parentWidget() != nullptr ? parentWidget()->screen() : screen();
    if (shown_on == nullptr) {
        return;
    }
    fitToHeight(shown_on->availableGeometry().height() - sak::kDialogWindowFrameAllowance);
}

void WindowsISODownloadDialog::fitToHeight(int room) {
    // In the theme's padding: hints read before the style sheet polishes the groups are short.
    ensurePolished();
    const int wanted = sizeHint().height() - m_formArea->sizeHint().height() +
                       m_formArea->widget()->sizeHint().height();
    resize(width(), std::min(wanted, room));
}

// ----------------------------------------------------------------------------
// setupUi helpers
// ----------------------------------------------------------------------------

void WindowsISODownloadDialog::setupUi_formSections(QVBoxLayout* main_layout) {
    setupUi_buildConfig(main_layout);
    setupUi_buildSelection(main_layout);
    setupUi_languageEdition(main_layout);
    setupUi_saveLocation(main_layout);
    // Two groups, one label column: Build Configuration's fields started near 250 px and Language
    // and Edition's near 361 (review 2, S17).
    const auto labels = findChildren<QLabel*>(QString::fromLatin1(kFormLabelName));
    int width = 0;
    for (const QLabel* label : labels) {
        width = std::max(width, label->sizeHint().width());
    }
    for (QLabel* label : labels) {
        label->setMinimumWidth(width);
    }
}

void WindowsISODownloadDialog::setupUi_buildConfig(QVBoxLayout* main_layout) {
    auto* config_group = new QGroupBox("Build Configuration", this);
    auto* config_layout = new QGridLayout(config_group);
    // The theme pads a group box (UI standard section 2).
    config_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    config_layout->addWidget(formLabel("Architecture:", config_group), 0, 0);
    m_archCombo = new QComboBox(config_group);
    m_archCombo->setAccessibleName(tr("Architecture"));
    m_archCombo->addItem("64-bit (x64)", "amd64");
    m_archCombo->addItem("ARM64", "arm64");
    config_layout->addWidget(m_archCombo, 0, 1);

    config_layout->addWidget(formLabel("Channel:", config_group), 1, 0);
    m_channelCombo = new QComboBox(config_group);
    m_channelCombo->setAccessibleName(tr("Release channel"));
    for (auto ch : UupDumpApi::allChannels()) {
        m_channelCombo->addItem(UupDumpApi::channelToDisplayName(ch), static_cast<int>(ch));
    }
    config_layout->addWidget(m_channelCombo, 1, 1);
    config_layout->setColumnStretch(1, 1);

    m_fetchBuildsButton = new QPushButton("Fetch Builds", config_group);
    // Download & Build ISO is the dialog's work; Fetch Builds and Browse are its tools (review 6).
    m_fetchBuildsButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    config_layout->addWidget(m_fetchBuildsButton,
                             0,
                             kFetchBuildsGridColumn,
                             kFetchBuildsRowSpan,
                             kFetchBuildsColumnSpan);

    main_layout->addWidget(config_group);
}

void WindowsISODownloadDialog::setupUi_buildSelection(QVBoxLayout* main_layout) {
    auto* build_group = new QGroupBox("Available Builds", this);
    auto* build_layout = new QVBoxLayout(build_group);
    // The theme pads a group box (UI standard section 2).
    build_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_buildListWidget = new QListWidget(build_group);
    m_buildListWidget->setAccessibleName(tr("Builds"));
    // Four whole rows in every state. Squeezed by the dialog it showed one and a half before a
    // build was picked, the second cut through its glyphs, and grew when one was, moving the
    // Progress group down (review 4, Y9).
    m_buildListWidget->setFixedHeight(listHeightForRows(m_buildListWidget, kBuildListRows));
    m_buildListWidget->setEnabled(false);
    new sak::ui::ViewEmptyState(m_buildListWidget,
                                tr("Press Fetch Builds to list the builds for the architecture "
                                   "and channel above."));
    build_layout->addWidget(m_buildListWidget);

    m_buildInfoLabel = new QLabel(noBuildChosenText(), build_group);
    m_buildInfoLabel->setWordWrap(true);
    m_buildInfoLabel->setStyleSheet(
        sak::ui::textColorAndFontSizeStyle(sak::ui::kColorTextMuted, sak::ui::kFontSizeNote));
    build_layout->addWidget(m_buildInfoLabel);

    main_layout->addWidget(build_group);
}

void WindowsISODownloadDialog::setupUi_languageEdition(QVBoxLayout* main_layout) {
    auto* selection_group = new QGroupBox("Language && Edition", this);
    auto* selection_layout = new QGridLayout(selection_group);
    // The theme pads a group box (UI standard section 2).
    selection_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    selection_layout->addWidget(formLabel("Language:", selection_group), 0, 0);
    m_languageCombo = new QComboBox(selection_group);
    m_languageCombo->setAccessibleName(tr("Language"));
    m_languageCombo->setEnabled(false);
    selection_layout->addWidget(m_languageCombo, 0, 1);

    selection_layout->addWidget(formLabel("Edition:", selection_group), 1, 0);
    m_editionCombo = new QComboBox(selection_group);
    m_editionCombo->setAccessibleName(tr("Edition"));
    m_editionCombo->setEnabled(false);
    selection_layout->addWidget(m_editionCombo, 1, 1);
    constexpr int kExtraEditionsRow = 2;
    selection_layout->addWidget(
        formLabel("Also include:", selection_group), kExtraEditionsRow, 0, Qt::AlignTop);
    m_extra_editions_list = new QListWidget(selection_group);
    m_extra_editions_list->setAccessibleName(tr("Also include these editions"));
    // Its check boxes are its selection: rows light on hover only (sak/item_view_rows.h).
    m_extra_editions_list->setSelectionMode(QAbstractItemView::NoSelection);
    m_extra_editions_list->setToolTip(
        tr("Tick further editions to put in the same ISO. Each one adds about half an hour, "
           "while its updates are installed."));
    constexpr int kExtraEditionRows = 4;
    m_extra_editions_list->setMaximumHeight(
        m_extra_editions_list->sizeHintForRow(0) > 0
            ? m_extra_editions_list->sizeHintForRow(0) * kExtraEditionRows
            : m_extra_editions_list->fontMetrics().height() * (kExtraEditionRows + 1));
    m_extra_editions_list->setEnabled(false);
    selection_layout->addWidget(m_extra_editions_list, kExtraEditionsRow, 1);
    selection_layout->setColumnStretch(1, 1);

    main_layout->addWidget(selection_group);
}

void WindowsISODownloadDialog::setupUi_saveLocation(QVBoxLayout* main_layout) {
    auto* save_group = new QGroupBox("Save Location", this);
    auto* save_layout = new QHBoxLayout(save_group);
    // The theme pads a group box (UI standard section 2).
    save_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    // Backslashes, as Windows writes a path (UI review S21).
    m_saveLocationEdit = new QLineEdit(QDir::toNativeSeparators(getDefaultSavePath()), save_group);
    m_saveLocationEdit->setAccessibleName(tr("Save location"));
    save_layout->addWidget(m_saveLocationEdit);

    m_browseSaveButton = new QPushButton("Browse...", save_group);
    m_browseSaveButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    save_layout->addWidget(m_browseSaveButton);

    main_layout->addWidget(save_group);
}

void WindowsISODownloadDialog::setupUi_progress(QVBoxLayout* main_layout) {
    auto* progress_group = new QGroupBox("Progress", this);
    auto* progress_layout = new QVBoxLayout(progress_group);
    // The theme pads a group box (UI standard section 2).
    progress_layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_statusLabel = new QLabel("Ready", progress_group);
    progress_layout->addWidget(m_statusLabel);

    m_phaseLabel = new QLabel("", progress_group);
    m_phaseLabel->setStyleSheet(sak::ui::kFontWeightBoldStyle);
    progress_layout->addWidget(m_phaseLabel);

    auto* download_progress_label = new QLabel("Download Phase", progress_group);
    progress_layout->addWidget(download_progress_label);

    m_downloadProgressBar = new QProgressBar(progress_group);
    m_downloadProgressBar->setMinimum(0);
    m_downloadProgressBar->setMaximum(sak::kPercentMax);
    m_downloadProgressBar->setValue(0);
    m_downloadProgressBar->setAccessibleName(QStringLiteral("Download progress"));
    progress_layout->addWidget(m_downloadProgressBar);

    auto* convert_progress_label = new QLabel("Convert & Build Phase", progress_group);
    convert_progress_label->setTextFormat(Qt::PlainText);
    progress_layout->addWidget(convert_progress_label);

    m_convertProgressBar = new QProgressBar(progress_group);
    m_convertProgressBar->setMinimum(0);
    m_convertProgressBar->setMaximum(sak::kPercentMax);
    m_convertProgressBar->setValue(0);
    progress_layout->addWidget(m_convertProgressBar);

    auto* detail_row = new QHBoxLayout();
    m_detailLabel = new QLabel("", progress_group);
    detail_row->addWidget(m_detailLabel, 1);
    m_speedLabel = new QLabel("", progress_group);
    detail_row->addWidget(m_speedLabel);
    progress_layout->addLayout(detail_row);

    main_layout->addWidget(progress_group);
}

void WindowsISODownloadDialog::setupUi_buttons(QVBoxLayout* main_layout) {
    auto* button_layout = new QHBoxLayout();
    button_layout->addStretch();

    m_startButton = new QPushButton("Download && Build ISO", this);
    m_startButton->setEnabled(false);
    m_startButton->setStyleSheet(sak::ui::kPrimaryButtonStyle);
    button_layout->addWidget(m_startButton);

    m_cancelButton = new QPushButton("Cancel", this);
    m_cancelButton->setEnabled(false);
    m_cancelButton->setStyleSheet(sak::ui::kDangerButtonStyle);
    button_layout->addWidget(m_cancelButton);

    m_closeButton = new QPushButton("Close", this);
    m_closeButton->setStyleSheet(sak::ui::kSecondaryButtonStyle);
    button_layout->addWidget(m_closeButton);

    main_layout->addLayout(button_layout);
}

// ============================================================================
// Signal Connections
// ============================================================================

void WindowsISODownloadDialog::connectSignals() {
    // UI actions
    connect(m_fetchBuildsButton,
            &QPushButton::clicked,
            this,
            &WindowsISODownloadDialog::onFetchBuildsClicked);
    connect(m_buildListWidget, &QListWidget::currentRowChanged, this, [this](int) {
        onBuildSelected();
    });
    connect(m_languageCombo,
            QOverload<int>::of(&QComboBox::currentIndexChanged),
            this,
            &WindowsISODownloadDialog::onLanguageSelected);
    connect(m_editionCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        refreshExtraEditions();
        updateStartButton();
    });
    connect(m_browseSaveButton,
            &QPushButton::clicked,
            this,
            &WindowsISODownloadDialog::onBrowseSaveLocation,
            Qt::QueuedConnection);
    connect(m_startButton,
            &QPushButton::clicked,
            this,
            &WindowsISODownloadDialog::onStartDownload,
            Qt::QueuedConnection);
    connect(m_cancelButton,
            &QPushButton::clicked,
            this,
            &WindowsISODownloadDialog::onCancelDownload,
            Qt::QueuedConnection);
    connect(m_closeButton, &QPushButton::clicked, this, &QDialog::reject);
    connectDownloaderSignals();
}

void WindowsISODownloadDialog::connectDownloaderSignals() {
    connect(m_downloader,
            &WindowsISODownloader::buildsFetched,
            this,
            &WindowsISODownloadDialog::onBuildsFetched);
    connect(m_downloader,
            &WindowsISODownloader::languagesFetched,
            this,
            &WindowsISODownloadDialog::onLanguagesFetched);
    connect(m_downloader,
            &WindowsISODownloader::editionsFetched,
            this,
            &WindowsISODownloadDialog::onEditionsFetched);
    connect(m_downloader,
            &WindowsISODownloader::phaseChanged,
            this,
            &WindowsISODownloadDialog::onPhaseChanged);
    connect(m_downloader,
            &WindowsISODownloader::progressUpdated,
            this,
            &WindowsISODownloadDialog::onProgressUpdated);
    connect(m_downloader,
            &WindowsISODownloader::downloadBytesUpdated,
            this,
            &WindowsISODownloadDialog::onDownloadBytesUpdated);
    connect(m_downloader,
            &WindowsISODownloader::speedUpdated,
            this,
            &WindowsISODownloadDialog::onSpeedUpdated);
    connect(m_downloader,
            &WindowsISODownloader::downloadComplete,
            this,
            &WindowsISODownloadDialog::onDownloadComplete);
    connect(m_downloader,
            &WindowsISODownloader::downloadError,
            this,
            &WindowsISODownloadDialog::onDownloadError);
    connect(m_downloader,
            &WindowsISODownloader::statusMessage,
            this,
            &WindowsISODownloadDialog::onStatusMessage);
}

// ============================================================================
// Step 1: Fetch Builds
// ============================================================================

void WindowsISODownloadDialog::onFetchBuildsClicked() {
    Q_ASSERT(m_buildListWidget);
    Q_ASSERT(m_languageCombo);
    Q_ASSERT(m_archCombo);
    Q_ASSERT(m_channelCombo);
    const QString arch = m_archCombo->currentData().toString();
    const int channel_idx = m_channelCombo->currentData().toInt();
    auto channel = static_cast<UupDumpApi::ReleaseChannel>(channel_idx);

    m_buildListWidget->clear();
    m_buildListWidget->setEnabled(false);
    m_languageCombo->clear();
    m_languageCombo->setEnabled(false);
    m_editionCombo->clear();
    m_editionCombo->setEnabled(false);
    m_edition_codes.clear();
    m_extra_editions_list->clear();
    m_extra_editions_list->setEnabled(false);
    m_builds.clear();
    m_selectedUpdateId.clear();
    // The last build's line goes with the list: it named a build no longer offered.
    m_buildInfoLabel->setText(noBuildChosenText());
    updateStartButton();

    m_statusLabel->setText("Fetching available builds...");
    m_fetchBuildsButton->setEnabled(false);

    m_downloader->fetchBuilds(arch, channel);
}

void WindowsISODownloadDialog::onBuildsFetched(const QList<UupDumpApi::BuildInfo>& builds) {
    Q_ASSERT(m_fetchBuildsButton);
    Q_ASSERT(m_buildListWidget);
    m_fetchBuildsButton->setEnabled(true);
    m_builds = builds;

    m_buildListWidget->clear();
    if (builds.isEmpty()) {
        m_statusLabel->setText("No builds found for selected options.");
        return;
    }

    for (const auto& build : builds) {
        QString label = build.title;
        if (label.isEmpty()) {
            label = QString("Build %1 (%2)").arg(build.build, build.arch);
        }
        m_buildListWidget->addItem(label);
    }

    m_buildListWidget->setEnabled(true);
    m_statusLabel->setText(QString("Found %1 builds. Select one to continue.").arg(builds.size()));
}

// ============================================================================
// Step 2: Build Selected -> Fetch Languages
// ============================================================================

void WindowsISODownloadDialog::onBuildSelected() {
    Q_ASSERT(m_languageCombo);
    Q_ASSERT(m_editionCombo);
    Q_ASSERT(m_buildListWidget);
    Q_ASSERT(m_buildInfoLabel);
    const int row = m_buildListWidget->currentRow();
    if (row < 0 || row >= m_builds.size()) {
        return;
    }

    const auto& build = m_builds[row];
    m_selectedUpdateId = build.uuid;

    // Show build info
    const QDateTime created = QDateTime::fromSecsSinceEpoch(build.created);
    m_buildInfoLabel->setText(QString("Build: %1 | Arch: %2 | Added: %3")
                                  .arg(build.build, build.arch, created.toString("yyyy-MM-dd")));

    // Fetch languages for this build
    m_languageCombo->clear();
    m_languageCombo->setEnabled(false);
    m_editionCombo->clear();
    m_editionCombo->setEnabled(false);
    m_edition_codes.clear();
    m_extra_editions_list->clear();
    m_extra_editions_list->setEnabled(false);
    updateStartButton();

    m_downloader->fetchLanguages(m_selectedUpdateId);
}

void WindowsISODownloadDialog::onLanguagesFetched(const QStringList& lang_codes,
                                                  const QMap<QString, QString>& lang_names) {
    m_langNames = lang_names;
    m_languageCombo->clear();

    for (const auto& code : lang_codes) {
        const QString display = lang_names.value(code, code);
        m_languageCombo->addItem(QString("%1 (%2)").arg(display, code), code);
    }

    // Default to English (United States)
    for (int i = 0; i < m_languageCombo->count(); ++i) {
        if (m_languageCombo->itemData(i).toString() == "en-us") {
            m_languageCombo->setCurrentIndex(i);
            break;
        }
    }

    m_languageCombo->setEnabled(true);
    m_statusLabel->setText("Select language to see available editions.");
}

// ============================================================================
// Step 3: Language Selected -> Fetch Editions
// ============================================================================

void WindowsISODownloadDialog::onLanguageSelected(int index) {
    if (index < 0) {
        return;
    }

    const QString lang_code = m_languageCombo->currentData().toString();
    if (lang_code.isEmpty() || m_selectedUpdateId.isEmpty()) {
        return;
    }

    m_editionCombo->clear();
    m_editionCombo->setEnabled(false);
    m_edition_codes.clear();
    m_extra_editions_list->clear();
    m_extra_editions_list->setEnabled(false);
    updateStartButton();

    m_downloader->fetchEditions(m_selectedUpdateId, lang_code);
}

void WindowsISODownloadDialog::refreshExtraEditions() {
    // Every edition but the chosen one, keeping what was ticked.
    QStringList ticked;
    for (int row = 0; row < m_extra_editions_list->count(); ++row) {
        const QListWidgetItem* item = m_extra_editions_list->item(row);
        if (item->checkState() == Qt::Checked) {
            ticked.append(item->data(Qt::UserRole).toString());
        }
    }
    m_extra_editions_list->clear();
    const QString chosen = m_editionCombo->currentData().toString();
    for (const QString& code : m_edition_codes) {
        if (code == chosen) {
            continue;
        }
        auto* item = new QListWidgetItem(m_editionNames.value(code, code), m_extra_editions_list);
        item->setData(Qt::UserRole, code);
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
        item->setCheckState(ticked.contains(code) ? Qt::Checked : Qt::Unchecked);
    }
}

QStringList WindowsISODownloadDialog::selectedEditions() const {
    QStringList editions;
    const QString chosen = m_editionCombo->currentData().toString();
    if (!chosen.isEmpty()) {
        editions.append(chosen);
    }
    for (int row = 0; row < m_extra_editions_list->count(); ++row) {
        const QListWidgetItem* item = m_extra_editions_list->item(row);
        if (item->checkState() == Qt::Checked) {
            editions.append(item->data(Qt::UserRole).toString());
        }
    }
    return editions;
}

int WindowsISODownloadDialog::defaultEditionIndex(const QStringList& edition_codes) {
    for (const QString& preferred : {QStringLiteral("PROFESSIONAL"), QStringLiteral("CORE")}) {
        const qsizetype at = edition_codes.indexOf(preferred);
        if (at >= 0) {
            return static_cast<int>(at);
        }
    }
    return -1;
}

void WindowsISODownloadDialog::onEditionsFetched(const QStringList& editions,
                                                 const QMap<QString, QString>& edition_names) {
    m_editionNames = edition_names;
    m_editionCombo->clear();

    for (const auto& code : editions) {
        const QString display = edition_names.value(code, code);
        m_editionCombo->addItem(display, code);
    }

    // Pro, else Home; with neither, nothing is chosen for the person. Review 3's build offered
    // "Microsoft Store Inbox Apps" first, which is not an edition, and the list started on it.
    m_edition_codes = editions;
    m_editionCombo->setCurrentIndex(defaultEditionIndex(editions));
    refreshExtraEditions();

    m_editionCombo->setEnabled(true);
    m_extra_editions_list->setEnabled(true);
    m_statusLabel->setText("Ready to download. Choose edition and save location.");
    updateStartButton();
}

// ============================================================================
// Step 4: Start Download & Build
// ============================================================================

void WindowsISODownloadDialog::onStartDownload() {
    Q_ASSERT(m_saveLocationEdit);
    Q_ASSERT(m_startButton);
    Q_ASSERT(m_languageCombo);
    Q_ASSERT(m_editionCombo);

    // Tier 2: UUP ISO conversion uses DISM which requires admin
    auto gate = sak::showElevationGate(
        this,
        tr("Windows ISO Download"),
        tr("Creating a Windows ISO with DISM requires administrator privileges."));
    if (gate != sak::ElevationGateResult::AlreadyElevated) {
        return;
    }

    if (m_selectedUpdateId.isEmpty()) {
        sak::logWarning("No Build Selected: Please select a build first.");
        sak::showWarningLogged(this, "No Build Selected", "Please select a build first.");
        return;
    }

    const QString lang_code = m_languageCombo->currentData().toString();
    const QString edition = selectedEditions().join(QLatin1Char(';'));
    QString save_path = m_saveLocationEdit->text().trimmed();

    if (lang_code.isEmpty() || edition.isEmpty()) {
        sak::logWarning("Incomplete Selection: Please select a language and edition.");
        sak::showWarningLogged(this,
                               "Incomplete Selection",
                               "Please select a language and edition.");
        return;
    }
    if (save_path.isEmpty()) {
        sak::logWarning("No Save Path: Please specify where to save the ISO.");
        sak::showWarningLogged(this, "No Save Path", "Please specify where to save the ISO.");
        return;
    }
    if (!save_path.endsWith(".iso", Qt::CaseInsensitive)) {
        save_path += ".iso";
        m_saveLocationEdit->setText(save_path);
    }

    m_isDownloading = true;
    m_currentPhase = UupIsoBuilder::Phase::Idle;
    setInputsEnabled(false);
    m_startButton->setEnabled(false);
    m_cancelButton->setEnabled(true);
    resetProgressDisplay();

    m_downloader->startDownload(m_selectedUpdateId, lang_code, edition, save_path);
}

// ============================================================================
// Progress Handlers
// ============================================================================

void WindowsISODownloadDialog::onPhaseChanged(UupIsoBuilder::Phase phase,
                                              const QString& description) {
    m_currentPhase = phase;

    // A11Y: prefix phase text so status is conveyed without relying on color alone
    switch (phase) {
    case UupIsoBuilder::Phase::PreparingDownload:
        m_phaseLabel->setStyleSheet(sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold,
                                                                     sak::ui::kStatusColorRunning));
        m_phaseLabel->setText(QStringLiteral("\u2699 ") + description);  // [*]
        break;
    case UupIsoBuilder::Phase::DownloadingFiles:
        m_phaseLabel->setStyleSheet(sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold,
                                                                     sak::ui::kStatusColorSuccess));
        m_phaseLabel->setText(QStringLiteral("\u2B07 ") + description);  // v
        break;
    case UupIsoBuilder::Phase::ConvertingToISO:
        m_phaseLabel->setStyleSheet(sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold,
                                                                     sak::ui::kStatusColorWarning));
        m_phaseLabel->setText(QStringLiteral("\u23F3 ") + description);  // [...]
        break;
    case UupIsoBuilder::Phase::Completed:
        m_phaseLabel->setStyleSheet(sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold,
                                                                     sak::ui::kStatusColorSuccess));
        m_phaseLabel->setText(QStringLiteral("\u2714 ") + description);  // [x]
        break;
    case UupIsoBuilder::Phase::Failed:
        m_phaseLabel->setStyleSheet(
            sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold, sak::ui::kStatusColorError));
        m_phaseLabel->setText(QStringLiteral("\u2718 ") + description);  // [X]
        break;
    default:
        break;
    }
}

// The bar's text from the bytes: the overall percent moves in whole steps, so the bar read "0%"
// with 0.09 of 8.70 GB down (review 3, X19). Tenths below 1%, as the Linux ISO download shows.
void WindowsISODownloadDialog::onDownloadBytesUpdated(qint64 downloaded, qint64 total) {
    Q_ASSERT(m_downloadProgressBar);
    m_downloadProgressBar->setFormat(LinuxISODownloader::percentText(downloaded, total));
}

void WindowsISODownloadDialog::onProgressUpdated(int overall_percent, const QString& detail) {
    Q_ASSERT(m_downloadProgressBar);
    Q_ASSERT(m_convertProgressBar);
    int download_percent = 0;
    int convert_percent = 0;

    if (overall_percent > kPrepareWeight) {
        download_percent = static_cast<int>(
            ((overall_percent - kPrepareWeight) * sak::kPercentMaxF) / kDownloadWeight);
    }
    download_percent = std::clamp(download_percent, 0, sak::kPercentMax);

    if (overall_percent > (kPrepareWeight + kDownloadWeight)) {
        convert_percent = static_cast<int>(
            ((overall_percent - (kPrepareWeight + kDownloadWeight)) * sak::kPercentMaxF) /
            kConvertWeight);
    }
    convert_percent = std::clamp(convert_percent, 0, sak::kPercentMax);

    if (m_currentPhase == UupIsoBuilder::Phase::PreparingDownload) {
        download_percent = 0;
        convert_percent = 0;
    } else if (m_currentPhase == UupIsoBuilder::Phase::DownloadingFiles) {
        convert_percent = 0;
    } else if (m_currentPhase == UupIsoBuilder::Phase::ConvertingToISO) {
        download_percent = sak::kPercentMax;
    } else if (m_currentPhase == UupIsoBuilder::Phase::Completed) {
        download_percent = sak::kPercentMax;
        convert_percent = sak::kPercentMax;
    }

    if (m_currentPhase != UupIsoBuilder::Phase::DownloadingFiles) {
        m_downloadProgressBar->setFormat(QStringLiteral("%p%"));
    }
    m_downloadProgressBar->setValue(download_percent);
    m_convertProgressBar->setValue(convert_percent);
    m_detailLabel->setText(detail);
}

void WindowsISODownloadDialog::onSpeedUpdated(double download_speed_m_bps) {
    if (download_speed_m_bps > kDownloadSpeedVisibleThresholdMBps) {
        m_speedLabel->setText(
            QString("%1 MB/s").arg(download_speed_m_bps, 0, 'f', kTransferSpeedDisplayPrecision));
    }
}

void WindowsISODownloadDialog::onDownloadComplete(const QString& iso_path, qint64 file_size) {
    Q_ASSERT(m_downloadProgressBar);
    Q_ASSERT(m_convertProgressBar);
    m_downloadedFilePath = iso_path;
    m_isDownloading = false;

    m_downloadProgressBar->setValue(sak::kPercentMax);
    m_convertProgressBar->setValue(sak::kPercentMax);
    m_statusLabel->setText(
        QString("ISO created successfully! (%1)").arg(sak::formatBytes(file_size)));
    m_phaseLabel->setText("Complete!");
    m_phaseLabel->setStyleSheet(
        sak::ui::fontWeightAndColorStyle(sak::ui::kFontWeightBold, sak::ui::kStatusColorSuccess));
    m_speedLabel->clear();
    m_detailLabel->clear();
    m_cancelButton->setEnabled(false);

    // No box here: the Image Flasher announces the finished ISO once, with the offer to flash it
    // (L5, v0.9.3: "ISO Build Complete" was followed by a second "ISO Downloaded").
    Q_EMIT downloadCompleted(iso_path);
    accept();
}

void WindowsISODownloadDialog::onDownloadError(const QString& error) {
    Q_ASSERT(m_statusLabel);
    Q_ASSERT(m_cancelButton);
    m_isDownloading = false;

    m_statusLabel->setText(QString("Error: %1").arg(error));
    resetProgressDisplay();
    m_cancelButton->setEnabled(false);
    setInputsEnabled(true);
    updateStartButton();

    QString guidance = "Please check the detailed converter output and try again.";
    const QString lower = error.toLower();
    if (matchesAny(lower,
                   {QLatin1String("download"),
                    QLatin1String("network"),
                    QLatin1String("aria2"),
                    QLatin1String("internet")})) {
        guidance = "Please check your internet connection and try again.";
    } else if (matchesAny(lower, {QLatin1String("administrator"), QLatin1String("elevated")})) {
        guidance = "Please restart S.A.K. Utility as Administrator and try again.";
    } else if (matchesAny(lower, {QLatin1String("disk space"), QLatin1String("not enough")})) {
        guidance = "Free disk space on the system and output drives, then retry.";
    }

    sak::logError(("Build Error: Failed to create Windows ISO: " + error).toStdString());
    sak::showCriticalLogged(
        this,
        "Build Error",
        QString("Failed to create Windows ISO:\n\n%1\n\n%2").arg(error, guidance));
}

void WindowsISODownloadDialog::onStatusMessage(const QString& message) {
    Q_ASSERT(m_statusLabel);
    m_statusLabel->setText(message);
}

// ============================================================================
// Cancel
// ============================================================================

void WindowsISODownloadDialog::onCancelDownload() {
    Q_ASSERT(m_downloader);
    Q_ASSERT(m_statusLabel);
    auto reply = sak::showQuestionLogged(this,
                                         "Cancel Build",
                                         "Are you sure you want to cancel?\n\n"
                                         "Downloaded files will be preserved so the download "
                                         "can be resumed if you retry the same build.",
                                         QMessageBox::Yes | QMessageBox::No);

    if (reply == QMessageBox::Yes) {
        m_downloader->cancel();
        m_isDownloading = false;
        m_statusLabel->setText("Build cancelled");
        m_phaseLabel->clear();
        resetProgressDisplay();
        m_cancelButton->setEnabled(false);
        setInputsEnabled(true);
        updateStartButton();
    }
}

// ============================================================================
// Helpers
// ============================================================================

void WindowsISODownloadDialog::onBrowseSaveLocation() {
    Q_ASSERT(m_saveLocationEdit);
    QString current = m_saveLocationEdit->text();
    if (current.isEmpty()) {
        current = getDefaultSavePath();
    }

    QString file_path = QFileDialog::getSaveFileName(
        this, "Save Windows ISO", current, "ISO Files (*.iso);;All Files (*.*)");

    if (!file_path.isEmpty()) {
        if (!file_path.endsWith(".iso", Qt::CaseInsensitive)) {
            file_path += ".iso";
        }
        m_saveLocationEdit->setText(QDir::toNativeSeparators(file_path));
    }
}

void WindowsISODownloadDialog::updateStartButton() {
    const bool ready = !m_isDownloading && !m_selectedUpdateId.isEmpty() &&
                       m_languageCombo->currentIndex() >= 0 &&
                       m_editionCombo->currentIndex() >= 0 &&
                       !m_saveLocationEdit->text().trimmed().isEmpty();
    m_startButton->setEnabled(ready);
}

// Fix batch 5 (F): a failed build left both bars where it stopped, and a refused retry showed
// them so: Start's checks come before the reset it makes.
void WindowsISODownloadDialog::resetProgressDisplay() {
    m_downloadProgressBar->setValue(0);
    m_downloadProgressBar->setFormat(QStringLiteral("%p%"));
    m_convertProgressBar->setValue(0);
    m_convertProgressBar->setFormat(QStringLiteral("%p%"));
    m_speedLabel->clear();
    m_detailLabel->clear();
}

void WindowsISODownloadDialog::setInputsEnabled(bool enabled) {
    m_archCombo->setEnabled(enabled);
    m_channelCombo->setEnabled(enabled);
    m_fetchBuildsButton->setEnabled(enabled);
    m_buildListWidget->setEnabled(enabled);
    m_languageCombo->setEnabled(enabled);
    m_editionCombo->setEnabled(enabled);
    m_extra_editions_list->setEnabled(enabled && m_extra_editions_list->count() > 0);
    m_saveLocationEdit->setEnabled(enabled);
    m_browseSaveButton->setEnabled(enabled);
}

QString WindowsISODownloadDialog::getDefaultSavePath() {
    // The program's own data\downloads folder: a portable S.A.K. leaves nothing elsewhere on the PC
    // unless the user picks the place (owner ruling 2026-11-11).
    const QString data_root = sak::app_paths::dataRoot();
    if (data_root.isEmpty()) {
        return {};
    }
    return QDir(QDir(data_root).filePath(QStringLiteral("downloads"))).filePath("Windows.iso");
}
