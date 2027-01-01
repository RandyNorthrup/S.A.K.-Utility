// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_bridge.h
/// @brief The consumer's bridge object, and the one minimal object a TRUSTED page reaches over
///        QWebChannel in front of it.
///
/// Both live in sak_web_host_policy, not with the WebEngine glue: they are QObjects and nothing
/// more, so a consumer's bridge subclass and the guards in front of it build and run in tests
/// that load no Chromium. WebHostView publishes a WebHostBridgeProxy (receive, helloAnswered and
/// hostMessage, nothing else) as the page's only channel object, in the bridge's own script world
/// (W-D14), and the proxy forwards to the consumer's WebHostBridge.

#pragma once

#include "sak/web_host_policy.h"

#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <expected>
#include <functional>

namespace sak {

/// The secret values the host holds IN MEMORY at this moment (vault keys, tokens, a passphrase),
/// so a to-page message that would carry one is refused (W-D14). It reads what is already
/// unlocked and never unlocks, prompts or reads a store: a locked or empty vault gives an empty
/// list, and messages then post as usual.
class SecretValueSource {
public:
    SecretValueSource() = default;
    virtual ~SecretValueSource() = default;
    SecretValueSource(const SecretValueSource&) = delete;
    SecretValueSource& operator=(const SecretValueSource&) = delete;
    SecretValueSource(SecretValueSource&&) = delete;
    SecretValueSource& operator=(SecretValueSource&&) = delete;

    [[nodiscard]] virtual QStringList currentSecretValues() const = 0;
};

/// A subclass sees validated JSON only: the base refuses an oversized, malformed or key-bearing
/// message (web_host::parsePageMessage) before validate() is asked, and postToPage refuses a
/// message carrying a secret value the host holds (SecretValueSource), then redacts secrets and
/// checks the size (web_host::preparePageMessage) before anything reaches the page.
class SAK_WEB_HOST_POLICY_API WebHostBridge : public QObject {
    Q_OBJECT

public:
    static constexpr qsizetype kMaxMessageBytes = web_host::kMaxBridgeMessageBytes;

    explicit WebHostBridge(QObject* parent = nullptr);
    ~WebHostBridge() override;
    WebHostBridge(const WebHostBridge&) = delete;
    WebHostBridge& operator=(const WebHostBridge&) = delete;
    WebHostBridge(WebHostBridge&&) = delete;
    WebHostBridge& operator=(WebHostBridge&&) = delete;

    /// The secret values postToPage refuses to send; null (the default) checks none. The source
    /// must outlive the bridge's use of it.
    void setSecretValueSource(const SecretValueSource* source);

    /// Sends @p message to the page as hostMessage: refused when it carries a secret value the
    /// host holds, else redacted and size-checked. A message that cannot be sent is reported as
    /// refused, and nothing reaches the page.
    void postToPage(const QJsonObject& message);

    /// From the proxy: the bridge world answered the page's hello. Emits hostReady.
    void helloAnswered();

Q_SIGNALS:
    /// A message the page sent, after the base checks and validate() accepted it.
    void messageFromPage(const QJsonObject& message);
    /// The page's side: the proxy forwards this to the bridge world, which hands it to the page.
    void hostMessage(const QString& json);
    /// The page said hello and was answered (kHostReadyMessage): it listens now. A consumer sends
    /// the page's first state on this, never on loadFinished, which can come before the page's
    /// script is listening. Once per answered hello: a page that says hello again (its script
    /// restarted) gets its state again. Flood-limited like the page's messages.
    void hostReady();
    /// A message refused in either direction, with the reason in plain words. Logged once by
    /// the view that owns the page.
    void refused(const QString& reason);

public Q_SLOTS:
    /// A page message, through the proxy.
    void receive(const QString& json);

protected:
    /// Subclass hook: return an error to refuse (unknown type, bad shape, a field out of range).
    [[nodiscard]] virtual std::expected<void, QString> validate(
        const QJsonObject& message) const = 0;

private:
    const SecretValueSource* m_secrets{nullptr};
};

/// The object the page's bridge world reaches over QWebChannel, owned by the view (W-D14). Its
/// own meta-object holds receive, helloAnswered and hostMessage and nothing else (no property, no
/// other slot or invokable; Qt adds QObject's own), so the page reaches none of the consumer's
/// logic. receive and helloAnswered pass the flood guard before the consumer's bridge sees
/// anything; hostMessage carries what the consumer's bridge posts. Both ends are watched: when the
/// consumer's bridge is destroyed the proxy stops and reports it once; nothing is called on a dead
/// object.
SAK_WEB_HOST_EXPORTED_CLASS_BEGIN
class SAK_WEB_HOST_POLICY_API WebHostBridgeProxy final : public QObject {
    Q_OBJECT

public:
    /// Where the proxy reports, from C++ only (never a signal the page could reach).
    struct Sinks {
        std::function<void(const QString&)> refuse;  ///< a flood summary, once per window
        std::function<void(const QString&)> lost;    ///< the consumer's bridge is gone, once
    };
    /// Milliseconds, monotonic; injectable for tests.
    using Clock = std::function<qint64()>;

    WebHostBridgeProxy(WebHostBridge* bridge,
                       Sinks sinks,
                       Clock clock = Clock(),
                       web_host::FloodLimits limits = web_host::FloodLimits(),
                       QObject* parent = nullptr);
    ~WebHostBridgeProxy() override;
    WebHostBridgeProxy(const WebHostBridgeProxy&) = delete;
    WebHostBridgeProxy& operator=(const WebHostBridgeProxy&) = delete;
    WebHostBridgeProxy(WebHostBridgeProxy&&) = delete;
    WebHostBridgeProxy& operator=(WebHostBridgeProxy&&) = delete;

    /// Is the consumer's bridge still there?
    [[nodiscard]] bool attached() const;

Q_SIGNALS:
    /// What the consumer's bridge posts, for the bridge world.
    void hostMessage(const QString& json);

public Q_SLOTS:
    /// Invokable from JavaScript: a page message, flood-checked, then the bridge's.
    void receive(const QString& json);
    /// Invokable from JavaScript: the bridge world answered a hello (kHelloAnsweredMethod),
    /// flood-checked as one more copy of the hello, then the bridge's hostReady.
    void helloAnswered();

private:
    /// Attached, and @p text passes the flood guard (a summary goes to the refuse sink).
    [[nodiscard]] bool admitted(const QString& text);
    void bridgeDestroyed();

    QPointer<WebHostBridge> m_bridge;
    Sinks m_sinks;
    Clock m_clock;
    web_host::MessageFloodGuard m_flood;
    bool m_lost{false};
};
SAK_WEB_HOST_EXPORTED_CLASS_END

}  // namespace sak
