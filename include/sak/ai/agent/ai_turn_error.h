// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_model_client.h"

#include <QLatin1StringView>
#include <QString>

#include <cstdint>
#include <optional>

/// @file ai_turn_error.h
/// @brief Why a turn failed, in the words the chat shows: the errorKind of a failed
/// turnCompleted (docs/AI_HARNESS_PORT_PLAN.md 4.2).
///
/// A failed model request is classified from ModelClient's failure as data
/// (ModelRequestFailure: its stage, transport outcome, HTTP status, error envelope and quota flag),
/// never from the words of its message. Each kind has one plain sentence and, where the user can
/// do something about it, one host action. **Only auth touches the key state**: a server error, a
/// rate limit or a stalled stream says nothing about the key, so the key's status is never painted
/// red by them (the old panel's 500 fault, plan 1.4 and 2.6).

namespace sak::ai {

enum class AiTurnErrorKind : std::uint8_t {
    Auth,             ///< the key or sign-in was refused, missing, or the vault stayed locked
    Quota,            ///< the account is out of credit or over its plan limit
    RateLimited,      ///< the vendor is limiting requests (and S.A.K.'s retries ran out)
    Server,           ///< the vendor or the network failed, or the answer did not decode
    ContextOverflow,  ///< the conversation is longer than the model's window
    SpendCap,         ///< the chat's dollar cap refused the request before it was sent
    Stalled,          ///< the stream went quiet past its idle deadline
};

/// What the host offers beside a failure (a native action, never a page link).
enum class AiSessionAction : std::uint8_t {
    OpenProviders,  ///< the Accounts dialog (L4c), for an auth failure
    RaiseSpendCap,  ///< the chat spend setting, for a spend-cap refusal
    Compact,        ///< H7: compact the conversation, for a context overflow
};

/// The wire name of @p kind ("auth", "quota", "rate_limited", "server", "context_overflow",
/// "spend_cap", "stalled").
[[nodiscard]] QLatin1StringView aiTurnErrorKindName(AiTurnErrorKind kind);
/// The kind a wire name names; nullopt for any other string.
[[nodiscard]] std::optional<AiTurnErrorKind> aiTurnErrorKindFromName(QStringView name);
/// The plain sentence the chat shows first for @p kind.
[[nodiscard]] QString aiTurnErrorSentence(AiTurnErrorKind kind);
/// The host action offered for @p kind; nullopt when there is none.
[[nodiscard]] std::optional<AiSessionAction> aiTurnErrorAction(AiTurnErrorKind kind);
/// True only for the kind that may change what the host shows about the key (auth).
[[nodiscard]] bool aiTurnErrorTouchesKeyState(AiTurnErrorKind kind);

/// The kind of @p failure; nullopt for a failure none of the kinds describes (a route refused
/// locally: the model cannot call tools, the request is empty, the client was busy). Pure.
[[nodiscard]] std::optional<AiTurnErrorKind> aiTurnErrorKindFor(const ModelRequestFailure& failure);

/// A failed turn's terminal facts: its kind (when one applies) and the reason it shows.
struct AiTurnFailure {
    std::optional<AiTurnErrorKind> kind;
    QString reason;
};

/// @p failure as the turn's failure: its kind, and the reason "<sentence> <vendor's words>",
/// redacted (a vendor's message can echo what it was sent).
[[nodiscard]] AiTurnFailure aiTurnFailureFor(const ModelRequestFailure& failure);

}  // namespace sak::ai
