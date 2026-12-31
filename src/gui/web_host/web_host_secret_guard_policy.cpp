// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_secret_guard_policy.cpp
/// @brief No secret over the bridge (W-D14): a to-page message that carries a secret value the
///        host holds in memory is refused, never redacted and sent.

#include "sak/web_host_policy.h"

#include <QJsonArray>

#include <algorithm>

namespace sak::web_host {

namespace {

bool textCarries(const QString& text, const QStringList& secrets) {
    return std::ranges::any_of(secrets, [&text](const QString& secret) {
        return secret.size() >= kMinGuardedSecretChars && text.contains(secret);
    });
}

bool valueCarries(const QJsonValue& value, const QStringList& secrets, int depth);

bool objectCarries(const QJsonObject& object, const QStringList& secrets, int depth) {
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (textCarries(it.key(), secrets) || valueCarries(it.value(), secrets, depth + 1)) {
            return true;
        }
    }
    return false;
}

bool valueCarries(const QJsonValue& value, const QStringList& secrets, int depth) {
    if (depth > kMaxBridgeJsonDepth) {
        return true;  // deeper than any message the bridge sends: refused rather than unread
    }
    if (value.isString()) {
        return textCarries(value.toString(), secrets);
    }
    if (value.isObject()) {
        return objectCarries(value.toObject(), secrets, depth);
    }
    if (value.isArray()) {
        const QJsonArray array = value.toArray();
        return std::ranges::any_of(array, [&secrets, depth](const QJsonValue& each) {
            return valueCarries(each, secrets, depth + 1);
        });
    }
    return false;
}

}  // namespace

bool carriesSecret(const QJsonObject& message, const QStringList& secrets) {
    return !secrets.isEmpty() && objectCarries(message, secrets, 0);
}

QString secretRefusal(const QJsonObject& message) {
    // The type only: never the value, a piece of it, its hash or its length.
    return QStringLiteral("%1 (type '%2')")
        .arg(QLatin1String(kSecretRefusal),
             message.value(QStringLiteral("type")).toString().left(kMaxBridgeTypeLength));
}

}  // namespace sak::web_host
