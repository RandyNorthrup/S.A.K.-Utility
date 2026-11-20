// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_json.h
/// @brief Strict JSON for Flows: the reader refuses what QJsonDocument would quietly accept, and
/// the writer produces one canonical byte form so a document's revision is a fingerprint of its
/// content.
///
/// QJsonDocument keeps the LAST of two equal keys and sorts an object's keys, so it can neither
/// refuse a duplicated key nor write keys in the order a person reads them. A flow whose
/// "condition" key appears twice would otherwise run with whichever value came last.

#include <QByteArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include <expected>
#include <functional>

namespace sak::flow {

/// Deepest nesting of arrays and objects the reader accepts.
inline constexpr int kFlowJsonMaxDepth = 64;
/// Largest JSON text the reader accepts, in bytes.
inline constexpr qsizetype kFlowJsonMaxBytes = qsizetype{4} * 1024 * 1024;
/// Characters of a document's SHA-256 (hex) used as its revision.
inline constexpr int kFlowRevisionLength = 16;

/// The key order for one object, given its context: the context of a document is its kind
/// ("flow", "part"), and a member's context is "<parent context>/<key>" (arrays keep the
/// context of the key that holds them). Keys the order does not list follow in sorted order.
using FlowKeyOrder = std::function<QStringList(const QString& context)>;

/// Strict JSON reading and canonical writing.
class FlowJson {
public:
    /// Parse UTF-8 JSON strictly: valid UTF-8 (a leading byte-order mark is dropped), no
    /// duplicate keys, no nesting deeper than kFlowJsonMaxDepth, no whole number too large to
    /// keep exactly, nothing after the value. The error says where and why, in plain words.
    [[nodiscard]] static std::expected<QJsonValue, QString> parse(const QByteArray& bytes);

    /// parse(), refused unless the value is an object.
    [[nodiscard]] static std::expected<QJsonObject, QString> parseObject(const QByteArray& bytes);

    /// The canonical text of @p value: UTF-8, LF, one-space indent, keys in @p order for
    /// @p context, non-ASCII kept as is, and a final newline.
    [[nodiscard]] static QByteArray canonical(const QJsonValue& value,
                                              const QString& context,
                                              const FlowKeyOrder& order);

    /// One line of compact JSON (keys sorted, no newline): for JSON Lines records.
    [[nodiscard]] static QByteArray line(const QJsonObject& object);

    /// The first kFlowRevisionLength hex digits of the SHA-256 of @p bytes.
    [[nodiscard]] static QString revisionOf(const QByteArray& bytes);
};

}  // namespace sak::flow
