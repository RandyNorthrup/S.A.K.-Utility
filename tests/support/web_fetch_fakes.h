// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_fetch_fakes.h
/// @brief The guarded fetch's two seams as tests script them (web_fetch and download_file): a
///        resolver that answers from a script, a transport that answers from a script and streams
///        each 2xx body to the fetch's sink in pieces, never opening a socket, and a body sink that
///        keeps what it is given. The address rule is the fetcher's own, so a loopback or private
///        answer from the scripted resolver is refused here exactly as in the product.

#pragma once

#include "sak/ai/tools/ai_web_fetch.h"

#include <QByteArray>
#include <QByteArrayView>
#include <QElapsedTimer>
#include <QHash>
#include <QHostAddress>
#include <QList>
#include <QMutex>
#include <QMutexLocker>
#include <QString>
#include <QStringList>
#include <QThread>

#include <algorithm>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace sak::ai::test {

inline constexpr int kPollStepMs = 10;
/// qCompress puts the uncompressed size in four bytes before the zlib stream.
inline constexpr qsizetype kQCompressSizePrefixBytes = 4;

inline const QString kPublicA = QStringLiteral("93.184.215.14");
inline const QString kPublicB = QStringLiteral("151.101.1.69");
inline const QString kDocsHost = QStringLiteral("docs.example.com");

/// A resolver that answers from a script: each host's rounds in order, the last one repeated.
class ScriptedResolver final : public IAiWebFetchResolver {
public:
    void answer(const QString& host, const QList<QStringList>& rounds) {
        const QMutexLocker lock(&m_mutex);
        m_rounds.insert(host, rounds);
    }
    void refuse(const QString& host, const QString& error) {
        const QMutexLocker lock(&m_mutex);
        m_errors.insert(host, error);
    }
    std::function<void()> on_resolve;

    [[nodiscard]] int calls(const QString& host) const {
        const QMutexLocker lock(&m_mutex);
        return m_calls.value(host);
    }

    [[nodiscard]] std::expected<QList<QHostAddress>, QString> resolve(
        const QString& host, const AiWebFetchCallBounds& /*bounds*/) const override {
        const QMutexLocker lock(&m_mutex);
        const int call = m_calls.value(host) + 1;
        m_calls.insert(host, call);
        if (on_resolve) {
            on_resolve();
        }
        if (m_errors.contains(host)) {
            return std::unexpected(m_errors.value(host));
        }
        const QList<QStringList> rounds = m_rounds.value(host);
        if (rounds.isEmpty()) {
            return std::unexpected(QStringLiteral("no such host"));
        }
        QList<QHostAddress> addresses;
        for (const QString& text : rounds.at(std::min<qsizetype>(call, rounds.size()) - 1)) {
            addresses.append(QHostAddress(text));
        }
        return addresses;
    }

private:
    mutable QMutex m_mutex;
    QHash<QString, QList<QStringList>> m_rounds;
    QHash<QString, QString> m_errors;
    mutable QHash<QString, int> m_calls;
};

/// One scripted answer of the transport.
struct TransportStep {
    AiWebFetchResponse response;
    std::optional<AiWebFetchTransportFailure> failure;
    /// Waits this long (polling Stop) before answering.
    int delay_ms{0};
    /// Waits until the bounds' time is up or Stop, then fails as a stalled server does.
    bool stall{false};
    /// The body is streamed to the sink in pieces this long (0: in one piece).
    qsizetype piece_bytes{0};
};

/// A transport that answers from a script, in order, the last step repeated; it records every
/// target and the time it was given, and never opens a socket.
class ScriptedTransport final : public IAiWebFetchTransport {
public:
    explicit ScriptedTransport(QList<TransportStep> steps) : m_steps(std::move(steps)) {}

    [[nodiscard]] QList<AiWebFetchTarget> targets() const {
        const QMutexLocker lock(&m_mutex);
        return m_targets;
    }
    [[nodiscard]] QList<int> timeouts() const {
        const QMutexLocker lock(&m_mutex);
        return m_timeouts;
    }
    /// Body pieces handed to a sink so far (the one a sink refused included).
    [[nodiscard]] int pieces() const {
        const QMutexLocker lock(&m_mutex);
        return m_pieces;
    }

    [[nodiscard]] std::expected<AiWebFetchResponse, AiWebFetchTransportFailure> get(
        const AiWebFetchTarget& target,
        const AiWebFetchCallBounds& bounds,
        IAiWebFetchBodySink& sink) const override {
        TransportStep step;
        {
            const QMutexLocker lock(&m_mutex);
            m_targets.append(target);
            m_timeouts.append(bounds.timeout_ms);
            step = m_steps.at(std::min<qsizetype>(m_targets.size(), m_steps.size()) - 1);
        }
        const int wait_ms = step.stall ? bounds.timeout_ms : step.delay_ms;
        QElapsedTimer waited;
        waited.start();
        while (waited.elapsed() < wait_ms) {
            if (bounds.cancelled && bounds.cancelled()) {
                return std::unexpected(AiWebFetchTransportFailure{
                    .error = AiWebFetchTransportError::Cancelled,
                    .connected = true,
                    .detail = {},
                });
            }
            QThread::msleep(kPollStepMs);
        }
        if (step.stall) {
            return std::unexpected(AiWebFetchTransportFailure{
                .error = AiWebFetchTransportError::Timeout,
                .connected = true,
                .detail = {},
            });
        }
        if (step.failure) {
            return std::unexpected(*step.failure);
        }
        return streamed(step, sink);
    }

private:
    static std::unexpected<AiWebFetchTransportFailure> refused(const QString& detail) {
        return std::unexpected(AiWebFetchTransportFailure{
            .error = AiWebFetchTransportError::Refused,
            .connected = true,
            .detail = detail,
        });
    }

    /// As the pinned transport does: a 2xx body (not a 204's) goes to the sink as it arrives,
    /// and the response handed back carries none.
    std::expected<AiWebFetchResponse, AiWebFetchTransportFailure> streamed(
        const TransportStep& step, IAiWebFetchBodySink& sink) const {
        AiWebFetchResponse head = step.response;
        head.body.clear();
        if (head.status < kAiWebFetchHttpSuccessMin || head.status > kAiWebFetchHttpSuccessMax ||
            head.status == kHttpNoContent) {
            return head;
        }
        if (const auto began = sink.begin(head); !began) {
            return refused(began.error());
        }
        const QByteArray& body = step.response.body;
        const qsizetype piece = step.piece_bytes > 0 ? step.piece_bytes : body.size();
        for (qsizetype at = 0; at < body.size(); at += piece) {
            {
                const QMutexLocker lock(&m_mutex);
                ++m_pieces;
            }
            const qsizetype length = std::min(piece, body.size() - at);
            if (const auto written = sink.write(QByteArrayView(body).sliced(at, length));
                !written) {
                return refused(written.error());
            }
        }
        return head;
    }

    static constexpr int kHttpNoContent = 204;

    QList<TransportStep> m_steps;
    mutable QMutex m_mutex;
    mutable QList<AiWebFetchTarget> m_targets;
    mutable QList<int> m_timeouts;
    mutable int m_pieces{0};
};

/// A body sink that keeps what it is given, refusing anything past @p cap.
class CollectSink final : public IAiWebFetchBodySink {
public:
    explicit CollectSink(qsizetype cap = kAiWebFetchMaxBytes) : m_cap(cap) {}

    [[nodiscard]] std::expected<void, QString> begin(const AiWebFetchResponse& /*head*/) override {
        began = true;
        return {};
    }
    [[nodiscard]] std::expected<void, QString> write(QByteArrayView bytes) override {
        if (body.size() + bytes.size() > m_cap) {
            return std::unexpected(QStringLiteral("over the test sink's cap"));
        }
        body.append(bytes);
        return {};
    }

    QByteArray body;
    bool began{false};

private:
    qsizetype m_cap{0};
};

inline TransportStep page(const QByteArray& content_type,
                          const QByteArray& body,
                          const QHash<QByteArray, QByteArray>& extra = {}) {
    TransportStep step;
    step.response.status = 200;
    step.response.headers = extra;
    if (!content_type.isEmpty()) {
        step.response.headers.insert("content-type", content_type);
    }
    step.response.body = body;
    return step;
}

inline TransportStep redirect(const QByteArray& location, int status = 302) {
    TransportStep step;
    step.response.status = status;
    if (!location.isEmpty()) {
        step.response.headers.insert("location", location);
    }
    return step;
}

struct Rig {
    std::shared_ptr<ScriptedResolver> resolver = std::make_shared<ScriptedResolver>();
    std::shared_ptr<ScriptedTransport> transport;

    explicit Rig(QList<TransportStep> steps)
        : transport(std::make_shared<ScriptedTransport>(std::move(steps))) {
        resolver->answer(kDocsHost, {{kPublicA}});
    }

    [[nodiscard]] AiWebFetchDeps deps(int timeout_ms = kAiWebFetchTimeoutMs) const {
        return AiWebFetchDeps{
            .resolver = resolver,
            .transport = transport,
            .timeout_ms = timeout_ms,
        };
    }

    [[nodiscard]] AiWebFetchOutcome fetch(const QString& url,
                                          int timeout_ms = kAiWebFetchTimeoutMs,
                                          const std::function<bool()>& cancelled = {}) const {
        return AiWebFetcher(deps(timeout_ms)).fetch(url, cancelled);
    }
};

inline QByteArray deflated(const QByteArray& data) {
    return qCompress(data).mid(kQCompressSizePrefixBytes);
}

}  // namespace sak::ai::test
