// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_harness_host.h
/// @brief One standalone workflow run from the Workflows tab: the runner (FlowRunner) and the
/// program around it (IFlowRunHost) over the AI harness's own path, so a workflow step and a chat
/// request are judged, asked about, run and logged the same way. There is ONE execution path: the
/// AI harness's tool runner (IAiToolRunner, ai_tool_runner.h), injected at construction. The host
/// never runs anything itself and never reaches a broker, a registry, a dispatcher or a planner.
///
///  - judge(): the step becomes the harness's tool call (the flow tool's name is the harness
///    tool's, its arguments the real substituted ones), and the runner's prepare() reads it: its
///    AiPermissionQuery (the author's risk can only raise it, flowRaiseToAuthorRisk) and its
///    approval subject go to AiApprovalService::request. Allow runs; ask opens the service's
///    approval (its approvalRequested card, the same payload the chat shows); deny refuses, and
///    so does a call prepare() refuses. A catastrophic step and a step that leads to a UAC prompt
///    are high-stakes: the service shows them only in the host's native dialog
///    (IAiNativeConfirmPresenter) and the page's card cannot answer them. An answer is judged
///    again: by the service when it is given, and after a new prepare() when the runner asks
///    after it.
///  - Provenance: a step of a compiled-in built-in whose command is byte for byte the one the
///    built-in manifest pins (and fills no ${input}) carries that pin on its AiPermissionQuery
///    (FlowHarnessSeams::provenance), and the engine checks it against the build's own pin and
///    the command text the runner's prepare() read. An honored pin lets the step skip only the
///    obfuscation and indirection check; nothing else changes, and the author's catastrophic is
///    never lifted (flowRaiseToAuthorRisk).
///  - Assisted (Step by step) asks before every step. A step the engine would allow outright
///    still gets a card of the host's own, with the same choices less any "for this session"
///    one: a command never gets one (D-C7), and neither does a workflow step.
///  - Unattended (Run all) starts through ai::UnattendedSession: its one danger question and
///    its restore-point question, natively and up front, then no per-step question. A
///    catastrophic step is refused with a one-line notice and skipped "refused in Unattended"
///    (the runner's rule), and the finish lists it. The danger question lists every package step
///    of the run (its title, its package operation and the packages when the step names them); a
///    package step not on that list is refused (kFlowUnlistedPackageRefusal).
///  - A package step's stated intent (what the package guard reads as the user's request) in a
///    run the technician started is that start and that step alone: the step's own title and
///    body and the run-start marker naming the workflow (flowPackageIntent). Never model text,
///    never another step's words.
///  - run(): an approved step goes to IAiToolRunner::run. A call run() refuses never settles
///    through the runner: the host settles it itself (aiToolRefusedSettlement) and the step
///    fails. Every call settles exactly once (output, error, cancelled, interrupted) and its
///    settlement becomes the step's FlowActionResult; a second settlement of one call is logged,
///    counted (duplicateSettlements) and dropped. cancel() is the runner's cancel.
///  - The change log (FlowChangeLog, runs/<run-id>/changes.jsonl) has one writer: the host's
///    IAiToolSettlementObserver, registered with the runner for the host's life. It sees every
///    settlement before settled() and records each one of THIS run's calls (matched by call id)
///    that changes the PC and started. A step the technician does, a question, a refusal and
///    another run's call never write it.
///  - verifyPin(): FlowRunner asks it synchronously, just before it runs a pinned step. The host
///    never reads disks on the GUI thread: a run with a pinned step reads them off it
///    (FlowDiskReader) before each moment that can lead to a step running (the start, every
///    answer, every settle), holds what it hands the runner until the read is back, and
///    verifyPin() compares the pin with that read (checkFlowPin). A read older than
///    kFlowPinReadMaxAgeMs, or one from before the last step ran, refuses the step.
///  - ask(): every question becomes a card of the run view (an input, a step the technician did,
///    a check with its evidence box, a decision whose choices are its ways out); its answer goes
///    to FlowRunner::answer.
///  - A run the AI drives (FlowRunDriver::Ai, started from the chat, flow_chat_runs_service.h)
///    asks its approvals on the program's one approval service (FlowHarnessSeams::approvals),
///    whose card the chat shows, and a step the engine allows outright runs as an allowed chat
///    tool call does: no card of the host's own, which no chat could answer.
///  - stopUnwatched(): the chat stopped or went away, so nobody can answer any more. The run is
///    cancelled and its always-run steps are judged by the engine with no card opened: a step it
///    allows outright runs; a step that needs an approval or a question is skipped unasked,
///    "skipped: the run was stopped before it could ask" (kFlowStoppedBeforeAskReason), and its
///    row in the run record says so.
///  - A running call's progress note (the runner's noteReported) is kept, the latest one, for
///    THIS run's calls only (matched by call id, as the change log's writer matches them), shown
///    as the running step's "note" in the run view, and dropped when the call settles.
///
/// No runner yet: the contract has no stand-in for "not connected", so a host made without one
/// refuses every step, plainly (kFlowToolRunnerNotConnected), in one place (connectedRunner()),
/// and nothing reaches the PC.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/ai_artifact_store.h"
#include "sak/ai/ai_unattended_session.h"
#include "sak/ai/approval/ai_approval_service.h"
#include "sak/ai/approval/ai_native_confirm_presenter.h"
#include "sak/ai/tools/ai_tool_runner.h"
#include "sak/flow/flow_builtin_manifest.h"
#include "sak/flow/flow_change_log.h"
#include "sak/flow/flow_lint.h"
#include "sak/flow/flow_runner.h"
#include "sak/partition_manager_types.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

class FlowHarnessHostTests;

namespace sak::flow {

/// The disks of this PC as the inventory read them, or why the read failed.
using FlowDiskRead = std::expected<PartitionInventory, QString>;
/// Reads the disks off the GUI thread and calls @p done back on it with what it read. The
/// program's is appFlowDiskReader(); tests give one that reads no disk.
using FlowDiskReader = std::function<void(std::function<void(FlowDiskRead)> done)>;
/// Opens the change log of run @p run_id (its folder in the run store).
using FlowChangeLogOpener =
    std::function<std::expected<FlowChangeLog, QString>(const QString& run_id)>;

/// A disk read older than this does not vouch for a pinned step.
inline constexpr qint64 kFlowPinReadMaxAgeMs = 30'000;
/// Answers and results held while the disks are read; more are refused.
inline constexpr int kFlowMaxHeldDeliveries = 64;
/// Why every step of a run is refused when the host has no tool runner.
inline constexpr QLatin1StringView kFlowToolRunnerNotConnected{
    "the tool runner is not connected yet"};
/// Why Unattended refuses a package step its danger question did not list.
inline constexpr QLatin1StringView kFlowUnlistedPackageRefusal{
    "refused in Unattended: this package step was not listed when Unattended was turned on; run "
    "it Step by step"};
/// The run-start marker of a package step's stated intent; %1 is the workflow's name.
inline constexpr QLatin1StringView kFlowRunStartMarker{
    "Run start: the technician started the workflow \"%1\" from the Workflows tab."};

/// The stated intent of a package step the technician's run reaches: @p title, @p body (when
/// there is one) and the run-start marker for @p flow_name, one per line.
[[nodiscard]] QString flowPackageIntent(const QString& title,
                                        const QString& body,
                                        const QString& flow_name);

/// What a stopped call is told when the run is cancelled without a reason.
inline constexpr QLatin1StringView kFlowRunStoppedReason{"the technician stopped the workflow run"};
/// The reason of a step an unwatched run skipped because it needed someone to answer.
inline constexpr QLatin1StringView kFlowStoppedBeforeAskReason{
    "skipped: the run was stopped before it could ask"};
/// How a step's change is recorded as approved when the engine allowed it outright in a run the
/// AI drives, or in a run nobody watches: nothing was asked.
inline constexpr QLatin1StringView kFlowAllowedUnasked{"allowed by S.A.K.'s policy; nothing asked"};

/// The harness tool call a step is (its arguments in the shape the harness tool of the same
/// name takes): exactly what the host's judge() hands the tool runner's prepare().
[[nodiscard]] ai::OpenAIFunctionCall flowToolCall(const FlowActionRequest& request);

/// Where the files a run's steps make go (a download, an offline bundle, an app action's report):
/// the store for run @p run_id, or null when none can be kept (a step that must write a file is
/// then refused by its tool family).
using FlowRunArtifacts =
    std::function<std::shared_ptr<const ai::IAiArtifactStore>(const QString& run_id)>;

/// The chat row an approval card of a chat run belongs to: the run's workflow item and the turn
/// of its open call.
struct FlowApprovalRow {
    QString item_id;
    std::optional<QString> turn_id;
};

/// Why @p pin (disk_number, model, size_bytes, placeholders filled) does not name a disk a step
/// may touch in @p inventory, or nothing. The disk under that number must have exactly that
/// model and size, and must be a target resolveFlashTarget (app_mutating_actions.h) accepts:
/// never the system or boot disk, never one that hosts the running Windows, a read-only disk or
/// a pool member, and never from an inventory that reported warnings.
[[nodiscard]] std::expected<void, QString> checkFlowPin(const QJsonObject& pin,
                                                        const PartitionInventory& inventory);

/// The program's disk reader: StorageInventoryWorker::scanCurrentSystem(false, cancel) on a
/// worker thread (never asking for elevation), its result queued back to the GUI thread.
[[nodiscard]] FlowDiskReader appFlowDiskReader();

/// What a run needs from the program around it.
struct FlowHarnessSeams {
    /// Persists the run after every change (FlowRunStore::save).
    FlowRunSaver saver;
    FlowChangeLogOpener change_log;
    FlowDiskReader read_disks;
    /// S.A.K.'s actions, for the risk class of an S.A.K. action step.
    FlowActionLookup action_lookup;
    /// The session an Unattended run starts (not owned; must outlive the host). Null: Unattended
    /// is not available.
    ai::UnattendedSession* unattended{nullptr};
    /// The native dialog for high-stakes questions (not owned; must outlive the host). Null: a
    /// high-stakes step is refused.
    ai::IAiNativeConfirmPresenter* presenter{nullptr};
    /// Whether a lease manager serializes mutating calls; empty means none, and a call that
    /// needs a lease is refused.
    std::function<bool()> lease_manager_available;
    /// The program's one approval service (not owned; must outlive the host), for a run started
    /// from the chat: its cards are the chat's, and the chat's presenter shows the native ones.
    /// Null: a run of the Workflows tab, which asks on an approval service of its own whose
    /// cards are the run view's.
    ai::AiApprovalService* approvals{nullptr};
    /// The chat row each approval card names; empty: the step's own request id (no chat row).
    std::function<FlowApprovalRow()> approval_row;
    /// The store the run's files go to: the program's is the run's own folder under the run
    /// store (ai::AiRunArtifactStore over FlowRunStore::root()). Empty: none, and a step that
    /// writes a file is refused by its tool family.
    FlowRunArtifacts artifacts;
    /// The provenance a step of this run may carry (flowRunProvenance: a compiled-in built-in's
    /// pinned command). Empty: no step of the run carries any, and every step is judged exactly
    /// as a chat call.
    FlowStepProvenance provenance;
};

/// One card of the run view: a question of the runner's, or an approval.
struct FlowRunCard {
    enum class Kind : std::uint8_t {
        Input,
        Evidence,
        Check,
        Choice,
        Approval,
    };
    /// What the page's run_answer names: the service's approval id for its approval, the
    /// runner's question id otherwise.
    QString id;
    Kind kind{Kind::Evidence};
    QString node_id;
    QString title;
    QString text;
    /// The answers offered (choice id, label); an input without choices takes a value instead.
    QList<ai::AiApprovalChoice> choices;
    /// Only the native dialog answers it (D-C27).
    bool native{false};
    /// Why the last answer was not taken; empty when there was none.
    QString error;
    QString policy_class;
    QString question_id;
    QString request_id;
    QString approval_id;  ///< the service's approval; empty for a card of the host's own
    /// Approval: the payload the chat's approval card has (approvalRequested).
    ai::AiApprovalRequestedEvent event;
};

class FlowHarnessHost final
    : public QObject
    , public IFlowRunHost
    , public ai::IAiToolSettlementObserver {
    Q_OBJECT
    friend class ::FlowHarnessHostTests;

public:
    /// @p tool_runner is the AI harness's tool runner every step of the run goes through (not
    /// owned; the host watches its settlements for as long as both live). Null: no runner is
    /// connected, and every step is refused.
    FlowHarnessHost(ai::IAiToolRunner* tool_runner,
                    FlowHarnessSeams seams,
                    QObject* parent = nullptr);
    ~FlowHarnessHost() override;
    FlowHarnessHost(const FlowHarnessHost&) = delete;
    FlowHarnessHost& operator=(const FlowHarnessHost&) = delete;
    FlowHarnessHost(FlowHarnessHost&&) = delete;
    FlowHarnessHost& operator=(FlowHarnessHost&&) = delete;

    /// Start @p doc (FlowLibrary::runnable). Unattended first asks its up-front questions
    /// through the Unattended session (UnattendedSession::beginAsync: the danger question, the
    /// restore-point question, and the restore point itself, made off the GUI thread); declining
    /// them, or no session, refuses the run. An answer given at once is this call's result; one
    /// that comes later (the restore point is being made) leaves the run starting (isStarting())
    /// and either starts it then or refuses it with startRefused(). The run opens only once
    /// Unattended is on: no step runs before.
    [[nodiscard]] std::expected<void, QString> start(const FlowDoc& doc, const FlowRunStart& start);
    /// The page's answer to card @p card_id: refused when there is no such card, the choice was
    /// not offered, or the card is native-only. A refusal the runner gives is put on the card.
    [[nodiscard]] std::expected<void, QString> answerCard(const QString& card_id,
                                                          const QString& choice_id,
                                                          const QString& text);
    /// The native dialog's answer to approval @p approval_id.
    void decideNative(const QString& approval_id, const QString& choice_id);
    /// Stop the run: open approvals are withdrawn, open steps skipped, the always-run steps run.
    void cancelRun(const QString& reason);
    /// Close an unfinished run on purpose; a reason is required.
    [[nodiscard]] std::expected<void, QString> abandonRun(const QString& reason);
    /// Stop a run nobody watches any more (its chat stopped or went away): cancelRun(), and from
    /// now on nothing is asked of anyone. A step the engine allows outright may still run; one
    /// that needs an answer is skipped with kFlowStoppedBeforeAskReason.
    void stopUnwatched(const QString& reason);

    [[nodiscard]] const FlowRun& currentRun() const { return m_runner.run(); }
    [[nodiscard]] bool isOpen() const;
    /// An Unattended start waits for its questions or its restore point; the run is not open yet.
    [[nodiscard]] bool isStarting() const { return m_starting; }
    [[nodiscard]] FlowRunMode mode() const { return m_mode; }
    [[nodiscard]] const QString& runId() const { return m_run_id; }
    [[nodiscard]] const QString& flowName() const { return m_flow_name; }
    /// False once stopUnwatched() was called.
    [[nodiscard]] bool watched() const { return !m_unwatched; }
    [[nodiscard]] const QList<FlowRunCard>& cards() const { return m_cards; }
    /// Settlements of this run's calls the host saw a second time and dropped; zero while the
    /// runner keeps its contract.
    [[nodiscard]] qsizetype duplicateSettlements() const { return m_duplicate_settlements; }
    /// The run view's state: the "run" of a run_event push.
    [[nodiscard]] QJsonObject viewJson() const;

    // -- IFlowRunHost ----------------------------------------------------
    [[nodiscard]] FlowVerdict judge(const FlowActionRequest& request) override;
    [[nodiscard]] std::expected<void, QString> verifyPin(const FlowActionRequest& request,
                                                         const QJsonObject& pin) override;
    void run(const FlowActionRequest& request) override;
    void cancel(const QString& request_id) override;
    void ask(const FlowQuestion& question) override;

    // -- IAiToolSettlementObserver: the change log's one writer ----------
    void toolCallSettled(const ai::AiToolSettlement& settlement) override;

Q_SIGNALS:
    /// The run, its cards or its notices changed: read viewJson().
    void viewChanged();
    /// A start that was still waiting when start() returned was refused, with why (Unattended
    /// declined, the restore point not made and stop chosen, the start cancelled).
    void startRefused(const QString& reason);

private:
    /// What the host knows of one action of the run, from its first judgement to its result.
    struct Judged {
        FlowActionRequest request;
        /// The harness's tool call the step is (its call id is the request id).
        ai::OpenAIFunctionCall call;
        /// What the runner's prepare() read, the author's risk applied.
        ai::AiToolPreparation preparation;
        ai::AiPermissionJudgement judgement;
        QString policy_class;
        QString approval_id;  ///< the service's pending approval, while there is one
        bool answered{false};
        bool approved{false};
        /// The answer was the service's (its own card), not the host's card.
        bool from_service{false};
        bool human_confirmed{false};
        /// "approval <id>: <choice>" or "unattended session <run id>", for the change log.
        QString approval;
        /// The last judgement lets it run: in Unattended an allow, in Assisted a person's
        /// approval judged again.
        bool runnable{false};
    };

    [[nodiscard]] ai::AiApprovalContext approvalContext() const;
    /// Keeps each step's own title and body; returns the package steps as the Unattended danger
    /// question lists them, their node ids in @p package_steps.
    [[nodiscard]] QStringList readSteps(const FlowDoc& doc, QSet<QString>* package_steps);
    /// The runner, or why there is none: the one place a missing runner refuses a step.
    [[nodiscard]] std::expected<ai::IAiToolRunner*, QString> connectedRunner() const;
    /// What @p request's call runs with; its user_message is the step's stated intent.
    [[nodiscard]] ai::AiToolCallContext callContext(const FlowActionRequest& request) const;
    /// What the package guard reads as the request for @p request (flowPackageIntent for a
    /// package step of the technician's run; the run's own message otherwise).
    [[nodiscard]] QString intentFor(const FlowActionRequest& request) const;
    /// Why Unattended refuses @p request, a package step its danger question did not list.
    [[nodiscard]] std::optional<QString> unlistedPackageRefusal(
        const FlowActionRequest& request) const;
    /// The runner's reading of @p judged's call with the author's risk applied, or why it may
    /// not run at all.
    [[nodiscard]] std::expected<ai::AiToolPreparation, QString> prepare(const Judged& judged,
                                                                        bool human_confirmed) const;
    /// The pinned provenance @p request's command carries (FlowHarnessSeams::provenance), or none.
    [[nodiscard]] ai::AiCommandProvenance provenanceOf(const FlowActionRequest& request) const;
    [[nodiscard]] FlowVerdict firstJudgement(Judged& judged);
    [[nodiscard]] FlowVerdict judgeAgain(Judged& judged);
    [[nodiscard]] static FlowVerdict verdictOf(const Judged& judged);
    /// The approval request of @p judged's call, on the chat row when the run has one.
    [[nodiscard]] ai::AiApprovalRequest approvalRequest(const Judged& judged) const;
    /// The engine's verdict on @p query with the run's mode and session, no card opened.
    [[nodiscard]] ai::AiPermissionJudgement engineJudgement(
        const ai::AiPermissionQuery& query) const;
    /// Unattended asks nothing during a run: a verdict that would ask refuses the step.
    void unattendedJudgement(Judged& judged);
    /// Settles this run's open approvals as cancelled, and only this run's: the program's one
    /// service also holds the chat's own cards.
    void cancelApprovals(const QString& reason);

    [[nodiscard]] FlowRunCard approvalCard(const FlowQuestion& question) const;
    [[nodiscard]] FlowRunCard questionCard(const FlowQuestion& question) const;
    /// The engine allowed step @p request_id outright: no card of the service's is open for it.
    [[nodiscard]] bool allowedOutright(const QString& request_id) const;
    /// Approves @p card's step for the runner without a card: the engine allowed it outright in a
    /// run nobody can be shown a card of the host's own (the AI drives it, or nobody watches).
    void approveUnasked(const FlowRunCard& card);
    /// What an unwatched run does with @p question: runs a step the engine allows outright, and
    /// skips anything that needs an answer.
    void askUnwatched(const FlowQuestion& question);
    [[nodiscard]] std::expected<void, QString> answerApproval(const FlowRunCard& card,
                                                              const QString& choice_id,
                                                              const QString& text);
    void onApprovalRequested(const ai::AiApprovalRequestedEvent& event);
    void onApprovalSettled(const ai::AiApprovalOutcome& outcome);
    /// The step whose open approval is @p approval_id; null when none of this run's is.
    [[nodiscard]] Judged* judgedOfApproval(const QString& approval_id);
    /// The service's answer @p outcome to @p judged's approval, kept for the judgement after it.
    static void recordServiceAnswer(Judged& judged, const ai::AiApprovalOutcome& outcome);
    /// Gives the runner the approval decision on @p card (approve or decline), queued.
    void deliverApproval(const FlowRunCard& card, bool approved, const QString& text);
    void deliverAnswer(const FlowRunCard& card, const FlowAnswer& answer);
    void removeCard(const QString& card_id);

    /// The request of this run's call @p call_id; nothing for another run's call.
    [[nodiscard]] std::optional<QString> requestOfCall(const QString& call_id) const;
    /// True the first time @p call_id is put in @p seen; a second time is logged, counted and
    /// refused.
    [[nodiscard]] bool firstSettlement(QSet<QString>* seen,
                                       const QString& call_id,
                                       const char* what);
    /// Settles a call the runner never accepted (refused before or by run()), from the event loop.
    void settleRefused(const ai::AiToolRunRequest& request, const QString& reason);
    /// The one result point: @p settlement of one of this run's calls becomes its step's result,
    /// handed to the runner once.
    void finishCall(const ai::AiToolSettlement& settlement);
    /// Keeps @p text as the latest progress note of this run's running call @p call_id.
    void onNoteReported(const QString& call_id, const QString& text);
    /// The latest progress note of each running step, by node id.
    [[nodiscard]] QHash<QString, QString> stepNotes() const;
    [[nodiscard]] static bool changesThePc(const ai::AiToolSettlement& settlement);
    void logChange(const Judged& judged, const ai::AiToolSettlement& settlement);
    [[nodiscard]] QString targetOf(const FlowActionRequest& request) const;

    /// Runs @p step now, or after a fresh disk read when the run has a pinned step and the last
    /// read no longer vouches for one.
    void deliver(std::function<void()> step);
    void readDisks();
    void onDisksRead(FlowDiskRead read);
    [[nodiscard]] bool disksFresh() const;

    void onRunChanged();
    void closeRunIfDone();
    /// The Unattended session's answer to start(): opens the run, or refuses it.
    void unattendedStarted(const ai::UnattendedStart& began,
                           const FlowDoc& doc,
                           const FlowRunStart& start,
                           const QSet<QString>& package_steps);
    /// The run opens: the runner starts it from the event loop.
    void openRun(const FlowDoc& doc, const FlowRunStart& start);
    void endUnattended();
    void addNotice(const QString& text);

    /// Not owned; null when no runner is connected (or it has gone).
    QPointer<ai::IAiToolRunner> m_tool_runner;
    FlowHarnessSeams m_seams;
    /// A Workflows-tab run's own approval service; a chat run asks on m_seams.approvals.
    ai::AiApprovalService m_own_approvals;
    /// The service this run asks on: m_seams.approvals, or m_own_approvals (never null).
    ai::AiApprovalService* m_approvals;
    FlowRunner m_runner;
    bool m_started{false};
    /// An Unattended start waits on the session (beginAsync); and why the latest start was
    /// refused, when it was.
    bool m_starting{false};
    /// start() has returned: an outcome now is reported through startRefused() and viewChanged().
    bool m_start_returned{false};
    std::optional<QString> m_start_refusal;
    FlowRunMode m_mode{FlowRunMode::Assisted};
    QString m_run_id;
    /// This run's files (FlowHarnessSeams::artifacts), in every call's context; null when none.
    std::shared_ptr<const ai::IAiArtifactStore> m_artifacts;
    QString m_user_message;
    QString m_flow_name;
    FlowRunDriver m_driver{FlowRunDriver::Technician};
    /// Each step's own title and body, by node id, as the workflow has them.
    QHash<QString, std::pair<QString, QString>> m_step_text;
    /// The package steps the Unattended danger question listed, by node id.
    QSet<QString> m_listed_package_steps;
    QString m_restore_point;
    /// Every action of this run judged so far, by request id. A run takes each step once, so
    /// these are bounded by the run's steps.
    QHash<QString, Judged> m_judged;
    /// This run's calls handed to the runner or settled as refused: call id to request id.
    QHash<QString, QString> m_calls;
    /// The calls whose result went to the runner, and the calls the change log has seen.
    QSet<QString> m_finished;
    QSet<QString> m_observed;
    /// The latest progress note of this run's calls still running: call id to note (redacted).
    QHash<QString, QString> m_notes;
    qsizetype m_duplicate_settlements{0};
    /// The run's cancel route, in every call's context.
    ai::CancellationToken m_cancel;
    QString m_stop_reason;
    QHash<QString, QJsonObject> m_pins;
    /// The service's approval cards as it opened them, by approval id (at most
    /// kAiMaxPendingApprovals are open).
    QHash<QString, ai::AiApprovalRequestedEvent> m_requested;
    QList<FlowRunCard> m_cards;
    QStringList m_notices;
    bool m_has_pins{false};
    /// The last disk read and when it came back; empty before the first and after a step ran.
    std::optional<FlowDiskRead> m_disks;
    QElapsedTimer m_disks_read_at;
    bool m_reading{false};
    QList<std::function<void()>> m_held;
    /// A disk read still out when the host goes finds this expired and calls nothing back.
    std::shared_ptr<bool> m_alive{std::make_shared<bool>(true)};
    bool m_closing{false};
    /// stopUnwatched() was called: nothing is asked of anyone any more.
    bool m_unwatched{false};
};

}  // namespace sak::flow
