// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_session_restore.h"

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/logger.h"

#include <QSet>

#include <utility>
#include <variant>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kSessionIdle{"idle"};
constexpr QLatin1StringView kResolvedByHost{"host"};
constexpr QLatin1StringView kQuestionCancelled{"cancelled"};

constexpr QLatin1StringView kLegacyIdPrefix{"legacy-"};
constexpr QLatin1StringView kLegacyTurnPrefix{"legacy-turn-"};
/// A non-message line of an old chat is shown as a notice of at most this many characters.
constexpr qsizetype kLegacyNoticeMaxChars = 2000;

QString lineError(qsizetype index, const QString& reason) {
    return QStringLiteral("Item log line %1: %2").arg(index + 1).arg(reason);
}

/// The restore's running state while records are applied.
struct Replay {
    AiRestoredLog out;
    /// Turns in start order; approvals and questions in request order.
    QStringList started_turns;
    QStringList approval_order;
    QStringList question_order;
    /// The rows of the approval cards the restore closed: they say why (kAiRestoreClosedApproval).
    QSet<QString> closed_approval_items;
    bool fork_complete{false};
};

void noteOrder(Replay& replay, const AiAgentEvent& event) {
    if (const auto* started = std::get_if<AiTurnStartedEvent>(&event)) {
        replay.started_turns.append(started->turn_id);
    } else if (const auto* approval = std::get_if<AiApprovalRequestedEvent>(&event)) {
        replay.approval_order.append(approval->approval_id);
    } else if (const auto* question = std::get_if<AiQuestionRequestedEvent>(&event)) {
        replay.question_order.append(question->user_input_id);
    }
}

std::expected<void, QString> applyEvent(Replay& replay, const AiAgentEvent& event) {
    if (auto applied = replay.out.session.conversation.apply(event); !applied) {
        return std::unexpected(applied.error().message);
    }
    noteOrder(replay, event);
    return {};
}

std::expected<void, QString> applyOrigin(Replay& replay,
                                         qsizetype index,
                                         const AiItemLogRecord& record) {
    if (index != 0 || replay.out.forked_from.has_value()) {
        return std::unexpected(QStringLiteral("a fork record is only valid as the first line"));
    }
    replay.out.forked_from = record.origin;
    return {};
}

/// A call settlement or a resume record; false when @p record is neither.
bool applyResumeRecord(Replay& replay, const AiItemLogRecord& record) {
    if (record.settled.has_value()) {
        replay.out.settled_outputs.insert(record.settled->call_id, record.settled->output);
        return true;
    }
    if (record.pending_calls.has_value()) {
        replay.out.resume_pending = *record.pending_calls;
        return true;
    }
    if (record.kind == kAiItemLogRecordResumeTaken) {
        replay.out.resume_pending.reset();
        return true;
    }
    return false;
}

std::expected<void, QString> applyRecord(Replay& replay,
                                         qsizetype index,
                                         const AiItemLogRecord& record) {
    if (applyResumeRecord(replay, record)) {
        return {};
    }
    if (record.event.has_value()) {
        return applyEvent(replay, *record.event);
    }
    if (record.cursor.has_value()) {
        replay.out.session.cursor = *record.cursor;
        return {};
    }
    if (record.origin.has_value()) {
        return applyOrigin(replay, index, record);
    }
    if (record.kind == kAiItemLogRecordForkComplete) {
        if (!replay.out.forked_from.has_value() || replay.fork_complete) {
            return std::unexpected(QStringLiteral("a fork-complete record with no fork"));
        }
        replay.fork_complete = true;
    }
    return {};  // rewoundInto: a note for history; it changes nothing in this chat
}

/// Applies a closing event; one the reducer refuses means the restore itself is wrong.
std::expected<void, QString> closeWith(Replay& replay, AiAgentEvent event) {
    if (auto applied = replay.out.session.conversation.apply(event); !applied) {
        return std::unexpected(
            QStringLiteral("Closing the open chat failed: %1").arg(applied.error().message));
    }
    replay.out.closing.append(std::move(event));
    return {};
}

std::expected<void, QString> closeApprovals(Replay& replay) {
    for (const QString& approval_id : replay.approval_order) {
        const auto& pending = replay.out.session.conversation.pendingApprovals();
        const auto found = pending.constFind(approval_id);
        if (found == pending.constEnd()) {
            continue;
        }
        replay.closed_approval_items.insert(found->item_id);
        auto closed = closeWith(replay,
                                AiApprovalResolvedEvent{
                                    .approval_id = approval_id,
                                    .item_id = found->item_id,
                                    .decision = QString(kAiApprovalDecisionAbort),
                                    .resolved_by = QString(kResolvedByHost),
                                    .reason = QString(kAiRestoreClosedApproval),
                                });
        if (!closed) {
            return closed;
        }
    }
    return {};
}

std::expected<void, QString> closeQuestions(Replay& replay) {
    for (const QString& user_input_id : replay.question_order) {
        if (!replay.out.session.conversation.pendingQuestions().contains(user_input_id)) {
            continue;
        }
        auto closed = closeWith(replay,
                                AiQuestionSettledEvent{
                                    .user_input_id = user_input_id,
                                    .outcome = QString(kQuestionCancelled),
                                    .answers = {},
                                    .clarification = std::nullopt,
                                });
        if (!closed) {
            return closed;
        }
    }
    return {};
}

std::expected<void, QString> closeOpenItems(Replay& replay) {
    const QList<AiTranscriptItem> items = replay.out.session.conversation.items();
    for (AiTranscriptItem item : items) {
        if (!aiItemIsOpen(item)) {
            continue;
        }
        item.status = QString(kAiItemStatusInterrupted);
        item.failure_reason = QString(replay.closed_approval_items.contains(item.item_id)
                                          ? kAiRestoreClosedApproval
                                          : kAiRestoreInterruptedItem);
        if (auto closed = closeWith(replay, AiItemCompletedEvent{.item = std::move(item)});
            !closed) {
            return closed;
        }
    }
    return {};
}

std::expected<void, QString> closeRunningTurn(Replay& replay) {
    const std::optional<QString> running = replay.out.session.conversation.runningTurnId();
    if (!running.has_value()) {
        return {};
    }
    auto ended = closeWith(replay,
                           AiTurnCompletedEvent{
                               .turn_id = *running,
                               .terminal = QString(kAiTurnTerminalCancelled),
                               .reason = QString(kAiRestoreInterruptedTurn),
                               .error_kind = {},
                               .duration_ms = {},
                           });
    if (!ended) {
        return ended;
    }
    return closeWith(replay, AiSessionStatusEvent{.status = QString(kSessionIdle)});
}

std::expected<void, QString> closeOpenWork(Replay& replay) {
    for (auto step : {&closeApprovals, &closeQuestions, &closeOpenItems, &closeRunningTurn}) {
        if (auto closed = step(replay); !closed) {
            return closed;
        }
    }
    return {};
}

void finish(Replay& replay) {
    AiRestoredSession& session = replay.out.session;
    if (const auto& usage = session.conversation.tokenUsage(); usage.has_value()) {
        session.tokens = AiTokenTotals{
            .input_tokens = usage->input_tokens,
            .output_tokens = usage->output_tokens,
            .cached_tokens = usage->cached_tokens.value_or(0),
            .reasoning_tokens = usage->reasoning_tokens.value_or(0),
        };
    }
    for (const QString& turn_id : replay.started_turns) {
        if (session.conversation.turnTerminal(turn_id).has_value()) {
            replay.out.completed_turns.append(turn_id);
        }
    }
}

// ======================================================================
// An old chat
// ======================================================================

/// Builds an old chat's conversation: a turn per technician message, its replies in it.
class LegacyBuilder {
public:
    void add(const QJsonObject& record);
    AiRestoredSession finish();

private:
    void apply(const AiAgentEvent& event);
    void openTurn();
    void closeTurn();
    void message(const QString& kind, const QString& text);
    [[nodiscard]] QString nextId() { return QString(kLegacyIdPrefix) + QString::number(++m_ids); }

    AiConversation m_conversation;
    QString m_turn_id;
    int m_turns{0};
    int m_ids{0};
};

void LegacyBuilder::apply(const AiAgentEvent& event) {
    // Every event here is built to fit; one the reducer refused drops only that row, and says so.
    if (auto applied = m_conversation.apply(event); !applied) {
        sak::logWarning("An earlier version's chat line could not be shown: {}",
                        applied.error().message.toStdString());
    }
}

void LegacyBuilder::openTurn() {
    m_turn_id = QString(kLegacyTurnPrefix) + QString::number(++m_turns);
    apply(AiTurnStartedEvent{.turn_id = m_turn_id});
}

void LegacyBuilder::closeTurn() {
    if (m_turn_id.isEmpty()) {
        return;
    }
    apply(AiTurnCompletedEvent{
        .turn_id = m_turn_id,
        .terminal = QString(kAiTurnTerminalCompleted),
        .reason = {},
        .error_kind = {},
        .duration_ms = {},
    });
    m_turn_id.clear();
}

void LegacyBuilder::message(const QString& kind, const QString& text) {
    AiTranscriptItem item;
    item.item_id = nextId();
    item.kind = kind;
    item.status = QString(kAiItemStatusCompleted);
    item.turn_id = m_turn_id;
    item.text = text;
    apply(AiItemStartedEvent{.item = std::move(item)});
}

void LegacyBuilder::add(const QJsonObject& record) {
    const QString role = record.value(QStringLiteral("role")).toString().trimmed();
    const QString text = record.value(QStringLiteral("text")).toString().trimmed();
    if (text.isEmpty()) {
        return;
    }
    const QString lowered = role.toLower();
    if (lowered == QLatin1String("you") || lowered == QLatin1String("user")) {
        closeTurn();
        openTurn();
        message(QString(kAiItemKindUserMessage), text);
        return;
    }
    if (lowered == QLatin1String("assistant")) {
        if (m_turn_id.isEmpty()) {
            openTurn();
        }
        message(QString(kAiItemKindAgentMessage), text);
        return;
    }
    // A tool result, a system line, an error: what it said, as a notice.
    const QString label = role.isEmpty() ? QStringLiteral("Note") : role;
    apply(AiBackendNoticeEvent{
        .level = QString(lowered == QLatin1String("error") ? kAiNoticeLevelError
                                                           : kAiNoticeLevelInfo),
        .text = QStringLiteral("%1: %2").arg(label, text.left(kLegacyNoticeMaxChars)),
    });
}

AiRestoredSession LegacyBuilder::finish() {
    closeTurn();
    apply(AiBackendNoticeEvent{
        .level = QString(kAiNoticeLevelInfo),
        .text = QString(kAiLegacyChatNotice),
    });
    AiRestoredSession session;
    session.conversation = std::move(m_conversation);
    session.read_only_reason = QString(kAiLegacyChatNotice);
    return session;
}

}  // namespace

std::expected<AiRestoredLog, QString> aiRestoreItemLog(const QVector<QJsonObject>& stored) {
    Replay replay;
    for (qsizetype index = 0; index < stored.size(); ++index) {
        auto record = aiDecodeItemLogRecord(stored.at(index));
        if (!record) {
            return std::unexpected(lineError(index, record.error()));
        }
        if (auto applied = applyRecord(replay, index, *record); !applied) {
            return std::unexpected(lineError(index, applied.error()));
        }
    }
    if (replay.out.forked_from.has_value() && !replay.fork_complete) {
        return std::unexpected(
            QStringLiteral("This forked chat was not copied completely, so it cannot be opened."));
    }
    if (auto closed = closeOpenWork(replay); !closed) {
        return std::unexpected(closed.error());
    }
    finish(replay);
    return std::move(replay.out);
}

AiRestoredSession aiRestoreLegacyTranscript(const QVector<QJsonObject>& transcript) {
    LegacyBuilder builder;
    for (const QJsonObject& record : transcript) {
        builder.add(record);
    }
    return builder.finish();
}

std::expected<AiRestoredLog, QString> aiLoadSession(const ConversationStore& store,
                                                    const QString& session_id) {
    QString error;
    const auto records = store.loadItemRecords(session_id, &error);
    if (!records.has_value()) {
        return std::unexpected(error);
    }
    if (!records->isEmpty()) {
        return aiRestoreItemLog(*records);
    }
    const auto transcript = store.loadTranscriptRecords(session_id, &error);
    if (!transcript.has_value()) {
        return std::unexpected(error);
    }
    AiRestoredLog restored;
    if (!transcript->isEmpty()) {
        restored.session = aiRestoreLegacyTranscript(*transcript);
    }
    return restored;
}

}  // namespace sak::ai
