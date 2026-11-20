// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_ids.h
/// @brief The one id rule for workflows and parts. An id is also a file name (`<id>.json`), so
/// nothing that could leave its folder or confuse a file system is allowed.

#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

namespace sak::flow {

/// The two kinds of stored document.
enum class FlowCollection : std::uint8_t {
    Flows,
    Parts,
};

/// "flows" or "parts": the folder name of a collection.
[[nodiscard]] QString collectionName(FlowCollection collection);
/// The collection named @p name, or nothing.
[[nodiscard]] std::optional<FlowCollection> collectionFromName(const QString& name);
/// Both collections, in a fixed order.
[[nodiscard]] QList<FlowCollection> allCollections();

/// Lower-case words joined by single hyphens, at most kMaxLength characters.
class FlowIds {
public:
    static constexpr int kMaxLength = 64;
    /// Every part id starts with this.
    static constexpr const char* kPartPrefix = "part-";

    /// Why @p id is not a valid id (in @p collection, when given), or an empty string.
    [[nodiscard]] static QString problem(const QString& id,
                                         std::optional<FlowCollection> collection = {});
    [[nodiscard]] static bool valid(const QString& id,
                                    std::optional<FlowCollection> collection = {});
    /// A stored version's name: YYYYMMDD-HHMMSS-micro-<8 hex>.
    [[nodiscard]] static bool validVersionName(const QString& name);
    /// The words the editor uses as page names: a workflow with one of these ids could not be
    /// opened.
    [[nodiscard]] static const QStringList& reservedWords();
};

}  // namespace sak::flow
