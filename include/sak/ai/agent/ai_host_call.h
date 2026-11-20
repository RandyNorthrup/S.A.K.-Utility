// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_host_call.h
/// @brief The host's own tool calls before a turn's first request (the pre-round), and the notes
/// their outputs become. Data only: the light session interface and the turn engine both use it.
///
/// A pre-round call is judged and run by the turn's tool stage exactly like a call the model made
/// (cards possible, settled exactly once), then delivered one of two ways:
///   - HostNote: its settled output reaches the first request as a framed, untrusted note after
///     the user's text (an attached workflow S.A.K. started); it never enters the function-output
///     chain.
///   - FunctionOutput: its output joins the outputs the next request carries (a model's call that
///     was waiting for an answer when S.A.K. closed, judged again on resume).
/// The lead-in is a fixed sentence from a table, never caller text, so nothing a caller passes
/// can sit outside the untrusted frame.

#include "sak/ai/openai_response_types.h"

#include <QString>
#include <QVector>

#include <cstdint>

namespace sak::ai {

enum class AiHostCallDelivery : std::uint8_t {
    HostNote,
    FunctionOutput,
};

/// The fixed host sentence before a note's frame.
enum class AiHostCallLeadIn : std::uint8_t {
    None,
    AttachedWorkflow,
    DismissedQuestion,
};

struct AiHostCall {
    OpenAIFunctionCall call;
    AiHostCallDelivery delivery{AiHostCallDelivery::HostNote};
    AiHostCallLeadIn lead_in{AiHostCallLeadIn::None};
};

/// A settled HostNote call, as the first request renders it.
struct AiHostNote {
    AiHostCallLeadIn lead_in{AiHostCallLeadIn::None};
    QString tool;
    QString call_id;
    QString output;
};

}  // namespace sak::ai
