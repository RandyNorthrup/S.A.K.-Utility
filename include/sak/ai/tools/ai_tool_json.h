// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QJsonArray>
#include <QJsonValue>
#include <QString>
#include <QStringList>

/// @file ai_tool_json.h
/// @brief Small JSON readers the tool families share: a model argument that may be one string or
/// a list of strings, and a string list written back without its blank entries.

namespace sak::ai {

/// The non-blank trimmed strings of @p value: an array's string entries, or one string.
[[nodiscard]] inline QStringList jsonStringList(const QJsonValue& value) {
    QStringList values;
    if (value.isArray()) {
        const auto array = value.toArray();
        for (const auto& entry : array) {
            const QString text = entry.toString().trimmed();
            if (!text.isEmpty()) {
                values << text;
            }
        }
    } else {
        const QString text = value.toString().trimmed();
        if (!text.isEmpty()) {
            values << text;
        }
    }
    return values;
}

[[nodiscard]] inline QJsonArray stringListToJsonArray(const QStringList& values) {
    QJsonArray array;
    for (const auto& value : values) {
        if (!value.trimmed().isEmpty()) {
            array.append(value);
        }
    }
    return array;
}

}  // namespace sak::ai
