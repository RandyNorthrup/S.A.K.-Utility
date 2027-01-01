// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_transcript_item.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>

/// @file ai_agent_event_json.h
/// @brief The JSON codec of @ref AiAgentEvent: the reference harness's wire shape exactly (the
/// "type" discriminator, camelCase field names, optional fields absent rather than null).
///
/// Decoding fails closed. Every object is strict: a field its schema does not define is refused,
/// where the reference's schemas would drop it silently. A missing required field, a field of the
/// wrong JSON type, an unknown "type", a value outside its vocabulary (an item kind or status, a
/// turn terminal, a notice level, a context pressure, a dollar amount that is not canonical, a
/// non-integral count) and input over @ref kAiAgentEventMaxBytes are each refused with their own
/// error, naming the field.

namespace sak::ai {

enum class AiAgentEventDecodeError : std::uint8_t {
    OversizedInput,
    NotJson,
    NotAnObject,
    MissingType,
    UnknownType,
    ExcludedType,
    MissingField,
    WrongFieldType,
    ExtraField,
    InvalidValue,
};

/// Why a decode refused, and where: @c path names the field ("item.status",
/// "availableChoices[1].choiceId"); @c message is the error's own text plus that path.
struct AiAgentEventDecodeFailure {
    AiAgentEventDecodeError code{AiAgentEventDecodeError::NotJson};
    QString path;
    QString message;
};

/// The protocol's event types this harness deliberately leaves out (see ai_agent_event.h): a
/// decode refuses them as ExcludedType, known but not handled, never as UnknownType.
[[nodiscard]] QStringList aiExcludedAgentEventTypes();

/// The fixed text of each decode error; every error has its own.
[[nodiscard]] QString aiAgentEventDecodeErrorText(AiAgentEventDecodeError code);

/// The event as the wire object.
[[nodiscard]] QJsonObject aiAgentEventToJson(const AiAgentEvent& event);
/// The event as compact UTF-8 JSON.
[[nodiscard]] QByteArray aiEncodeAgentEvent(const AiAgentEvent& event);

/// Decodes one event from UTF-8 JSON, refusing anything its schema does not allow.
[[nodiscard]] std::expected<AiAgentEvent, AiAgentEventDecodeFailure> aiDecodeAgentEvent(
    QByteArrayView json);
/// Decodes one event from a parsed wire object.
[[nodiscard]] std::expected<AiAgentEvent, AiAgentEventDecodeFailure> aiAgentEventFromJson(
    const QJsonObject& object);

/// One item snapshot as the wire object (derived-row fields are never written).
[[nodiscard]] QJsonObject aiTranscriptItemToJson(const AiTranscriptItem& item);
/// One item snapshot from a wire object, as strictly as inside an event.
[[nodiscard]] std::expected<AiTranscriptItem, AiAgentEventDecodeFailure> aiTranscriptItemFromJson(
    const QJsonObject& object);

}  // namespace sak::ai
