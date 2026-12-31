// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/uup_dump_api.h"
#include "sak/uup_iso_builder.h"

#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMap>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QString>

class QVBoxLayout;
class WindowsISODownloader;

/**
 * @brief Dialog for downloading Windows ISOs via UUP dump
 *
 * Multi-step wizard UI:
 *   Step 1: Select architecture and release channel, fetch builds
 *   Step 2: Select a build from the list
 *   Step 3: Select language and edition
 *   Step 4: Choose save location and start download + conversion
 *
 * Displays phased progress (download -> conversion) with speed and ETA.
 */
class WindowsISODownloadDialog : public QDialog {
    Q_OBJECT

public:
    explicit WindowsISODownloadDialog(WindowsISODownloader* downloader, QWidget* parent = nullptr);
    ~WindowsISODownloadDialog() override;

    WindowsISODownloadDialog(const WindowsISODownloadDialog&) = delete;
    WindowsISODownloadDialog& operator=(const WindowsISODownloadDialog&) = delete;

    /// As tall as its groups and buttons need, or @p room when that is less (its groups then
    /// scroll). The dialog sizes itself to its screen this way when it is made.
    void fitToHeight(int room);

    /**
     * @brief Get the downloaded ISO file path
     * @return Path to downloaded ISO, empty if not complete
     */
    QString downloadedFilePath() const { return m_downloadedFilePath; }

    /// The edition the list starts on: Pro, else Home, else none (-1), so a list whose first entry
    /// is not an edition ("Microsoft Store Inbox Apps") is not chosen for the person.
    [[nodiscard]] static int defaultEditionIndex(const QStringList& edition_codes);
    /// The edition codes the ISO is built with: the chosen edition, then every further one ticked.
    [[nodiscard]] QStringList selectedEditions() const;
    /// Fill the further-editions list with every edition but the chosen one, keeping the ticks.
    void refreshExtraEditions();

Q_SIGNALS:
    void downloadCompleted(const QString& filePath);

private Q_SLOTS:
    // API result handlers
    void onBuildsFetched(const QList<UupDumpApi::BuildInfo>& builds);
    void onLanguagesFetched(const QStringList& lang_codes,
                            const QMap<QString, QString>& lang_names);
    void onEditionsFetched(const QStringList& editions,
                           const QMap<QString, QString>& edition_names);

    // Build progress handlers
    void onPhaseChanged(UupIsoBuilder::Phase phase, const QString& description);
    void onProgressUpdated(int overall_percent, const QString& detail);
    void onDownloadBytesUpdated(qint64 downloaded, qint64 total);
    void onSpeedUpdated(double download_speed_m_bps);
    void onDownloadComplete(const QString& iso_path, qint64 file_size);
    void onDownloadError(const QString& error);
    void onStatusMessage(const QString& message);

    // UI action handlers
    void onFetchBuildsClicked();
    void onBuildSelected();
    void onLanguageSelected(int index);
    void onBrowseSaveLocation();
    void onStartDownload();
    void onCancelDownload();

private:
    void setupUi();
    void setupUi_formSections(QVBoxLayout* main_layout);
    void setupUi_buildConfig(QVBoxLayout* main_layout);
    void setupUi_buildSelection(QVBoxLayout* main_layout);
    void setupUi_languageEdition(QVBoxLayout* main_layout);
    void setupUi_saveLocation(QVBoxLayout* main_layout);
    void setupUi_progress(QVBoxLayout* main_layout);
    void setupUi_buttons(QVBoxLayout* main_layout);
    /// As tall as its content, or the screen's free area when that is less (the groups scroll).
    void fitToScreen();
    void connectSignals();
    void connectDownloaderSignals();
    void updateStartButton();
    QString getDefaultSavePath();
    void setInputsEnabled(bool enabled);
    /// Both progress bars, their text and the detail and speed beside them, as before a build.
    void resetProgressDisplay();

    WindowsISODownloader* m_downloader;

    // ---- Step 1: Architecture & Channel ----
    QComboBox* m_archCombo;
    QComboBox* m_channelCombo;
    QPushButton* m_fetchBuildsButton;

    // ---- Step 2: Build selection ----
    QListWidget* m_buildListWidget;
    QLabel* m_buildInfoLabel;

    // ---- Step 3: Language & Edition ----
    QComboBox* m_languageCombo;
    QComboBox* m_editionCombo;
    /// Further editions for the same ISO, checkable; the combo's edition is not listed here.
    QListWidget* m_extra_editions_list{nullptr};
    QStringList m_edition_codes;

    // ---- Step 4: Save location ----
    QLineEdit* m_saveLocationEdit;
    QPushButton* m_browseSaveButton;

    // ---- Progress ----
    QLabel* m_statusLabel;
    QLabel* m_phaseLabel;
    QProgressBar* m_downloadProgressBar;
    QProgressBar* m_convertProgressBar;
    QLabel* m_speedLabel;
    QLabel* m_detailLabel;

    // ---- Action buttons ----
    QPushButton* m_startButton;
    QPushButton* m_cancelButton;
    QPushButton* m_closeButton;
    QScrollArea* m_formArea{nullptr};

    // ---- State ----
    QList<UupDumpApi::BuildInfo> m_builds;
    QMap<QString, QString> m_langNames;
    QMap<QString, QString> m_editionNames;
    QString m_selectedUpdateId;
    QString m_downloadedFilePath;
    bool m_isDownloading = false;
    UupIsoBuilder::Phase m_currentPhase = UupIsoBuilder::Phase::Idle;
};
