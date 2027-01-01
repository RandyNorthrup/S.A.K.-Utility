// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_session_item_log.h"

#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/ai/agent/ai_agent_session_engine.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_secret_redaction.h"
#include "sak/logger.h"

#include <QJsonArray>
#include <QJsonValue>

#include <type_traits>
#include <utility>
#include <variant>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kVersionField{"item_log_version"};
constexpr QLatin1StringView kRecordField{"record"};
constexpr QLatin1StringView kEventField{"event"};
constexpr QLatin1StringView kPreviousResponseField{"previous_response_id"};
constexpr QLatin1StringView kUnsentOutputsField{"unsent_outputs"};
constexpr QLatin1StringView kCallIdField{"call_id"};
constexpr QLatin1StringView kOutputField{"output"};
constexpr QLatin1StringView kSessionIdField{"session_id"};
constexpr QLatin1StringView kThroughTurnField{"through_turn_id"};
constexpr QLatin1StringView kRewindField{"rewind"};
constexpr QLatin1StringView kBeforeTurnField{"before_turn_id"};
constexpr QLatin1StringView kCallsField{"calls"};
constexpr QLatin1StringView kNameField{"name"};
constexpr QLatin1StringView kArgumentsField{"arguments"};

/// Every string value through redactSecrets, the structure and every key left as they are, so
/// the record decodes again (a key-based wholesale replacement would turn a count into text).
QJsonValue redactedValue(const QJsonValue& value);

QJsonObject redactedObject(const QJsonObject& object) {
    QJsonObject out;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        out.insert(it.key(), redactedValue(it.value()));
    }
    return out;
}

QJsonValue redactedValue(const QJsonValue& value) {
    if (value.isString()) {
        return redactSecrets(value.toString());
    }
    if (value.isObject()) {
        return redactedObject(value.toObject());
    }
    if (value.isArray()) {
        QJsonArray out;
        for (const auto& element : value.toArray()) {
            out.append(redactedValue(element));
        }
        return out;
    }
    return value;
}

QJsonObject envelope(QLatin1StringView kind) {
    QJsonObject record;
    record.insert(kVersionField, kAiItemLogVersion);
    record.insert(kRecordField, QString(kind));
    return record;
}

/// True for the events that carry an item snapshot.
template <typename Event>
constexpr bool kIsItemEvent = std::is_same_v<Event, AiItemStartedEvent> ||
                              std::is_same_v<Event, AiItemUpdatedEvent> ||
                              std::is_same_v<Event, AiItemCompletedEvent>;

/// @p event with its item replaced by @p folded's snapshot of it (item events only).
AiAgentEvent withFoldedItem(const AiAgentEvent& event, const AiConversation& folded) {
    return std::visit(
        [&folded](const auto& alternative) -> AiAgentEvent {
            using Event = std::decay_t<decltype(alternative)>;
            if constexpr (kIsItemEvent<Event>) {
                Event copy = alternative;
                if (auto item = folded.item(alternative.item.item_id); item.has_value()) {
                    copy.item = std::move(*item);
                }
                return copy;
            } else {
                return alternative;
            }
        },
        event);
}

bool sameCursor(const AiTurnCursor& left, const AiTurnCursor& right) {
    if (left.previous_response_id != right.previous_response_id ||
        left.unsent_outputs.size() != right.unsent_outputs.size()) {
        return false;
    }
    for (qsizetype index = 0; index < left.unsent_outputs.size(); ++index) {
        const OpenAIFunctionOutput& a = left.unsent_outputs.at(index);
        const OpenAIFunctionOutput& b = right.unsent_outputs.at(index);
        if (a.call_id != b.call_id || a.output != b.output) {
            return false;
        }
    }
    return true;
}

std::expected<AiTurnCursor, QString> cursorFrom(const QJsonObject& stored) {
    const QJsonValue response = stored.value(kPreviousResponseField);
    const QJsonValue outputs = stored.value(kUnsentOutputsField);
    if (!response.isString() || !outputs.isArray()) {
        return std::unexpected(QStringLiteral("item log cursor record is incomplete"));
    }
    AiTurnCursor cursor;
    cursor.previous_response_id = response.toString();
    for (const auto& value : outputs.toArray()) {
        const QJsonObject output = value.toObject();
        const QJsonValue call_id = output.value(kCallIdField);
        const QJsonValue text = output.value(kOutputField);
        if (!call_id.isString() || call_id.toString().isEmpty() || !text.isString()) {
            return std::unexpected(QStringLiteral("item log cursor output has no call id"));
        }
        cursor.unsent_outputs.append({.call_id = call_id.toString(), .output = text.toString()});
    }
    return cursor;
}

std::expected<AiForkOrigin, QString> originFrom(const QJsonObject& stored) {
    const QJsonValue session = stored.value(kSessionIdField);
    const QJsonValue through = stored.value(kThroughTurnField);
    const QJsonValue rewind = stored.value(kRewindField);
    if (!session.isString() || session.toString().isEmpty() || !through.isString() ||
        !rewind.isBool()) {
        return std::unexpected(QStringLiteral("item log fork record is incomplete"));
    }
    return AiForkOrigin{
        .session_id = session.toString(),
        .through_turn_id = through.toString(),
        .rewind = rewind.toBool(),
    };
}

std::expected<OpenAIFunctionOutput, QString> settledFrom(const QJsonObject& stored) {
    const QJsonValue call_id = stored.value(kCallIdField);
    const QJsonValue output = stored.value(kOutputField);
    if (!call_id.isString() || call_id.toString().isEmpty() || !output.isString()) {
        return std::unexpected(QStringLiteral("item log call settlement is incomplete"));
    }
    return OpenAIFunctionOutput{.call_id = call_id.toString(), .output = output.toString()};
}

std::expected<QVector<OpenAIFunctionCall>, QString> pendingFrom(const QJsonObject& stored) {
    const QJsonValue calls = stored.value(kCallsField);
    if (!calls.isArray()) {
        return std::unexpected(QStringLiteral("item log resume record has no calls"));
    }
    QVector<OpenAIFunctionCall> out;
    for (const auto& value : calls.toArray()) {
        const QJsonObject call = value.toObject();
        const QJsonValue call_id = call.value(kCallIdField);
        const QJsonValue name = call.value(kNameField);
        const QJsonValue arguments = call.value(kArgumentsField);
        if (!call_id.isString() || call_id.toString().isEmpty() || !name.isString() ||
            name.toString().isEmpty() || !arguments.isString()) {
            return std::unexpected(QStringLiteral("item log resume call is incomplete"));
        }
        out.append({
            .call_id = call_id.toString(),
            .name = name.toString(),
            .arguments_json = arguments.toString(),
        });
    }
    return out;
}

/// The resume records' bodies; nullopt when @p kind is not one of them.
std::optional<std::expected<void, QString>> decodeResumeBody(const QString& kind,
                                                             const QJsonObject& stored,
                                                             AiItemLogRecord& record) {
    if (kind == kAiItemLogRecordCallSettled) {
        auto settled = settledFrom(stored);
        if (!settled) {
            return std::expected<void, QString>(std::unexpected(settled.error()));
        }
        record.settled = std::move(*settled);
        return std::expected<void, QString>();
    }
    if (kind == kAiItemLogRecordResumePending) {
        auto calls = pendingFrom(stored);
        if (!calls) {
            return std::expected<void, QString>(std::unexpected(calls.error()));
        }
        record.pending_calls = std::move(*calls);
        return std::expected<void, QString>();
    }
    if (kind == kAiItemLogRecordResumeTaken) {
        return std::expected<void, QString>();
    }
    return std::nullopt;
}

std::expected<void, QString> decodeBody(const QString& kind,
                                        const QJsonObject& stored,
                                        AiItemLogRecord& record) {
    if (auto resume = decodeResumeBody(kind, stored, record); resume.has_value()) {
        return *resume;
    }
    if (kind == kAiItemLogRecordEvent) {
        auto event = aiAgentEventFromJson(stored.value(kEventField).toObject());
        if (!event) {
            return std::unexpected(
                QStringLiteral("item log event does not decode: %1").arg(event.error().message));
        }
        record.event = std::move(*event);
        return {};
    }
    if (kind == kAiItemLogRecordCursor) {
        auto cursor = cursorFrom(stored);
        if (!cursor) {
            return std::unexpected(cursor.error());
        }
        record.cursor = std::move(*cursor);
        return {};
    }
    if (kind == kAiItemLogRecordForkedFrom) {
        auto origin = originFrom(stored);
        if (!origin) {
            return std::unexpected(origin.error());
        }
        record.origin = std::move(*origin);
        return {};
    }
    if (kind == kAiItemLogRecordForkComplete || kind == kAiItemLogRecordRewoundInto) {
        return {};
    }
    return std::unexpected(QStringLiteral("unknown item log record \"%1\"").arg(kind));
}

}  // namespace

bool aiItemLogKeepsEvent(const AiAgentEvent& event) {
    return !std::holds_alternative<AiTextDeltaEvent>(event) &&
           !std::holds_alternative<AiToolArgumentPreviewEvent>(event) &&
           !std::holds_alternative<AiTurnRetryEvent>(event) &&
           !std::holds_alternative<AiContextUsageEvent>(event) &&
           !std::holds_alternative<AiSkillsChangedEvent>(event);
}

QJsonObject aiItemLogEventRecord(const AiAgentEvent& event, const AiConversation& folded) {
    return aiItemLogEventRecord(withFoldedItem(event, folded));
}

QJsonObject aiItemLogEventRecord(const AiAgentEvent& event) {
    QJsonObject record = envelope(kAiItemLogRecordEvent);
    record.insert(kEventField, redactedObject(aiAgentEventToJson(event)));
    return record;
}

QJsonObject aiItemLogCursorRecord(const AiTurnCursor& cursor) {
    QJsonObject record = envelope(kAiItemLogRecordCursor);
    record.insert(kPreviousResponseField, cursor.previous_response_id);
    QJsonArray outputs;
    for (const OpenAIFunctionOutput& output : cursor.unsent_outputs) {
        outputs.append(QJsonObject{
            {QString(kCallIdField), output.call_id},
            {QString(kOutputField), redactSecrets(output.output)},
        });
    }
    record.insert(kUnsentOutputsField, outputs);
    return record;
}

QJsonObject aiItemLogForkedFromRecord(const AiForkOrigin& origin) {
    QJsonObject record = envelope(kAiItemLogRecordForkedFrom);
    record.insert(kSessionIdField, origin.session_id);
    record.insert(kThroughTurnField, origin.through_turn_id);
    record.insert(kRewindField, origin.rewind);
    return record;
}

QJsonObject aiItemLogForkCompleteRecord() {
    return envelope(kAiItemLogRecordForkComplete);
}

QJsonObject aiItemLogRewoundIntoRecord(const QString& new_session_id,
                                       const QString& before_turn_id) {
    QJsonObject record = envelope(kAiItemLogRecordRewoundInto);
    record.insert(kSessionIdField, new_session_id);
    record.insert(kBeforeTurnField, before_turn_id);
    return record;
}

QJsonObject aiItemLogCallSettledRecord(const OpenAIFunctionOutput& output) {
    QJsonObject record = envelope(kAiItemLogRecordCallSettled);
    record.insert(kCallIdField, output.call_id);
    record.insert(kOutputField, redactSecrets(output.output));
    return record;
}

QJsonObject aiItemLogResumePendingRecord(const QVector<OpenAIFunctionCall>& calls) {
    QJsonObject record = envelope(kAiItemLogRecordResumePending);
    QJsonArray array;
    for (const OpenAIFunctionCall& call : calls) {
        array.append(QJsonObject{
            {QString(kCallIdField), call.call_id},
            {QString(kNameField), call.name},
            {QString(kArgumentsField), call.arguments_json},
        });
    }
    record.insert(kCallsField, array);
    return record;
}

QJsonObject aiItemLogResumeTakenRecord() {
    return envelope(kAiItemLogRecordResumeTaken);
}

std::expected<AiItemLogRecord, QString> aiDecodeItemLogRecord(const QJsonObject& stored) {
    const QJsonValue version = stored.value(kVersionField);
    if (!version.isDouble() || version.toInt() != kAiItemLogVersion ||
        version.toDouble() != static_cast<double>(kAiItemLogVersion)) {
        return std::unexpected(QStringLiteral("item log record of an unsupported version"));
    }
    AiItemLogRecord record;
    record.kind = stored.value(kRecordField).toString();
    record.raw = stored;
    if (auto decoded = decodeBody(record.kind, stored, record); !decoded) {
        return std::unexpected(decoded.error());
    }
    return record;
}

// ======================================================================
// AiSessionItemLog
// ======================================================================

AiSessionItemLog::AiSessionItemLog(std::shared_ptr<const ConversationStore> session_store,
                                   FailureSink on_failure)
    : m_store(std::move(session_store)), m_on_failure(std::move(on_failure)) {
    if (m_store) {
        m_session_id = m_store->currentSessionId();
    }
    if (m_session_id.isEmpty()) {
        m_failed = true;  // nothing to write into: the log never records anything
    }
}

AiSessionItemLog::~AiSessionItemLog() {
    detach();
}

void AiSessionItemLog::attach(AiAgentSession& session, const QString& last_finished_turn) {
    detach();
    m_session = &session;
    m_last_finished_turn = last_finished_turn;
    m_recorded_cursor = session.cursor();
    m_resume_pending = !session.pendingResumeCalls().isEmpty();
    session.setFoldObserver([this](const AiAgentEvent& event) { onFolded(event); });
    m_turn_finished = QObject::connect(&session, &AiAgentSession::turnFinished, &session, [this] {
        onTurnFinished();
    });
}

void AiSessionItemLog::detach() {
    if (m_session != nullptr) {
        QObject::disconnect(m_turn_finished);
        m_session->setFoldObserver({});
        m_session = nullptr;
    }
}

bool AiSessionItemLog::append(const QVector<QJsonObject>& records, QString* error_message) {
    if (m_failed) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("This chat's item log stopped after a failed write");
        }
        return false;
    }
    QString error;
    if (!m_store->appendItemRecords(records, &error)) {
        fail(error);
        if (error_message != nullptr) {
            *error_message = std::move(error);
        }
        return false;
    }
    return true;
}

void AiSessionItemLog::onFolded(const AiAgentEvent& event) {
    if (m_failed || m_session == nullptr) {
        return;
    }
    QVector<QJsonObject> records;
    if (aiItemLogKeepsEvent(event)) {
        records.append(aiItemLogEventRecord(event, m_session->conversation()));
    }
    const AiTurnCursor& cursor = m_session->cursor();
    if (!sameCursor(cursor, m_recorded_cursor)) {
        records.append(aiItemLogCursorRecord(cursor));
        m_recorded_cursor = cursor;
    }
    // The turn that judges the pending resume calls started: a later restore plans none again.
    if (m_resume_pending && m_session->pendingResumeCalls().isEmpty()) {
        records.append(aiItemLogResumeTakenRecord());
        m_resume_pending = false;
    }
    if (records.isEmpty()) {
        return;
    }
    if (append(records, nullptr)) {
        noteWritten(event);
    }
}

void AiSessionItemLog::noteWritten(const AiAgentEvent& event) {
    // A turnCompleted the log wrote: that turn is finished (lastFinishedTurn), one more for the
    // chat's history facts.
    if (const auto* completed = std::get_if<AiTurnCompletedEvent>(&event)) {
        m_last_finished_turn = completed->turn_id;
        if (m_turn_finished_recorder) {
            m_turn_finished_recorder(m_session_id);
        }
    }
}

void AiSessionItemLog::onTurnFinished() {
    if (m_failed || m_session == nullptr || m_resume_pending ||
        m_session->pendingResumeCalls().isEmpty()) {
        return;
    }
    m_resume_pending = true;
    (void)append({aiItemLogResumePendingRecord(m_session->pendingResumeCalls())}, nullptr);
}

void AiSessionItemLog::toolCallSettled(const AiToolSettlement& settlement) {
    if (m_failed || m_session == nullptr || !isThisChatsCall(settlement)) {
        return;
    }
    (void)append({aiItemLogCallSettledRecord(settlement.output)}, nullptr);
}

bool AiSessionItemLog::isThisChatsCall(const AiToolSettlement& settlement) const {
    // The runner is shared (the Workflows tab, another chat): only a call whose tool row this
    // chat's conversation holds, in the same turn, is this chat's.
    const std::optional<AiTranscriptItem> row = m_session->conversation().item(settlement.item_id);
    return !settlement.item_id.isEmpty() && row.has_value() && row->kind == kAiItemKindToolCall &&
           row->turn_id == settlement.turn_id;
}

void AiSessionItemLog::fail(const QString& reason) {
    if (m_failed) {
        return;
    }
    m_failed = true;
    sak::logError("AI chat item log for {} stopped: {}",
                  m_session_id.toStdString(),
                  reason.toStdString());
    if (m_on_failure) {
        m_on_failure(reason);
    }
}

}  // namespace sak::ai
