// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_repeat_guard.h"

#include "sak/ai/ai_harness_constants.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>

namespace sak::ai {

namespace {

/// The arguments as canonical JSON: QJsonObject keeps its keys sorted, and a compact dump drops
/// insignificant whitespace. Not JSON: the arguments as written.
QString canonicalArguments(const QString& arguments_json) {
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(arguments_json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || document.isNull()) {
        return arguments_json;
    }
    return QString::fromUtf8(document.toJson(QJsonDocument::Compact));
}

QByteArray digestOf(const QString& output) {
    return QCryptographicHash::hash(output.toUtf8(), QCryptographicHash::Sha256);
}

}  // namespace

QString aiToolRepeatKey(const OpenAIFunctionCall& call) {
    const QJsonArray key{call.name, canonicalArguments(call.arguments_json)};
    return QString::fromUtf8(QJsonDocument(key).toJson(QJsonDocument::Compact));
}

void AiRepeatGuard::reset() {
    m_key.clear();
    m_result_digest.clear();
    m_count = 0;
}

std::optional<QString> AiRepeatGuard::refusalFor(const OpenAIFunctionCall& call) const {
    if (m_count < kAiRepeatGuardThreshold || aiToolRepeatKey(call) != m_key) {
        return std::nullopt;
    }
    return QStringLiteral(
               "refused: this exact call already returned the same result %1 times in a row; "
               "use that result, or change the arguments")
        .arg(m_count);
}

void AiRepeatGuard::observe(const OpenAIFunctionCall& call, const QString& output) {
    const QString key = aiToolRepeatKey(call);
    const QByteArray digest = digestOf(output);
    if (key == m_key && digest == m_result_digest) {
        ++m_count;
        return;
    }
    m_key = key;
    m_result_digest = digest;
    m_count = 1;
}

}  // namespace sak::ai
