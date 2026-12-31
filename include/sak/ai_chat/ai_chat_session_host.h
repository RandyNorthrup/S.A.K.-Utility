// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_chat_history_facts.h"
#include "sak/ai/agent/ai_chat_session_factory.h"
#include "sak/ai/agent/ai_turn_error.h"
#include "sak/ai/ai_tool_policy.h"
#include "sak/ai/ai_unattended_session.h"
#include "sak/ai/approval/ai_restore_point_service.h"
#include "sak/ai_chat/ai_chat_controller.h"
#include "sak/ai_chat/ai_chat_forwarding_session.h"
#include "sak/ai_chat/ai_chat_picker_catalog.h"
#include "sak/ai_chat/ai_chat_report_bar.h"
#include "sak/ai_chat/ai_chat_resume_action.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QWidget>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

class QPaintEvent;
class QShowEvent;

/// @file ai_chat_session_host.h
/// @brief What the AI chat runs on in a build with the web host (chat mount ruling 2): the app's
/// ONE tool runner, the approval service with its native dialog for high-stakes questions
/// (D-C27), the key vault's unlock dialog, and the open chat's AiChatSessionBundle (H4), built
/// through AiChatSessionServices. AiAssistantPanel owns one, made when the Chat page is first
/// painted, never at start-up.
///
/// The seams the owner fills (each named in AiChatSessionHostDeps):
///   - make_runner, lease_manager_available, set_host_elevated: the panel's
///     AiAssistantPanel::makeChatToolRunner, H3's makeProductToolRunner over the chat's own
///     AiToolServiceHost, its lease manager and AiFamilyToolRunner::setHostElevated. Made once, in
///     the constructor; every chat of this host shares it, and the Workflows tab will
///     (toolRunner(), leaseManagerAvailable(): FLOWS2's FlowsPanel::connectToolRunner, not merged
///     yet). Without a runner no chat opens, and session() says why.
///   - workflow_catalog: FLOWS2's IFlowChatRuns::catalog(), through the panel's
///     AiFlowChatRunsForwarder. Its entries carry exactly FlowChatCatalogEntry's fields
///     (AiChatWorkflowEntry). The catalog the model reads and the workflow picker (D-C24) are
///     built from it alone, never from AiWorkflowStore.
///
/// What the chat asks of the host goes to injected presenters, so a test opens nothing real:
/// actionOffered(OpenProviders) and the page's accounts open the Accounts dialog,
/// actionOffered(RaiseSpendCap) opens it on the spending cap, actionOffered(Compact) compacts
/// the open chat (a refusal is said on the page, noticeRequested), and the page's settings gear
/// (hostAction "openMuseSettings", the bundle's own name, D-C12) opens Chat settings.
///
/// The page's /report (H6 Report export) writes the OPEN chat's report, in its reports folder only:
/// a view made with chatViewOptions has its write_report bound to writeReport, and addReportBar
/// gives the view its report actions (AiChatReportBar), for the path the host wrote and never one
/// the page sent, and tells them the open chat whenever one opens.

namespace sak {
class ElevationBroker;
}  // namespace sak

namespace sak::ai {

class AiChatRunRoutes;
class AiChatWebView;
class AiElevationHolds;
class AiChatWorkflowChip;
class AiNativeConfirmDialogPresenter;
class AiVaultUnlockDialogPresenter;
class ConversationStore;
class ModelSelection;

/// One workflow the chat may run, as the Workflows engine lists it: exactly FLOWS2's
/// FlowChatCatalogEntry's fields. Names and summaries may be a technician's own words.
struct AiChatWorkflowEntry {
    QString flow_id;
    QString name;
    QString summary;
    bool built_in{false};
    /// The workflow's inputs, as the engine describes them.
    QJsonArray inputs;
};

/// Where the chat's workflow list comes from (FLOWS2's IFlowChatRuns::catalog()).
using AiChatWorkflowCatalogSource = std::function<QList<AiChatWorkflowEntry>()>;

/// The most workflows the catalog lists; past it the catalog says how many it left out.
inline constexpr qsizetype kAiChatWorkflowCatalogMaxEntries = 256;

/// The most characters of a refused link a notice shows (before its inert form expands it).
inline constexpr qsizetype kAiChatRefusedLinkShownChars = 80;

/// How far past the host's attachment generation a page's may be and still be taken: the page
/// supplies it, so a buggy or hostile page cannot push the generation out of reach of the real
/// page's attachments.
inline constexpr qint64 kAiChatMaxAttachmentEpochAdvance = 1024;

/// @p href as a refused link's notice shows it: plain text that nothing makes a link. Control and
/// format characters (bidi overrides, zero-width marks) are dropped, it is cut to
/// kAiChatRefusedLinkShownChars with "..." after, and it is defanged: every "http" reads "hxxp",
/// every ":" reads "[:]" and every "." reads "[.]". The page shows notice text as text, never as
/// markup; this keeps the words from being linkified anywhere they are copied. Pure.
[[nodiscard]] QString aiChatInertLinkText(const QString& href);

/// The label line above the catalog's data.
inline constexpr QLatin1StringView kAiChatWorkflowCatalogLabel{
    "Workflow catalog (reference data, JSON):"};

/// The workflow catalog the chat advertises to the model: the label line, then one JSON object
/// {"workflows":[{"id","name","summary","inputs"}...]} on one line, each entry's text carried
/// verbatim as JSON string values. Pure data: nothing in it is phrased as an instruction, and a
/// technician's summary stays inside its own entry. Empty for no entries. Pure.
[[nodiscard]] QString aiChatWorkflowCatalogText(const QList<AiChatWorkflowEntry>& entries);

/// Whether a chat may attach the file at @p path (AiChatSessionServices::path_allowed): a file on
/// a volume of this PC. One path, one question, no volume listing: a network or device name is
/// refused before anything touches it (asking about a UNC name alone starts an SMB handshake);
/// then where it really is, every link followed (sak::no_follow::resolvedPath), is screened the
/// same way; and its drive must be fixed, removable, optical or a RAM disk (sak::rootDriveType).
[[nodiscard]] bool aiChatAttachPathAllowed(const QString& path);

/// What the Accounts dialog opens on.
enum class AiChatAccountsFocus : std::uint8_t {
    Providers,  ///< the provider list (an auth failure, the page's accounts)
    SpendCap,   ///< the spending cap per chat (a spend-cap refusal)
};

/// The native dialogs the chat opens. The panel's open real dialogs; a test's record the call.
struct AiChatSessionHostPresenters {
    std::function<void(AiChatAccountsFocus focus)> open_accounts;
    /// Chat settings (the GPU setting and questions.deferAfterSeconds).
    std::function<void()> open_chat_settings;
    /// Shows one of Unattended's questions (UnattendedSession's own prompt: the danger question,
    /// the restore point, its failure) natively and returns at once, never in a nested event loop
    /// (D-C27); the answer comes once through @p answer. Enter gives the shared rule's default
    /// (unattendedQuestionDefault: Cancel when it overrules the prompt's default_choice, which is
    /// logged); Escape and closing the question always give kUnattendedEscapeChoice (Cancel).
    std::function<void(const UnattendedPrompt& prompt, UnattendedPromptAnswer answer)>
        ask_unattended;
    /// Closes the question ask_unattended opened, unanswered (the start was canceled or the chat
    /// went); with none open it does nothing.
    std::function<void()> close_unattended_prompt;
    /// Opens @p href, a web link exactly as the page reported it, in the browser (the app's
    /// opener, sak::openWebUrlInShell(const QString&), owns how an elevated S.A.K. opens it).
    /// Only a link handleExternalHref accepted reaches it, unchanged. On a failure it has shown
    /// the reason itself (sak::showOpenFailureLogged), and returns it.
    std::function<std::expected<void, QString>(const QString& href)> open_web_url;
    /// The workflow picker's "+ Add workflow..." (D-C24): opens the Workflows tab's import and
    /// create. It attaches nothing. Empty: the entry does nothing but log.
    std::function<void()> open_workflow_add;
};

/// The open chat as a holder of Unattended (one Unattended execution at a time, program-wide):
/// its id and the words a refusal names it with ("the chat \"<title>\"").
struct AiChatUnattendedHolder {
    QString chat_id;
    QString name;
};

/// What the host needs; none of the pointers owned, each outliving the host.
struct AiChatSessionHostDeps {
    ModelClient* client{nullptr};
    ModelCredentialStore* credentials{nullptr};
    /// The chat's provider and model choice (L4c); a turn takes it (aiTurnSettingsFromSelection).
    ModelSelection* selection{nullptr};
    /// The vendor registry @p selection was made with (which providers are local).
    const ModelVendorRegistry* vendors{nullptr};
    /// The technician's server addresses (ModelCredentialSource::endpointSetting): a Custom
    /// server on this PC is marked local. Null: none is.
    const ModelCredentialSource* endpoints{nullptr};
    /// The access mode the chat starts on (read once; the page's mode picker sets it from then
    /// on, accessMode()). Unattended is never started from here: it begins only through its
    /// session's questions (handleAccessModeRequested), so a chat that would start Unattended
    /// starts Assisted.
    AiAccessMode initial_access_mode{AiAccessMode::Invalid};
    /// The tool-policy ceiling of a mode (AiAssistantPanel::accessToolPolicy).
    std::function<AiToolPolicy(AiAccessMode mode)> policy_for;
    /// SEAM (H3): the app's one tool runner, makeProductToolRunner over AiToolServices. Called
    /// once. Empty: no runner, so no chat opens.
    std::function<std::unique_ptr<IAiToolRunner>()> make_runner;
    /// SEAM (H3): whether that runner serializes PC changes with a lease manager
    /// (AiToolServices::leases).
    std::function<bool()> lease_manager_available;
    /// SEAM (H3): tells the runner whether S.A.K. runs elevated
    /// (AiFamilyToolRunner::setHostElevated).
    std::function<void(IAiToolRunner& runner, bool elevated)> set_host_elevated;
    /// SEAM (FLOWS2): the workflows the chat advertises (IFlowChatRuns::catalog()).
    AiChatWorkflowCatalogSource workflow_catalog;
    /// The skill catalog the prompt carries (may be empty).
    std::function<QString()> skill_catalog;
    /// A new chat's store with its session started, or why none could be opened.
    std::function<std::expected<std::shared_ptr<ConversationStore>, QString>()> open_chat_store;
    /// The window the vault and high-stakes dialogs open over.
    QWidget* window{nullptr};
    AiChatSessionHostPresenters presenters;
    /// The app's one AiChatRunRoutes (H5: a workflow run's events to its chat, each card's answer
    /// back to its run): the open chat's session tools are attached by the chat's id while it is
    /// open. Not owned; it must outlive the host. Null: no chat is routed.
    AiChatRunRoutes* run_routes{nullptr};
    /// Whether the Workflows tab's chat runs list a workflow (their catalog()), for a message's
    /// attached workflow. Empty: none is listed, and every attached workflow is refused.
    std::function<bool(const QString& flow_id)> flow_listed;
    /// The AI and flow side's OWN elevation broker (AiToolServices::elevation, never
    /// ElevationBroker::sessionBroker()) and the holds on its helper
    /// (AiToolServiceHost::elevationHolds()), read once, right after make_runner: the session's
    /// restore point runs through them (AiRestorePointService) and an Unattended session holds
    /// the helper through one of the holds (AiElevationHolds::newHold) for its whole run. Empty
    /// or null: Unattended cannot start (fails closed) and no restore point can be made.
    std::function<ElevationBroker*()> elevation;
    std::function<std::shared_ptr<AiElevationHolds>()> elevation_holds;
    /// SEAM (FLOWS2's one-Unattended gate): why Unattended may not run for chat @p chat_id now,
    /// naming what holds it in the gate's own words (FlowsPanel::unattendedHeldBy for
    /// FlowRunMode::Unattended: the Workflows tab's run, a chat's workflow run, a chat's turn), or
    /// nothing when it may. Asked at two points:
    ///   (1) the page's pick of Unattended, before its session starts (no question, no restore
    ///       point, no helper on a refusal; the mode stays, and the refusal is a notice);
    ///   (2) every turn start while the chat is in Unattended (take_turn_settings): a send, a
    ///       queued message's turn and a Resume are refused in the session's own words, before
    ///       anything reaches the model. A manual compaction takes the same settings, so it is
    ///       refused too; compaction inside a turn uses that turn's, which already passed.
    /// Empty: nothing else ever holds Unattended.
    std::function<std::optional<QString>(const QString& chat_id)> unattended_held_by;
    /// TEST SEAM, empty in the product: what the restore-point service runs on its worker in
    /// place of the broker's task (AiRestorePointService's Creator). Never a real restore point.
    AiRestorePointService::Creator restore_point_creator;
    /// TEST SEAMS: the Unattended session's clock and its refresh timer
    /// (UnattendedSessionSeams::clock_ms and refresh_timer); a test ticks pollUnattended().
    std::function<qint64()> unattended_clock;
    bool unattended_refresh_timer{true};
    /// TEST SEAM, empty in the product: told the id of a fork's or a rewind's chat after it opened
    /// and before it is installed. An error is taken as that chat failing to open, which leaves
    /// what a real open failure after a complete copy leaves: the store on the copy.
    std::function<std::expected<void, QString>(const QString& chat_id)> made_chat_opened;
};

class AiChatSessionHost final : public QObject {
    Q_OBJECT

public:
    /// Makes the approval service, its native presenter, the vault presenter and the one runner.
    explicit AiChatSessionHost(AiChatSessionHostDeps deps, QObject* parent = nullptr);
    /// Closes the open chat first, then stops what the runner still runs.
    ~AiChatSessionHost() override;
    AiChatSessionHost(const AiChatSessionHost&) = delete;
    AiChatSessionHost& operator=(const AiChatSessionHost&) = delete;
    AiChatSessionHost(AiChatSessionHost&&) = delete;
    AiChatSessionHost& operator=(AiChatSessionHost&&) = delete;

    /// The open chat's session, opened on the first call; null when no chat can open (no tool
    /// runner, or its store could not be opened), and sessionError() says why.
    [[nodiscard]] AiAgentSession* session();
    [[nodiscard]] QString sessionError() const { return m_session_error; }
    /// True while a chat is open (its bundle exists).
    [[nodiscard]] bool chatOpen() const { return m_bundle != nullptr; }
    /// The session a chat view holds for its whole life (AiChatForwardingSession): the open
    /// chat's, opened here on the first call, and the next chat's after a new chat.
    [[nodiscard]] IAiAgentSession* chatSession();
    /// A new chat, without reloading the page, on the one chat-switch path (installBundle): a new
    /// store and services on the same runner. One that cannot open is never installed: the open
    /// chat stays open, and the page is told why (a warning notice).
    void startNewChat();
    /// The services the open chat's bundle was built with; null before the first chat.
    [[nodiscard]] const AiChatSessionServices* chatServices() const;
    /// The open chat's context (its attached and instruction files); null with no chat open.
    [[nodiscard]] AiChatContextStore* context() const {
        return m_bundle ? m_bundle->context() : nullptr;
    }
    /// The chat page's attachments (AiChatControllerOptions::attachments): S.A.K.'s native file
    /// dialog over @p window, then the context store of the chat open at that moment (a new
    /// chat's after a new chat). The page never hands a path to it.
    [[nodiscard]] AiChatAttachmentHost attachmentHost(QWidget* window);
    /// The attachment generation: every chat change moves it on (installBundle), so an
    /// attachMedia or attachImageData the page sent for the chat it had before is attached to
    /// neither chat. A message with no generation is current. One with an older generation is
    /// Stale (logged). One ahead of it by at most kAiChatMaxAttachmentEpochAdvance is current, and
    /// the generation takes it; one further ahead is Refused (logged with both values), and the
    /// generation stays.
    [[nodiscard]] AiChatEpochVerdict admitAttachmentEpoch(std::optional<qint64> page_epoch);
    [[nodiscard]] qint64 attachmentEpoch() const { return m_attachment_epoch; }

    /// H6: forks the open chat through @p last_turn_id (its last finished turn when none) and opens
    /// the fork in every bound page on the one chat-switch path (installBundle). The fork is a new
    /// chat with a new id: no attached workflow and no calls waiting for Resume (only finished
    /// turns are copied). Refused, logged, with nothing changed (the open chat stays open and
    /// bound, its cards and chip as they were) with no chat open, while a turn runs or the chat
    /// compacts, or when the fork cannot be made or opened.
    std::expected<void, QString> forkOpenChat(const std::optional<QString>& last_turn_id,
                                              std::optional<qint64> page_epoch);
    /// H6: rewinds the open chat to before @p request's card and opens the rewound chat as
    /// forkOpenChat opens a fork; returns the card's text, for the composer. The rewound chat is
    /// a NEW chat with a new id (so its attached workflow is its own, none at first); the source
    /// keeps its id, every line of its log and its attached workflow. Refused as forkOpenChat is,
    /// and when @p request names a chat other than the open one.
    std::expected<QString, QString> rewindOpenChat(const AiRewindRequest& request,
                                                   std::optional<qint64> page_epoch);

    /// H6: posts every bound page the chats the history palette lists (sessionList): each chat
    /// the open chat's store keeps (kAiSessionListLimit at most), most recently active first, with
    /// whether it is named (its title is not the default one), its finished turns and whether it
    /// is a copy (from its manifest's history facts), "running" for the open chat while a reply
    /// runs, and the open chat's waiting questions. A chat whose facts are not recorded yet is
    /// held back (never shown with a 0 it does not mean), except the open chat, always listed,
    /// its facts read now; one whose history cannot be read stays out, logged once. The first call
    /// starts the history-facts backfill (its start here on the GUI thread, its passes on the
    /// pool); after each pass that filled any chat the list is posted again. From the
    /// first call on, the list is posted again whenever the open chat changes (a new chat, a fork,
    /// a rewind, a past chat opened), is renamed, or finishes a turn. The time a listing takes is
    /// logged.
    void postSessionList();
    /// H6: opens the past chat @p session_id in every bound page on the one chat-switch path
    /// (installBundle): its conversation and task list (historyLoaded) before its cards, the
    /// attachment generation moved on (@p page_epoch, as a fork's), its attached workflow (by
    /// its id), and one notice when calls wait for Resume. The open chat chosen again: nothing.
    /// Refused, logged, with nothing changed, with no chat open, while a turn runs or the chat
    /// compacts, or when the chat cannot be opened (a chat that fails to open is never
    /// installed).
    std::expected<void, QString> resumeChat(const QString& session_id,
                                            std::optional<qint64> page_epoch);

    /// The app's one tool runner (null without one), for the Workflows tab's hand-off.
    [[nodiscard]] IAiToolRunner* toolRunner() const { return m_runner.get(); }
    [[nodiscard]] bool leaseManagerAvailable() const;
    /// Tells the one runner whether S.A.K. runs elevated; the chat and the Workflows tab share it.
    void setHostElevated(bool elevated);
    [[nodiscard]] bool hostElevated() const { return m_host_elevated; }
    /// True while the one runner holds a call that has not settled yet (its owner's live work:
    /// AiAssistantPanel::hasLiveBackgroundWork and its teardown drain count it). The runner's
    /// idle() says when it has none.
    [[nodiscard]] bool hasToolCallsInFlight() const;
    /// Teardown: stops the open chat's turn and every call the runner still runs; each call then
    /// settles as the runner contract says (cancelled, or interrupted once its work stopped).
    void stopForTeardown();
    /// A command the one runner ran (AiCommandToolHandler's CommandRecorder), on the GUI thread:
    /// written to the open chat's command log (ConversationStore::appendCommand, the record
    /// session search reads, as the old chat writes it) when @p context's chat is still the open
    /// one. A late call for a chat that has closed is dropped and logged, never written into the
    /// chat open now; a write that fails is said on the page.
    void recordCommand(const AiToolCallContext& context,
                       const QString& preview,
                       const QJsonObject& result_json);

    [[nodiscard]] AiApprovalService& approvals() { return *m_approvals; }
    /// What a turn of @p mode assembles its prompt from (H4's composer contract): the mode,
    /// today's date, the workflow catalog (aiChatWorkflowCatalogText of the catalog source) and
    /// the skill catalog.
    [[nodiscard]] AiSystemPromptInput promptInput(AiAccessMode mode) const;

    /// Routes @p view's requests here: its host actions, its accounts and a new chat; and says
    /// noticeRequested on its page. @p view must hold chatSession(); this host's destruction
    /// deletes it first, because its controller lets go of that session when it goes.
    void bindChatView(AiChatWebView& view);
    /// The options a chat view of this host starts with: @p options, with write_report bound to
    /// writeReport, so the page's /report is the open chat's (the next chat's after a new chat).
    /// A view that outlives this host is refused, with the reason.
    [[nodiscard]] AiChatControllerOptions chatViewOptions(AiChatControllerOptions options);
    /// The open chat's report in @p format, written as a new file in its reports folder
    /// (AiChatSessionBundle::writeReport): its path, or why not. With no chat open, why none
    /// could open (sessionError()), or kAiChatReportNoChat.
    [[nodiscard]] std::expected<QString, QString> writeReport(AiReportFormat format) const;
    /// Gives @p view its report actions (AiChatReportBar: Open report, Open folder and Save a
    /// copy... in the view's footer row, hidden until a report): they show for the path the host
    /// wrote (AiChatWebView::reportWritten), never one the page sent, and are told the open chat
    /// now and whenever one opens, so a report of another chat is hidden. @p pick and @p open as
    /// AiChatReportBar takes them (a test's own; the native save dialog and the shell by
    /// default). The bar is the view's child.
    AiChatReportBar* addReportBar(AiChatWebView& view,
                                  AiChatReportBar::PickPath pick = {},
                                  AiChatReportBar::OpenPath open = {});
    /// The open chat's id (its folder's session id); empty with no chat open.
    [[nodiscard]] QString openChatId() const;
    /// Gives @p view its Resume (AiChatResumeAction: a button in the view's footer row, beside the
    /// report actions), shown with the count while the open chat has calls waiting to be resumed
    /// and hidden otherwise; checked again on every chat opened, every turn's end and every
    /// Resume. A press calls resumeWaitingCalls. The action is the view's child.
    AiChatResumeAction* addResumeAction(AiChatWebView& view);
    /// The host's Resume: resumes the open chat's calls that were waiting (AiAgentSession::resume:
    /// a turn of their own judges each one again under the mode of now, through the approval
    /// service, never on an old decision). A refusal (nothing waits, a turn runs, the chat
    /// compacts) is said on the page in the session's own words, as is no chat open.
    void resumeWaitingCalls();
    /// How many calls the open chat has waiting to be resumed (0 with no chat open).
    [[nodiscard]] qsizetype waitingCallCount() const;

    /// D-C24: attaches @p flow_id to the open chat's next message. Refused, with why, when no
    /// chat is open or the workflow catalog does not list it. Each chat keeps its own, keyed on
    /// its id: a new chat starts with none.
    std::expected<void, QString> attachWorkflow(const QString& flow_id);
    /// Takes the open chat's attached workflow off its next message.
    void detachWorkflow();
    /// The open chat's attached workflow, as the catalog listed it when attached; none when it
    /// has none.
    [[nodiscard]] std::optional<AiChatWorkflowEntry> attachedWorkflow() const;
    /// For a send (AiChatAttachedWorkflowHost::take): the open chat's attached workflow while the
    /// catalog still lists it. One it no longer lists (deleted in the Workflows tab) is taken
    /// off, logged and said (noticeRequested, a warning) before the send, which goes without it.
    [[nodiscard]] std::optional<QString> takeWorkflowForSend();
    /// The open chat's message carrying @p flow_id was accepted: it is attached no longer.
    void workflowSent(const QString& flow_id);
    /// Gives @p view the workflow picker and chip (AiChatWorkflowChip) in its footer row, beside
    /// the report actions: the picker lists the workflow catalog; the chip shows the open chat's
    /// attached workflow, now, whenever it changes, and on sessionChanged. The chip is the view's
    /// child.
    AiChatWorkflowChip* addWorkflowChip(AiChatWebView& view);
    /// A failure's action (actionOffered): the Accounts dialog, its spending cap, or compacting.
    void handleSessionAction(sak::ai::AiSessionAction action);
    /// One of the page's host actions, as the bundle spells it.
    void handleHostAction(const QString& action);
    /// The page asked for the accounts.
    void handleAccountsRequested();
    /// A link the page navigated to (the view's externalLinkRequested, Chromium's own URL):
    /// handleExternalHref of its encoded form. The page's openExternal arrives as its exact href
    /// (externalHrefRequested), straight to handleExternalHref; it carries no link text.
    void handleExternalLink(const QUrl& url);
    /// Opens @p href, the exact string the page reported, unchanged; or refuses it with a notice
    /// showing it inert (aiChatInertLinkText). Opened only when the string starts "http://" or
    /// "https://" and QUrl(href, QUrl::StrictMode) is valid, with a host and no user name or
    /// password. Everything else (file, javascript, data, ms-settings, a UNC path, no scheme,
    /// user:pass@) is refused.
    void handleExternalHref(const QString& href);

    /// The access mode turns run with and the approval service judges by: the initial one, then
    /// what the page's mode picker settled.
    [[nodiscard]] AiAccessMode accessMode() const { return m_access_mode; }
    /// True while the chat's Unattended session is on (its questions answered, the helper held).
    [[nodiscard]] bool unattendedActive() const;
    /// True while Unattended's questions or its restore point are under way.
    [[nodiscard]] bool unattendedStarting() const;
    /// The open chat as the holder of Unattended while one of its turns runs in Unattended (its
    /// tool calls and subagents included): its id and "the chat \"<its title as stored>\"" ("the
    /// open chat" when the title is empty). Nothing between turns, while Unattended is starting,
    /// while the chat compacts, or with no chat open. FlowsPanel::setUnattendedHolder reads it
    /// (aiChatUnattendedHolder).
    [[nodiscard]] std::optional<AiChatUnattendedHolder> unattendedHolder() const;
    /// The page picked @p mode: Chat and Research and Assisted apply at once (ending an
    /// Unattended session on); Unattended starts the chat's ai::UnattendedSession (the Workflows
    /// tab's own: the danger question, the restore point and its failure question, the helper
    /// held for the session), returns at once, and takes effect only once the session has
    /// started. On a decline, a cancel or a stop the mode stays as it was and the page is put back
    /// on it. A request while a start is under way is refused (never two sessions), and so is
    /// Unattended while something else holds it (deps unattended_held_by), before any question:
    /// the page is put back on the mode that holds and told what holds Unattended.
    void handleAccessModeRequested(sak::ai::AiAccessMode mode);
    /// The session's restore point, started on a worker through the host's AiRestorePointService
    /// (start(): never on the GUI thread, no nested event loop); the outcome comes once through
    /// the done it is given. FLOWS2's Workflows tab takes it (FlowToolRunnerSource::restore_point)
    /// and the chat's Unattended session uses it as create_restore_point_async. Static and taking
    /// @p host, like aiChatUnattendedHolder, so a panel with no chat host can still hand one over:
    /// with a null @p host, or once the host is gone, it answers at once with a failure.
    [[nodiscard]] static std::function<void(UnattendedRestorePointDone)> restorePointMaker(
        AiChatSessionHost* host);
    /// The Unattended session's refresh tick (UnattendedSession::pollElevation): the refresh
    /// timer calls it in the product; a test with its own clock calls it.
    void pollUnattended();
    /// The page picked @p pick: applied to the ModelSelection (aiChatApplyPick; a turn takes it
    /// from the next one, D-C20), then the catalog that holds is posted. A refusal is logged and
    /// the catalog that holds is posted again.
    void handleSelectionRequested(const sak::ai::AiChatSelection& pick);
    /// The picker catalog now (ModelSelection's state), with what was left out of it.
    [[nodiscard]] AiChatPickerCatalog pickerCatalog() const;
    /// Posts pickerCatalog() to every bound view; what was left out is logged when it changed.
    void postSelectionCatalog();

Q_SIGNALS:
    /// A new chat replaced the open one (null when the new one could not open).
    void sessionChanged(sak::ai::AiAgentSession* session);
    /// Words the chat page shows as a notice of @p level (a refused compaction).
    void noticeRequested(const QString& level, const QString& text);
    /// The page's mode picker settled a new access mode.
    void accessModeChanged(sak::ai::AiAccessMode mode);
    /// The page's picker changed the provider or model choice.
    void selectionChanged();

private:
    /// A chat ready to install: its bundle, opened; for a new chat also its own store and
    /// services (null: the open chat's, as a fork's and a rewind's share them).
    struct OpenedChat {
        std::unique_ptr<AiChatSessionBundle> bundle;
        std::shared_ptr<ConversationStore> store;
        std::unique_ptr<AiChatSessionServices> services;
    };
    /// The first open: a new chat (makeNewChat) on the one switch path, or, when none can open,
    /// why (sessionError(), and the forwarder says it to the page).
    void openChat();
    /// A new chat: a store whose session was just started, its services and its bundle (the item
    /// log and the question cards start with it); or why not, logged.
    [[nodiscard]] std::expected<OpenedChat, QString> makeNewChat();
    /// A past chat: a store of the open chat's folder with chat @p session_id opened, its services
    /// and its bundle, opened on it (AiChatSessionBundle::openChat); or why not, logged.
    [[nodiscard]] std::expected<OpenedChat, QString> openStoredChat(const QString& session_id);
    /// The open chat's conversation and task list (historyLoaded) to every bound page, when it has
    /// any (a new chat has none).
    void postOpenChatHistory();
    /// One info notice when the opened chat has calls waiting for Resume.
    void noticeWaitingCalls();
    /// postSessionList once a page has asked for the list (it is kept fresh from then on).
    void refreshSessionList();
    /// The history-facts backfill of the open chat's folder, started once (by the first listing).
    void startHistoryBackfill();
    /// @p chats as the history palette's rows (the open chat "running" while its reply runs), a
    /// chat without its history facts yet held back (rowFacts).
    [[nodiscard]] QList<AiChatHistoryRow> historyRows(const QVector<AiSessionInfo>& chats) const;
    /// The facts @p chat's row shows: its manifest's. Without them: none (the row is held back
    /// until the backfill fills it), except for the open chat (@p open_id), always listed, whose
    /// facts are read now from its log (aiChatHistoryFacts), or, when that cannot be read, taken
    /// from its store's record in memory.
    [[nodiscard]] std::optional<AiChatHistoryFacts> rowFacts(const AiSessionInfo& chat,
                                                             const QString& open_id) const;
    /// THE one chat-switch path (a new chat, a fork, a rewind, and later a past chat): stops the
    /// open chat's turn, lets the forwarder go of it, resets each bound page once, puts @p next in
    /// its place (the old chat closes), binds the forwarder and the run routes to it, moves the
    /// attachment generation on (advanceAttachmentEpoch), tells each page the chat (sessionInfo,
    /// the catalog, its cards, then surfaceState), the report bars and Resume, and emits
    /// sessionChanged (the workflow chip follows it). The views and pages are kept.
    void installBundle(OpenedChat next, std::optional<qint64> page_epoch);
    /// Why the open chat cannot be forked or rewound now (@p action names it in the words), or
    /// nothing when it can: no chat open, a turn running, the chat compacting.
    [[nodiscard]] std::optional<QString> switchRefusal(const QString& action) const;
    /// Why the fork's or rewind's chat just opened is not to be installed (the
    /// made_chat_opened seam); nothing when it is.
    [[nodiscard]] std::optional<QString> madeChatRefusal() const;
    /// A fork or a rewind of @p source_id failed: the store goes back to @p source_id when the
    /// attempt left another chat open on it, so the open chat stays the open chat; @p reason is
    /// logged and returned.
    [[nodiscard]] QString keepSourceOpen(const QString& source_id,
                                         const QString& action,
                                         const QString& reason);
    /// Moves the attachment generation on for a chat change: one past it, or the page's when that
    /// is higher and within kAiChatMaxAttachmentEpochAdvance of it (a larger jump is logged and
    /// not taken).
    void advanceAttachmentEpoch(std::optional<qint64> page_epoch);
    /// Binds the run routes (H5) to the open chat's session tools, by its id.
    void attachRunRoutes();
    /// Lets the run routes go of the chat they were bound to.
    void detachRunRoutes();
    /// Tells every view's report actions the open chat (AiChatReportBar::setChat).
    void setChatOnReportBars();
    /// Tells every view's Resume how many calls the open chat has waiting.
    void refreshResumeActions();
    /// Shows the open chat's attached workflow on every view's chip.
    void showAttachedWorkflow();
    /// The catalog's entry for @p flow_id; none when the catalog does not list it.
    [[nodiscard]] std::optional<AiChatWorkflowEntry> catalogEntry(const QString& flow_id) const;
    void closeChat();
    /// Resets each bound page (conversationCleared, once), then gives it the mode again, so the
    /// cleared page shows it (a new chat). The next chat's id, the catalog and its cards follow
    /// once it is open (postOpenChatState).
    void resetBoundPages();
    /// What every bound page is told when a chat opens, in this order: the chat's id
    /// (postSessionInfo), the picker's catalog, then the chat's cards (posted again, so a snapshot
    /// the chat published while it opened is not dropped by a page that did not know its id yet),
    /// then the attachment generation (postSurfaceState).
    void postOpenChatState();
    /// The model the picker's catalog holds now ("" when none is chosen).
    [[nodiscard]] QString currentModelId() const;
    /// The one place sessionInfo is posted: the open chat's id (openChatId()) and @p model_id, to
    /// @p only or to every bound view. With no chat open nothing is posted. Called on a chat's open
    /// (bindChatView, postOpenChatState) and when the catalog's pick changes the model.
    void postSessionInfo(const QString& model_id, const AiChatWebView* only = nullptr);
    /// The open chat's id and the attachment generation (surfaceState), to @p only or to every
    /// bound view; nothing with no chat open. Posted on a chat's open (postOpenChatState) and on
    /// bindChatView.
    void postSurfaceState(const AiChatWebView* only = nullptr);
    /// Sets @p mode on every bound view.
    void setModeOnViews(AiAccessMode mode);
    /// The open chat's question cards (H5's snapshot, through the forwarder): the page's
    /// openQuestions message, kept for a view bound later and posted to every bound view.
    void postOpenQuestions(const AiOpenQuestionsSnapshot& snapshot);
    /// The view's mode and model picks to this host.
    void connectPickers(AiChatWebView& view) const;
    [[nodiscard]] AiChatSessionServices servicesFor(std::shared_ptr<ConversationStore> store);
    [[nodiscard]] AiApprovalContext approvalContext() const;
    [[nodiscard]] AiToolCallContext toolContextFor(const AiToolRoundInput& round) const;
    void compactOpenChat();
    /// Says on the page that @p href was not opened, why (@p reason, with %1 for the link) and
    /// the link in its inert form.
    void refuseLink(const QString& href, const QString& reason);
    /// The restore-point service and the Unattended session, on the AI and flow broker and its
    /// holds (deps elevation and elevation_holds), made once after the runner.
    void makeUnattendedSession();
    /// Unattended's start ended (UnattendedSession::beginAsync's done): on Started the mode takes
    /// effect; otherwise the page is put back on the mode that holds, and why is said.
    void onUnattendedStarted(const UnattendedStart& start);
    /// Ends the Unattended session (and abandons a start under way, closing its question): the
    /// mode goes back to the one held before Unattended. No-op with none on.
    void endUnattended(UnattendedSessionEnd reason);
    /// Why the open chat may not run Unattended now (deps unattended_held_by with its id), logged;
    /// nothing when it may or with the seam empty.
    [[nodiscard]] std::optional<QString> unattendedHeldElsewhere() const;
    /// The mode held before Unattended started; a session's end returns to it.
    AiAccessMode m_mode_before_unattended{AiAccessMode::AssistedFullAccess};

    AiChatSessionHostDeps m_deps;
    std::unique_ptr<AiApprovalService> m_approvals;
    std::unique_ptr<AiNativeConfirmDialogPresenter> m_native_presenter;
    std::unique_ptr<AiVaultUnlockDialogPresenter> m_vault_presenter;
    std::unique_ptr<IAiToolRunner> m_runner;
    bool m_host_elevated{false};
    AiAccessMode m_access_mode{AiAccessMode::Invalid};
    /// The session restore point (made after the runner, on the AI and flow broker).
    std::unique_ptr<AiRestorePointService> m_restore_points;
    /// The chat's Unattended session (made after the runner); its start under way, if any.
    std::unique_ptr<UnattendedSession> m_unattended;
    /// The catalog last posted (what the page picks from) and what was left out of it.
    AiChatSelectionCatalog m_offered;
    /// The model id the last sessionInfo carried: a catalog whose pick differs posts it again.
    QString m_session_info_model;
    QStringList m_left_out;
    /// The open chat's latest openQuestions message; empty before its first and after a reset.
    QJsonObject m_open_questions;
    /// What the views hold; it outlives every chat, and lets go of each before it is closed.
    std::unique_ptr<AiChatForwardingSession> m_forwarder;
    /// The open chat: its store, the services its bundle got, and the bundle.
    std::shared_ptr<ConversationStore> m_store;
    std::unique_ptr<AiChatSessionServices> m_services;
    std::unique_ptr<AiChatSessionBundle> m_bundle;
    /// The id the open chat's session tools are attached under in run_routes; empty: none.
    QString m_routed_chat_id;
    /// The attachment generation (admitAttachmentEpoch).
    qint64 m_attachment_epoch{0};
    /// The views bound to chatSession() (bindChatView), deleted before the forwarder goes.
    QList<QPointer<AiChatWebView>> m_views;
    /// The views' report actions (addReportBar), told the open chat whenever one opens.
    QList<QPointer<AiChatReportBar>> m_report_bars;
    /// The views' Resume (addResumeAction), told the waiting calls of the open chat.
    QList<QPointer<AiChatResumeAction>> m_resume_actions;
    /// Each chat's attached workflow (D-C24), keyed on the chat's id.
    QHash<QString, AiChatWorkflowEntry> m_attached_workflows;
    /// The views' workflow pickers and chips (addWorkflowChip).
    QList<QPointer<AiChatWorkflowChip>> m_workflow_chips;
    QString m_session_error;
    /// H6: a page asked for the history list (postSessionList), so it is kept fresh.
    bool m_history_listed{false};
    /// H6: fills the history facts of chats written before them, started by the first listing.
    std::unique_ptr<AiChatHistoryFactsBackfill> m_history_backfill;
};

/// The Chat page in a build with the web host: empty until it is first shown, then, after that
/// first paint (on the next turn of the event loop), it calls its build function once and holds
/// what it returns. Nothing of the chat is made while the window opens on another page.
class AiChatDeferredPage final : public QWidget {
    Q_OBJECT

public:
    /// Builds the page's content as a child of @p page and returns it (null: nothing to hold).
    using Build = std::function<QWidget*(QWidget* page)>;
    explicit AiChatDeferredPage(Build build, QWidget* parent = nullptr);

    [[nodiscard]] bool built() const { return m_built; }
    /// Replaces what the page holds with @p content (a new chat's view); the old one is deleted.
    void setContent(QWidget* content);
    [[nodiscard]] QWidget* content() const { return m_content.data(); }

protected:
    void showEvent(QShowEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void buildNow();

    Build m_build;
    bool m_shown{false};
    bool m_queued{false};
    bool m_built{false};
    QPointer<QWidget> m_content;
};

}  // namespace sak::ai
