// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_token_usage_tracker.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVector>

#include <cstdint>

namespace sak::ai {

struct OpenAIFunctionCall {
    QString call_id;
    QString name;
    QString arguments_json;
};

struct OpenAIUrlCitation {
    QString url;
    QString title;
    int start_index{-1};
    int end_index{-1};
};

struct OpenAIFunctionOutput {
    QString call_id;
    QString output;
};

struct OpenAIInputAttachment {
    enum class Type : std::uint8_t {
        Text,
        Image,
        File,
    };

    Type type{Type::Text};
    QString label;
    QString text;
    QString image_url;
    QString filename;
    QString file_data;
    QString detail{QStringLiteral("auto")};
};

enum class OpenAIInputMessageRole : std::uint8_t {
    User,
};

/// Supplemental untrusted text sent as a real Responses API message, never as instructions.
struct OpenAIInputMessage {
    OpenAIInputMessageRole role{OpenAIInputMessageRole::User};
    QString text;
};

/// One earlier item of the conversation, replayed to a vendor that keeps no conversation of its
/// own (TurnHistoryStore::replay builds these; docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.2).
struct OpenAIHistoryItem {
    enum class Type : std::uint8_t {
        UserMessage,
        AssistantMessage,
        FunctionCall,
        FunctionOutput,
        Reasoning,
    };

    Type type{Type::UserMessage};
    /// UserMessage, AssistantMessage.
    QString text;
    /// FunctionCall, FunctionOutput.
    QString call_id;
    /// FunctionCall.
    QString name;
    QString arguments_json;
    /// FunctionOutput.
    QString output;
    /// Reasoning: the vendor's own item, sent back as it came (only to the model that wrote it).
    QJsonObject opaque;
};

struct OpenAIResponseRequest {
    /// The route: which vendor (a ModelVendorRegistry id) and which of its models. The credential
    /// is never in the request; ModelClient fetches it when it sends.
    QString vendor_id;
    QString model;
    QString instructions;
    QString input;
    QVector<OpenAIInputAttachment> attachments;
    QVector<OpenAIFunctionOutput> function_outputs;
    QVector<OpenAIInputMessage> untrusted_input_messages;
    QString validation_error;
    QString reasoning_effort;
    QString previous_response_id;
    QString safety_identifier;
    // Server-side context-window policy. "auto" lets the Responses API drop
    // middle-of-conversation items to fit the model window instead of hard-failing
    // a long previous_response_id chain with a 400 context-length error. Empty means
    // omit the field (Responses API default is "disabled").
    QString truncation;
    // Stable per-session key so the Responses API routes our large, mostly-constant
    // instructions/tools prefix to the same prompt cache across turns. Empty omits it.
    QString prompt_cache_key;
    bool enable_web_search{false};
    bool enable_local_tools{false};
    /// The session tools (ask_user, todo_write, recall_output) are offered too, in every mode
    /// (owner, 2026-11-27): they touch nothing on the PC. Their definitions travel here, in
    /// the local tools' form (the agent layer fills them); a model that cannot call tools is sent
    /// none (ModelClient), and the request is not refused for them.
    bool enable_session_tools{false};
    QJsonArray session_tool_definitions;
    /// The answer's output cap in tokens, sent in the parameter the vendor's wire names
    /// (max_output_tokens, max_completion_tokens, max_tokens); 0 sends none, the vendor's default.
    int max_output_tokens{0};
    /// The conversation so far, for a vendor that keeps none: sent before this turn's input.
    /// Never together with previous_response_id (the request is refused).
    QVector<OpenAIHistoryItem> history;
    /// Take a streamed reply cut short at its output limit as partial text (output_limited)
    /// instead of refusing it (IModelStreamAssembler::acceptOutputLimited). Only the turn engine
    /// asks; every other caller keeps the refusal. Never sent to the vendor.
    bool accept_output_limited{false};
};

struct OpenAIResponseResult {
    QString id;
    QString output_text;
    QString raw_json;
    TokenUsage usage;
    QVector<OpenAIFunctionCall> function_calls;
    QVector<OpenAIUrlCitation> citations;
    /// The model's reasoning items as the vendor sent them (opaque; replayed only to the same
    /// vendor and model).
    QVector<QJsonObject> reasoning_items;
    /// The reply stopped at its output limit and holds only the text written before it; its tool
    /// calls were dropped. Set only for a request that accepted it (accept_output_limited).
    bool output_limited{false};
};

}  // namespace sak::ai
