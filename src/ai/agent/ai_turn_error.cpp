// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_turn_error.h"

#include "sak/ai/ai_credential_store.h"

#include <algorithm>
#include <array>
#include <cstddef>

namespace sak::ai {

namespace {

constexpr int kHttpUnauthorized = 401;
constexpr int kHttpPaymentRequired = 402;
constexpr int kHttpForbidden = 403;
constexpr int kHttpPayloadTooLarge = 413;
constexpr int kHttpTooManyRequests = 429;
constexpr int kHttpServerErrorFirst = 500;

struct KindRow {
    QLatin1StringView name;
    const char* sentence{nullptr};
};

constexpr auto kKinds = std::to_array<KindRow>({
    {
        .name = QLatin1StringView("auth"),
        .sentence = "The AI provider did not accept the key or sign-in. Check it in AI providers.",
    },
    {
        .name = QLatin1StringView("quota"),
        .sentence = "The AI provider's account is out of credit or over its plan limit.",
    },
    {
        .name = QLatin1StringView("rate_limited"),
        .sentence = "The AI provider is limiting requests right now. Try again in a moment.",
    },
    {
        .name = QLatin1StringView("server"),
        .sentence = "The AI provider could not answer just now.",
    },
    {
        .name = QLatin1StringView("context_overflow"),
        .sentence =
            "The conversation is longer than this model can read. Compact it to go on, or start "
            "a new chat.",
    },
    {
        .name = QLatin1StringView("spend_cap"),
        .sentence = "This chat reached its spending cap.",
    },
    {
        .name = QLatin1StringView("stalled"),
        .sentence = "The model stopped sending anything, so the turn was ended.",
    },
});
static_assert(kKinds.size() == static_cast<std::size_t>(AiTurnErrorKind::Stalled) + 1,
              "every turn error kind has its name and sentence");

/// The error codes vendors document for a request longer than the model's window (OpenAI and
/// the vendors that follow its error shape: context_length_exceeded; Anthropic's 413 type).
constexpr std::array<QLatin1StringView, 2> kContextOverflowCodes{
    QLatin1StringView("context_length_exceeded"),
    QLatin1StringView("request_too_large"),
};

bool namesContextOverflow(const ModelApiErrorEnvelope& envelope) {
    return std::ranges::any_of(kContextOverflowCodes, [&envelope](QLatin1StringView code) {
        return envelope.code == code || envelope.type == code;
    });
}

std::optional<AiTurnErrorKind> httpErrorKind(const ModelRequestFailure& failure) {
    const int status = failure.http_status;
    if (failure.quota || status == kHttpPaymentRequired) {
        return AiTurnErrorKind::Quota;
    }
    if (status == kHttpUnauthorized || status == kHttpForbidden) {
        return AiTurnErrorKind::Auth;
    }
    if (status == kHttpTooManyRequests) {
        return AiTurnErrorKind::RateLimited;
    }
    if (status == kHttpPayloadTooLarge || namesContextOverflow(failure.envelope)) {
        return AiTurnErrorKind::ContextOverflow;
    }
    if (status >= kHttpServerErrorFirst) {
        return AiTurnErrorKind::Server;
    }
    return std::nullopt;
}

std::optional<AiTurnErrorKind> transportErrorKind(const ModelRequestFailure& failure) {
    switch (failure.outcome) {
    case ModelTransportOutcome::HttpError:
        return httpErrorKind(failure);
    case ModelTransportOutcome::IdleTimedOut:
        return AiTurnErrorKind::Stalled;
    case ModelTransportOutcome::NetworkError:
    case ModelTransportOutcome::TimedOut:
    case ModelTransportOutcome::BodyTooLarge:
    case ModelTransportOutcome::StreamRefused:
        return AiTurnErrorKind::Server;
    case ModelTransportOutcome::Refused:
    case ModelTransportOutcome::Succeeded:
        return std::nullopt;
    }
    return std::nullopt;
}

}  // namespace

QLatin1StringView aiTurnErrorKindName(AiTurnErrorKind kind) {
    return kKinds.at(static_cast<std::size_t>(kind)).name;
}

std::optional<AiTurnErrorKind> aiTurnErrorKindFromName(QStringView name) {
    for (std::size_t index = 0; index < kKinds.size(); ++index) {
        if (name == kKinds.at(index).name) {
            return static_cast<AiTurnErrorKind>(index);
        }
    }
    return std::nullopt;
}

QString aiTurnErrorSentence(AiTurnErrorKind kind) {
    return QString::fromLatin1(kKinds.at(static_cast<std::size_t>(kind)).sentence);
}

std::optional<AiSessionAction> aiTurnErrorAction(AiTurnErrorKind kind) {
    if (kind == AiTurnErrorKind::Auth) {
        return AiSessionAction::OpenProviders;
    }
    if (kind == AiTurnErrorKind::SpendCap) {
        return AiSessionAction::RaiseSpendCap;
    }
    if (kind == AiTurnErrorKind::ContextOverflow) {
        return AiSessionAction::Compact;  // H7
    }
    return std::nullopt;
}

bool aiTurnErrorTouchesKeyState(AiTurnErrorKind kind) {
    return kind == AiTurnErrorKind::Auth;
}

std::optional<AiTurnErrorKind> aiTurnErrorKindFor(const ModelRequestFailure& failure) {
    switch (failure.stage) {
    case ModelRequestFailureStage::Credential:
        return AiTurnErrorKind::Auth;
    case ModelRequestFailureStage::SpendCap:
        return AiTurnErrorKind::SpendCap;
    case ModelRequestFailureStage::Transport:
        return transportErrorKind(failure);
    case ModelRequestFailureStage::Response:
        return AiTurnErrorKind::Server;
    case ModelRequestFailureStage::Busy:
    case ModelRequestFailureStage::Route:
        return std::nullopt;
    }
    return std::nullopt;
}

AiTurnFailure aiTurnFailureFor(const ModelRequestFailure& failure) {
    AiTurnFailure out;
    out.kind = aiTurnErrorKindFor(failure);
    const QString detail = CredentialStore::redactSecrets(failure.message.trimmed());
    if (!out.kind.has_value()) {
        out.reason = detail;
        return out;
    }
    const QString sentence = aiTurnErrorSentence(*out.kind);
    out.reason = detail.isEmpty() ? sentence : sentence + QLatin1Char(' ') + detail;
    return out;
}

}  // namespace sak::ai
