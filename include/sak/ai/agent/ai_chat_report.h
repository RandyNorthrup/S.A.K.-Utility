// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_chat_report.h
/// @brief The chat's Report export (owner ruling 2026-11-27): the open chat's item log, its
/// approval cards and its files, as an AI session report (ai_report_render.h) in HTML, Markdown
/// or plain text.
///
/// The report is written only into the chat's own reports folder, by the store's link-refusing
/// writer (ConversationStore::writeArtifactFile): no caller names a path, so nothing a page sends
/// can place a file anywhere else. A copy elsewhere is the host's native "Save a copy..." dialog,
/// which only the user starts.
///
/// Every string is redacted as it is added and again as it is rendered.

#include "sak/ai/ai_report_render.h"

#include <QLatin1StringView>
#include <QString>

#include <expected>

namespace sak::ai {

class ConversationStore;

inline constexpr QLatin1StringView kAiChatReportNoChat{"No chat is open to report on."};
inline constexpr QLatin1StringView kAiChatReportWaitForTurn{
    "Wait for the current turn to finish, then export the report."};
/// A compaction rewrites the chain the report reads: an export waits for it.
inline constexpr QLatin1StringView kAiChatReportWaitForCompaction{
    "Wait for the chat to finish compacting, then export the report."};
inline constexpr QLatin1StringView kAiChatReportNothingYet{
    "There is nothing in this chat to report yet. Send a message first."};
/// The evidence note a chat with reasoning rows gets: the report never copies them.
inline constexpr QLatin1StringView kAiChatReportReasoningLeftOut{
    "The model's reasoning summaries are left out of this report."};

/// The report of the store's open chat. @p report_path is where it will be written (the report
/// directory it names, and the file left out of the chat's files). Refused when no chat is open,
/// the chat holds no message yet, or its item log cannot be read; an approval log read in part
/// is named in the report's warnings, as the panel's report does.
[[nodiscard]] std::expected<AiReportData, QString> aiBuildChatReport(const ConversationStore& store,
                                                                     const QString& report_path);

/// Builds and renders the open chat's report and writes it as a new stamped file in the chat's
/// reports folder. Returns the file's path, or why it was not written.
[[nodiscard]] std::expected<QString, QString> aiWriteChatReport(const ConversationStore& store,
                                                                AiReportFormat format);

inline constexpr QLatin1StringView kAiChatReportArgumentsRefused{
    "A report is written as HTML, Markdown or plain text: type /report, /report md or /report "
    "txt. It is saved in this chat's reports folder; use Save a copy to put it anywhere else."};

/// The format the page's /report command names: nothing or "html", "md" or "markdown", "txt",
/// "text" or "plain" (any case). Anything else -- a path above all -- is refused: the page never
/// says where a report goes.
[[nodiscard]] std::expected<AiReportFormat, QString> aiChatReportFormatFromArguments(
    const QString& arguments_text);

/// The host's "Save a copy...": copies the report at @p report_path, byte for byte, to
/// @p destination, the path the user picked in the native save dialog. Written without
/// following a link at the name or its folder and published by a rename (aiWriteReportText's
/// rule). Only the host calls it, with a path from that dialog; nothing a page sends reaches it.
[[nodiscard]] std::expected<void, QString> aiSaveReportCopy(const QString& report_path,
                                                            const QString& destination);

}  // namespace sak::ai
