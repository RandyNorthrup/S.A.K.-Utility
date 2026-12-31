// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QString>
#include <QStringList>

#include <optional>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

/// @file browser_bridge_security.h
/// @brief Security + discovery primitives for the browser-control bridge pipe.
///
/// The bridge pipe carries LLM-driven browser commands and web-page-derived
/// replies between the long-lived MCP process (server) and the Chrome-spawned
/// relay (client). The design panels made the pipe DACL the load-bearing
/// control, so these are kept in one small, separately-reviewed unit. Unlike
/// the app's elevated-helper pipe (which grants BUILTIN\Users and sets no
/// integrity label), the bridge pipe is scoped to the CURRENT USER's SID only
/// and floored at Medium integrity, so a lower-integrity process (a compromised
/// browser renderer -- the real injection-to-local-escalation vector) cannot
/// open it.
///
/// Honest boundary: a same-user, same-integrity process is INSIDE this boundary
/// (it can read the rendezvous record, OpenProcess our processes, or drive
/// Chrome's own debugging directly). These primitives enforce the OS boundaries
/// that DO exist (other users, other sessions, lower integrity, remote) and
/// fail closed on squatting; the real control against a hostile page is the
/// downstream confirmation gate, not this pipe.
namespace sak::win32mcp {

/// The rendezvous record the server publishes and the relay reads to find +
/// greet the server (the Chrome-launched relay cannot receive the pipe name on
/// argv).
struct RendezvousRecord {
    QString pipe_name;
    QString token;
    int protocol{0};
    qint64 app_pid{0};
};

/// Current process user identity. Windows returns its SID; POSIX returns its
/// numeric effective uid. Empty on failure with @p error set.
[[nodiscard]] QString currentUserSidString(QString* error = nullptr);

/// A fresh, unguessable local IPC endpoint. Windows uses a session-scoped named
/// pipe; Linux and macOS use a Unix-domain socket inside a private runtime
/// directory. Empty on failure with @p error set.
[[nodiscard]] QString browserBridgePipeName(QString* error = nullptr);

/// A cryptographically-random 128-bit hex token for the rendezvous handshake.
/// Layered defense only: any same-user process can read the record, so this is
/// not a security boundary -- the DACL and peer code-identity checks are.
[[nodiscard]] QString generateBridgeToken();

/// Absolute path of THIS process's rendezvous record: in data\browser_bridge
/// beside the program (created, without following a link, when missing), so
/// nothing of S.A.K.'s lives on the PC outside its own folder. The server and
/// the relay Chrome starts are the same executable, so they meet there. Empty
/// on failure with @p error set.
///
/// The file carries the publishing pid in its name --
/// `browser_bridge-<pid>.json`
/// -- so several servers can advertise at once without overwriting each other.
[[nodiscard]] QString browserBridgeRendezvousPath(QString* error = nullptr);

/// Absolute paths of every rendezvous record present, most recently published
/// first. Empty when the directory holds none, or on failure with @p error set
/// -- callers distinguish the two by whether @p error was written.
///
/// This is a listing of files, not of live servers: a record naming a process
/// that has exited looks exactly like one naming a running server here.
/// Deciding which is which needs the pid-to-image check that lives with the
/// bridge server, so the caller does it.
[[nodiscard]] QStringList browserBridgeRendezvousRecords(QString* error = nullptr);

/// The same listing for one named @p directory, so a caller that already knows
/// where its own record sits looks for its peers beside it rather than in the
/// default location. That is also what lets a test point a server at a
/// temporary directory and have it see only what the test put there.
[[nodiscard]] QStringList browserBridgeRendezvousRecordsIn(const QString& directory);

/// The publishing pid encoded in a rendezvous record's FILE NAME, or 0 when
/// @p path is not named like one.
///
/// Read from the name rather than from the file so a caller can identify and
/// filter records without opening each one, and so the extension -- which has
/// no filesystem access at all -- can be handed a stable id for a server it
/// will later ask for by name. Pure.
[[nodiscard]] qint64 rendezvousRecordPid(const QString& path);

/// Write / read the rendezvous record as JSON at @p path. The file-I/O core is
/// split out (path-parameterized) so it is unit-testable without touching the
/// program's own folder. The write holds the folder, stages the record under a
/// random name and publishes it by a rename relative to the held folder, so a
/// link planted at the record's name is replaced and never followed.
[[nodiscard]] bool writeRendezvousRecord(const QString& path,
                                         const RendezvousRecord& record,
                                         QString* error = nullptr);
/// The message a relay reports when the process serving the bridge is not this
/// relay's own executable image.
///
/// The check itself is a security check and stays fail-closed, but its
/// commonest cause is mundane: two copies of this same program. Chrome starts
/// whichever executable its native-messaging registration names, and that need
/// not be the copy serving MCP -- a build directory beside an installed one is
/// enough. A message that says only "not the S.A.K. binary" sends
/// the reader hunting for an impostor when what they have is the wrong path in
/// a registration, so both images are named and the fix is stated.
///
/// @p server_image may be empty when the process is gone or unreadable, which
/// is reported as such rather than as a mismatch of paths.
[[nodiscard]] QString bridgeImageMismatchText(const QString& server_image,
                                              qint64 server_pid,
                                              const QString& own_image);

/// Remove a rendezvous record without following a link (a link at @p path is
/// removed itself). True when it is gone, a missing file included.
bool removeRendezvousRecord(const QString& path);

/// The folder every bridge record lives in: data\browser_bridge beside the
/// program, created without following a link when missing. Empty on failure
/// with @p error set.
[[nodiscard]] QString browserBridgeDirectory(QString* error = nullptr);

/// The last time the relay Chrome starts heard from the extension, and which
/// version of it answered. The relay writes it each time the extension
/// connects (at least every two minutes while Chrome runs with the extension,
/// connected to a server or not), and the app reads it to tell a technician
/// whether Chrome has the extension, and whether it is the version this copy
/// of S.A.K. needs. Status only: nothing is decided on it.
struct ExtensionSighting {
    QString extension_version;
    qint64 seen_at_ms{0};  // UTC milliseconds since the epoch
};

/// The sighting's file name inside browserBridgeDirectory().
inline constexpr const char* kExtensionSightingFileName = "extension_seen.json";

/// Write the sighting at @p path the way rendezvous records are written: the
/// folder held, the file staged and published by a rename, a link at the name
/// replaced rather than followed.
[[nodiscard]] bool writeExtensionSighting(const QString& path,
                                          const ExtensionSighting& sighting,
                                          QString* error = nullptr);

/// The sighting at @p path, or nothing when there is none or it is not one this
/// program wrote (unreadable, oversized, not JSON, no version, no time).
[[nodiscard]] std::optional<ExtensionSighting> readExtensionSighting(const QString& path);
[[nodiscard]] bool readRendezvousRecord(const QString& path,
                                        RendezvousRecord* out,
                                        QString* error = nullptr);

/// Build hardened SECURITY_ATTRIBUTES for the Windows bridge pipe. The DACL is
/// PROTECTED (no inherited ACEs) and grants GENERIC_ALL to the current user SID
/// and local SYSTEM only -- no BUILTIN\Users, no Everyone, no NETWORK -- plus a
/// Medium mandatory-integrity label with NO_READ_UP | NO_WRITE_UP, so a
/// below-Medium process cannot open the pipe for read or write. On success @p
/// descriptor receives the security descriptor, which the caller MUST LocalFree
/// after CreateNamedPipe returns.
[[nodiscard]] bool buildBridgePipeSecurity(SECURITY_ATTRIBUTES* attributes,
                                           PSECURITY_DESCRIPTOR* descriptor,
                                           QString* error = nullptr);

}  // namespace sak::win32mcp
