// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_session_host.h"

#include "sak/ai/agent/ai_chat_report.h"
#include "sak/ai/agent/ai_chat_run_routes.h"
#include "sak/ai/agent/ai_session_tool_definitions.h"
#include "sak/ai/ai_chat_title.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_model_selection.h"
#include "sak/ai/tools/ai_elevation_holds.h"
#include "sak/ai_chat/ai_chat_web_view.h"
#include "sak/ai_chat/ai_chat_workflow_chip.h"
#include "sak/ai_chat/ai_native_confirm_dialog.h"
#include "sak/ai_chat/ai_vault_unlock_dialog.h"
#include "sak/app_action_guards.h"
#include "sak/drive_root_type.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"
#include "sak/style_constants.h"

#include <QCoreApplication>
#include <QDate>
#include <QDir>
#include <QElapsedTimer>
#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPaintEvent>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace sak::ai {

namespace {

/// The page's settings gear (the bundle's own name for it, D-C12).
constexpr QLatin1StringView kHostActionChatSettings{"openMuseSettings"};
/// The page's provider actions: both are what the Accounts dialog is for.
constexpr QLatin1StringView kHostActionAddProvider{"addModelProvider"};
constexpr QLatin1StringView kHostActionManageModels{"manageModels"};

/// The model-facing reason of a call stopped because its chat closed.
constexpr QLatin1StringView kChatClosedReason{"canceled: the chat was closed"};

QString attachDialogTitle(AiChatContextKind kind) {
    switch (kind) {
    case AiChatContextKind::Image:
        return QCoreApplication::translate("AiChatSessionHost", "Attach pictures");
    case AiChatContextKind::Instruction:
        return QCoreApplication::translate("AiChatSessionHost", "Add instruction files");
    case AiChatContextKind::File:
    case AiChatContextKind::Pdf:
        break;
    }
    return QCoreApplication::translate("AiChatSessionHost", "Attach files");
}

/// The dialog's file types for @p kind (the AI Assistant's own lists); an instruction file is a
/// Markdown file and nothing else.
QString attachDialogFilter(AiChatContextKind kind) {
    switch (kind) {
    case AiChatContextKind::Image:
        return QCoreApplication::translate("AiChatSessionHost",
                                           "Pictures (*.png *.jpg *.jpeg *.webp *.gif)");
    case AiChatContextKind::Instruction:
        return QCoreApplication::translate("AiChatSessionHost", "Markdown instructions (*.md)");
    case AiChatContextKind::File:
    case AiChatContextKind::Pdf:
        break;
    }
    return QCoreApplication::translate(
        "AiChatSessionHost",
        "Context files (*.png *.jpg *.jpeg *.webp *.gif *.pdf *.txt *.md *.log *.json *.csv *.xml "
        "*.ini *.ps1 *.bat *.cmd *.doc *.docx);;All files (*.*)");
}

QString noChatOpen() {
    return QCoreApplication::translate("AiChatSessionHost",
                                       "No chat is open, so nothing can be attached.");
}

QJsonObject catalogEntryJson(const AiChatWorkflowEntry& entry) {
    return QJsonObject{
        {QStringLiteral("id"), entry.flow_id},
        {QStringLiteral("name"), entry.name},
        {QStringLiteral("summary"), entry.summary},
        {QStringLiteral("inputs"), entry.inputs},
    };
}

/// The historyLoaded of chat @p chat_id, open in @p bundle: its conversation, task list and name
/// as its session holds them now; none for a chat with nothing to show (a new chat).
std::optional<QJsonObject> openChatHistoryOf(const QString& chat_id, AiChatSessionBundle& bundle) {
    const AiConversation& conversation = bundle.session().conversation();
    const QList<AiTodoItem>& todos = bundle.sessionTools().todos().items();
    if (conversation.items().isEmpty() && todos.isEmpty()) {
        return std::nullopt;
    }
    return aiHistoryLoadedMessage(chat_id, conversation.items(), todos, conversation.sessionName());
}

}  // namespace

QString aiChatWorkflowCatalogText(const QList<AiChatWorkflowEntry>& entries) {
    if (entries.isEmpty()) {
        return {};
    }
    const qsizetype listed = std::min(entries.size(), kAiChatWorkflowCatalogMaxEntries);
    QJsonArray workflows;
    for (qsizetype index = 0; index < listed; ++index) {
        workflows.append(catalogEntryJson(entries.at(index)));
    }
    QJsonObject catalog{{QStringLiteral("workflows"), workflows}};
    if (entries.size() > listed) {
        catalog.insert(QStringLiteral("omitted"), entries.size() - listed);
    }
    return QString(kAiChatWorkflowCatalogLabel) + QLatin1Char('\n') +
           QString::fromUtf8(QJsonDocument(catalog).toJson(QJsonDocument::Compact));
}

QString aiChatInertLinkText(const QString& href) {
    QString plain;
    plain.reserve(std::min(href.size(), kAiChatRefusedLinkShownChars));
    bool cut = false;
    for (const QChar character : href) {
        const QChar::Category category = character.category();
        if (category == QChar::Other_Control || category == QChar::Other_Format) {
            continue;
        }
        if (plain.size() == kAiChatRefusedLinkShownChars) {
            cut = true;
            break;
        }
        plain += character;
    }
    plain.replace(QStringLiteral("http"), QStringLiteral("hxxp"), Qt::CaseInsensitive);
    plain.replace(QLatin1Char(':'), QStringLiteral("[:]"));
    plain.replace(QLatin1Char('.'), QStringLiteral("[.]"));
    // The cut's mark after the defang, so it reads as three dots, not three defanged ones.
    if (cut) {
        plain += QStringLiteral("...");
    }
    return plain;
}

// ======================================================================
// AiChatSessionHost
// ======================================================================

AiChatSessionHost::AiChatSessionHost(AiChatSessionHostDeps deps, QObject* parent)
    : QObject(parent), m_deps(std::move(deps)) {
    Q_ASSERT(m_deps.client != nullptr && m_deps.credentials != nullptr);
    Q_ASSERT(m_deps.selection != nullptr && m_deps.vendors != nullptr);
    Q_ASSERT(m_deps.policy_for && m_deps.open_chat_store);
    Q_ASSERT(m_deps.presenters.open_accounts && m_deps.presenters.open_chat_settings);
    Q_ASSERT(m_deps.presenters.ask_unattended && m_deps.presenters.open_web_url);
    // Unattended begins only through its session's questions, never from a saved mode.
    m_access_mode = m_deps.initial_access_mode == AiAccessMode::UnattendedFullAccess
                        ? AiAccessMode::AssistedFullAccess
                        : m_deps.initial_access_mode;
    m_approvals = std::make_unique<AiApprovalService>([this] { return approvalContext(); });
    // A high-stakes question is answered only here, natively (D-C27). The service logs a refused
    // answer itself, and the question then stays open.
    m_native_presenter = std::make_unique<AiNativeConfirmDialogPresenter>(
        m_deps.window, [this](const QString& approval_id, const QString& choice_id) {
            const auto decided =
                m_approvals->decide(approval_id, choice_id, QString(), AiApprovalChannel::Native);
            if (!decided) {
                logWarning("AI chat: the native confirmation for {} was not taken: {}",
                           approval_id.toStdString(),
                           aiApprovalErrorText(decided.error()).toStdString());
            }
        });
    m_approvals->setNativePresenter(m_native_presenter.get());
    m_vault_presenter = std::make_unique<AiVaultUnlockDialogPresenter>(m_deps.window);
    m_forwarder = std::make_unique<AiChatForwardingSession>();
    // H5's open question cards: every open chat's snapshot reaches the page whole (the forwarder
    // gives this sink to each chat it is bound to, and drops what a closed chat still sends).
    m_forwarder->setOpenQuestionsSink(
        [this](const AiOpenQuestionsSnapshot& snapshot) { postOpenQuestions(snapshot); });
    connect(m_forwarder.get(),
            &AiChatForwardingSession::actionOffered,
            this,
            &AiChatSessionHost::handleSessionAction);
    // H6: a rename from the page shows in a history list a page has open.
    connect(m_forwarder.get(),
            &AiChatForwardingSession::sessionRenamed,
            this,
            &AiChatSessionHost::refreshSessionList);
    if (m_deps.make_runner) {
        m_runner = m_deps.make_runner();
    }
    if (!m_runner) {
        logWarning("AI chat: no tool runner was made, so no chat can open");
    }
    makeUnattendedSession();
}

AiChatSessionHost::~AiChatSessionHost() {
    // The history backfill goes first: its destructor stops its pass on the pool and waits for
    // it (bounded), so no pass reads or writes the chats' folder once the host starts to go.
    m_history_backfill.reset();
    // S.A.K. closing ends Unattended: right after the history pass is stopped (a blocking wait of
    // at most kAiHistoryFactsStopWaitMs that runs nothing on this thread), its question closes and
    // its hold is let go.
    endUnattended(UnattendedSessionEnd::Closed);
    // A view's controller lets go of the forwarder when it is destroyed: the views go first.
    for (const QPointer<AiChatWebView>& view : std::exchange(m_views, {})) {
        delete view.data();
    }
    closeChat();
    m_approvals->setNativePresenter(nullptr);
    if (m_runner) {
        m_runner->cancelAll(QString(kChatClosedReason));
        if (m_runner->inFlightCount() > 0) {
            logError("AI chat: {} tool calls were still settling when the chat's runner went",
                     m_runner->inFlightCount());
        }
    }
}

AiAgentSession* AiChatSessionHost::session() {
    if (!m_bundle && m_session_error.isEmpty()) {
        openChat();
    }
    return m_bundle ? &m_bundle->session() : nullptr;
}

IAiAgentSession* AiChatSessionHost::chatSession() {
    static_cast<void>(session());
    return m_forwarder.get();
}

void AiChatSessionHost::startNewChat() {
    // A new chat on the one switch path. One that cannot open is never installed: the open chat
    // stays open, and the page is told why.
    auto next = makeNewChat();
    if (!next) {
        if (m_bundle) {
            Q_EMIT noticeRequested(QString(kAiNoticeLevelWarning),
                                   tr("A new chat could not start: %1").arg(next.error()));
            return;
        }
        m_session_error = next.error();
        m_forwarder->setUnboundReason(m_session_error);
        return;
    }
    installBundle(std::move(*next), std::nullopt);
}

void AiChatSessionHost::postOpenChatState() {
    // On a chat's open, in this order: its id (sessionInfo), the picker's catalog, and its cards.
    // The page keys its cards on the id and drops cards of another chat, so a snapshot the new
    // chat published while it opened (before the page knew its id) is posted again after it.
    // Then the attachment generation the chat opened with (surfaceState).
    postSessionInfo(currentModelId());
    postSelectionCatalog();
    // H6: an opened chat's conversation and task list, before its cards (the page's
    // historyLoaded clears its open questions).
    postOpenChatHistory();
    if (!m_open_questions.isEmpty()) {
        for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
            if (!view.isNull()) {
                view->postOpenQuestions(m_open_questions);
            }
        }
    }
    postSurfaceState();
}

void AiChatSessionHost::postSurfaceState(const AiChatWebView* only) {
    const QString chat_id = openChatId();
    if (chat_id.isEmpty()) {
        return;
    }
    for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
        if (!view.isNull() && (only == nullptr || view.data() == only)) {
            view->postSurfaceState(chat_id, m_attachment_epoch);
        }
    }
}

QString AiChatSessionHost::currentModelId() const {
    return pickerCatalog().catalog.selection.model_id.value_or(QString());
}

void AiChatSessionHost::postSessionInfo(const QString& model_id, const AiChatWebView* only) {
    // The one place a sessionInfo is posted. No chat open: none, so the page shows no chat's id.
    const QString chat_id = openChatId();
    if (chat_id.isEmpty()) {
        return;
    }
    m_session_info_model = model_id;
    for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
        if (!view.isNull() && (only == nullptr || view.data() == only)) {
            view->postSessionInfo(model_id, chat_id);
        }
    }
}

const AiChatSessionServices* AiChatSessionHost::chatServices() const {
    return m_services.get();
}

void AiChatSessionHost::openChat() {
    auto next = makeNewChat();
    if (!next) {
        m_session_error = next.error();
        m_forwarder->setUnboundReason(m_session_error);
        return;
    }
    installBundle(std::move(*next), std::nullopt);
}

std::expected<AiChatSessionHost::OpenedChat, QString> AiChatSessionHost::makeNewChat() {
    if (!m_runner) {
        logError("AI chat: no chat opened: there is no tool runner");
        return std::unexpected(
            tr("The AI Assistant cannot run its tools in this build, so a chat cannot start."));
    }
    auto store = m_deps.open_chat_store();
    if (!store) {
        logError("AI chat: no chat opened: {}", store.error().toStdString());
        return std::unexpected(
            tr("The chat could not be saved, so it cannot start: %1").arg(store.error()));
    }
    OpenedChat next{.bundle = nullptr, .store = std::move(*store), .services = nullptr};
    next.services = std::make_unique<AiChatSessionServices>(servicesFor(next.store));
    next.bundle = std::make_unique<AiChatSessionBundle>(*next.services);
    // A new chat (the store's session was just started): its item log and question cards start
    // with it, before the first message (H6, H5).
    next.bundle->startNewChat();
    return next;
}

void AiChatSessionHost::installBundle(OpenedChat next, std::optional<qint64> page_epoch) {
    // The old turn stops while its events still reach the page; then nothing of it can, and only
    // then is each page reset (once) and the old chat closed. The views and pages stay.
    const bool had_chat = m_bundle != nullptr;
    if (had_chat) {
        m_bundle->session().stop();
        // Every chat switch (a new chat, a fork, a rewind, a past chat) ends Unattended: the next
        // chat asks again.
        endUnattended(UnattendedSessionEnd::NewChat);
    }
    m_forwarder->unbind();
    resetBoundPages();
    detachRunRoutes();
    // The old chat closes here: its bundle first, then (a new chat's) its services and store.
    m_bundle = std::move(next.bundle);
    if (next.store) {
        m_services = std::move(next.services);
        m_store = std::move(next.store);
    }
    m_session_error.clear();
    attachRunRoutes();
    m_forwarder->bind(&m_bundle->session(), &m_bundle->session());
    // A turn that ends may leave calls waiting (a Stop hands them back), or take them all.
    connect(&m_bundle->session(),
            &AiAgentSession::turnFinished,
            this,
            &AiChatSessionHost::refreshResumeActions);
    // A chat change: what the page sent for the chat before is that chat's, not this one's.
    if (had_chat) {
        advanceAttachmentEpoch(page_epoch);
    }
    postOpenChatState();
    // The report actions show only this chat's report, and Resume only its waiting calls. (The
    // chips show the chat's attached workflow on sessionChanged, by its id.)
    setChatOnReportBars();
    refreshResumeActions();
    // H6: a page that listed the chats sees the open chat change.
    refreshSessionList();
    Q_EMIT sessionChanged(&m_bundle->session());
}

// ======================================================================
// H6: the history palette (listSessions, resumeSession)
// ======================================================================

void AiChatSessionHost::postSessionList() {
    m_history_listed = true;
    if (!m_store) {
        logWarning("AI chat: the chats were asked for with no chat open, so none were listed");
        return;
    }
    QElapsedTimer clock;
    clock.start();
    QString error;
    const QVector<AiSessionInfo> chats = m_store->listSessions(&error);
    if (!error.isEmpty()) {
        logWarning("AI chat: the chats could not all be listed: {}", error.toStdString());
    }
    const QString open_id = openChatId();
    const QList<AiChatHistoryRow> rows = historyRows(chats);
    QHash<QString, int> open_questions;
    if (m_bundle && !open_id.isEmpty()) {
        open_questions.insert(
            open_id,
            static_cast<int>(m_bundle->sessionTools().questions().snapshot().questions.size()));
    }
    const QJsonObject message = aiSessionListMessage(rows, open_questions);
    for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
        if (!view.isNull()) {
            view->postSessionList(message);
        }
    }
    logInfo("AI chat: listed {} chats for the history in {} ms", rows.size(), clock.elapsed());
    // After the first post: the chats it held back are filled from here, and posted pass by pass.
    startHistoryBackfill();
}

void AiChatSessionHost::startHistoryBackfill() {
    if (m_history_backfill || !m_store) {
        return;
    }
    // Started here, on the GUI thread (AiChatHistoryFactsBackfill lives there; each pass runs on
    // the pool), once: chats written before the history facts get them, and the list is posted
    // again after every pass that filled any, so a held-back chat shows within one pass.
    m_history_backfill = std::make_unique<AiChatHistoryFactsBackfill>(m_store->rootDirectory());
    connect(m_history_backfill.get(),
            &AiChatHistoryFactsBackfill::passFinished,
            this,
            [this](int recorded, const QStringList& failed) {
                for (const QString& chat_id : failed) {
                    logWarning(
                        "AI chat {} left out of the history list: its history could not be read",
                        chat_id.toStdString());
                }
                if (recorded > 0) {
                    postSessionList();
                }
            });
    m_history_backfill->start();
}

std::optional<AiChatHistoryFacts> AiChatSessionHost::rowFacts(const AiSessionInfo& chat,
                                                              const QString& open_id) const {
    if (chat.forked_from.has_value() && chat.finished_turns.has_value()) {  // hasHistoryFacts()
        return AiChatHistoryFacts{
            .forked_from = *chat.forked_from,
            .finished_turns = *chat.finished_turns,
        };
    }
    if (chat.id != open_id) {
        // Held back, never shown with a count it does not have: the backfill fills it and the
        // list is posted again. One it cannot read stays out (named once in the log after its
        // pass).
        return std::nullopt;
    }
    // The open chat is always listed: its facts read now from its log (one chat), when the list
    // was asked for before its opening wrote them.
    const auto facts = aiChatHistoryFacts(*m_store, chat.id);
    if (facts) {
        return *facts;
    }
    // Its log cannot be read now: the count its store keeps in memory (each finished turn and
    // its opening record it), never a 0 it does not mean; 0 only if that has none either.
    const AiSessionInfo kept = m_store->currentSessionInfo();
    logWarning("AI chat {} is listed with its kept count: its history could not be read: {}",
               chat.id.toStdString(),
               facts.error().toStdString());
    return AiChatHistoryFacts{
        .forked_from = kept.forked_from.value_or(QString()),
        .finished_turns = kept.finished_turns.value_or(0),
    };
}

QList<AiChatHistoryRow> AiChatSessionHost::historyRows(const QVector<AiSessionInfo>& chats) const {
    const QString open_id = openChatId();
    const bool running = m_bundle && m_bundle->session().isRunning();
    QList<AiChatHistoryRow> rows;
    rows.reserve(chats.size());
    for (const AiSessionInfo& chat : chats) {
        const std::optional<AiChatHistoryFacts> facts = rowFacts(chat, open_id);
        if (!facts.has_value()) {
            continue;
        }
        // Named by a rename or its first message: its title is no longer the default one.
        const bool named = !isDefaultChatTitle(chat.title);
        // Every start opens a chat. One nobody wrote in has nothing to go back to, and they filled
        // the history (screen check, 2027-01-01). The open chat is always listed.
        if (!named && facts->finished_turns == 0 && chat.id != open_id) {
            continue;
        }
        rows.append(AiChatHistoryRow{
            .session_id = chat.id,
            // Without a name it is called what the page's title calls it.
            .title = named ? chat.title : tr("Untitled"),
            .is_named = named,
            .created_at = chat.created_at,
            .updated_at = chat.updated_at,
            .running = running && chat.id == open_id,
            .turn_count = facts->finished_turns,
            .is_fork = !facts->forked_from.isEmpty(),
        });
    }
    return rows;
}

void AiChatSessionHost::refreshSessionList() {
    if (m_history_listed) {
        postSessionList();
    }
}

std::expected<void, QString> AiChatSessionHost::resumeChat(const QString& session_id,
                                                           std::optional<qint64> page_epoch) {
    if (m_bundle && session_id == openChatId()) {
        return {};  // the open chat, chosen again
    }
    const QString action = tr("switch");
    if (const auto refused = switchRefusal(action)) {
        logWarning("AI chat: opening chat {} was refused: {}",
                   session_id.toStdString(),
                   refused->toStdString());
        return std::unexpected(*refused);
    }
    auto opened = openStoredChat(session_id);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    installBundle(std::move(*opened), page_epoch);
    noticeWaitingCalls();
    return {};
}

std::expected<AiChatSessionHost::OpenedChat, QString> AiChatSessionHost::openStoredChat(
    const QString& session_id) {
    if (!m_runner || !m_store) {
        logError("AI chat: chat {} not opened: no chat can open here", session_id.toStdString());
        return std::unexpected(tr("The AI Assistant cannot open a chat in this build."));
    }
    // A store of its own on the same folder: the open chat's stays as it is until the switch.
    auto store = std::make_shared<ConversationStore>(m_store->rootDirectory());
    QString error;
    if (!store->openSession(session_id, &error)) {
        logWarning("AI chat: chat {} could not be opened: {}",
                   session_id.toStdString(),
                   error.toStdString());
        return std::unexpected(tr("That chat could not be opened: %1").arg(error));
    }
    OpenedChat next{.bundle = nullptr, .store = std::move(store), .services = nullptr};
    next.services = std::make_unique<AiChatSessionServices>(servicesFor(next.store));
    next.bundle = std::make_unique<AiChatSessionBundle>(*next.services);
    if (auto open = next.bundle->openChat(session_id); !open) {
        // Never installed: the bundle, its services and its store close here, the open chat
        // untouched.
        logWarning("AI chat: chat {} could not be brought back: {}",
                   session_id.toStdString(),
                   open.error().toStdString());
        return std::unexpected(tr("That chat could not be opened: %1").arg(open.error()));
    }
    return next;
}

void AiChatSessionHost::postOpenChatHistory() {
    if (!m_bundle) {
        return;
    }
    const std::optional<QJsonObject> message = openChatHistoryOf(openChatId(), *m_bundle);
    if (!message) {
        return;  // a new chat: nothing to show
    }
    for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
        if (!view.isNull()) {
            view->postHistoryLoaded(*message);
        }
    }
}

void AiChatSessionHost::noticeWaitingCalls() {
    const qsizetype waiting = waitingCallCount();
    if (waiting <= 0) {
        return;
    }
    Q_EMIT noticeRequested(
        QString(kAiNoticeLevelInfo),
        waiting == 1 ? tr("1 tool call was waiting. Press Resume to judge it again under the "
                          "current mode.")
                     : tr("%1 tool calls were waiting. Press Resume to judge them again under the "
                          "current mode.")
                           .arg(waiting));
}

void AiChatSessionHost::attachRunRoutes() {
    // H5: a workflow run of this chat reaches its session tools by the chat's id.
    if (m_deps.run_routes != nullptr) {
        m_routed_chat_id = m_store->currentSessionId();
        if (!m_deps.run_routes->attach(m_routed_chat_id, &m_bundle->sessionTools())) {
            m_routed_chat_id.clear();
        }
    }
}

void AiChatSessionHost::detachRunRoutes() {
    if (m_deps.run_routes != nullptr && !m_routed_chat_id.isEmpty()) {
        m_deps.run_routes->detach(m_routed_chat_id);
    }
    m_routed_chat_id.clear();
}

std::optional<QString> AiChatSessionHost::switchRefusal(const QString& action) const {
    if (!m_bundle) {
        return tr("No chat is open, so there is nothing to %1.").arg(action);
    }
    if (m_bundle->session().isRunning()) {
        return tr("Wait for the reply to finish, then %1 the chat.").arg(action);
    }
    if (m_bundle->compaction().isRunning()) {
        return tr("Wait for the chat to finish compacting, then %1 it.").arg(action);
    }
    return std::nullopt;
}

std::optional<QString> AiChatSessionHost::madeChatRefusal() const {
    if (!m_deps.made_chat_opened || !m_store) {
        return std::nullopt;
    }
    const auto opened = m_deps.made_chat_opened(m_store->currentSessionId());
    return opened ? std::nullopt : std::optional<QString>(opened.error());
}

QString AiChatSessionHost::keepSourceOpen(const QString& source_id,
                                          const QString& action,
                                          const QString& reason) {
    // A copy that was made but did not open leaves the store on it: back to the source, so the
    // open chat stays the open chat (its bundle, forwarder, cards and chip were never touched).
    if (m_store && m_store->currentSessionId() != source_id) {
        QString error;
        if (!m_store->openSession(source_id, &error)) {
            logError("AI chat: the chat {} could not be made the open chat again: {}",
                     source_id.toStdString(),
                     error.toStdString());
        }
    }
    logWarning("AI chat: {} the chat was refused: {}", action.toStdString(), reason.toStdString());
    return reason;
}

std::expected<void, QString> AiChatSessionHost::forkOpenChat(
    const std::optional<QString>& last_turn_id, std::optional<qint64> page_epoch) {
    const QString action = tr("fork");
    if (const auto refused = switchRefusal(action)) {
        return std::unexpected(keepSourceOpen(openChatId(), action, *refused));
    }
    const QString source = openChatId();
    auto forked = m_bundle->fork(last_turn_id);
    if (!forked) {
        return std::unexpected(keepSourceOpen(source, action, forked.error()));
    }
    if (const auto refused = madeChatRefusal()) {
        // The made chat closes before the source is made the open chat again.
        forked->reset();
        return std::unexpected(keepSourceOpen(source, action, *refused));
    }
    installBundle(OpenedChat{.bundle = std::move(*forked), .store = {}, .services = {}},
                  page_epoch);
    return {};
}

std::expected<QString, QString> AiChatSessionHost::rewindOpenChat(
    const AiRewindRequest& request, std::optional<qint64> page_epoch) {
    const QString action = tr("rewind");
    if (const auto refused = switchRefusal(action)) {
        return std::unexpected(keepSourceOpen(openChatId(), action, *refused));
    }
    const QString source = openChatId();
    if (request.source_session_id != source) {
        return std::unexpected(keepSourceOpen(
            source,
            action,
            tr("That message belongs to another chat, so this one was not rewound.")));
    }
    QString draft;
    auto rewound = m_bundle->rewind(request, &draft);
    if (!rewound) {
        return std::unexpected(keepSourceOpen(source, action, rewound.error()));
    }
    if (const auto refused = madeChatRefusal()) {
        rewound->reset();
        return std::unexpected(keepSourceOpen(source, action, *refused));
    }
    installBundle(OpenedChat{.bundle = std::move(*rewound), .store = {}, .services = {}},
                  page_epoch);
    return draft;
}

void AiChatSessionHost::advanceAttachmentEpoch(std::optional<qint64> page_epoch) {
    const qint64 next = m_attachment_epoch + 1;
    if (!page_epoch || *page_epoch <= next) {
        m_attachment_epoch = next;
        return;
    }
    if (*page_epoch - m_attachment_epoch > kAiChatMaxAttachmentEpochAdvance) {
        logWarning(
            "AI chat: the page's attachment generation {} is too far past the host's {}; "
            "not taken",
            *page_epoch,
            m_attachment_epoch);
        m_attachment_epoch = next;
        return;
    }
    m_attachment_epoch = *page_epoch;
}

AiChatEpochVerdict AiChatSessionHost::admitAttachmentEpoch(std::optional<qint64> page_epoch) {
    if (!page_epoch || *page_epoch == m_attachment_epoch) {
        return AiChatEpochVerdict::Current;
    }
    if (*page_epoch < m_attachment_epoch) {
        logInfo(
            "AI chat: an attachment of attachment generation {} came after the chat changed "
            "(now {}); attached to neither chat",
            *page_epoch,
            m_attachment_epoch);
        return AiChatEpochVerdict::Stale;
    }
    if (*page_epoch - m_attachment_epoch > kAiChatMaxAttachmentEpochAdvance) {
        logWarning("AI chat: an attachment's generation {} is too far past the host's {}; refused",
                   *page_epoch,
                   m_attachment_epoch);
        return AiChatEpochVerdict::Refused;
    }
    m_attachment_epoch = *page_epoch;
    return AiChatEpochVerdict::Current;
}

void AiChatSessionHost::closeChat() {
    // The forwarder lets go of the session before the session (the bundle) goes, and so do the
    // run routes of its session tools.
    m_forwarder->unbind();
    detachRunRoutes();
    m_bundle.reset();
    m_services.reset();
    m_store.reset();
}

AiChatSessionServices AiChatSessionHost::servicesFor(std::shared_ptr<ConversationStore> store) {
    return AiChatSessionServices{
        .client = m_deps.client,
        .runner = m_runner.get(),
        .approvals = m_approvals.get(),
        .credentials = m_deps.credentials,
        .vault_presenter = m_vault_presenter.get(),
        .store = std::move(store),
        // Every turn start (a send, a queued message's turn, a Resume; a manual compaction too)
        // takes its settings here: in Unattended it is refused while anything else holds
        // Unattended, in the gate's own words, before anything reaches the model.
        .take_turn_settings = [this] -> std::expected<AiTurnSettings, QString> {
            if (m_access_mode == AiAccessMode::UnattendedFullAccess) {
                if (const std::optional<QString> held = unattendedHeldElsewhere()) {
                    return std::unexpected(*held);
                }
            }
            return aiTurnSettingsFromSelection(*m_deps.selection, m_access_mode);
        },
        .prompt_input = [this](AiAccessMode mode) { return promptInput(mode); },
        // H5's ask_user and todo_write, and H7's recall_output (the bundle answers it from the
        // chat's own compacted history), offered in every mode (H4 T1).
        .session_tools = [] { return aiSessionToolDefinitions(/*offer_recall=*/true); },
        .tool_context = [this](const AiToolRoundInput& round) { return toolContextFor(round); },
        .item_log_failure =
            [this](const QString& reason) {
                Q_EMIT noticeRequested(
                    QString(kAiNoticeLevelWarning),
                    tr("This chat's history could not be saved: %1").arg(reason));
            },
        // The workflows the Workflows tab's chat runs list (their catalog()); none until joined.
        .flow_listed = m_deps.flow_listed,
        .path_allowed = [](const QString& path) { return aiChatAttachPathAllowed(path); },
    };
}

bool aiChatAttachPathAllowed(const QString& path) {
    if (path.trimmed().isEmpty() || sak::isNetworkOrDevicePath(path) ||
        !QDir::isAbsolutePath(path)) {
        return false;
    }
    const QString real = sak::no_follow::resolvedPath(path);
    if (real.isEmpty() || sak::isNetworkOrDevicePath(real)) {
        return false;
    }
    return sak::isLocalDriveType(sak::rootDriveType(real));
}

AiChatAttachmentHost AiChatSessionHost::attachmentHost(QWidget* window) {
    const QPointer<QWidget> owner(window);
    using Added = std::expected<AiChatContextItem, QString>;
    return AiChatAttachmentHost{
        .choose =
            [owner](AiChatContextKind kind) {
                return QFileDialog::getOpenFileNames(
                    owner.data(), attachDialogTitle(kind), QString(), attachDialogFilter(kind));
            },
        .add = [this](const QString& path, AiChatContextKind kind) -> Added {
            AiChatContextStore* store = context();
            return store != nullptr ? store->add(path, kind) : Added(std::unexpected(noChatOpen()));
        },
        .paste = [this](const QByteArray& bytes) -> Added {
            AiChatContextStore* store = context();
            return store != nullptr ? store->addPastedImage(bytes)
                                    : Added(std::unexpected(noChatOpen()));
        },
        .remove = [this](const QString& id) -> std::expected<void, QString> {
            AiChatContextStore* store = context();
            if (store == nullptr) {
                return std::unexpected(noChatOpen());
            }
            return store->remove(id);
        },
        .chat_id =
            [this] {
                const AiChatContextStore* store = context();
                return store != nullptr ? store->chatId() : QString();
            },
        .admit_epoch =
            [this](std::optional<qint64> page_epoch) { return admitAttachmentEpoch(page_epoch); },
    };
}

bool AiChatSessionHost::leaseManagerAvailable() const {
    return m_runner && m_deps.lease_manager_available && m_deps.lease_manager_available();
}

void AiChatSessionHost::setHostElevated(bool elevated) {
    m_host_elevated = elevated;
    if (m_runner && m_deps.set_host_elevated) {
        m_deps.set_host_elevated(*m_runner, elevated);
    }
}

bool AiChatSessionHost::hasToolCallsInFlight() const {
    return m_runner && m_runner->inFlightCount() > 0;
}

void AiChatSessionHost::stopForTeardown() {
    if (m_bundle) {
        m_bundle->session().stop();
    }
    if (m_runner) {
        m_runner->cancelAll(QString(kChatClosedReason));
    }
}

void AiChatSessionHost::recordCommand(const AiToolCallContext& context,
                                      const QString& preview,
                                      const QJsonObject& result_json) {
    // The check and the write in one GUI-thread call, so no chat can open between them.
    if (!m_store || context.session_id.isEmpty() ||
        m_store->currentSessionId() != context.session_id) {
        logWarning("AI chat: a command record was dropped: the chat it ran for is no longer open");
        return;
    }
    QString error;
    if (!m_store->appendCommand(preview, result_json, &error)) {
        logWarning("AI chat: the command record could not be written: {}", error.toStdString());
        Q_EMIT noticeRequested(QString(kAiNoticeLevelWarning),
                               tr("The record of a command could not be saved: %1").arg(error));
    }
}

AiApprovalContext AiChatSessionHost::approvalContext() const {
    return AiApprovalContext{
        .mode = m_access_mode,
        .unattended_confirmed = unattendedActive(),
        .lease_manager_available = leaseManagerAvailable(),
    };
}

AiSystemPromptInput AiChatSessionHost::promptInput(AiAccessMode mode) const {
    AiSystemPromptInput input;
    input.mode = mode;
    input.today = QDate::currentDate().toString(Qt::ISODate);
    // Only the Workflows engine's own list: its ids are the ones run_workflow takes.
    if (m_deps.workflow_catalog) {
        input.workflow_catalog = aiChatWorkflowCatalogText(m_deps.workflow_catalog());
    }
    if (m_deps.skill_catalog) {
        input.skill_catalog = m_deps.skill_catalog();
    }
    return input;
}

AiToolCallContext AiChatSessionHost::toolContextFor(const AiToolRoundInput& round) const {
    AiToolCallContext context;
    if (m_store) {
        context.session_id = m_store->currentSessionId();
        context.session_store = m_store->sessionSnapshot();
    }
    context.access_mode = round.mode;
    context.session_policy = m_deps.policy_for(round.mode);
    context.user_message = round.user_message;
    return context;
}

// ======================================================================
// What the chat asks of the host
// ======================================================================

void AiChatSessionHost::bindChatView(AiChatWebView& view) {
    m_views.append(QPointer<AiChatWebView>(&view));
    connect(&view, &AiChatWebView::hostActionRequested, this, &AiChatSessionHost::handleHostAction);
    connect(&view,
            &AiChatWebView::accountsRequested,
            this,
            &AiChatSessionHost::handleAccountsRequested);
    connect(
        &view, &AiChatWebView::externalLinkRequested, this, &AiChatSessionHost::handleExternalLink);
    // The page's openExternal: its href exactly as the page wrote it.
    connect(
        &view, &AiChatWebView::externalHrefRequested, this, &AiChatSessionHost::handleExternalHref);
    // Queued: the new chat starts after the page's own call has returned.
    connect(&view,
            &AiChatWebView::newConversationRequested,
            this,
            &AiChatSessionHost::startNewChat,
            Qt::QueuedConnection);
    connect(this,
            &AiChatSessionHost::noticeRequested,
            &view,
            [&view](const QString& level, const QString& text) {
                if (AiChatController* controller = view.controller()) {
                    controller->postNotice(level, text);
                }
            });
    connectPickers(view);
    if (aiAccessModeIsValid(m_access_mode)) {
        view.setAccessMode(m_access_mode);
    }
    // The open chat's id first (this view only), then the catalog, then its cards.
    postSessionInfo(currentModelId(), &view);
    postSelectionCatalog();
    // The open chat's cards, when it published them before this view was bound.
    if (!m_open_questions.isEmpty()) {
        view.postOpenQuestions(m_open_questions);
    }
    // The attachment generation now: a page bound after a chat change starts counting from it.
    postSurfaceState(&view);
}

AiChatControllerOptions AiChatSessionHost::chatViewOptions(AiChatControllerOptions options) {
    // The page's /report: the OPEN chat's report (the next chat's after a new chat), in its
    // reports folder; the page names a format, never a place. The host may go before a view
    // it did not bind: then nothing is written, and the page is told why.
    options.write_report = [host = QPointer<AiChatSessionHost>(this)](
                               AiReportFormat format) -> std::expected<QString, QString> {
        if (host.isNull()) {
            return std::unexpected(
                AiChatSessionHost::tr("The chat has closed, so no report was written."));
        }
        return host->writeReport(format);
    };
    // D-C24: the open chat's attached workflow (the chip), never one the page names.
    options.attached_workflow = AiChatAttachedWorkflowHost{
        .take =
            [host = QPointer<AiChatSessionHost>(this)] {
                return host.isNull() ? std::optional<QString>() : host->takeWorkflowForSend();
            },
        .sent =
            [host = QPointer<AiChatSessionHost>(this)](const QString& flow_id) {
                if (!host.isNull()) {
                    host->workflowSent(flow_id);
                }
            },
    };
    // H6: a user message's fork and rewind, of the OPEN chat; the new chat opens in the same page.
    options.fork_session = [host = QPointer<AiChatSessionHost>(this)](
                               const std::optional<QString>& last_turn_id,
                               std::optional<qint64> epoch) -> std::expected<void, QString> {
        if (host.isNull()) {
            return std::unexpected(
                AiChatSessionHost::tr("The chat has closed, so it was not forked."));
        }
        return host->forkOpenChat(last_turn_id, epoch);
    };
    options.rewind_conversation =
        [host = QPointer<AiChatSessionHost>(
             this)](const AiRewindRequest& request,
                    std::optional<qint64> epoch) -> std::expected<QString, QString> {
        if (host.isNull()) {
            return std::unexpected(
                AiChatSessionHost::tr("The chat has closed, so it was not rewound."));
        }
        return host->rewindOpenChat(request, epoch);
    };
    // H6: the history palette lists the chats and opens a past one in the same page.
    options.list_sessions = [host = QPointer<AiChatSessionHost>(this)] {
        if (!host.isNull()) {
            host->postSessionList();
        }
    };
    options.resume_session = [host = QPointer<AiChatSessionHost>(this)](
                                 const QString& session_id,
                                 std::optional<qint64> epoch) -> std::expected<void, QString> {
        if (host.isNull()) {
            return std::unexpected(
                AiChatSessionHost::tr("The chat has closed, so no other chat was opened."));
        }
        return host->resumeChat(session_id, epoch);
    };
    // A Retry's page only (AiChatWebView): the historyLoaded the open chat opens with, as of now.
    options.open_chat_history = [host = QPointer<AiChatSessionHost>(this)] {
        return host.isNull() || !host->m_bundle
                   ? std::optional<QJsonObject>()
                   : openChatHistoryOf(host->openChatId(), *host->m_bundle);
    };
    return options;
}

AiChatResumeAction* AiChatSessionHost::addResumeAction(AiChatWebView& view) {
    // In the view's one footer row, beside the report actions; shown while calls wait.
    auto* action = new AiChatResumeAction(&view, [host = QPointer<AiChatSessionHost>(this)] {
        if (!host.isNull()) {
            host->resumeWaitingCalls();
        }
    });
    m_resume_actions.append(QPointer<AiChatResumeAction>(action));
    action->setWaiting(waitingCallCount());
    return action;
}

qsizetype AiChatSessionHost::waitingCallCount() const {
    return m_bundle ? m_bundle->session().pendingResumeCalls().size() : 0;
}

void AiChatSessionHost::refreshResumeActions() {
    const qsizetype waiting = waitingCallCount();
    for (const QPointer<AiChatResumeAction>& action : std::as_const(m_resume_actions)) {
        if (!action.isNull()) {
            action->setWaiting(waiting);
        }
    }
}

void AiChatSessionHost::resumeWaitingCalls() {
    if (!m_bundle) {
        logWarning("AI chat: Resume was asked for with no chat open");
        Q_EMIT noticeRequested(QString(kAiNoticeLevelWarning),
                               tr("No chat is open, so nothing was resumed."));
        return;
    }
    // Each call is judged again under the mode of now (the session's resume sends them through
    // the tool stage and the approval service); none runs on an old decision.
    const auto resumed = m_bundle->session().resume();
    if (!resumed) {
        logWarning("AI chat: resuming the waiting calls was refused: {}",
                   resumed.error().toStdString());
        Q_EMIT noticeRequested(
            QString(kAiNoticeLevelWarning),
            tr("Resuming the waiting tool calls was not taken: %1").arg(resumed.error()));
    }
    refreshResumeActions();
}

std::expected<QString, QString> AiChatSessionHost::writeReport(AiReportFormat format) const {
    if (!m_bundle) {
        // No chat could open: the page is told why, as a send is.
        return std::unexpected(m_session_error.isEmpty() ? QString(kAiChatReportNoChat)
                                                         : m_session_error);
    }
    return m_bundle->writeReport(format);
}

AiChatReportBar* AiChatSessionHost::addReportBar(AiChatWebView& view,
                                                 AiChatReportBar::PickPath pick,
                                                 AiChatReportBar::OpenPath open) {
    // The bar puts its own actions in the view's footer row, hidden until a report.
    auto* bar = new AiChatReportBar(&view, std::move(pick), std::move(open));
    bar->setChat(openChatId());
    m_report_bars.append(QPointer<AiChatReportBar>(bar));
    // Only the path the host wrote (AiChatController::reportWritten), never one the page sent.
    connect(&view, &AiChatWebView::reportWritten, bar, &AiChatReportBar::showReport);
    return bar;
}

QString AiChatSessionHost::openChatId() const {
    return m_bundle && m_store ? m_store->currentSessionId() : QString();
}

void AiChatSessionHost::setChatOnReportBars() {
    const QString chat_id = openChatId();
    for (const QPointer<AiChatReportBar>& bar : std::as_const(m_report_bars)) {
        if (!bar.isNull()) {
            bar->setChat(chat_id);
        }
    }
}

// ======================================================================
// D-C24: the workflow attached to a chat's next message, host-native (AiChatWorkflowChip)
// ======================================================================

std::optional<AiChatWorkflowEntry> AiChatSessionHost::catalogEntry(const QString& flow_id) const {
    if (!m_deps.workflow_catalog || flow_id.isEmpty()) {
        return std::nullopt;
    }
    const QList<AiChatWorkflowEntry> catalog = m_deps.workflow_catalog();
    const auto found = std::ranges::find(catalog, flow_id, &AiChatWorkflowEntry::flow_id);
    if (found == catalog.end()) {
        return std::nullopt;
    }
    return *found;
}

std::expected<void, QString> AiChatSessionHost::attachWorkflow(const QString& flow_id) {
    const QString chat_id = openChatId();
    if (chat_id.isEmpty()) {
        return std::unexpected(tr("No chat is open, so no workflow can be attached."));
    }
    const std::optional<AiChatWorkflowEntry> entry = catalogEntry(flow_id);
    if (!entry.has_value()) {
        return std::unexpected(tr("That workflow is not in the Workflows tab."));
    }
    m_attached_workflows.insert(chat_id, *entry);
    showAttachedWorkflow();
    return {};
}

void AiChatSessionHost::detachWorkflow() {
    m_attached_workflows.remove(openChatId());
    showAttachedWorkflow();
}

std::optional<AiChatWorkflowEntry> AiChatSessionHost::attachedWorkflow() const {
    const auto found = m_attached_workflows.constFind(openChatId());
    if (found == m_attached_workflows.cend()) {
        return std::nullopt;
    }
    return *found;
}

std::optional<QString> AiChatSessionHost::takeWorkflowForSend() {
    const std::optional<AiChatWorkflowEntry> attached = attachedWorkflow();
    if (!attached.has_value()) {
        return std::nullopt;
    }
    if (!catalogEntry(attached->flow_id).has_value()) {
        // Deleted in the Workflows tab since it was attached: taken off, and said before the
        // send goes without it, never a silent failure.
        detachWorkflow();
        logWarning(
            "AI chat: the attached workflow {} is no longer in the catalog; the message "
            "goes without it",
            attached->flow_id.toStdString());
        Q_EMIT noticeRequested(
            QString(kAiNoticeLevelWarning),
            tr("The workflow \"%1\" is no longer in the Workflows tab, so it was taken off this "
               "message, which goes without it.")
                .arg(attached->name));
        return std::nullopt;
    }
    return attached->flow_id;
}

void AiChatSessionHost::workflowSent(const QString& flow_id) {
    const std::optional<AiChatWorkflowEntry> attached = attachedWorkflow();
    if (attached.has_value() && attached->flow_id == flow_id) {
        detachWorkflow();
    }
}

AiChatWorkflowChip* AiChatSessionHost::addWorkflowChip(AiChatWebView& view) {
    auto* chip = new AiChatWorkflowChip(&view, m_deps.workflow_catalog);
    m_workflow_chips.append(QPointer<AiChatWorkflowChip>(chip));
    connect(chip, &AiChatWorkflowChip::attachRequested, this, [this](const QString& flow_id) {
        const std::expected<void, QString> attached = attachWorkflow(flow_id);
        if (!attached) {
            logWarning("AI chat: the workflow {} was not attached: {}",
                       flow_id.toStdString(),
                       attached.error().toStdString());
            Q_EMIT noticeRequested(QString(kAiNoticeLevelWarning), attached.error());
        }
    });
    connect(chip, &AiChatWorkflowChip::removeRequested, this, &AiChatSessionHost::detachWorkflow);
    // "+ Add workflow..." opens the Workflows tab's import and create, and attaches nothing.
    connect(chip, &AiChatWorkflowChip::addWorkflowRequested, this, [this] {
        if (!m_deps.presenters.open_workflow_add) {
            logWarning("AI chat: \"+ Add workflow...\" has nothing to open in this window");
            return;
        }
        m_deps.presenters.open_workflow_add();
    });
    // Each chat shows its own attached workflow (keyed on openChatId()), a new chat none.
    connect(this, &AiChatSessionHost::sessionChanged, chip, [this, chip] {
        chip->showAttached(attachedWorkflow());
    });
    chip->showAttached(attachedWorkflow());
    return chip;
}

void AiChatSessionHost::showAttachedWorkflow() {
    const std::optional<AiChatWorkflowEntry> attached = attachedWorkflow();
    for (const QPointer<AiChatWorkflowChip>& chip : std::as_const(m_workflow_chips)) {
        if (!chip.isNull()) {
            chip->showAttached(attached);
        }
    }
}

void AiChatSessionHost::connectPickers(AiChatWebView& view) const {
    // Queued: Unattended's native confirmation never runs inside the page's own call.
    connect(&view,
            &AiChatWebView::accessModeRequested,
            this,
            &AiChatSessionHost::handleAccessModeRequested,
            Qt::QueuedConnection);
    connect(&view,
            &AiChatWebView::selectionRequested,
            this,
            &AiChatSessionHost::handleSelectionRequested);
}

void AiChatSessionHost::resetBoundPages() {
    // The view, not its controller: a Retry replaces the controller, and the view keeps the reset
    // and the mode for the next one. The old chat's cards and id go with it; the next chat's id,
    // the catalog and its cards follow once it is open (postOpenChatState).
    m_open_questions = QJsonObject();
    for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
        if (!view.isNull()) {
            view->postConversationCleared();
        }
    }
    setModeOnViews(m_access_mode);
}

void AiChatSessionHost::postOpenQuestions(const AiOpenQuestionsSnapshot& snapshot) {
    m_open_questions = aiOpenQuestionsMessageJson(snapshot);
    for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
        if (!view.isNull()) {
            view->postOpenQuestions(m_open_questions);
        }
    }
}

void AiChatSessionHost::setModeOnViews(AiAccessMode mode) {
    if (!aiAccessModeIsValid(mode)) {
        logWarning("AI chat: no valid access mode to show on the page");
        return;
    }
    for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
        if (!view.isNull()) {
            view->setAccessMode(mode);
        }
    }
}

// ======================================================================
// The mode and the provider and model pickers
// ======================================================================

void AiChatSessionHost::handleAccessModeRequested(AiAccessMode mode) {
    if (!aiAccessModeIsValid(mode)) {
        logWarning("AI chat: the page picked an access mode that is not valid");
        return;
    }
    // One start at a time, never two sessions: a pick while Unattended's questions are open is
    // refused, and the page is put back on the mode that holds.
    if (unattendedStarting()) {
        logInfo("AI chat: a mode pick while Unattended was being turned on was refused");
        setModeOnViews(m_access_mode);
        return;
    }
    if (mode == AiAccessMode::UnattendedFullAccess) {
        if (unattendedActive()) {
            setModeOnViews(m_access_mode);
            return;
        }
        // One Unattended execution at a time, program-wide: refused while anything else holds
        // it, before the danger question, the restore point and the helper.
        if (const std::optional<QString> held = unattendedHeldElsewhere()) {
            setModeOnViews(m_access_mode);
            Q_EMIT noticeRequested(QString(kAiNoticeLevelWarning), *held);
            return;
        }
        // The Workflows tab's own session: the danger question, the restore point, its failure
        // question, and the helper held. It returns at once; the mode takes effect once started.
        m_mode_before_unattended = m_access_mode;
        m_unattended->beginAsync(openChatId(), {}, [this](const UnattendedStart& start) {
            onUnattendedStarted(start);
        });
        return;
    }
    if (unattendedActive()) {
        m_unattended->end(UnattendedSessionEnd::LeftUnattended);
        logInfo("AI chat: Unattended Full Access ended; the helper is let go");
    }
    m_access_mode = mode;
    setModeOnViews(mode);
    Q_EMIT accessModeChanged(mode);
}

void AiChatSessionHost::onUnattendedStarted(const UnattendedStart& start) {
    if (start.outcome == UnattendedStartOutcome::Started) {
        m_access_mode = AiAccessMode::UnattendedFullAccess;
        setModeOnViews(m_access_mode);
        Q_EMIT accessModeChanged(m_access_mode);
        if (!start.notice.isEmpty()) {
            Q_EMIT noticeRequested(start.restore_point_created ? QString(kAiNoticeLevelInfo)
                                                               : QString(kAiNoticeLevelWarning),
                                   start.notice);
        }
        return;
    }
    logInfo("AI chat: Unattended Full Access did not start (outcome {}); the mode stays as it was",
            static_cast<int>(start.outcome));
    setModeOnViews(m_access_mode);
    if (!start.notice.isEmpty()) {
        Q_EMIT noticeRequested(QString(kAiNoticeLevelWarning), start.notice);
    }
}

bool AiChatSessionHost::unattendedActive() const {
    return m_unattended != nullptr && m_unattended->isActive();
}

bool AiChatSessionHost::unattendedStarting() const {
    return m_unattended != nullptr && m_unattended->isStarting();
}

std::optional<AiChatUnattendedHolder> AiChatSessionHost::unattendedHolder() const {
    // A holder only while a turn runs: between turns the chat holds nothing, so the Workflows
    // tab may run Unattended then, and the chat's next turn is checked again when it starts.
    const bool turn_runs = m_bundle && m_store && m_bundle->session().isRunning();
    if (!unattendedActive() || !turn_runs) {
        return std::nullopt;
    }
    const QString title = m_store->currentSessionInfo().title;
    return AiChatUnattendedHolder{
        .chat_id = openChatId(),
        .name = title.isEmpty() ? tr("the open chat") : tr("the chat \"%1\"").arg(title),
    };
}

std::optional<QString> AiChatSessionHost::unattendedHeldElsewhere() const {
    if (!m_deps.unattended_held_by) {
        return std::nullopt;
    }
    std::optional<QString> held = m_deps.unattended_held_by(openChatId());
    if (held) {
        logInfo("AI chat: Unattended was refused for this chat: {}", held->toStdString());
    }
    return held;
}

void AiChatSessionHost::pollUnattended() {
    if (m_unattended) {
        m_unattended->pollElevation();
    }
}

void AiChatSessionHost::endUnattended(UnattendedSessionEnd reason) {
    if (!m_unattended) {
        return;
    }
    const bool starting = m_unattended->isStarting();
    const bool active = m_unattended->isActive();
    if (!starting && !active) {
        return;
    }
    // A start under way is abandoned (its question closed, a helper it took let go); a session
    // on ends and lets the helper go.
    m_unattended->cancelStart();
    if (active) {
        m_unattended->end(reason);
    }
    logInfo("AI chat: Unattended Full Access ended (reason {})", static_cast<int>(reason));
    if (m_access_mode == AiAccessMode::UnattendedFullAccess) {
        m_access_mode = m_mode_before_unattended;
    }
    if (reason == UnattendedSessionEnd::Closed) {
        return;
    }
    setModeOnViews(m_access_mode);
    if (active) {
        Q_EMIT accessModeChanged(m_access_mode);
    }
}

void AiChatSessionHost::makeUnattendedSession() {
    // The AI and flow side's own broker and the holds on its helper, never the session broker.
    ElevationBroker* broker = m_deps.elevation ? m_deps.elevation() : nullptr;
    const std::shared_ptr<AiElevationHolds> holds =
        m_deps.elevation_holds ? m_deps.elevation_holds() : std::shared_ptr<AiElevationHolds>();
    m_restore_points = m_deps.restore_point_creator
                           ? std::make_unique<AiRestorePointService>(m_deps.restore_point_creator)
                           : std::make_unique<AiRestorePointService>(broker, holds);
    UnattendedSessionSeams seams;
    seams.ask = m_deps.presenters.ask_unattended;
    seams.close_prompt = m_deps.presenters.close_unattended_prompt;
    seams.create_restore_point_async = [host = QPointer<AiChatSessionHost>(this)](
                                           UnattendedRestorePointDone done) {
        if (host.isNull()) {
            done(std::unexpected(AiChatSessionHost::tr("The chat has closed.")));
            return;
        }
        Q_EMIT host->noticeRequested(QString(kAiNoticeLevelInfo),
                                     AiChatSessionHost::tr(
                                         "Creating a restore point before Unattended starts..."));
        AiChatSessionHost::restorePointMaker(host.data())(std::move(done));
    };
    // One hold on the shared helper for the whole session: one UAC prompt at most, at the start.
    // Without the holds the session fails closed (NotConfigured).
    if (holds) {
        seams.elevation = holds->newHold();
    }
    seams.clock_ms = m_deps.unattended_clock;
    seams.refresh_timer = m_deps.unattended_refresh_timer;
    m_unattended = std::make_unique<UnattendedSession>(std::move(seams));
}

std::function<void(UnattendedRestorePointDone)> AiChatSessionHost::restorePointMaker(
    AiChatSessionHost* host) {
    return [host = QPointer<AiChatSessionHost>(host)](const UnattendedRestorePointDone& done) {
        if (host.isNull() || !host->m_restore_points) {
            done(std::unexpected(
                AiChatSessionHost::tr("The chat has closed, so no restore point was made.")));
            return;
        }
        AiRestorePointService* service = host->m_restore_points.get();
        // The outcome reaches done once, from the service's own finished() on the GUI thread's
        // event loop: the creation itself runs on the service's worker.
        const auto connection = std::make_shared<QMetaObject::Connection>();
        *connection = connect(service,
                              &AiRestorePointService::finished,
                              service,
                              [connection, done](const AiRestorePointResult& result) {
                                  QObject::disconnect(*connection);
                                  if (result.created) {
                                      done({});
                                      return;
                                  }
                                  done(std::unexpected(result.error_message));
                              });
        const auto started = service->start(
            AiChatSessionHost::tr("S.A.K. creates a restore point before Unattended starts."));
        if (!started) {
            QObject::disconnect(*connection);
            done(std::unexpected(aiRestorePointStartRefusalText(started.error())));
        }
    };
}

void AiChatSessionHost::handleSelectionRequested(const AiChatSelection& pick) {
    const auto applied = aiChatApplyPick(*m_deps.selection, m_offered, pick);
    if (!applied) {
        logWarning("AI chat: the page's model pick was refused: {}", applied.error().toStdString());
    }
    postSelectionCatalog();
    Q_EMIT selectionChanged();
}

AiChatPickerCatalog AiChatSessionHost::pickerCatalog() const {
    return aiChatPickerCatalogFor(
        aiChatPickerSourceOf(*m_deps.selection, *m_deps.vendors, m_deps.endpoints));
}

void AiChatSessionHost::postSelectionCatalog() {
    AiChatPickerCatalog now = pickerCatalog();
    if (now.left_out != m_left_out) {
        for (const QString& reason : std::as_const(now.left_out)) {
            logWarning("AI chat: {}", reason.toStdString());
        }
        m_left_out = now.left_out;
    }
    m_offered = std::move(now.catalog);
    // The pick changed the model: the page's sessionInfo says so first (same chat id), so the
    // two never disagree.
    const QString model_id = m_offered.selection.model_id.value_or(QString());
    if (model_id != m_session_info_model) {
        postSessionInfo(model_id);
    }
    for (const QPointer<AiChatWebView>& view : std::as_const(m_views)) {
        if (!view.isNull()) {
            view->postSelectionCatalog(m_offered);
        }
    }
}

void AiChatSessionHost::handleSessionAction(AiSessionAction action) {
    switch (action) {
    case AiSessionAction::OpenProviders:
        m_deps.presenters.open_accounts(AiChatAccountsFocus::Providers);
        return;
    case AiSessionAction::RaiseSpendCap:
        m_deps.presenters.open_accounts(AiChatAccountsFocus::SpendCap);
        return;
    case AiSessionAction::Compact:
        compactOpenChat();
        return;
    }
    logError("AI chat: the session offered an action the host does not know ({})",
             static_cast<int>(action));
}

void AiChatSessionHost::compactOpenChat() {
    if (!m_bundle) {
        logWarning("AI chat: compacting was offered with no chat open");
        return;
    }
    const auto compacted = m_bundle->session().compact();
    if (!compacted) {
        logWarning("AI chat: compacting the conversation was refused: {}",
                   compacted.error().toStdString());
        Q_EMIT noticeRequested(
            QString(kAiNoticeLevelWarning),
            tr("Compacting the conversation was not taken: %1").arg(compacted.error()));
    }
}

void AiChatSessionHost::handleHostAction(const QString& action) {
    if (action == kHostActionChatSettings) {
        m_deps.presenters.open_chat_settings();
        return;
    }
    if (action == kHostActionAddProvider || action == kHostActionManageModels) {
        m_deps.presenters.open_accounts(AiChatAccountsFocus::Providers);
        return;
    }
    logWarning("AI chat: the page asked for host action '{}', which S.A.K. does not offer",
               action.toStdString());
}

void AiChatSessionHost::handleExternalLink(const QUrl& url) {
    handleExternalHref(url.toString(QUrl::FullyEncoded));
}

void AiChatSessionHost::handleExternalHref(const QString& href) {
    // The scheme is read off the exact string, then the strict parse must agree with it.
    const bool web_scheme = href.startsWith(QLatin1String("https://")) ||
                            href.startsWith(QLatin1String("http://"));
    const QUrl url(href, QUrl::StrictMode);
    if (!web_scheme || !url.isValid() || url.host().isEmpty()) {
        refuseLink(href, tr("The chat opens only web links, so this link was not opened: %1"));
        return;
    }
    if (!url.userInfo().isEmpty()) {
        refuseLink(href,
                   tr("The chat does not open a link that carries a user name or password: %1"));
        return;
    }
    // The page's own string, unchanged: never the parse's rewrite of it. A failure is the
    // opener's to show (a logged warning with the reason, after the press returns), so the page
    // is told nothing more here; the host notes only that it failed, never the link.
    if (const auto opened = m_deps.presenters.open_web_url(href); !opened) {
        logInfo("AI chat: a web link from the chat was not opened; the opener showed why");
    }
}

void AiChatSessionHost::refuseLink(const QString& href, const QString& reason) {
    // Only the scheme is logged: the rest of a refused link can carry anything.
    const QString scheme = QUrl(href, QUrl::StrictMode).scheme();
    logWarning("AI chat: a '{}' link was refused",
               scheme.isEmpty() ? std::string("(no scheme)") : scheme.toStdString());
    Q_EMIT noticeRequested(QString(kAiNoticeLevelWarning), reason.arg(aiChatInertLinkText(href)));
}

void AiChatSessionHost::handleAccountsRequested() {
    m_deps.presenters.open_accounts(AiChatAccountsFocus::Providers);
}

// ======================================================================
// AiChatDeferredPage
// ======================================================================

AiChatDeferredPage::AiChatDeferredPage(Build build, QWidget* parent)
    : QWidget(parent), m_build(std::move(build)) {
    Q_ASSERT(m_build);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingNone);
}

void AiChatDeferredPage::setContent(QWidget* content) {
    delete m_content.data();
    m_content = content;
    if (content != nullptr) {
        layout()->addWidget(content);
        content->show();
    }
}

void AiChatDeferredPage::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    m_shown = true;
    update();
}

void AiChatDeferredPage::paintEvent(QPaintEvent* event) {
    QWidget::paintEvent(event);
    if (!m_shown || m_built || m_queued) {
        return;
    }
    // Once: the window has painted with this page in it; build on the next turn of the loop.
    m_queued = true;
    QTimer::singleShot(0, this, &AiChatDeferredPage::buildNow);
}

void AiChatDeferredPage::buildNow() {
    m_built = true;
    setContent(m_build(this));
}

}  // namespace sak::ai
