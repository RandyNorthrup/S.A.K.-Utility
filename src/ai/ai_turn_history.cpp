// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_turn_history.h"

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_secret_redaction.h"

#include <QJsonValue>
#include <QLatin1StringView>
#include <QSet>

#include <array>
#include <utility>

namespace sak::ai {

namespace {

constexpr auto kKindField = "kind";
constexpr auto kEncryptedContentField = "encrypted_content";
constexpr auto kTurnIdField = "turn_id";
constexpr auto kKeptFromTurnField = "kept_from_turn";  // H7 (compaction)

struct KindName {
    TurnItemKind kind{TurnItemKind::UserMessage};
    QLatin1StringView name;
    /// What an item of this kind must carry, named in the refusal when it does not.
    QLatin1StringView required;
};

constexpr std::array kKindNames{
    KindName{
        .kind = TurnItemKind::UserMessage,
        .name = QLatin1StringView("user_message"),
        .required = QLatin1StringView("text"),
    },
    KindName{
        .kind = TurnItemKind::Attachment,
        .name = QLatin1StringView("attachment"),
        .required = QLatin1StringView("label"),
    },
    KindName{
        .kind = TurnItemKind::AssistantText,
        .name = QLatin1StringView("assistant_text"),
        .required = QLatin1StringView("text"),
    },
    KindName{
        .kind = TurnItemKind::FunctionCall,
        .name = QLatin1StringView("function_call"),
        .required = QLatin1StringView("call_id or name"),
    },
    KindName{
        .kind = TurnItemKind::FunctionOutput,
        .name = QLatin1StringView("function_output"),
        .required = QLatin1StringView("call_id"),
    },
    KindName{
        .kind = TurnItemKind::Reasoning,
        .name = QLatin1StringView("reasoning"),
        .required = QLatin1StringView("vendor, model or reasoning item"),
    },
    // H7 (compaction): the summary record (ai_compaction_history.h).
    KindName{
        .kind = TurnItemKind::Compaction,
        .name = QLatin1StringView("compaction"),
        .required = QLatin1StringView("text"),
    },
};

const KindName* kindEntry(TurnItemKind kind) {
    for (const KindName& entry : kKindNames) {
        if (entry.kind == kind) {
            return &entry;
        }
    }
    return nullptr;
}

QString kindName(TurnItemKind kind) {
    const KindName* entry = kindEntry(kind);
    return entry == nullptr ? QString() : QString(entry->name);
}

std::optional<TurnItemKind> kindFromName(const QString& name) {
    for (const KindName& entry : kKindNames) {
        if (name == entry.name) {
            return entry.kind;
        }
    }
    return std::nullopt;
}

void putText(QJsonObject* object, const char* field, const QString& value) {
    if (!value.isEmpty()) {
        object->insert(QLatin1StringView(field), value);
    }
}

QString textOf(const QJsonObject& object, const char* field) {
    return object.value(QLatin1StringView(field)).toString();
}

bool isReasoningObject(const QJsonObject& object) {
    return object.value(QStringLiteral("type")).toString() == QLatin1String("reasoning");
}

bool hasCompleteCall(const TurnItem& item) {
    return !item.call_id.isEmpty() && !item.name.isEmpty();
}

bool hasCompleteReasoning(const TurnItem& item) {
    return !item.vendor_id.isEmpty() && !item.model_id.isEmpty() && isReasoningObject(item.opaque);
}

bool isComplete(const TurnItem& item) {
    switch (item.kind) {
    case TurnItemKind::UserMessage:
    case TurnItemKind::AssistantText:
    case TurnItemKind::Compaction:  // H7
        return !item.text.isEmpty();
    case TurnItemKind::Attachment:
        return !item.label.isEmpty();
    case TurnItemKind::FunctionCall:
        return hasCompleteCall(item);
    case TurnItemKind::FunctionOutput:
        return !item.call_id.isEmpty();
    case TurnItemKind::Reasoning:
        return hasCompleteReasoning(item);
    }
    return false;
}

/// What an item of its kind must carry; empty when it has it.
QString missingField(const TurnItem& item) {
    if (isComplete(item)) {
        return {};
    }
    const KindName* entry = kindEntry(item.kind);
    return entry == nullptr ? QStringLiteral("kind") : QString(entry->required);
}

/// The vendor's encrypted reasoning is ciphertext only it can read; redaction must not touch it,
/// or the vendor refuses the item when it comes back.
QJsonObject redactedOpaque(const QJsonObject& opaque) {
    QJsonObject redacted = redactSecretsInJson(opaque);
    const QJsonValue encrypted = opaque.value(QLatin1StringView(kEncryptedContentField));
    if (!encrypted.isUndefined()) {
        redacted.insert(QLatin1StringView(kEncryptedContentField), encrypted);
    }
    return redacted;
}

TurnItem redacted(TurnItem item) {
    item.text = redactSecrets(item.text);
    item.arguments_json = redactSecrets(item.arguments_json);
    item.output = redactSecrets(item.output);
    item.label = redactSecrets(item.label);
    item.path = redactSecrets(item.path);
    item.opaque = redactedOpaque(item.opaque);
    return item;
}

bool sameModel(const TurnItem& item, const QString& vendor_id, const QString& model_id) {
    return item.vendor_id.trimmed() == vendor_id.trimmed() &&
           item.model_id.trimmed() == model_id.trimmed();
}

/// Call ids whose output follows the call: only these calls (and their outputs) go back.
QSet<QString> answeredCallIds(const QVector<TurnItem>& items) {
    QSet<QString> called;
    QSet<QString> answered;
    for (const TurnItem& item : items) {
        if (item.kind == TurnItemKind::FunctionCall) {
            called.insert(item.call_id);
        } else if (item.kind == TurnItemKind::FunctionOutput && called.contains(item.call_id)) {
            answered.insert(item.call_id);
        }
    }
    return answered;
}

OpenAIHistoryItem historyText(OpenAIHistoryItem::Type type, const QString& text) {
    OpenAIHistoryItem history_item;
    history_item.type = type;
    history_item.text = text;
    return history_item;
}

/// A line naming the attachment, folded into the message it came with.
void appendAttachmentReference(QVector<OpenAIHistoryItem>* history, const TurnItem& item) {
    const QString line = QStringLiteral("[Attached earlier and not sent again: %1 %2]")
                             .arg(item.attachment_kind, item.label)
                             .simplified();
    if (!history->isEmpty() && history->last().type == OpenAIHistoryItem::Type::UserMessage) {
        history->last().text += QLatin1Char('\n') + line;
        return;
    }
    history->append(historyText(OpenAIHistoryItem::Type::UserMessage, line));
}

struct ReplayState {
    QSet<QString> answered;
    QSet<QString> open_calls;
    QString vendor_id;
    QString model_id;
};

void replayCall(QVector<OpenAIHistoryItem>* history, const TurnItem& item, ReplayState* state) {
    if (!state->answered.contains(item.call_id) || state->open_calls.contains(item.call_id)) {
        return;
    }
    state->open_calls.insert(item.call_id);
    OpenAIHistoryItem call;
    call.type = OpenAIHistoryItem::Type::FunctionCall;
    call.call_id = item.call_id;
    call.name = item.name;
    call.arguments_json = item.arguments_json;
    history->append(call);
}

void replayOutput(QVector<OpenAIHistoryItem>* history, const TurnItem& item, ReplayState* state) {
    if (!state->open_calls.remove(item.call_id)) {
        return;  // no call of ours before it, or that call was already answered
    }
    OpenAIHistoryItem output;
    output.type = OpenAIHistoryItem::Type::FunctionOutput;
    output.call_id = item.call_id;
    output.output = item.output;
    history->append(output);
}

void replayItem(QVector<OpenAIHistoryItem>* history, const TurnItem& item, ReplayState* state) {
    switch (item.kind) {
    case TurnItemKind::UserMessage:
        history->append(historyText(OpenAIHistoryItem::Type::UserMessage, item.text));
        return;
    case TurnItemKind::Attachment:
        appendAttachmentReference(history, item);
        return;
    case TurnItemKind::AssistantText:
        history->append(historyText(OpenAIHistoryItem::Type::AssistantMessage, item.text));
        return;
    case TurnItemKind::FunctionCall:
        replayCall(history, item, state);
        return;
    case TurnItemKind::FunctionOutput:
        replayOutput(history, item, state);
        return;
    case TurnItemKind::Reasoning:
        if (sameModel(item, state->vendor_id, state->model_id)) {
            OpenAIHistoryItem reasoning;
            reasoning.type = OpenAIHistoryItem::Type::Reasoning;
            reasoning.opaque = item.opaque;
            history->append(reasoning);
        }
        return;
    case TurnItemKind::Compaction:
        // H7: a plain replay never sends a summary record; aiCompactedTurnItems
        // (ai_compaction_history.h) turns the latest into the message that replaces what it stands
        // for.
        return;
    }
}

/// H7 (compaction): a compaction record's kept_from_turn as text. Anything else is refused, never
/// read as "nothing kept": a corrupt record would otherwise change what a replay sends.
std::expected<QString, QString> keptFromTurnOf(const QJsonObject& object,
                                               TurnItemKind kind,
                                               const QString& name) {
    const QJsonValue kept_from = object.value(QLatin1StringView(kKeptFromTurnField));
    if (kept_from.isUndefined()) {
        return QString();
    }
    if (!kept_from.isString()) {
        return std::unexpected(
            QStringLiteral("%1 turn item has a kept_from_turn that is not text").arg(name));
    }
    if (kind != TurnItemKind::Compaction) {
        return std::unexpected(
            QStringLiteral("%1 turn item has a kept_from_turn, which only a compaction carries")
                .arg(name));
    }
    return kept_from.toString();
}

}  // namespace

QJsonObject TurnItem::toJson() const {
    QJsonObject object;
    object.insert(QLatin1StringView(kKindField), kindName(kind));
    putText(&object, "text", text);
    putText(&object, "call_id", call_id);
    putText(&object, "name", name);
    putText(&object, "arguments", arguments_json);
    putText(&object, "output", output);
    putText(&object, "attachment_kind", attachment_kind);
    putText(&object, "label", label);
    putText(&object, "path", path);
    putText(&object, "vendor", vendor_id);
    putText(&object, "model", model_id);
    if (!opaque.isEmpty()) {
        object.insert(QStringLiteral("item"), opaque);
    }
    putText(&object, kTurnIdField, turn_id);
    putText(&object, kKeptFromTurnField, kept_from_turn_id);  // H7 (compaction)
    return object;
}

std::expected<TurnItem, QString> TurnItem::fromJson(const QJsonObject& object) {
    const QString name = textOf(object, kKindField);
    const std::optional<TurnItemKind> kind = kindFromName(name);
    if (!kind.has_value()) {
        return std::unexpected(QStringLiteral("unknown turn item kind \"%1\"").arg(name));
    }
    TurnItem item;
    item.kind = *kind;
    item.text = textOf(object, "text");
    item.call_id = textOf(object, "call_id");
    item.name = textOf(object, "name");
    item.arguments_json = textOf(object, "arguments");
    item.output = textOf(object, "output");
    item.attachment_kind = textOf(object, "attachment_kind");
    item.label = textOf(object, "label");
    item.path = textOf(object, "path");
    item.vendor_id = textOf(object, "vendor");
    item.model_id = textOf(object, "model");
    item.opaque = object.value(QStringLiteral("item")).toObject();
    const QJsonValue turn_id = object.value(QLatin1StringView(kTurnIdField));
    if (!turn_id.isUndefined() && !turn_id.isString()) {
        return std::unexpected(
            QStringLiteral("%1 turn item has a turn_id that is not text").arg(name));
    }
    item.turn_id = turn_id.toString();
    // H7 (compaction): kept_from_turn belongs to a compaction record only, and only as text.
    const std::expected<QString, QString> kept_from = keptFromTurnOf(object, item.kind, name);
    if (!kept_from) {
        return std::unexpected(kept_from.error());
    }
    item.kept_from_turn_id = *kept_from;
    const QString missing = missingField(item);
    if (!missing.isEmpty()) {
        return std::unexpected(QStringLiteral("%1 turn item has no %2").arg(name, missing));
    }
    return item;
}

TurnHistoryStore::TurnHistoryStore(std::shared_ptr<ConversationStore> store)
    : m_store(std::move(store)) {}

bool TurnHistoryStore::append(const QVector<TurnItem>& items, QString* error_message) const {
    if (!m_store) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No conversation store for the turn history");
        }
        return false;
    }
    QVector<QJsonObject> records;
    records.reserve(items.size());
    for (const TurnItem& item : items) {
        records.append(redacted(item).toJson());
    }
    return m_store->appendTurnRecords(records, error_message);
}

std::optional<QVector<TurnItem>> TurnHistoryStore::load(const QString& session_id,
                                                        QString* error_message) const {
    if (!m_store) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No conversation store for the turn history");
        }
        return std::nullopt;
    }
    const std::optional<QVector<QJsonObject>> records = m_store->loadTurnRecords(session_id,
                                                                                 error_message);
    if (!records.has_value()) {
        return std::nullopt;
    }
    QVector<TurnItem> items;
    items.reserve(records->size());
    for (qsizetype index = 0; index < records->size(); ++index) {
        std::expected<TurnItem, QString> item = TurnItem::fromJson(records->at(index));
        if (!item) {
            if (error_message != nullptr) {
                *error_message =
                    QStringLiteral("Turn history line %1: %2").arg(index + 1).arg(item.error());
            }
            return std::nullopt;
        }
        items.append(std::move(*item));
    }
    return items;
}

QVector<TurnItem> TurnHistoryStore::userTurn(const QString& message,
                                             const QVector<TurnItem>& attachments) {
    QVector<TurnItem> items;
    TurnItem user;
    user.kind = TurnItemKind::UserMessage;
    user.text = message;
    items.append(user);
    for (TurnItem attachment : attachments) {
        attachment.kind = TurnItemKind::Attachment;
        items.append(std::move(attachment));
    }
    return items;
}

QVector<TurnItem> TurnHistoryStore::responseTurn(const OpenAIResponseResult& result,
                                                 const QString& vendor_id,
                                                 const QString& model_id) {
    QVector<TurnItem> items;
    const auto tagged = [&vendor_id, &model_id](TurnItemKind kind) {
        TurnItem item;
        item.kind = kind;
        item.vendor_id = vendor_id.trimmed();
        item.model_id = model_id.trimmed();
        return item;
    };
    for (const QJsonObject& reasoning : result.reasoning_items) {
        TurnItem item = tagged(TurnItemKind::Reasoning);
        item.opaque = reasoning;
        items.append(item);
    }
    if (!result.output_text.trimmed().isEmpty()) {
        TurnItem item = tagged(TurnItemKind::AssistantText);
        item.text = result.output_text;
        items.append(item);
    }
    for (const OpenAIFunctionCall& call : result.function_calls) {
        TurnItem item = tagged(TurnItemKind::FunctionCall);
        item.call_id = call.call_id;
        item.name = call.name;
        item.arguments_json = call.arguments_json;
        items.append(item);
    }
    return items;
}

QVector<TurnItem> TurnHistoryStore::functionOutputs(const QVector<OpenAIFunctionOutput>& outputs) {
    QVector<TurnItem> items;
    items.reserve(outputs.size());
    for (const OpenAIFunctionOutput& output : outputs) {
        TurnItem item;
        item.kind = TurnItemKind::FunctionOutput;
        item.call_id = output.call_id;
        item.output = output.output;
        items.append(item);
    }
    return items;
}

QVector<OpenAIHistoryItem> TurnHistoryStore::replay(const QVector<TurnItem>& items,
                                                    const QString& vendor_id,
                                                    const QString& model_id) {
    ReplayState state{
        .answered = answeredCallIds(items),
        .open_calls = {},
        .vendor_id = vendor_id,
        .model_id = model_id,
    };
    QVector<OpenAIHistoryItem> history;
    for (const TurnItem& item : items) {
        replayItem(&history, item, &state);
    }
    return history;
}

}  // namespace sak::ai
