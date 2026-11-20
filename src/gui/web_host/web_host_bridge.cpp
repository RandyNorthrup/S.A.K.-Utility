// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_bridge.cpp
/// @brief The bridge base (every message checked before a subclass or the page sees it) and the
///        minimal proxy the page reaches in front of it (W-D14).

#include "sak/web_host_bridge.h"

#include <QElapsedTimer>

namespace sak {

namespace {

/// One monotonic clock per process, for proxies made without one.
qint64 monotonicMilliseconds() {
    static const QElapsedTimer kStarted = [] {
        QElapsedTimer timer;
        timer.start();
        return timer;
    }();
    return kStarted.elapsed();
}

}  // namespace

WebHostBridge::WebHostBridge(QObject* parent) : QObject(parent) {}

WebHostBridge::~WebHostBridge() = default;

void WebHostBridge::setSecretValueSource(const SecretValueSource* source) {
    m_secrets = source;
}

void WebHostBridge::postToPage(const QJsonObject& message) {
    // Refused, never redacted and sent: a credential the host holds has no business in a page,
    // and the refusal names the type only.
    if (m_secrets != nullptr &&
        web_host::carriesSecret(message, m_secrets->currentSecretValues())) {
        Q_EMIT refused(web_host::secretRefusal(message));
        return;
    }
    const auto prepared = web_host::preparePageMessage(message);
    if (!prepared) {
        Q_EMIT refused(prepared.error());
        return;
    }
    Q_EMIT hostMessage(*prepared);
}

void WebHostBridge::helloAnswered() {
    Q_EMIT hostReady();
}

void WebHostBridge::receive(const QString& json) {
    const auto message = web_host::parsePageMessage(json);
    if (!message) {
        Q_EMIT refused(message.error());
        return;
    }
    if (const auto valid = validate(*message); !valid) {
        Q_EMIT refused(QStringLiteral("The page sent a '%1' message that was refused: %2")
                           .arg(message->value(QStringLiteral("type")).toString(), valid.error()));
        return;
    }
    Q_EMIT messageFromPage(*message);
}

WebHostBridgeProxy::WebHostBridgeProxy(
    WebHostBridge* bridge, Sinks sinks, Clock clock, web_host::FloodLimits limits, QObject* parent)
    : QObject(parent)
    , m_bridge(bridge)
    , m_sinks(std::move(sinks))
    , m_clock(clock ? std::move(clock) : Clock(monotonicMilliseconds))
    , m_flood(limits) {
    if (m_bridge.isNull()) {
        bridgeDestroyed();
        return;
    }
    connect(m_bridge.data(), &WebHostBridge::hostMessage, this, &WebHostBridgeProxy::hostMessage);
    connect(m_bridge.data(), &QObject::destroyed, this, [this] { bridgeDestroyed(); });
}

WebHostBridgeProxy::~WebHostBridgeProxy() = default;

bool WebHostBridgeProxy::attached() const {
    return !m_lost && !m_bridge.isNull();
}

bool WebHostBridgeProxy::admitted(const QString& text) {
    if (!attached()) {
        return false;  // reported once, when the bridge went
    }
    const qint64 now = m_clock();
    const web_host::FloodVerdict verdict = m_flood.admit(now, text);
    if (const auto summary = m_flood.takeSummary(now); summary && m_sinks.refuse) {
        m_sinks.refuse(*summary);
    }
    // Refused: counted, summarised once per window, never answered.
    return verdict == web_host::FloodVerdict::Passed;
}

void WebHostBridgeProxy::receive(const QString& json) {
    if (admitted(json)) {
        m_bridge->receive(json);
    }
}

void WebHostBridgeProxy::helloAnswered() {
    // One more copy of the hello for the flood guard: a page that says hello in a loop is held to
    // the repeat limit, so the consumer is not asked to send its state at that rate.
    if (admitted(QLatin1String(web_host::kHelloMessage))) {
        m_bridge->helloAnswered();
    }
}

void WebHostBridgeProxy::bridgeDestroyed() {
    if (m_lost) {
        return;
    }
    m_lost = true;
    if (m_sinks.lost) {
        m_sinks.lost(QStringLiteral(
            "The page's bridge object was destroyed; the page no longer reaches S.A.K."));
    }
}

}  // namespace sak
