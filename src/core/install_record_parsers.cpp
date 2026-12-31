// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file install_record_parsers.cpp
/// @brief Pure readers of what an installer recorded.
///
/// Ported from WinAppMigrator, MIT, Copyright (c) 2026 Randy Northrup:
/// crates/winappmigrator-core/src/install_source.rs (parse_inno_log, inno_log_body, inno_strings,
/// inno_registry_key, minimal_install_roots, cover_recorded_files, owned_segment_count,
/// is_shared_segments). See THIRD_PARTY_LICENSES.md. Unlike the original, every structural fault
/// refuses the whole log: an uninstaller's leftovers are deleted on the strength of it.

#include "sak/install_record_parsers.h"

#include <QMap>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cstring>
#include <utility>

namespace sak {

namespace {

// -- Inno Setup's log layout (Inno Setup's UninstLog.pas; see the file comment) --
constexpr qsizetype kInnoHeaderLength = 448;
constexpr qsizetype kInnoEndOffsetField = 328;
constexpr qsizetype kInnoSignatureLength = 64;
constexpr qsizetype kInnoBlockHeaderLength = 12;
constexpr qsizetype kInnoRecordHeaderLength = 10;
constexpr qsizetype kInnoRecordExtraOffset = 2;
constexpr qsizetype kInnoRecordSizeOffset = 6;
constexpr qsizetype kInnoBlockNotSizeOffset = 4;
constexpr std::uint16_t kInnoDeleteFile = 0x82;
constexpr std::uint16_t kInnoRegDeleteEntireKey = 0x86;
constexpr std::uint16_t kInnoRegClearValue = 0x87;
constexpr std::uint16_t kInnoRegDeleteKeyIfEmpty = 0x88;
constexpr std::uint16_t kInnoRegDeleteValue = 0x89;
constexpr unsigned char kInnoStringEnd = 0xFF;
constexpr unsigned char kInnoStringLength32 = 0xFE;
constexpr unsigned char kInnoStringLength16 = 0xFD;
constexpr std::uint32_t kInnoRegView64Bit = 0x01'00'00'00;
constexpr std::uint32_t kInnoRegRootMask = 0x00'FF'FF'FF;
constexpr std::uint32_t kInnoRegRootClasses = 0;
constexpr std::uint32_t kInnoRegRootCurrentUser = 1;
constexpr std::uint32_t kInnoRegRootLocalMachine = 2;
constexpr qsizetype kInnoLogNameLength = 12;  // "unins000.dat"
constexpr qsizetype kUtf16UnitBytes = 2;
constexpr qsizetype kLength32Bytes = 4;
constexpr qsizetype kLength16Bytes = 2;
constexpr unsigned char kUtf16BomFirst = 0xFF;
constexpr unsigned char kUtf16BomSecond = 0xFE;
constexpr qsizetype kRootMinimumSegments = 2;  // a drive and one folder
constexpr qsizetype kExecutableFolderMinimumSegments = 3;
constexpr qsizetype kParentOfLeafFromEnd = 2;  // the folder that holds a root's leaf
QString kLongPathPrefix() {
    return QStringLiteral("\\\\?\\");
}

template <typename T>
std::optional<T> readLittleEndian(const QByteArray& data, qsizetype offset) {
    if (offset < 0 || offset + static_cast<qsizetype>(sizeof(T)) > data.size()) {
        return std::nullopt;
    }
    T value{};
    std::memcpy(&value, data.constData() + offset, sizeof(T));  // Windows is little-endian
    return value;
}

/// The joined bodies of the log's blocks, or std::nullopt when any block before the end offset
/// fails its size check or the end offset lies outside the data.
std::optional<QByteArray> innoLogBody(const QByteArray& data) {
    const auto end_field = readLittleEndian<std::uint32_t>(data, kInnoEndOffsetField);
    if (!end_field) {
        return std::nullopt;
    }
    const auto end = static_cast<qsizetype>(*end_field);
    if (end > data.size() || end < kInnoHeaderLength + kInnoBlockHeaderLength) {
        return std::nullopt;
    }
    QByteArray body;
    qsizetype offset = kInnoHeaderLength;
    while (offset < end) {
        const auto size = readLittleEndian<std::uint32_t>(data, offset);
        const auto not_size = readLittleEndian<std::uint32_t>(data,
                                                              offset + kInnoBlockNotSizeOffset);
        const qsizetype start = offset + kInnoBlockHeaderLength;
        if (!size || !not_size || *size != ~*not_size || start + *size > end) {
            return std::nullopt;
        }
        body.append(data.constData() + start, static_cast<qsizetype>(*size));
        offset = start + static_cast<qsizetype>(*size);
    }
    return body;
}

/// One string's byte length (negative: UTF-16) from the tag at @p offset, advancing past it.
std::optional<qint64> innoStringLength(const QByteArray& record, qsizetype& offset) {
    const auto tag = static_cast<unsigned char>(record.at(offset));
    ++offset;
    if (tag == kInnoStringLength32) {
        const auto length = readLittleEndian<std::int32_t>(record, offset);
        offset += kLength32Bytes;
        return length ? std::optional<qint64>(*length) : std::nullopt;
    }
    if (tag == kInnoStringLength16) {
        const auto length = readLittleEndian<std::uint16_t>(record, offset);
        offset += kLength16Bytes;
        return length ? std::optional<qint64>(*length) : std::nullopt;
    }
    return static_cast<qint64>(tag);
}

/// A record's strings, or std::nullopt when one runs past the record or the end marker is missing.
std::optional<QStringList> innoStrings(const QByteArray& record) {
    QStringList strings;
    qsizetype offset = 0;
    while (offset < record.size()) {
        if (static_cast<unsigned char>(record.at(offset)) == kInnoStringEnd) {
            return strings;
        }
        const std::optional<qint64> length = innoStringLength(record, offset);
        if (!length) {
            return std::nullopt;
        }
        const qint64 bytes = *length < 0 ? -*length : *length;
        if (bytes > record.size() - offset || (*length < 0 && bytes % kUtf16UnitBytes != 0)) {
            return std::nullopt;
        }
        const QByteArray text = record.mid(offset, static_cast<qsizetype>(bytes));
        strings.append(*length < 0
                           ? QString::fromUtf16(reinterpret_cast<const char16_t*>(text.constData()),
                                                text.size() / kUtf16UnitBytes)
                           : QString::fromLatin1(text));
        offset += static_cast<qsizetype>(bytes);
    }
    return std::nullopt;  // no end marker
}

std::optional<RecordedRegistryEntry> innoRegistryEntry(std::uint32_t extra,
                                                       const QString& path,
                                                       const QString* value) {
    QString root;
    switch (extra & kInnoRegRootMask) {
    case kInnoRegRootClasses:
        root = QStringLiteral("HKCR");
        break;
    case kInnoRegRootCurrentUser:
        root = QStringLiteral("HKCU");
        break;
    case kInnoRegRootLocalMachine:
        root = QStringLiteral("HKLM");
        break;
    default:
        return std::nullopt;  // HKEY_USERS and the rest: never one program's
    }
    QString key = path;
    while (key.endsWith(QLatin1Char('\\'))) {
        key.chop(1);
    }
    if (key.isEmpty()) {
        return std::nullopt;  // the hive itself
    }
    RecordedRegistryEntry entry;
    entry.key_path = root + QLatin1Char('\\') + key;
    entry.whole_key = value == nullptr;
    entry.value_name = value == nullptr ? QString() : *value;
    entry.wow32 = (extra & kInnoRegView64Bit) == 0;
    return entry;
}

struct InnoRecord {
    std::uint16_t kind = 0;
    std::uint32_t extra = 0;
    QByteArray data;
};

void addInnoFile(const QString& recorded, InnoLogRecords& out, QSet<QString>& seen) {
    QString path = recorded;
    if (path.startsWith(kLongPathPrefix())) {
        path = path.mid(kLongPathPrefix().size());
    }
    const QString id = QStringLiteral("f|") + path.toLower();
    if (!seen.contains(id)) {
        seen.insert(id);
        out.files.append(path);
    }
}

void addInnoRegistry(const InnoRecord& record,
                     const QStringList& strings,
                     InnoLogRecords& out,
                     QSet<QString>& seen) {
    const QString* value = record.kind == kInnoRegClearValue || record.kind == kInnoRegDeleteValue
                               ? &strings.at(1)
                               : nullptr;
    const std::optional<RecordedRegistryEntry> entry =
        innoRegistryEntry(record.extra, strings.first(), value);
    if (!entry) {
        return;  // names no key one program could own; skipped, not malformed
    }
    const QString id = QStringLiteral("r|%1|%2|%3|%4")
                           .arg(entry->key_path.toLower(), entry->value_name.toLower())
                           .arg(entry->whole_key)
                           .arg(entry->wow32);
    if (!seen.contains(id)) {
        seen.insert(id);
        out.registry.append(*entry);
    }
}

/// Apply one record to @p out. False when its strings are malformed.
bool applyInnoRecord(const InnoRecord& record, InnoLogRecords& out, QSet<QString>& seen) {
    const bool is_file = record.kind == kInnoDeleteFile;
    const bool is_key = record.kind == kInnoRegDeleteEntireKey ||
                        record.kind == kInnoRegDeleteKeyIfEmpty;
    const bool is_value = record.kind == kInnoRegClearValue || record.kind == kInnoRegDeleteValue;
    if (!is_file && !is_key && !is_value) {
        return true;  // a record kind that names nothing to keep track of
    }
    const std::optional<QStringList> strings = innoStrings(record.data);
    const qsizetype needed = is_value ? 2 : 1;  // a value record names its key and the value
    if (!strings || strings->size() < needed) {
        return false;
    }
    if (is_file) {
        addInnoFile(strings->first(), out, seen);
    } else {
        addInnoRegistry(record, *strings, out, seen);
    }
    return true;
}

/// The record at @p offset in @p body, or std::nullopt when it runs past the log.
std::optional<InnoRecord> innoRecordAt(const QByteArray& body, qsizetype offset) {
    const auto kind = readLittleEndian<std::uint16_t>(body, offset);
    const auto extra = readLittleEndian<std::uint32_t>(body, offset + kInnoRecordExtraOffset);
    const auto size = readLittleEndian<std::uint32_t>(body, offset + kInnoRecordSizeOffset);
    const qsizetype start = offset + kInnoRecordHeaderLength;
    if (!kind || !extra || !size || std::cmp_greater(*size, body.size() - start)) {
        return std::nullopt;
    }
    return InnoRecord{
        .kind = *kind,
        .extra = *extra,
        .data = body.mid(start, static_cast<qsizetype>(*size)),
    };
}

}  // namespace

std::optional<InnoLogRecords> parseInnoUninstallLog(const QByteArray& data) {
    if (data.size() < kInnoHeaderLength ||
        !data.left(kInnoSignatureLength).contains("Inno Setup Uninstall Log")) {
        return std::nullopt;
    }
    const std::optional<QByteArray> body = innoLogBody(data);
    if (!body) {
        return std::nullopt;
    }
    InnoLogRecords out;
    QSet<QString> seen;
    qsizetype offset = 0;
    while (offset < body->size()) {
        const std::optional<InnoRecord> record = innoRecordAt(*body, offset);
        if (!record || !applyInnoRecord(*record, out, seen)) {
            return std::nullopt;  // a record or string that runs past what holds it
        }
        offset += kInnoRecordHeaderLength + record->data.size();
    }
    if (out.files.isEmpty() && out.registry.isEmpty()) {
        return std::nullopt;
    }
    return out;
}

bool isInnoLogName(const QString& name) {
    static const QRegularExpression kName(QStringLiteral("^unins\\d{3}\\.dat$"),
                                          QRegularExpression::CaseInsensitiveOption);
    return name.size() == kInnoLogNameLength && kName.match(name).hasMatch();
}

// -- NSIS ---------------------------------------------------------------------------------------

namespace {

QString decodeNsisLog(const QByteArray& data) {
    const bool utf16 = data.size() >= kUtf16UnitBytes &&
                       static_cast<unsigned char>(data.at(0)) == kUtf16BomFirst &&
                       static_cast<unsigned char>(data.at(1)) == kUtf16BomSecond;
    if (utf16) {
        return QString::fromUtf16(reinterpret_cast<const char16_t*>(data.constData()) + 1,
                                  (data.size() / kUtf16UnitBytes) - 1);
    }
    return QString::fromLocal8Bit(data);
}

bool isPlainAbsoluteLocalPath(const QString& line) {
    static const QRegularExpression kAbsolute(QStringLiteral(R"(^[A-Za-z]:\\[^:*?"<>|]*$)"));
    if (!kAbsolute.match(line).hasMatch()) {
        return false;
    }
    const QStringList parts = line.split(QLatin1Char('\\'));
    const bool has_control = std::ranges::any_of(line, [](QChar ch) { return ch.unicode() < ' '; });
    return !has_control && !parts.contains(QStringLiteral("..")) &&
           !parts.contains(QStringLiteral("."));
}

}  // namespace

std::optional<QStringList> parseNsisUninstallLog(const QByteArray& data) {
    QStringList paths;
    const QStringList lines = decodeNsisLog(data).split(QLatin1Char('\n'));
    for (QString line : lines) {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char(';')) ||
            line.startsWith(QLatin1Char('='))) {
            continue;
        }
        if (!isPlainAbsoluteLocalPath(line)) {
            return std::nullopt;  // not a format this reads: nothing in it is used
        }
        if (!paths.contains(line, Qt::CaseInsensitive)) {
            paths.append(line);
        }
    }
    if (paths.isEmpty()) {
        return std::nullopt;
    }
    return paths;
}

// -- Install roots --------------------------------------------------------------------------------

namespace {

/// Lower-case letters and digits only: "Notepad++ (x64)" folds to "notepadx64".
QString folded(const QString& text) {
    QString out;
    for (const QChar ch : text) {
        if (ch.isLetterOrNumber()) {
            out.append(ch.toLower());
        }
    }
    return out;
}

/// @p displayName without a trailing version and architecture: "7-Zip 25.01 (x64)" -> "7-Zip".
QString withoutVersion(const QString& display_name) {
    static const QRegularExpression kTail(
        QStringLiteral(R"((\s*\((x64|x86|64-bit|32-bit|[^)]*bit[^)]*)\))+$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression kVersion(QStringLiteral(R"(\s+v?\d[\d.\-a-z]*$)"),
                                             QRegularExpression::CaseInsensitiveOption);
    QString name = display_name.trimmed();
    name.remove(kTail);
    name.remove(kVersion);
    name.remove(kTail);
    return name.trimmed();
}

/// Company words a publisher's name carries that say nothing of which publisher it is.
bool isCompanyWord(const QString& word) {
    static const QSet<QString> kWords = {
        QStringLiteral("inc"),
        QStringLiteral("corp"),
        QStringLiteral("corporation"),
        QStringLiteral("ltd"),
        QStringLiteral("llc"),
        QStringLiteral("gmbh"),
        QStringLiteral("co"),
        QStringLiteral("company"),
        QStringLiteral("limited"),
        QStringLiteral("software"),
        QStringLiteral("project"),
        QStringLiteral("team"),
    };
    return kWords.contains(word);
}

const QSet<QString>& sharedRootNames() {
    // WinAppMigrator SHARED_FOLDER_NAMES (as leftover_cleanup_guard.h's cleanupSharedFolderNames).
    static const QSet<QString> kNames = {
        QStringLiteral("program files"),
        QStringLiteral("program files (x86)"),
        QStringLiteral("program files (arm)"),
        QStringLiteral("programdata"),
        QStringLiteral("common files"),
        QStringLiteral("microsoft shared"),
        QStringLiteral("appdata"),
        QStringLiteral("local"),
        QStringLiteral("locallow"),
        QStringLiteral("roaming"),
        QStringLiteral("programs"),
        QStringLiteral("users"),
        QStringLiteral("public"),
        QStringLiteral("documents"),
        QStringLiteral("desktop"),
        QStringLiteral("microsoft"),
        QStringLiteral("windows"),
        QStringLiteral("package cache"),
    };
    return kNames;
}

bool isExecutableFolderName(const QString& name) {
    static const QSet<QString> kNames = {
        QStringLiteral("bin"),
        QStringLiteral("bin64"),
        QStringLiteral("x64"),
        QStringLiteral("x86"),
        QStringLiteral("win32"),
        QStringLiteral("win64"),
        QStringLiteral("amd64"),
        QStringLiteral("cmd"),
        QStringLiteral("exe"),
        QStringLiteral("app"),
        QStringLiteral("application"),
        QStringLiteral("program"),
    };
    return kNames.contains(name.toLower());
}

bool isSharedSegments(const QStringList& segments) {
    if (segments.size() < kRootMinimumSegments) {
        return true;
    }
    const QString parent = segments.at(segments.size() - 2).toLower();
    return parent == QLatin1String("users") ||
           sharedRootNames().contains(segments.last().toLower());
}

struct RecordedEntry {
    QString file;
    QStringList folder;  ///< the folder segments, the drive first
};

qsizetype commonSegmentCount(const QVector<const RecordedEntry*>& entries, qsizetype known) {
    const QStringList& first = entries.first()->folder;
    qsizetype count = known;
    while (count < first.size()) {
        const QString& segment = first.at(count);
        const bool all_share = std::ranges::all_of(entries, [&](const RecordedEntry* entry) {
            return count < entry->folder.size() &&
                   entry->folder.at(count).compare(segment, Qt::CaseInsensitive) == 0;
        });
        if (!all_share) {
            break;
        }
        ++count;
    }
    return std::min(count, first.size());
}

qsizetype ownedSegmentCount(const QStringList& owner, const ProductNames& names) {
    const qsizetype count = owner.size();
    if (count >= kExecutableFolderMinimumSegments && isExecutableFolderName(owner.last()) &&
        !isSharedSegments(owner.first(count - 1)) &&
        !names.isVendorOnlyFolder(owner.at(count - kParentOfLeafFromEnd))) {
        return count - 1;
    }
    return count;
}

void coverRecordedFiles(const QVector<const RecordedEntry*>& entries,
                        qsizetype known_shared,
                        const ProductNames& names,
                        InstallRoots& roots) {
    if (entries.isEmpty()) {
        return;
    }
    const qsizetype common = commonSegmentCount(entries, known_shared);
    const QStringList owner = entries.first()->folder.first(common);
    const bool has_direct_files = std::ranges::any_of(
        entries, [common](const RecordedEntry* entry) { return entry->folder.size() == common; });
    const bool is_shared = isSharedSegments(owner);
    const bool is_own_folder = has_direct_files ||
                               (!owner.isEmpty() && names.matchesFolder(owner.last()));
    if (!is_shared && is_own_folder) {
        roots.folders.append(owner.first(ownedSegmentCount(owner, names)).join(QLatin1Char('\\')));
        return;
    }
    QMap<QString, QVector<const RecordedEntry*>> children;
    for (const RecordedEntry* entry : entries) {
        if (entry->folder.size() > common) {
            const QString child = entry->folder.at(common).toLower();
            auto group = children.find(child);
            if (group == children.end()) {
                group = children.insert(child, {});
            }
            group->append(entry);
        } else {
            roots.loose_files.append(entry->file);
        }
    }
    for (const auto& group : children) {
        coverRecordedFiles(group, common + 1, names, roots);
    }
}

}  // namespace

bool ProductNames::matchesFolder(const QString& leaf) const {
    const QString name = folded(leaf);
    if (name.isEmpty()) {
        return false;
    }
    const QString full = folded(display_name);
    const QString bare = folded(withoutVersion(display_name));
    QString unversioned = name;
    while (!unversioned.isEmpty() && unversioned.back().isDigit()) {
        unversioned.chop(1);  // "Python311", "SolarFire9"
    }
    return name == full || name == bare || (!unversioned.isEmpty() && unversioned == bare);
}

bool ProductNames::isVendorOnlyFolder(const QString& leaf) const {
    const QString name = folded(leaf);
    if (name.isEmpty() || publisher.trimmed().isEmpty()) {
        return false;
    }
    QStringList words;
    for (const QString& word :
         publisher.split(QRegularExpression(QStringLiteral(R"([\s,.]+)")), Qt::SkipEmptyParts)) {
        if (!isCompanyWord(word.toLower())) {
            words.append(word);
        }
    }
    return name == folded(publisher) ||
           (!words.isEmpty() && name == folded(words.join(QString()))) ||
           (!words.isEmpty() && name == folded(words.first()));
}

InstallRoots minimalInstallRoots(const QStringList& files, const ProductNames& names) {
    QVector<RecordedEntry> entries;
    entries.reserve(files.size());
    for (const QString& file : files) {
        QStringList segments = file.split(QLatin1Char('\\'));
        segments.removeLast();  // the file's name, or "" for a folder an MSI component keys on
        entries.append({.file = file, .folder = segments});
    }
    // A component keyed on a folder says the program uses it, not that it owns all of it: it only
    // names a root when nothing else is recorded under it.
    QSet<QString> ancestors;
    for (const RecordedEntry& entry : entries) {
        for (qsizetype count = 1; count < entry.folder.size(); ++count) {
            ancestors.insert(entry.folder.first(count).join(QLatin1Char('\\')).toLower());
        }
    }
    QVector<const RecordedEntry*> kept;
    for (const RecordedEntry& entry : entries) {
        const bool folder_key = entry.file.endsWith(QLatin1Char('\\'));
        if (!folder_key || !ancestors.contains(entry.folder.join(QLatin1Char('\\')).toLower())) {
            kept.append(&entry);
        }
    }
    InstallRoots roots;
    coverRecordedFiles(kept, 0, names, roots);
    roots.folders.sort(Qt::CaseInsensitive);
    roots.loose_files.sort(Qt::CaseInsensitive);
    return roots;
}

}  // namespace sak
