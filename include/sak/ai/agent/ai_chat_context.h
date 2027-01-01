// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_turn_history.h"
#include "sak/ai/openai_response_types.h"
#include "sak/layout_constants.h"

#include <QByteArray>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

/// @file ai_chat_context.h
/// @brief One chat's context: the files and pictures the technician attached to it, and the
/// instruction files that guide it (the AI Assistant's context chips, ported to the turn engine).
///
/// The list lives in the chat's own folder, in context.jsonl, the file the AI Assistant has always
/// written (kind, label, path, size_bytes; this store adds id, mime, added and after_turn, the
/// chat's last finished turn when the row was written), so an old chat's context comes back when it
/// is opened. A row whose kind is "Removed" takes an item back out.
///
/// What reaches the model:
///   - a message's attached items, as that request's attachments (buildAttachments): a picture as
///     a data URL, a PDF as file data, a text file inlined (cut at kAiChatContextTextBytes) and
///     framed as untrusted data, any other file described by name, type and size, never its bytes;
///   - every Instruction item's text, every turn, as the prompt's context notes (contextNotes),
///     which the assembler sends as untrusted user context, never as instructions.
///
/// SECURITY: a path enters this store only from the host: a native file dialog the technician
/// drives, or a picture the technician pasted, which the host writes into the chat's folder itself
/// (addPastedImage). The chat page never supplies a path, and the model can never attach a file:
/// nothing in the tool runner, the tool scheduler, the session's tools or a model reply holds this
/// store, and it has no tool-facing entry point.
///
/// GUI thread only.

namespace sak::ai {

class ConversationStore;

/// The largest file a chat attaches (the AI Assistant's cap).
inline constexpr qint64 kAiChatContextMaxFileBytes = 50LL * sak::kBytesPerMB;
/// How much of a text file or an instruction file is sent; the rest is cut, and marked as cut.
inline constexpr qint64 kAiChatContextTextBytes = 512LL * sak::kBytesPerKB;

enum class AiChatContextKind : std::uint8_t {
    /// A text file (inlined) or any other file (described).
    File,
    Image,
    Pdf,
    /// A Markdown instruction file: its text guides every turn of the chat.
    Instruction,
};

struct AiChatContextItem {
    QString id;
    AiChatContextKind kind{AiChatContextKind::File};
    /// The file's name and size ("setup.log (12 KB)"), as the AI Assistant labeled a chip.
    QString label;
    QString path;
    QString mime;
    qint64 size{0};
    /// When it was attached (UTC); invalid for a row an older AI Assistant wrote.
    QDateTime added;

    bool operator==(const AiChatContextItem&) const = default;
};

/// Whether a file may be attached from @p path: the host's allowed roots, checked with every link
/// on the way followed (sak::no_follow::pathWithinRoot), so a link that leads out of them refuses.
using AiChatPathAllowed = std::function<bool(const QString& path)>;

/// The last finished turn of the chat @p chat_id, as a fork or a rewind cuts at it
/// (aiFinishedTurns); empty before its first; or why it cannot be read.
using AiChatLastFinishedTurn =
    std::function<std::expected<QString, QString>(const QString& chat_id)>;

struct AiChatContextDeps {
    /// The chat's store: the open chat's folder, and context.jsonl through it. Required.
    std::shared_ptr<ConversationStore> store;
    /// Asked about the path as given and about where the opened file really is; both must pass.
    /// Required.
    AiChatPathAllowed path_allowed;
    /// Ids for new items; empty: UUIDs.
    std::function<QString()> new_id;
    /// Stamped on every row this store writes (after_turn), so a fork or a rewind keeps exactly
    /// the rows written before its cut. Required: a row whose turn cannot be read is not written.
    AiChatLastFinishedTurn last_finished_turn;
};

/// Whether @p mime is a picture a model is sent as one (PNG, JPEG, WebP, GIF).
[[nodiscard]] bool aiIsAttachableImageMime(const QString& mime);
/// Whether the file is text a model is sent inline: a text/ type, or a log, script, data or
/// source file by its suffix.
[[nodiscard]] bool aiIsTextLikeFile(const QFileInfo& info, const QString& mime);
[[nodiscard]] bool aiIsPdfFile(const QFileInfo& info, const QString& mime);
/// @p bytes as a data: URL of type @p mime (base64).
[[nodiscard]] QString aiDataUrlForBytes(const QString& mime, const QByteArray& bytes);

/// The context.jsonl kind of @p kind ("Text", "Image", "Document", "Instruction": the AI
/// Assistant's own words).
[[nodiscard]] QString aiChatContextKindRecordName(AiChatContextKind kind);
/// The kind an AI Assistant context.jsonl row names; nullopt for a row this store does not bring
/// back (a "Removed" row, or a kind it never wrote).
[[nodiscard]] std::optional<AiChatContextKind> aiChatContextKindFromRecord(const QString& name);

/// The context.jsonl @p rows a copy cut after @p kept_turns keeps, in file order: those written
/// before the cut (after_turn empty, or one of @p kept_turns). A row with no after_turn, which
/// only an old AI Assistant chat has, is kept. Empty @p kept_turns: a rewind before the first
/// message. Replayed, they leave the chat's items at the cut.
[[nodiscard]] QVector<QJsonObject> aiChatContextRowsAtCut(const QVector<QJsonObject>& rows,
                                                          const QStringList& kept_turns);

/// A fork's or a rewind's copy of the chat's context (H6's copy_context hook, run while
/// @p new_chat_id is the store's open chat, before the copy is marked complete): the source's
/// context.jsonl rows at the cut (aiChatContextRowsAtCut), read only, written to the NEW chat's
/// context.jsonl. A pasted picture (a file in the source chat's own folder) is copied into the
/// new chat's folder (sak::no_follow::copyFileInto, NoReplace) and its rows point there, its id
/// kept; a file the technician picked elsewhere keeps its path. The source is never written.
[[nodiscard]] std::expected<void, QString> aiCopyChatContext(ConversationStore& store,
                                                             const QString& source_chat_id,
                                                             const QString& new_chat_id,
                                                             const QStringList& kept_turns);

class AiChatContextStore {
public:
    explicit AiChatContextStore(AiChatContextDeps deps);

    /// Points the store at the chat @p chat_id and reads its context.jsonl (none yet: an empty
    /// list). Refused, with the list left empty, for no chat or a file that cannot be read. Only
    /// while @p chat_id is the conversation store's open chat can anything be attached to it.
    [[nodiscard]] std::expected<void, QString> openChat(const QString& chat_id);
    /// The chat the list belongs to; empty before openChat.
    [[nodiscard]] const QString& chatId() const noexcept { return m_chat_id; }

    /// Attaches the file at @p path to the chat: checked (an absolute path to a regular file, the
    /// allowed roots as given and as really opened, kAiChatContextMaxFileBytes; an Instruction is a
    /// .md file with text in it; an Image or Pdf hint must be one), recorded in context.jsonl, and
    /// returned. A file the chat already holds as that kind is returned as it is.
    ///
    /// CONTRACT: the caller is the host, and @p path came from a native file dialog the technician
    /// drove, or from addPastedImage. Never a path string from the chat page, a tool's arguments,
    /// a tool's output or a model reply: nothing on those routes may hold this store.
    [[nodiscard]] std::expected<AiChatContextItem, QString> add(const QString& path,
                                                                AiChatContextKind hint);
    /// A picture the technician pasted: the host's own bytes, written as a new file into the
    /// chat's own attachments folder (never through a link), then add()ed as an Image. Its type
    /// is read from its magic bytes (sak::imageMimeFromMagic), never taken from the page: a PNG,
    /// JPEG, WebP or GIF is taken; a BMP or anything else is refused.
    [[nodiscard]] std::expected<AiChatContextItem, QString> addPastedImage(const QByteArray& bytes);
    /// Takes @p id out of the chat (a "Removed" row in context.jsonl).
    [[nodiscard]] std::expected<void, QString> remove(const QString& id);

    [[nodiscard]] const QList<AiChatContextItem>& list() const noexcept { return m_items; }
    [[nodiscard]] std::optional<AiChatContextItem> item(const QString& id) const;
    /// Whether the chat holds every one of @p ids, or the first it does not hold.
    [[nodiscard]] std::expected<void, QString> holds(const QStringList& ids) const;

    /// The request attachments of @p ids, in order (see the file comment). An Instruction id adds
    /// nothing here: its text is in contextNotes() already. Refused, with the reason, for an id
    /// this chat does not hold or a file that can no longer be read as it was attached.
    [[nodiscard]] std::expected<QVector<OpenAIInputAttachment>, QString> buildAttachments(
        const QStringList& ids) const;
    /// The turns.jsonl rows of @p ids: one reference per file (kind, label, path), never bytes.
    [[nodiscard]] QVector<TurnItem> references(const QStringList& ids) const;
    /// Every Instruction item's text (each cut at kAiChatContextTextBytes), joined under a fixed
    /// lead-in; empty when the chat has none. Refused when one can no longer be read.
    [[nodiscard]] std::expected<QString, QString> contextNotes() const;

private:
    [[nodiscard]] QString newId() const;
    /// Why nothing can be written to the chat now (no chat, or another one is open); empty: it can.
    [[nodiscard]] QString notOpenReason() const;
    [[nodiscard]] std::optional<AiChatContextItem> held(const QString& path,
                                                        AiChatContextKind kind) const;
    [[nodiscard]] std::expected<void, QString> record(const AiChatContextItem& item,
                                                      const QString& kind_name);
    [[nodiscard]] std::expected<OpenAIInputAttachment, QString> attachmentFor(
        const AiChatContextItem& item) const;
    [[nodiscard]] std::expected<QString, QString> instructionText(
        const AiChatContextItem& item) const;

    AiChatContextDeps m_deps;
    QString m_chat_id;
    QList<AiChatContextItem> m_items;
};

}  // namespace sak::ai
