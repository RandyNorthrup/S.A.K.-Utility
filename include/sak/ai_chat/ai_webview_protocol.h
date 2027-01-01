// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QLatin1StringView>
#include <QList>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <optional>

/// @file ai_webview_protocol.h
/// @brief The chat UI bundle's wire, as the S.A.K. host speaks it (protocol version 1, the JSON
/// Schemas vendored with the bundle under resources/web/chat/schemas).
///
/// Host to page: one builder per message the host sends, and aiCheckHostMessage, which every
/// message passes before it is posted: its type is one the host sends, and anything that names a
/// backend names the model API, the only one S.A.K. offers (D-C26). The bundle's own build has no
/// other backend; the host refuses to encode one all the same.
///
/// Page to host: aiDecodePageMessage takes only the commands S.A.K.'s chat handles, each exactly as
/// its schema allows it (required fields, field types, enumerations and length limits, no field
/// the schema does not define). Every other message is refused, a known one S.A.K. does not take
/// included: fail closed. The web host's bridge has already refused an oversized, malformed or
/// credential-bearing message before this runs (web_host::parsePageMessage).

namespace sak::ai {

/// hostProfile.protocolVersion.
inline constexpr int kAiWebviewProtocolVersion = 1;
/// The only backend the S.A.K. host names (D-C26).
inline constexpr QLatin1StringView kAiWebviewBackendModelApi{"modelApi"};
/// The host profile's id.
inline constexpr QLatin1StringView kAiWebviewHostProfileId{"sak"};
/// The locale of the bundle's built-in table: its uiTable carries no table.
inline constexpr QLatin1StringView kAiWebviewDefaultLocale{"en"};

/// The host-to-page message types the S.A.K. host sends.
namespace host_message {
inline constexpr QLatin1StringView kRestoreState{"restoreState"};
inline constexpr QLatin1StringView kUiTable{"uiTable"};
inline constexpr QLatin1StringView kInit{"init"};
inline constexpr QLatin1StringView kHostTheme{"hostTheme"};
inline constexpr QLatin1StringView kHostModeChanged{"hostModeChanged"};
inline constexpr QLatin1StringView kAgentEvent{"agentEvent"};
inline constexpr QLatin1StringView kTurnAccepted{"turnAccepted"};
inline constexpr QLatin1StringView kSendFailed{"sendFailed"};
inline constexpr QLatin1StringView kQueuedWithdrawn{"queuedWithdrawn"};
inline constexpr QLatin1StringView kWithdrawRefused{"withdrawRefused"};
inline constexpr QLatin1StringView kNotice{"notice"};
inline constexpr QLatin1StringView kConversationCleared{"conversationCleared"};
inline constexpr QLatin1StringView kFocusInput{"focusInput"};
inline constexpr QLatin1StringView kAuthState{"authState"};
/// The open-question cards' whole snapshot (H5); built elsewhere, checked field for field here.
inline constexpr QLatin1StringView kOpenQuestions{"openQuestions"};
/// The provider and model picker's choices and the choice now; checked field for field here.
inline constexpr QLatin1StringView kSelectionCatalog{"selectionCatalog"};
inline constexpr QLatin1StringView kReportCommandResult{"reportCommandResult"};
/// The chat's attachments (ai_chat_attachment_messages.cpp builds them).
inline constexpr QLatin1StringView kAttachmentAdded{"attachmentAdded"};
inline constexpr QLatin1StringView kAttachmentRejected{"attachmentRejected"};
inline constexpr QLatin1StringView kAttachmentsCleared{"attachmentsCleared"};
/// The open chat's id and the model chosen now: the page keys its open-question cards on the id.
inline constexpr QLatin1StringView kSessionInfo{"sessionInfo"};
/// The composer's draft, given back (a rewind's card text).
inline constexpr QLatin1StringView kRestoreDraft{"restoreDraft"};
/// The open chat's id and the host's attachment generation after a chat change.
inline constexpr QLatin1StringView kSurfaceState{"surfaceState"};
/// The chats the history palette lists (H6).
inline constexpr QLatin1StringView kSessionList{"sessionList"};
/// An opened chat's conversation and task list, before its cards (H6).
inline constexpr QLatin1StringView kHistoryLoaded{"historyLoaded"};
}  // namespace host_message

/// authState statuses the S.A.K. host uses: the page's composer sends only while signed in.
inline constexpr QLatin1StringView kAiAuthSignedIn{"signedIn"};
inline constexpr QLatin1StringView kAiAuthSignedOut{"signedOut"};
inline constexpr QLatin1StringView kAiAuthError{"error"};

/// The page-to-host commands S.A.K.'s chat takes.
enum class AiPageCommandKind : std::uint8_t {
    Ready,
    SaveState,
    SendMessage,
    CancelTurn,
    WithdrawQueued,
    DecideApproval,
    AnswerQuestion,
    CancelQuestion,
    ClarifyQuestion,
    HostModeSelected,
    ContextMeterText,
    InputFocusChanged,
    SurfaceFocused,
    CopyText,
    OpenExternal,
    ClearConversation,
    WebviewError,
    ReportWebviewError,
    /// An open-question card's answers or explanation (H5).
    AnswerOpenQuestion,
    /// An open-question card dismissed (H5).
    DismissOpenQuestion,
    /// The page moving between its own cards: nothing reaches the host, taken and ignored.
    JumpToOpenQuestion,
    /// One of the page's host actions, by the bundle's own word.
    HostAction,
    /// The page asks for the host's accounts (S.A.K.'s Accounts dialog).
    OpenAccounts,
    /// The page asks to compact the conversation now (its context meter, or /compact; H7).
    Compact,
    /// The page's provider and model picker chose (selectionChanged): provider, model, effort,
    /// thinking. The page shows it at once; the host settles it with its next selectionCatalog.
    SelectionChanged,
    /// The page's /report command (runReport): a format word, never a place (H6 Report export).
    RunReport,
    // ---- The chat's attachments (AiChatContextStore). A path never comes from the page. ----
    /// The page's Attach: the host's native file dialog.
    PickFile,
    /// A picture by a path token: the token is never read; the host's native picture dialog
    /// opens instead.
    AttachMedia,
    /// A picture the technician pasted, as its bytes: the host writes it into the chat's folder.
    AttachImageData,
    /// Takes an attached item back out of the chat, by the id the host gave it.
    RemoveAttachment,
    /// Files dropped on the page, by path: refused, and the paths are never read.
    DroppedUris,
    /// A file to open, by path: refused, and the path is never read.
    OpenFile,
    // ---- The chat's sessions (H6). ----
    /// The page's header title renamed the open chat (renameSession {name}); the name the session
    /// took reaches the page as the session's own sessionNamed event.
    RenameSession,
    /// A user message's "Fork Conversation": a new chat copying the open one's finished turns
    /// (forkSession {lastTurnId?, attachmentEpoch?}).
    ForkSession,
    /// A user message's "Rewind Conversation to Here": a new chat cut before that message, its
    /// text back in the composer (rewindConversation {sourceSessionId, itemId, turnId,
    /// lastTurnId?, text, imageCount, attachmentEpoch?}).
    RewindConversation,
    /// The history palette opened: the host answers with the chats it keeps (listSessions {}).
    ListSessions,
    /// A history row was chosen: the host opens that chat in the page (resumeSession {sessionId,
    /// attachmentEpoch?}).
    ResumeSession,
};

/// One page command: its kind and the message as the schema allowed it.
struct AiPageCommand {
    AiPageCommandKind kind{AiPageCommandKind::Ready};
    QJsonObject message;
};

/// The wire type of each command S.A.K. takes, in AiPageCommandKind order.
[[nodiscard]] QStringList aiHandledPageMessageTypes();
/// The host-to-page types S.A.K. sends.
[[nodiscard]] QStringList aiHostMessageTypes();

/// Decodes a page message S.A.K. takes; anything else is refused with the reason.
[[nodiscard]] std::expected<AiPageCommand, QString> aiDecodePageMessage(const QJsonObject& message);

/// Whether the host may post @p message: a type it sends, and no backend but the model API.
/// openQuestions, whose snapshot another part of the host builds, is also checked field for field
/// as its schema allows it (required fields, field types, enumerations, limits, no other field).
[[nodiscard]] std::expected<void, QString> aiCheckHostMessage(const QJsonObject& message);

/// The first backend anywhere in @p value ("backend" or "sourceBackend") other than the model
/// API, if any.
[[nodiscard]] std::optional<QString> aiForeignBackend(const QJsonValue& value);

// ======================================================================================
// Host-to-page builders
// ======================================================================================

/// restoreState: the state the page saved last, or null when there is none.
[[nodiscard]] QJsonObject aiRestoreStateMessage(const QJsonValue& saved_state);
/// uiTable: English carries no table (the bundle's own); any other locale carries @p table.
[[nodiscard]] QJsonObject aiUiTableMessage(const QString& locale,
                                           const std::optional<QJsonObject>& table);

/// One mode the host offers (hostProfile.modes).
struct AiChatHostMode {
    QString id;
    QString label;
    QString detail;
    /// Shift+Tab reaches it.
    bool cycled{false};
};

/// What the host tells the page about itself (init.hostProfile).
struct AiChatHostProfile {
    QString assistant_name;
    QString product_name;
    /// The S.A.K. mark, an inline SVG document. AiChatController sends S.A.K.'s app icon
    /// (aiChatMarkSvg) for its device pixel ratio when this is empty.
    QString mark_svg;
    QList<AiChatHostMode> modes;
    QString initial_mode_id;
    /// Surfaces the page hides (the schema's vocabulary: history, rename, fork, rewind,
    /// rewindCode, archiveSession, saveHistory, attachFiles, attachImages, mentions, onboarding).
    QStringList hidden_surfaces;
};

/// The words of the empty chat.
struct AiChatInitText {
    QString empty_state_hint;
    QString composer_placeholder;
};

/// init: the page's settings, the host profile and its theme ({mode, roles}, AiChatTheme).
[[nodiscard]] QJsonObject aiInitMessage(const AiChatInitText& text,
                                        const AiChatHostProfile& profile,
                                        const QJsonObject& theme);
/// hostTheme: the theme again, after a theme change.
[[nodiscard]] QJsonObject aiHostThemeMessage(const QJsonObject& theme);
[[nodiscard]] QJsonObject aiHostModeChangedMessage(const QString& mode_id);
/// agentEvent: one event of the conversation (H1's codec).
[[nodiscard]] QJsonObject aiAgentEventMessage(const AiAgentEvent& event);
[[nodiscard]] QJsonObject aiTurnAcceptedMessage(const QString& local_id,
                                                const QString& turn_id,
                                                const std::optional<QString>& user_message_id,
                                                const QString& disposition);
[[nodiscard]] QJsonObject aiSendFailedMessage(const QString& local_id, const QString& reason);
[[nodiscard]] QJsonObject aiQueuedWithdrawnMessage(const QString& local_id);
[[nodiscard]] QJsonObject aiWithdrawRefusedMessage(const QString& local_id, const QString& reason);
/// notice: @p level is info, warning or error.
[[nodiscard]] QJsonObject aiNoticeMessage(const QString& level, const QString& text);
[[nodiscard]] QJsonObject aiConversationClearedMessage();
[[nodiscard]] QJsonObject aiFocusInputMessage();
/// reportCommandResult: whether the page's /report command @p request_id wrote a report (the page
/// clears its draft when it did).
[[nodiscard]] QJsonObject aiReportCommandResultMessage(const QString& request_id, bool accepted);
/// sessionInfo: the open chat's id (@p session_id, its folder's session id) and @p model_id, the
/// model the picker's catalog holds now ("" when none is chosen), with canEditSessions true. The
/// page keys its open-question cards on the id: a snapshot of another chat is not shown, and a
/// sessionInfo with another id clears the cards it shows. sideChat and contextLimit are left
/// out (the page's meter reads contextUsage, not contextLimit).
[[nodiscard]] QJsonObject aiSessionInfoMessage(const QString& model_id, const QString& session_id);
/// restoreDraft: @p text back in the composer (a rewind's card text).
[[nodiscard]] QJsonObject aiRestoreDraftMessage(const QString& text);
/// surfaceState: the open chat's id, the host's attachment generation (the page keeps the higher
/// of its own and this one) and, while one runs, the turn running now (@p active_turn_id). The
/// page takes its activeTurnId from it, so none means no turn runs.
[[nodiscard]] QJsonObject aiSurfaceStateMessage(
    const QString& session_id,
    qint64 attachment_epoch,
    const std::optional<QString>& active_turn_id = std::nullopt);

/// One chat in the history palette (a sessionList row).
struct AiChatHistoryRow {
    QString session_id;
    QString title;
    /// Named by a rename or its first message (its title is not the default one).
    bool is_named{false};
    QDateTime created_at;
    QDateTime updated_at;
    /// A reply runs in it now (only the open chat's can).
    bool running{false};
    int turn_count{0};
    /// A fork or a rewind's copy of another chat.
    bool is_fork{false};
};

/// sessionList: @p rows as the palette lists them (in this order), none archived (S.A.K. archives
/// nothing), and the open questions waiting in each chat that has any (@p open_question_counts,
/// by chat id).
[[nodiscard]] QJsonObject aiSessionListMessage(const QList<AiChatHistoryRow>& rows,
                                               const QHash<QString, int>& open_question_counts);
/// historyLoaded: chat @p session_id's conversation (@p items, as item snapshots) and its task
/// list (@p todos), so the page shows an opened chat as it was, under its @p name (the page's
/// title, which a historyLoaded replaces; empty: none).
[[nodiscard]] QJsonObject aiHistoryLoadedMessage(const QString& session_id,
                                                 const QList<AiTranscriptItem>& items,
                                                 const QList<AiTodoItem>& todos,
                                                 const QString& name = {});
/// attachmentAdded: an item the host attached ({id, name, mediaType, sizeBytes}), with the page's
/// @p request_id when it asked by one.
[[nodiscard]] QJsonObject aiAttachmentAddedMessage(const QString& id,
                                                   const QString& name,
                                                   const QString& media_type,
                                                   qint64 size_bytes,
                                                   const QString& request_id);
/// attachmentRejected: why @p name was not attached, with the page's @p request_id when it asked
/// by one.
[[nodiscard]] QJsonObject aiAttachmentRejectedMessage(const QString& name,
                                                      const QString& reason,
                                                      const QString& request_id);
[[nodiscard]] QJsonObject aiAttachmentsClearedMessage();
/// A host message of @p type with nothing else in it yet: the protocol's own builders' start,
/// shared with ai_chat_attachment_messages.cpp.
[[nodiscard]] QJsonObject aiTypedHostMessage(QLatin1StringView type);
/// authState: whether the chat can send now (always the model API backend); @p detail, when not
/// empty, says why not.
[[nodiscard]] QJsonObject aiAuthStateMessage(QLatin1StringView status, const QString& detail);

// ======================================================================================
// The provider and model picker (selectionCatalog to the page, selectionChanged from it)
// ======================================================================================

/// The most providers and models a selectionCatalog carries (host-to-webview.schema.json).
inline constexpr qsizetype kAiChatMaxSelectionProviders = 32;
inline constexpr qsizetype kAiChatMaxSelectionModels = 512;

/// The reasoning effort words the schemas allow, in order.
[[nodiscard]] QStringList aiChatEffortLevels();

/// One provider the picker offers (selectionCatalog.providers[]). @p id is lowercase letters,
/// digits and hyphens, a letter first, at most 48 characters; @p label 1..80 characters.
struct AiChatProviderChoice {
    QString id;
    QString label;
    bool is_local{false};
};

/// How a model takes thinking: a toggle, or a choice of budgets.
struct AiChatThinkingChoice {
    enum class Kind : std::uint8_t {
        Toggle,
        Budget,
    };
    Kind kind{Kind::Toggle};
    /// Toggle: on unless the user turns it off.
    bool is_on_by_default{false};
    /// Budget: 1..12 budgets, each at least 1.
    QList<qint64> budgets;
    /// Budget: whether "off" is offered beside the budgets.
    bool can_turn_off{false};
};

/// One model the picker offers (selectionCatalog.models[]).
struct AiChatModelChoice {
    QString provider_id;
    /// 1..200 characters.
    QString model_id;
    /// 1..80 characters.
    QString label;
    bool is_default{false};
    std::optional<qint64> context_limit;
    /// Effort words (aiChatEffortLevels); empty: the model takes no effort setting.
    QStringList efforts;
    std::optional<QString> default_effort;
    std::optional<AiChatThinkingChoice> thinking;
};

/// A choice of provider, model, effort and thinking (selectionCatalog.selection, and what the
/// page's selectionChanged carries). Every part is optional, as in the schema.
struct AiChatSelection {
    std::optional<QString> provider_id;
    std::optional<QString> model_id;
    std::optional<QString> effort;
    std::optional<bool> thinking_on;
    std::optional<qint64> thinking_budget;
    bool operator==(const AiChatSelection&) const = default;
};

/// Everything the picker shows: what it offers and the choice now.
struct AiChatSelectionCatalog {
    /// At most kAiChatMaxSelectionProviders.
    QList<AiChatProviderChoice> providers;
    /// At most kAiChatMaxSelectionModels.
    QList<AiChatModelChoice> models;
    AiChatSelection selection;
};

/// selectionCatalog: the picker's choices and the choice now. Nothing is trimmed or guessed:
/// aiCheckHostMessage refuses a catalog the schema refuses (an id, a label or a count out of
/// bounds), and the host does not post it.
[[nodiscard]] QJsonObject aiSelectionCatalogMessage(const AiChatSelectionCatalog& catalog);
/// The selection a decoded selectionChanged carries (its "selection" object).
[[nodiscard]] AiChatSelection aiSelectionFromJson(const QJsonObject& selection);

}  // namespace sak::ai
