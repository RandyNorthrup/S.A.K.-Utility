// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QLabel>
#include <QList>
#include <QMainWindow>
#include <QMap>
#include <QProgressBar>
#include <QStatusBar>
#include <QStringList>
#include <QTabWidget>

#include <functional>
#include <memory>
#include <vector>

class QVBoxLayout;

class QFrame;
class QHBoxLayout;
class QKeySequence;
class QPushButton;
class QShortcut;
class QTimer;

// Forward declarations for feature panels (in global namespace)
// -- none needed; all panels now in sak::

namespace sak {

// Forward declarations for feature panels
class ElidingLabel;
class UserMigrationPanel;
class OrganizerPanel;
class PartitionManagerPanel;
class ImageFlasherPanel;
class AppInstallationPanel;
class DiagnosticBenchmarkPanel;
class DetachableLogWindow;
class LogToggleSwitch;
class WifiManagerPanel;
class AdvancedSearchPanel;
class AdvancedUninstallPanel;
class NetworkDiagnosticPanel;
class EmailInspectorPanel;
class OstConverterWidget;
class PanelStatusStrip;
class VulnerabilityPanel;
class RunningWorkExitGuard;
class QuickActionController;
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
class AiAssistantPanel;
#endif

/**
 * @brief Main application window for S.A.K. Utility
 *
 * Provides a tabbed interface for all feature modules with integrated
 * progress tracking and status reporting.
 *
 * Thread-Safety: GUI operations must be performed on the main Qt thread.
 * Use Qt signals/slots for cross-thread communication.
 */
class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    /**
     * @brief Construct main window
     * @param parent Optional parent widget
     */
    explicit MainWindow(QWidget* parent = nullptr);

    /**
     * @brief Destructor
     */
    ~MainWindow() override;

    // Disable copy and move (Qt QObject semantics)
    MainWindow(const MainWindow&) = delete;
    MainWindow& operator=(const MainWindow&) = delete;
    MainWindow(MainWindow&&) = delete;
    MainWindow& operator=(MainWindow&&) = delete;

public Q_SLOTS:
    /**
     * @brief Update status bar message
     * @param message Status message to display
     * @param timeout_ms Timeout in milliseconds (0 = permanent). The time runs only while no
     *        modal window is open: a message shown with a message box stays until @p timeout_ms
     *        after the last such window closes.
     */
    void updateStatus(const QString& message, int timeout_ms = 0);

    /**
     * @brief Update progress bar
     * @param current Current progress value
     * @param maximum Maximum progress value
     */
    void updateProgress(int current, int maximum);

    /// @brief Hide the progress bar at once, with no value: the work it showed was refused,
    ///        failed before it ran, or was canceled. The bar is as it is when idle, never at
    ///        100% (updateProgress's end) or busy.
    void resetProgress();

    /// @brief Restore the window if minimized and bring it to the foreground. A second launch
    ///        on the same data folder asks for this (SingleInstanceGuard); a window that was
    ///        never shown (a headless smoke run) is left alone.
    void bringToFront();

private Q_SLOTS:
    void onTabChanged(int index);

private:
    /**
     * @brief Initialize UI components
     */
    void setupUi();
    /// Has the window start on the surface a web page in it needs (see the definition).
    void startOnTheWebPagesSurface();

    /**
     * @brief Create status bar
     */
    void createStatusBar();

    /**
     * @brief Create the elevation indicator and Run-as-Admin status widgets
     */
    void createElevationStatusWidgets();


    /**
     * @brief Create feature panels
     */
    void createPanels();

    void createBackupRestorePanel();
    void createFileManagementPanel();
    void createPartitionManagerPanel();
    void createImageFlasherPanel();
    void createDiagnosticPanel();
    void createEmailToolsPanel();

    /// @brief Create the Application Management composite panel tab
    void createAppManagementPanel();
    void createAppManagementChildPanels(QWidget* app_install_shell,
                                        QWidget* advanced_shell,
                                        QWidget* vulnerability_shell);

    /// @brief Create the Network Management composite panel tab
    void createNetworkManagementPanel();
    /// A wrapper's one Log switch, under its sub-tabs (addLogFooter), wired to the log window.
    void addWrapperLogFooter(QWidget* wrapper, QVBoxLayout* layout);
    /// A status message belongs to the sub-tab that sent it, as it does to a tab.
    void clearStatusWhenSubTabChanges(QTabWidget* sub_tabs);
    /// Shows a message @p panel sent, for @p timeout_ms or the usual time when that is 0, unless
    /// the person has left its page and the progress bar shows no work.
    void showPanelMessage(const QWidget* panel, const QString& message, int timeout_ms);
    /// Clears the status bar's message and says Ready.
    void clearTabStatus();
    void connectLogToggle(LogToggleSwitch* toggle);

    /// @brief Create the About information panel tab
    void createAboutPanel();

    /// @brief Create the Help & Support panel tab
    void createHelpPanel();

    /// @brief Build the Feature Request + Bug Report card row
    QHBoxLayout* createHelpRow_requestsAndBugs(QWidget* parent);

    /// @brief Build the Wiki + Community card row
    QHBoxLayout* createHelpRow_wikiAndCommunity(QWidget* parent);

    /// @brief Build the Discord community card
    QFrame* createCommunityCard(QWidget* parent);

    /// @brief Load splash screen icon into the About panel header
    void loadAboutPanelIcon(QLabel* icon_label);

    /// @brief Register all tool tabs as lazy placeholders (built on first activation).
    void registerLazyToolTabs();

    /// @brief Add a lightweight placeholder tab for a not-yet-built tool panel.
    void addLazyPlaceholder(const char* title, const char* tooltip, const char* icon_path);

    /// @brief Build (if needed) the tool panel occupying a lazy tab slot.
    void materializeTab(int slot);

    /// @brief Construct every tool tab for a complete non-interactive gate.
    void materializeAllToolTabs();

    /// @brief Finish an in-place lazy tab without moving its populated widget tree.
    void finishInPlaceLazyTab(int slot,
                              QWidget* placeholder,
                              int tab_count_before,
                              qint64 elapsed_ms);

    /// @brief Connect the tab-change/log-window routing that must exist once.
    void setupLogRouting();

    /// @brief Connect one panel's log output and toggle to the shared log window.
    ///        Must run after the panel's tab occupies its final slot.
    template <typename PanelT>
    void connectPanelLog(PanelT* panel);

    // Per-tab signal + log wiring, invoked when each lazy tab is materialized.
    void wireBackupPanel();
    void wireFileManagementPanels();
    void wirePartitionPanel();
    void connectPartitionManagerNavigation();
    void wireImageFlasherPanel();
    void wireDiagnosticPanel();
    void wireEmailPanels();
    void wireAppManagementPanels();
    void wireNetworkPanels();
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    /// @brief Construct the AI Assistant panel and add it as the last tab.
    void createAiAssistantPanelTab(int slot);
    void wireAiPanel();
#endif

    /// @brief Show the status of the panel or sub-tab on screen (sak::PanelChrome) in the status
    ///        bar, in place of "Ready".
    void updatePanelStatus();

    /// @brief Show or hide one of the status bar's own (non-permanent) items without showing it
    ///        over a timed message: the bar shows it again when the message goes.
    void setStatusItemVisible(QWidget* item, bool visible);

#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    /// @brief True when the AI Assistant main tab is selected.
    [[nodiscard]] bool isAiAssistantPanelActive() const;

    /// @brief Show AI token/run details only while the AI Assistant tab is active.
    void updateAiStatusBarVisibility();
#endif

    /// @brief Create an application-wide window shortcut and remember it for yielding.
    QShortcut* addWindowShortcut(const QKeySequence& sequence);

    /// @brief Disable each window shortcut whose sequence the focused panel binds itself, and
    ///        re-enable the rest, so a panel's own shortcut wins while focus is inside it.
    void yieldShortcutsToFocusedPanel(const QWidget* focus);

    /// @brief The status bar's Theme button: System, Light or Dark (sak::ui::ThemePreference).
    void createThemeSelector();

    /// @brief Show the saved preference on the Theme button and check it in its menu.
    void refreshThemeButton();

    /// @brief Find the main tab index containing this panel widget
    [[nodiscard]] int findPanelTabIndex(QWidget* panel) const;

    /**
     * @brief Create keyboard shortcuts for accessibility
     */
    void createKeyboardShortcuts();

    /// @brief Ctrl+1..9, Ctrl+0, Ctrl+Shift+1..5 and Ctrl+(Shift+)Tab for the main tabs.
    void createTabNavigationShortcuts();

    /**
     * @brief Load window state from settings
     */
    void loadWindowState();

    /**
     * @brief Save window state to settings
     */
    void saveWindowState();

    /// @brief Append a log line and show it if the tab is active
    void appendLogIfActive(int tab_idx, const QString& formatted);

    /// @brief Hide the progress bar if it has reached maximum
    void hideProgressBarIfComplete();

    /// @brief Whether the progress bar is showing work that has not finished
    [[nodiscard]] bool progressShowsRunningWork() const;

    /// @brief Start the timed status message's time, unless a modal window is open: it then
    ///        starts when the last one closes.
    void startStatusMessageTime();

    /// @brief Apply chevron icons to the tab bar scroll buttons
    void applyTabBarChevrons();
    /// @brief Draws every tab's icon again in the current theme's drawing of it.
    void refreshTabIcons();

protected:
    /// Watches the application for modal windows opening and closing (startStatusMessageTime).
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void moveEvent(QMoveEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    /// @brief A tool tab that constructs its panel(s) lazily on first activation.
    struct LazyTab {
        std::function<void()> build;  ///< Constructs panel(s) in place or as a last tab.
        std::function<void()> wire;   ///< MainWindow-level wiring; runs after the tab is in place.
        bool in_place{false};         ///< Populate the existing placeholder without moving it.
        bool built{false};
    };

    // Central widget - tab container
    QTabWidget* m_tab_widget{nullptr};

    // Set at the very start of ~MainWindow. The unique_ptr tool panels are freed
    // in the member-destruction phase, but the tab widgets are raw QObject
    // children freed later in the base destructor; as they tear down they emit
    // currentChanged, whose status-bar handlers would otherwise dereference the
    // already-freed panels (via findPanelTabIndex). The handlers check this flag
    // and do nothing once teardown has begun.
    bool m_shutting_down{false};

    // Lazy tool-tab registry; index is aligned with the tab slot it occupies.
    std::vector<LazyTab> m_lazyTabs;
    bool m_lazyDefaultBuilt{false};
    int m_slotImageFlasher{-1};
    int m_slotDiagnostic{-1};
    int m_slotAppManagement{-1};

    // The application's one quick-action controller (createAppQuickActionController), shared by
    // the Backup and Restore, Diagnostics and Network panels and the assistant. The panels hold
    // references, so it is declared first and destroyed after them; the assistant shares
    // ownership because its panel can outlive this window while its workers drain. The
    // controller owns the elevated helper those actions use and shuts it down when destroyed.
    std::shared_ptr<QuickActionController> m_quick_actions;

    // Feature panels
    std::unique_ptr<UserMigrationPanel> m_user_migration_panel;
    std::unique_ptr<OrganizerPanel> m_organizer_panel;
    std::unique_ptr<PartitionManagerPanel> m_partition_manager_panel;
    std::unique_ptr<AppInstallationPanel> m_app_installation_panel;
    std::unique_ptr<VulnerabilityPanel> m_vulnerability_panel;
    std::unique_ptr<ImageFlasherPanel> m_image_flasher_panel;
    std::unique_ptr<DiagnosticBenchmarkPanel> m_diagnostic_benchmark_panel;
    std::unique_ptr<WifiManagerPanel> m_wifi_manager_panel;
    std::unique_ptr<AdvancedSearchPanel> m_advanced_search_panel;
    std::unique_ptr<AdvancedUninstallPanel> m_advanced_uninstall_panel;
    std::unique_ptr<NetworkDiagnosticPanel> m_network_diagnostic_panel;
    std::unique_ptr<EmailInspectorPanel> m_email_inspector_panel;
    std::unique_ptr<OstConverterWidget> m_ost_converter_widget;
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    std::unique_ptr<AiAssistantPanel> m_ai_assistant_panel;
#endif

    // Status bar components
    ElidingLabel* m_status_label{nullptr};
    PanelStatusStrip* m_panel_status_strip{nullptr};
#if defined(SAK_ENABLE_AI_ASSISTANT) && SAK_ENABLE_AI_ASSISTANT
    ElidingLabel* m_ai_status_label{nullptr};
#endif
    QWidget* m_elevation_label{nullptr};
    QPushButton* m_theme_button{nullptr};
    QProgressBar* m_progress_bar{nullptr};
    // The bar's current message is about work the progress bar shows running, so it has no
    // timeout and goes when that work ends.
    bool m_status_message_is_work{false};
    // A timed message's own clock, which stands still while a modal window is open; and the time
    // the message on the bar is given, 0 when it has none.
    QTimer* m_status_message_timer{nullptr};
    int m_status_message_timeout_ms{0};

    // Asks before closing or relaunching while long work runs (child of this window).
    RunningWorkExitGuard* m_exit_guard{nullptr};

    // Application-wide shortcuts (tab navigation, log toggle) and the focus tracking that
    // makes each one step aside while the focused panel binds the same sequence.
    QList<QShortcut*> m_window_shortcuts;
    QMetaObject::Connection m_focus_connection;

    // Shared log window
    DetachableLogWindow* m_logWindow{nullptr};

    // Per-panel log storage for tab-aware log switching
    QMap<int, QStringList> m_panelLogs;
};

}  // namespace sak
