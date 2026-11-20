// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file loopback_model_vendor.h
/// @brief A model vendor served by a ScriptedLoopbackHttpServer, for ModelClient tests.
///
/// ModelClient routes by a ModelVendorRegistry and finds its credential in a
/// ModelCredentialSource. These build both for one Responses vendor ("loop") whose origin is a
/// loopback test server, plus the Responses stream and JSON replies the server answers with.

#pragma once

#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_vendor.h"

#include "loopback_http_server.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <expected>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sak::test {

inline const QString kLoopVendor = QStringLiteral("loop");
/// Tool calling is confirmed (preset) for models whose id starts "tool-model", and only those.
inline const QString kLoopToolModel = QStringLiteral("tool-model-1");

[[nodiscard]] inline QString loopTestKey() {
    return QStringLiteral("test-key-") + QString(32, QLatin1Char('x'));
}

/// A catalogue of one Responses vendor at @p origin: hosted web search on, no retries, and the
/// conversation kept on the server (previous_response_id) unless @p keeps_conversation is false.
/// @p extra adds (or replaces) fields of the vendor row (a test's own prices).
[[nodiscard]] inline std::expected<sak::ai::ModelVendorRegistry, QString> loopbackVendors(
    const QString& origin,
    bool keeps_conversation = true,
    const QString& id = kLoopVendor,
    const QJsonObject& extra = {}) {
    const QJsonObject family{{QStringLiteral("output_cap_param"), QStringLiteral("max_tokens")},
                             {QStringLiteral("tool_choice"), QStringLiteral("auto")},
                             {QStringLiteral("supports_strict_tools"), false},
                             {QStringLiteral("retry_statuses"), QJsonArray{429}},
                             {QStringLiteral("max_retries"), 0}};
    QJsonObject families;
    for (const char* name :
         {"responses", "chat", "anthropic", "gemini", "ollama", "bedrock-converse"}) {
        families.insert(QString::fromLatin1(name), family);
    }
    const QJsonObject tool_rule{{QStringLiteral("starts_with"),
                                 QJsonArray{QStringLiteral("tool-model")}},
                                {QStringLiteral("tool_calling"), true}};
    QJsonObject vendor{{QStringLiteral("id"), id},
                       {QStringLiteral("label"), QStringLiteral("Loopback")},
                       {QStringLiteral("family"), QStringLiteral("responses")},
                       {QStringLiteral("wire_path"), QStringLiteral("/v1/responses")},
                       {QStringLiteral("origin"),
                        QJsonObject{{QStringLiteral("kind"), QStringLiteral("loopback")},
                                    {QStringLiteral("default_url"), origin}}},
                       {QStringLiteral("auth"), QJsonArray{QStringLiteral("api_key")}},
                       {QStringLiteral("auth_header"), QStringLiteral("bearer")},
                       {QStringLiteral("models"),
                        QJsonObject{{QStringLiteral("path"), QStringLiteral("/v1/models")}}},
                       {QStringLiteral("hosted_web_search"), true},
                       {QStringLiteral("server_side_state"), keeps_conversation},
                       {QStringLiteral("model_facts"), QJsonArray{tool_rule}}};
    for (auto it = extra.constBegin(); it != extra.constEnd(); ++it) {
        vendor.insert(it.key(), it.value());
    }
    return sak::ai::ModelVendorRegistry::fromJson(
        QJsonDocument(QJsonObject{{QStringLiteral("format_version"), 1},
                                  {QStringLiteral("checked_on"), QStringLiteral("2026-11-18")},
                                  {QStringLiteral("families"), families},
                                  {QStringLiteral("vendors"), QJsonArray{vendor}}})
            .toJson());
}

/// A credential source holding loopTestKey() for the loop vendor.
[[nodiscard]] inline std::shared_ptr<sak::ai::ModelCredentialSource> loopCredentials() {
    auto credentials = std::make_shared<sak::ai::ModelCredentialSource>();
    (void)credentials->setApiKey(kLoopVendor, loopTestKey());
    return credentials;
}

[[nodiscard]] inline std::string sseData(const std::string& json) {
    return "data: " + json + "\n\n";
}

[[nodiscard]] inline LoopbackHttpReply sseReply(std::vector<std::string> pieces, int hold_ms = 0) {
    return {.head = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n",
            .pieces = std::move(pieces),
            .pause_ms = 0,
            .hold_ms = hold_ms};
}

[[nodiscard]] inline LoopbackHttpReply jsonReply(int status, const std::string& body) {
    return {.head = "HTTP/1.1 " + std::to_string(status) +
                    " X\r\nContent-Type: application/json\r\nContent-Length: " +
                    std::to_string(body.size()) + "\r\n",
            .pieces = {body},
            .pause_ms = 0,
            .hold_ms = 0};
}

/// A terminal response.completed event whose response holds @p output_items (a JSON array's
/// contents) and a small usage.
[[nodiscard]] inline std::string completedEventWith(const std::string& id,
                                                    const std::string& output_items) {
    return sseData(R"({"type":"response.completed","response":{"id":")" + id +
                   R"(","status":"completed","output":[)" + output_items +
                   R"(],"usage":{"input_tokens":3,"output_tokens":2,"total_tokens":5}}})");
}

[[nodiscard]] inline std::string messageItem(const std::string& text) {
    return R"({"type":"message","content":[{"type":"output_text","text":")" + text + R"("}]})";
}

[[nodiscard]] inline std::string functionCallItem(const std::string& call_id,
                                                  const std::string& name) {
    return R"({"type":"function_call","call_id":")" + call_id + R"(","name":")" + name +
           R"(","arguments":"{}"})";
}

[[nodiscard]] inline std::string completedEvent(const std::string& text) {
    return completedEventWith("resp_1", messageItem(text));
}

[[nodiscard]] inline std::string deltaEvent(const std::string& text) {
    return sseData(R"({"type":"response.output_text.delta","delta":")" + text + R"("})");
}

}  // namespace sak::test
