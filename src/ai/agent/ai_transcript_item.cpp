// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_transcript_item.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>

namespace sak::ai {

namespace {

constexpr std::array<QLatin1StringView, 7> kWireItemKinds{
    kAiItemKindUserMessage,
    kAiItemKindAgentMessage,
    kAiItemKindReasoning,
    kAiItemKindToolCall,
    kAiItemKindWorkflow,
    kAiItemKindSubagent,
    kAiItemKindCompaction,
};

constexpr std::array<QLatin1StringView, 6> kItemStatuses{
    kAiItemStatusInProgress,
    kAiItemStatusCompleted,
    kAiItemStatusFailed,
    kAiItemStatusCancelled,
    kAiItemStatusInterrupted,
    kAiItemStatusRejected,
};

template <std::size_t Count>
bool isOneOf(const std::array<QLatin1StringView, Count>& names, const QString& value) noexcept {
    return std::ranges::any_of(names, [&value](QLatin1StringView name) { return value == name; });
}

}  // namespace

bool aiIsWireItemKind(const QString& kind) noexcept {
    return isOneOf(kWireItemKinds, kind);
}

bool aiIsKnownItemStatus(const QString& status) noexcept {
    return isOneOf(kItemStatuses, status);
}

bool aiItemIsOpen(const AiTranscriptItem& item) noexcept {
    return item.status == kAiItemStatusInProgress;
}

bool aiItemIsArgumentPreview(const AiTranscriptItem& item) noexcept {
    return item.kind == kAiItemKindToolCall && item.argument_preview.has_value() &&
           aiItemIsOpen(item);
}

bool aiIsCanonicalUsdAmount(const QString& amount) {
    // The reference's non-negative dollar schema: no sign, no leading zero, no trailing
    // fractional zero, so one amount has exactly one spelling.
    static const QRegularExpression kCanonicalUsd(
        QStringLiteral(R"(^(?:0|[1-9][0-9]*)(?:\.[0-9]*[1-9])?$)"));
    return kCanonicalUsd.match(amount).hasMatch();
}

}  // namespace sak::ai
