// Copyright (c) 2025 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file elevated_pipe_protocol.h
/// @brief Wire protocol for Named Pipe IPC between main app and elevated helper
///
/// Messages are framed as: [4-byte little-endian length][1-byte type][payload]
/// Payload is UTF-8 JSON for structured data.

#include "sak/layout_constants.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRandomGenerator>
#include <QString>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdint>
#include <functional>
#include <limits>
#include <utility>

namespace sak {

// ======================================================================
// Message Types
// ======================================================================

/// @brief IPC message types sent over the named pipe
enum class PipeMessageType : uint8_t {
    Invalid = 0x00,  ///< Never sent: what a message holds before its type byte is read

    // Client -> Server
    TaskRequest = 0x01,    ///< Execute a task: { task, payload }
    CancelRequest = 0x02,  ///< Cancel current task: { task }
    Shutdown = 0x03,       ///< Gracefully shut down helper

    // Server -> Client
    ProgressUpdate = 0x10,  ///< Progress: { percent, status }
    TaskResult = 0x11,      ///< Final result: { success, data }
    TaskError = 0x12,       ///< Error: { code, message }
    Ready = 0x13,           ///< Helper is ready to accept tasks
    Heartbeat = 0x14,       ///< A task is still running (no payload); see kTaskHeartbeatIntervalMs
};

// ======================================================================
// Protocol Constants
// ======================================================================

/// @brief Header size: 4 bytes length + 1 byte type
inline constexpr int kPipeHeaderSize = 5;

/// @brief Maximum message payload (4 MB -- generous for JSON, prevents abuse)
inline constexpr uint32_t kPipeMaxPayload = 4 * 1024 * 1024;

/// @brief Named pipe base path
inline constexpr char kPipeBasePath[] = "\\\\.\\pipe\\SAK_Elevated_";

/// @brief Helper inactivity timeout (5 minutes)
inline constexpr int kHelperTimeoutMs = 5 * 60 * 1000;

/// @brief The helper's no-op task. Its only effect is the message itself, which restarts the
///        helper's idle clock: ElevationBroker::refreshConnectedHelper sends it so an unattended AI
///        session holds one helper for its whole length (owner bug U1, 2026-11-19) without
///        lengthening kHelperTimeoutMs for any other caller.
inline constexpr const char* kHelperKeepAliveTaskId = "KeepHelperAlive";

/// @brief How long the client waits for a helper it started to open its pipe, and the helper for
///        the client to connect. The helper checks every program file before it opens the pipe;
///        it took about 1.4 s from a fresh unpack on the VM with Defender on (2026-11-12), but a
///        slow USB drive, Defender's first scan of the helper or a busy PC can take far longer,
///        and Driver Verifier on testpc2 ran past the 10 s this was ("Elevated helper did not
///        respond in time"). A wait this long says so in the log every kPipeConnectProgressMs.
inline constexpr int kPipeConnectTimeoutMs = 30'000;

/// @brief How often a client still waiting for the helper's pipe says so in the log.
inline constexpr int kPipeConnectProgressMs = 5000;

/// @brief Pipe read/write timeout
inline constexpr int kPipeIoTimeoutMs = 30'000;

/// @brief How often the helper tells the client a task is still running.
///
/// The client reads each frame with kPipeIoTimeoutMs, and a task step can run silently for far
/// longer (SFC, a Defender scan, a long PowerShell command): without a frame in that window the
/// client took the helper for lost and abandoned a task that was working. While a task runs the
/// helper sends a Heartbeat every interval, so silence past kPipeIoTimeoutMs still means a
/// helper that stopped answering.
inline constexpr int kTaskHeartbeatIntervalMs = 10'000;
static_assert(kTaskHeartbeatIntervalMs * 2 < kPipeIoTimeoutMs,
              "a running task must send at least two heartbeats inside the client's read timeout");

/// @brief How often a frame read looks again while nothing is waiting in the pipe.
inline constexpr int kPipeReadPollMs = 50;

/// @brief One attempt to read part of a frame: copy up to @p wanted bytes into @p buffer, waiting
///        at most @p remaining_ms. Returns the bytes read (> 0), 0 when nothing is waiting yet, or
///        -1 when the pipe is broken or the peer is gone.
using PipeReadSome = std::function<int(char* buffer, int wanted, int remaining_ms)>;

/// @brief Read exactly @p size bytes through @p read_some before @p deadline.
///
/// ONE deadline covers the whole span (security brief item 5): each end used to restart its timer
/// after every successful read, so a peer that sent a byte just inside each timeout could hold a
/// frame open, and the reader with it, without limit. A caller reads a frame's first byte against
/// its idle limit and everything after it against one frame deadline.
[[nodiscard]] inline bool readPipeBytesBefore(char* buffer,
                                              int size,
                                              const QDeadlineTimer& deadline,
                                              const PipeReadSome& read_some) {
    int total = 0;
    while (total < size) {
        if (deadline.hasExpired()) {
            return false;
        }
        const auto remaining = static_cast<int>(
            std::clamp<qint64>(deadline.remainingTime(), 1, std::numeric_limits<int>::max()));
        const int got = read_some(buffer + total, size - total, remaining);
        if (got < 0) {
            return false;
        }
        if (got == 0) {
            QThread::sleep(std::chrono::milliseconds(std::min(kPipeReadPollMs, remaining)));
            continue;
        }
        total += got;
    }
    return true;
}

/// @brief Whether two paths name the same executable: the check each end of the pipe makes on the
///        other's image.
///
/// One side of each comparison comes from Qt, with forward slashes, and the other from
/// QueryFullProcessImageNameW, with backslashes. Comparing them as they stood matched nothing, so
/// the app and its helper refused each other on every run. Fail-closed: an empty path matches
/// nothing.
[[nodiscard]] inline bool sameImagePath(const QString& first, const QString& second) {
    return !first.isEmpty() && QString::compare(QDir::toNativeSeparators(first),
                                                QDir::toNativeSeparators(second),
                                                Qt::CaseInsensitive) == 0;
}

/// @brief The shortest and longest an elevated PowerShell task may run, in seconds.
///
/// A task that reads or writes every byte of a disk takes as long as the disk takes: one pass over
/// 8 TB on USB is days, and a clock cannot tell that from a hang. Stopping one midway is what does
/// the damage (a wipe part done, a copy that left its target offline), so the longest is out of
/// reach of a real disk and the person's Cancel is what ends it. 2,000,000 s is 23 days, the
/// largest round number whose milliseconds still fit the int the process runner takes.
inline constexpr int kElevatedTaskMinTimeoutSeconds = 5;
inline constexpr int kElevatedTaskMaxTimeoutSeconds = 2'000'000;
inline constexpr int kElevatedTaskMsPerSecond = 1000;
static_assert(kElevatedTaskMaxTimeoutSeconds <= INT_MAX / kElevatedTaskMsPerSecond,
              "the longest task must still fit an int in milliseconds");

/// @brief How long the helper lets a task run for a requested number of seconds, in milliseconds.
[[nodiscard]] constexpr int elevatedTaskTimeoutMs(int requested_seconds) {
    const int clamped = requested_seconds < kElevatedTaskMinTimeoutSeconds
                            ? kElevatedTaskMinTimeoutSeconds
                        : requested_seconds > kElevatedTaskMaxTimeoutSeconds
                            ? kElevatedTaskMaxTimeoutSeconds
                            : requested_seconds;
    return clamped * kElevatedTaskMsPerSecond;
}

inline constexpr uint32_t kPipeFrameByteMask = 0xFF;
inline constexpr unsigned int kPipeFrameByteShift1 = 8;
inline constexpr unsigned int kPipeFrameByteShift2 = 16;
inline constexpr unsigned int kPipeFrameByteShift3 = 24;
inline constexpr int kPipeFrameLengthByte0 = 0;
inline constexpr int kPipeFrameLengthByte1 = 1;
inline constexpr int kPipeFrameLengthByte2 = 2;
inline constexpr int kPipeFrameLengthByte3 = 3;
inline constexpr int kPipeFrameTypeByte = 4;
inline constexpr int kPipeNonceHexWidth = 16;

// ======================================================================
// Message Framing
// ======================================================================

/// @brief Frame a message for transmission: [length][type][payload]
[[nodiscard]] inline QByteArray frameMessage(PipeMessageType type, const QByteArray& payload = {}) {
    // Fail closed above the 4 MiB ceiling: a larger payload would narrow through uint32_t
    // (truncating the framed length and desynchronizing the stream) and overflow the int
    // reserve() below. The read side rejects the same ceiling before it allocates.
    if (std::cmp_greater(payload.size(), kPipeMaxPayload)) {
        return {};
    }
    uint32_t payload_len = static_cast<uint32_t>(payload.size());
    QByteArray frame;
    frame.reserve(kPipeHeaderSize + static_cast<int>(payload_len));

    // Little-endian length (of payload only, not header)
    frame.append(static_cast<char>(payload_len & kPipeFrameByteMask));
    frame.append(static_cast<char>((payload_len >> kPipeFrameByteShift1) & kPipeFrameByteMask));
    frame.append(static_cast<char>((payload_len >> kPipeFrameByteShift2) & kPipeFrameByteMask));
    frame.append(static_cast<char>((payload_len >> kPipeFrameByteShift3) & kPipeFrameByteMask));

    // Message type
    frame.append(static_cast<char>(type));

    // Payload
    if (!payload.isEmpty()) {
        frame.append(payload);
    }

    return frame;
}

/// @brief Build a JSON task request message
[[nodiscard]] inline QByteArray buildTaskRequest(const QString& task_id,
                                                 const QJsonObject& payload) {
    QJsonObject msg;
    msg["task"] = task_id;
    msg["payload"] = payload;
    return frameMessage(PipeMessageType::TaskRequest,
                        QJsonDocument(msg).toJson(QJsonDocument::Compact));
}

/// @brief Build a JSON progress update message
[[nodiscard]] inline QByteArray buildProgressUpdate(int percent, const QString& status) {
    QJsonObject msg;
    msg["percent"] = percent;
    msg["status"] = status;
    return frameMessage(PipeMessageType::ProgressUpdate,
                        QJsonDocument(msg).toJson(QJsonDocument::Compact));
}

/// @brief Build a JSON task result message
[[nodiscard]] inline QByteArray buildTaskResult(bool success, const QJsonObject& data) {
    QJsonObject msg;
    msg["success"] = success;
    msg["data"] = data;
    return frameMessage(PipeMessageType::TaskResult,
                        QJsonDocument(msg).toJson(QJsonDocument::Compact));
}

/// @brief Build a JSON error message
[[nodiscard]] inline QByteArray buildTaskError(int code, const QString& message) {
    QJsonObject msg;
    msg["code"] = code;
    msg["message"] = message;
    return frameMessage(PipeMessageType::TaskError,
                        QJsonDocument(msg).toJson(QJsonDocument::Compact));
}

/// @brief Build a cancel request message
[[nodiscard]] inline QByteArray buildCancelRequest(const QString& task_id) {
    QJsonObject msg;
    msg["task"] = task_id;
    return frameMessage(PipeMessageType::CancelRequest,
                        QJsonDocument(msg).toJson(QJsonDocument::Compact));
}

/// @brief Build a shutdown message
[[nodiscard]] inline QByteArray buildShutdown() {
    return frameMessage(PipeMessageType::Shutdown);
}

/// @brief Build a ready message
[[nodiscard]] inline QByteArray buildReady() {
    return frameMessage(PipeMessageType::Ready);
}

/// @brief Build a heartbeat message (no payload)
[[nodiscard]] inline QByteArray buildHeartbeat() {
    return frameMessage(PipeMessageType::Heartbeat);
}

/// @brief True when a running task's last Heartbeat (or its start) was @p ms_since_last_heartbeat
/// ago, so the helper must send a Heartbeat now.
[[nodiscard]] constexpr bool taskHeartbeatDue(qint64 ms_since_last_heartbeat) {
    return ms_since_last_heartbeat >= kTaskHeartbeatIntervalMs;
}

/// @brief True for a server frame that says a task is still running (progress or heartbeat):
/// the client keeps waiting for the task's result instead of returning.
[[nodiscard]] constexpr bool pipeMessageKeepsTaskAlive(PipeMessageType type) {
    return type == PipeMessageType::ProgressUpdate || type == PipeMessageType::Heartbeat;
}

// ======================================================================
// Parsed Message
// ======================================================================

/// @brief A parsed pipe message
struct PipeMessage {
    PipeMessageType type{};
    QJsonObject json;
    bool valid{false};
};

/// @brief True only when @p key holds a non-empty string. The two task-bearing message types
/// both reject a blank id, so that one question lives in one place.
[[nodiscard]] inline bool jsonHasNonEmptyString(const QJsonObject& json, QLatin1String key) {
    const QJsonValue value = json.value(key);
    return value.isString() && !value.toString().isEmpty();
}

/// @brief A TaskRequest must name a non-empty task and carry an object payload; a missing field
/// would become a blank/default destructive target downstream.
[[nodiscard]] inline bool taskRequestBodyIsValid(const QJsonObject& json) {
    return jsonHasNonEmptyString(json, QLatin1String("task")) &&
           json.value(QLatin1String("payload")).isObject();
}

/// @brief A CancelRequest must name the non-empty task to cancel.
[[nodiscard]] inline bool cancelRequestBodyIsValid(const QJsonObject& json) {
    return jsonHasNonEmptyString(json, QLatin1String("task"));
}

/// @brief A ProgressUpdate must carry a numeric percent and a string status.
[[nodiscard]] inline bool progressUpdateBodyIsValid(const QJsonObject& json) {
    return json.value(QLatin1String("percent")).isDouble() &&
           json.value(QLatin1String("status")).isString();
}

/// @brief A TaskResult must carry a boolean success flag and an object data body.
[[nodiscard]] inline bool taskResultBodyIsValid(const QJsonObject& json) {
    return json.value(QLatin1String("success")).isBool() &&
           json.value(QLatin1String("data")).isObject();
}

/// @brief A TaskError must carry a numeric code and a string message.
[[nodiscard]] inline bool taskErrorBodyIsValid(const QJsonObject& json) {
    return json.value(QLatin1String("code")).isDouble() &&
           json.value(QLatin1String("message")).isString();
}

/// @brief Enforce the minimal per-type field schema. A structurally-valid but semantically
/// empty object (e.g. `{}` sent as a TaskRequest, or any JSON body accompanying a payloadless
/// Shutdown/Ready) must be rejected here rather than handed downstream, where the missing fields
/// would silently become blank/default destructive targets. Fail closed: an unknown or
/// out-of-range message type matches no case and is refused.
[[nodiscard]] inline bool pipeMessageJsonIsValid(PipeMessageType type, const QJsonObject& json) {
    switch (type) {
    case PipeMessageType::TaskRequest:
        return taskRequestBodyIsValid(json);
    case PipeMessageType::CancelRequest:
        return cancelRequestBodyIsValid(json);
    case PipeMessageType::ProgressUpdate:
        return progressUpdateBodyIsValid(json);
    case PipeMessageType::TaskResult:
        return taskResultBodyIsValid(json);
    case PipeMessageType::TaskError:
        return taskErrorBodyIsValid(json);
    case PipeMessageType::Shutdown:
    case PipeMessageType::Ready:
    case PipeMessageType::Heartbeat:
    case PipeMessageType::Invalid:
        // The first three carry no payload at all, so a JSON body with one is malformed; Invalid
        // never crosses the pipe.
        return false;
    }
    return false;  // unknown/out-of-range message type
}

/// @brief Parse a raw payload into a PipeMessage
[[nodiscard]] inline PipeMessage parsePayload(PipeMessageType type, const QByteArray& payload) {
    PipeMessage msg;
    msg.type = type;

    if (payload.isEmpty()) {
        // Messages like Shutdown, Ready and Heartbeat have no payload
        msg.valid = (type == PipeMessageType::Shutdown || type == PipeMessageType::Ready ||
                     type == PipeMessageType::Heartbeat);
        return msg;
    }

    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(payload, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) {
        return msg;  // valid = false
    }

    msg.json = doc.object();
    // Do not trust an arbitrary object: require the fields this message type declares.
    msg.valid = pipeMessageJsonIsValid(type, msg.json);
    return msg;
}

/// @brief Generate a unique pipe name with random nonce
[[nodiscard]] inline QString generatePipeName() {
    // Use process ID + random to prevent pipe squatting
    quint32 pid = static_cast<quint32>(QCoreApplication::applicationPid());
    quint64 nonce = 0;

    // Crypto-quality randomness: system() is the OS CSPRNG (BCryptGenRandom on Windows), not
    // the seeded global() PRNG whose predicted state could expose future pipe names to a
    // squatter. 64 bits of true random plus the pipe's restrictive ACL is ample against squatting.
    auto* gen = QRandomGenerator::system();
    nonce = gen->generate64();

    return QString("%1%2_%3")
        .arg(kPipeBasePath)
        .arg(pid)
        .arg(nonce, kPipeNonceHexWidth, kHexBase, QChar('0'));
}

}  // namespace sak
