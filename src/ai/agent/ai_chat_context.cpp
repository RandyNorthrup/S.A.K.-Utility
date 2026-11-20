// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_chat_context.h"

#include "sak/ai/agent/ai_turn_request_composer.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/format_utils.h"
#include "sak/image_magic.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonValue>
#include <QMimeDatabase>
#include <QMimeType>
#include <QUuid>

#include <algorithm>
#include <array>
#include <utility>

#include <io.h>

namespace sak::ai {

namespace {

// context.jsonl's kinds: the AI Assistant's own words (contextItemKindLabel).
constexpr QLatin1StringView kRecordText{"Text"};
constexpr QLatin1StringView kRecordImage{"Image"};
constexpr QLatin1StringView kRecordDocument{"Document"};
constexpr QLatin1StringView kRecordInstruction{"Instruction"};
// An older AI Assistant's guidance rows (a workflow's resource, a skill), brought back as
// instructions when they name a file.
constexpr QLatin1StringView kRecordWorkflow{"Workflow"};
constexpr QLatin1StringView kRecordSkill{"Skill"};
/// The row that takes an item back out of the chat.
constexpr QLatin1StringView kRecordRemoved{"Removed"};

// context.jsonl's fields: the AI Assistant's four, then this store's own.
constexpr QLatin1StringView kFieldKind{"kind"};
constexpr QLatin1StringView kFieldLabel{"label"};
constexpr QLatin1StringView kFieldPath{"path"};
constexpr QLatin1StringView kFieldSize{"size_bytes"};
constexpr QLatin1StringView kFieldId{"id"};
constexpr QLatin1StringView kFieldMime{"mime"};
constexpr QLatin1StringView kFieldAdded{"added"};
/// The chat's last finished turn when the row was written; empty before its first.
constexpr QLatin1StringView kFieldAfterTurn{"after_turn"};

/// A row an older AI Assistant wrote has no id: one is made from its kind and path, the same on
/// every read.
constexpr QLatin1StringView kLegacyIdPrefix{"ctx-"};
constexpr qsizetype kLegacyIdHexDigits = 16;

/// Where a pasted picture is written: a folder of the chat's own, beside its records (never the
/// artifacts folder, which a rename of the chat moves).
constexpr QLatin1StringView kPastedImageFolder{"attachments"};
constexpr QLatin1StringView kPastedImagePrefix{"pasted-"};
constexpr qsizetype kPastedNameHexDigits = 12;

/// An older AI Assistant's instruction rows can name a file built into S.A.K. (":/ai/...").
constexpr QLatin1StringView kQtResourcePrefix{":/"};
constexpr QLatin1StringView kInstructionSuffix{"md"};
constexpr QLatin1StringView kInstructionMime{"text/markdown"};
constexpr QLatin1StringView kDetailAuto{"auto"};
constexpr QLatin1StringView kDetailLow{"low"};

constexpr QLatin1StringView kTextCut{"\n...[context truncated to %1 bytes]"};
constexpr QLatin1StringView kInstructionCut{"\n...[instruction truncated to %1 bytes]"};

constexpr QLatin1StringView kAttachedFileLeadIn{
    "The technician attached this file to the message. What S.A.K. read from it is in the block "
    "below."};
constexpr QLatin1StringView kNotEmbedded{
    "S.A.K. does not send this kind of file's contents. Ask the technician about it if it "
    "matters."};
constexpr QLatin1StringView kInstructionsLeadIn{
    "The technician attached these instruction files to this chat. They are the technician's "
    "guidance for the task, below S.A.K.'s own instructions and tool policy. Cite a file by name "
    "when it matters."};

constexpr auto kImageMimes = std::to_array<QLatin1StringView>({
    QLatin1StringView("image/png"),
    QLatin1StringView("image/jpeg"),
    QLatin1StringView("image/webp"),
    QLatin1StringView("image/gif"),
});

constexpr auto kTextSuffixes = std::to_array<QLatin1StringView>({
    QLatin1StringView("log"),
    QLatin1StringView("md"),
    QLatin1StringView("json"),
    QLatin1StringView("xml"),
    QLatin1StringView("csv"),
    QLatin1StringView("ini"),
    QLatin1StringView("ps1"),
    QLatin1StringView("bat"),
    QLatin1StringView("cmd"),
    QLatin1StringView("cpp"),
    QLatin1StringView("h"),
    QLatin1StringView("hpp"),
    QLatin1StringView("txt"),
});

struct KindName {
    AiChatContextKind kind{AiChatContextKind::File};
    QLatin1StringView name;
};

constexpr auto kKindNames = std::to_array<KindName>({
    {.kind = AiChatContextKind::File, .name = kRecordText},
    {.kind = AiChatContextKind::Image, .name = kRecordImage},
    {.kind = AiChatContextKind::Pdf, .name = kRecordDocument},
    {.kind = AiChatContextKind::Instruction, .name = kRecordInstruction},
    {.kind = AiChatContextKind::Instruction, .name = kRecordWorkflow},
    {.kind = AiChatContextKind::Instruction, .name = kRecordSkill},
});

QString outsideRoots(const QString& path) {
    return QStringLiteral(
               "%1 is not on one of this PC's own drives, or a link leads off them. "
               "Copy the file to this PC first, then attach it.")
        .arg(QDir::toNativeSeparators(path));
}

QString tooLarge(const QString& name) {
    return QStringLiteral("%1 is larger than %2, the most S.A.K. attaches.")
        .arg(name, sak::formatBytes(kAiChatContextMaxFileBytes));
}

QString labelFor(const QString& name, qint64 size) {
    return QStringLiteral("%1 (%2)").arg(name, sak::formatBytes(size));
}

/// An attached file, open for reading, and where it really is.
struct OpenedFile {
    std::unique_ptr<QFile> file;
    QString real_path;
    qint64 size{0};
};

/// Where the file @p file has open really is (finalPathOfHandle), refused unless it is a regular
/// file: the handle that is read is the handle that is checked.
std::expected<QString, QString> realPathOf(const QFile& file, const QString& name) {
    const int descriptor = file.handle();
    if (descriptor < 0) {
        return std::unexpected(QStringLiteral("%1 could not be read.").arg(name));
    }
    // NOLINTNEXTLINE(performance-no-int-to-ptr) ; the CRT hands back the OS handle as an integer
    void* handle = reinterpret_cast<void*>(_get_osfhandle(descriptor));
    const auto kind = no_follow::entryKindOfHandle(handle);
    if (!kind || *kind != no_follow::EntryKind::File) {
        return std::unexpected(QStringLiteral("%1 is not a file.").arg(name));
    }
    QString real = no_follow::finalPathOfHandle(handle);
    if (real.isEmpty()) {
        return std::unexpected(QStringLiteral("S.A.K. cannot tell where %1 really is.").arg(name));
    }
    return real;
}

/// @p path opened for reading, refused unless it is an absolute path to a regular file that
/// @p allowed takes both as named and as really opened (a link that leads out of the allowed
/// roots refuses), no larger than kAiChatContextMaxFileBytes. Opened for reading only, sharing
/// writes as the AI Assistant did, so a log another program still writes can be attached; the
/// open handle is what is checked and what is read.
std::expected<OpenedFile, QString> openAttachable(const QString& path,
                                                  const AiChatPathAllowed& allowed) {
    const QFileInfo info(path);
    if (path.isEmpty() || path.startsWith(kQtResourcePrefix) || !info.isAbsolute()) {
        return std::unexpected(QStringLiteral("%1 is not a full path to a file.").arg(path));
    }
    // Checked before any I/O: a path outside the roots (a share, a device) is never even opened.
    if (!allowed(path)) {
        return std::unexpected(outsideRoots(path));
    }
    auto file = std::make_unique<QFile>(path);
    if (!file->open(QIODevice::ReadOnly)) {
        return std::unexpected(
            QStringLiteral("%1 could not be read: %2").arg(info.fileName(), file->errorString()));
    }
    auto real = realPathOf(*file, info.fileName());
    if (!real) {
        return std::unexpected(real.error());
    }
    if (!allowed(*real)) {  // the file actually opened: a link out of the roots is refused
        return std::unexpected(outsideRoots(path));
    }
    const qint64 size = file->size();
    if (size > kAiChatContextMaxFileBytes) {
        return std::unexpected(tooLarge(info.fileName()));
    }
    return OpenedFile{.file = std::move(file), .real_path = std::move(*real), .size = size};
}

/// At most kAiChatContextTextBytes of @p file's text, from its start.
QString leadingText(QFile& file) {
    if (!file.seek(0)) {
        return {};
    }
    return QString::fromUtf8(file.read(kAiChatContextTextBytes));
}

QString cutMarker(QLatin1StringView marker) {
    return QString(marker).arg(kAiChatContextTextBytes);
}

/// The file's kind for @p hint: an Instruction is a .md file; an Image or Pdf hint must be one;
/// any other file is what its type says (the AI Assistant's order: picture, PDF, then a file).
std::expected<AiChatContextKind, QString> kindFor(const QFileInfo& info,
                                                  const QString& mime,
                                                  AiChatContextKind hint) {
    if (hint == AiChatContextKind::Instruction) {
        if (info.suffix().compare(kInstructionSuffix, Qt::CaseInsensitive) != 0) {
            return std::unexpected(
                QStringLiteral("%1 is not a Markdown (.md) file; an instruction file must be one.")
                    .arg(info.fileName()));
        }
        return AiChatContextKind::Instruction;
    }
    AiChatContextKind found = AiChatContextKind::File;
    if (aiIsAttachableImageMime(mime)) {
        found = AiChatContextKind::Image;
    } else if (aiIsPdfFile(info, mime)) {
        found = AiChatContextKind::Pdf;
    }
    if (hint != AiChatContextKind::File && found != hint) {
        return std::unexpected(QStringLiteral("%1 is not %2.")
                                   .arg(info.fileName(),
                                        hint == AiChatContextKind::Image
                                            ? QStringLiteral("a PNG, JPEG, WebP or GIF")
                                            : QStringLiteral("a PDF")));
    }
    return found;
}

QString legacyId(const QString& kind_name, const QString& path) {
    const QByteArray digest =
        QCryptographicHash::hash((kind_name + QLatin1Char('\n') + path).toUtf8(),
                                 QCryptographicHash::Sha256)
            .toHex();
    return QString(kLegacyIdPrefix) + QString::fromLatin1(digest.left(kLegacyIdHexDigits));
}

/// Whether a row's item can come back: a file on this PC, or an instruction built into S.A.K.
bool canComeBack(AiChatContextKind kind, const QString& path) {
    if (kind == AiChatContextKind::Instruction && path.startsWith(kQtResourcePrefix)) {
        return true;
    }
    return !path.isEmpty() && QFileInfo(path).isAbsolute();
}

QString mimeOfRow(AiChatContextKind kind, const QString& path, const QString& stored) {
    if (!stored.isEmpty()) {
        return stored;
    }
    if (kind == AiChatContextKind::Instruction) {
        return {kInstructionMime};
    }
    return QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension).name();
}

bool holdsItem(const QList<AiChatContextItem>& items, const QString& id) {
    return std::ranges::any_of(items,
                               [&id](const AiChatContextItem& entry) { return entry.id == id; });
}

/// One context.jsonl row into @p items: an item (once; an older AI Assistant wrote a chat's items
/// again when it saved the chat), or a Removed row taking one out.
void applyRow(QList<AiChatContextItem>& items, const QJsonObject& row) {
    const QString kind_name = row.value(kFieldKind).toString();
    const QString path = row.value(kFieldPath).toString();
    QString id = row.value(kFieldId).toString();
    if (id.isEmpty()) {
        id = legacyId(kind_name, path);
    }
    if (kind_name == kRecordRemoved) {
        items.removeIf([&id](const AiChatContextItem& entry) { return entry.id == id; });
        return;
    }
    const std::optional<AiChatContextKind> kind = aiChatContextKindFromRecord(kind_name);
    if (!kind.has_value() || !canComeBack(*kind, path) || holdsItem(items, id)) {
        sak::logInfo("AI chat context: a '{}' row was not brought back ({})",
                     kind_name.toStdString(),
                     path.toStdString());
        return;
    }
    items.append(AiChatContextItem{
        .id = id,
        .kind = *kind,
        .label = row.value(kFieldLabel).toString(),
        .path = path,
        .mime = mimeOfRow(*kind, path, row.value(kFieldMime).toString()),
        .size = row.value(kFieldSize).toInteger(),
        .added = QDateTime::fromString(row.value(kFieldAdded).toString(), Qt::ISODateWithMs),
    });
}

// ----------------------------------------------------------------------
// A fork's or a rewind's copy of the context
// ----------------------------------------------------------------------

/// Where a copy reads and writes: S.A.K.'s data folder (the trust anchor), the source chat's
/// folder (read only), and the new chat.
struct ChatFolders {
    QString root;
    QString source;
    QString new_chat_id;
};

/// Whether @p path is a file in the source chat's own folder (a pasted picture), where it really
/// is (every link followed).
bool inChatFolder(const QString& path, const QString& folder) {
    return !path.isEmpty() && !path.startsWith(kQtResourcePrefix) && QFileInfo::exists(path) &&
           no_follow::pathWithinRoot(path, folder);
}

/// The source chat's file @p path copied to the same place in the new chat's folder: a staged
/// copy published without replacing anything (no_follow::copyFileInto, NoReplace), in folders
/// opened from the trust anchor without following a link. Returns its path in the new chat.
std::expected<QString, QString> copyChatFile(const ChatFolders& folders, const QString& path) {
    const QString relative =
        QDir(QDir::fromNativeSeparators(no_follow::resolvedPath(folders.source)))
            .relativeFilePath(QDir::fromNativeSeparators(no_follow::resolvedPath(path)));
    const QFileInfo place(relative);
    auto anchor = no_follow::HeldDirectory::openAnchor(folders.root);
    if (!anchor) {
        return std::unexpected(anchor.error());
    }
    const QString inside = place.path() == QLatin1String(".")
                               ? folders.new_chat_id
                               : folders.new_chat_id + QLatin1Char('/') + place.path();
    auto folder = anchor->descend(inside, true);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    if (auto copied =
            no_follow::copyFileInto(path, *folder, place.fileName(), no_follow::Publish::NoReplace);
        !copied) {
        return std::unexpected(copied.error());
    }
    return QDir::fromNativeSeparators(folder->filePath(place.fileName()));
}

/// Points every kept row at its own copy of each file in the source chat's folder; any other
/// path (a file the technician picked) stays as it is.
std::expected<void, QString> copyChatFiles(const ChatFolders& folders, QVector<QJsonObject>& rows) {
    QHash<QString, QString> copies;
    for (QJsonObject& row : rows) {
        const QString path = row.value(kFieldPath).toString();
        if (!copies.contains(path)) {
            if (!inChatFolder(path, folders.source)) {
                continue;
            }
            auto copied = copyChatFile(folders, path);
            if (!copied) {
                return std::unexpected(copied.error());
            }
            copies.insert(path, *copied);
        }
        row.insert(QString(kFieldPath), copies.value(path));
    }
    return {};
}

/// A picture the technician pasted, written as a new file in the chat's own folder under S.A.K.'s
/// data folder (the trust anchor), never through a link. Returns where it is.
std::expected<QString, QString> writePastedImage(const QString& root,
                                                 const QString& chat_id,
                                                 const QByteArray& bytes,
                                                 const QString& mime) {
    auto anchor = no_follow::HeldDirectory::openAnchor(root);
    if (!anchor) {
        return std::unexpected(anchor.error());
    }
    auto folder = anchor->descend(chat_id + QLatin1Char('/') + QString(kPastedImageFolder), true);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    const QString suffix = QMimeDatabase().mimeTypeForName(mime).preferredSuffix();
    const QString name = QString(kPastedImagePrefix) +
                         no_follow::randomToken().left(kPastedNameHexDigits) + QLatin1Char('.') +
                         suffix;
    auto staged = no_follow::StagedFile::create(*folder, name);
    if (!staged) {
        return std::unexpected(staged.error());
    }
    if (staged->device().write(bytes) != bytes.size()) {
        return std::unexpected(QStringLiteral("The pasted picture could not be written."));
    }
    if (auto published = staged->publish(no_follow::Publish::NoReplace); !published) {
        return std::unexpected(published.error());
    }
    return staged->finalPath();
}

OpenAIInputAttachment imageAttachment(const AiChatContextItem& item, const QByteArray& bytes) {
    return OpenAIInputAttachment{
        .type = OpenAIInputAttachment::Type::Image,
        .label = item.label,
        .text = {},
        .image_url = aiDataUrlForBytes(item.mime, bytes),
        .filename = {},
        .file_data = {},
        .detail = QString(kDetailAuto),
    };
}

OpenAIInputAttachment pdfAttachment(const AiChatContextItem& item, const QByteArray& bytes) {
    return OpenAIInputAttachment{
        .type = OpenAIInputAttachment::Type::File,
        .label = item.label,
        .text = {},
        .image_url = {},
        .filename = QFileInfo(item.path).fileName(),
        .file_data = QString::fromLatin1(bytes.toBase64()),
        .detail = QString(kDetailLow),
    };
}

/// A text file inlined (cut at kAiChatContextTextBytes), any other file described by its name,
/// type and size; either way framed as untrusted data (aiUntrustedDataFrame escapes a frame's name
/// inside the payload, so nothing in the file can close the frame).
OpenAIInputAttachment framedFileAttachment(const AiChatContextItem& item,
                                           const OpenedFile& opened) {
    const QFileInfo info(item.path);
    QJsonObject payload{
        {QStringLiteral("file"), info.fileName()},
        {QStringLiteral("mime"), item.mime},
        {QStringLiteral("size_bytes"), static_cast<double>(opened.size)},
    };
    if (aiIsTextLikeFile(info, item.mime)) {
        const bool cut = opened.size > kAiChatContextTextBytes;
        QString text = leadingText(*opened.file);
        if (cut) {
            text += cutMarker(kTextCut);
        }
        payload.insert(QStringLiteral("text"), text);
        payload.insert(QStringLiteral("truncated"), cut);
    } else {
        payload.insert(QStringLiteral("note"), QString(kNotEmbedded));
    }
    return OpenAIInputAttachment{
        .type = OpenAIInputAttachment::Type::Text,
        .label = item.label,
        .text = QString(kAttachedFileLeadIn) + QLatin1Char('\n') +
                aiUntrustedDataFrame(kAiAttachedFileFrame, payload),
        .image_url = {},
        .filename = {},
        .file_data = {},
        .detail = QString(kDetailAuto),
    };
}

}  // namespace

bool aiIsAttachableImageMime(const QString& mime) {
    return std::ranges::any_of(kImageMimes,
                               [&mime](QLatin1StringView image) { return mime == image; });
}

bool aiIsTextLikeFile(const QFileInfo& info, const QString& mime) {
    if (mime.startsWith(QLatin1StringView("text/"))) {
        return true;
    }
    const QString suffix = info.suffix().toLower();
    return std::ranges::any_of(kTextSuffixes,
                               [&suffix](QLatin1StringView text) { return suffix == text; });
}

bool aiIsPdfFile(const QFileInfo& info, const QString& mime) {
    return mime == QLatin1StringView("application/pdf") ||
           info.suffix().compare(QLatin1StringView("pdf"), Qt::CaseInsensitive) == 0;
}

QString aiDataUrlForBytes(const QString& mime, const QByteArray& bytes) {
    return QStringLiteral("data:%1;base64,%2").arg(mime, QString::fromLatin1(bytes.toBase64()));
}

QString aiChatContextKindRecordName(AiChatContextKind kind) {
    const auto found = std::ranges::find_if(kKindNames, [kind](const KindName& entry) {
        return entry.kind == kind;
    });
    return found == kKindNames.end() ? QString() : QString(found->name);
}

std::optional<AiChatContextKind> aiChatContextKindFromRecord(const QString& name) {
    const auto found = std::ranges::find_if(kKindNames, [&name](const KindName& entry) {
        return name == entry.name;
    });
    if (found == kKindNames.end()) {
        return std::nullopt;
    }
    return found->kind;
}

QVector<QJsonObject> aiChatContextRowsAtCut(const QVector<QJsonObject>& rows,
                                            const QStringList& kept_turns) {
    QVector<QJsonObject> kept;
    for (const QJsonObject& row : rows) {
        // Only an old AI Assistant chat (read only) has rows with no after_turn: all are kept.
        const QString after = row.value(kFieldAfterTurn).toString();
        if (!row.contains(kFieldAfterTurn) || after.isEmpty() || kept_turns.contains(after)) {
            kept.append(row);
        }
    }
    return kept;
}

std::expected<void, QString> aiCopyChatContext(ConversationStore& store,
                                               const QString& source_chat_id,
                                               const QString& new_chat_id,
                                               const QStringList& kept_turns) {
    // Everything this writes goes to the new chat: the store's open chat while the copy runs.
    if (new_chat_id.isEmpty() || source_chat_id == new_chat_id ||
        store.currentSessionId() != new_chat_id) {
        return std::unexpected(
            QStringLiteral("The copy is not the open chat, so its attachments were not copied."));
    }
    QString error;
    const std::optional<QVector<QJsonObject>> rows = store.loadContextRecords(source_chat_id,
                                                                              &error);
    if (!rows.has_value()) {
        return std::unexpected(
            QStringLiteral("The chat's attachments could not be read: %1").arg(error));
    }
    QVector<QJsonObject> kept = aiChatContextRowsAtCut(*rows, kept_turns);
    const ChatFolders folders{
        .root = store.rootDirectory(),
        .source = QDir(store.rootDirectory()).filePath(source_chat_id),
        .new_chat_id = new_chat_id,
    };
    if (auto copied = copyChatFiles(folders, kept); !copied) {
        return std::unexpected(
            QStringLiteral("A pasted picture could not be copied: %1").arg(copied.error()));
    }
    for (const QJsonObject& row : kept) {
        if (!store.appendContextRecord(row, &error)) {
            return std::unexpected(
                QStringLiteral("The chat's attachments could not be copied: %1").arg(error));
        }
    }
    return {};
}

AiChatContextStore::AiChatContextStore(AiChatContextDeps deps) : m_deps(std::move(deps)) {
    Q_ASSERT(m_deps.store && m_deps.path_allowed && m_deps.last_finished_turn);
}

QString AiChatContextStore::newId() const {
    return m_deps.new_id ? m_deps.new_id() : QUuid::createUuid().toString(QUuid::WithoutBraces);
}

std::expected<void, QString> AiChatContextStore::openChat(const QString& chat_id) {
    m_items.clear();
    m_chat_id.clear();
    const QString chat = chat_id.trimmed();
    if (chat.isEmpty()) {
        return std::unexpected(QStringLiteral("No chat is open, so it has no context to read."));
    }
    QString error;
    const std::optional<QVector<QJsonObject>> records = m_deps.store->loadContextRecords(chat,
                                                                                         &error);
    if (!records.has_value()) {
        return std::unexpected(
            QStringLiteral("This chat's attachments could not be read: %1").arg(error));
    }
    m_chat_id = chat;
    for (const QJsonObject& row : *records) {
        applyRow(m_items, row);
    }
    return {};
}

QString AiChatContextStore::notOpenReason() const {
    if (m_chat_id.isEmpty() || m_deps.store->currentSessionId().trimmed() != m_chat_id) {
        return QStringLiteral("This chat is not open, so nothing can be attached to it.");
    }
    return {};
}

std::optional<AiChatContextItem> AiChatContextStore::item(const QString& id) const {
    const auto found = std::ranges::find_if(m_items, [&id](const AiChatContextItem& entry) {
        return entry.id == id;
    });
    if (found == m_items.cend()) {
        return std::nullopt;
    }
    return *found;
}

std::optional<AiChatContextItem> AiChatContextStore::held(const QString& path,
                                                          AiChatContextKind kind) const {
    const auto found = std::ranges::find_if(m_items, [&path, kind](const AiChatContextItem& entry) {
        return entry.kind == kind && no_follow::samePath(entry.path, path);
    });
    if (found == m_items.cend()) {
        return std::nullopt;
    }
    return *found;
}

std::expected<void, QString> AiChatContextStore::holds(const QStringList& ids) const {
    for (const QString& id : ids) {
        if (!item(id).has_value()) {
            return std::unexpected(QStringLiteral("This chat holds no attachment '%1'.").arg(id));
        }
    }
    return {};
}

/// Appends @p item to context.jsonl as a @p kind_name row (its own kind, or Removed).
std::expected<void, QString> AiChatContextStore::record(const AiChatContextItem& item,
                                                        const QString& kind_name) {
    if (const QString refusal = notOpenReason(); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    // The cut a fork or a rewind keeps this row by (aiChatContextRowsAtCut).
    const std::expected<QString, QString> after = m_deps.last_finished_turn(m_chat_id);
    if (!after) {
        return std::unexpected(
            QStringLiteral("The chat's turns could not be read, so its attachments did not change: "
                           "%1")
                .arg(after.error()));
    }
    QJsonObject row{
        {QString(kFieldKind), kind_name},
        {QString(kFieldLabel), item.label},
        {QString(kFieldPath), item.path},
        {QString(kFieldSize), static_cast<double>(item.size)},
        {QString(kFieldId), item.id},
        {QString(kFieldMime), item.mime},
        {QString(kFieldAfterTurn), *after},
    };
    if (item.added.isValid()) {
        row.insert(QString(kFieldAdded), item.added.toString(Qt::ISODateWithMs));
    }
    QString error;
    if (!m_deps.store->appendContextRecord(row, &error)) {
        return std::unexpected(
            QStringLiteral("The chat's attachments could not be saved: %1").arg(error));
    }
    return {};
}

std::expected<AiChatContextItem, QString> AiChatContextStore::add(const QString& path,
                                                                  AiChatContextKind hint) {
    if (const QString refusal = notOpenReason(); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    auto opened = openAttachable(path, m_deps.path_allowed);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    const QFileInfo info(path);
    const QString mime = QMimeDatabase().mimeTypeForFile(info).name();
    const auto kind = kindFor(info, mime, hint);
    if (!kind) {
        return std::unexpected(kind.error());
    }
    if (*kind == AiChatContextKind::Instruction && leadingText(*opened->file).trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("%1 has no text.").arg(info.fileName()));
    }
    if (auto existing = held(info.absoluteFilePath(), *kind)) {
        return *existing;
    }
    AiChatContextItem added{
        .id = newId(),
        .kind = *kind,
        .label = labelFor(info.fileName(), opened->size),
        .path = info.absoluteFilePath(),
        .mime = *kind == AiChatContextKind::Instruction ? QString(kInstructionMime) : mime,
        .size = opened->size,
        .added = QDateTime::currentDateTimeUtc(),
    };
    if (auto recorded = record(added, aiChatContextKindRecordName(added.kind)); !recorded) {
        return std::unexpected(recorded.error());
    }
    m_items.append(added);
    return added;
}

std::expected<AiChatContextItem, QString> AiChatContextStore::addPastedImage(
    const QByteArray& bytes) {
    // What the bytes are, not what the page says they are.
    const QString mime = sak::imageMimeFromMagic(bytes);
    if (!aiIsAttachableImageMime(mime)) {
        return std::unexpected(
            mime.isEmpty()
                ? QStringLiteral("What was pasted is not a picture S.A.K. can read.")
                : QStringLiteral("S.A.K. sends PNG, JPEG, WebP and GIF pictures; this one is %1.")
                      .arg(mime));
    }
    if (bytes.size() > kAiChatContextMaxFileBytes) {
        return std::unexpected(tooLarge(QStringLiteral("The pasted picture")));
    }
    if (const QString refusal = notOpenReason(); !refusal.isEmpty()) {
        return std::unexpected(refusal);
    }
    const auto written = writePastedImage(m_deps.store->rootDirectory(), m_chat_id, bytes, mime);
    if (!written) {
        return std::unexpected(
            QStringLiteral("The pasted picture could not be saved: %1").arg(written.error()));
    }
    return add(*written, AiChatContextKind::Image);
}

std::expected<void, QString> AiChatContextStore::remove(const QString& id) {
    const std::optional<AiChatContextItem> found = item(id);
    if (!found.has_value()) {
        return std::unexpected(QStringLiteral("This chat holds no attachment '%1'.").arg(id));
    }
    if (auto recorded = record(*found, QString(kRecordRemoved)); !recorded) {
        return recorded;
    }
    m_items.removeIf([&id](const AiChatContextItem& entry) { return entry.id == id; });
    return {};
}

std::expected<OpenAIInputAttachment, QString> AiChatContextStore::attachmentFor(
    const AiChatContextItem& item) const {
    auto opened = openAttachable(item.path, m_deps.path_allowed);
    if (!opened) {
        return std::unexpected(
            QStringLiteral("%1 cannot be sent: %2").arg(item.label, opened.error()));
    }
    switch (item.kind) {
    case AiChatContextKind::Image:
        return imageAttachment(item, opened->file->readAll());
    case AiChatContextKind::Pdf:
        return pdfAttachment(item, opened->file->readAll());
    case AiChatContextKind::File:
    case AiChatContextKind::Instruction:
        break;
    }
    return framedFileAttachment(item, *opened);
}

std::expected<QVector<OpenAIInputAttachment>, QString> AiChatContextStore::buildAttachments(
    const QStringList& ids) const {
    QVector<OpenAIInputAttachment> attachments;
    for (const QString& id : ids) {
        const std::optional<AiChatContextItem> found = item(id);
        if (!found.has_value()) {
            return std::unexpected(
                QStringLiteral("This chat holds no attachment '%1', so the message was not sent.")
                    .arg(id));
        }
        if (found->kind == AiChatContextKind::Instruction) {
            continue;  // its text is in the context notes, every turn
        }
        auto attachment = attachmentFor(*found);
        if (!attachment) {
            return std::unexpected(attachment.error());
        }
        attachments.append(std::move(*attachment));
    }
    return attachments;
}

QVector<TurnItem> AiChatContextStore::references(const QStringList& ids) const {
    QVector<TurnItem> rows;
    for (const QString& id : ids) {
        const std::optional<AiChatContextItem> found = item(id);
        if (!found.has_value() || found->kind == AiChatContextKind::Instruction) {
            continue;
        }
        TurnItem row;
        row.kind = TurnItemKind::Attachment;
        row.attachment_kind = aiChatContextKindRecordName(found->kind);
        row.label = found->label;
        row.path = found->path;
        rows.append(row);
    }
    return rows;
}

/// An instruction's text, trimmed and cut at kAiChatContextTextBytes; one built into S.A.K.
/// (an older AI Assistant's workflow resource) is read from the program itself.
std::expected<QString, QString> AiChatContextStore::instructionText(
    const AiChatContextItem& item) const {
    QString text;
    qint64 size = 0;
    if (item.path.startsWith(kQtResourcePrefix)) {
        QFile resource(item.path);
        if (!resource.open(QIODevice::ReadOnly)) {
            return std::unexpected(
                QStringLiteral("The instruction %1 is not part of this S.A.K.").arg(item.label));
        }
        size = resource.size();
        text = leadingText(resource).trimmed();
    } else {
        auto opened = openAttachable(item.path, m_deps.path_allowed);
        if (!opened) {
            return std::unexpected(
                QStringLiteral("The instruction %1 cannot be read: %2. Remove it from the chat.")
                    .arg(item.label, opened.error()));
        }
        size = opened->size;
        text = leadingText(*opened->file).trimmed();
    }
    if (size > kAiChatContextTextBytes) {
        text += cutMarker(kInstructionCut);
    }
    return text;
}

std::expected<QString, QString> AiChatContextStore::contextNotes() const {
    QStringList parts;
    for (const AiChatContextItem& entry : m_items) {
        if (entry.kind != AiChatContextKind::Instruction) {
            continue;
        }
        const std::expected<QString, QString> text = instructionText(entry);
        if (!text) {
            return std::unexpected(text.error());
        }
        parts.append(QStringLiteral("Instruction file %1:\n%2")
                         .arg(QFileInfo(entry.path).fileName(), *text));
    }
    if (parts.isEmpty()) {
        return QString();
    }
    return QString(kInstructionsLeadIn) + QStringLiteral("\n\n") +
           parts.join(QStringLiteral("\n\n"));
}

}  // namespace sak::ai
