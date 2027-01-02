// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_conversation_store.h"

#include "sak/ai/ai_conversation_files.h"
#include "sak/ai/ai_conversation_record_log.h"
#include "sak/ai/ai_credential_store.h"
#include "sak/ai/ai_paths.h"
#include "sak/ai/ai_secret_redaction.h"
#include "sak/app_action_guards.h"
#include "sak/app_paths.h"
#include "sak/cleanup_worker.h"
#include "sak/format_utils.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"
#include "sak/windows_reserved_names.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QReadWriteLock>
#include <QRegularExpression>
#include <QUuid>

#include <algorithm>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include <windows.h>

namespace sak::ai {

namespace {

constexpr auto kManifestFile = "manifest.json";
constexpr auto kTranscriptFile = "transcript.jsonl";
constexpr auto kCommandsFile = "commands.jsonl";
using conversation_files::kContextFile;
// The canonical turn items (TurnHistoryStore, docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.2).
constexpr auto kTurnsFile = "turns.jsonl";
// The chat's item log (AiSessionItemLog, harness phase H6): what a restarted chat shows.
constexpr auto kItemsFile = "items.jsonl";
constexpr auto kUsageFile = "usage.json";
constexpr auto kMemoryFile = "memory.md";
constexpr qint64 kMaxMemoryBytes = 256LL * 1024LL;
constexpr qint64 kMaxMemoryRecoveryReadBytes = 4LL * 1024LL * 1024LL;
constexpr qint64 kTrimmedMemoryBytes = 192LL * 1024LL;
constexpr qint64 kMaxTranscriptJsonlBytes = 32LL * 1024LL * 1024LL;
constexpr qint64 kMaxCommandsJsonlBytes = 32LL * 1024LL * 1024LL;
using conversation_files::kMaxContextJsonlBytes;
// Tool outputs make the turn history the largest session file; past this a chat is far beyond
// any model's window, and an append is refused rather than the file grown without bound.
constexpr qint64 kMaxTurnsJsonlBytes = 64LL * 1024LL * 1024LL;
// The item log keeps each folded item once more as the chat shows it; its own cap, the
// same size, refuses an append past it rather than growing the file without bound.
constexpr qint64 kMaxItemsJsonlBytes = 64LL * 1024LL * 1024LL;
constexpr int kMaxSearchSessionsScanned = 250;
constexpr int kMaxSessionSearchResults = 100;
constexpr qint64 kMaxManifestBytes = 64LL * 1024LL;
// Folders enumerated to find the most recently active kAiSessionListLimit. The retention policy
// keeps a store far below this; past it the listing refuses rather than enumerate without bound.
constexpr int kMaxEnumeratedSessionDirectories = 65'536;
constexpr qsizetype kFallbackTitleMaxChars = 80;
constexpr qsizetype kOneLineMaxChars = 160;
constexpr qsizetype kDefaultSearchSnippetMaxChars = 220;
constexpr qsizetype kSessionUuidSuffixChars = 8;
constexpr qsizetype kMemoryAppendMaxChars = 4000;
constexpr qsizetype kSafeFilenameMaxChars = 80;

#ifdef SAK_AI_TEST_HOOKS
// Test-only race hooks (SAK_AI_TEST_HOOKS). A product build has none: the helpers below hand the
// file loader empty hooks.
std::function<void(const QString&)> g_before_manifest_child_open_hook;
std::function<void(const QString&)> g_before_manifest_file_open_hook;
std::function<void(const QString&)> g_before_manifest_file_read_hook;
std::function<void(const QString&)> g_before_manifest_write_hook;
std::function<void(const QString&)> g_before_artifact_child_open_hook;
std::function<void(const QString&)> g_before_artifact_leaf_temp_open_hook;
std::function<void(const QString&)> g_before_artifact_leaf_publish_hook;
// The root a store made without one uses, when a test has set one.
QString g_default_root_for_testing;

// The manifest hooks' file-open and file-read hooks run inside a manifest's read, and
// beforeManifestWrite inside a manifest's write, both under manifestMutex (not recursive): a hook
// that lists, opens or writes a store from there deadlocks.

detail::StoreFileLoadHooks manifestLoadHooks() {
    return {.before_file_open = g_before_manifest_file_open_hook,
            .before_file_read = g_before_manifest_file_read_hook,
            .before_child_open = g_before_manifest_child_open_hook,
            .before_leaf_temp_open = {},
            .before_leaf_publish = {}};
}

detail::StoreFileLoadHooks artifactDirectoryHooks() {
    detail::StoreFileLoadHooks hooks;
    hooks.before_child_open = g_before_artifact_child_open_hook;
    return hooks;
}

detail::StoreFileLoadHooks artifactLeafHooks() {
    detail::StoreFileLoadHooks hooks;
    hooks.before_leaf_temp_open = g_before_artifact_leaf_temp_open_hook;
    hooks.before_leaf_publish = g_before_artifact_leaf_publish_hook;
    return hooks;
}

void beforeManifestWrite(const QString& manifest_path) {
    if (g_before_manifest_write_hook) {
        g_before_manifest_write_hook(manifest_path);
    }
}
#else
detail::StoreFileLoadHooks manifestLoadHooks() {
    return {};
}

detail::StoreFileLoadHooks artifactDirectoryHooks() {
    return {};
}

detail::StoreFileLoadHooks artifactLeafHooks() {
    return {};
}

void beforeManifestWrite(const QString& /*manifest_path*/) {}
#endif  // SAK_AI_TEST_HOOKS

QString nowIso() {
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs);
}

QDateTime parseDate(const QJsonObject& obj, const QString& key) {
    return QDateTime::fromString(obj.value(key).toString(), Qt::ISODateWithMs);
}

QString fallbackTitle(const QString& title) {
    const QString trimmed = title.trimmed();
    if (!trimmed.isEmpty()) {
        return trimmed.left(kFallbackTitleMaxChars);
    }
    return QStringLiteral("AI Session");
}

QString oneLine(const QString& value) {
    return value.simplified().left(kOneLineMaxChars);
}

// Confine an id/suffix used to build a log filename to a single safe path segment:
// strip separators/reserved characters and reject pure dot-segments (".", "..") that
// would traverse out of the logs directory. Falls back to @p fallback when nothing
// usable remains.
QString sanitizeLogToken(const QString& value, const QString& fallback) {
    QString safe = value.trimmed();
    safe.replace(QRegularExpression(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])")),
                 QStringLiteral("_"));
    // Collapse any run of 2+ dots so no ".." traversal sequence survives inside a segment
    // (a lone extension dot is fine); a bare ".."/"..." then reduces to "_".
    safe.replace(QRegularExpression(QStringLiteral(R"(\.{2,})")), QStringLiteral("_"));
    const bool all_dots = !safe.isEmpty() && std::ranges::all_of(safe, [](QChar ch) {
        return ch == QLatin1Char('.');
    });
    if (safe.isEmpty() || all_dots) {
        return fallback;
    }
    return safe;
}

QString memoryHeader() {
    return QStringLiteral(
        "# Session Working Memory\n\n"
        "## Pinned Facts\n"
        "- _none_\n\n"
        "## Current Task\n"
        "- _none_\n\n"
        "## Decisions\n"
        "- _none_\n\n"
        "## Open Questions\n"
        "- _none_\n\n"
        "## Artifacts\n"
        "- _none_\n\n"
        "## Resolved History\n\n");
}

QStringList memorySectionNames() {
    return {
        QStringLiteral("Pinned Facts"),
        QStringLiteral("Current Task"),
        QStringLiteral("Decisions"),
        QStringLiteral("Open Questions"),
        QStringLiteral("Artifacts"),
        QStringLiteral("Resolved History"),
    };
}

qsizetype memorySectionStart(const QString& text, const QString& section) {
    return text.indexOf(QStringLiteral("## %1").arg(section));
}

qsizetype nextMemorySectionStart(const QString& text, qsizetype from) {
    qsizetype next = -1;
    for (const auto& section : memorySectionNames()) {
        const qsizetype candidate = text.indexOf(QStringLiteral("## %1").arg(section), from);
        if (candidate >= 0 && (next < 0 || candidate < next)) {
            next = candidate;
        }
    }
    return next;
}

QString memorySectionBody(const QString& text, const QString& section) {
    const qsizetype section_start = memorySectionStart(text, section);
    if (section_start < 0) {
        return QStringLiteral("- _none_");
    }
    qsizetype body_start = text.indexOf(QLatin1Char('\n'), section_start);
    if (body_start < 0) {
        return QStringLiteral("- _none_");
    }
    ++body_start;
    const qsizetype body_end = nextMemorySectionStart(text, body_start);
    const QString body = (body_end < 0 ? text.mid(body_start)
                                       : text.mid(body_start, body_end - body_start))
                             .trimmed();
    return body.isEmpty() ? QStringLiteral("- _none_") : body;
}

// Keep the TAIL of a section within a budget expressed in UTF-8 BYTES.
//
// The budget has to be bytes because that is what it is checked against: trimMemory compares
// QFileInfo::size() -- bytes on disk -- to kMaxMemoryBytes, then spends kTrimmedMemoryBytes here.
// Spending it as a QString character count made the two units disagree: QString counts UTF-16
// code units, so 192 KiB of non-ASCII characters can serialize to well over 500 KiB of UTF-8 and
// land ABOVE the 256 KiB ceiling the trim exists to enforce. The trim then reported success while
// the file stayed over the cap, and every later call trimmed it to the same oversized result --
// a cap that never converges.
//
// Truncation walks back from the cut to a character boundary, so it can never split a surrogate
// pair into a lone half (which encodes as U+FFFD and silently corrupts the tail).
QString boundedMemorySection(const QString& body, qint64 max_bytes) {
    // A UTF-8 continuation byte matches the bit pattern 10xxxxxx: mask off the low six payload
    // bits and what remains is exactly the marker. Every byte of a multi-byte character except
    // the first is one of these, so this is how a cut lands on a character boundary.
    constexpr unsigned char kUtf8ContinuationMask = 0xC0;
    constexpr unsigned char kUtf8ContinuationMarker = 0x80;
    QByteArray encoded = body.toUtf8();
    if (encoded.size() <= max_bytes) {
        return body;
    }
    qsizetype cut = static_cast<qsizetype>(encoded.size() - max_bytes);
    // Advance to the start of a UTF-8 sequence: continuation bytes are 10xxxxxx.
    while (cut < encoded.size() && (static_cast<unsigned char>(encoded.at(cut)) &
                                    kUtf8ContinuationMask) == kUtf8ContinuationMarker) {
        ++cut;
    }
    return QStringLiteral("[older section content compacted by SAK]\n\n%1")
        .arg(QString::fromUtf8(encoded.mid(cut)));
}

void setError(QString* error_message, const QString& message) {
    if (error_message != nullptr) {
        *error_message = message;
    }
}

// The folder holding @p path, held without following a link (owner ruling 2026-11-11, F-L4-1).
std::expected<sak::no_follow::HeldDirectory, QString> holdParentFolder(const QString& path,
                                                                       bool create) {
    return sak::app_paths::holdFolder(QFileInfo(path).absolutePath(), create);
}

// Replace the whole content of @p path: staged under a random name in its held folder and
// published by a rename, so a reader sees the old file or the new one and a link at the name is
// replaced, never written through. It used to be QSaveFile at the path (F-L4-1).
bool replaceStoreFile(const QString& path,
                      const QByteArray& bytes,
                      const QString& failure,
                      QString* error_message) {
    const auto folder = holdParentFolder(path, false);
    const std::expected<void, QString> written =
        folder ? sak::no_follow::replaceFile(*folder, QFileInfo(path).fileName(), bytes)
               : std::expected<void, QString>(std::unexpected(folder.error()));
    if (written) {
        return true;
    }
    setError(error_message, QStringLiteral("%1: %2").arg(failure, written.error()));
    return false;
}

// Append one already-assembled memory record, VERIFYING that it actually reached the file.
//
// The three writes this replaces discarded every return value, and the close() alongside them, so
// a short write or a close-time flush failure (disk full, quota, a device pulled mid-write)
// truncated the entry in place while appendMemoryEntry still returned true -- the caller recorded
// "memory saved" for a memory that was not. Writing the record as a SINGLE buffer also means a
// failure cannot leave a half-written heading with no body under it.
bool appendMemoryRecord(const QString& path, const QByteArray& record, QString* error_message) {
    // In the session folder held without following a link, and never through a link at the
    // file's name (F-L4-1); appendToFile cuts a short write back so no half record is left.
    const auto folder = holdParentFolder(path, false);
    const std::expected<void, QString> appended =
        folder ? sak::no_follow::appendToFile(*folder, QFileInfo(path).fileName(), record)
               : std::expected<void, QString>(std::unexpected(folder.error()));
    if (appended) {
        return true;
    }
    setError(error_message, QStringLiteral("Could not append memory: %1").arg(appended.error()));
    return false;
}

QString compactedMemoryText(const QString& existing) {
    // BYTES, like every other budget here -- see boundedMemorySection. The five non-history
    // sections take 8 KiB each and Resolved History takes kTrimmedMemoryBytes, so the compacted
    // whole is bounded by 192 + 5*8 = 232 KiB plus headers, safely under the 256 KiB cap that
    // trimMemory checks the file against.
    constexpr qint64 kPreservedSectionBytes = 8LL * 1024;
    QString out = QStringLiteral("# Session Working Memory\n\n");
    for (const auto& section : memorySectionNames()) {
        out += QStringLiteral("## %1\n").arg(section);
        QString body = memorySectionBody(existing, section);
        if (section == QLatin1String("Resolved History")) {
            body = boundedMemorySection(body, kTrimmedMemoryBytes);
            if (!body.startsWith(QStringLiteral("[older section content compacted by SAK]"))) {
                body.prepend(QStringLiteral("[older resolved history compacted by SAK]\n\n"));
            }
        } else {
            body = boundedMemorySection(body, kPreservedSectionBytes);
        }
        out += body.trimmed();
        out += QStringLiteral("\n\n");
    }
    return out;
}

int boundedSearchResultCount(int requested) {
    return requested > 0 ? std::clamp(requested, 1, kMaxSessionSearchResults)
                         : kMaxSessionSearchResults;
}

std::optional<QStringList> artifactSubdirComponents(const QString& subdir, QString* error_message) {
    const QString normalized = QDir::fromNativeSeparators(subdir.trimmed());
    const QString clean = QDir::cleanPath(normalized);
    const QString refusal =
        QStringLiteral("Artifact subdir escapes the artifact directory: %1").arg(subdir);
    if (QDir::isAbsolutePath(normalized) || clean == QLatin1String("..") ||
        clean.startsWith(QStringLiteral("../"))) {
        setError(error_message, refusal);
        return std::nullopt;
    }
    const QStringList nested = clean.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (nested.isEmpty() || std::ranges::any_of(nested, [](const QString& component) {
            return component == QLatin1String(".") || component == QLatin1String("..") ||
                   component.contains(QLatin1Char(':'));
        })) {
        setError(error_message, refusal);
        return std::nullopt;
    }
    return nested;
}

detail::StoreChildFileLoadPolicy manifestLoadPolicy() {
    return {.store_name = QStringLiteral("AI session"),
            .child_type_name = QStringLiteral("session"),
            .file_name = QString::fromLatin1(kManifestFile),
            .max_file_bytes = kMaxManifestBytes,
            .max_child_directories = kAiSessionListLimit,
            .max_enumerated_child_directories = kMaxEnumeratedSessionDirectories};
}

struct ParsedManifest {
    AiSessionInfo info;
    bool has_prompt_recorded{false};  // false: a manifest from before has_prompt existed
};

/// The optional has_prompt field: absent (a legacy manifest) or a boolean. Anything else is a
/// malformed manifest, refused rather than read as "no prompt".
bool manifestPromptFieldValid(const QJsonObject& object,
                              const QString& session_path,
                              QStringList* errors) {
    const QJsonValue prompt_value = object.value(QStringLiteral("has_prompt"));
    if (prompt_value.isUndefined() || prompt_value.isBool()) {
        return true;
    }
    errors->append(
        QStringLiteral("AI session manifest has_prompt is not a boolean: %1").arg(session_path));
    return false;
}

/// The history facts @p object records; each left none when absent or not of its type (a
/// manifest from before them, or one we never wrote: filled again from the item log).
void readHistoryFacts(const QJsonObject& object, AiSessionInfo* info) {
    const QJsonValue forked_from = object.value(QStringLiteral("forked_from"));
    if (forked_from.isString()) {
        info->forked_from = forked_from.toString();
    }
    // A whole number (toInteger gives the default for anything else).
    const qint64 count = object.value(QStringLiteral("finished_turns")).toInteger(-1);
    if (count >= 0 && count <= std::numeric_limits<int>::max()) {
        info->finished_turns = static_cast<int>(count);
    }
}

std::optional<ParsedManifest> parseManifestBytes(const QString& directory_name,
                                                 const QString& session_path,
                                                 const QByteArray& bytes,
                                                 QStringList* errors) {
    QJsonParseError parse_error{};
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !document.isObject()) {
        errors->append(
            QStringLiteral("AI session manifest is not a valid JSON object: %1").arg(session_path));
        return std::nullopt;
    }
    const QJsonObject object = document.object();
    const QJsonValue id_value = object.value(QStringLiteral("id"));
    const QJsonValue title_value = object.value(QStringLiteral("title"));
    const QString id = id_value.toString();
    const QString title = title_value.toString().trimmed();
    if (!id_value.isString() || id != directory_name) {
        errors->append(QStringLiteral("AI session manifest id does not match directory '%1'")
                           .arg(directory_name));
        return std::nullopt;
    }
    if (!title_value.isString() || title.isEmpty()) {
        errors->append(
            QStringLiteral("AI session manifest title is missing: %1").arg(session_path));
        return std::nullopt;
    }
    const QDateTime created = parseDate(object, QStringLiteral("created_at"));
    const QDateTime updated = parseDate(object, QStringLiteral("updated_at"));
    if (!created.isValid() || !updated.isValid()) {
        errors->append(
            QStringLiteral("AI session manifest timestamps are invalid: %1").arg(session_path));
        return std::nullopt;
    }
    if (!manifestPromptFieldValid(object, session_path, errors)) {
        return std::nullopt;
    }
    const QJsonValue prompt_value = object.value(QStringLiteral("has_prompt"));
    // Keys this reader does not know are left alone: they are read by name, never all of them.
    AiSessionInfo info{
        .id = id,
        .title = title,
        .path = session_path,
        .created_at = created,
        .updated_at = updated,
        .has_prompt = prompt_value.toBool(false),
        .forked_from = std::nullopt,
        .finished_turns = std::nullopt,
    };
    readHistoryFacts(object, &info);
    return ParsedManifest{.info = std::move(info), .has_prompt_recorded = prompt_value.isBool()};
}

/// The manifest keys this S.A.K. knows, as @p session says them.
QJsonObject manifestObject(const AiSessionInfo& session) {
    QJsonObject root;
    root[QStringLiteral("id")] = session.id;
    root[QStringLiteral("title")] = session.title;
    root[QStringLiteral("created_at")] = session.created_at.toString(Qt::ISODateWithMs);
    root[QStringLiteral("updated_at")] = session.updated_at.toString(Qt::ISODateWithMs);
    root[QStringLiteral("has_prompt")] = session.has_prompt;
    // H6's history facts, only once recorded: a manifest without them is filled from the item log.
    if (session.forked_from.has_value()) {
        root.insert(QStringLiteral("forked_from"), *session.forked_from);
    }
    if (session.finished_turns.has_value()) {
        root.insert(QStringLiteral("finished_turns"), *session.finished_turns);
    }
    return root;
}

/// @p known laid over the manifest object @p on_disk: every key in @p known is what it says, and
/// every other key stays exactly as it was. A key this S.A.K. does not know (a newer S.A.K.'s) is
/// never dropped by a rewrite, and neither is a known key @p known leaves out (has_prompt for a
/// manifest from before it, when only the history facts are written).
QByteArray mergedManifest(QJsonObject on_disk, const QJsonObject& known) {
    for (auto it = known.constBegin(); it != known.constEnd(); ++it) {
        on_disk.insert(it.key(), it.value());
    }
    return QJsonDocument(on_disk).toJson(QJsonDocument::Indented);
}

/// A chat's manifest as it is on disk now: its whole object (keys this S.A.K. does not know
/// included) and what this S.A.K. reads in it.
struct ManifestOnDisk {
    QJsonObject object;
    ParsedManifest parsed;
};

/// Chat @p session_id's manifest under @p root_dir, read as openSession reads it, through the
/// store's child loader (never following a link). Nothing when it is missing or cannot be read.
/// No test hooks: this is the read inside a write, not a read the hooks stand in front of.
std::optional<ManifestOnDisk> readManifestOnDisk(const QString& root_dir,
                                                 const QString& session_id,
                                                 QStringList* errors) {
    std::optional<ManifestOnDisk> found;
    const auto consume = [&found, errors](const QString& directory_name,
                                          const QString& session_path,
                                          const QByteArray& bytes) {
        auto parsed = parseManifestBytes(directory_name, session_path, bytes, errors);
        if (!parsed) {
            return false;
        }
        found = ManifestOnDisk{
            .object = QJsonDocument::fromJson(bytes).object(),
            .parsed = std::move(*parsed),
        };
        return true;
    };
    const detail::StoreChildFileLoadOptions options{
        .policy = manifestLoadPolicy(),
        .hooks = detail::StoreFileLoadHooks(),
        .consume = consume,
    };
    if (detail::loadStoreChildDirectoryFile(root_dir, session_id, options, errors) !=
        detail::StoreChildFileLoadResult::Loaded) {
        return std::nullopt;
    }
    return found;
}

/// Logs a write that meets a larger finished-turn count on disk than its own: another holder of
/// the chat counted past this store's record (kept), or an overcount the log corrects (written
/// down, as a chat opens).
void noteLargerTurnCount(const QString& session_id,
                         const AiSessionInfo& on_disk,
                         const QJsonObject& known) {
    const QString key = QStringLiteral("finished_turns");
    if (on_disk.finished_turns.has_value() && known.contains(key) &&
        known.value(key).toInt() < *on_disk.finished_turns) {
        sak::logWarning("AI session {} manifest has {} finished turns, more than this write's {}",
                        session_id.toStdString(),
                        *on_disk.finished_turns,
                        known.value(key).toInt());
    }
}

/// A store's own record never takes back a finished-turn count another holder of the chat wrote
/// (the legacy panel's store and the chat's can both have one chat open): counts only grow, so
/// the larger stays. Only an ordinary write: a count read from the chat's log is written exactly.
void keepRecordedTurns(const AiSessionInfo& on_disk, QJsonObject* known) {
    if (!on_disk.finished_turns.has_value()) {
        return;
    }
    const QString key = QStringLiteral("finished_turns");
    if (!known->contains(key) || known->value(key).toInt() < *on_disk.finished_turns) {
        known->insert(key, *on_disk.finished_turns);
    }
}

/// Every manifest write of this process is made under this lock, and the chats a store has open
/// are recorded under it: a history-facts backfill (recordHistoryFacts) checks that a chat is
/// open nowhere and rewrites its manifest as one step, never racing the store that has it open.
QMutex& manifestMutex() {
    static QMutex mutex;
    return mutex;
}

/// The session folders a store of this process has open, with how many stores have each.
QHash<QString, int>& openSessionFolders() {
    static QHash<QString, int> folders;
    return folders;
}

/// The folder @p session_path really is, as the open-chat registry keys it: its final path as
/// Windows resolves it (a junction or an 8.3 name on the way resolved, which canonicalFilePath
/// does not), case-folded, so every spelling of one chat is one key. A folder that cannot be
/// opened (gone, or not made yet) keys by its absolute clean path. Never under manifestMutex.
QString sessionFolderKey(const QString& session_path) {
    if (session_path.isEmpty()) {
        return {};
    }
    const QString native = QDir::toNativeSeparators(QFileInfo(session_path).absoluteFilePath());
    const sak::no_follow::UniqueHandle folder(
        CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
                    FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr,
                    OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS,
                    nullptr));
    QString resolved = folder.valid() ? sak::no_follow::finalPathOfHandle(folder.get()) : QString();
    if (resolved.isEmpty()) {
        resolved = native;
    }
    return QDir::cleanPath(QDir::fromNativeSeparators(resolved)).toCaseFolded();
}

/// Records the chat at @p session_path open in one more holder (a store or a snapshot); the key
/// that holder lets go of later with releaseSessionHold.
QString holdSessionOpen(const QString& session_path) {
    QString key = sessionFolderKey(session_path);
    if (!key.isEmpty()) {
        const QMutexLocker manifests(&manifestMutex());
        QHash<QString, int>& folders = openSessionFolders();
        folders.insert(key, folders.value(key, 0) + 1);
    }
    return key;
}

/// Lets go of one hold taken by holdSessionOpen, by the key it was taken under.
void releaseSessionHold(const QString& key) {
    if (key.isEmpty()) {
        return;
    }
    const QMutexLocker manifests(&manifestMutex());
    const auto found = openSessionFolders().find(key);
    if (found == openSessionFolders().end()) {
        return;
    }
    if (--found.value() <= 0) {
        openSessionFolders().erase(found);
    }
}

/// A folder this store created: ai_<yyyyMMddHHmmss UTC>_<8 hex>. Retention touches nothing else.
bool isStoreCreatedSessionName(const QString& name) {
    static const QRegularExpression kSessionName(QStringLiteral("^ai_[0-9]{14}_[0-9a-f]{8}$"));
    return kSessionName.match(name).hasMatch();
}

/// The store-created session folders beyond the newest @p keep, least recently active last
/// in the listing (a folder's last-write time moves on every manifest write). @p current_id is
/// never among them.
QStringList sessionFoldersBeyondRetention(const QString& root_dir,
                                          int keep,
                                          const QString& current_id) {
    const QFileInfoList folders = QDir(root_dir).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Time);
    QStringList beyond;
    int retained = 0;
    for (const QFileInfo& folder : folders) {
        if (!isStoreCreatedSessionName(folder.fileName()) || folder.isJunction()) {
            continue;
        }
        if (retained < keep || folder.fileName() == current_id) {
            ++retained;
            continue;
        }
        beyond.append(folder.absoluteFilePath());
    }
    return beyond;
}

bool ensureDirectory(const QString& path, QString* error_message, const QString& failure_prefix) {
    // Each missing folder is created and checked as it is made, never through a link (F-L4-1).
    const auto held = sak::app_paths::holdFolder(path, true);
    if (held) {
        return true;
    }
    setError(error_message, QStringLiteral("%1: %2 (%3)").arg(failure_prefix, path, held.error()));
    return false;
}

bool writeMemoryFile(const QString& path,
                     const QByteArray& content,
                     const QString& action,
                     QString* error_message) {
    return replaceStoreFile(
        path, content, QStringLiteral("Could not %1 memory").arg(action), error_message);
}

bool createInitialMemoryFile(const QString& path, const QString& header, QString* error_message) {
    const QFileInfo info(path);
    if (!ensureDirectory(info.absolutePath(),
                         error_message,
                         QStringLiteral("Could not create memory directory"))) {
        return false;
    }
    return writeMemoryFile(path, header.toUtf8(), QStringLiteral("initialize"), error_message);
}

std::optional<QString> readMemoryFile(const QString& path, QString* error_message) {
    const QFileInfo info(path);
    const qint64 size_before = info.size();
    if (size_before < 0 || size_before > kMaxMemoryRecoveryReadBytes) {
        setError(error_message,
                 QStringLiteral("Memory file exceeds the %1-byte recovery read cap: %2")
                     .arg(kMaxMemoryRecoveryReadBytes)
                     .arg(path));
        return std::nullopt;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        setError(error_message,
                 QStringLiteral("Could not read memory: %1").arg(file.errorString()));
        return std::nullopt;
    }
    const QByteArray bytes = file.read(kMaxMemoryRecoveryReadBytes + 1);
    const qint64 size_after = file.size();
    if (file.error() != QFileDevice::NoError || size_before != size_after ||
        bytes.size() != size_after) {
        setError(error_message,
                 QStringLiteral("Memory file changed or was incompletely read: %1").arg(path));
        return std::nullopt;
    }
    return QString::fromUtf8(bytes);
}

bool memoryHasRequiredSections(const QString& existing) {
    // Derived from memorySectionNames(), never restated. This used to check two of the six names
    // as string literals, so a memory file carrying only "Pinned Facts" and "Resolved History"
    // was judged fully structured and skipped normalization -- and adding a section to
    // memorySectionNames() would not have been reflected here at all. Same duplicated-knowledge
    // shape as the other drift defects in this campaign: one fact, two copies, one updated.
    return std::ranges::all_of(memorySectionNames(), [&existing](const QString& section) {
        return existing.contains(QStringLiteral("## %1").arg(section));
    });
}

QByteArray normalizedMemoryContent(const QString& header, const QString& existing) {
    QByteArray content = header.toUtf8();
    const QString trimmed = existing.trimmed();
    if (!trimmed.isEmpty()) {
        content += "[previous memory content]\n\n";
        content += trimmed.toUtf8();
        content += "\n\n";
    }
    return content;
}

bool ensureMemoryFileInitialized(const QString& path, QString* error_message) {
    const QFileInfo info(path);
    const QString header = memoryHeader();
    if (!info.exists() || info.size() == 0) {
        return createInitialMemoryFile(path, header, error_message);
    }

    const auto existing = readMemoryFile(path, error_message);
    if (!existing.has_value()) {
        return false;
    }
    if (memoryHasRequiredSections(*existing)) {
        return true;
    }

    return writeMemoryFile(path,
                           normalizedMemoryContent(header, *existing),
                           QStringLiteral("normalize"),
                           error_message);
}

bool trimMemoryFile(const QString& path, QString* error_message) {
    const QFileInfo info(path);
    if (!info.exists() || info.size() <= kMaxMemoryBytes) {
        return true;
    }

    const auto existing = readMemoryFile(path, error_message);
    if (!existing.has_value()) {
        return false;
    }
    const QString compacted = compactedMemoryText(*existing);
    return writeMemoryFile(path, compacted.toUtf8(), QStringLiteral("trim"), error_message);
}

QString transcriptHeading(const QString& role) {
    const QString normalized = role.trimmed().toLower();
    if (normalized == QLatin1String("you") || normalized == QLatin1String("user")) {
        return QStringLiteral("USER REQUEST");
    }
    if (normalized == QLatin1String("assistant")) {
        return QStringLiteral("ASSISTANT RESULT");
    }
    const std::vector<std::pair<const char*, const char*>> rules{
        {"workflow", "WORKFLOW RESULT"},
        {"tool", "TOOL RESULT"},
        {"error", "ERROR"},
        {"system", "SYSTEM"},
        {"queued", "QUEUED REQUEST"},
        {"steering", "RUN STEERING"},
    };
    for (const auto& [needle, heading] : rules) {
        if (normalized.contains(QString::fromLatin1(needle))) {
            return QString::fromLatin1(heading);
        }
    }
    return role.trimmed().toUpper();
}

QString transcriptSourcesText(const QJsonArray& citations) {
    if (citations.isEmpty()) {
        return {};
    }
    QStringList source_lines;
    source_lines << QStringLiteral("Sources:");
    for (int i = 0; i < citations.size(); ++i) {
        const QJsonObject citation = citations.at(i).toObject();
        const QString url = citation.value(QStringLiteral("url")).toString();
        const QString title = citation.value(QStringLiteral("title")).toString(url);
        if (!url.isEmpty()) {
            source_lines << QStringLiteral("  [%1] %2 - %3").arg(i + 1).arg(title, url);
        }
    }
    return source_lines.size() > 1 ? source_lines.join(QLatin1Char('\n')) : QString{};
}

std::optional<QString> transcriptDisplayLine(const QJsonObject& obj) {
    const QString role = obj.value(QStringLiteral("role")).toString();
    QString text = obj.value(QStringLiteral("text")).toString().trimmed();
    const QString sources = transcriptSourcesText(obj.value(QStringLiteral("metadata"))
                                                      .toObject()
                                                      .value(QStringLiteral("citations"))
                                                      .toArray());
    if (!sources.isEmpty()) {
        text += QStringLiteral("\n\n") + sources;
    }
    if (role.isEmpty() || text.isEmpty()) {
        return std::nullopt;
    }
    return QStringLiteral("\n[%1]\n%2").arg(transcriptHeading(role), text);
}

bool transcriptLineIsUserPrompt(const QJsonObject& obj) {
    const QString role = obj.value(QStringLiteral("role")).toString().trimmed().toLower();
    const QString text = obj.value(QStringLiteral("text")).toString().trimmed();
    return !text.isEmpty() && (role == QLatin1String("you") || role == QLatin1String("user"));
}

QDateTime objectTimestamp(const QJsonObject& object) {
    return QDateTime::fromString(object.value(QStringLiteral("timestamp")).toString(),
                                 Qt::ISODateWithMs);
}

/// The user prompts in the transcript of the chat at @p session_path (none without one); nothing,
/// with the reason, when it cannot be read. The one reader of "did the user ask anything here".
std::optional<int> transcriptUserPromptCount(const QString& session_path, QString* error) {
    int count = 0;
    const QString path = QDir(session_path).filePath(QString::fromLatin1(kTranscriptFile));
    const bool loaded = detail::visitSessionRecords({.path = path,
                                                     .label = QStringLiteral("Transcript"),
                                                     .file_cap = kMaxTranscriptJsonlBytes,
                                                     .error_message = error,
                                                     .aggregate_bytes = nullptr},
                                                    [&count](const QJsonObject& object) {
                                                        if (transcriptLineIsUserPrompt(object)) {
                                                            ++count;
                                                        }
                                                    });
    if (!loaded) {
        return std::nullopt;
    }
    return count;
}

bool sessionHasUserPrompt(const QString& session_path) {
    QString error;
    const std::optional<int> prompts = transcriptUserPromptCount(session_path, &error);
    return prompts.has_value() && *prompts > 0;
}

QString snippetAround(const QString& text,
                      const QString& query,
                      qsizetype max_chars = kDefaultSearchSnippetMaxChars) {
    const QString simplified = text.simplified();
    const qsizetype pos = simplified.indexOf(query, 0, Qt::CaseInsensitive);
    if (pos < 0 || simplified.size() <= max_chars) {
        return simplified.left(max_chars);
    }
    const qsizetype start = std::max<qsizetype>(0, pos - (max_chars / 3));
    QString snippet = simplified.mid(start, max_chars);
    if (start > 0) {
        snippet.prepend(QStringLiteral("..."));
    }
    if (start + max_chars < simplified.size()) {
        snippet.append(QStringLiteral("..."));
    }
    return snippet;
}

int matchScore(const QString& haystack, const QString& query) {
    if (query.isEmpty()) {
        return 0;
    }
    int score = 0;
    qsizetype offset = 0;
    while ((offset = haystack.indexOf(query, offset, Qt::CaseInsensitive)) >= 0) {
        ++score;
        offset += query.size();
    }
    return score;
}

struct SearchHitCandidate {
    QString m_source;
    QString m_text;
    QString m_query;
    QDateTime m_timestamp;
};

void appendSearchHit(QVector<AiSessionSearchResult>* results,
                     const AiSessionInfo& session,
                     const SearchHitCandidate& candidate) {
    const int score = matchScore(candidate.m_text, candidate.m_query);
    if (score <= 0) {
        return;
    }
    AiSessionSearchResult hit;
    hit.session = session;
    hit.source = candidate.m_source;
    hit.score = score;
    hit.snippet = snippetAround(candidate.m_text, candidate.m_query);
    hit.timestamp_utc = candidate.m_timestamp;
    results->append(hit);
}

bool searchSessionFiles(const AiSessionInfo& session,
                        const QString& query,
                        QVector<AiSessionSearchResult>* results,
                        qint64* aggregate_bytes,
                        QString* error_message) {
    const QString transcript_path =
        QDir(session.path).filePath(QString::fromLatin1(kTranscriptFile));
    if (!detail::visitSessionRecords({.path = transcript_path,
                                      .label = QStringLiteral("Transcript"),
                                      .file_cap = kMaxTranscriptJsonlBytes,
                                      .error_message = error_message,
                                      .aggregate_bytes = aggregate_bytes},
                                     [&](const QJsonObject& object) {
                                         const QString text = QStringLiteral("%1 %2").arg(
                                             object.value(QStringLiteral("role")).toString(),
                                             object.value(QStringLiteral("text")).toString());
                                         appendSearchHit(results,
                                                         session,
                                                         {.m_source = QStringLiteral("transcript"),
                                                          .m_text = text,
                                                          .m_query = query,
                                                          .m_timestamp = objectTimestamp(object)});
                                     })) {
        return false;
    }

    const QString commands_path = QDir(session.path).filePath(QString::fromLatin1(kCommandsFile));
    return detail::visitSessionRecords(
        {.path = commands_path,
         .label = QStringLiteral("Command log"),
         .file_cap = kMaxCommandsJsonlBytes,
         .error_message = error_message,
         .aggregate_bytes = aggregate_bytes},
        [&](const QJsonObject& object) {
            const QString result_text =
                QString::fromUtf8(QJsonDocument(object.value(QStringLiteral("result")).toObject())
                                      .toJson(QJsonDocument::Compact));
            const QString text = QStringLiteral("%1 %2").arg(
                object.value(QStringLiteral("command")).toString(), result_text);
            appendSearchHit(results,
                            session,
                            {.m_source = QStringLiteral("command"),
                             .m_text = text,
                             .m_query = query,
                             .m_timestamp = objectTimestamp(object)});
        });
}

}  // namespace

ConversationStore::ConversationStore(QString root_dir)
    : m_root_dir(root_dir.trimmed().isEmpty() ? defaultRootDirectory() : std::move(root_dir)) {}

ConversationStore::~ConversationStore() {
    releaseSessionHold(m_open_folder_key);
}

#ifdef SAK_AI_TEST_HOOKS
void ConversationStore::setBeforeManifestChildOpenHookForTesting(
    std::function<void(const QString&)> hook) {
    g_before_manifest_child_open_hook = std::move(hook);
}

void ConversationStore::setBeforeManifestFileOpenHookForTesting(
    std::function<void(const QString&)> hook) {
    g_before_manifest_file_open_hook = std::move(hook);
}

void ConversationStore::setBeforeManifestFileReadHookForTesting(
    std::function<void(const QString&)> hook) {
    g_before_manifest_file_read_hook = std::move(hook);
}

void ConversationStore::setBeforeManifestWriteHookForTesting(
    std::function<void(const QString&)> hook) {
    g_before_manifest_write_hook = std::move(hook);
}

void ConversationStore::setBeforeArtifactChildOpenHookForTesting(
    std::function<void(const QString&)> hook) {
    g_before_artifact_child_open_hook = std::move(hook);
}

void ConversationStore::setBeforeArtifactLeafTempOpenHookForTesting(
    std::function<void(const QString&)> hook) {
    g_before_artifact_leaf_temp_open_hook = std::move(hook);
}

void ConversationStore::setBeforeArtifactLeafPublishHookForTesting(
    std::function<void(const QString&)> hook) {
    g_before_artifact_leaf_publish_hook = std::move(hook);
}

void ConversationStore::setDefaultRootDirectoryForTesting(QString root_dir) {
    g_default_root_for_testing = std::move(root_dir);
}
#endif  // SAK_AI_TEST_HOOKS

QString ConversationStore::rootDirectory() const {
    return m_root_dir;
}

QString ConversationStore::currentSessionId() const {
    const QReadLocker locker(&m_lock);
    return m_current_session.id;
}

AiSessionInfo ConversationStore::currentSessionInfo() const {
    const QReadLocker locker(&m_lock);
    return m_current_session;
}

std::shared_ptr<const ConversationStore> ConversationStore::sessionSnapshot() const {
    auto snapshot = std::make_shared<ConversationStore>(m_root_dir);
    // The copy is taken under the read lock, so it is one session record, never half of one
    // and half of the next. The snapshot pins its own artifact directories as it writes.
    snapshot->m_current_session = currentSessionInfo();
    // The snapshot writes into that chat (its item log) for as long as it lives, so it holds the
    // chat open as a store does; its destructor lets go of exactly this hold.
    snapshot->m_open_folder_key = holdSessionOpen(snapshot->m_current_session.path);
    return snapshot;
}

QString ConversationStore::defaultRootDirectory() {
#ifdef SAK_AI_TEST_HOOKS
    if (!g_default_root_for_testing.isEmpty()) {
        return g_default_root_for_testing;
    }
#endif  // SAK_AI_TEST_HOOKS
    return sessionRootDirectory();
}

bool ConversationStore::ensureRoot(QString* error_message) const {
    const auto held = sak::app_paths::holdFolder(m_root_dir, true);
    if (held) {
        return true;
    }
    if (error_message != nullptr) {
        *error_message = QStringLiteral("Could not create AI session root: %1 (%2)")
                             .arg(m_root_dir, held.error());
    }
    return false;
}

namespace {

/// Every listed manifest, most recently active first; legacy (no has_prompt) entries flagged.
std::optional<std::vector<ParsedManifest>> listManifests(const QString& root_dir,
                                                         QStringList* errors) {
    std::vector<ParsedManifest> manifests;
    const auto consume = [&manifests, errors](const QString& directory_name,
                                              const QString& session_path,
                                              const QByteArray& bytes) {
        auto parsed = parseManifestBytes(directory_name, session_path, bytes, errors);
        if (!parsed) {
            return false;
        }
        manifests.push_back(std::move(*parsed));
        return true;
    };
    // Each manifest is read under the process-wide manifest lock, and only while it is read: a
    // manifest replace (any store's) waits for one file at most, never for the whole listing.
    const detail::StoreChildFileLoadOptions options{
        .policy = manifestLoadPolicy(),
        .hooks = manifestLoadHooks(),
        .consume = consume,
        .file_lock = &manifestMutex(),
    };
    if (!detail::loadStoreChildDirectoryFiles(root_dir, options, errors)) {
        return std::nullopt;
    }
    std::ranges::sort(manifests, [](const auto& lhs, const auto& rhs) {
        return lhs.info.updated_at > rhs.info.updated_at;
    });
    return manifests;
}

/// listManifests under the store's read lock. writeManifest replaces the current session's
/// manifest under the write lock, and Windows refuses to replace a file while any handle has it
/// open, so a listing on the thread pool that was reading it made a rename or a prompt save on the
/// GUI thread fail with "Could not commit manifest: Access is denied". The store's own lock covers
/// only its own listings; another store's (the history-facts backfill lists through one of its
/// own) is held off by the manifest lock listManifests takes around each manifest it reads.
std::optional<std::vector<ParsedManifest>> listManifestsLocked(QReadWriteLock& lock,
                                                               const QString& root_dir,
                                                               QStringList* errors) {
    const QReadLocker locker(&lock);
    return listManifests(root_dir, errors);
}

}  // namespace

QVector<AiSessionInfo> ConversationStore::listSessions(QString* error_message) const {
    QVector<AiSessionInfo> sessions;
    QStringList errors;
    const auto manifests = listManifestsLocked(m_lock, m_root_dir, &errors);
    if (!manifests) {
        setError(error_message, errors.join(QStringLiteral("; ")));
        return sessions;
    }
    for (const auto& manifest : *manifests) {
        sessions.append(manifest.info);
    }
    if (error_message != nullptr) {
        error_message->clear();
    }
    return sessions;
}

QVector<AiSessionInfo> ConversationStore::listPromptedSessions(QString* error_message) const {
    QVector<AiSessionInfo> sessions;
    QStringList errors;
    // Only the reading is locked: the backfill below takes the write lock itself.
    const auto manifests = listManifestsLocked(m_lock, m_root_dir, &errors);
    if (!manifests) {
        setError(error_message, errors.join(QStringLiteral("; ")));
        return sessions;
    }
    QStringList backfill_errors;
    for (const auto& manifest : *manifests) {
        AiSessionInfo session = manifest.info;
        if (!manifest.has_prompt_recorded) {
            // Written before has_prompt existed: answer from the transcript this once, then
            // record it so the next listing reads the manifest alone.
            session.has_prompt = sessionHasUserPrompt(session.path);
            QString backfill_error;
            if (!backfillPromptFlag(session, &backfill_error)) {
                backfill_errors.append(backfill_error);
            }
        }
        if (session.has_prompt) {
            sessions.append(session);
        }
    }
    if (!backfill_errors.isEmpty()) {
        // The listing itself is complete; a manifest that could not be updated is re-read
        // from its transcript next time. Report it rather than drop it.
        sak::logWarning("AI session manifest backfill failed: {}",
                        backfill_errors.join(QStringLiteral("; ")).toStdString());
    }
    if (error_message != nullptr) {
        error_message->clear();
    }
    return sessions;
}

bool ConversationStore::backfillPromptFlag(const AiSessionInfo& session,
                                           QString* error_message) const {
    // The open session's manifest belongs to writeManifest (openSession already recorded the
    // flag for it); every other session's manifest is written here, under the store's lock.
    const QWriteLocker locker(&m_lock);
    if (session.id == m_current_session.id) {
        return true;
    }
    const QString manifest_path = QDir(session.path).filePath(QString::fromLatin1(kManifestFile));
    if (sak::pathReparseUnsafe(manifest_path)) {
        setError(error_message,
                 QStringLiteral("Refusing manifest backfill through a reparse point: %1")
                     .arg(manifest_path));
        return false;
    }
    // A chat another store has open is that store's to write (its openSession recorded the flag).
    const QString held_key = sessionFolderKey(session.path);
    const QMutexLocker manifests(&manifestMutex());
    if (openSessionFolders().contains(held_key)) {
        return true;
    }
    // Read again under the lock (the transcript scan before this was slow) and only has_prompt
    // changed: history facts a backfill wrote meanwhile, and every other key, stay.
    QStringList errors;
    const auto on_disk = readManifestOnDisk(m_root_dir, session.id, &errors);
    if (!on_disk) {
        setError(error_message,
                 errors.isEmpty()
                     ? QStringLiteral("AI session manifest invalid: %1").arg(manifest_path)
                     : errors.join(QStringLiteral("; ")));
        return false;
    }
    if (on_disk->parsed.has_prompt_recorded) {
        return true;  // recorded meanwhile
    }
    const QJsonObject flag{{QStringLiteral("has_prompt"), session.has_prompt}};
    return replaceStoreFile(manifest_path,
                            mergedManifest(on_disk->object, flag),
                            QStringLiteral("Could not write manifest %1").arg(manifest_path),
                            error_message);
}

int ConversationStore::pruneSessionsBeyondRetention(int keep, QString* error_message) const {
    QString current_id;
    {
        const QReadLocker locker(&m_lock);
        current_id = m_current_session.id;
    }
    return pruneSessionFolders(keep, current_id, std::numeric_limits<int>::max(), error_message);
}

int ConversationStore::pruneSessionFolders(int keep,
                                           const QString& current_id,
                                           int max_removals,
                                           QString* error_message) const {
    if (error_message != nullptr) {
        error_message->clear();
    }
    if (keep < 1 || m_root_dir.isEmpty() || sak::pathReparseUnsafe(m_root_dir)) {
        setError(error_message,
                 QStringLiteral("AI session retention refused for root: %1").arg(m_root_dir));
        return 0;
    }
    int removed = 0;
    QStringList failures;
    QStringList beyond = sessionFoldersBeyondRetention(m_root_dir, keep, current_id);
    // The listing is newest first, so the least recently active are at the end: remove those.
    if (beyond.size() > max_removals) {
        beyond = beyond.mid(beyond.size() - max_removals);
    }
    for (const QString& folder : beyond) {
        if (CleanupWorker::deleteFolderTreeVerified(folder)) {
            ++removed;
        } else {
            failures.append(folder);
        }
    }
    if (removed > 0) {
        sak::logInfo("AI session retention removed {} beyond the newest {}",
                     sak::countOf(removed, QStringLiteral("session"), QStringLiteral("sessions"))
                         .toStdString(),
                     keep);
    }
    if (!failures.isEmpty()) {
        setError(error_message,
                 QStringLiteral("AI session retention could not remove: %1")
                     .arg(failures.join(QStringLiteral("; "))));
    }
    return removed;
}

QStringList ConversationStore::loadTranscriptLines(const QString& session_id,
                                                   QString* error_message) const {
    QStringList lines;
    const QString session_path = sessionPath(session_id);
    if (session_path.isEmpty()) {
        setError(error_message,
                 QStringLiteral("Invalid AI session id for transcript load: %1").arg(session_id));
        return lines;
    }
    const QString path = QDir(session_path).filePath(QString::fromLatin1(kTranscriptFile));
    if (!detail::visitSessionRecords({.path = path,
                                      .label = QStringLiteral("Transcript"),
                                      .file_cap = kMaxTranscriptJsonlBytes,
                                      .error_message = error_message,
                                      .aggregate_bytes = nullptr},
                                     [&lines](const QJsonObject& object) {
                                         const auto line = transcriptDisplayLine(object);
                                         if (line.has_value()) {
                                             lines.append(*line);
                                         }
                                     })) {
        lines.clear();
    }
    return lines;
}

QString ConversationStore::latestAssistantResponseId(const QString& session_id,
                                                     QString* error_message) const {
    QString latest;
    const QString session_path = sessionPath(session_id);
    if (session_path.isEmpty()) {
        setError(
            error_message,
            QStringLiteral("Invalid AI session id for response-id lookup: %1").arg(session_id));
        return {};
    }
    const QString path = QDir(session_path).filePath(QString::fromLatin1(kTranscriptFile));
    if (!detail::visitSessionRecords(
            {.path = path,
             .label = QStringLiteral("Transcript"),
             .file_cap = kMaxTranscriptJsonlBytes,
             .error_message = error_message,
             .aggregate_bytes = nullptr},
            [&latest](const QJsonObject& object) {
                const QString role =
                    object.value(QStringLiteral("role")).toString().trimmed().toLower();
                if (role != QLatin1String("assistant")) {
                    return;
                }
                const QString response_id = object.value(QStringLiteral("metadata"))
                                                .toObject()
                                                .value(QStringLiteral("response_id"))
                                                .toString()
                                                .trimmed();
                if (!response_id.isEmpty()) {
                    latest = response_id;
                }
            })) {
        return {};
    }
    return latest;
}

QVector<AiSessionSearchResult> ConversationStore::searchSessions(const QString& query,
                                                                 int max_results,
                                                                 QString* error_message) const {
    QVector<AiSessionSearchResult> results;
    const QString term = query.trimmed();
    if (term.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Search query is empty");
        }
        return results;
    }
    const QVector<AiSessionInfo> sessions = listSessions(error_message);
    if (error_message != nullptr && !error_message->isEmpty()) {
        return results;
    }
    const int session_count = std::min(static_cast<int>(sessions.size()),
                                       kMaxSearchSessionsScanned);
    const int bounded_max_results = boundedSearchResultCount(max_results);
    qint64 aggregate_bytes = 0;
    for (int i = 0; i < session_count; ++i) {
        const auto& session = sessions.at(i);
        appendSearchHit(&results,
                        session,
                        {.m_source = QStringLiteral("manifest"),
                         .m_text = session.title,
                         .m_query = term,
                         .m_timestamp = session.updated_at});
        if (!searchSessionFiles(session, term, &results, &aggregate_bytes, error_message)) {
            results.clear();
            return results;
        }
    }
    std::ranges::sort(results, [](const auto& lhs, const auto& rhs) {
        if (lhs.score != rhs.score) {
            return lhs.score > rhs.score;
        }
        return lhs.timestamp_utc > rhs.timestamp_utc;
    });
    if (results.size() > bounded_max_results) {
        results.resize(bounded_max_results);
    }
    if (error_message != nullptr) {
        error_message->clear();
    }
    return results;
}

bool ConversationStore::startSession(const QString& title, QString* error_message) {
    const QWriteLocker locker(&m_lock);
    if (!ensureRoot(error_message)) {
        return false;
    }

    const QString id =
        QStringLiteral("ai_%1_%2")
            .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMddHHmmss")),
                 QUuid::createUuid().toString(QUuid::WithoutBraces).left(kSessionUuidSuffixChars));
    const QString path = sessionPath(id);
    if (const auto held = sak::app_paths::holdFolder(path, true); !held) {
        if (error_message != nullptr) {
            *error_message =
                QStringLiteral("Could not create AI session: %1 (%2)").arg(path, held.error());
        }
        return false;
    }

    // The manifest is what makes a session EXIST on disk -- listSessions and openSession both
    // read it. So the in-memory record is not allowed to outlive a failed manifest write: the
    // caller would be handed a currentSessionId() for a session no reader can ever find, and
    // (the live case) the panel logs the failure and returns WITHOUT clearing it, so every
    // subsequent append targets a directory that is not a session.
    const AiSessionInfo previous = m_current_session;
    m_current_session.id = id;
    m_current_session.title = fallbackTitle(title);
    m_current_session.path = path;
    m_current_session.created_at = QDateTime::currentDateTimeUtc();
    m_current_session.updated_at = m_current_session.created_at;
    m_current_session.has_prompt = false;  // never the previous session's flag
    // H6: a new chat is no copy and has finished no turn (a fork or a rewind says otherwise).
    m_current_session.forked_from = QString();
    m_current_session.finished_turns = 0;
    if (!writeManifest(error_message)) {
        m_current_session = previous;  // never present a session that is not on disk
        return false;
    }
    releaseSessionHold(std::exchange(m_open_folder_key, holdSessionOpen(m_current_session.path)));
    clearArtifactDirectoryPins();
    QString retention_error;
    // The write lock is held here, so the id is passed in: the public entry point's read lock
    // on the same QReadWriteLock would wait on this thread's own write lock forever.
    (void)pruneSessionFolders(kAiSessionRetentionCount,
                              m_current_session.id,
                              kAiSessionPrunePerStartLimit,
                              &retention_error);
    if (!retention_error.isEmpty()) {
        // The new session exists; an old one that could not be removed is retried next time.
        sak::logWarning("{}", retention_error.toStdString());
    }
    return true;
}

bool ConversationStore::openSession(const QString& session_id, QString* error_message) {
    const QWriteLocker locker(&m_lock);
    const QString path = sessionPath(session_id);
    if (path.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Invalid AI session id: %1").arg(session_id);
        }
        return false;
    }
    // Recorded open before its manifest is read: a history-facts backfill either rewrote it
    // already (and this read sees its facts) or now sees it open and leaves it alone.
    const QString held_key = holdSessionOpen(path);
    const auto not_opened = [&held_key] {
        releaseSessionHold(held_key);
    };
    QStringList errors;
    std::optional<ParsedManifest> info;
    const auto consume = [&info, &errors](const QString& directory_name,
                                          const QString& session_path,
                                          const QByteArray& bytes) {
        info = parseManifestBytes(directory_name, session_path, bytes, &errors);
        return info.has_value();
    };
    // Read under the manifest lock, as a listing reads each manifest: another holder's replace of
    // this manifest waits for the read.
    const detail::StoreChildFileLoadOptions options{
        .policy = manifestLoadPolicy(),
        .hooks = manifestLoadHooks(),
        .consume = consume,
        .file_lock = &manifestMutex(),
    };
    const detail::StoreChildFileLoadResult loaded =
        detail::loadStoreChildDirectoryFile(m_root_dir, session_id, options, &errors);
    if (loaded == detail::StoreChildFileLoadResult::Missing) {
        not_opened();
        setError(error_message, QStringLiteral("AI session not found: %1").arg(session_id));
        return false;
    }
    if (loaded != detail::StoreChildFileLoadResult::Loaded || !info) {
        not_opened();
        setError(error_message,
                 errors.isEmpty()
                     ? QStringLiteral("AI session manifest invalid: %1").arg(session_id)
                     : errors.join(QStringLiteral("; ")));
        return false;
    }
    clearArtifactDirectoryPins();
    releaseSessionHold(std::exchange(m_open_folder_key, held_key));
    m_current_session = info->info;
    if (!info->has_prompt_recorded) {
        // A manifest from before has_prompt existed: answer it from the transcript once and
        // record it, so the session picker never needs this transcript again.
        m_current_session.has_prompt = sessionHasUserPrompt(m_current_session.path);
        QString backfill_error;
        if (!writeManifest(&backfill_error)) {
            sak::logWarning("AI session manifest backfill failed: {}",
                            backfill_error.toStdString());
        }
    }
    return true;
}

void ConversationStore::clearCurrentSession() {
    const QWriteLocker locker(&m_lock);
    clearArtifactDirectoryPins();
    releaseSessionHold(std::exchange(m_open_folder_key, QString()));
    m_current_session = {};
}

bool ConversationStore::recordFinishedTurn(const QString& session_id, QString* error_message) {
    const QWriteLocker locker(&m_lock);
    if (session_id.isEmpty() || session_id != m_current_session.id ||
        !m_current_session.finished_turns.has_value()) {
        return true;
    }
    const int before = *m_current_session.finished_turns;
    m_current_session.finished_turns = before + 1;
    if (writeManifest(error_message)) {
        return true;
    }
    m_current_session.finished_turns = before;
    return false;
}

bool ConversationStore::recordCopiedFrom(const QString& source_session_id,
                                         int kept_turns,
                                         QString* error_message) {
    const QWriteLocker locker(&m_lock);
    if (m_current_session.id.isEmpty()) {
        setError(error_message, QStringLiteral("No active AI session"));
        return false;
    }
    const AiSessionInfo before = m_current_session;
    m_current_session.forked_from = source_session_id;
    m_current_session.finished_turns = kept_turns;
    if (writeManifest(error_message, TurnCountWrite::Exact)) {
        return true;
    }
    m_current_session = before;
    return false;
}

bool ConversationStore::recordOpenChatFacts(const QString& session_id,
                                            const AiChatHistoryFacts& facts,
                                            QString* error_message) {
    const QWriteLocker locker(&m_lock);
    if (session_id.isEmpty() || session_id != m_current_session.id ||
        (m_current_session.forked_from == facts.forked_from &&
         m_current_session.finished_turns == facts.finished_turns)) {
        return true;
    }
    const AiSessionInfo before = m_current_session;
    m_current_session.forked_from = facts.forked_from;
    m_current_session.finished_turns = facts.finished_turns;
    // The log is the authority as a chat opens: its count is written as it is, a larger one on
    // disk (an overcount) corrected down.
    if (writeManifest(error_message, TurnCountWrite::Exact)) {
        return true;
    }
    m_current_session = before;
    return false;
}

std::optional<int> ConversationStore::transcriptUserPrompts(const QString& session_id,
                                                            QString* error_message) const {
    const QString path = sessionPath(session_id);
    if (path.isEmpty()) {
        setError(error_message, QStringLiteral("Invalid AI session id: %1").arg(session_id));
        return std::nullopt;
    }
    QString error;
    std::optional<int> prompts = transcriptUserPromptCount(path, &error);
    if (!prompts.has_value()) {
        setError(error_message, error);
    }
    return prompts;
}

bool ConversationStore::sessionOpenInAnyStore(const QString& session_path) {
    const QString key = sessionFolderKey(session_path);
    const QMutexLocker manifests(&manifestMutex());
    return openSessionFolders().contains(key);
}

bool ConversationStore::recordHistoryFacts(const AiSessionInfo& session,
                                           const AiChatHistoryFacts& facts,
                                           QString* error_message) const {
    const QString manifest_path = QDir(session.path).filePath(QString::fromLatin1(kManifestFile));
    if (sak::pathReparseUnsafe(manifest_path)) {
        setError(error_message,
                 QStringLiteral("Refusing history facts through a reparse point: %1")
                     .arg(manifest_path));
        return false;
    }
    // One step under the process-wide manifest lock: open nowhere, read as it is now, and only
    // the facts changed.
    const QString held_key = sessionFolderKey(session.path);
    const QMutexLocker manifests(&manifestMutex());
    if (openSessionFolders().contains(held_key)) {
        setError(error_message,
                 QStringLiteral("AI session %1 is open, so its history facts are its store's")
                     .arg(session.id));
        return false;
    }
    QStringList errors;
    const auto on_disk = readManifestOnDisk(m_root_dir, session.id, &errors);
    if (!on_disk) {
        setError(error_message,
                 errors.isEmpty()
                     ? QStringLiteral("AI session manifest invalid: %1").arg(manifest_path)
                     : errors.join(QStringLiteral("; ")));
        return false;
    }
    // Recorded since @p session was listed (the chat was opened, counted and closed meanwhile):
    // what its store wrote is newer than the log this backfill read, so it stays.
    if (on_disk->parsed.info.hasHistoryFacts()) {
        return true;
    }
    // Only the facts: has_prompt, absent from a manifest written before it existed, stays absent
    // (the session picker then answers it from the transcript), and every other key stays.
    const QJsonObject written{
        {QStringLiteral("forked_from"), facts.forked_from},
        {QStringLiteral("finished_turns"), facts.finished_turns},
    };
    return replaceStoreFile(manifest_path,
                            mergedManifest(on_disk->object, written),
                            QStringLiteral("Could not write manifest %1").arg(manifest_path),
                            error_message);
}

bool ConversationStore::renameCurrentSession(const QString& title, QString* error_message) {
    const QWriteLocker locker(&m_lock);
    const QString trimmed = fallbackTitle(title);
    if (m_current_session.id.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session");
        }
        return false;
    }
    const QString old_artifact_name = safeArtifactDirectoryName(m_current_session.title,
                                                                m_current_session.id);
    const QString new_artifact_name = safeArtifactDirectoryName(trimmed, m_current_session.id);
    const QString artifacts_root = QDir(currentSessionPath()).filePath(QStringLiteral("artifacts"));
    // Retained directory handles deliberately deny rename/delete. Release this session's pins
    // before the explicit artifact rename; later path requests repin the resulting directory.
    clearArtifactDirectoryPins();
    const ArtifactRenameOutcome outcome = renameArtifactDirectory(
        old_artifact_name, new_artifact_name, artifacts_root, error_message);
    if (outcome == ArtifactRenameOutcome::Failed) {
        return false;
    }

    // THE DIRECTORY HAS ALREADY MOVED AT THIS POINT. Readers derive the artifact directory from
    // the CURRENT title, so if the manifest write now fails and nothing is undone, the manifest
    // still names the old title while the artifacts sit under the new one -- and every artifact
    // of that session becomes unreachable. Roll the move back when it was reversible.
    const QString previous_title = m_current_session.title;
    const QDateTime previous_updated = m_current_session.updated_at;
    m_current_session.title = trimmed;
    m_current_session.updated_at = QDateTime::currentDateTimeUtc();
    if (writeManifest(error_message)) {
        return true;
    }

    m_current_session.title = previous_title;
    m_current_session.updated_at = previous_updated;
    if (outcome == ArtifactRenameOutcome::Renamed) {
        QString rollback_error;
        if (renameArtifactDirectory(
                new_artifact_name, old_artifact_name, artifacts_root, &rollback_error) ==
                ArtifactRenameOutcome::Failed &&
            error_message != nullptr) {
            // Both the rename and its rollback failed. Say so: the artifacts are under the new
            // name while the manifest names the old one, and only a human can reconcile that.
            *error_message += QStringLiteral(
                                  "; artifact directory could not be restored to '%1' "
                                  "and now sits under '%2': %3")
                                  .arg(old_artifact_name, new_artifact_name, rollback_error);
        }
    }
    return false;
}

namespace {

// Renamed by a handle opened without following a link, into the artifacts folder held the same
// way (F-L4-1). A refusal says why: a handle another process holds inside the folder (an open
// artifact, a scanner) surfaces as the Windows or NT status that refused it.
std::expected<void, QString> moveArtifactFolder(const QString& old_path,
                                                const QString& artifacts_root,
                                                const QString& new_name) {
    const auto held_root = sak::app_paths::holdFolder(artifacts_root, false);
    if (!held_root) {
        return std::unexpected(held_root.error());
    }
    return sak::no_follow::moveInto(
        old_path, *held_root, new_name, sak::no_follow::Publish::NoReplace);
}

}  // namespace

ConversationStore::ArtifactRenameOutcome ConversationStore::renameArtifactDirectory(
    const QString& old_name,
    const QString& new_name,
    const QString& artifacts_root,
    QString* error_message) {
    if (old_name == new_name || !QDir(artifacts_root).exists()) {
        return ArtifactRenameOutcome::NoChange;
    }
    QDir root_dir(artifacts_root);
    const QString old_path = root_dir.filePath(old_name);
    const QString new_path = root_dir.filePath(new_name);
    // A case-only rename ("Foo" -> "foo") produces different names but the same
    // physical directory on case-insensitive filesystems. Merging then
    // removeRecursively-ing the "source" would delete every artifact, so treat a
    // canonically-identical target as an in-place rename (manifest update only).
    const QString old_canonical = QFileInfo(old_path).canonicalFilePath();
    const QString new_canonical = QFileInfo(new_path).canonicalFilePath();
    // Case-insensitive: on Windows canonicalFilePath preserves the requested case,
    // so "Foo" and "foo" (the same NTFS directory) yield case-different strings.
    const bool same_physical_dir =
        !old_canonical.isEmpty() &&
        QString::compare(old_canonical, new_canonical, Qt::CaseInsensitive) == 0;
    if (!QDir(old_path).exists() || same_physical_dir) {
        return ArtifactRenameOutcome::NoChange;
    }
    if (QDir(new_path).exists()) {
        if (error_message != nullptr) {
            *error_message =
                QStringLiteral("Artifact destination already exists; refusing merge: %1")
                    .arg(new_path);
        }
        return ArtifactRenameOutcome::Failed;
    }
    const std::expected<void, QString> moved =
        moveArtifactFolder(old_path, artifacts_root, new_name);
    if (moved) {
        return ArtifactRenameOutcome::Renamed;  // reversible: the caller can rename back
    }
    if (error_message != nullptr) {
        *error_message = QStringLiteral("Could not rename artifact directory '%1' to '%2' (%3)")
                             .arg(old_path, new_path, moved.error());
    }
    return ArtifactRenameOutcome::Failed;
}

bool ConversationStore::appendTranscript(const QString& role,
                                         const QString& text,
                                         const QJsonObject& metadata,
                                         QString* error_message) {
    const QWriteLocker locker(&m_lock);
    const QString redacted_role = redactSecrets(role);
    const QString redacted_text = redactSecrets(text);
    const QJsonObject redacted_metadata = redactSecretsInJson(metadata);
    QJsonObject obj;
    obj[QStringLiteral("role")] = redacted_role;
    obj[QStringLiteral("text")] = redacted_text;
    obj[QStringLiteral("metadata")] = redacted_metadata;
    if (!appendJsonLine(QString::fromLatin1(kTranscriptFile), obj, error_message)) {
        return false;
    }
    m_current_session.updated_at = QDateTime::currentDateTimeUtc();
    m_current_session.has_prompt = m_current_session.has_prompt || transcriptLineIsUserPrompt(obj);
    return writeManifest(error_message);
}

bool ConversationStore::appendTurnRecords(const QVector<QJsonObject>& records,
                                          QString* error_message) const {
    const QWriteLocker locker(&m_lock);
    return std::ranges::all_of(records, [this, error_message](const QJsonObject& record) {
        return appendJsonLine(QString::fromLatin1(kTurnsFile), record, error_message);
    });
}

std::optional<QVector<QJsonObject>> ConversationStore::loadTurnRecords(
    const QString& session_id, QString* error_message) const {
    const QString session_path = sessionPath(session_id);
    if (session_path.isEmpty()) {
        setError(error_message,
                 QStringLiteral("Invalid AI session id for turn history: %1").arg(session_id));
        return std::nullopt;
    }
    return loadSessionRecords(session_path,
                              QString::fromLatin1(kTurnsFile),
                              QStringLiteral("Turn history"),
                              kMaxTurnsJsonlBytes,
                              error_message);
}

bool ConversationStore::appendItemRecords(const QVector<QJsonObject>& records,
                                          QString* error_message) const {
    const QWriteLocker locker(&m_lock);
    return std::ranges::all_of(records, [this, error_message](const QJsonObject& record) {
        return appendJsonLine(QString::fromLatin1(kItemsFile), record, error_message);
    });
}

std::optional<QVector<QJsonObject>> ConversationStore::loadItemRecords(
    const QString& session_id, QString* error_message) const {
    const QString session_path = sessionPath(session_id);
    if (session_path.isEmpty()) {
        setError(error_message,
                 QStringLiteral("Invalid AI session id for the item log: %1").arg(session_id));
        return std::nullopt;
    }
    return loadSessionRecords(session_path,
                              QString::fromLatin1(kItemsFile),
                              QStringLiteral("Item log"),
                              kMaxItemsJsonlBytes,
                              error_message);
}

std::optional<QVector<QJsonObject>> ConversationStore::loadTranscriptRecords(
    const QString& session_id, QString* error_message) const {
    const QString session_path = sessionPath(session_id);
    if (session_path.isEmpty()) {
        setError(
            error_message,
            QStringLiteral("Invalid AI session id for transcript records: %1").arg(session_id));
        return std::nullopt;
    }
    return loadSessionRecords(session_path,
                              QString::fromLatin1(kTranscriptFile),
                              QStringLiteral("Transcript"),
                              kMaxTranscriptJsonlBytes,
                              error_message);
}

std::optional<QVector<QJsonObject>> ConversationStore::loadSessionRecords(
    const QString& session_path,
    const QString& filename,
    const QString& label,
    qint64 file_cap,
    QString* error_message) {
    QVector<QJsonObject> records;
    if (!detail::visitSessionRecords(
            {
                .path = QDir(session_path).filePath(filename),
                .label = label,
                .file_cap = file_cap,
                .error_message = error_message,
                .aggregate_bytes = nullptr,
            },
            [&records](const QJsonObject& object) { records.append(object); })) {
        return std::nullopt;
    }
    return records;
}

bool ConversationStore::appendCommand(const QString& command,
                                      const QJsonObject& result,
                                      QString* error_message) {
    const QWriteLocker locker(&m_lock);
    // Redact at the persistence boundary: some callers (tool-result recorder,
    // workflow PowerShell runner) pass the raw command/preview, which can contain
    // passwords or API keys. This is the single point every command record and its
    // durable command record passes through.
    //
    // THE RESULT IS REDACTED TOO, and that is not belt-and-braces. Only the command string used
    // to be cleaned, while `result` -- the tool result, i.e. the CAPTURED STDOUT/STDERR of the
    // command (ai_tool_result_recorder passes request.result_json; the panel passes the workflow
    // result) -- used to be written verbatim into the command log. A token echoed by a command,
    // or a config dump, landed unredacted in durable session data.
    const QString redacted_command = redactSecrets(command);
    const QJsonObject redacted_result = redactSecretsInJson(result);
    QJsonObject obj;
    obj[QStringLiteral("command")] = redacted_command;
    obj[QStringLiteral("result")] = redacted_result;
    if (!appendJsonLine(QString::fromLatin1(kCommandsFile), obj, error_message)) {
        return false;
    }
    m_current_session.updated_at = QDateTime::currentDateTimeUtc();
    return writeManifest(error_message);
}

QString ConversationStore::commandLogPath(const QString& command_id,
                                          const QString& suffix,
                                          QString* error_message) const {
    const QReadLocker locker(&m_lock);
    if (m_current_session.id.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session");
        }
        return {};
    }
    const QString safe_id = sanitizeLogToken(command_id, QStringLiteral("cmd"));
    const QString safe_suffix = sanitizeLogToken(suffix, QStringLiteral("output"));
    const QString logs_dir = pinnedArtifactDirectory(QStringLiteral("logs"), error_message);
    if (logs_dir.isEmpty()) {
        return {};
    }
    return QDir(logs_dir).filePath(QStringLiteral("%1_%2.txt").arg(safe_id, safe_suffix));
}

QString ConversationStore::artifactSubdir(const QString& subdir, QString* error_message) const {
    const QReadLocker locker(&m_lock);
    const QString trimmed_subdir = subdir.trimmed();
    if (trimmed_subdir.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Artifact subdir is empty");
        }
        return {};
    }
    return pinnedArtifactDirectory(trimmed_subdir, error_message);
}

QString ConversationStore::artifactRootDirectory(QString* error_message) const {
    const QReadLocker locker(&m_lock);
    if (m_current_session.id.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session");
        }
        return {};
    }
    return pinnedArtifactDirectory({}, error_message);
}

detail::StoreDirectoryPin ConversationStore::pinnedArtifactDirectoryPin(
    const QString& subdir, QString* error_message) const {
    QStringList components{m_current_session.id,
                           QStringLiteral("artifacts"),
                           safeArtifactDirectoryName(m_current_session.title,
                                                     m_current_session.id)};
    if (!subdir.isEmpty()) {
        const auto nested = artifactSubdirComponents(subdir, error_message);
        if (!nested) {
            return {};
        }
        components.append(*nested);
    }
    const QString key = components.join(QLatin1Char('/'));
    const QMutexLocker pin_locker(&m_artifact_pin_mutex);
    const auto existing = m_artifact_directory_pins.constFind(key);
    if (existing != m_artifact_directory_pins.constEnd() && existing->valid()) {
        if (error_message != nullptr) {
            error_message->clear();
        }
        return *existing;
    }
    const detail::StoreFileLoadHooks hooks = artifactDirectoryHooks();
    detail::StoreDirectoryPin pin =
        detail::pinOrCreateStoreDirectory(m_root_dir, components, 1, hooks, error_message);
    if (!pin.valid()) {
        return {};
    }
    m_artifact_directory_pins.insert(key, pin);
    return pin;
}

QString ConversationStore::pinnedArtifactDirectory(const QString& subdir,
                                                   QString* error_message) const {
    return pinnedArtifactDirectoryPin(subdir, error_message).path();
}

void ConversationStore::clearArtifactDirectoryPins() const {
    const QMutexLocker pin_locker(&m_artifact_pin_mutex);
    m_artifact_directory_pins.clear();
}

QString ConversationStore::artifactPath(const QString& subdir,
                                        const QString& filename,
                                        QString* error_message) const {
    const QReadLocker locker(&m_lock);
    const QString dir = artifactSubdir(subdir, error_message);
    if (dir.isEmpty()) {
        return {};
    }
    // Confine the model-supplied filename to the artifact subdir: QDir::filePath
    // returns an absolute path verbatim and does not resolve "..", so without this
    // an artifact write could overwrite an arbitrary file.
    const QString base = QDir::cleanPath(dir);
    const QString resolved = QDir::cleanPath(QDir(dir).filePath(filename));
    // An empty or dot-only filename resolves to the DIRECTORY itself, which the containment
    // check below then accepts (resolved == base) and returns as a successful FILE path. The
    // caller opens it, and a write to a directory fails at a point where the error no longer
    // names the cause. Reject it here: this function promises a path to a file.
    if (resolved == base) {
        if (error_message != nullptr) {
            *error_message =
                QStringLiteral("Artifact filename does not name a file: '%1'").arg(filename);
        }
        return {};
    }
    if (!resolved.startsWith(base + QLatin1Char('/'))) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Artifact filename escapes the artifact directory: %1")
                                 .arg(filename);
        }
        return {};
    }
    return resolved;
}

QString ConversationStore::writeArtifactFile(const QString& subdir,
                                             const QString& filename,
                                             const QByteArray& bytes,
                                             QString* error_message) const {
    const QReadLocker locker(&m_lock);
    if (m_current_session.id.isEmpty()) {
        setError(error_message, QStringLiteral("No active AI session for artifact write"));
        return {};
    }
    const detail::StoreDirectoryPin directory = pinnedArtifactDirectoryPin(subdir, error_message);
    if (!directory.valid()) {
        return {};
    }
    return detail::writePinnedStoreFile(
        directory, filename, bytes, artifactLeafHooks(), error_message);
}

QString ConversationStore::copyArtifactFile(const QString& subdir,
                                            const QString& filename,
                                            const QString& source_path,
                                            QString* error_message) const {
    const QReadLocker locker(&m_lock);
    if (m_current_session.id.isEmpty()) {
        setError(error_message, QStringLiteral("No active AI session for artifact copy"));
        return {};
    }
    const detail::StoreDirectoryPin directory = pinnedArtifactDirectoryPin(subdir, error_message);
    if (!directory.valid()) {
        return {};
    }
    return detail::copyPinnedStoreFile(directory, filename, source_path, error_message);
}

QString ConversationStore::writeCommandLog(const QString& command_id,
                                           const QString& suffix,
                                           const QByteArray& bytes,
                                           QString* error_message) const {
    const QString safe_id = sanitizeLogToken(command_id, QStringLiteral("cmd"));
    const QString safe_suffix = sanitizeLogToken(suffix, QStringLiteral("output"));
    return writeArtifactFile(QStringLiteral("logs"),
                             QStringLiteral("%1_%2.txt").arg(safe_id, safe_suffix),
                             bytes,
                             error_message);
}

bool ConversationStore::appendContext(const QString& kind,
                                      const QString& label,
                                      const QString& path,
                                      qint64 size_bytes,
                                      QString* error_message) {
    QJsonObject obj;
    obj[QStringLiteral("kind")] = kind;
    obj[QStringLiteral("label")] = label;
    obj[QStringLiteral("path")] = path;
    obj[QStringLiteral("size_bytes")] = static_cast<double>(size_bytes);
    return appendContextRecord(obj, error_message);
}

QString ConversationStore::memoryText(int max_chars, QString* error_message) const {
    const QReadLocker locker(&m_lock);
    if (m_current_session.id.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session");
        }
        return {};
    }
    const QString memory_path =
        QDir(currentSessionPath()).filePath(QString::fromLatin1(kMemoryFile));
    if (!QFileInfo::exists(memory_path)) {
        return {};
    }
    const auto memory = readMemoryFile(memory_path, error_message);
    if (!memory.has_value()) {
        return {};
    }
    QString text = *memory;
    if (max_chars > 0 && text.size() > max_chars) {
        text = text.right(max_chars);
        text.prepend(QStringLiteral("[older working memory omitted]\n\n"));
    }
    return text.trimmed();
}

bool ConversationStore::appendMemoryEntry(const QString& kind,
                                          const QString& title,
                                          const QString& text,
                                          QString* error_message) {
    const QWriteLocker locker(&m_lock);
    if (m_current_session.id.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session");
        }
        return false;
    }
    const QString body = text.trimmed();
    if (body.isEmpty()) {
        return true;
    }
    const QString memory_path =
        QDir(currentSessionPath()).filePath(QString::fromLatin1(kMemoryFile));
    if (!ensureMemoryFileInitialized(memory_path, error_message)) {
        return false;
    }
    const QString heading =
        QStringLiteral("## %1 - %2 - %3\n").arg(nowIso(), oneLine(kind), oneLine(title));
    QByteArray record = heading.toUtf8();
    record += body.left(kMemoryAppendMaxChars).toUtf8();
    record += "\n\n";
    if (!appendMemoryRecord(memory_path, record, error_message)) {
        return false;
    }
    if (!trimMemoryFile(memory_path, error_message)) {
        return false;
    }
    m_current_session.updated_at = QDateTime::currentDateTimeUtc();
    return writeManifest(error_message);
}

bool ConversationStore::writeUsage(const TokenUsage& turn,
                                   const TokenUsage& session_total,
                                   QString* error_message) {
    const QWriteLocker locker(&m_lock);
    if (m_current_session.id.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session");
        }
        return false;
    }

    QJsonObject root;
    root[QStringLiteral("updated_at")] = nowIso();
    root[QStringLiteral("last_turn")] = usageToJson(turn);
    root[QStringLiteral("session_total")] = usageToJson(session_total);

    if (!replaceStoreFile(QDir(currentSessionPath()).filePath(QString::fromLatin1(kUsageFile)),
                          QJsonDocument(root).toJson(QJsonDocument::Indented),
                          QStringLiteral("Could not write usage"),
                          error_message)) {
        return false;
    }
    m_current_session.updated_at = QDateTime::currentDateTimeUtc();
    return writeManifest(error_message);
}

QString ConversationStore::sessionPath(const QString& session_id) const {
    // Confine session_id to a direct child of the session root: an id containing a path
    // separator, an absolute path, or a ".." segment must not resolve to (or above) the
    // root. Fail closed with an empty path so downstream file ops simply find nothing
    // rather than reading/writing outside the session tree.
    const QString base = QDir::cleanPath(m_root_dir);
    const QString resolved = QDir::cleanPath(QDir(m_root_dir).filePath(session_id));
    if (resolved == base || !resolved.startsWith(base + QLatin1Char('/'))) {
        return {};
    }
    return resolved;
}

QString ConversationStore::currentSessionPath() const {
    return sessionPath(m_current_session.id);
}

bool ConversationStore::writeManifest(QString* error_message, TurnCountWrite counts) const {
    if (m_current_session.id.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session");
        }
        return false;
    }

    const QString manifest_path =
        QDir(currentSessionPath()).filePath(QString::fromLatin1(kManifestFile));
    // Every manifest write of this process under one lock (recordHistoryFacts, and each manifest
    // a listing reads). The manifest is read again under it, and this store's keys are laid over
    // what is there: a key a newer S.A.K. wrote stays, and so (an ordinary write) does a larger
    // finished-turn count another holder wrote.
    const QMutexLocker manifests(&manifestMutex());
    beforeManifestWrite(manifest_path);  // the test hook (under the lock): the write happens next
    QStringList ignored;  // missing (a new chat) or unreadable: written whole from this record
    const auto on_disk = readManifestOnDisk(m_root_dir, m_current_session.id, &ignored);
    QJsonObject known = manifestObject(m_current_session);
    if (on_disk) {
        noteLargerTurnCount(m_current_session.id, on_disk->parsed.info, known);
        if (counts == TurnCountWrite::KeepLarger) {
            keepRecordedTurns(on_disk->parsed.info, &known);
        }
    }
    return replaceStoreFile(manifest_path,
                            mergedManifest(on_disk ? on_disk->object : QJsonObject(), known),
                            QStringLiteral("Could not write manifest"),
                            error_message);
}

namespace {

qint64 sessionJsonlFileCap(const QString& filename) {
    if (filename == QLatin1String(kTranscriptFile)) {
        return kMaxTranscriptJsonlBytes;
    }
    if (filename == QLatin1String(kCommandsFile)) {
        return kMaxCommandsJsonlBytes;
    }
    if (filename == QLatin1String(kContextFile)) {
        return kMaxContextJsonlBytes;
    }
    if (filename == QLatin1String(kTurnsFile)) {
        return kMaxTurnsJsonlBytes;
    }
    if (filename == QLatin1String(kItemsFile)) {
        return kMaxItemsJsonlBytes;
    }
    return 0;
}

}  // namespace

bool ConversationStore::appendJsonLine(const QString& filename,
                                       QJsonObject object,
                                       QString* error_message) const {
    if (m_current_session.id.isEmpty()) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session");
        }
        return false;
    }

    return detail::appendSessionRecord(currentSessionPath(),
                                       filename,
                                       sessionJsonlFileCap(filename),
                                       std::move(object),
                                       error_message);
}

QJsonObject ConversationStore::usageToJson(const TokenUsage& usage) {
    return TokenUsageTracker::toJson(usage);
}

QString ConversationStore::safeArtifactDirectoryName(const QString& title,
                                                     const QString& fallback_id) {
    QString safe = title.simplified();
    if (safe.isEmpty()) {
        safe = fallback_id.trimmed();
    }
    safe.replace(QRegularExpression(QStringLiteral(R"([<>:"/\\|?*\x00-\x1f])")),
                 QStringLiteral("_"));
    safe.replace(QRegularExpression(QStringLiteral(R"(\s+)")), QStringLiteral(" "));
    safe = safe.trimmed().left(kSafeFilenameMaxChars);
    // Windows SILENTLY STRIPS trailing dots and spaces from a path component, so a title ending
    // in '.' does not name the directory it appears to: "Report." and "Report" resolve to the
    // SAME directory, and two sessions with those titles would share one artifact folder and
    // overwrite each other's files. Strip them here so the name we compute is the name the
    // filesystem uses.
    while (!safe.isEmpty() &&
           (safe.endsWith(QLatin1Char('.')) || safe.endsWith(QLatin1Char(' ')))) {
        safe.chop(1);
    }
    // A name that is only dots ("." / ".." / "...") would traverse or alias the parent
    // directory, so collapse it to the safe fallback rather than let it name the dir.
    const bool all_dots = !safe.isEmpty() && std::ranges::all_of(safe, [](QChar ch) {
        return ch == QLatin1Char('.');
    });
    // The DOS device names are reserved on Windows for every extension and in every case, so
    // mkpath on one of them FAILS -- and artifactRootDirectory then returns empty, which makes
    // every artifact write in that session fail for a reason no message would explain. A chat
    // titled "CON" or "aux" is perfectly ordinary, so fall back rather than break the session.
    if (safe.isEmpty() || all_dots || isWindowsReservedName(safe)) {
        safe = QStringLiteral("AI Session");
    }
    return safe;
}

}  // namespace sak::ai
