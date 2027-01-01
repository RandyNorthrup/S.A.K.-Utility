// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_unattended_session.h
/// @brief Unattended Full Access asked once per session, not once per step (owner bug U1).
///
/// The owner's rulings of 2026-11-19 (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md section 0, U1):
///  - Turning Unattended on asks ONE danger question and ONE restore-point question, up front, and
///    holds the elevated helper for the session, so there is at most one UAC prompt (none when
///    S.A.K. is already elevated) and no step of the run waits for somebody at the PC.
///  - While the session is on, a step the policy allows runs without asking: no per-command
///    confirm, no restore-point re-offer, no sensitive-package prompt. A hard policy denial still
///    denies.
///  - Refused outright, never run and never asked: a catastrophic step (catastrophic_change: disk
///    erase/format/wipe, partition changes, boot settings, deleting backups or shadow copies), a
///    command the policy cannot inspect (AiToolPolicyDecision::uninspectable), and every Win32
///    desktop-input or clipboard tool (the gateway's own classification). The model gets a tool
///    error, the technician a one-line chat notice, and the run goes on with the next step.
///  - The session ends when the technician leaves Unattended, starts a new chat, or closes
///    S.A.K.; nothing about it is ever written down, so turning Unattended on again, or a resume
///    after a restart, asks both questions again.
/// Assisted is not this class's business: with no session on, every decision is Ask, which is what
/// Assisted does today (a prompt per command, catastrophic ones with their own confirm).
///
/// Headless (the GUI has no commands): the chat supplies the prompts, the restore point and the
/// elevation as seams, and acts on the decisions, which are data. Workflow input questions (the
/// assistant needs information) are not approvals and never come here.

#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_tool_policy.h"

#include <QFuture>
#include <QObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

class QTimer;

namespace sak {
class ElevationBroker;
}

namespace sak::ai {

/// How often a session restarts its held helper's idle clock. Well inside the helper's own
/// timeout and the broker's reuse margin (kHelperTimeoutMs, 5 min; reuse up to 4.5 min idle).
inline constexpr int kUnattendedHelperRefreshMs = 60'000;

/// Where a step comes from. The decision is the same on every path except Win32Tool, which is
/// judged on the gateway's tool classification instead of the command policy.
enum class UnattendedStepPath : std::uint8_t {
    Command,        ///< a shell command the assistant asked for
    WorkflowPhase,  ///< a tool phase of a running workflow
    Tool,           ///< a local tool call (app action, package tool, provider operation)
    Offline,        ///< the offline downloader's tool
    Win32Tool,      ///< a Win32 MCP tool through the provider gateway
};

/// One step as the chat sees it before it runs.
struct UnattendedStep {
    UnattendedStepPath path{UnattendedStepPath::Command};
    /// The chat the step runs for; a session belongs to one chat.
    QString chat_id;
    /// What the technician reads in a notice ("PowerShell", "workflow PowerShell", a tool name).
    QString label;
    /// The policy's decision (every path but Win32Tool).
    AiToolPolicyDecision policy;
    /// The command guard's sensitive-package reason, when it has one.
    QString guard_approval_reason;
    /// Win32Tool: AiProviderGateway::isWin32InputTool.
    bool win32_input_tool{false};
    /// Win32Tool: the plan's requires_confirmation (input, clipboard, extension or unclassified).
    bool win32_requires_confirmation{false};
    /// Win32Tool: the plan's read_only.
    bool win32_read_only{false};
};

enum class UnattendedVerdict : std::uint8_t {
    Run,     ///< run it, no prompt
    Ask,     ///< no session: the chat's own per-step confirm, as Assisted does
    Refuse,  ///< never run it; return tool_error to the model and show chat_notice
};

enum class UnattendedRefusal : std::uint8_t {
    None,
    PolicyDenied,   ///< a hard policy denial (any mode)
    Catastrophic,   ///< catastrophic_change in Unattended
    Uninspectable,  ///< the policy cannot read what it does, in Unattended
    DesktopInput,   ///< Win32 desktop input, clipboard or any tool the gateway confirms, in
                    ///< Unattended
};

struct UnattendedStepDecision {
    UnattendedVerdict verdict{UnattendedVerdict::Ask};
    UnattendedRefusal refusal{UnattendedRefusal::None};
    /// Ask: the step is catastrophic, so the chat's confirm is the catastrophic one.
    bool catastrophic{false};
    /// Ask: the sensitive-package reason the confirm shows.
    QString guard_approval_reason;
    /// Refuse: the error_message the model gets.
    QString tool_error;
    /// Refuse: the one line the technician reads in the chat.
    QString chat_notice;
};

enum class UnattendedPromptKind : std::uint8_t {
    Danger,              ///< "turn Unattended on?"
    RestorePoint,        ///< "create a restore point for this session?"
    RestorePointFailed,  ///< "it failed: continue the session without one?"
};

enum class UnattendedPromptChoice : std::uint8_t {
    Accept,     ///< Turn On / Create Restore Point / Continue Anyway
    Secondary,  ///< Proceed Without (RestorePoint only)
    Cancel,     ///< Cancel / Stop, and a closed dialog
};

/// What one prompt shows; every string is S.A.K.'s.
struct UnattendedPrompt {
    UnattendedPromptKind kind{UnattendedPromptKind::Danger};
    QString window_title;
    QString heading;
    QString body;
    QString command_text;
    QString accept_text;
    QString secondary_text;  ///< empty when the prompt has no second choice
    QString cancel_text;
    /// The choice Enter gives (the highlighted default button). Presenters never read it
    /// directly: they show unattendedQuestionDefault(), which stops on a restore-point question
    /// whatever this asks for. Escape and closing the dialog are not governed by it: they always
    /// give kUnattendedEscapeChoice (Cancel / Stop), on every prompt. Cancel on every prompt S.A.K.
    /// asks today (the one rule for the chat and the Workflows tab).
    UnattendedPromptChoice default_choice{UnattendedPromptChoice::Cancel};
};

/// What Escape and closing an Unattended question give, on every kind: Cancel (Cancel / Stop).
/// Escape is the universal back-out, so it never turns anything on and never goes on without a
/// restore point, whatever the prompt's default_choice is.
inline constexpr UnattendedPromptChoice kUnattendedEscapeChoice{UnattendedPromptChoice::Cancel};

/// The choice Enter gives on an Unattended question, and why the prompt's default_choice was not
/// used.
struct UnattendedQuestionDefault {
    UnattendedPromptChoice choice{UnattendedPromptChoice::Cancel};
    /// Empty when the prompt's default_choice is used; otherwise why it was not, for the
    /// presenter's log.
    QString overruled;
};

/// The prompt's default_choice, unless it cannot be: a value that is not one of the choices, or
/// Secondary on a question with no second button, stops instead; and a restore-point question
/// (create one, or go on after it failed) always stops by default, whatever it asks for (the
/// owner's restore-point policy: going on without one is only ever a press of its warned button).
/// The one rule every presenter of these questions shows, the chat's and the Workflows tab's.
[[nodiscard]] UnattendedQuestionDefault unattendedQuestionDefault(const UnattendedPrompt& prompt);

/// The elevated helper a session holds. ElevationBroker's implementation is brokerElevationHold;
/// tests give their own.
class UnattendedElevationHold {
public:
    virtual ~UnattendedElevationHold() = default;
    /// Starts the helper, or reuses a running one: the session's one UAC prompt at most. Returns
    /// false when Windows did not grant it.
    [[nodiscard]] virtual bool acquire() = 0;
    /// Restarts the held helper's idle clock; never starts a helper. False when there is none.
    [[nodiscard]] virtual bool refresh() = 0;
    /// Lets the helper go: it is retired at once.
    virtual void release() = 0;
};

/// The hold through @p broker (not owned; must outlive the hold): acquire runs the helper's
/// no-op task (launching the helper if it is not running), refresh is
/// ElevationBroker::refreshConnectedHelper, release shuts the helper down. Never hand it
/// ElevationBroker::sessionBroker(): its release would stop the helper Partition Manager shares.
/// The AI chat and the Workflows engine hold their own broker's helper through AiElevationHolds
/// (include/sak/ai/tools/ai_elevation_holds.h), where only the last holder's release stops it.
[[nodiscard]] std::unique_ptr<UnattendedElevationHold> brokerElevationHold(ElevationBroker& broker);

/// The technician's answer to one prompt, delivered later (beginAsync).
using UnattendedPromptAnswer = std::function<void(UnattendedPromptChoice)>;
/// The restore point's outcome, delivered later (beginAsync).
using UnattendedRestorePointDone = std::function<void(const std::expected<void, QString>&)>;

struct UnattendedSessionSeams {
    /// Shows one prompt and returns the technician's choice: the blocking form, for begin() and
    /// tests. A host on the GUI thread sets ask instead (D-C27: no nested event loop).
    std::function<UnattendedPromptChoice(const UnattendedPrompt&)> prompt;
    /// Shows one prompt natively and returns at once; the choice comes through the answer, once.
    /// When set, it is used instead of prompt.
    std::function<void(const UnattendedPrompt&, UnattendedPromptAnswer)> ask;
    /// Closes the prompt ask opened, unanswered: the start was canceled or the session is going
    /// away. Its answer is then never wanted; with no prompt open it does nothing. Optional (a host
    /// whose prompt cannot be closed).
    std::function<void()> close_prompt;
    /// Creates the session's restore point; the error is the reason the technician reads.
    std::function<std::expected<void, QString>()> create_restore_point;
    /// Starts the restore point on a worker and returns at once; the outcome comes through done,
    /// once. When set, it is used instead of create_restore_point.
    std::function<void(UnattendedRestorePointDone)> create_restore_point_async;
    std::unique_ptr<UnattendedElevationHold> elevation;
    /// Monotonic milliseconds; a QElapsedTimer's when empty.
    std::function<qint64()> clock_ms;
    /// Start a QTimer that calls pollElevation() every kUnattendedHelperRefreshMs. Tests turn it
    /// off and call pollElevation() themselves with a fake clock.
    bool refresh_timer{true};
};

/// How a session start ended.
enum class UnattendedStartOutcome : std::uint8_t {
    Started,
    Declined,                ///< the danger question was not accepted
    RestorePointCancelled,   ///< the restore-point question was canceled
    RestorePointFailedStop,  ///< the restore point failed and the technician stopped
    ElevationRefused,        ///< Windows did not grant the helper
    NotConfigured,           ///< a seam is missing (fails closed)
};

struct UnattendedStart {
    UnattendedStartOutcome outcome{UnattendedStartOutcome::NotConfigured};
    bool restore_point_created{false};
    /// One line for the chat; empty when there is nothing to say.
    QString notice;
};

enum class UnattendedSessionEnd : std::uint8_t {
    LeftUnattended,
    NewChat,
    Closed,
};

class UnattendedSession {
public:
    explicit UnattendedSession(UnattendedSessionSeams seams);
    ~UnattendedSession();
    UnattendedSession(const UnattendedSession&) = delete;
    UnattendedSession& operator=(const UnattendedSession&) = delete;
    UnattendedSession(UnattendedSession&&) = delete;
    UnattendedSession& operator=(UnattendedSession&&) = delete;

    /// The texts of the three prompts.
    [[nodiscard]] static UnattendedPrompt dangerPrompt();
    /// The danger question naming @p listed, one line each: what the session is turned on for
    /// (a workflow run's package steps), the only such work it will do. None: dangerPrompt().
    [[nodiscard]] static UnattendedPrompt dangerPrompt(const QStringList& listed);
    [[nodiscard]] static UnattendedPrompt restorePointPrompt();
    [[nodiscard]] static UnattendedPrompt restorePointFailedPrompt(const QString& reason);

    /// Turning Unattended on for @p chat_id: the danger question, the restore-point question (and,
    /// if creating it fails, the continue question), and the helper held. A session already on
    /// for another chat ends first; one already on for this chat is kept and asks nothing.
    /// Returns at once; @p done comes exactly once, after the technician has answered every
    /// question it needed (never before), or at once when nothing needs asking. With the async
    /// seams (ask, create_restore_point_async) no event loop is nested. A second beginAsync while
    /// one is under way is refused through its own done (NotConfigured).
    /// @p listed is the work the session is turned on for, named in the danger question
    /// (dangerPrompt(listed)); empty: dangerPrompt().
    void beginAsync(const QString& chat_id,
                    const QStringList& listed,
                    std::function<void(const UnattendedStart&)> done);
    /// Abandons the start under way: its done is never called, an open prompt is closed
    /// (close_prompt), a helper it acquired is let go, and an answer or a restore point still on
    /// its way does nothing. No-op when no start is under way. The destructor and end() call it.
    void cancelStart();
    /// True while a beginAsync waits for an answer or the restore point.
    [[nodiscard]] bool isStarting() const noexcept { return static_cast<bool>(m_start_done); }
    /// The blocking form over the same steps, for the blocking prompt seams: the result once every
    /// question was answered. With an async seam that has not answered yet, the start under way
    /// is abandoned and the result is NotConfigured (use beginAsync).
    [[nodiscard]] UnattendedStart begin(const QString& chat_id);
    /// begin(), its danger question naming @p listed (dangerPrompt(listed)).
    [[nodiscard]] UnattendedStart begin(const QString& chat_id, const QStringList& listed);
    /// Ends the session (no-op when none is on) and lets the helper go.
    void end(UnattendedSessionEnd reason);
    [[nodiscard]] bool isActive() const { return m_active; }
    /// Who the chat's model turns are while this session is on or off (R-SIWC-4, plan 4.7): an
    /// unattended turn needs the technician's stored consent before it may use the ChatGPT plan
    /// (ModelCredentialSource refuses it otherwise); the chat hands this to
    /// ModelClient::setCredentialCaller whenever the session begins or ends.
    [[nodiscard]] ModelCredentialCaller modelCredentialCaller() const {
        return m_active ? ModelCredentialCaller::UnattendedTurn
                        : ModelCredentialCaller::AssistantTurn;
    }
    [[nodiscard]] bool isActiveFor(const QString& chat_id) const;
    [[nodiscard]] std::optional<UnattendedSessionEnd> lastEnd() const { return m_last_end; }

    /// The decision for one step. With no session on for the step's chat it is Ask (or Refuse
    /// for a hard policy denial), exactly as Assisted behaves.
    [[nodiscard]] UnattendedStepDecision decide(const UnattendedStep& step) const;

    /// The refresh tick: restarts the held helper's idle clock when kUnattendedHelperRefreshMs
    /// has passed since the last one. Does nothing with no session on.
    void pollElevation();

private:
    [[nodiscard]] qint64 nowMs() const;
    /// The async steps of beginAsync, each continuing from the answer before it.
    void askPrompt(const UnattendedPrompt& prompt, UnattendedPromptAnswer answer);
    void onDangerAnswered(UnattendedPromptChoice choice);
    void onRestorePointAnswered(UnattendedPromptChoice choice);
    void onRestorePointCreated(const std::expected<void, QString>& created);
    void onRestorePointFailedAnswered(const QString& reason, UnattendedPromptChoice choice);
    /// Ends the start under way with @p start (the session goes on for a Started outcome).
    void finishStart(const UnattendedStart& start);
    void activate();

    UnattendedSessionSeams m_seams;
    std::unique_ptr<QTimer> m_refresh_timer;
    QString m_chat_id;
    bool m_active{false};
    qint64 m_last_refresh_ms{0};
    std::optional<UnattendedSessionEnd> m_last_end;
    /// The start under way: its chat and its done (empty when none is under way).
    QString m_start_chat;
    std::function<void(const UnattendedStart&)> m_start_done;
    /// The start under way holds the helper it acquired for the restore point.
    bool m_start_elevated{false};
    /// Bumped per start: an answer for an abandoned start finds another generation and does
    /// nothing. Shared so an answer arriving after the session is gone sees that too.
    std::shared_ptr<quint64> m_start_generation{std::make_shared<quint64>(0)};
};

/// Runs a blocking restore-point maker on a pool thread for beginAsync (the seam
/// create_restore_point_async), and delivers its outcome on the thread that owns this object.
/// The host owns it beside the session. Its destructor waits for a maker still running (the
/// worker is joined at shutdown, never left behind) and drops the outcome; an outcome the
/// session no longer wants (a canceled start) is dropped by the session's own guard.
class UnattendedRestorePointWorker final : public QObject {
public:
    using Maker = std::function<std::expected<void, QString>()>;

    explicit UnattendedRestorePointWorker(Maker maker, QObject* parent = nullptr);
    ~UnattendedRestorePointWorker() override;
    UnattendedRestorePointWorker(const UnattendedRestorePointWorker&) = delete;
    UnattendedRestorePointWorker& operator=(const UnattendedRestorePointWorker&) = delete;
    UnattendedRestorePointWorker(UnattendedRestorePointWorker&&) = delete;
    UnattendedRestorePointWorker& operator=(UnattendedRestorePointWorker&&) = delete;

    /// The seam for UnattendedSessionSeams::create_restore_point_async. Used after this worker
    /// is gone, it answers at once with a failure instead.
    [[nodiscard]] std::function<void(UnattendedRestorePointDone)> seam();
    /// True while a maker runs.
    [[nodiscard]] bool isRunning() const;

private:
    void start(UnattendedRestorePointDone done);

    Maker m_maker;
    QFuture<std::expected<void, QString>> m_future;
};

/// Registers @p worker with RunningOperations as "Making a restore point" (the entry lives as
/// long as the worker): MainWindow's RunningWorkExitGuard then names it at close and says why it
/// cannot stop it, and the worker's destructor finds nothing left to wait for once the guard has
/// waited. Checkpoint-Computer cannot be stopped, so a cancel request does nothing.
void registerRestorePointAsRunningOperation(UnattendedRestorePointWorker& worker);

/// The Unattended refusal of a Win32 MCP tool by the gateway's classification, or nullopt when
/// Unattended may run it: an input or clipboard tool (@p input_tool) and any other tool the gateway
/// would confirm in every mode (@p requires_confirmation: an extension change or an unclassified
/// tool) are DesktopInput, as the CHAT lane's engine treats them. Used by authorizeWin32McpCall and
/// by decide().
[[nodiscard]] std::optional<UnattendedStepDecision> unattendedWin32Refusal(
    const QString& tool_name, bool input_tool, bool requires_confirmation);

}  // namespace sak::ai
