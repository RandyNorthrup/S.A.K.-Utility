// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_bridge_policy.cpp
/// @brief What a bridge message may hold, in each direction, and the script of the bridge's own
///        world (W-D14).

#include "sak/ai/ai_secret_redaction.h"
#include "sak/web_host_policy.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>

namespace sak::web_host {

namespace {

/// The bridge world's script (W-D14), after qwebchannel.js. Each %N is filled in by
/// bridgeWorldScript from the constants of web_host_policy.h, so the wire is named in one place.
/// The page and this world share the document but not their JavaScript objects: a CustomEvent's
/// detail crosses only as a string, so every detail is JSON text, and the page never sees
/// qt.webChannelTransport. A message is forwarded to the host only as the exact text the page
/// sent, and only when it is a JSON object with a "type" and no "sak" key; the hello is answered
/// here, and the host told right after (kHelloAnsweredMethod), so it posts to a page that listens;
/// anything else is dropped and counted, never answered. Nothing here listens for its own
/// kHostToPageEvent, so a page that echoes cannot loop it back. sakBridgeStatus, a read-only
/// function of this world alone (the page's world cannot see it), says whether the channel is up,
/// how many events were dropped, and what the channel publishes, for the host's own reading.
constexpr auto kBridgeWorldScriptTemplate = R"JS((function () {
  'use strict';
  const toHost = '%1';
  const toPage = '%2';
  const hostReady = '%3';
  const answered = '%5';
  let bridge = null;
  let helloSeen = false;
  let dropped = 0;
  let published = [];
  const post = function (text) {
    document.dispatchEvent(new CustomEvent(toPage, { detail: text }));
  };
  const kindOf = function (text) {
    let message = null;
    try { message = JSON.parse(text); } catch (error) { return 'drop'; }
    if (message === null || typeof message !== 'object' || Array.isArray(message)) { return 'drop'; }
    if (Object.prototype.hasOwnProperty.call(message, 'sak')) {
      return message.sak === 'hello' && Object.keys(message).length === 1 ? 'hello' : 'drop';
    }
    return typeof message.type === 'string' ? 'message' : 'drop';
  };
  document.addEventListener(toHost, function (event) {
    const text = event.detail;
    const kind = typeof text === 'string' ? kindOf(text) : 'drop';
    if (kind === 'hello') {
      helloSeen = true;
      if (bridge !== null) { post(hostReady); bridge[answered](); }
    } else if (kind === 'message' && bridge !== null) {
      bridge.receive(text);
    } else {
      dropped += 1;
    }
  });
  Object.defineProperty(globalThis, 'sakBridgeStatus', {
    value: function () {
      return JSON.stringify({
        ready: bridge !== null,
        dropped: dropped,
        objects: published,
        members: bridge === null ? [] : Object.keys(bridge).sort()
      });
    }
  });
  new QWebChannel(qt.webChannelTransport, function (channel) {
    published = Object.keys(channel.objects);
    bridge = channel.objects['%4'];
    bridge.hostMessage.connect(post);
    if (helloSeen) { post(hostReady); bridge[answered](); }
  });
})();
)JS";

const QRegularExpression& messageTypePattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[A-Za-z][A-Za-z0-9_]*$"));
    return kPattern;
}

/// The first problem in @p value: a level deeper than kMaxBridgeJsonDepth, or a key that names a
/// secret. A page never hands S.A.K. a credential through the bridge; a credential is typed into
/// S.A.K.'s own dialog, so a message that carries one is refused whole rather than scrubbed.
std::expected<void, QString> checkJsonValue(const QJsonValue& value, int depth) {
    if (depth > kMaxBridgeJsonDepth) {
        return std::unexpected(
            QStringLiteral("The page sent a message nested deeper than %1 levels.")
                .arg(kMaxBridgeJsonDepth));
    }
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            if (sak::ai::keyNamesASecret(it.key())) {
                return std::unexpected(
                    QStringLiteral("The page sent a message with a '%1' field; credentials never "
                                   "travel through a page.")
                        .arg(it.key().left(kMaxBridgeTypeLength)));
            }
            if (const auto inner = checkJsonValue(it.value(), depth + 1); !inner) {
                return inner;
            }
        }
    } else if (value.isArray()) {
        for (const auto& each : value.toArray()) {
            if (const auto inner = checkJsonValue(each, depth + 1); !inner) {
                return inner;
            }
        }
    }
    return {};
}

/// The one key a page message may carry although its name reads as a secret (security ruling,
/// coordinator 2026-12-01): the chat page's attachMedia names its picture by a "pathToken", and
/// the host discards that value unread (the picture comes from S.A.K.'s own dialog). Exactly
/// this key, exactly in this message type, at the message's top level only: the same key nested
/// anywhere, in another type, or spelled another way is refused as any other secret-named key.
/// Its value is never read, stored, logged or echoed here; it is still checked as a value below.
bool isDiscardedUnreadKey(const QString& type, const QString& key) {
    return type == QLatin1String("attachMedia") && key == QLatin1String("pathToken");
}

/// The message object is level 1 of checkJsonValue's depth; its values are level 2.
constexpr int kMessageValueDepth = 2;

/// checkJsonValue for the message object itself, with the one exemption above at its top level.
std::expected<void, QString> checkMessageObject(const QJsonObject& message, const QString& type) {
    for (auto it = message.begin(); it != message.end(); ++it) {
        if (!isDiscardedUnreadKey(type, it.key()) && sak::ai::keyNamesASecret(it.key())) {
            return std::unexpected(
                QStringLiteral("The page sent a message with a '%1' field; credentials never "
                               "travel through a page.")
                    .arg(it.key().left(kMaxBridgeTypeLength)));
        }
        if (const auto inner = checkJsonValue(it.value(), kMessageValueDepth); !inner) {
            return inner;
        }
    }
    return {};
}

}  // namespace

std::expected<QJsonObject, QString> parsePageMessage(const QString& json) {
    const QByteArray bytes = json.toUtf8();
    if (bytes.size() > kMaxBridgeMessageBytes) {
        return std::unexpected(
            QStringLiteral("The page sent a message of %1 bytes; the limit is %2.")
                .arg(bytes.size())
                .arg(kMaxBridgeMessageBytes));
    }
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::unexpected(
            QStringLiteral("The page sent a message that is not a JSON object."));
    }
    const QString type = document.object().value(QStringLiteral("type")).toString();
    if (type.size() > kMaxBridgeTypeLength || !messageTypePattern().match(type).hasMatch()) {
        return std::unexpected(QStringLiteral(
            "The page sent a message without a type made of a letter, then letters, digits or "
            "'_'."));
    }
    // The bridge world answers its own handshake; a "sak" key never reaches the host.
    if (document.object().contains(QStringLiteral("sak"))) {
        return std::unexpected(QStringLiteral(
            "The page sent a message with the bridge's own \"sak\" key; it was refused."));
    }
    if (const auto checked = checkMessageObject(document.object(), type); !checked) {
        return std::unexpected(checked.error());
    }
    return document.object();
}

std::expected<QString, QString> preparePageMessage(const QJsonObject& message) {
    const QJsonObject redacted = sak::ai::redactSecretsInJson(message);
    const QByteArray serialized = QJsonDocument(redacted).toJson(QJsonDocument::Compact);
    if (serialized.size() > kMaxBridgeMessageBytes) {
        return std::unexpected(
            QStringLiteral("A message for the page came to %1 bytes; the limit is %2, so it was "
                           "not sent.")
                .arg(serialized.size())
                .arg(kMaxBridgeMessageBytes));
    }
    return QString::fromUtf8(serialized);
}

QString bridgeWorldScript() {
    return QString::fromLatin1(kBridgeWorldScriptTemplate)
        .arg(QLatin1String(kPageToHostEvent),
             QLatin1String(kHostToPageEvent),
             QLatin1String(kHostReadyMessage),
             QLatin1String(kBridgeObjectName),
             QLatin1String(kHelloAnsweredMethod));
}

}  // namespace sak::web_host
