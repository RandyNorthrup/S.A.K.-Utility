// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_conversation_files.h
/// @brief The chat folder's context list file and its read cap, shared by ConversationStore's
/// translation units (ai_conversation_store.cpp and ai_conversation_context_records.cpp).

#include <QtGlobal>

namespace sak::ai::conversation_files {

/// The chat's context list (attachments and instruction files): the old panel's file of record.
inline constexpr auto kContextFile = "context.jsonl";
/// The most of context.jsonl a chat reads back.
inline constexpr qint64 kMaxContextJsonlBytes = 8LL * 1024LL * 1024LL;

}  // namespace sak::ai::conversation_files
