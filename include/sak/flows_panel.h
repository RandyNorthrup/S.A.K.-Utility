// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file flows_panel.h
/// @brief The Workflows sub-tab of the AI panel: the technician's library of workflows (built-in
/// and their own) at the left, the selected workflow at the right, and New workflow, Import...
/// and Export... in the Log footer row of the page that holds it (sak::PanelChrome,
/// FooterRole::Action); as a sub-tab it has no Log switch of its own. Duplicate and Delete act on
/// the selected workflow from its pane's header row.
///
/// Everything it does goes through flow::FlowLibrary: the panel builds no command and starts no
/// process. It keeps only what is its own: the dialogs that ask for a name, a reason or a file,
/// the import review, and the reporting. Its status is its PanelChrome's, shown in the main
/// window's status bar while the sub-tab is: the count ("35 workflows"), the selected workflow's
/// check, and the last action's outcome, an error in the primary until an action succeeds. The
/// panel draws no status row of its own; the one notice it shows is why its own workflows
/// cannot be saved.
///
/// The right pane is a host with one view in it, reached only through showInView(): the web
/// canvas (qrc:/web/flows/, made by FlowWebCanvas, talking to S.A.K. through FlowsBridge) when
/// the web host can show it, else FlowOutlineView, with the plain reason and a Details expander
/// when the canvas was expected. The outline shows first; the web host is asked only after the
/// panel's first paint (its first show, queued), so the tab opens at once and nothing of the web
/// host is loaded for a panel never shown. When the canvas's page is gone (its renderer stopped),
/// the outline is the view again, with a notice and Show canvas, which makes a new canvas (a run
/// that was open is shown on it again). What the canvas changes goes through the same
/// FlowLibrary; its delete reason, the reason when a save removes steps, the import review and the
/// export dialog are this panel's native dialogs, and what a change did is said in the status bar.
///
/// A run started from the canvas (Step by step is Assisted, Run all is Unattended) is one
/// flow::FlowHarnessHost of this panel's: the canvas shows its checklist, evidence and cards, the
/// panel puts its progress in the status bar ("run"), and every high-stakes confirmation and
/// Unattended's up-front questions are this panel's native dialogs.

#pragma once

#include "sak/flow/flow_chat_runs_service.h"
#include "sak/flow/flow_harness_host.h"
#include "sak/flow/flow_library.h"
#include "sak/flow/flow_run_store.h"
#include "sak/flows_bridge.h"

#include <QString>
#include <QStringList>
#include <QWidget>

#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

class FlowsPanelTests;
class QHBoxLayout;
class QJsonObject;
class QLabel;
class QPushButton;
class QShowEvent;
class QTreeWidget;
class QTreeWidgetItem;
class QVBoxLayout;

namespace sak::ai {
class AiElevationHolds;
class AiNativeConfirmDialogPresenter;
}  // namespace sak::ai

namespace sak {

class FlowOutlineView;
class FlowWebCanvas;
class QuickActionController;
struct FlowCanvasAvailability;
struct FlowWebCanvasHost;

/// Where a workflow run gets the AI harness's tool runner: the program's one shared runner (the
/// chat mount owns it; the panel never makes one) and whether that runner serializes mutating
/// calls with a lease manager. Both come from the runner's owner, so the engine's lease
/// check and the runner's own cannot disagree. Asked as each run starts; an empty source or a
/// null runner means none is connected, and every step of the run is refused, plainly.
struct FlowToolRunnerSource {
    /// The runner, or null (not owned; a run watches it through a QPointer).
    std::function<ai::IAiToolRunner*()> runner;
    /// Makes an Unattended session's restore point off the GUI thread and answers once, on it
    /// (UnattendedSessionSeams::create_restore_point_async): the chat host's one
    /// AiRestorePointService, on the AI and flow side's own broker. Empty while nothing is
    /// connected: the restore point fails ("not connected") and the session then asks whether to
    /// go on without one, Stop being the default.
    std::function<void(ai::UnattendedRestorePointDone)> restore_point;
    /// The AI and flow side's own elevated helper (AiToolServiceHost::elevationHolds()), the one
    /// every elevated step of a run goes through: an Unattended run's session takes one hold on it
    /// for the whole run (one UAC prompt, at the start; refreshed, so it never idles out between
    /// steps). Empty while nothing is connected: Run all is refused, plainly. Never
    /// ElevationBroker::sessionBroker() (Partition Manager's helper).
    std::shared_ptr<ai::AiElevationHolds> elevation_holds;
    /// True while the runner has a lease manager; empty means none, and the engine refuses a
    /// call that needs a lease. A separate provider only until H3's families commit lands
    /// AiFamilyToolRunner::hasLeaseManager(); then it is read from the runner itself.
    std::function<bool()> lease_manager_available;
};

/// What a workflow run needs from the program: where runs are kept, how the disks are read, the
/// Unattended session, and the AI harness's tool runner every step runs through. The program's is
/// appRunEnvironment(); tests give temporary folders and readers that touch no disk.
struct FlowRunEnvironment {
    /// The run store (data/flows/runs).
    std::function<std::expected<flow::FlowRunStore, QString>()> open_store;
    flow::FlowDiskReader read_disks;
    /// Makes the Unattended session, its questions asked in native dialogs over @p parent.
    /// Its restore point is made through @p restore_point (FlowToolRunnerSource::restore_point,
    /// read when the restore point is asked for).
    /// Its helper is held through @p elevation (a hold on FlowToolRunnerSource::elevation_holds,
    /// taken when the session first asks for it).
    std::function<std::unique_ptr<ai::UnattendedSession>(
        QWidget* parent,
        std::function<void(ai::UnattendedRestorePointDone)> restore_point,
        std::unique_ptr<ai::UnattendedElevationHold> elevation)>
        make_unattended;
    /// The tool runner; empty until FlowsPanel::connectToolRunner is called.
    FlowToolRunnerSource tool_runner;

    [[nodiscard]] static FlowRunEnvironment appRunEnvironment();
};

/// One of Unattended's up-front questions (danger, restore point, restore point failed) in a
/// native dialog, in the session's own words. Enter (the default button) gives
/// ai::unattendedQuestionDefault(), which is Cancel (stop) unless the prompt asks otherwise and
/// never goes on past a restore-point question; Escape and closing the dialog always cancel.
/// Going on without a restore point is only ever a press of its button.
[[nodiscard]] ai::UnattendedPromptChoice askUnattendedQuestion(QWidget* parent,
                                                               const ai::UnattendedPrompt& prompt);

class FlowsPanel final : public QWidget {
    Q_OBJECT
    friend class ::FlowsPanelTests;
    // The AI panel with the web host (tests/unit/test_ai_panel_web_mount.cpp): reads the tool
    // runner source the chat host connects (m_run_env's tool_runner) for its restore point and
    // the helper's holds.
    friend class AiPanelWebMountTest;

public:
    /// The library tree's columns.
    static constexpr int kNameColumn = 0;
    static constexpr int kCategoryColumn = 1;
    static constexpr int kCheckColumn = 2;
    static constexpr int kLibraryColumnCount = 3;

    /// @p library must not be null.
    explicit FlowsPanel(std::unique_ptr<flow::FlowLibrary> library, QWidget* parent = nullptr);
    ~FlowsPanel() override;

    FlowsPanel(const FlowsPanel&) = delete;
    FlowsPanel& operator=(const FlowsPanel&) = delete;
    FlowsPanel(FlowsPanel&&) = delete;
    FlowsPanel& operator=(FlowsPanel&&) = delete;

    /// The count the status bar shows while the sub-tab is shown: "35 workflows", and how many
    /// files could not be read.
    [[nodiscard]] QString statusSummary() const;

    /// Connects the program's tool runner (FlowToolRunnerSource): the runs started from now on
    /// go through it; an open run keeps the runner it started with.
    void connectToolRunner(FlowToolRunnerSource source);

    /// The Workflows side of runs started from the chat (flow::FlowChatRuns, the chat's
    /// run_workflow and flow_step family), built on the first call over this panel's own library
    /// (the one instance, never a copy) and its run seams: the same run store, disk reader,
    /// action lookup, lease source and Unattended session as a run from this tab. The panel owns
    /// it (it reads the panel's library, so it may not outlive the panel) and stops its runs
    /// before the library goes. A later call with the same @p runner and @p approvals returns the
    /// same object; one with another runner or service is refused, and logged. Only one run at a
    /// time, here or in any chat, may run Unattended: the second is refused, naming the first.
    [[nodiscard]] std::expected<std::reference_wrapper<flow::FlowChatRuns>, QString> chatRuns(
        ai::IAiToolRunner* runner, ai::AiApprovalService& approvals);

    /// The holder of Unattended outside the Workflows engine: the chat host's answer while a turn
    /// of a chat in Unattended runs (its subagents and tool calls included), with that chat's id
    /// and its words ("the chat \"<title>\""); nothing otherwise. Read at every check.
    void setUnattendedHolder(std::function<std::optional<flow::FlowUnattendedHolder>()> holder);
    /// Why a run or a chat's turn in @p mode may not run Unattended now, naming what holds it:
    /// the Workflows tab's run, a chat's workflow run, or a chat's turn (setUnattendedHolder).
    /// Nothing when it may, or when @p mode is not Unattended. @p chat_id is the chat asking;
    /// empty, the Workflows tab. A holder lets the asker through only when both chat ids are
    /// non-empty and equal (a chat and its own workflow run): an empty id never matches anything.
    /// One Unattended execution at a time, program-wide.
    [[nodiscard]] std::optional<QString> unattendedHeldBy(flow::FlowRunMode mode,
                                                          const QString& chat_id = {}) const;

Q_SIGNALS:
    void logOutput(const QString& message);
    /// The panel is going: sent first in its destructor, before its chat runs (chatRuns()) go, so
    /// whatever reaches them through another object lets go while they still exist.
    void chatRunsClosing();

private Q_SLOTS:
    void onNewClicked();
    void onImportClicked();
    void onExportClicked();
    void onDuplicateClicked();
    void onDeleteClicked();
    void onSelectionChanged();

protected:
    void showEvent(QShowEvent* event) override;
    /// Gives the notice the new theme's colors when the theme changes.
    void changeEvent(QEvent* event) override;

private:
    // -- Layout ----------------------------------------------------------
    void setupUi();
    [[nodiscard]] QWidget* createPane(const QString& title, QHBoxLayout** header_row);
    [[nodiscard]] QWidget* createLibraryPane();
    [[nodiscard]] QWidget* createDetailPane();
    /// The bridge and the outline, the view until the canvas replaces it.
    void createView(QVBoxLayout* host_layout);
    /// After the first paint: the canvas when the web host can show it, else the outline stays
    /// (and why, when there is something to say).
    void createCanvas();
    void createCanvasNotice(const FlowCanvasAvailability& why);
    /// Queued from the canvas made as @p generation when its page is gone: the canvas goes, the
    /// outline shows the selection again, and the notice says so with Show canvas. Nothing when
    /// that canvas is already gone or a newer one has replaced it.
    void dropGoneCanvas(quint64 generation, const QString& reason);
    /// The notice that the canvas stopped, above the outline: Show canvas, and @p reason behind
    /// Details when there is one.
    void createCanvasGoneNotice(const QString& reason);
    /// Show canvas: the notice goes and createCanvas() runs again.
    void showCanvasAgain();
    [[nodiscard]] FlowsBridgeHooks bridgeHooks();
    void createFooterActions();
    [[nodiscard]] QPushButton* createButton(const QString& text,
                                            const QString& description,
                                            QWidget* parent);
    void connectButtons();

    // -- The library and the selected workflow ---------------------------
    void populateLibrary(const QString& select_id);
    [[nodiscard]] QTreeWidgetItem* addGroup(const QString& title);
    static void addRow(QTreeWidgetItem* group, const flow::FlowLibraryItem& item);
    void selectWorkflow(const QString& id);
    [[nodiscard]] QString selectedId() const;
    [[nodiscard]] std::optional<flow::FlowLibraryItem> selectedItem() const;
    /// The one place the right pane's view is told what to show: the web canvas's seam.
    void showInView(const QString& id);
    void updateActions();

    // -- The native dialogs, shared by the buttons and the canvas ---------
    [[nodiscard]] std::optional<QString> askDeleteReason(const QString& name);
    [[nodiscard]] std::optional<QString> askSaveReason(const QString& name,
                                                       const QStringList& removed);
    void importWithDialog();
    void exportWithDialog(const QString& id);

    // -- What the buttons do, after their dialogs (the tests call these) -
    bool createWorkflow(const QString& name);
    bool duplicateSelected();
    bool removeSelected(const QString& reason);
    [[nodiscard]] std::optional<flow::FlowBundleReview> reviewImport(const QString& path);
    bool commitImport(const flow::FlowBundleReview& review,
                      const QString& new_id,
                      const QString& file_name);
    bool exportSelectedTo(const QString& path);
    bool exportTo(const flow::FlowLibraryItem& item, const QString& path);

    // -- A workflow run (flows_panel_run.cpp) ------------------------------
    [[nodiscard]] std::expected<void, QString> startRun(const QString& id,
                                                        flow::FlowRunMode mode,
                                                        const QJsonObject& inputs);
    [[nodiscard]] std::expected<void, QString> answerRun(const QString& card,
                                                         const QString& choice,
                                                         const QString& text);
    [[nodiscard]] std::expected<void, QString> cancelRun();
    [[nodiscard]] std::expected<void, QString> abandonRun(const QString& reason);
    [[nodiscard]] flow::FlowHarnessSeams runSeams(flow::FlowRunMode mode);
    /// Why a tab run in @p mode may not start Unattended: another run holds it, or the AI and flow
    /// side's elevated helper is not connected. Nothing for a run that may.
    [[nodiscard]] std::optional<QString> unattendedStartRefusal(flow::FlowRunMode mode) const;
    /// Everything that holds Unattended now: the tab's run (no chat id), each chat's workflow run
    /// and the chat host's holder (setUnattendedHolder), in that order.
    [[nodiscard]] QList<flow::FlowUnattendedHolder> unattendedHolders() const;
    /// Makes the native confirmation dialog and, for Unattended, its session, on first use.
    void prepareRunDialogs(flow::FlowRunMode mode);
    [[nodiscard]] std::optional<QString> openRunStore();
    /// Pushes the run view to the canvas and its progress to the status bar, once per turn of
    /// the event loop however often the run changes.
    void runChanged();
    void pushRun();
    void publishRunStatus();

    // -- Reporting -------------------------------------------------------
    /// Puts the count, the selected workflow's check and the last outcome in the panel's chrome.
    void publishStatus();
    void publishCheck();
    void reportDone(const QString& message);
    void showError(const QString& message);
    void clearError();
    [[nodiscard]] QString standingError() const;

    std::unique_ptr<flow::FlowLibrary> m_library;
    QLabel* m_error{nullptr};
    QTreeWidget* m_tree{nullptr};
    QWidget* m_view_host{nullptr};
    QVBoxLayout* m_view_layout{nullptr};
    /// What the canvas asks of the web host: FlowWebCanvas::defaultHost(), or a test's.
    std::unique_ptr<FlowWebCanvasHost> m_canvas_host;
    /// The canvas's bridge; made before the view and destroyed after it (see ~FlowsPanel).
    std::unique_ptr<FlowsBridge> m_bridge;
    /// The web canvas, when the web host could show it; otherwise null and m_outline is shown.
    std::unique_ptr<FlowWebCanvas> m_canvas;
    FlowOutlineView* m_outline{nullptr};
    /// The canvas is asked for once, on the first show (Show canvas asks again).
    bool m_canvas_requested{false};
    /// Which canvas createCanvas made last; a gone page names its own, so a late word from a
    /// canvas already dropped changes nothing.
    quint64 m_canvas_generation{0};
    /// The notice that the canvas stopped, with Show canvas; null while there is none.
    QWidget* m_canvas_gone_notice{nullptr};
    QPushButton* m_duplicate_button{nullptr};
    QPushButton* m_delete_button{nullptr};
    QPushButton* m_new_button{nullptr};
    QPushButton* m_import_button{nullptr};
    QPushButton* m_export_button{nullptr};
    bool m_problems_logged{false};
    /// The last action's outcome, and whether it failed; empty until the first.
    QString m_outcome;
    bool m_outcome_failed{false};

    /// What a run needs from the program (FlowRunEnvironment::appRunEnvironment, or a test's).
    std::unique_ptr<FlowRunEnvironment> m_run_env;
    std::optional<flow::FlowRunStore> m_run_store;
    /// Made on first use; declared before m_run, which holds them, so they outlive it.
    std::unique_ptr<ai::AiNativeConfirmDialogPresenter> m_confirm;
    std::unique_ptr<ai::UnattendedSession> m_unattended;
    /// The open (or last) run; null before the first.
    std::unique_ptr<flow::FlowHarnessHost> m_run;
    bool m_run_push_queued{false};
    /// The chat's runs (chatRuns()), made on first use, and what they were made with. Declared
    /// last: they go first, while the library, the run store and the session they use are there.
    /// The chat host's holder (setUnattendedHolder); empty: no chat holds Unattended.
    std::function<std::optional<flow::FlowUnattendedHolder>()> m_unattended_holder;
    ai::IAiToolRunner* m_chat_runner{nullptr};
    ai::AiApprovalService* m_chat_approvals{nullptr};
    std::unique_ptr<flow::FlowChatRuns> m_chat_runs;
};

/// The Workflows sub-tab of the running program: the built-ins, the store in the data folder,
/// and S.A.K.'s registered actions (with @p quick_actions') to check every workflow against.
///
/// Ownership is MainWindow's model for every tool panel: the caller keeps the panel in a
/// std::unique_ptr member and @p parent is a widget the caller holds (the AI panel's Workflows
/// page), so the member destroys the panel before the caller's QWidget destructor deletes its
/// children, and a deleted widget has already left its parent's children. The returned owner
/// must therefore be destroyed before @p parent, as a member of the caller is.
[[nodiscard]] std::unique_ptr<FlowsPanel> createAppFlowsPanel(QuickActionController& quick_actions,
                                                              QWidget* parent);

}  // namespace sak
