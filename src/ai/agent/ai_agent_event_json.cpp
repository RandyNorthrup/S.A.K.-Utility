// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_agent_event_json.h"

#include "sak/ai/ai_harness_constants.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace sak::ai {

namespace {

using Failure = AiAgentEventDecodeFailure;
using Error = AiAgentEventDecodeError;

/// JSON numbers are doubles: a count is accepted only when it is a whole number a double holds
/// exactly (|x| <= 2^53 - 1), so no value is rounded on its way in.
constexpr double kMaxSafeInteger = 9007199254740991.0;

constexpr QLatin1StringView kTypeKey{"type"};

/// The protocol's kinds the core single-session harness leaves out, with the reasons in
/// ai_agent_event.h. Refused as known-but-excluded, so a protocol change is told apart from noise.
constexpr std::array<QLatin1StringView, 9> kExcludedTypes{
    QLatin1StringView("schedulesChanged"),
    QLatin1StringView("goalChanged"),
    QLatin1StringView("approvalCaution"),
    QLatin1StringView("elicitationRequested"),
    QLatin1StringView("elicitationSettled"),
    QLatin1StringView("approvalUpdated"),
    QLatin1StringView("effortChanged"),
    QLatin1StringView("approvalModeChanged"),
    QLatin1StringView("viewGap"),
};

/// The reference protocol's paid-feature vocabulary (item.paid).
constexpr std::array<QLatin1StringView, 13> kPaidFeatures{
    QLatin1StringView("autoCompaction"),
    QLatin1StringView("webSearch"),
    QLatin1StringView("imageGeneration"),
    QLatin1StringView("voice"),
    QLatin1StringView("subagents"),
    QLatin1StringView("scheduledPrompts"),
    QLatin1StringView("autoReviewer"),
    QLatin1StringView("bestOfN"),
    QLatin1StringView("teamWorkers"),
    QLatin1StringView("tab"),
    QLatin1StringView("hookModels"),
    QLatin1StringView("judge"),
    QLatin1StringView("legalExplanation"),
};

template <std::size_t Count>
[[nodiscard]] bool isListed(const std::array<QLatin1StringView, Count>& names,
                            const QString& value) {
    return std::ranges::any_of(names, [&value](QLatin1StringView name) { return value == name; });
}

[[nodiscard]] bool isSafeInteger(double number) {
    return std::isfinite(number) && std::trunc(number) == number &&
           std::fabs(number) <= kMaxSafeInteger;
}

[[nodiscard]] Failure failureAt(Error code, const QString& path) {
    QString message = aiAgentEventDecodeErrorText(code);
    if (!path.isEmpty()) {
        message += QStringLiteral(": ") + path;
    }
    return Failure{.code = code, .path = path, .message = message};
}

[[nodiscard]] bool isKnownPressure(const QString& pressure) {
    return pressure == QLatin1StringView("low") || pressure == QLatin1StringView("medium") ||
           pressure == QLatin1StringView("high");
}

// ======================================================================
// FieldReader: one strict object, every key read through it
// ======================================================================

/// Reads one JSON object field by field. The first failure anywhere in the event is kept in the
/// shared sink and every later read returns a default, so the decoders stay straight-line code.
/// finish() refuses any key no read asked for: that is what makes every object strict.
class FieldReader {
public:
    FieldReader(QJsonObject object, QString path, std::optional<Failure>* sink)
        : m_object(std::move(object)), m_path(std::move(path)), m_sink(sink) {}

    [[nodiscard]] bool failed() const { return m_sink->has_value(); }

    void fail(Error code, const QString& path) {
        if (!failed()) {
            *m_sink = failureAt(code, path);
        }
    }

    /// Records an InvalidValue failure at @p key when @p refused holds.
    void refuseIf(bool refused, QLatin1StringView key) {
        if (refused) {
            fail(Error::InvalidValue, pathOf(key));
        }
    }

    [[nodiscard]] QString pathOf(QLatin1StringView key) const {
        return m_path.isEmpty() ? QString(key) : m_path + QLatin1Char('.') + key;
    }

    /// Marks @p key read without reading it (the event discriminator).
    void markRead(QLatin1StringView key) { m_read.append(QString(key)); }

    QString string(QLatin1StringView key) {
        return take(key, QJsonValue::String, true).value_or(QJsonValue()).toString();
    }
    std::optional<QString> optString(QLatin1StringView key) {
        const auto value = take(key, QJsonValue::String, false);
        return value.has_value() ? std::optional<QString>(value->toString()) : std::nullopt;
    }
    qint64 integer(QLatin1StringView key) { return integerValue(key, true).value_or(0); }
    std::optional<qint64> optInteger(QLatin1StringView key) { return integerValue(key, false); }
    bool boolean(QLatin1StringView key) {
        return take(key, QJsonValue::Bool, true).value_or(QJsonValue(false)).toBool();
    }
    std::optional<bool> optBoolean(QLatin1StringView key) {
        const auto value = take(key, QJsonValue::Bool, false);
        return value.has_value() ? std::optional<bool>(value->toBool()) : std::nullopt;
    }
    QStringList strings(QLatin1StringView key) {
        return stringsValue(key, true).value_or(QStringList());
    }
    std::optional<QStringList> optStrings(QLatin1StringView key) {
        return stringsValue(key, false);
    }

    template <class T, class Decode>
    T object(QLatin1StringView key, Decode decode) {
        return objectValue<T>(key, true, decode).value_or(T{});
    }
    template <class T, class Decode>
    std::optional<T> optObject(QLatin1StringView key, Decode decode) {
        return objectValue<T>(key, false, decode);
    }
    template <class T, class Decode>
    QList<T> list(QLatin1StringView key, Decode decode) {
        return listValue<T>(key, true, decode).value_or(QList<T>());
    }
    template <class T, class Decode>
    std::optional<QList<T>> optList(QLatin1StringView key, Decode decode) {
        return listValue<T>(key, false, decode);
    }

    /// An array of objects kept as they came (a workflow's children): only the element type is
    /// checked here; the run's own fields are validated where they are read.
    std::optional<QJsonArray> optObjectArray(QLatin1StringView key) {
        const auto value = take(key, QJsonValue::Array, false);
        if (!value.has_value()) {
            return std::nullopt;
        }
        std::optional<QJsonArray> array(value->toArray());
        for (qsizetype index = 0; index < array->size(); ++index) {
            if (!array->at(index).isObject()) {
                fail(Error::WrongFieldType, elementPath(key, index));
                array.reset();
                break;
            }
        }
        return array;
    }

    /// Refuses the first key no read asked for. True when the whole object decoded.
    bool finish() {
        if (failed()) {
            return false;
        }
        const QStringList keys = m_object.keys();
        const auto unread = std::ranges::find_if(keys, [this](const QString& key) {
            return !m_read.contains(key);
        });
        if (unread == keys.end()) {
            return true;
        }
        fail(Error::ExtraField, m_path.isEmpty() ? *unread : m_path + QLatin1Char('.') + *unread);
        return false;
    }

private:
    [[nodiscard]] QString elementPath(QLatin1StringView key, qsizetype index) const {
        return QStringLiteral("%1[%2]").arg(pathOf(key)).arg(index);
    }

    /// The value at @p key when present with @p type; a failure (missing or wrong type) otherwise.
    std::optional<QJsonValue> take(QLatin1StringView key, QJsonValue::Type type, bool required) {
        m_read.append(QString(key));
        const auto found = m_object.constFind(key);
        if (found == m_object.constEnd()) {
            if (required) {
                fail(Error::MissingField, pathOf(key));
            }
            return std::nullopt;
        }
        if (found.value().type() != type) {
            fail(Error::WrongFieldType, pathOf(key));
            return std::nullopt;
        }
        return found.value();
    }

    std::optional<qint64> integerValue(QLatin1StringView key, bool required) {
        const auto value = take(key, QJsonValue::Double, required);
        if (!value.has_value()) {
            return std::nullopt;
        }
        const double number = value->toDouble();
        if (!isSafeInteger(number)) {
            fail(Error::InvalidValue, pathOf(key));
            return std::nullopt;
        }
        return static_cast<qint64>(number);
    }

    std::optional<QStringList> stringsValue(QLatin1StringView key, bool required) {
        const auto value = take(key, QJsonValue::Array, required);
        if (!value.has_value()) {
            return std::nullopt;
        }
        QStringList result;
        const QJsonArray array = value->toArray();
        for (qsizetype index = 0; index < array.size(); ++index) {
            if (!array.at(index).isString()) {
                fail(Error::WrongFieldType, elementPath(key, index));
                return std::nullopt;
            }
            result.append(array.at(index).toString());
        }
        return result;
    }

    template <class T, class Decode>
    std::optional<T> objectValue(QLatin1StringView key, bool required, Decode decode) {
        const auto value = take(key, QJsonValue::Object, required);
        if (!value.has_value()) {
            return std::nullopt;
        }
        FieldReader child(value->toObject(), pathOf(key), m_sink);
        std::optional<T> result(decode(child));
        if (!child.finish()) {
            result.reset();
        }
        return result;
    }

    template <class T, class Decode>
    std::optional<QList<T>> listValue(QLatin1StringView key, bool required, Decode decode) {
        const auto value = take(key, QJsonValue::Array, required);
        if (!value.has_value()) {
            return std::nullopt;
        }
        QList<T> result;
        const QJsonArray array = value->toArray();
        for (qsizetype index = 0; index < array.size(); ++index) {
            if (!array.at(index).isObject()) {
                fail(Error::WrongFieldType, elementPath(key, index));
                return std::nullopt;
            }
            FieldReader child(array.at(index).toObject(), elementPath(key, index), m_sink);
            T element = decode(child);
            if (!child.finish()) {
                return std::nullopt;
            }
            result.append(std::move(element));
        }
        return result;
    }

    QJsonObject m_object;
    QString m_path;
    std::optional<Failure>* m_sink;
    QStringList m_read;
};

// ======================================================================
// Nested shapes: decode
// ======================================================================

AiTokenUsage readTokenUsage(FieldReader& reader) {
    AiTokenUsage usage;
    usage.input_tokens = reader.integer(QLatin1StringView("inputTokens"));
    usage.output_tokens = reader.integer(QLatin1StringView("outputTokens"));
    usage.cached_tokens = reader.integer(QLatin1StringView("cachedTokens"));
    usage.reasoning_tokens = reader.integer(QLatin1StringView("reasoningTokens"));
    return usage;
}

AiOutputRef readOutputRef(FieldReader& reader) {
    AiOutputRef ref;
    ref.id = reader.string(QLatin1StringView("id"));
    ref.byte_len = reader.integer(QLatin1StringView("byteLen"));
    return ref;
}

AiMessageAttachment readAttachment(FieldReader& reader) {
    AiMessageAttachment attachment;
    attachment.type = reader.string(QLatin1StringView("type"));
    attachment.media_type = reader.string(QLatin1StringView("mediaType"));
    attachment.width = reader.optInteger(QLatin1StringView("width"));
    attachment.height = reader.optInteger(QLatin1StringView("height"));
    attachment.name = reader.optString(QLatin1StringView("name"));
    attachment.size_bytes = reader.optInteger(QLatin1StringView("sizeBytes"));
    attachment.page_count = reader.optInteger(QLatin1StringView("pageCount"));
    return attachment;
}

AiCitation readCitation(FieldReader& reader) {
    AiCitation citation;
    citation.url = reader.string(QLatin1StringView("url"));
    citation.title = reader.optString(QLatin1StringView("title"));
    return citation;
}

AiSubagentItemResult readSubagentResult(FieldReader& reader) {
    AiSubagentItemResult result;
    result.summary = reader.string(QLatin1StringView("summary"));
    result.text = reader.optString(QLatin1StringView("text"));
    result.error_kind = reader.optString(QLatin1StringView("errorKind"));
    return result;
}

AiToolArgumentPreview readArgumentPreview(FieldReader& reader) {
    AiToolArgumentPreview preview;
    preview.text = reader.string(QLatin1StringView("text"));
    preview.truncated = reader.boolean(QLatin1StringView("truncated"));
    preview.bytes = reader.optInteger(QLatin1StringView("bytes"));
    preview.frozen = reader.optBoolean(QLatin1StringView("frozen"));
    reader.refuseIf(preview.text.size() > kAiToolArgumentPreviewMaxChars,
                    QLatin1StringView("text"));
    reader.refuseIf(preview.bytes.value_or(0) < 0, QLatin1StringView("bytes"));
    return preview;
}

AiApprovalChoice readChoice(FieldReader& reader) {
    AiApprovalChoice choice;
    choice.choice_id = reader.string(QLatin1StringView("choiceId"));
    choice.label = reader.string(QLatin1StringView("label"));
    choice.decision = reader.string(QLatin1StringView("decision"));
    choice.scope = reader.string(QLatin1StringView("scope"));
    choice.accepts_feedback = reader.optBoolean(QLatin1StringView("acceptsFeedback"));
    choice.rule_preview = reader.optString(QLatin1StringView("rulePreview"));
    return choice;
}

AiRequirementRef readRequirement(FieldReader& reader) {
    AiRequirementRef ref;
    ref.approval_id = reader.string(QLatin1StringView("approvalId"));
    ref.source_index = reader.integer(QLatin1StringView("sourceIndex"));
    return ref;
}

AiApprovalSubject readSubject(FieldReader& reader) {
    AiApprovalSubject subject;
    subject.kind = reader.string(QLatin1StringView("kind"));
    subject.command = reader.optString(QLatin1StringView("command"));
    subject.path = reader.optString(QLatin1StringView("path"));
    subject.access = reader.optString(QLatin1StringView("access"));
    subject.host = reader.optString(QLatin1StringView("host"));
    subject.target = reader.optString(QLatin1StringView("target"));
    subject.tool_name = reader.optString(QLatin1StringView("toolName"));
    return subject;
}

AiQuestionOption readQuestionOption(FieldReader& reader) {
    AiQuestionOption option;
    option.label = reader.string(QLatin1StringView("label"));
    option.description = reader.optString(QLatin1StringView("description"));
    return option;
}

AiQuestionSelection readSelection(FieldReader& reader) {
    AiQuestionSelection selection;
    selection.mode = reader.string(QLatin1StringView("mode"));
    selection.min_selections = reader.optInteger(QLatin1StringView("minSelections"));
    selection.max_selections = reader.optInteger(QLatin1StringView("maxSelections"));
    return selection;
}

AiQuestion readQuestion(FieldReader& reader) {
    AiQuestion question;
    question.id = reader.string(QLatin1StringView("id"));
    question.header = reader.string(QLatin1StringView("header"));
    question.question = reader.string(QLatin1StringView("question"));
    question.selection = reader.object<AiQuestionSelection>(QLatin1StringView("selection"),
                                                            readSelection);
    question.options = reader.list<AiQuestionOption>(QLatin1StringView("options"),
                                                     readQuestionOption);
    return question;
}

AiQuestionAnswer readAnswer(FieldReader& reader) {
    AiQuestionAnswer answer;
    answer.question_id = reader.string(QLatin1StringView("questionId"));
    answer.selected_label = reader.optString(QLatin1StringView("selectedLabel"));
    answer.selected_labels = reader.optStrings(QLatin1StringView("selectedLabels"));
    answer.free_text = reader.optString(QLatin1StringView("freeText"));
    return answer;
}

AiTodoItem readTodo(FieldReader& reader) {
    AiTodoItem todo;
    todo.text = reader.string(QLatin1StringView("text"));
    todo.status = reader.string(QLatin1StringView("status"));
    todo.active_form = reader.optString(QLatin1StringView("activeForm"));
    return todo;
}

// ======================================================================
// The item snapshot: decode
// ======================================================================

void readItemCommon(FieldReader& reader, AiTranscriptItem& item) {
    item.item_id = reader.string(QLatin1StringView("itemId"));
    item.kind = reader.string(QLatin1StringView("kind"));
    item.status = reader.string(QLatin1StringView("status"));
    item.turn_id = reader.optString(QLatin1StringView("turnId"));
    item.text = reader.optString(QLatin1StringView("text"));
    item.display_text = reader.optString(QLatin1StringView("displayText"));
    item.summary = reader.optStrings(QLatin1StringView("summary"));
    item.fallback_text = reader.optString(QLatin1StringView("fallbackText"));
    item.attachments = reader.optList<AiMessageAttachment>(QLatin1StringView("attachments"),
                                                           readAttachment);
    item.usage = reader.optObject<AiTokenUsage>(QLatin1StringView("usage"), readTokenUsage);
    item.paid = reader.optString(QLatin1StringView("paid"));
    item.citations = reader.optList<AiCitation>(QLatin1StringView("citations"), readCitation);
    item.cost_usd = reader.optString(QLatin1StringView("costUsd"));
    item.recorded_at = reader.optString(QLatin1StringView("recordedAt"));
    item.duration_ms = reader.optInteger(QLatin1StringView("durationMs"));
}

void readItemTool(FieldReader& reader, AiTranscriptItem& item) {
    item.tool = reader.optString(QLatin1StringView("tool"));
    item.args = reader.optString(QLatin1StringView("args"));
    item.visible_output = reader.optString(QLatin1StringView("visibleOutput"));
    item.failure_reason = reader.optString(QLatin1StringView("failureReason"));
    item.output_ref = reader.optObject<AiOutputRef>(QLatin1StringView("outputRef"), readOutputRef);
    item.background = reader.optBoolean(QLatin1StringView("background"));
    item.background_initiator = reader.optString(QLatin1StringView("backgroundInitiator"));
    item.exit_code = reader.optInteger(QLatin1StringView("exitCode"));
    item.argument_preview = reader.optObject<AiToolArgumentPreview>(
        QLatin1StringView("argumentPreview"), readArgumentPreview);
}

void readItemSubagent(FieldReader& reader, AiTranscriptItem& item) {
    item.objective = reader.optString(QLatin1StringView("objective"));
    item.subagent_id = reader.optString(QLatin1StringView("subagentId"));
    item.child_session_id = reader.optString(QLatin1StringView("childSessionId"));
    item.depth = reader.optInteger(QLatin1StringView("depth"));
    item.control_status = reader.optString(QLatin1StringView("controlStatus"));
    item.result = reader.optObject<AiSubagentItemResult>(QLatin1StringView("result"),
                                                         readSubagentResult);
}

void readItemWorkflow(FieldReader& reader, AiTranscriptItem& item) {
    item.workflow_run_id = reader.optString(QLatin1StringView("workflowRunId"));
    item.entry_id = reader.optString(QLatin1StringView("entryId"));
    item.script_id = reader.optString(QLatin1StringView("scriptId"));
    item.trigger_source = reader.optString(QLatin1StringView("triggerSource"));
    item.children = reader.optObjectArray(QLatin1StringView("children"));
    item.message = reader.optString(QLatin1StringView("message"));
}

/// The vocabulary checks the reference leaves open but S.A.K. owns both ends of: a wire kind, a
/// known status, a canonical dollar amount, a non-empty id.
void validateItem(FieldReader& reader, const AiTranscriptItem& item) {
    if (reader.failed()) {
        return;
    }
    reader.refuseIf(item.item_id.isEmpty(), QLatin1StringView("itemId"));
    reader.refuseIf(!aiIsWireItemKind(item.kind), QLatin1StringView("kind"));
    reader.refuseIf(!aiIsKnownItemStatus(item.status), QLatin1StringView("status"));
    reader.refuseIf(item.cost_usd.has_value() && !aiIsCanonicalUsdAmount(*item.cost_usd),
                    QLatin1StringView("costUsd"));
    reader.refuseIf(item.paid.has_value() && !isListed(kPaidFeatures, *item.paid),
                    QLatin1StringView("paid"));
}

void readItemInto(FieldReader& reader, AiTranscriptItem& item) {
    readItemCommon(reader, item);
    readItemTool(reader, item);
    readItemSubagent(reader, item);
    readItemWorkflow(reader, item);
    validateItem(reader, item);
}

AiTranscriptItem readItem(FieldReader& reader) {
    AiTranscriptItem item;
    readItemInto(reader, item);
    return item;
}

// ======================================================================
// The events: decode
// ======================================================================

void read(FieldReader& reader, AiTurnStartedEvent& event) {
    event.turn_id = reader.string(QLatin1StringView("turnId"));
}

void read(FieldReader& reader, AiUserMessageTurnChangedEvent& event) {
    event.user_message_id = reader.string(QLatin1StringView("userMessageId"));
    event.turn_id = reader.string(QLatin1StringView("turnId"));
}

void read(FieldReader& reader, AiItemStartedEvent& event) {
    event.item = reader.object<AiTranscriptItem>(QLatin1StringView("item"), readItem);
}

AiTranscriptItem readPreviewItem(FieldReader& reader) {
    AiTranscriptItem item;
    readItemInto(reader, item);
    // The reference narrows this item: kind is the literal toolCall, args the literal empty
    // string (required), and the argument preview is required.
    if (!reader.failed() && !item.args.has_value()) {
        reader.fail(Error::MissingField, reader.pathOf(QLatin1StringView("args")));
    }
    if (!reader.failed() && !item.argument_preview.has_value()) {
        reader.fail(Error::MissingField, reader.pathOf(QLatin1StringView("argumentPreview")));
    }
    reader.refuseIf(item.kind != kAiItemKindToolCall, QLatin1StringView("kind"));
    reader.refuseIf(!item.args.value_or(QString()).isEmpty(), QLatin1StringView("args"));
    return item;
}

void read(FieldReader& reader, AiToolArgumentPreviewEvent& event) {
    event.item = reader.object<AiTranscriptItem>(QLatin1StringView("item"), readPreviewItem);
}

void read(FieldReader& reader, AiTextDeltaEvent& event) {
    event.item_id = reader.string(QLatin1StringView("itemId"));
    event.field = reader.string(QLatin1StringView("field"));
    event.delta = reader.string(QLatin1StringView("delta"));
}

void read(FieldReader& reader, AiItemUpdatedEvent& event) {
    event.item = reader.object<AiTranscriptItem>(QLatin1StringView("item"), readItem);
}

void read(FieldReader& reader, AiItemCompletedEvent& event) {
    event.item = reader.object<AiTranscriptItem>(QLatin1StringView("item"), readItem);
}

void read(FieldReader& reader, AiTurnCompletedEvent& event) {
    event.turn_id = reader.string(QLatin1StringView("turnId"));
    event.terminal = reader.string(QLatin1StringView("terminal"));
    event.reason = reader.optString(QLatin1StringView("reason"));
    event.error_kind = reader.optString(QLatin1StringView("errorKind"));
    event.duration_ms = reader.optInteger(QLatin1StringView("durationMs"));
    reader.refuseIf(!reader.failed() && !aiIsKnownTurnTerminal(event.terminal),
                    QLatin1StringView("terminal"));
}

void read(FieldReader& reader, AiTurnRetryEvent& event) {
    event.turn_id = reader.string(QLatin1StringView("turnId"));
    event.attempt = reader.integer(QLatin1StringView("attempt"));
    event.max_attempts = reader.integer(QLatin1StringView("maxAttempts"));
    event.retry_delay_ms = reader.integer(QLatin1StringView("retryDelayMs"));
    event.reason = reader.string(QLatin1StringView("reason"));
}

void read(FieldReader& reader, AiTokenUsageEvent& event) {
    event.input_tokens = reader.integer(QLatin1StringView("inputTokens"));
    event.output_tokens = reader.integer(QLatin1StringView("outputTokens"));
    event.cached_tokens = reader.optInteger(QLatin1StringView("cachedTokens"));
    event.reasoning_tokens = reader.optInteger(QLatin1StringView("reasoningTokens"));
    event.model_id = reader.optString(QLatin1StringView("modelId"));
    event.packed_tokens_avoided = reader.optInteger(QLatin1StringView("packedTokensAvoided"));
}

void read(FieldReader& reader, AiContextUsageEvent& event) {
    event.used_tokens = reader.integer(QLatin1StringView("usedTokens"));
    event.window_tokens = reader.optInteger(QLatin1StringView("windowTokens"));
    event.pressure = reader.string(QLatin1StringView("pressure"));
    reader.refuseIf(!reader.failed() && !isKnownPressure(event.pressure),
                    QLatin1StringView("pressure"));
}

void read(FieldReader& reader, AiModelChangedEvent& event) {
    event.model_id = reader.string(QLatin1StringView("modelId"));
}

void read(FieldReader& reader, AiSessionStatusEvent& event) {
    event.status = reader.string(QLatin1StringView("status"));
}

void read(FieldReader& reader, AiSessionNamedEvent& event) {
    event.name = reader.string(QLatin1StringView("name"));
}

void read(FieldReader& /*reader*/, AiSkillsChangedEvent& /*event*/) {}

void read(FieldReader& reader, AiApprovalRequestedEvent& event) {
    event.approval_id = reader.string(QLatin1StringView("approvalId"));
    event.item_id = reader.string(QLatin1StringView("itemId"));
    event.tool_name = reader.string(QLatin1StringView("toolName"));
    event.raw_args = reader.string(QLatin1StringView("rawArgs"));
    event.requirement_id = reader.object<AiRequirementRef>(QLatin1StringView("requirementId"),
                                                           readRequirement);
    event.subject = reader.object<AiApprovalSubject>(QLatin1StringView("subject"), readSubject);
    event.available_choices = reader.list<AiApprovalChoice>(QLatin1StringView("availableChoices"),
                                                            readChoice);
    event.is_judge_escalated = reader.boolean(QLatin1StringView("isJudgeEscalated"));
    event.is_protected_write = reader.boolean(QLatin1StringView("isProtectedWrite"));
    event.note = reader.optString(QLatin1StringView("note"));
    event.is_replayed = reader.optBoolean(QLatin1StringView("isReplayed"));
    event.turn_id = reader.optString(QLatin1StringView("turnId"));
}

void read(FieldReader& reader, AiApprovalResolvedEvent& event) {
    event.approval_id = reader.string(QLatin1StringView("approvalId"));
    event.item_id = reader.string(QLatin1StringView("itemId"));
    event.decision = reader.string(QLatin1StringView("decision"));
    event.resolved_by = reader.string(QLatin1StringView("resolvedBy"));
    event.reason = reader.optString(QLatin1StringView("reason"));
}

void read(FieldReader& reader, AiQuestionRequestedEvent& event) {
    event.user_input_id = reader.string(QLatin1StringView("userInputId"));
    event.item_id = reader.string(QLatin1StringView("itemId"));
    event.questions = reader.list<AiQuestion>(QLatin1StringView("questions"), readQuestion);
    event.is_replayed = reader.optBoolean(QLatin1StringView("isReplayed"));
}

void read(FieldReader& reader, AiQuestionSettledEvent& event) {
    event.user_input_id = reader.string(QLatin1StringView("userInputId"));
    event.outcome = reader.string(QLatin1StringView("outcome"));
    event.answers = reader.list<AiQuestionAnswer>(QLatin1StringView("answers"), readAnswer);
    event.clarification = reader.optString(QLatin1StringView("clarification"));
}

void read(FieldReader& reader, AiTodoChangedEvent& event) {
    event.items = reader.list<AiTodoItem>(QLatin1StringView("items"), readTodo);
}

void read(FieldReader& reader, AiTurnWithdrawnEvent& event) {
    event.turn_id = reader.string(QLatin1StringView("turnId"));
    event.reason = reader.string(QLatin1StringView("reason"));
}

void read(FieldReader& reader, AiMessageAdmittedEvent& event) {
    event.user_message_id = reader.string(QLatin1StringView("userMessageId"));
    // The reference requires at least one character here.
    reader.refuseIf(!reader.failed() && event.user_message_id.isEmpty(),
                    QLatin1StringView("userMessageId"));
}

void read(FieldReader& reader, AiBackendNoticeEvent& event) {
    event.level = reader.string(QLatin1StringView("level"));
    event.text = reader.string(QLatin1StringView("text"));
    reader.refuseIf(!reader.failed() && !aiIsKnownNoticeLevel(event.level),
                    QLatin1StringView("level"));
}

template <class Event>
AiAgentEvent decodeAs(FieldReader& reader) {
    Event event;
    read(reader, event);
    return event;
}

using EventDecoder = AiAgentEvent (*)(FieldReader&);

struct DecoderEntry {
    QLatin1StringView type;
    EventDecoder decode{nullptr};
};

template <class Event>
constexpr DecoderEntry entryFor() {
    return DecoderEntry{.type = Event::kType, .decode = &decodeAs<Event>};
}

constexpr std::array<DecoderEntry, std::variant_size_v<AiAgentEvent>> kDecoders{
    entryFor<AiTurnStartedEvent>(),      entryFor<AiUserMessageTurnChangedEvent>(),
    entryFor<AiItemStartedEvent>(),      entryFor<AiToolArgumentPreviewEvent>(),
    entryFor<AiTextDeltaEvent>(),        entryFor<AiItemUpdatedEvent>(),
    entryFor<AiItemCompletedEvent>(),    entryFor<AiTurnCompletedEvent>(),
    entryFor<AiTurnRetryEvent>(),        entryFor<AiTokenUsageEvent>(),
    entryFor<AiContextUsageEvent>(),     entryFor<AiModelChangedEvent>(),
    entryFor<AiSessionStatusEvent>(),    entryFor<AiSessionNamedEvent>(),
    entryFor<AiSkillsChangedEvent>(),    entryFor<AiApprovalRequestedEvent>(),
    entryFor<AiApprovalResolvedEvent>(), entryFor<AiQuestionRequestedEvent>(),
    entryFor<AiQuestionSettledEvent>(),  entryFor<AiTodoChangedEvent>(),
    entryFor<AiTurnWithdrawnEvent>(),    entryFor<AiMessageAdmittedEvent>(),
    entryFor<AiBackendNoticeEvent>(),
};

const DecoderEntry* decoderFor(const QString& type) {
    for (const DecoderEntry& entry : kDecoders) {
        if (type == entry.type) {
            return &entry;
        }
    }
    return nullptr;
}

// ======================================================================
// Encode
// ======================================================================

QJsonValue toJson(const QString& value) {
    return value;
}
QJsonValue toJson(qint64 value) {
    return {value};
}
QJsonValue toJson(bool value) {
    return value;
}
QJsonValue toJson(const QStringList& value) {
    return QJsonArray::fromStringList(value);
}
QJsonValue toJson(const QJsonArray& value) {
    return value;
}
QJsonValue toJson(const AiTokenUsage& usage);
QJsonValue toJson(const AiOutputRef& ref);
QJsonValue toJson(const AiMessageAttachment& attachment);
QJsonValue toJson(const AiCitation& citation);
QJsonValue toJson(const AiSubagentItemResult& result);
QJsonValue toJson(const AiToolArgumentPreview& preview);
QJsonValue toJson(const AiApprovalChoice& choice);
QJsonValue toJson(const AiRequirementRef& ref);
QJsonValue toJson(const AiApprovalSubject& subject);
QJsonValue toJson(const AiQuestionOption& option);
QJsonValue toJson(const AiQuestionSelection& selection);
QJsonValue toJson(const AiQuestion& question);
QJsonValue toJson(const AiQuestionAnswer& answer);
QJsonValue toJson(const AiTodoItem& todo);
QJsonValue toJson(const AiTranscriptItem& item);

template <class T>
QJsonValue toJson(const QList<T>& values) {
    QJsonArray array;
    for (const T& value : values) {
        array.append(toJson(value));
    }
    return array;
}

template <class T>
void put(QJsonObject& object, QLatin1StringView key, const T& value) {
    object.insert(key, toJson(value));
}

template <class T>
void put(QJsonObject& object, QLatin1StringView key, const std::optional<T>& value) {
    if (value.has_value()) {
        object.insert(key, toJson(*value));
    }
}

QJsonValue toJson(const AiTokenUsage& usage) {
    QJsonObject object;
    put(object, QLatin1StringView("inputTokens"), usage.input_tokens);
    put(object, QLatin1StringView("outputTokens"), usage.output_tokens);
    put(object, QLatin1StringView("cachedTokens"), usage.cached_tokens);
    put(object, QLatin1StringView("reasoningTokens"), usage.reasoning_tokens);
    return object;
}

QJsonValue toJson(const AiOutputRef& ref) {
    QJsonObject object;
    put(object, QLatin1StringView("id"), ref.id);
    put(object, QLatin1StringView("byteLen"), ref.byte_len);
    return object;
}

QJsonValue toJson(const AiMessageAttachment& attachment) {
    QJsonObject object;
    put(object, QLatin1StringView("type"), attachment.type);
    put(object, QLatin1StringView("mediaType"), attachment.media_type);
    put(object, QLatin1StringView("width"), attachment.width);
    put(object, QLatin1StringView("height"), attachment.height);
    put(object, QLatin1StringView("name"), attachment.name);
    put(object, QLatin1StringView("sizeBytes"), attachment.size_bytes);
    put(object, QLatin1StringView("pageCount"), attachment.page_count);
    return object;
}

QJsonValue toJson(const AiCitation& citation) {
    QJsonObject object;
    put(object, QLatin1StringView("url"), citation.url);
    put(object, QLatin1StringView("title"), citation.title);
    return object;
}

QJsonValue toJson(const AiSubagentItemResult& result) {
    QJsonObject object;
    put(object, QLatin1StringView("summary"), result.summary);
    put(object, QLatin1StringView("text"), result.text);
    put(object, QLatin1StringView("errorKind"), result.error_kind);
    return object;
}

QJsonValue toJson(const AiToolArgumentPreview& preview) {
    QJsonObject object;
    put(object, QLatin1StringView("text"), preview.text);
    put(object, QLatin1StringView("truncated"), preview.truncated);
    put(object, QLatin1StringView("bytes"), preview.bytes);
    put(object, QLatin1StringView("frozen"), preview.frozen);
    return object;
}

QJsonValue toJson(const AiApprovalChoice& choice) {
    QJsonObject object;
    put(object, QLatin1StringView("choiceId"), choice.choice_id);
    put(object, QLatin1StringView("label"), choice.label);
    put(object, QLatin1StringView("decision"), choice.decision);
    put(object, QLatin1StringView("scope"), choice.scope);
    put(object, QLatin1StringView("acceptsFeedback"), choice.accepts_feedback);
    put(object, QLatin1StringView("rulePreview"), choice.rule_preview);
    return object;
}

QJsonValue toJson(const AiRequirementRef& ref) {
    QJsonObject object;
    put(object, QLatin1StringView("approvalId"), ref.approval_id);
    put(object, QLatin1StringView("sourceIndex"), ref.source_index);
    return object;
}

QJsonValue toJson(const AiApprovalSubject& subject) {
    QJsonObject object;
    put(object, QLatin1StringView("kind"), subject.kind);
    put(object, QLatin1StringView("command"), subject.command);
    put(object, QLatin1StringView("path"), subject.path);
    put(object, QLatin1StringView("access"), subject.access);
    put(object, QLatin1StringView("host"), subject.host);
    put(object, QLatin1StringView("target"), subject.target);
    put(object, QLatin1StringView("toolName"), subject.tool_name);
    return object;
}

QJsonValue toJson(const AiQuestionOption& option) {
    QJsonObject object;
    put(object, QLatin1StringView("label"), option.label);
    put(object, QLatin1StringView("description"), option.description);
    return object;
}

QJsonValue toJson(const AiQuestionSelection& selection) {
    QJsonObject object;
    put(object, QLatin1StringView("mode"), selection.mode);
    put(object, QLatin1StringView("minSelections"), selection.min_selections);
    put(object, QLatin1StringView("maxSelections"), selection.max_selections);
    return object;
}

QJsonValue toJson(const AiQuestion& question) {
    QJsonObject object;
    put(object, QLatin1StringView("id"), question.id);
    put(object, QLatin1StringView("header"), question.header);
    put(object, QLatin1StringView("question"), question.question);
    put(object, QLatin1StringView("selection"), question.selection);
    put(object, QLatin1StringView("options"), question.options);
    return object;
}

QJsonValue toJson(const AiQuestionAnswer& answer) {
    QJsonObject object;
    put(object, QLatin1StringView("questionId"), answer.question_id);
    put(object, QLatin1StringView("selectedLabel"), answer.selected_label);
    put(object, QLatin1StringView("selectedLabels"), answer.selected_labels);
    put(object, QLatin1StringView("freeText"), answer.free_text);
    return object;
}

QJsonValue toJson(const AiTodoItem& todo) {
    QJsonObject object;
    put(object, QLatin1StringView("text"), todo.text);
    put(object, QLatin1StringView("status"), todo.status);
    put(object, QLatin1StringView("activeForm"), todo.active_form);
    return object;
}

void writeItemCommon(QJsonObject& object, const AiTranscriptItem& item) {
    put(object, QLatin1StringView("itemId"), item.item_id);
    put(object, QLatin1StringView("kind"), item.kind);
    put(object, QLatin1StringView("status"), item.status);
    put(object, QLatin1StringView("turnId"), item.turn_id);
    put(object, QLatin1StringView("text"), item.text);
    put(object, QLatin1StringView("displayText"), item.display_text);
    put(object, QLatin1StringView("summary"), item.summary);
    put(object, QLatin1StringView("fallbackText"), item.fallback_text);
    put(object, QLatin1StringView("attachments"), item.attachments);
    put(object, QLatin1StringView("usage"), item.usage);
    put(object, QLatin1StringView("paid"), item.paid);
    put(object, QLatin1StringView("citations"), item.citations);
    put(object, QLatin1StringView("costUsd"), item.cost_usd);
    put(object, QLatin1StringView("recordedAt"), item.recorded_at);
    put(object, QLatin1StringView("durationMs"), item.duration_ms);
}

void writeItemTool(QJsonObject& object, const AiTranscriptItem& item) {
    put(object, QLatin1StringView("tool"), item.tool);
    put(object, QLatin1StringView("args"), item.args);
    put(object, QLatin1StringView("visibleOutput"), item.visible_output);
    put(object, QLatin1StringView("failureReason"), item.failure_reason);
    put(object, QLatin1StringView("outputRef"), item.output_ref);
    put(object, QLatin1StringView("background"), item.background);
    put(object, QLatin1StringView("backgroundInitiator"), item.background_initiator);
    put(object, QLatin1StringView("exitCode"), item.exit_code);
    put(object, QLatin1StringView("argumentPreview"), item.argument_preview);
}

void writeItemSubagentAndWorkflow(QJsonObject& object, const AiTranscriptItem& item) {
    put(object, QLatin1StringView("objective"), item.objective);
    put(object, QLatin1StringView("subagentId"), item.subagent_id);
    put(object, QLatin1StringView("childSessionId"), item.child_session_id);
    put(object, QLatin1StringView("depth"), item.depth);
    put(object, QLatin1StringView("controlStatus"), item.control_status);
    put(object, QLatin1StringView("result"), item.result);
    put(object, QLatin1StringView("workflowRunId"), item.workflow_run_id);
    put(object, QLatin1StringView("entryId"), item.entry_id);
    put(object, QLatin1StringView("scriptId"), item.script_id);
    put(object, QLatin1StringView("triggerSource"), item.trigger_source);
    put(object, QLatin1StringView("children"), item.children);
    put(object, QLatin1StringView("message"), item.message);
}

QJsonValue toJson(const AiTranscriptItem& item) {
    QJsonObject object;
    writeItemCommon(object, item);
    writeItemTool(object, item);
    writeItemSubagentAndWorkflow(object, item);
    return object;
}

void write(QJsonObject& object, const AiTurnStartedEvent& event) {
    put(object, QLatin1StringView("turnId"), event.turn_id);
}

void write(QJsonObject& object, const AiUserMessageTurnChangedEvent& event) {
    put(object, QLatin1StringView("userMessageId"), event.user_message_id);
    put(object, QLatin1StringView("turnId"), event.turn_id);
}

void write(QJsonObject& object, const AiItemStartedEvent& event) {
    put(object, QLatin1StringView("item"), event.item);
}

void write(QJsonObject& object, const AiToolArgumentPreviewEvent& event) {
    put(object, QLatin1StringView("item"), event.item);
}

void write(QJsonObject& object, const AiTextDeltaEvent& event) {
    put(object, QLatin1StringView("itemId"), event.item_id);
    put(object, QLatin1StringView("field"), event.field);
    put(object, QLatin1StringView("delta"), event.delta);
}

void write(QJsonObject& object, const AiItemUpdatedEvent& event) {
    put(object, QLatin1StringView("item"), event.item);
}

void write(QJsonObject& object, const AiItemCompletedEvent& event) {
    put(object, QLatin1StringView("item"), event.item);
}

void write(QJsonObject& object, const AiTurnCompletedEvent& event) {
    put(object, QLatin1StringView("turnId"), event.turn_id);
    put(object, QLatin1StringView("terminal"), event.terminal);
    put(object, QLatin1StringView("reason"), event.reason);
    put(object, QLatin1StringView("errorKind"), event.error_kind);
    put(object, QLatin1StringView("durationMs"), event.duration_ms);
}

void write(QJsonObject& object, const AiTurnRetryEvent& event) {
    put(object, QLatin1StringView("turnId"), event.turn_id);
    put(object, QLatin1StringView("attempt"), event.attempt);
    put(object, QLatin1StringView("maxAttempts"), event.max_attempts);
    put(object, QLatin1StringView("retryDelayMs"), event.retry_delay_ms);
    put(object, QLatin1StringView("reason"), event.reason);
}

void write(QJsonObject& object, const AiTokenUsageEvent& event) {
    put(object, QLatin1StringView("inputTokens"), event.input_tokens);
    put(object, QLatin1StringView("outputTokens"), event.output_tokens);
    put(object, QLatin1StringView("cachedTokens"), event.cached_tokens);
    put(object, QLatin1StringView("reasoningTokens"), event.reasoning_tokens);
    put(object, QLatin1StringView("modelId"), event.model_id);
    put(object, QLatin1StringView("packedTokensAvoided"), event.packed_tokens_avoided);
}

void write(QJsonObject& object, const AiContextUsageEvent& event) {
    put(object, QLatin1StringView("usedTokens"), event.used_tokens);
    put(object, QLatin1StringView("windowTokens"), event.window_tokens);
    put(object, QLatin1StringView("pressure"), event.pressure);
}

void write(QJsonObject& object, const AiModelChangedEvent& event) {
    put(object, QLatin1StringView("modelId"), event.model_id);
}

void write(QJsonObject& object, const AiSessionStatusEvent& event) {
    put(object, QLatin1StringView("status"), event.status);
}

void write(QJsonObject& object, const AiSessionNamedEvent& event) {
    put(object, QLatin1StringView("name"), event.name);
}

void write(QJsonObject& /*object*/, const AiSkillsChangedEvent& /*event*/) {}

void write(QJsonObject& object, const AiApprovalRequestedEvent& event) {
    put(object, QLatin1StringView("approvalId"), event.approval_id);
    put(object, QLatin1StringView("itemId"), event.item_id);
    put(object, QLatin1StringView("toolName"), event.tool_name);
    put(object, QLatin1StringView("rawArgs"), event.raw_args);
    put(object, QLatin1StringView("requirementId"), event.requirement_id);
    put(object, QLatin1StringView("subject"), event.subject);
    put(object, QLatin1StringView("availableChoices"), event.available_choices);
    put(object, QLatin1StringView("isJudgeEscalated"), event.is_judge_escalated);
    put(object, QLatin1StringView("isProtectedWrite"), event.is_protected_write);
    put(object, QLatin1StringView("note"), event.note);
    put(object, QLatin1StringView("isReplayed"), event.is_replayed);
    put(object, QLatin1StringView("turnId"), event.turn_id);
}

void write(QJsonObject& object, const AiApprovalResolvedEvent& event) {
    put(object, QLatin1StringView("approvalId"), event.approval_id);
    put(object, QLatin1StringView("itemId"), event.item_id);
    put(object, QLatin1StringView("decision"), event.decision);
    put(object, QLatin1StringView("resolvedBy"), event.resolved_by);
    put(object, QLatin1StringView("reason"), event.reason);
}

void write(QJsonObject& object, const AiQuestionRequestedEvent& event) {
    put(object, QLatin1StringView("userInputId"), event.user_input_id);
    put(object, QLatin1StringView("itemId"), event.item_id);
    put(object, QLatin1StringView("questions"), event.questions);
    put(object, QLatin1StringView("isReplayed"), event.is_replayed);
}

void write(QJsonObject& object, const AiQuestionSettledEvent& event) {
    put(object, QLatin1StringView("userInputId"), event.user_input_id);
    put(object, QLatin1StringView("outcome"), event.outcome);
    put(object, QLatin1StringView("answers"), event.answers);
    put(object, QLatin1StringView("clarification"), event.clarification);
}

void write(QJsonObject& object, const AiTodoChangedEvent& event) {
    put(object, QLatin1StringView("items"), event.items);
}

void write(QJsonObject& object, const AiTurnWithdrawnEvent& event) {
    put(object, QLatin1StringView("turnId"), event.turn_id);
    put(object, QLatin1StringView("reason"), event.reason);
}

void write(QJsonObject& object, const AiMessageAdmittedEvent& event) {
    put(object, QLatin1StringView("userMessageId"), event.user_message_id);
}

void write(QJsonObject& object, const AiBackendNoticeEvent& event) {
    put(object, QLatin1StringView("level"), event.level);
    put(object, QLatin1StringView("text"), event.text);
}

}  // namespace

// ======================================================================
// Public API
// ======================================================================

QString aiAgentEventDecodeErrorText(AiAgentEventDecodeError code) {
    // In the enum's order; the static_assert keeps the table and the enum the same length.
    static constexpr std::array<QLatin1StringView, 10> kTexts{
        QLatin1StringView("Agent event is larger than the codec accepts"),
        QLatin1StringView("Agent event is not valid JSON"),
        QLatin1StringView("Agent event is not a JSON object"),
        QLatin1StringView("Agent event has no string type discriminator"),
        QLatin1StringView("Agent event type is not one the harness emits"),
        QLatin1StringView("Agent event type is known but deliberately not handled here"),
        QLatin1StringView("Agent event is missing a required field"),
        QLatin1StringView("Agent event field has the wrong JSON type"),
        QLatin1StringView("Agent event carries a field its schema does not define"),
        QLatin1StringView("Agent event field holds a value its schema refuses"),
    };
    static_assert(kTexts.size() == static_cast<std::size_t>(Error::InvalidValue) + 1,
                  "every decode error has its text");
    const auto index = static_cast<std::size_t>(code);
    if (index >= kTexts.size()) {
        return QStringLiteral("Agent event decode error code is out of range");
    }
    return {kTexts.at(index)};
}

QStringList aiExcludedAgentEventTypes() {
    QStringList types;
    for (const QLatin1StringView type : kExcludedTypes) {
        types.append(QString(type));
    }
    return types;
}

QJsonObject aiAgentEventToJson(const AiAgentEvent& event) {
    return std::visit(
        [](const auto& alternative) {
            QJsonObject object;
            object.insert(kTypeKey, QString(std::decay_t<decltype(alternative)>::kType));
            write(object, alternative);
            return object;
        },
        event);
}

QByteArray aiEncodeAgentEvent(const AiAgentEvent& event) {
    return QJsonDocument(aiAgentEventToJson(event)).toJson(QJsonDocument::Compact);
}

std::expected<AiAgentEvent, AiAgentEventDecodeFailure> aiAgentEventFromJson(
    const QJsonObject& object) {
    const QJsonValue type = object.value(kTypeKey);
    if (!type.isString()) {
        return std::unexpected(failureAt(Error::MissingType, QString(kTypeKey)));
    }
    const DecoderEntry* entry = decoderFor(type.toString());
    if (entry == nullptr) {
        const Error refusal = isListed(kExcludedTypes, type.toString()) ? Error::ExcludedType
                                                                        : Error::UnknownType;
        return std::unexpected(failureAt(refusal, QString(kTypeKey)));
    }
    std::optional<Failure> failure;
    FieldReader reader(object, QString(), &failure);
    reader.markRead(kTypeKey);
    std::expected<AiAgentEvent, Failure> result(entry->decode(reader));
    reader.finish();
    if (failure.has_value()) {
        result = std::unexpected(*failure);
    }
    return result;
}

std::expected<AiAgentEvent, AiAgentEventDecodeFailure> aiDecodeAgentEvent(QByteArrayView json) {
    if (json.size() > kAiAgentEventMaxBytes) {
        return std::unexpected(failureAt(Error::OversizedInput, QString()));
    }
    QJsonParseError parse_error{};
    const QJsonDocument document = QJsonDocument::fromJson(json.toByteArray(), &parse_error);
    if (parse_error.error != QJsonParseError::NoError) {
        return std::unexpected(failureAt(Error::NotJson, QString()));
    }
    if (!document.isObject()) {
        return std::unexpected(failureAt(Error::NotAnObject, QString()));
    }
    return aiAgentEventFromJson(document.object());
}

QJsonObject aiTranscriptItemToJson(const AiTranscriptItem& item) {
    return toJson(item).toObject();
}

std::expected<AiTranscriptItem, AiAgentEventDecodeFailure> aiTranscriptItemFromJson(
    const QJsonObject& object) {
    std::optional<Failure> failure;
    FieldReader reader(object, QString(), &failure);
    std::expected<AiTranscriptItem, Failure> result(readItem(reader));
    reader.finish();
    if (failure.has_value()) {
        result = std::unexpected(*failure);
    }
    return result;
}

}  // namespace sak::ai
