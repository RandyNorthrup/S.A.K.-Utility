// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_models_dev_catalogue.h
/// @brief The vendored models.dev catalogue: catalogue facts and catalogue prices of every model.
///
/// models.dev (MIT, https://github.com/anomalyco/models.dev) publishes every provider's models with
/// their prices, windows, output limits and capability flags. S.A.K. carries a filtered copy in
/// vendor/models-dev/snapshot.json (VENDOR.json pins it by SHA-256 and records where it came from;
/// scripts/sync_models_dev_snapshot.py refreshes it), compiled into the executable. Nothing fetches
/// it at run time (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.5).
///
/// A vendor row of resources/ai/model_vendors.json names its provider there ("catalogue"); the
/// built-in ModelVendorRegistry lays the provider's models into the row as "catalogue_facts" (tool
/// calling, effort levels, the thinking toggle, window, output limit, image and PDF input: the
/// lowest-ranked capability source) and "catalogue_prices" (the models.dev cost of each model),
/// which ModelCapabilityRecord and the price quote read.

#include "sak/ai/ai_model_cost.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>

#include <expected>
#include <optional>

namespace sak::ai {

/// The snapshot and its manifest as compiled into the executable (resources/ai.qrc).
inline constexpr const char* kModelsDevSnapshotResource = ":/ai/models_dev_snapshot.json";
inline constexpr const char* kModelsDevManifestResource = ":/ai/models_dev_vendor.json";
/// The largest snapshot read (the filtered snapshot is about half a MiB).
inline constexpr qint64 kModelsDevSnapshotMaxBytes = 4LL * 1024 * 1024;

struct ModelsDevSnapshot {
    /// The day the download was made (VENDOR.json and the snapshot agree on it).
    QString fetched;
    /// Provider id -> {"models": {model id -> model}}.
    QJsonObject providers;
};

/// Parse a snapshot document (the shape the sync script writes). Refuses another format version,
/// a document with no providers, and a provider with no models.
[[nodiscard]] std::expected<ModelsDevSnapshot, QString> parseModelsDevSnapshot(
    const QByteArray& json);

/// The snapshot compiled into the executable, read once.
[[nodiscard]] const std::expected<ModelsDevSnapshot, QString>& builtinModelsDevSnapshot();

/// One snapshot model's facts in the shape of a row's "catalogue_facts" entry: tool_calling (its
/// tool_call flag), effort_levels (the "effort" reasoning option), thinking_off (a "toggle"
/// option: thinking can be switched off), context_window and max_output_tokens (its limits),
/// image_input and pdf_input (its input modalities).
[[nodiscard]] QJsonObject modelsDevFacts(const QJsonObject& model);

/// @p row with "catalogue_facts" and "catalogue_prices" filled from the provider its "catalogue"
/// names (model ids lower-cased, as capability lookups use them). A row that names no catalogue is
/// returned as it is; one that names a provider the snapshot lacks is refused.
[[nodiscard]] std::expected<QJsonObject, QString> withModelsDevCatalogue(
    QJsonObject row, const ModelsDevSnapshot& snapshot);

/// A models.dev cost object (dollars per million tokens: input, output, cache_read, cache_write,
/// reasoning, and one "context" tier) as a price card. Empty when it has no input or output price,
/// a price that is not a non-negative number under $1,000, or more than one tier (S.A.K. prices
/// one long-context tier and never guesses at a second). Reasoning tokens are billed as output:
/// where the catalogue gives reasoning its own rate, the dearer of the two is the output rate, so
/// a cost is never under-counted.
[[nodiscard]] std::optional<ModelPriceCard> priceCardFromModelsDevCost(const QJsonObject& cost);

}  // namespace sak::ai
