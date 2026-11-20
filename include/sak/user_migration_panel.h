// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/quick_action_controller.h"

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTableView>
#include <QTextEdit>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <memory>
#include <vector>

class QFrame;
class QGroupBox;
class QProgressBar;

namespace sak {
class LogToggleSwitch;

/**
 * @brief Windows User Migration Panel
 *
 * Provides comprehensive user profile migration and restore functionality:
 * - User-friendly backup wizard with automatic profile scanning
 * - Intelligent folder selection (Documents, Desktop, Pictures, etc.)
 * - Permission handling and elevation when needed
 * - Restore wizard with user mapping and conflict resolution
 * - Detailed operation logging and progress tracking
 *
 * Similar to Application Installation panel but for user data.
 */
class UserMigrationPanel : public QWidget {
    Q_OBJECT

public:
    /**
     * @brief Constructor
     * @param quick_actions Runs the Quick Tools actions (Screenshot Settings, BitLocker Key
     *        Backup); it must outlive the panel
     * @param parent Parent widget
     */
    explicit UserMigrationPanel(QuickActionController& quick_actions, QWidget* parent = nullptr);

    /**
     * @brief Destructor
     */
    ~UserMigrationPanel() override;

    // Disable copy and move
    UserMigrationPanel(const UserMigrationPanel&) = delete;
    UserMigrationPanel& operator=(const UserMigrationPanel&) = delete;
    UserMigrationPanel(UserMigrationPanel&&) = delete;
    UserMigrationPanel& operator=(UserMigrationPanel&&) = delete;

    /** @brief Access the log toggle switch for MainWindow connection */
    [[nodiscard]] LogToggleSwitch* logToggle() const { return m_logToggle; }

    /// Where the BitLocker key picker opens: This PC, as a clsid URL Qt's Windows folder picker
    /// takes (review 3, F36).
    [[nodiscard]] static QUrl keyBackupStartFolder();

Q_SIGNALS:
    void statusMessage(const QString& message, int timeout_ms);
    void logOutput(const QString& message);

private Q_SLOTS:
    // Main actions
    void onBackupSelected();
    void onRestoreBackup();

private:
    /// @brief Configuration for a migration card widget
    struct MigrationCardConfig {
        QString icon;
        QString title;
        QString desc;
        QString btn_text;
        QString btn_style;
        QString tip;
        QString acc;
    };

    void setupUi();
    void createMigrationCards(QWidget* parent, QVBoxLayout* layout);
    QFrame* createMigrationCard(QWidget* parent,
                                const MigrationCardConfig& config,
                                QPushButton*& btn);
    QGroupBox* createQuickToolsSection(QWidget* parent);
    void createQuickActions();
    void onQuickActionClicked(const QString& action_name);
    void onQuickActionFinished(const QuickActionRun& run,
                               const QuickAction::ExecutionResult& result,
                               QuickAction::ActionStatus status);
    /// Tells what a Quick Tool saved and where, or what failed, in a box that does not block.
    void showQuickToolResult(const QuickActionRun& run,
                             const QuickAction::ExecutionResult& result,
                             QuickAction::ActionStatus status);
    /// Asks where @p action_name saves this run; empty (and logged) when the user cancels.
    [[nodiscard]] QString chooseQuickActionOutputFolder(const QString& action_name);
    /// Shows @p warning about the folder chosen for @p action_name. Cancel is the default button,
    /// and true means the person chose to go on.
    [[nodiscard]] bool confirmOutputFolderWarning(const QString& action_name,
                                                  const QString& warning);
    void setupConnections();
    void appendLog(const QString& message);

    // UI Components
    QPushButton* m_backup_button{nullptr};
    QPushButton* m_restore_button{nullptr};
    LogToggleSwitch* m_logToggle{nullptr};

    // Quick action components. The controller is the application's one, shared with the
    // Diagnostics and Network panels and the assistant; this panel reacts only to its own runs.
    QuickActionController& m_quick_actions;
    QHash<QString, QPushButton*> m_action_buttons;
    QProgressBar* m_action_progress_bar{nullptr};
};

}  // namespace sak
