// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFutureWatcher>
#include <QLabel>
#include <QList>
#include <QPair>
#include <QPushButton>
#include <QSpinBox>

class QGridLayout;
class QVBoxLayout;

/**
 * @brief Settings dialog for Image Flasher configuration
 *
 * Allows users to configure Image Flasher behavior including
 * verification mode, buffer size, and other options.
 */
class ImageFlasherSettingsDialog : public QDialog {
    Q_OBJECT

public:
    explicit ImageFlasherSettingsDialog(QWidget* parent = nullptr);
    ~ImageFlasherSettingsDialog() override;

private Q_SLOTS:
    void onAccept();
    void onResetDefaults();
    void onClearDownloadCaches();

private:
    void setupUi();
    void setupUi_generalSection(QVBoxLayout* main_layout);
    void setupUi_performanceSection(QVBoxLayout* main_layout);
    void setupUi_advancedSection(QVBoxLayout* main_layout);
    void setupUi_buttonBar(QVBoxLayout* main_layout);
    void alignFieldColumn();
    void loadSettings();
    void saveSettings();

    // UI Components
    QComboBox* m_validationModeCombo;
    QSpinBox* m_bufferSizeSpin;
    QCheckBox* m_unmountOnCompletionCheck;
    QCheckBox* m_showLargeDriveWarningCheck;
    QSpinBox* m_largeDriveThresholdSpin;
    QSpinBox* m_maxConcurrentWritesSpin;
    QCheckBox* m_enableNotificationsCheck;

    // The form's labels and the grids that hold them, given one label column.
    QList<QWidget*> m_fieldLabels;
    QList<QGridLayout*> m_fieldGrids;

    // Storage
    QLabel* m_cacheInfoLabel;
    QPushButton* m_clearCacheButton;
    // The cache measurement on its worker thread: a member, so closing the dialog drops it.
    QFutureWatcher<QPair<qsizetype, qint64>> m_cache_watcher;

    // Helpers
    void updateCacheInfo();
    void showCacheInfo(qsizetype dir_count, qint64 total_bytes);
    static qint64 calculateCacheSize();
    static QStringList findCacheDirectories();
};
