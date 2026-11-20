// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_wire_shared.h
/// @brief Pieces the Anthropic, Gemini and Ollama wires share.
///
/// Part of prior research's shared codec helpers (MIT, same owner) that S.A.K. needs once
/// more than one native wire reads the same canonical items (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md
/// 7, "ModelWireShared"); nativeCallId, the other half of those helpers, is ai_model_call_id.h.
///
/// A wire's own reasoning item (Anthropic's signed thinking, Gemini's thought signature, Ollama's
/// thinking text) is kept as {"type": "reasoning", "format": <wire>, "encrypted_content": <the
/// vendor's bytes>}: TurnHistoryStore keeps encrypted_content byte for byte (it is not redacted)
/// and replays the item only to the vendor and model that wrote it, and each wire reads back only
/// items of its own format.

#include "sak/ai/openai_response_types.h"

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <expected>
#include <optional>

namespace sak::ai {

/// The media type and base64 payload of an attachment.
struct ModelInlineData {
    QString media_type;
    QString base64;
};

/// The parts of a `data:<type>;base64,<payload>` URL; empty when @p url is not one.
[[nodiscard]] std::optional<ModelInlineData> parseModelDataUrl(const QString& url);

/// A document attachment as a PDF: its data URL, or raw base64 file data named *.pdf (the AI
/// Assistant panel sends a document's bytes as raw base64 with its file name). Empty otherwise.
[[nodiscard]] std::optional<ModelInlineData> pdfAttachmentData(
    const OpenAIInputAttachment& attachment);

/// A text attachment as every wire sends it: "Context: <label>\n<text>", or the text alone.
[[nodiscard]] QString attachmentContextText(const OpenAIInputAttachment& attachment);

/// The name a refusal gives an attachment: its file name, else its label.
[[nodiscard]] QString attachmentName(const OpenAIInputAttachment& attachment);

/// A tool call's arguments as the JSON object they must be (blank text is {}); empty when they
/// are not one.
[[nodiscard]] std::optional<QJsonObject> toolArgumentsObject(const QString& arguments_json);

/// The JSON object @p data holds, or why not ("The model's <what> is not JSON").
[[nodiscard]] std::expected<QJsonObject, QString> modelJsonObject(const QByteArray& data,
                                                                  const QString& what);

/// A token count: the non-negative integer @p value holds; empty when it holds none.
[[nodiscard]] std::optional<qint64> modelTokenCount(const QJsonValue& value);

/// A breakdown count that a vendor may leave out or send as null (both mean zero); empty when it
/// is present and not a count, which leaves the whole usage unknown.
[[nodiscard]] std::optional<qint64> modelTokenCountOrZero(const QJsonValue& value);

/// The opaque reasoning item of a wire: @p content is kept and replayed as it came.
[[nodiscard]] QJsonObject modelReasoningItem(const QString& format, const QString& content);

/// The content of @p item when it is a reasoning item of @p format; empty otherwise.
[[nodiscard]] QString modelReasoningContent(const QJsonObject& item, const QString& format);

}  // namespace sak::ai
