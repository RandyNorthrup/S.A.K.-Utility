// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_chat_session_factory.h"

#include "sak/ai/agent/ai_chat_report.h"
#include "sak/ai/agent/ai_question_cards.h"
#include "sak/ai/agent/ai_session_naming.h"
#include "sak/ai/agent/ai_session_restore.h"
#include "sak/ai/agent/ai_session_resume.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/ai_model_selection.h"
#include "sak/logger.h"

#include <QDir>
#include <QUuid>

#include <utility>

namespace sak::ai {

AiChatSessionBundle::AiChatSessionBundle(AiChatSessionServices services)
    : m_services(std::move(services)) {
    Q_ASSERT(m_services.client != nullptr && m_services.runner != nullptr);
    Q_ASSERT(m_services.approvals != nullptr && m_services.credentials != nullptr);
    Q_ASSERT(m_services.take_turn_settings && m_services.prompt_input);
    makeContext();
    AiChatContextStore* context = m_context.get();
    m_requester = std::make_unique<AiModelClientRequester>(m_services.client);
    const ModelClient* client = m_services.client;
    m_composer = std::make_unique<AiTurnRequestComposer>(AiTurnRequestComposerDeps{
        .store = m_services.store,
        .vendor_for = [client](const QString& vendor_id) { return client->vendorFor(vendor_id); },
        .prompt_input = m_services.prompt_input,
        .context = [context] { return context; },
        .session_tools = m_services.session_tools,
    });
    makeSessionTools();  // H5
    // Rows get UUIDs, as the session's turns and messages do.
    m_scheduler = std::make_unique<AiToolScheduler>(AiToolSchedulerDeps{
        .runner = m_session_tools.get(),
        .approvals = m_services.approvals,
        .context_for = m_services.tool_context,
        .new_id = [] { return QUuid::createUuid().toString(QUuid::WithoutBraces); },
        .emit_event = [this](const AiAgentEvent& event) { m_session->emitStageEvent(event); },
    });
    m_vault = std::make_unique<AiVaultGate>(*m_services.credentials, m_services.vault_presenter);
    makeCompaction();  // H7
    m_session = std::make_unique<AiAgentSession>(AiAgentSessionDeps{
        .model = m_requester.get(),
        .composer = m_composer.get(),
        .tools = m_scheduler.get(),
        .approvals = m_services.approvals,
        .vault = m_vault.get(),
        .session_tools = m_session_tools.get(),
        .compaction = m_compaction.get(),  // H7
        .take_turn_settings = m_services.take_turn_settings,
        .new_id = {},
        .rename = m_services.store ? aiStoreRenamer(m_services.store) : nullptr,
        .first_message_title = m_services.store ? aiFirstMessageTitler(m_services.store) : nullptr,
        .flow_listed = m_services.flow_listed,
        .check_attachments = [context](const QStringList& ids) -> std::expected<void, QString> {
            if (context == nullptr) {
                return std::unexpected(QStringLiteral("This chat takes no attachments."));
            }
            return context->holds(ids);
        },
    });
}

// H7: the context stage, on the same requester (one request at a time) and the composer's own
// base request, window and prices from the client that sends.
void AiChatSessionBundle::makeCompaction() {
    AiTurnRequestComposer* composer = m_composer.get();
    const ModelClient* client = m_services.client;
    m_compaction = std::make_unique<AiCompaction>(AiCompactionDeps{
        .model = m_requester.get(),
        .store = m_services.store,
        .base_request =
            [composer](const AiTurnSettings& settings) { return composer->baseRequest(settings); },
        .window_tokens =
            [client](const AiTurnSettings& settings) {
                return client
                    ->capabilityFor(settings.selection.vendor_id, settings.selection.model_id)
                    .context_window.value;
            },
        .price_card = [client](const AiTurnSettings& settings) -> std::optional<ModelPriceCard> {
            const ModelVendorPreset* vendor = client->vendorFor(settings.selection.vendor_id);
            if (vendor == nullptr) {
                return std::nullopt;
            }
            const ModelPriceQuote quote = client->priceQuote(*vendor, settings.selection.model_id);
            return quote.kind == ModelPriceKind::Priced ? quote.card : std::nullopt;
        },
        .auto_enabled = {},
        .new_id = [] { return QUuid::createUuid().toString(QUuid::WithoutBraces); },
        .take_packed_tokens = [composer] { return composer->takePackedTokensAvoided(); },
    });
}

// H5: the chat's own tools (ask_user, todo_write, recall_output) are answered in front of the
// shared runner; every other call goes on to it. The defer setting is read when a card is shown.
// H7's recall_output reads the chat's own history as compacted: m_compaction is made in the
// constructor before anything can call it, and outlives every call (the session goes first).
void AiChatSessionBundle::makeSessionTools() {
    m_session_tools = std::make_unique<AiSessionToolRunner>(AiSessionToolRunnerDeps{
        .inner = m_services.runner,
        .new_id = {},
        // NOLINTNEXTLINE(readability-trailing-comma) ; false positive: empty aggregate {}
        .question_clock = {},
        .recall =
            [this](const QString& arguments_json) { return m_compaction->recall(arguments_json); },
    });
    m_session_tools->questions().setDeferSeconds([] { return aiQuestionDeferSecondsSetting(); });
}

/// The chat's attached files and instruction files: only with a folder and the host's path check.
void AiChatSessionBundle::makeContext() {
    if (m_services.store && m_services.path_allowed) {
        // The host's alone: only its native dialogs and pasted pictures add to it.
        m_context = std::make_unique<AiChatContextStore>(AiChatContextDeps{
            .store = m_services.store,
            .path_allowed = m_services.path_allowed,
            .new_id = {},
            // The chat's own item log, in memory: no file is read to attach or remove.
            .last_finished_turn =
                [this](const QString& chat_id) -> std::expected<QString, QString> {
                if (!m_item_log || m_item_log->hasFailed() || m_item_log->sessionId() != chat_id) {
                    return std::unexpected(
                        QStringLiteral("This chat's log is not being written, so S.A.K. cannot "
                                       "tell its last finished turn."));
                }
                return m_item_log->lastFinishedTurn();
            },
        });
    }
}

AiChatSessionBundle::~AiChatSessionBundle() {
    // The log first (it watches the session), then the session: its running turn is canceled
    // while everything it uses still exists.
    // H6: nothing of the teardown is recorded as the user's doing (a canceled card, a stopped
    // call).
    if (m_gate_recorder) {
        m_gate_recorder->detach();
    }
    if (m_item_log) {
        m_session_tools->removeSettlementObserver(m_item_log.get());
        m_item_log->detach();
    }
    m_gate_recorder.reset();
    m_item_log.reset();
    m_session.reset();
    m_compaction.reset();     // H7
    m_scheduler.reset();
    m_session_tools.reset();  // after everything that calls it
    m_vault.reset();
    m_composer.reset();
    m_requester.reset();
    m_context.reset();
}

void AiChatSessionBundle::makeChatLogs() {
    if (!m_services.store || m_item_log) {
        return;
    }
    const auto on_failure = m_services.item_log_failure;
    m_item_log = std::make_unique<AiSessionItemLog>(
        m_services.store->sessionSnapshot(), [on_failure](const QString& reason) {
            sak::logWarning("AI chat item log could not be written: {}", reason.toStdString());
            if (on_failure) {
                on_failure(reason);
            }
        });
    // H6: each finished turn is counted in the chat's manifest, for the history list. A count
    // that cannot be written is logged; the chat goes on (the count is a listing fact only).
    const std::shared_ptr<ConversationStore> store = m_services.store;
    m_item_log->setTurnFinishedRecorder([store](const QString& session_id) {
        QString error;
        if (!store->recordFinishedTurn(session_id, &error)) {
            sak::logWarning("AI chat {} finished turn could not be counted: {}",
                            session_id.toStdString(),
                            error.toStdString());
        }
    });
    // H6: what each call the runner ran settled with, and each approval card, are kept, so a
    // chat reopened after S.A.K. closed mid-round owes the model the truth (D12).
    // H5: observed on the chat's own runner, which settles exactly this chat's calls (its own
    // ask_user and todo_write included); the shared runner behind it serves every chat.
    m_session_tools->addSettlementObserver(m_item_log.get());
    m_gate_recorder = std::make_unique<AiApprovalGateRecorder>(
        *m_services.approvals,
        QDir(m_services.store->rootDirectory()).filePath(m_services.store->currentSessionId()));
}

void AiChatSessionBundle::attachItemLog() {
    if (!m_services.store || m_item_log) {
        return;
    }
    makeChatLogs();
    m_item_log->attach(*m_session);
}

void AiChatSessionBundle::startNewChat() {
    if (m_services.store) {
        m_session_tools->questions().setSessionId(m_services.store->currentSessionId());
    }
    if (m_context) {
        // A new chat has no context yet; one that cannot be pointed at refuses every attachment.
        if (auto opened = m_context->openChat(m_services.store->currentSessionId()); !opened) {
            sak::logWarning("AI chat context could not be opened: {}",
                            opened.error().toStdString());
        }
    }
    attachItemLog();
}

std::expected<void, QString> AiChatSessionBundle::openChat(const QString& session_id) {
    if (!m_services.store) {
        return std::unexpected(QStringLiteral("This chat has no folder to open."));
    }
    // H6: the item log, the turn history and the gate log written below are the open chat's.
    if (m_services.store->currentSessionId() != session_id) {
        return std::unexpected(QStringLiteral("Only the chat that is open can be brought back."));
    }
    if (m_context) {
        if (auto context = m_context->openChat(session_id); !context) {
            return std::unexpected(context.error());
        }
    }
    auto opening = aiPrepareChatOpening(*m_services.store, session_id);
    if (!opening) {
        return std::unexpected(opening.error());
    }
    const std::optional<AiChatHistoryFacts> facts = opening->history_facts;
    m_session_tools->questions().setSessionId(session_id);
    makeChatLogs();
    auto opened = aiOpenChat(
        std::move(*opening), *m_session, *m_item_log, *m_services.store->sessionSnapshot());
    if (!opened) {
        return opened;
    }
    if (facts.has_value()) {
        recordHistoryFactsOnOpen(session_id, *facts);
    }
    return {};
}

/// H6: the open chat's history facts as they are now that the opening wrote to it (a turn its
/// restore closed is a finished turn from here on; an old chat's count is its transcript's user
/// prompts, never overwritten with 0). A chat written before the facts
/// existed gets them here, and its turns are counted from now on: the backfill never touches an
/// open chat. A manifest that cannot be written is logged; the chat is open either way.
void AiChatSessionBundle::recordHistoryFactsOnOpen(const QString& session_id,
                                                   const AiChatHistoryFacts& facts) const {
    QString error;
    if (!m_services.store->recordOpenChatFacts(session_id, facts, &error)) {
        sak::logWarning("AI chat {} history facts were not recorded: {}",
                        session_id.toStdString(),
                        error.toStdString());
    }
}

/// A new bundle with the same services, opened on the store's current chat (a fork or a rewind of
/// this one). It only opens: the copy's context was written by the copy itself, before it was
/// marked complete (copyContextAcross, H6's copy_context hook).
std::expected<std::unique_ptr<AiChatSessionBundle>, QString> AiChatSessionBundle::openCurrent() {
    auto opened = std::make_unique<AiChatSessionBundle>(m_services);
    if (auto open = opened->openChat(m_services.store->currentSessionId()); !open) {
        return std::unexpected(open.error());
    }
    return opened;
}

std::expected<void, QString> AiChatSessionBundle::copyContextAcross(
    const QString& source_session_id,
    const QString& new_session_id,
    const QStringList& kept_turns) const {
    if (!m_services.store) {
        return std::unexpected(QStringLiteral("This chat has no folder to copy from."));
    }
    return aiCopyChatContext(*m_services.store, source_session_id, new_session_id, kept_turns);
}

std::expected<std::unique_ptr<AiChatSessionBundle>, QString> AiChatSessionBundle::fork(
    const std::optional<QString>& through_turn_id) {
    if (!m_services.store) {
        return std::unexpected(QStringLiteral("This chat has no folder to fork."));
    }
    const auto forked = aiForkSession(*m_services.store,
                                      m_services.store->currentSessionId(),
                                      through_turn_id,
                                      [this](const AiForkCopy& copy) {
                                          return copyContextAcross(copy.source_session_id,
                                                                   copy.new_session_id,
                                                                   copy.kept_turns);
                                      });
    if (!forked) {
        return std::unexpected(forked.error());
    }
    return openCurrent();
}

std::expected<std::unique_ptr<AiChatSessionBundle>, QString> AiChatSessionBundle::rewind(
    const AiRewindRequest& request, QString* draft) {
    if (!m_services.store) {
        return std::unexpected(QStringLiteral("This chat has no folder to rewind."));
    }
    const auto rewound =
        aiRewindSession(*m_services.store, request, [this](const AiForkCopy& copy) {
            return copyContextAcross(copy.source_session_id, copy.new_session_id, copy.kept_turns);
        });
    if (!rewound) {
        return std::unexpected(rewound.error());
    }
    if (draft != nullptr) {
        *draft = rewound->draft;
    }
    return openCurrent();
}

std::expected<QString, QString> AiChatSessionBundle::writeReport(AiReportFormat format) const {
    if (!m_services.store) {
        return std::unexpected(QString(kAiChatReportNoChat));
    }
    if (m_session->isRunning()) {
        return std::unexpected(QString(kAiChatReportWaitForTurn));
    }
    if (m_compaction && m_compaction->isRunning()) {
        return std::unexpected(QString(kAiChatReportWaitForCompaction));
    }
    return aiWriteChatReport(*m_services.store, format);
}

std::expected<AiTurnSettings, QString> aiTurnSettingsFromSelection(ModelSelection& selection,
                                                                   AiAccessMode mode) {
    if (!aiAccessModeIsValid(mode)) {
        return std::unexpected(QStringLiteral("Choose how much the assistant may do first."));
    }
    const ModelSelectionValue& pending = selection.pending();
    if (pending.vendor_id.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("Choose an AI provider first."));
    }
    if (pending.model_id.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("Choose a model first."));
    }
    return AiTurnSettings{.selection = selection.takeForTurn(), .mode = mode};
}

}  // namespace sak::ai
