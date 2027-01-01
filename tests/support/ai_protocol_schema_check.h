// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

#include <expected>

/// @file ai_protocol_schema_check.h
/// @brief Test support: checks JSON against the chat protocol's JSON Schema, vendored under
/// tests/fixtures/ai_protocol_schema. S.A.K. has no JSON Schema validator, so this implements the
/// subset of draft 2020-12 the vendored files use, and fails closed on anything else:
///   - assertions: type (a name or a list of names), const, enum, properties, required,
///     additionalProperties (false or a schema), propertyNames, items, minItems, maxItems,
///     minLength, maxLength (in code points), pattern (unanchored), minimum, maximum,
///     exclusiveMinimum, oneOf (exactly one branch), anyOf (at least one);
///   - annotations, accepted and ignored: $schema, $id, title, description, readOnly, format
///     (an annotation by default in 2020-12), x-protocolVersion.
/// A schema node with any other keyword is reported as unsupported, so a newer schema that needs
/// more than this subset makes the check fail instead of passing unchecked.

namespace sak::test {

/// Every violation of @p schema by @p value, each as "<path>: <reason>"; empty when it conforms.
[[nodiscard]] QStringList aiSchemaViolations(const QJsonValue& value, const QJsonObject& schema);

/// Every keyword anywhere in @p schema outside the subset above, each as "<path>: <keyword>".
[[nodiscard]] QStringList aiUnsupportedSchemaKeywords(const QJsonObject& schema);

/// Loads one vendored schema file by name from the fixture folder.
[[nodiscard]] std::expected<QJsonObject, QString> aiLoadProtocolSchema(const QString& file_name);

/// The vendored fixture folder.
[[nodiscard]] QString aiProtocolSchemaDirectory();

}  // namespace sak::test
