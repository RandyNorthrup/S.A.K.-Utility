// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_chat_context.h"
#include "sak/ai/agent/ai_session_fork.h"
#include "sak/ai/ai_prompt_assembler.h"
#include "sak/ai_chat/ai_agent_session.h"
#include "sak/ai_chat/ai_webview_protocol.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <utility>

/// @file ai_chat_controller.h
/// @brief Routes one conversation between the chat page and an IAiAgentSession.
///
/// The handshake order is fixed (D-C32): the page's hello, then the web host's host-ready (both
/// in the bridge's own script world, never seen here), then ONE restoreState (the saved state or
/// null) and ONE uiTable, which this controller posts when the bridge says hostReady (never on
/// loadFinished, which can come before the page's script listens), then the page's ready, then
/// init, then authState. A page message before its ready, or a second ready, is a contract error:
/// the controller stops in one error state and the view shows it (nothing is mounted). A later
/// hostReady is the page's script starting again (a reload): it gets restoreState (what it saved
/// last) and uiTable again, and its next ready gets init again.
///
/// Once ready, the session's events go to the page as agentEvent messages, text deltas batched
/// for kAiTextDeltaBatchMs (consecutive deltas of one item field joined into one, in order; any
/// other event first sends what is batched), and the page's commands go to the session: send
/// (a steer or a queued message while a turn runs), stop, withdraw, decide, answer, clarify and
/// cancel, an open-question card's answer, explanation or dismissal (H5), and compacting the
/// conversation (H7, from the context meter or /compact). What the session
/// refuses is said on the page (sendFailed, withdrawRefused, a notice). What belongs to the host
/// around the page is a signal: a mode the user picked (Unattended is confirmed natively first,
/// D-C27), the context meter's words for the status bar (D-C11), a link to open, text to copy, a
/// new chat, an approval waiting, one of the page's host actions, the accounts, and a provider,
/// model, effort or thinking choice. What the page picks (a mode, a selection) the page shows at
/// once; the host settles it: setMode / setAccessMode and postSelectionCatalog say what holds.
/// A Stop that has not ended the turn within kAiChatStoppingNoticeDelayMs says so once.

namespace sak::ai {

/// ai_report_render.h; opaque here, so this header does not pull in the report renderer.
enum class AiReportFormat : std::uint8_t;

class AiChatBridge;

/// How long text deltas are held to be sent together.
inline constexpr int kAiTextDeltaBatchMs = 16;
/// The most messages held for a page that is not ready yet.
inline constexpr qsizetype kAiMaxMessagesBeforeReady = 4096;
/// The bundle draws the brand mark (.brand .host-mark) 1.2em tall in its 16 px large font.
inline constexpr double kAiChatMarkCssPx = 19.2;
/// S.A.K.'s app icon for the mark: resources/ai_chat_mark.qrc compiles in resources/icon.ico, the
/// window icon's art, under this name.
inline constexpr auto kAiChatMarkIconResource = ":/ai_chat/sak_mark.ico";
/// How long a Stop may take before the page is told the turn is still ending (a command the turn
/// runs is waited for).
inline constexpr int kAiChatStoppingNoticeDelayMs = 1500;

/// The page's mode ids for S.A.K.'s three access modes (hostProfile.modes[].id).
inline constexpr QLatin1StringView kAiChatModeChat{"chat"};
inline constexpr QLatin1StringView kAiChatModeAssisted{"assisted"};
inline constexpr QLatin1StringView kAiChatModeUnattended{"unattended"};

/// The access mode a page mode id names; nullopt for any other id.
[[nodiscard]] std::optional<AiAccessMode> aiChatAccessModeFor(const QString& mode_id);
/// The page mode id of @p mode; empty for AiAccessMode::Invalid.
[[nodiscard]] QString aiChatModeIdFor(AiAccessMode mode);

/// S.A.K.'s app icon as the page's brand mark (brand.markSvg): an SVG document holding one PNG of
/// the icon, drawn by Qt at the mark's size in device pixels for @p device_pixel_ratio, so the
/// page shows it at about 1:1. The page loads markSvg as a data: image, which the bundle's CSP
/// allows (img-src qrc: data:): nothing is fetched and nothing is loosened. Without the icon (its
/// resource or Qt's ICO reader missing) the SVG holds no image and the reason is logged.
[[nodiscard]] QString aiChatMarkSvg(qreal device_pixel_ratio);

/// The page's word for the Instructions action (hostAction "showMemory", the bundle's own name for
/// the files that guide a chat): S.A.K. adds an instruction file through its native dialog.
inline constexpr QLatin1StringView kAiChatInstructionsAction{"showMemory"};

/// Whether an attachment the page sent belongs to the open chat, by the attachment generation it
/// carried (AiChatSessionHost::admitAttachmentEpoch).
enum class AiChatEpochVerdict : std::uint8_t {
    /// The open chat's generation (or none was sent): it is attached.
    Current,
    /// An older generation: the chat changed before it arrived. Nothing is attached, to either
    /// chat.
    Stale,
    /// A jump past what the host takes from the page: refused, and the generation stays.
    Refused,
};

/// The chat's attachments as the host offers them (AiChatSessionHost::attachmentHost): its native
/// file dialog and the open chat's context store (AiChatContextStore). The page never names a
/// path: it asks for the dialog, sends a pasted picture's bytes, or names an item by the id the
/// host gave it. A page message that carries a path (droppedUris, openFile, attachMedia's path
/// token) is refused, and the path is never read.
struct AiChatAttachmentHost {
    /// The host's native file dialog for @p kind: the files the technician picked; none when it
    /// was closed. It runs an event loop of its own.
    std::function<QStringList(AiChatContextKind kind)> choose;
    /// Attaches @p path (AiChatContextStore::add). CONTRACT: @p path came from choose() and from
    /// nowhere else.
    std::function<std::expected<AiChatContextItem, QString>(const QString& path,
                                                            AiChatContextKind kind)>
        add;
    /// A pasted picture's bytes, written into the chat's folder by the host and attached; its
    /// type is read from the bytes (AiChatContextStore::addPastedImage), never from the page.
    std::function<std::expected<AiChatContextItem, QString>(const QByteArray& bytes)> paste;
    /// Takes an item back out of the chat (AiChatContextStore::remove).
    std::function<std::expected<void, QString>(const QString& id)> remove;
    /// The open chat's id (AiChatContextStore::chatId): a dialog that returns to another chat
    /// attaches nothing.
    std::function<QString()> chat_id;
    /// The host's attachment generation: whether an attachMedia or attachImageData the page sent
    /// with @p page_epoch (none: it sent none) belongs to the open chat
    /// (AiChatSessionHost::admitAttachmentEpoch).
    std::function<AiChatEpochVerdict(std::optional<qint64> page_epoch)> admit_epoch;

    /// True when every part is there.
    [[nodiscard]] bool offered() const {
        return choose && add && paste && remove && chat_id && admit_epoch;
    }
};

/// A message's attached workflow as the host offers it (AiChatSessionHost: the chip in the chat
/// view's footer row, per chat). The page never names one: a send asks the host, and the workflow
/// goes as the turn's pre-round host call (aiAttachedWorkflowHostCall), which the session judges.
struct AiChatAttachedWorkflowHost {
    /// The open chat's attached workflow for the send now, or none
    /// (AiChatSessionHost::takeWorkflowForSend, which says itself when it took one off).
    std::function<std::optional<QString>()> take;
    /// The message carrying @p flow_id was accepted: it is no longer attached.
    std::function<void(const QString& flow_id)> sent;

    /// True when both parts are there.
    [[nodiscard]] bool offered() const { return take && sent; }
};

struct AiChatControllerOptions {
    /// What the page saved last (restoreState); null when there is nothing.
    QJsonValue restored_state{QJsonValue::Null};
    /// Where a saveState goes (the session folder; never Chromium's storage).
    std::function<void(const QJsonValue&)> save_state;
    AiChatInitText text;
    AiChatHostProfile profile;
    /// The theme now ({mode, roles}); read at init and on themeChanged().
    std::function<QJsonObject()> theme;
    QString locale{kAiWebviewDefaultLocale};
    /// The translated table for a locale other than English.
    std::optional<QJsonObject> ui_table;
    /// The device pixel ratio the brand mark is drawn for (the view sets its own window's). A
    /// profile with no mark_svg gets aiChatMarkSvg at this ratio in its init.
    qreal device_pixel_ratio{1.0};
    /// How long a Stop may take before the stopping notice (tests shorten it).
    int stopping_notice_delay_ms{kAiChatStoppingNoticeDelayMs};
    /// Writes the open chat's report in @p format into its reports folder and returns the file's
    /// path (AiChatSessionBundle::writeReport). Empty: the page's /report is refused.
    std::function<std::expected<QString, QString>(AiReportFormat format)> write_report;
    /// The chat's attachments. Not offered (the default): the page's attach surfaces stay hidden,
    /// and the session refuses a message that names an attachment.
    AiChatAttachmentHost attachments;
    /// A message's attached workflow (D-C24). Not offered (the default): no message carries one.
    AiChatAttachedWorkflowHost attached_workflow;
    /// H6: forks the open chat through @p last_turn_id (its last finished turn when none), with
    /// the page's attachment generation (AiChatSessionHost::forkOpenChat). The fork is a new chat
    /// the host opens in the same page. Empty (or no rewind_conversation): fork and rewind stay
    /// hidden, and a forkSession is refused.
    std::function<std::expected<void, QString>(const std::optional<QString>& last_turn_id,
                                               std::optional<qint64> attachment_epoch)>
        fork_session;
    /// H6: rewinds the open chat to before @p request's card, with the page's attachment
    /// generation (AiChatSessionHost::rewindOpenChat): a new chat the host opens in the same
    /// page; returns the card's text for the composer (restoreDraft). Empty (or no fork_session):
    /// fork and rewind stay hidden, and a rewindConversation is refused.
    std::function<std::expected<QString, QString>(const AiRewindRequest& request,
                                                  std::optional<qint64> attachment_epoch)>
        rewind_conversation;
    /// H6: the history palette opened: the host posts the chats it keeps (sessionList) to its
    /// pages (AiChatSessionHost::postSessionList). Empty (or no resume_session): history stays
    /// hidden, and a listSessions is refused.
    std::function<void()> list_sessions;
    /// H6: a history row was chosen: the host opens chat @p session_id in this page, with the
    /// page's attachment generation (AiChatSessionHost::resumeChat). Choosing the open chat does
    /// nothing. Empty (or no list_sessions): history stays hidden, and a resumeSession is refused.
    std::function<std::expected<void, QString>(const QString& session_id,
                                               std::optional<qint64> attachment_epoch)>
        resume_session;
    /// The open chat's conversation, task list and name as the session holds them now
    /// (historyLoaded, the message AiChatSessionHost posts when a chat opens); none for a chat with
    /// nothing in it. When given, it is posted when the page is ready, after what was held and
    /// before the running turn is restored, and it replaces what the page restored from its last
    /// save: so a page made again (a Retry's) shows the running turn's message and what streamed
    /// while no page was there. AiChatWebView gives it to a Retry's controller only. Empty: nothing
    /// is posted.
    std::function<std::optional<QJsonObject>()> open_chat_history;
};

/// S.A.K.'s chat: the assistant's name, the S.A.K. mark (S.A.K.'s app icon, drawn at init for the
/// view's device pixel ratio), the three modes (Chat and Research,
/// Assisted, Unattended; Shift+Tab cycles the first two), the surfaces this build hides, English,
/// and the running app's theme.
[[nodiscard]] AiChatControllerOptions aiChatDefaultOptions();

class AiChatController : public QObject {
    Q_OBJECT

public:
    enum class State : std::uint8_t {
        Loading,
        AwaitingReady,
        Ready,
        Failed,
    };

    /// @p bridge and @p session are not owned. @p session may be null (every send then fails
    /// plainly); a session gets this controller's event sink until the controller is destroyed.
    AiChatController(AiChatBridge* bridge,
                     IAiAgentSession* session,
                     AiChatControllerOptions options,
                     QObject* parent = nullptr);
    ~AiChatController() override;
    AiChatController(const AiChatController&) = delete;
    AiChatController& operator=(const AiChatController&) = delete;
    AiChatController(AiChatController&&) = delete;
    AiChatController& operator=(AiChatController&&) = delete;

    /// The app's theme changed: posts hostTheme once the page is ready.
    void themeChanged();
    /// The host settled the mode (after a native confirmation where one is needed), or puts the
    /// page back on the mode that holds (a confirmation declined). Posts hostModeChanged, and every
    /// later init (a reload's) starts on it. A mode the profile does not offer is refused and
    /// logged.
    void setMode(const QString& mode_id);
    /// setMode with the page mode id of @p mode (aiChatModeIdFor); Invalid is refused and logged.
    void setAccessMode(AiAccessMode mode);
    /// Posts the provider and model picker's choices and the choice that holds (selectionCatalog).
    /// It is checked first (aiCheckHostMessage); one that fails is not posted, its reason is
    /// logged, and the last good one is kept. The latest good catalog is posted now when the page
    /// is ready, and again on every ready after that, right after init and authState.
    void postSelectionCatalog(const AiChatSelectionCatalog& catalog);
    /// Posts the open chat's id and the model chosen now (sessionInfo, aiSessionInfoMessage). The
    /// latest is posted now when the page is ready, and again on every ready after that, before
    /// the selection catalog and the open questions: the page keys its cards on the id.
    void postSessionInfo(const QString& model_id, const QString& session_id);
    /// Posts the open chat's id and the host's attachment generation (surfaceState,
    /// aiSurfaceStateMessage): the page keeps the higher of its own count and this one, so what it
    /// attaches next carries the open chat's generation. The latest is posted now when the page is
    /// ready, and again on every ready after that, right after sessionInfo.
    void postSurfaceState(const QString& session_id, qint64 attachment_epoch);
    /// Posts the history palette's chats (sessionList, aiSessionListMessage), queued like any
    /// message until the page is ready. Not kept: a page asks again when its palette opens.
    void postSessionList(const QJsonObject& message);
    /// Posts an opened chat's conversation and task list (historyLoaded, aiHistoryLoadedMessage),
    /// queued like any message until the page is ready, after the reset that opened the chat.
    void postHistoryLoaded(const QJsonObject& message);
    /// A new chat replaced the session's conversation: sends the batched text deltas now, then
    /// posts conversationCleared (aiConversationClearedMessage) once, queued like any message
    /// until the page is ready. A stopping notice the old turn was waiting for is canceled.
    void postConversationCleared();
    /// Whether the chat can send now (authState, the model API backend). Right after init the
    /// controller says signed in when it has a session and signed out when it has none; the
    /// provider and key state (L4c's vault and Accounts) set it from then on, with @p detail
    /// saying why the chat cannot send.
    void setAuthState(QLatin1StringView status, const QString& detail = {});
    /// Puts the keyboard focus in the page's composer (focusInput).
    void focusComposer();
    /// Says @p text on the page as a notice of @p level (info, warning or error).
    void postNotice(const QString& level, const QString& text);
    /// Posts the open-question cards' whole snapshot (openQuestions, H5), built elsewhere. It is
    /// checked first (aiCheckHostMessage, and its type must be openQuestions); one that fails is
    /// not posted, its reason is logged, and the last good one is kept. The latest good snapshot
    /// is posted now when the page is ready, and again on every ready after that (a reload's),
    /// right after init and authState.
    void postOpenQuestions(const QJsonObject& message);
    /// The check a kept open-questions message must pass: why @p message cannot be posted as the
    /// open questions (not openQuestions, or refused by aiCheckHostMessage); nullopt when it can.
    [[nodiscard]] static std::optional<QString> openQuestionsRefusal(const QJsonObject& message);
    /// Sends the batched text deltas now.
    void flushTextDeltas();

    [[nodiscard]] State state() const { return m_state; }
    [[nodiscard]] QString failure() const { return m_failure; }

Q_SIGNALS:
    /// init was sent: the page is mounted.
    void ready();
    /// The page broke the handshake or the host could not post; the view shows @p reason.
    void contractError(const QString& reason);
    /// The page picked a mode the profile offers (hostModeSelected), by its id. The page was put
    /// back on the mode that holds first: nothing changes until the host settles it (setMode).
    void modeSelectionRequested(const QString& mode_id);
    /// The same pick as one of S.A.K.'s access modes, when the id names one (aiChatAccessModeFor).
    /// Unattended needs the host's native confirmation before setAccessMode.
    void accessModeRequested(sak::ai::AiAccessMode mode);
    /// The page's picker chose @p selection (selectionChanged): only a provider and model the
    /// last catalog offers. The host applies it and posts the catalog that then holds.
    void selectionRequested(const sak::ai::AiChatSelection& selection);
    /// The context meter's words and level, for the main window's status bar (D-C11).
    void statusTextChanged(const QString& text, const QString& level);
    void copyRequested(const QString& text);
    /// The page asked to open a link (openExternal): @p href exactly as the page sent it, never
    /// parsed, trimmed or rewritten here, so the host's check sees the very string it would open.
    void externalHrefRequested(const QString& href);
    void newConversationRequested();
    /// The session asked for an approval (the view alerts a window in the background).
    void approvalWaiting();
    /// The page asked for one of its host actions (hostAction), @p action as the bundle spells
    /// it; nothing else is done here.
    void hostActionRequested(const QString& action);
    /// The page asked for the host's accounts (openAccounts).
    void accountsRequested();
    /// The page's /report wrote @p path, in the chat's reports folder (the path write_report
    /// returned, never one the page sent). The host shows Open report, Open folder and Save a
    /// copy... for it (AiChatReportBar).
    void reportWritten(const QString& path);

private:
    using Handler = void (AiChatController::*)(const QJsonObject&);

    void onHostReady();
    void onPageMessage(const QJsonObject& message);
    void onAgentEvent(const AiAgentEvent& event);
    void post(const QJsonObject& message);
    void postNow(const QJsonObject& message);
    void fail(const QString& reason);
    [[nodiscard]] static Handler handlerFor(AiPageCommandKind kind);

    void handleReady(const QJsonObject& message);
    void handleSaveState(const QJsonObject& message);
    void handleSend(const QJsonObject& message);
    void handleCancel(const QJsonObject& message);
    void handleWithdraw(const QJsonObject& message);
    void handleDecide(const QJsonObject& message);
    void handleAnswer(const QJsonObject& message);
    void handleCancelQuestion(const QJsonObject& message);
    void handleClarify(const QJsonObject& message);
    void handleAnswerOpen(const QJsonObject& message);
    void handleDismissOpen(const QJsonObject& message);
    void handleHostAction(const QJsonObject& message);
    void handleOpenAccounts(const QJsonObject& message);
    void handleCompact(const QJsonObject& message);
    void handleSelection(const QJsonObject& message);
    // ---- The chat's attachments: the host's dialog and store, never a page path ----
    void handlePickFile(const QJsonObject& message);
    void handleAttachMedia(const QJsonObject& message);
    void handleAttachImageData(const QJsonObject& message);
    void handleRemoveAttachment(const QJsonObject& message);
    /// droppedUris and openFile: refused, each in its own words, the path never read.
    void handleDroppedUris(const QJsonObject& message);
    void handleOpenFile(const QJsonObject& message);
    /// The page's renameSession: the session's renameSession, whose own sessionNamed event (the
    /// name it took) reaches the page; a refusal is said as a warning in the session's words.
    void handleRenameSession(const QJsonObject& message);
    /// The page's forkSession and rewindConversation: the host's fork_session and
    /// rewind_conversation (the new chat opens in this page); a rewind's card text comes back as
    /// restoreDraft; a refusal is said as a warning in the host's words.
    void handleForkSession(const QJsonObject& message);
    void handleRewindConversation(const QJsonObject& message);
    /// The page's listSessions and resumeSession: the host's list_sessions and resume_session
    /// (the chosen chat opens in this page); a refusal is said as a warning in the host's words.
    void handleListSessions(const QJsonObject& message);
    void handleResumeSession(const QJsonObject& message);
    /// Whether the attachment @p message carries belongs to the open chat (admit_epoch); when it
    /// does not, says so for @p name (attachmentRejected, settling @p request_id) and returns
    /// false.
    [[nodiscard]] bool attachmentIsCurrent(const QJsonObject& message,
                                           const QString& name,
                                           const QString& request_id);
    /// Opens the host's dialog for @p kind one event-loop turn later (never inside the page's own
    /// call), one dialog at a time, and attaches what the technician picked.
    void pickAndAttach(AiChatContextKind kind, const QString& request_id);
    /// The dialog itself: see the definition for what its event loop may do to this controller.
    void runPicker(AiChatContextKind kind, const QString& request_id);
    /// Attaches @p paths, the host dialog's picks, and tells the page each result.
    void attachPicked(const QStringList& paths, AiChatContextKind kind, const QString& request_id);
    /// Tells the page what was attached: a chip for a file or a picture, a notice for an
    /// instruction file (it guides every turn, not one message).
    void postAttached(const AiChatContextItem& item, const QString& request_id);
    /// Whether the last good catalog offers @p selection's provider and model.
    [[nodiscard]] bool catalogOffers(const AiChatSelection& selection) const;
    /// The kept selection catalog and open questions, to a page that just became ready.
    void postKeptHostState();
    /// The open chat as the session holds it now (open_chat_history), to a page that just became
    /// ready, with the text still batched sent first, so the history replaces it.
    void repostOpenChatHistory();
    /// Asks the session for the turn running now, when this controller follows none: a
    /// controller made while a turn runs (a Retry's) never saw its turnStarted.
    void adoptRunningTurn();
    /// Follows the turn from the session's events, for the stopping notice.
    void noteTurnState(const AiAgentEvent& event);
    void turnEnded();
    /// The surfaceState to post now: the kept chat id and attachment generation, with the turn
    /// running now (activeTurnId) when one runs; empty while none is kept.
    [[nodiscard]] QJsonObject surfaceStateNow() const;
    void onStoppingDelayElapsed();
    /// Gives the session @p answers (the page's answer items) to @p user_input_id.
    void answerWith(const QString& user_input_id, const QJsonArray& answers);
    /// Gives the session @p text as the clarification of @p user_input_id.
    void clarifyWith(const QString& user_input_id, const QString& text);
    void handleMode(const QJsonObject& message);
    void handleMeter(const QJsonObject& message);
    void handleCopy(const QJsonObject& message);
    void handleOpenExternal(const QJsonObject& message);
    void handleClear(const QJsonObject& message);
    void handleWebviewError(const QJsonObject& message);
    void handleRunReport(const QJsonObject& message);
    [[nodiscard]] std::expected<QString, QString> writeReport(const QString& arguments) const;
    void handleIgnored(const QJsonObject& message);
    void refusedBySession(const QString& what, const QString& reason);

    QPointer<AiChatBridge> m_bridge;
    IAiAgentSession* m_session{nullptr};
    AiChatControllerOptions m_options;
    State m_state{State::Loading};
    QString m_failure;
    QTimer m_delta_timer;
    QList<AiTextDeltaEvent> m_pending_deltas;
    QList<QJsonObject> m_before_ready;
    /// The latest open-question snapshot that passed its check; empty until the first.
    QJsonObject m_open_questions;
    /// The open chat's latest sessionInfo; empty until the first, and after a new chat's reset.
    QJsonObject m_session_info;
    /// The open chat's id and the host's attachment generation (surfaceState); none until the
    /// first, and after a new chat's reset.
    std::optional<std::pair<QString, qint64>> m_surface_state;
    /// The turn running now (its turnStarted), for surfaceState; empty when none runs.
    QString m_running_turn_id;
    /// The latest selection catalog that passed its check; empty until the first.
    QJsonObject m_selection_message;
    std::optional<AiChatSelectionCatalog> m_selection_catalog;
    /// A turn has started and not ended (turnCompleted, or the session idle).
    bool m_turn_running{false};
    /// This turn's Stop has started the stopping delay already (once per turn).
    bool m_stop_noted{false};
    QTimer m_stopping_timer;
    /// A file dialog is open (or about to be): a second pick is refused until it closes.
    bool m_picking{false};
};

}  // namespace sak::ai
