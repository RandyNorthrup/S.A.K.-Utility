// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_wire_shared.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QLatin1StringView>
#include <QRegularExpression>

namespace sak::ai {

namespace {

constexpr auto kReasoningType = "reasoning";
constexpr auto kFormatField = "format";
constexpr auto kContentField = "encrypted_content";
constexpr auto kPdfMediaType = "application/pdf";

}  // namespace

std::optional<ModelInlineData> parseModelDataUrl(const QString& url) {
    static const QRegularExpression kDataUrl(QStringLiteral(
        "^data:(?<type>[A-Za-z0-9.+-]+/[A-Za-z0-9.+-]+);base64,(?<data>[A-Za-z0-9+/]+=*)$"));
    const QRegularExpressionMatch match = kDataUrl.match(url.trimmed());
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    return ModelInlineData{
        .media_type = match.captured(QStringLiteral("type")).toLower(),
        .base64 = match.captured(QStringLiteral("data")),
    };
}

std::optional<ModelInlineData> pdfAttachmentData(const OpenAIInputAttachment& attachment) {
    const std::optional<ModelInlineData> url = parseModelDataUrl(attachment.file_data);
    if (url.has_value()) {
        return url->media_type == QLatin1String(kPdfMediaType) ? url : std::nullopt;
    }
    static const QRegularExpression kBase64(QStringLiteral("^[A-Za-z0-9+/]+=*$"));
    const QString data = attachment.file_data.trimmed();
    if (!attachment.filename.trimmed().endsWith(QLatin1String(".pdf"), Qt::CaseInsensitive) ||
        !kBase64.match(data).hasMatch()) {
        return std::nullopt;
    }
    return ModelInlineData{.media_type = QString::fromLatin1(kPdfMediaType), .base64 = data};
}

QString attachmentContextText(const OpenAIInputAttachment& attachment) {
    return attachment.label.trimmed().isEmpty()
               ? attachment.text
               : QStringLiteral("Context: %1\n%2").arg(attachment.label, attachment.text);
}

QString attachmentName(const OpenAIInputAttachment& attachment) {
    return attachment.filename.trimmed().isEmpty() ? attachment.label : attachment.filename;
}

std::optional<QJsonObject> toolArgumentsObject(const QString& arguments_json) {
    if (arguments_json.trimmed().isEmpty()) {
        return QJsonObject();
    }
    QJsonParseError parse_error{};
    const QJsonDocument doc = QJsonDocument::fromJson(arguments_json.toUtf8(), &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::nullopt;
    }
    return doc.object();
}

std::expected<QJsonObject, QString> modelJsonObject(const QByteArray& data, const QString& what) {
    QJsonParseError parse_error{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::unexpected(QStringLiteral("The model's %1 is not JSON").arg(what));
    }
    return doc.object();
}

std::optional<qint64> modelTokenCount(const QJsonValue& value) {
    if (!value.isDouble() || value.toDouble() < 0) {
        return std::nullopt;
    }
    return value.toInteger();
}

std::optional<qint64> modelTokenCountOrZero(const QJsonValue& value) {
    if (value.isUndefined() || value.isNull()) {
        return qint64{0};
    }
    return modelTokenCount(value);
}

QJsonObject modelReasoningItem(const QString& format, const QString& content) {
    return QJsonObject{
        {QStringLiteral("type"), QString::fromLatin1(kReasoningType)},
        {QString::fromLatin1(kFormatField), format},
        {QString::fromLatin1(kContentField), content},
    };
}

QString modelReasoningContent(const QJsonObject& item, const QString& format) {
    if (item.value(QStringLiteral("type")).toString() != QLatin1String(kReasoningType) ||
        item.value(QLatin1StringView(kFormatField)).toString() != format) {
        return {};
    }
    return item.value(QLatin1StringView(kContentField)).toString();
}

}  // namespace sak::ai
