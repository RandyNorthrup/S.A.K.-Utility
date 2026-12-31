// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_controller.h"

#include "sak/ai/agent/ai_attached_workflow.h"
#include "sak/ai/agent/ai_chat_report.h"
#include "sak/ai_chat/ai_chat_bridge.h"
#include "sak/ai_chat/ai_chat_theme.h"
#include "sak/logger.h"

#include <QBuffer>
#include <QByteArray>
#include <QCoreApplication>
#include <QFileInfo>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QPixmap>
#include <QSize>
#include <QUuid>

#include <algorithm>
#include <array>
#include <utility>

namespace sak::ai {

namespace {

constexpr auto kProductName = "S.A.K. Utility";

/// S.A.K.'s access modes and their page mode ids.
struct ModeId {
    AiAccessMode mode{AiAccessMode::Invalid};
    QLatin1StringView id;
};

constexpr auto kModeIds = std::to_array<ModeId>({
    {.mode = AiAccessMode::ChatAndResearch, .id = kAiChatModeChat},
    {.mode = AiAccessMode::AssistedFullAccess, .id = kAiChatModeAssisted},
    {.mode = AiAccessMode::UnattendedFullAccess, .id = kAiChatModeUnattended},
});

/// The page surfaces that need the host's attachments (its dialog and the chat's context store).
constexpr auto kAttachmentSurfaces = std::to_array<QLatin1StringView>({
    QLatin1StringView("attachFiles"),
    QLatin1StringView("attachImages"),
});

/// The surfaces that show only where the host forks and rewinds the chat (H6). rewindCode is not
/// one: S.A.K. offers no code rewind, so it stays hidden.
constexpr auto kSessionSwitchSurfaces = std::to_array<QLatin1StringView>({
    QLatin1StringView("fork"),
    QLatin1StringView("rewind"),
});

/// What the host offers decides what shows: the attachment surfaces are hidden without its
/// attachments, and fork and rewind show only where it forks and rewinds the chat.
void applyHostOffers(const AiChatControllerOptions& options, QStringList& hidden) {
    if (!options.attachments.offered()) {
        for (const QLatin1StringView surface : kAttachmentSurfaces) {
            if (!hidden.contains(surface)) {
                hidden.append(QString(surface));
            }
        }
    }
    if (options.fork_session && options.rewind_conversation) {
        for (const QLatin1StringView surface : kSessionSwitchSurfaces) {
            hidden.removeAll(QString(surface));
        }
    }
    // H6: the history palette shows only where the host lists the chats and opens one.
    const QString history = QStringLiteral("history");
    if ((!options.list_sessions || !options.resume_session) && !hidden.contains(history)) {
        hidden.append(history);
    }
}

/// The attachment generation @p message carries; none when it carries none.
std::optional<qint64> attachmentEpochOf(const QJsonObject& message) {
    const QJsonValue epoch = message.value(QStringLiteral("attachmentEpoch"));
    if (!epoch.isDouble()) {
        return std::nullopt;
    }
    return static_cast<qint64>(epoch.toDouble());
}

/// @p key's string, or none when @p message has no string there.
std::optional<QString> optionalString(const QJsonObject& message, const char* key) {
    const QJsonValue value = message.value(QLatin1String(key));
    return value.isString() ? std::optional<QString>(value.toString()) : std::nullopt;
}

QString stringField(const QJsonObject& message, const char* key) {
    return message.value(QLatin1String(key)).toString();
}

QList<AiQuestionAnswer> answersFrom(const QJsonArray& array) {
    QList<AiQuestionAnswer> answers;
    for (const QJsonValue value : array) {
        const QJsonObject item = value.toObject();
        AiQuestionAnswer answer;
        answer.question_id = stringField(item, "questionId");
        if (item.contains(QStringLiteral("selectedLabel"))) {
            answer.selected_label = stringField(item, "selectedLabel");
        }
        if (item.contains(QStringLiteral("selectedLabels"))) {
            QStringList labels;
            for (const QJsonValue label : item.value(QStringLiteral("selectedLabels")).toArray()) {
                labels.append(label.toString());
            }
            answer.selected_labels = labels;
        }
        if (item.contains(QStringLiteral("freeText"))) {
            answer.free_text = stringField(item, "freeText");
        }
        answers.append(answer);
    }
    return answers;
}

/// Joins consecutive deltas of one item field, keeping their order.
QList<AiTextDeltaEvent> joined(const QList<AiTextDeltaEvent>& deltas) {
    QList<AiTextDeltaEvent> out;
    for (const AiTextDeltaEvent& delta : deltas) {
        if (!out.isEmpty() && out.last().item_id == delta.item_id &&
            out.last().field == delta.field) {
            out.last().delta += delta.delta;
        } else {
            out.append(delta);
        }
    }
    return out;
}

QList<AiChatHostMode> sakModes() {
    return {
        {
            .id = QString(kAiChatModeChat),
            .label = QCoreApplication::translate("AiChatController", "Chat and Research"),
            .detail = QCoreApplication::translate(
                "AiChatController", "Answers and looks things up. Changes nothing on this PC."),
            .cycled = true,
        },
        {
            .id = QString(kAiChatModeAssisted),
            .label = QCoreApplication::translate("AiChatController", "Assisted"),
            .detail = QCoreApplication::translate("AiChatController",
                                                  "Asks you before every command it runs."),
            .cycled = true,
        },
        {
            .id = QString(kAiChatModeUnattended),
            .label = QCoreApplication::translate("AiChatController", "Unattended"),
            .detail = QCoreApplication::translate(
                "AiChatController",
                "Works without asking at each step after one confirmation. Catastrophic steps are "
                "refused."),
            .cycled = false,
        },
    };
}

/// The icon drawn @p side device pixels square as PNG bytes; empty when it cannot be drawn.
QByteArray iconPng(int side) {
    const QIcon icon{QString::fromLatin1(kAiChatMarkIconResource)};
    // Drawn at a device pixel ratio of 1: the size asked is the size in device pixels.
    QImage image = icon.pixmap(QSize(side, side), 1.0).toImage();
    if (image.isNull()) {
        return {};
    }
    if (image.size() != QSize(side, side)) {
        image = image.scaled(side, side, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly) ||
        !image.convertToFormat(QImage::Format_ARGB32).save(&buffer, "PNG")) {
        return {};
    }
    return png;
}

}  // namespace

std::optional<AiAccessMode> aiChatAccessModeFor(const QString& mode_id) {
    for (const ModeId& entry : kModeIds) {
        if (mode_id == entry.id) {
            return entry.mode;
        }
    }
    return std::nullopt;
}

QString aiChatModeIdFor(AiAccessMode mode) {
    for (const ModeId& entry : kModeIds) {
        if (mode == entry.mode) {
            return entry.id.toString();
        }
    }
    return {};
}

QString aiChatMarkSvg(qreal device_pixel_ratio) {
    const qreal ratio = device_pixel_ratio > 0 ? device_pixel_ratio : 1.0;
    const int side = qMax(1, qRound(kAiChatMarkCssPx * ratio));
    const QString box = QString::number(side);
    const QString name = QLatin1String(kProductName);
    QString svg = QStringLiteral(
                      "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"%1\" height=\"%1\" "
                      "viewBox=\"0 0 %1 %1\" role=\"img\" aria-label=\"%2\"><title>%2</title>")
                      .arg(box, name);
    const QByteArray png = iconPng(side);
    if (png.isEmpty()) {
        logWarning("AI chat: S.A.K.'s icon ({}) could not be drawn for the chat's mark",
                   kAiChatMarkIconResource);
    } else {
        svg +=
            QStringLiteral("<image width=\"%1\" height=\"%1\" href=\"data:image/png;base64,%2\"/>")
                .arg(box, QString::fromLatin1(png.toBase64()));
    }
    svg += QStringLiteral("</svg>");
    return svg;
}

AiChatControllerOptions aiChatDefaultOptions() {
    AiChatControllerOptions options;
    options.text = {
        .empty_state_hint = QCoreApplication::translate(
            "AiChatController", "Ask about this PC, or describe what needs fixing."),
        .composer_placeholder = QCoreApplication::translate("AiChatController",
                                                            "Message the AI assistant"),
    };
    options.profile = {
        .assistant_name = QCoreApplication::translate("AiChatController", "AI Assistant"),
        .product_name = QLatin1String(kProductName),
        // Empty: S.A.K.'s app icon, drawn at init for the view's device pixel ratio.
        .mark_svg = {},
        .modes = sakModes(),
        .initial_mode_id = QString(kAiChatModeChat),
        // What this build cannot do yet stays out of sight: fork and rewind until the host offers
        // them (sessions, H6), the "@" mentions menu (0.10.0 names no context source), and the
        // bundle's own onboarding (S.A.K. sets a provider up in its Accounts dialog). History is
        // not in the list: it shows where the host lists and opens chats (list_sessions and
        // resume_session) and is hidden at init where it does not. rewindCode
        // (0.18.2-sak.3) stays hidden even once fork and rewind show: S.A.K. offers neither
        // "Rewind Code to Here" nor "Fork and Rewind", the two items that send rewindCode.
        // Attaching files and pictures shows when the host offers it
        // (AiChatControllerOptions::attachments); without it the controller hides them at init.
        // The header's rename shows: the session renames. archiveSession and saveHistory
        // (0.18.2-sak.4) stay hidden even once history shows: S.A.K. offers no archive (the
        // row's Archive/Unarchive button and its Delete key) and no Save of a history row.
        .hidden_surfaces =
            {
                QStringLiteral("fork"),
                QStringLiteral("rewind"),
                QStringLiteral("rewindCode"),
                QStringLiteral("archiveSession"),
                QStringLiteral("saveHistory"),
                QStringLiteral("mentions"),
                QStringLiteral("onboarding"),
            },
    };
    options.theme = [] {
        return aiChatCurrentTheme();
    };
    return options;
}

AiChatController::AiChatController(AiChatBridge* bridge,
                                   IAiAgentSession* session,
                                   AiChatControllerOptions options,
                                   QObject* parent)
    : QObject(parent), m_bridge(bridge), m_session(session), m_options(std::move(options)) {
    m_delta_timer.setSingleShot(true);
    m_delta_timer.setInterval(kAiTextDeltaBatchMs);
    connect(&m_delta_timer, &QTimer::timeout, this, &AiChatController::flushTextDeltas);
    m_stopping_timer.setSingleShot(true);
    m_stopping_timer.setInterval(m_options.stopping_notice_delay_ms);
    connect(&m_stopping_timer, &QTimer::timeout, this, &AiChatController::onStoppingDelayElapsed);
    if (m_bridge != nullptr) {
        connect(m_bridge, &WebHostBridge::hostReady, this, &AiChatController::onHostReady);
        connect(m_bridge, &WebHostBridge::messageFromPage, this, &AiChatController::onPageMessage);
    }
    if (m_session != nullptr) {
        m_session->setEventSink([this](const AiAgentEvent& event) { onAgentEvent(event); });
    }
}

AiChatController::~AiChatController() {
    if (m_session != nullptr) {
        m_session->setEventSink({});
    }
}

void AiChatController::onHostReady() {
    if (m_state == State::Failed) {
        return;
    }
    // The first hostReady, or the page's script starting again (a reload): either way the page
    // listens now and waits for its state, and says ready once it has mounted.
    m_state = State::AwaitingReady;
    postNow(aiRestoreStateMessage(m_options.restored_state));
    postNow(aiUiTableMessage(m_options.locale, m_options.ui_table));
}

void AiChatController::themeChanged() {
    if (m_state == State::Ready && m_options.theme) {
        postNow(aiHostThemeMessage(m_options.theme()));
    }
}

void AiChatController::setMode(const QString& mode_id) {
    const auto offered =
        std::ranges::any_of(m_options.profile.modes,
                            [&mode_id](const AiChatHostMode& mode) { return mode.id == mode_id; });
    if (!offered) {
        logWarning("AI chat: the host settled a mode the chat does not offer ({})",
                   mode_id.toStdString());
        return;
    }
    // The mode that holds: what a later init (a reload's) starts on.
    m_options.profile.initial_mode_id = mode_id;
    post(aiHostModeChangedMessage(mode_id));
}

void AiChatController::setAccessMode(AiAccessMode mode) {
    const QString mode_id = aiChatModeIdFor(mode);
    if (mode_id.isEmpty()) {
        logWarning("AI chat: the host settled no access mode");
        return;
    }
    setMode(mode_id);
}

void AiChatController::postSelectionCatalog(const AiChatSelectionCatalog& catalog) {
    const QJsonObject message = aiSelectionCatalogMessage(catalog);
    // S.A.K.'s values, checked against the schema before the page sees them: nothing is trimmed.
    if (const auto allowed = aiCheckHostMessage(message); !allowed) {
        logWarning("AI chat: the model picker's choices were refused ({})",
                   allowed.error().toStdString());
        return;
    }
    m_selection_message = message;
    m_selection_catalog = catalog;
    if (m_state == State::Ready) {
        postNow(message);
    }
}

void AiChatController::postSessionInfo(const QString& model_id, const QString& session_id) {
    m_session_info = aiSessionInfoMessage(model_id, session_id);
    if (m_state == State::Ready) {
        postNow(m_session_info);
    }
}

void AiChatController::postSurfaceState(const QString& session_id, qint64 attachment_epoch) {
    m_surface_state = std::pair(session_id, attachment_epoch);
    if (m_state == State::Ready) {
        postNow(surfaceStateNow());
    }
}

QJsonObject AiChatController::surfaceStateNow() const {
    // The page takes activeTurnId from surfaceState: a page that reloaded while a turn runs is
    // told that turn, so its Stop stays and the turn ends on it as on any page.
    if (!m_surface_state) {
        return {};
    }
    return aiSurfaceStateMessage(m_surface_state->first,
                                 m_surface_state->second,
                                 m_turn_running ? std::optional<QString>(m_running_turn_id)
                                                : std::nullopt);
}

void AiChatController::postConversationCleared() {
    // The old conversation's batched text first: nothing of it may arrive after the reset.
    flushTextDeltas();
    turnEnded();
    // The old chat's id goes with it; the next chat's sessionInfo and surfaceState replace it.
    m_session_info = QJsonObject();
    m_surface_state.reset();
    post(aiConversationClearedMessage());
    if (m_options.attachments.offered()) {
        post(aiAttachmentsClearedMessage());
    }
}

void AiChatController::setAuthState(QLatin1StringView status, const QString& detail) {
    post(aiAuthStateMessage(status, detail));
}

void AiChatController::focusComposer() {
    post(aiFocusInputMessage());
}

void AiChatController::postNotice(const QString& level, const QString& text) {
    post(aiNoticeMessage(level, text));
}

void AiChatController::postOpenQuestions(const QJsonObject& message) {
    // Built outside the protocol's own builders, so checked field for field first. A snapshot the
    // page would refuse is not posted and the last good one stays; the chat goes on.
    if (const auto refused = openQuestionsRefusal(message)) {
        logWarning("AI chat: open questions for the page were refused ({})",
                   refused->toStdString());
        return;
    }
    m_open_questions = message;
    if (m_state == State::Ready) {
        postNow(message);
    }
}

std::optional<QString> AiChatController::openQuestionsRefusal(const QJsonObject& message) {
    const QString type = stringField(message, "type");
    if (type != host_message::kOpenQuestions) {
        return tr("they came as a '%1' message").arg(type);
    }
    if (const auto allowed = aiCheckHostMessage(message); !allowed) {
        return allowed.error();
    }
    return std::nullopt;
}

void AiChatController::flushTextDeltas() {
    m_delta_timer.stop();
    const QList<AiTextDeltaEvent> deltas = joined(std::exchange(m_pending_deltas, {}));
    for (const AiTextDeltaEvent& delta : deltas) {
        post(aiAgentEventMessage(AiAgentEvent(delta)));
    }
}

void AiChatController::onAgentEvent(const AiAgentEvent& event) {
    if (const auto* delta = std::get_if<AiTextDeltaEvent>(&event)) {
        m_pending_deltas.append(*delta);
        if (!m_delta_timer.isActive()) {
            m_delta_timer.start();
        }
        return;
    }
    flushTextDeltas();
    post(aiAgentEventMessage(event));
    noteTurnState(event);
    if (std::holds_alternative<AiApprovalRequestedEvent>(event)) {
        Q_EMIT approvalWaiting();
    }
}

void AiChatController::post(const QJsonObject& message) {
    if (m_state == State::Failed) {
        return;
    }
    if (m_state == State::Ready) {
        postNow(message);
        return;
    }
    if (m_before_ready.size() >= kAiMaxMessagesBeforeReady) {
        fail(tr("More than %1 messages waited for the chat page to be ready.")
                 .arg(kAiMaxMessagesBeforeReady));
        return;
    }
    m_before_ready.append(message);
}

void AiChatController::postNow(const QJsonObject& message) {
    if (m_bridge.isNull()) {
        fail(tr("The chat page's bridge is gone."));
        return;
    }
    if (!m_bridge->post(message)) {
        logWarning("AI chat: a message to the page was refused ({})",
                   message.value(QStringLiteral("type")).toString().toStdString());
    }
}

void AiChatController::fail(const QString& reason) {
    if (m_state == State::Failed) {
        return;
    }
    m_state = State::Failed;
    m_failure = reason;
    m_delta_timer.stop();
    m_stopping_timer.stop();
    m_pending_deltas.clear();
    m_before_ready.clear();
    logWarning("AI chat: {}", reason.toStdString());
    Q_EMIT contractError(reason);
}

void AiChatController::onPageMessage(const QJsonObject& message) {
    if (m_state == State::Failed) {
        return;
    }
    const auto command = aiDecodePageMessage(message);
    if (!command) {
        // The bridge validated it already; a message that fails here is a programming error in
        // the bridge's wiring, refused all the same.
        fail(command.error());
        return;
    }
    const bool is_ready = command->kind == AiPageCommandKind::Ready;
    if (m_state != State::Ready && !is_ready) {
        fail(tr("The chat page sent '%1' before it was ready.").arg(stringField(message, "type")));
        return;
    }
    (this->*handlerFor(command->kind))(message);
}

AiChatController::Handler AiChatController::handlerFor(AiPageCommandKind kind) {
    using C = AiChatController;
    using K = AiPageCommandKind;
    struct Entry {
        AiPageCommandKind kind{AiPageCommandKind::Ready};
        Handler handler{nullptr};
    };
    // Each kind beside its handler, and checked in order below: a handler in the wrong place
    // would answer another message type.
    static constexpr auto kHandlers = std::to_array<Entry>({
        {.kind = K::Ready, .handler = &C::handleReady},
        {.kind = K::SaveState, .handler = &C::handleSaveState},
        {.kind = K::SendMessage, .handler = &C::handleSend},
        {.kind = K::CancelTurn, .handler = &C::handleCancel},
        {.kind = K::WithdrawQueued, .handler = &C::handleWithdraw},
        {.kind = K::DecideApproval, .handler = &C::handleDecide},
        {.kind = K::AnswerQuestion, .handler = &C::handleAnswer},
        {.kind = K::CancelQuestion, .handler = &C::handleCancelQuestion},
        {.kind = K::ClarifyQuestion, .handler = &C::handleClarify},
        {.kind = K::HostModeSelected, .handler = &C::handleMode},
        {.kind = K::ContextMeterText, .handler = &C::handleMeter},
        {.kind = K::InputFocusChanged, .handler = &C::handleIgnored},
        {.kind = K::SurfaceFocused, .handler = &C::handleIgnored},
        {.kind = K::CopyText, .handler = &C::handleCopy},
        {.kind = K::OpenExternal, .handler = &C::handleOpenExternal},
        {.kind = K::ClearConversation, .handler = &C::handleClear},
        {.kind = K::WebviewError, .handler = &C::handleWebviewError},
        {.kind = K::ReportWebviewError, .handler = &C::handleWebviewError},
        // The open-question cards (H5) and the page's requests of the host.
        {.kind = K::AnswerOpenQuestion, .handler = &C::handleAnswerOpen},
        {.kind = K::DismissOpenQuestion, .handler = &C::handleDismissOpen},
        // The page's own: it scrolls to the card itself.
        {.kind = K::JumpToOpenQuestion, .handler = &C::handleIgnored},
        {.kind = K::HostAction, .handler = &C::handleHostAction},
        {.kind = K::OpenAccounts, .handler = &C::handleOpenAccounts},
        {.kind = K::Compact, .handler = &C::handleCompact},
        {.kind = K::SelectionChanged, .handler = &C::handleSelection},
        {.kind = K::RunReport, .handler = &C::handleRunReport},
        // The chat's attachments.
        {.kind = K::PickFile, .handler = &C::handlePickFile},
        {.kind = K::AttachMedia, .handler = &C::handleAttachMedia},
        {.kind = K::AttachImageData, .handler = &C::handleAttachImageData},
        {.kind = K::RemoveAttachment, .handler = &C::handleRemoveAttachment},
        {.kind = K::DroppedUris, .handler = &C::handleDroppedUris},
        {.kind = K::OpenFile, .handler = &C::handleOpenFile},
        // The chat's sessions (H6).
        {.kind = K::RenameSession, .handler = &C::handleRenameSession},
        {.kind = K::ForkSession, .handler = &C::handleForkSession},
        {.kind = K::RewindConversation, .handler = &C::handleRewindConversation},
        {.kind = K::ListSessions, .handler = &C::handleListSessions},
        {.kind = K::ResumeSession, .handler = &C::handleResumeSession},
    });
    static_assert(kHandlers.size() ==
                  static_cast<std::size_t>(AiPageCommandKind::ResumeSession) + 1);
    static_assert([] {
        for (std::size_t at = 0; at < kHandlers.size(); ++at) {
            if (static_cast<std::size_t>(kHandlers.at(at).kind) != at) {
                return false;
            }
        }
        return true;
    }());
    return kHandlers.at(static_cast<std::size_t>(kind)).handler;
}

void AiChatController::handleReady(const QJsonObject& /*message*/) {
    if (m_state != State::AwaitingReady) {
        fail(m_state == State::Ready
                 ? tr("The chat page said it was ready a second time.")
                 : tr("The chat page said it was ready before the host answered its hello."));
        return;
    }
    const QJsonObject theme = m_options.theme ? m_options.theme() : QJsonObject();
    AiChatHostProfile profile = m_options.profile;
    applyHostOffers(m_options, profile.hidden_surfaces);
    if (profile.mark_svg.isEmpty()) {
        profile.mark_svg = aiChatMarkSvg(m_options.device_pixel_ratio);
    }
    postNow(aiInitMessage(m_options.text, profile, theme));
    postNow(aiAuthStateMessage(m_session != nullptr ? kAiAuthSignedIn : kAiAuthSignedOut,
                               m_session != nullptr ? QString() : tr("No AI session is open.")));
    m_state = State::Ready;
    for (const QJsonObject& held : std::exchange(m_before_ready, {})) {
        postNow(held);
    }
    // A Retry's page: the chat as the session holds it now replaces the page's last save (taken
    // while idle, so without the running turn's message or what streamed while no page was
    // there). Before the running turn is restored: the page's historyLoaded clears its running
    // turn, and the surfaceState after it sets the turn again.
    repostOpenChatHistory();
    adoptRunningTurn();
    // The kept state after what was held: a held conversationCleared resets the page's chat id
    // and cards, so the open chat's sessionInfo and cards must come after it, never before.
    postKeptHostState();
    Q_EMIT ready();
}

void AiChatController::repostOpenChatHistory() {
    if (!m_options.open_chat_history) {
        return;
    }
    const std::optional<QJsonObject> history = m_options.open_chat_history();
    if (!history) {
        return;
    }
    // The session's conversation already holds the text still batched here: sent first, the
    // history replaces it; sent after, the page would show it twice.
    flushTextDeltas();
    postNow(*history);
}

void AiChatController::adoptRunningTurn() {
    if (m_session == nullptr || m_turn_running) {
        return;
    }
    const QString running = m_session->activeTurnId();
    if (running.isEmpty()) {
        return;
    }
    // As its turnStarted would have: surfaceState carries it (the page keeps Stop), and a Stop
    // gets the stopping notice; the turn's own end clears it as for any turn.
    m_turn_running = true;
    m_running_turn_id = running;
    m_stop_noted = false;
}

void AiChatController::handleSaveState(const QJsonObject& message) {
    // Kept for a reload too: the page's script starting again restores what it saved last.
    m_options.restored_state = message.value(QStringLiteral("state"));
    if (m_options.save_state) {
        m_options.save_state(m_options.restored_state);
    }
}

void AiChatController::handleSend(const QJsonObject& message) {
    const QString local_id = stringField(message, "localId");
    if (m_session == nullptr) {
        post(aiSendFailedMessage(local_id, tr("No AI session is open.")));
        return;
    }
    QStringList attachment_ids;
    for (const QJsonValue id : message.value(QStringLiteral("attachmentIds")).toArray()) {
        attachment_ids.append(id.toString());
    }
    // D-C24: the host's attached workflow, never one the page names, goes as the turn's pre-round
    // call (the host says itself when it took off one the catalog no longer lists).
    const std::optional<QString> flow_id =
        m_options.attached_workflow.offered() ? m_options.attached_workflow.take() : std::nullopt;
    QVector<AiHostCall> pre_round;
    if (flow_id.has_value()) {
        pre_round.append(aiAttachedWorkflowHostCall(
            QStringLiteral("call_attached_") + QUuid::createUuid().toString(QUuid::WithoutBraces),
            *flow_id));
    }
    // Ids only, as the host gave them: the session refuses one the chat's context does not hold.
    const auto accepted = m_session->sendMessage({
        .local_id = local_id,
        .text = stringField(message, "text"),
        .pre_round = pre_round,
        .display_text = {},
        .attachment_ids = attachment_ids,
    });
    if (!accepted) {
        if (flow_id.has_value()) {
            logWarning("AI chat: a message with the attached workflow {} was refused: {}",
                       flow_id->toStdString(),
                       accepted.error().toStdString());
        }
        post(aiSendFailedMessage(local_id, accepted.error()));
        return;
    }
    if (flow_id.has_value()) {
        m_options.attached_workflow.sent(*flow_id);
    }
    post(aiTurnAcceptedMessage(
        local_id, accepted->turn_id, accepted->user_message_id, accepted->disposition));
}

void AiChatController::postKeptHostState() {
    // State, not events: every ready (a reload's too) gets the latest of each. The chat's id
    // first: the page shows only the open questions of the chat it was told is open.
    if (!m_session_info.isEmpty()) {
        postNow(m_session_info);
    }
    // The host's attachment generation, and the turn running now: a page that reloaded mid-turn
    // learns both again.
    if (m_surface_state) {
        postNow(surfaceStateNow());
    }
    if (!m_selection_message.isEmpty()) {
        postNow(m_selection_message);
    }
    if (!m_open_questions.isEmpty()) {
        postNow(m_open_questions);
    }
}

void AiChatController::handleCancel(const QJsonObject& /*message*/) {
    if (m_session != nullptr) {
        // Every press reaches the session; stopping twice is harmless.
        m_session->stop();
    }
    // Once per turn: a second press neither restarts the delay nor adds a notice.
    if (m_turn_running && !m_stop_noted) {
        m_stop_noted = true;
        m_stopping_timer.start();
    }
}

void AiChatController::noteTurnState(const AiAgentEvent& event) {
    if (const auto* started = std::get_if<AiTurnStartedEvent>(&event)) {
        m_turn_running = true;
        m_running_turn_id = started->turn_id;
        m_stop_noted = false;
        m_stopping_timer.stop();
        return;
    }
    const auto* status = std::get_if<AiSessionStatusEvent>(&event);
    const bool idle = status != nullptr && status->status == QLatin1String("idle");
    if (idle || std::holds_alternative<AiTurnCompletedEvent>(event)) {
        turnEnded();
    }
}

void AiChatController::turnEnded() {
    m_turn_running = false;
    m_running_turn_id.clear();
    m_stop_noted = false;
    m_stopping_timer.stop();
}

void AiChatController::onStoppingDelayElapsed() {
    if (!m_turn_running) {
        return;
    }
    post(aiNoticeMessage(QString(kAiNoticeLevelInfo),
                         tr("Stopping: waiting for the running command to end.")));
}

void AiChatController::handleWithdraw(const QJsonObject& message) {
    const QString local_id = stringField(message, "localId");
    if (m_session == nullptr) {
        post(aiWithdrawRefusedMessage(local_id, tr("No AI session is open.")));
        return;
    }
    const auto withdrawn = m_session->withdrawQueued(local_id, stringField(message, "turnId"));
    post(withdrawn ? aiQueuedWithdrawnMessage(local_id)
                   : aiWithdrawRefusedMessage(local_id, withdrawn.error()));
}

void AiChatController::handleDecide(const QJsonObject& message) {
    if (m_session == nullptr) {
        return;
    }
    const auto decided = m_session->decideApproval(stringField(message, "approvalId"),
                                                   stringField(message, "choiceId"),
                                                   stringField(message, "feedback"));
    if (!decided) {
        refusedBySession(tr("The approval"), decided.error());
    }
}

void AiChatController::handleAnswer(const QJsonObject& message) {
    if (m_session == nullptr) {
        return;
    }
    answerWith(stringField(message, "userInputId"),
               message.value(QStringLiteral("answers")).toArray());
}

void AiChatController::answerWith(const QString& user_input_id, const QJsonArray& answers) {
    Q_ASSERT(m_session != nullptr);
    const auto answered = m_session->answerQuestion(user_input_id, answersFrom(answers));
    if (!answered) {
        refusedBySession(tr("The answer"), answered.error());
    }
}

void AiChatController::handleCancelQuestion(const QJsonObject& message) {
    if (m_session == nullptr) {
        return;
    }
    const auto cancelled = m_session->cancelQuestion(stringField(message, "userInputId"));
    if (!cancelled) {
        refusedBySession(tr("Canceling the question"), cancelled.error());
    }
}

void AiChatController::handleClarify(const QJsonObject& message) {
    if (m_session == nullptr) {
        return;
    }
    clarifyWith(stringField(message, "userInputId"), stringField(message, "text"));
}

void AiChatController::clarifyWith(const QString& user_input_id, const QString& text) {
    Q_ASSERT(m_session != nullptr);
    const auto clarified = m_session->clarifyQuestion(user_input_id, text);
    if (!clarified) {
        refusedBySession(tr("The clarification"), clarified.error());
    }
}

void AiChatController::handleAnswerOpen(const QJsonObject& message) {
    if (m_session == nullptr) {
        return;
    }
    const QString user_input_id = stringField(message, "userInputId");
    const QJsonObject reply = message.value(QStringLiteral("reply")).toObject();
    // The decoder let through exactly one of the reply's two shapes: the answers, or an
    // explanation in their place (a clarification, as the inline card's).
    if (reply.contains(QStringLiteral("answers"))) {
        answerWith(user_input_id, reply.value(QStringLiteral("answers")).toArray());
        return;
    }
    clarifyWith(user_input_id, stringField(reply, "explanation"));
}

void AiChatController::handleDismissOpen(const QJsonObject& message) {
    if (m_session == nullptr) {
        return;
    }
    const auto dismissed = m_session->dismissQuestion(stringField(message, "userInputId"));
    if (!dismissed) {
        refusedBySession(tr("Dismissing the question"), dismissed.error());
    }
}

void AiChatController::handleHostAction(const QJsonObject& message) {
    const QString action = stringField(message, "action");
    if (action == kAiChatInstructionsAction && m_options.attachments.offered()) {
        pickAndAttach(AiChatContextKind::Instruction, QString());
        return;
    }
    Q_EMIT hostActionRequested(action);
}

void AiChatController::handleOpenAccounts(const QJsonObject& /*message*/) {
    Q_EMIT accountsRequested();
}

void AiChatController::handleCompact(const QJsonObject& /*message*/) {
    // The user asked for it (the context meter, /compact): a refusal is said in the session's own
    // words (H7's: nothing to compact yet, a reply still running, a compaction already running)
    // and logged, never swallowed.
    if (m_session == nullptr) {
        refusedBySession(tr("Compacting the conversation"), tr("No AI session is open."));
        return;
    }
    const auto compacted = m_session->compact();
    if (!compacted) {
        logWarning("AI chat: compacting the conversation was refused: {}",
                   compacted.error().toStdString());
        refusedBySession(tr("Compacting the conversation"), compacted.error());
    }
}

void AiChatController::handleRenameSession(const QJsonObject& message) {
    // The user renamed the chat in the header. One path, as compact's: the session renames, and
    // its own sessionNamed event (the name it took) is the page's title; a refusal is said in the
    // session's words, never swallowed.
    if (m_session == nullptr) {
        refusedBySession(tr("Renaming the chat"), tr("No AI session is open."));
        return;
    }
    const auto renamed = m_session->renameSession(stringField(message, "name"));
    if (!renamed) {
        refusedBySession(tr("Renaming the chat"), renamed.error());
    }
}

void AiChatController::handleForkSession(const QJsonObject& message) {
    // A user message's "Fork Conversation": the host forks the open chat and opens the fork in
    // this page (it resets the page and tells it the new chat); a refusal is said.
    if (!m_options.fork_session) {
        refusedBySession(tr("Forking the chat"), tr("This chat cannot be forked here."));
        return;
    }
    const auto forked = m_options.fork_session(optionalString(message, "lastTurnId"),
                                               attachmentEpochOf(message));
    if (!forked) {
        refusedBySession(tr("Forking the chat"), forked.error());
    }
}

void AiChatController::handleRewindConversation(const QJsonObject& message) {
    // "Rewind Conversation to Here": the host opens a new chat cut before the card, and the card's
    // text goes back into the composer. The card's pictures (imageCount) do not come back.
    if (!m_options.rewind_conversation) {
        refusedBySession(tr("Rewinding the chat"), tr("This chat cannot be rewound here."));
        return;
    }
    const AiRewindRequest request{
        .source_session_id = stringField(message, "sourceSessionId"),
        .item_id = stringField(message, "itemId"),
        .turn_id = stringField(message, "turnId"),
        .last_turn_id = optionalString(message, "lastTurnId"),
        .text = stringField(message, "text"),
    };
    const auto draft = m_options.rewind_conversation(request, attachmentEpochOf(message));
    if (!draft) {
        refusedBySession(tr("Rewinding the chat"), draft.error());
        return;
    }
    post(aiRestoreDraftMessage(*draft));
}

void AiChatController::handleListSessions(const QJsonObject& /*message*/) {
    // The history palette opened: the host posts its chats to its pages (sessionList).
    if (!m_options.list_sessions) {
        refusedBySession(tr("Listing the chats"), tr("This page cannot list the chats."));
        return;
    }
    m_options.list_sessions();
}

void AiChatController::handleResumeSession(const QJsonObject& message) {
    // A history row: the host opens that chat in this page (it resets the page and tells it the
    // chat, its conversation and its cards); choosing the open chat does nothing.
    if (!m_options.resume_session) {
        refusedBySession(tr("Opening the chat"), tr("This page cannot open another chat."));
        return;
    }
    const auto resumed = m_options.resume_session(stringField(message, "sessionId"),
                                                  attachmentEpochOf(message));
    if (!resumed) {
        refusedBySession(tr("Opening the chat"), resumed.error());
    }
}

void AiChatController::postSessionList(const QJsonObject& message) {
    post(message);
}

void AiChatController::postHistoryLoaded(const QJsonObject& message) {
    post(message);
}

bool AiChatController::attachmentIsCurrent(const QJsonObject& message,
                                           const QString& name,
                                           const QString& request_id) {
    // The host's attachment generation: an attachment sent for the chat the page had before a
    // chat change is attached to neither chat (the host logs it); the page's pending attachment
    // is settled with why.
    const AiChatEpochVerdict verdict =
        m_options.attachments.admit_epoch(attachmentEpochOf(message));
    if (verdict == AiChatEpochVerdict::Current) {
        return true;
    }
    post(aiAttachmentRejectedMessage(
        name,
        verdict == AiChatEpochVerdict::Stale
            ? tr("The picture was not attached: the chat changed before it arrived.")
            : tr("The picture was not attached: the page named a chat change that never happened."),
        request_id));
    return false;
}

void AiChatController::refusedBySession(const QString& what, const QString& reason) {
    post(aiNoticeMessage(QString(kAiNoticeLevelWarning),
                         tr("%1 was not taken: %2").arg(what, reason)));
}

void AiChatController::handleMode(const QJsonObject& message) {
    const QString mode_id = stringField(message, "modeId");
    const auto offered =
        std::ranges::any_of(m_options.profile.modes,
                            [&mode_id](const AiChatHostMode& mode) { return mode.id == mode_id; });
    if (!offered) {
        logWarning("AI chat: the page chose a mode the host does not offer ({})",
                   mode_id.toStdString());
        return;
    }
    // The page shows its pick at once; put it back on the mode that holds, so nothing (Unattended
    // above all) shows as set before the host settles it, after its confirmation.
    if (mode_id != m_options.profile.initial_mode_id) {
        post(aiHostModeChangedMessage(m_options.profile.initial_mode_id));
    }
    Q_EMIT modeSelectionRequested(mode_id);
    if (const auto mode = aiChatAccessModeFor(mode_id)) {
        Q_EMIT accessModeRequested(*mode);
    }
}

void AiChatController::handleSelection(const QJsonObject& message) {
    const AiChatSelection selection =
        aiSelectionFromJson(message.value(QStringLiteral("selection")).toObject());
    if (!catalogOffers(selection)) {
        logWarning("AI chat: the page chose a provider or model the catalog does not offer");
        // The page shows its pick at once: put it back on the choice that holds.
        if (!m_selection_message.isEmpty()) {
            post(m_selection_message);
        }
        return;
    }
    Q_EMIT selectionRequested(selection);
}

bool AiChatController::catalogOffers(const AiChatSelection& selection) const {
    if (!m_selection_catalog) {
        return false;
    }
    const auto provider_offered = [&](const AiChatProviderChoice& provider) {
        return provider.id == selection.provider_id;
    };
    const auto model_offered = [&](const AiChatModelChoice& model) {
        return model.model_id == selection.model_id &&
               (!selection.provider_id || model.provider_id == *selection.provider_id);
    };
    const bool provider_ok = !selection.provider_id ||
                             std::ranges::any_of(m_selection_catalog->providers, provider_offered);
    const bool model_ok = !selection.model_id ||
                          std::ranges::any_of(m_selection_catalog->models, model_offered);
    return provider_ok && model_ok;
}

void AiChatController::handleMeter(const QJsonObject& message) {
    Q_EMIT statusTextChanged(stringField(message, "text"), stringField(message, "level"));
}

void AiChatController::handleCopy(const QJsonObject& message) {
    Q_EMIT copyRequested(stringField(message, "text"));
}

void AiChatController::handleOpenExternal(const QJsonObject& message) {
    // Exactly the page's string: a parse here could rewrite it out of the host's sight. The host
    // checks it and opens exactly that, or nothing.
    Q_EMIT externalHrefRequested(stringField(message, "url"));
}

void AiChatController::handleClear(const QJsonObject& /*message*/) {
    Q_EMIT newConversationRequested();
}

void AiChatController::handleWebviewError(const QJsonObject& message) {
    const QString detail = message.contains(QStringLiteral("message"))
                               ? stringField(message, "message")
                               : stringField(message, "code");
    logWarning("AI chat: the page reported an error ({}: {})",
               stringField(message, "source").toStdString(),
               detail.toStdString());
}

void AiChatController::handleIgnored(const QJsonObject& /*message*/) {}

// H6 Report export: the page names a format; the report goes into the chat's reports folder only,
// and the host's Save a copy... (AiChatReportBar) is the only way it goes anywhere else.
void AiChatController::handleRunReport(const QJsonObject& message) {
    const std::expected<QString, QString> written =
        writeReport(stringField(message, "argumentsText"));
    post(aiReportCommandResultMessage(stringField(message, "requestId"), written.has_value()));
    if (!written) {
        post(aiNoticeMessage(QString(kAiNoticeLevelWarning),
                             tr("No report was written: %1").arg(written.error())));
        return;
    }
    post(aiNoticeMessage(
        QString(kAiNoticeLevelInfo),
        tr("Report saved in this chat's reports folder: %1").arg(QFileInfo(*written).fileName())));
    Q_EMIT reportWritten(*written);
}

std::expected<QString, QString> AiChatController::writeReport(const QString& arguments) const {
    if (!m_options.write_report) {
        return std::unexpected(tr("Reports cannot be written from this window."));
    }
    const std::expected<AiReportFormat, QString> format =
        aiChatReportFormatFromArguments(arguments);
    if (!format) {
        return std::unexpected(format.error());
    }
    return m_options.write_report(*format);
}

// ======================================================================================
// The chat's attachments: the host's native dialog and the chat's context store. A path the page
// sends is never read, never opened and never attached.
// ======================================================================================

void AiChatController::handlePickFile(const QJsonObject& /*message*/) {
    pickAndAttach(AiChatContextKind::File, QString());
}

void AiChatController::handleAttachMedia(const QJsonObject& message) {
    // The page's path token is never read: the picture comes from the host's own dialog.
    const QString request_id = stringField(message, "requestId");
    if (m_options.attachments.offered() && !attachmentIsCurrent(message, QString(), request_id)) {
        return;
    }
    pickAndAttach(AiChatContextKind::Image, request_id);
}

void AiChatController::pickAndAttach(AiChatContextKind kind, const QString& request_id) {
    if (!m_options.attachments.offered()) {
        post(aiAttachmentRejectedMessage(
            QString(), tr("This chat takes no attachments."), request_id));
        return;
    }
    // One dialog at a time: a second would run its event loop inside the first one's.
    if (m_picking) {
        post(aiAttachmentRejectedMessage(
            QString(), tr("A file dialog is already open."), request_id));
        return;
    }
    m_picking = true;
    // Never inside the page's own call: the dialog runs an event loop of its own.
    QTimer::singleShot(0, this, [this, kind, request_id] { runPicker(kind, request_id); });
}

void AiChatController::runPicker(AiChatContextKind kind, const QString& request_id) {
    // The dialog's event loop delivers whatever comes meanwhile, this controller's end included
    // (a reload, a new chat, the window closing). Its functions are copies, so that end cannot
    // free one while it runs, and nothing of this controller is touched after the dialog unless
    // the controller is still here.
    const QPointer<AiChatController> self(this);
    const auto choose = m_options.attachments.choose;
    const auto chat_id = m_options.attachments.chat_id;
    const QString chat = chat_id();
    const QStringList picked = choose(kind);
    if (self.isNull()) {
        return;
    }
    m_picking = false;
    if (chat_id() != chat) {
        post(aiAttachmentRejectedMessage(
            QString(),
            tr("The chat changed while the file dialog was open, so nothing was attached."),
            request_id));
        return;
    }
    attachPicked(picked, kind, request_id);
}

void AiChatController::attachPicked(const QStringList& paths,
                                    AiChatContextKind kind,
                                    const QString& request_id) {
    for (const QString& path : paths) {
        const auto added = m_options.attachments.add(path, kind);
        if (!added) {
            post(
                aiAttachmentRejectedMessage(QFileInfo(path).fileName(), added.error(), request_id));
            continue;
        }
        postAttached(*added, request_id);
    }
}

void AiChatController::postAttached(const AiChatContextItem& item, const QString& request_id) {
    if (item.kind == AiChatContextKind::Instruction) {
        post(aiNoticeMessage(QString(kAiNoticeLevelInfo),
                             tr("%1 now guides every turn of this chat.").arg(item.label)));
        return;
    }
    post(aiAttachmentAddedMessage(
        item.id, QFileInfo(item.path).fileName(), item.mime, item.size, request_id));
}

void AiChatController::handleAttachImageData(const QJsonObject& message) {
    const QString request_id = stringField(message, "requestId");
    const QString name = stringField(message, "name");
    if (!m_options.attachments.offered()) {
        post(aiAttachmentRejectedMessage(name, tr("This chat takes no attachments."), request_id));
        return;
    }
    if (!attachmentIsCurrent(message, name, request_id)) {
        return;
    }
    const auto decoded = QByteArray::fromBase64Encoding(stringField(message, "base64").toLatin1(),
                                                        QByteArray::AbortOnBase64DecodingErrors);
    if (!decoded) {
        post(aiAttachmentRejectedMessage(
            name, tr("The pasted picture could not be read."), request_id));
        return;
    }
    // The page's mediaType is not trusted: the store reads the type from the bytes.
    const auto added = m_options.attachments.paste(*decoded);
    if (!added) {
        post(aiAttachmentRejectedMessage(name, added.error(), request_id));
        return;
    }
    postAttached(*added, request_id);
}

void AiChatController::handleRemoveAttachment(const QJsonObject& message) {
    if (!m_options.attachments.offered()) {
        return;
    }
    if (const auto removed = m_options.attachments.remove(stringField(message, "id")); !removed) {
        refusedBySession(tr("Removing the attachment"), removed.error());
    }
}

void AiChatController::handleDroppedUris(const QJsonObject& /*message*/) {
    post(aiNoticeMessage(QString(kAiNoticeLevelWarning),
                         tr("S.A.K. attaches only files you pick in its own file dialog: use "
                            "Attach.")));
}

void AiChatController::handleOpenFile(const QJsonObject& /*message*/) {
    post(aiNoticeMessage(QString(kAiNoticeLevelWarning),
                         tr("S.A.K. does not open a file the chat page names.")));
}

}  // namespace sak::ai
