// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/browser_bridge_security.h"

#include "sak/no_follow_fs.h"
#include "sak/win32mcp/error_out.h"
#include "sak/win32mcp/native_ipc.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QStringList>
#include <QVector>

#include <array>
#include <cmath>

#include <sddl.h>

namespace sak::win32mcp {

namespace {

constexpr int kNonceHexWidth = 16;  // 64-bit nonce as zero-padded hex
constexpr int kHexBase = 16;

// Room for the longest image path Windows reports (the extended-length limit).
constexpr DWORD kMaxImagePathChars = 32'768;

// Upper bound for a valid app_pid: the largest value that survives a
// double->qint64 cast exactly. Anything above this exact-integer double range
// fails the record closed.
constexpr double kMaxAppPidExactDouble = 9.0e15;

// A sighting's time is milliseconds since the epoch; the same exact-integer bound applies.
constexpr double kMaxSightingTimeMs = kMaxAppPidExactDouble;

// A well-formed rendezvous record (pipe_name, token, protocol, app_pid) is well
// under 1 KiB. Cap the read so a corrupt/oversized file cannot force an
// unbounded allocation before parse.
constexpr qint64 kMaxRendezvousRecordBytes = qint64{64} * 1024;

QString lastError(const QString& api) {
    return QStringLiteral("%1 failed (GetLastError=%2)").arg(api).arg(GetLastError());
}

// Random 64-bit value as zero-padded hex, drawn from the OS CSPRNG.
QString randomHex64() {
    const quint64 value = QRandomGenerator::system()->generate64();
    return QStringLiteral("%1").arg(value, kNonceHexWidth, kHexBase, QLatin1Char('0'));
}

// The folder this program runs from, read from the running image itself: the
// server and the relay Chrome starts are the same executable, so each finds
// the other's records beside it. Empty on failure.
QString executableDirectory() {
    std::array<wchar_t, kMaxImagePathChars> buffer{};
    const DWORD length =
        GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    return QFileInfo(QString::fromWCharArray(buffer.data(), static_cast<qsizetype>(length)))
        .absolutePath();
}

}  // namespace

// Only the Windows branch writes through @p error; elsewhere it is unused, and
// misc-const-correctness would have the pointee const on that platform alone.
// NOLINTNEXTLINE(misc-const-correctness)
QString currentUserSidString(QString* error) {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == FALSE) {
        setError(error, lastError(QStringLiteral("OpenProcessToken")));
        return {};
    }
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    QVector<char> buffer(static_cast<int>(needed) > 0 ? static_cast<int>(needed) : 1);
    QString result;
    if (GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed) != FALSE) {
        const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.constData());
        LPWSTR sid_string = nullptr;
        if (ConvertSidToStringSidW(user->User.Sid, &sid_string) != FALSE) {
            result = QString::fromWCharArray(sid_string);
            LocalFree(sid_string);
        } else {
            setError(error, lastError(QStringLiteral("ConvertSidToStringSid")));
        }
    } else {
        setError(error, lastError(QStringLiteral("GetTokenInformation")));
    }
    CloseHandle(token);
    return result;
}

QString browserBridgePipeName(QString* error) {
    const QString sid = currentUserSidString(error);
    if (sid.isEmpty()) {
        return {};
    }
    DWORD session = 0;
    if (ProcessIdToSessionId(GetCurrentProcessId(), &session) == FALSE) {
        setError(error, lastError(QStringLiteral("ProcessIdToSessionId")));
        return {};
    }
    return QStringLiteral("\\\\.\\pipe\\SAK_BrowserBridge_%1_%2_%3")
        .arg(sid)
        .arg(session)
        .arg(randomHex64());
}

QString generateBridgeToken() {
    return randomHex64() + randomHex64();  // 128-bit
}

namespace {

// Records are named for the process that published them, so two servers never
// contend for one filename and neither has to overwrite the other to advertise.
constexpr const char* kRendezvousPrefix = "browser_bridge-";
constexpr const char* kRendezvousSuffix = ".json";

// The directory holding every rendezvous record: data\browser_bridge in the
// program's own folder, like everything else S.A.K. keeps (nothing of it lives
// on the PC outside that folder). It is created here, without following a link:
// the folder may be on a drive other accounts can write to, and the server may
// run elevated. Empty on failure, with @p error set.
QString rendezvousDirectory(QString* error) {
    const QString program = executableDirectory();
    if (program.isEmpty()) {
        setError(error, lastError(QStringLiteral("GetModuleFileNameW")));
        return {};
    }
    auto anchor = no_follow::HeldDirectory::openAnchor(program);
    if (!anchor) {
        setError(error, anchor.error());
        return {};
    }
    auto folder = anchor->descend(QStringLiteral("data/browser_bridge"), true);
    if (!folder) {
        setError(error, folder.error());
        return {};
    }
    return QDir::cleanPath(QDir::fromNativeSeparators(folder->path()));
}

}  // namespace

QString browserBridgeRendezvousPath(QString* error) {
    const QString directory = rendezvousDirectory(error);
    if (directory.isEmpty()) {
        return {};
    }
    return QDir::cleanPath(QDir(directory).filePath(QString::fromLatin1(kRendezvousPrefix) +
                                                    QString::number(currentProcessId()) +
                                                    QString::fromLatin1(kRendezvousSuffix)));
}

QStringList browserBridgeRendezvousRecords(QString* error) {
    const QString directory = rendezvousDirectory(error);
    if (directory.isEmpty()) {
        return {};
    }
    return browserBridgeRendezvousRecordsIn(directory);
}

qint64 rendezvousRecordPid(const QString& path) {
    const QString name = QFileInfo(path).fileName();
    const QString prefix = QString::fromLatin1(kRendezvousPrefix);
    const QString suffix = QString::fromLatin1(kRendezvousSuffix);
    if (!name.startsWith(prefix) || !name.endsWith(suffix)) {
        return 0;
    }
    const QString digits = name.mid(prefix.size(), name.size() - prefix.size() - suffix.size());
    bool ok = false;
    const qlonglong pid = digits.toLongLong(&ok);
    // A pid of 0 is the "not a record" answer, so a file literally named for pid
    // 0 -- or for something that is not a number at all -- reports the same.
    return ok && pid > 0 ? static_cast<qint64>(pid) : 0;
}

QStringList browserBridgeRendezvousRecordsIn(const QString& directory) {
    if (directory.isEmpty()) {
        return {};
    }
    const QDir folder(directory);
    if (!folder.exists()) {
        return {};  // nothing published yet is not a failure
    }
    const QString pattern = QString::fromLatin1(kRendezvousPrefix) + QStringLiteral("*") +
                            QString::fromLatin1(kRendezvousSuffix);
    QStringList paths;
    // Newest first. With one server there is one record; when there are several,
    // the most recently published is the one a relay with no other instruction
    // should reach for first.
    const QFileInfoList entries = folder.entryInfoList({pattern}, QDir::Files, QDir::Time);
    paths.reserve(entries.size());
    for (const QFileInfo& entry : entries) {
        paths.append(QDir::cleanPath(entry.absoluteFilePath()));
    }
    return paths;
}

namespace {

// A bridge record is written beside the program, in a folder other accounts may
// be able to write to: hold the folder, stage the record under a random name and
// publish it by a rename relative to the held folder, so a link planted at its
// name is replaced, never followed.
bool writeBridgeFile(const QString& path, const QByteArray& bytes, QString* error) {
    const QFileInfo info(path);
    const QFileInfo folder_info(info.absolutePath());
    auto parent = no_follow::HeldDirectory::open(folder_info.absolutePath());
    if (!parent) {
        setError(error, parent.error());
        return false;
    }
    // The record's own folder is created when missing; a link where it should be is refused.
    auto folder = parent->child(folder_info.fileName(), true);
    if (!folder) {
        setError(error, folder.error());
        return false;
    }
    auto staged = no_follow::StagedFile::create(*folder, info.fileName());
    if (!staged) {
        setError(error, staged.error());
        return false;
    }
    if (staged->device().write(bytes) != bytes.size()) {
        setError(error, QStringLiteral("Cannot write %1.").arg(path));
        return false;
    }
    if (auto published = staged->publish(no_follow::Publish::ReplaceName); !published) {
        setError(error, published.error());
        return false;
    }
    return true;
}

}  // namespace

bool writeRendezvousRecord(const QString& path, const RendezvousRecord& record, QString* error) {
    const QJsonObject object{{QStringLiteral("pipe_name"), record.pipe_name},
                             {QStringLiteral("token"), record.token},
                             {QStringLiteral("protocol"), record.protocol},
                             {QStringLiteral("app_pid"), record.app_pid}};
    return writeBridgeFile(path, QJsonDocument(object).toJson(QJsonDocument::Compact), error);
}

bool removeRendezvousRecord(const QString& path) {
    return no_follow::removeTree(path).has_value();
}

QString browserBridgeDirectory(QString* error) {
    return rendezvousDirectory(error);
}

bool writeExtensionSighting(const QString& path,
                            const ExtensionSighting& sighting,
                            QString* error) {
    const QJsonObject object{
        {QStringLiteral("extension_version"), sighting.extension_version},
        {QStringLiteral("seen_at_ms"), sighting.seen_at_ms},
    };
    return writeBridgeFile(path, QJsonDocument(object).toJson(QJsonDocument::Compact), error);
}

std::optional<ExtensionSighting> readExtensionSighting(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const QByteArray raw = file.read(kMaxRendezvousRecordBytes + 1);
    if (raw.size() > kMaxRendezvousRecordBytes) {
        return std::nullopt;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    if (!doc.isObject()) {
        return std::nullopt;
    }
    ExtensionSighting sighting;
    sighting.extension_version = doc.object().value(QStringLiteral("extension_version")).toString();
    const QJsonValue seen = doc.object().value(QStringLiteral("seen_at_ms"));
    const double seen_raw = seen.toDouble(-1.0);
    if (sighting.extension_version.isEmpty() || !seen.isDouble() || seen_raw < 1.0 ||
        seen_raw > kMaxSightingTimeMs || std::floor(seen_raw) != seen_raw) {
        return std::nullopt;
    }
    sighting.seen_at_ms = static_cast<qint64>(seen_raw);
    return sighting;
}

bool readRendezvousRecord(const QString& path, RendezvousRecord* out, QString* error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        setError(error, QStringLiteral("Cannot open %1: %2").arg(path, file.errorString()));
        return false;
    }
    // Bound the read: an over-cap file is a corrupt/hostile record, not our own
    // writer's output.
    const QByteArray raw = file.read(kMaxRendezvousRecordBytes + 1);
    if (raw.size() > kMaxRendezvousRecordBytes) {
        setError(error, QStringLiteral("Rendezvous record is too large."));
        return false;
    }
    QJsonParseError parse_error;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        setError(error,
                 QStringLiteral("Malformed rendezvous record: %1").arg(parse_error.errorString()));
        return false;
    }
    const QJsonObject object = doc.object();
    out->pipe_name = object.value(QStringLiteral("pipe_name")).toString();
    out->token = object.value(QStringLiteral("token")).toString();
    out->protocol = object.value(QStringLiteral("protocol")).toInt();
    // app_pid must be a positive integer within the exact-integer double range:
    // casting a NaN/negative/2^63-overflow double straight to qint64 is UB (the
    // same hazard the codebase fixed in clampMs). A non-integral value (e.g.
    // 1234.5) is a forged/wrapped record, not a real Windows PID; reject it
    // rather than silently truncating. A malformed value fails the record closed
    // rather than yielding garbage.
    const QJsonValue pid_value = object.value(QStringLiteral("app_pid"));
    const double pid_raw = pid_value.toDouble(-1.0);
    if (!pid_value.isDouble() || pid_raw < 1.0 || pid_raw > kMaxAppPidExactDouble ||
        std::floor(pid_raw) != pid_raw) {
        setError(error, QStringLiteral("Rendezvous record has an invalid app_pid."));
        return false;
    }
    out->app_pid = static_cast<qint64>(pid_raw);
    return true;
}

bool buildBridgePipeSecurity(SECURITY_ATTRIBUTES* attributes,
                             PSECURITY_DESCRIPTOR* descriptor,
                             QString* error) {
    const QString sid = currentUserSidString(error);
    if (sid.isEmpty()) {
        return false;
    }
    // DACL: PROTECTED (no inherited ACEs), GENERIC_ALL to this user SID + SYSTEM
    // only. SACL: Medium mandatory-integrity label, NO_READ_UP | NO_WRITE_UP -- a
    // below-Medium process (e.g. a sandboxed browser renderer, the real
    // injection-to-local vector) cannot open the pipe for read OR write, so it
    // can neither drive it nor occupy the single instance. NR is essential: with
    // NW alone a low-IL subject could still open for read and wedge the sole pipe
    // instance (denial of service).
    const QString sddl = QStringLiteral("D:P(A;;GA;;;%1)(A;;GA;;;SY)S:(ML;;NRNW;;;ME)").arg(sid);
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            reinterpret_cast<LPCWSTR>(sddl.utf16()), SDDL_REVISION_1, &sd, nullptr) == FALSE) {
        setError(error,
                 lastError(QStringLiteral("ConvertStringSecurityDescriptorToSecurityDescriptor")));
        return false;
    }
    attributes->nLength = sizeof(*attributes);
    attributes->bInheritHandle = FALSE;
    attributes->lpSecurityDescriptor = sd;
    *descriptor = sd;
    return true;
}

QString bridgeImageMismatchText(const QString& server_image,
                                qint64 server_pid,
                                const QString& own_image) {
    if (server_image.isEmpty()) {
        return QStringLiteral(
                   "The bridge is served by process %1, which this "
                   "relay cannot read (it may have exited).")
            .arg(server_pid);
    }
    return QStringLiteral(
               "The bridge is served by %1, but this relay is %2. Chrome starts "
               "the executable named in its native-messaging registration, so "
               "re-register from the server you are running: call "
               "browser_extension_install on it.")
        .arg(server_image, own_image);
}

}  // namespace sak::win32mcp
