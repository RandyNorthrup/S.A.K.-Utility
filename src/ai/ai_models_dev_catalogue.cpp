// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_models_dev_catalogue.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QJsonValue>

#include <algorithm>
#include <cmath>

namespace sak::ai {

namespace {

constexpr int kSnapshotFormatVersion = 1;
constexpr double kMicroPerUnit = 1'000'000.0;
/// A catalog price at or above this many dollars per million tokens is refused (the dearest
/// published rate is $600; the bound keeps the cost arithmetic in range, as parseUsdPerMillion's).
constexpr double kMaxUsdPerMillion = 1000.0;
/// models.dev prices are decimal dollars; their micro-dollar value is an integer to within the
/// rounding of a double. A price finer than a micro-dollar per million tokens is rounded UP, so a
/// cost is never under-counted.
constexpr double kWholeMicroTolerance = 1e-6;

/// A models.dev dollars-per-million number as micro-dollars per million tokens.
std::optional<qint64> microPerMillion(const QJsonValue& value) {
    if (!value.isDouble()) {
        return std::nullopt;
    }
    const double dollars = value.toDouble();
    if (!std::isfinite(dollars) || dollars < 0.0 || dollars >= kMaxUsdPerMillion) {
        return std::nullopt;
    }
    return static_cast<qint64>(std::ceil((dollars * kMicroPerUnit) - kWholeMicroTolerance));
}

/// An optional rate: absent is empty, present but malformed refuses the whole card.
bool optionalRate(const QJsonObject& cost, const QString& field, std::optional<qint64>* rate) {
    if (!cost.contains(field)) {
        return true;
    }
    *rate = microPerMillion(cost.value(field));
    return rate->has_value();
}

/// The one "context" tier of @p cost laid into @p card; false when the tier is malformed.
bool applyTier(const QJsonObject& tier_cost, ModelPriceCard* card) {
    const QJsonObject tier = tier_cost.value(QStringLiteral("tier")).toObject();
    const qint64 from = tier.value(QStringLiteral("size")).toInteger();
    const std::optional<qint64> input = microPerMillion(tier_cost.value(QStringLiteral("input")));
    const std::optional<qint64> output = microPerMillion(tier_cost.value(QStringLiteral("output")));
    if (tier.value(QStringLiteral("type")).toString() != QLatin1String("context") || from <= 0 ||
        !input || !output) {
        return false;
    }
    card->long_context_from_tokens = from;
    card->long_input = *input;
    card->long_output = *output;
    return optionalRate(tier_cost, QStringLiteral("cache_read"), &card->long_cached_input) &&
           optionalRate(tier_cost, QStringLiteral("cache_write"), &card->long_cache_write);
}

QJsonArray lowerStrings(const QJsonArray& values) {
    QJsonArray out;
    for (const QJsonValue value : values) {
        out.append(value.toString().trimmed().toLower());
    }
    return out;
}

void putPositive(QJsonObject* facts, const QString& field, const QJsonValue& value) {
    if (value.isDouble() && value.toInteger() > 0) {
        facts->insert(field, value.toInteger());
    }
}

}  // namespace

std::expected<ModelsDevSnapshot, QString> parseModelsDevSnapshot(const QByteArray& json) {
    QJsonParseError parse_error{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::unexpected(QStringLiteral("The models.dev snapshot is not a JSON object"));
    }
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("format_version")).toInt(-1) != kSnapshotFormatVersion) {
        return std::unexpected(QStringLiteral("The models.dev snapshot's format is unsupported"));
    }
    ModelsDevSnapshot snapshot;
    snapshot.fetched = root.value(QStringLiteral("fetched")).toString();
    snapshot.providers = root.value(QStringLiteral("providers")).toObject();
    if (snapshot.providers.isEmpty() || snapshot.fetched.isEmpty()) {
        return std::unexpected(QStringLiteral("The models.dev snapshot lists no provider"));
    }
    for (auto it = snapshot.providers.constBegin(); it != snapshot.providers.constEnd(); ++it) {
        if (it.value().toObject().value(QStringLiteral("models")).toObject().isEmpty()) {
            return std::unexpected(
                QStringLiteral("The models.dev snapshot's provider %1 has no models")
                    .arg(it.key()));
        }
    }
    return snapshot;
}

namespace {

/// The snapshot built into the program (builtinModelsDevSnapshot reads it once).
std::expected<ModelsDevSnapshot, QString> loadBuiltinSnapshot() {
    QFile file(QString::fromLatin1(kModelsDevSnapshotResource));
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("The models.dev snapshot is missing"));
    }
    const QByteArray bytes = file.read(kModelsDevSnapshotMaxBytes + 1);
    if (bytes.size() > kModelsDevSnapshotMaxBytes) {
        return std::unexpected(QStringLiteral("The models.dev snapshot is too large"));
    }
    return parseModelsDevSnapshot(bytes);
}

}  // namespace

const std::expected<ModelsDevSnapshot, QString>& builtinModelsDevSnapshot() {
    static const std::expected<ModelsDevSnapshot, QString> kBuiltin = loadBuiltinSnapshot();
    return kBuiltin;
}

QJsonObject modelsDevFacts(const QJsonObject& model) {
    QJsonObject facts;
    const QJsonValue tool_call = model.value(QStringLiteral("tool_call"));
    if (tool_call.isBool()) {
        facts.insert(QStringLiteral("tool_calling"), tool_call.toBool());
    }
    for (const QJsonValue value : model.value(QStringLiteral("reasoning_options")).toArray()) {
        const QJsonObject option = value.toObject();
        const QString type = option.value(QStringLiteral("type")).toString();
        const QJsonArray values = option.value(QStringLiteral("values")).toArray();
        if (type == QLatin1String("effort") && !values.isEmpty()) {
            facts.insert(QStringLiteral("effort_levels"), lowerStrings(values));
        } else if (type == QLatin1String("toggle")) {
            facts.insert(QStringLiteral("thinking_off"), true);
        }
    }
    const QJsonObject limit = model.value(QStringLiteral("limit")).toObject();
    putPositive(&facts, QStringLiteral("context_window"), limit.value(QStringLiteral("context")));
    putPositive(&facts, QStringLiteral("max_output_tokens"), limit.value(QStringLiteral("output")));
    const QJsonValue inputs =
        model.value(QStringLiteral("modalities")).toObject().value(QStringLiteral("input"));
    if (inputs.isArray()) {
        const QJsonArray input = inputs.toArray();
        facts.insert(QStringLiteral("image_input"), input.contains(QStringLiteral("image")));
        facts.insert(QStringLiteral("pdf_input"), input.contains(QStringLiteral("pdf")));
    }
    return facts;
}

std::expected<QJsonObject, QString> withModelsDevCatalogue(QJsonObject row,
                                                           const ModelsDevSnapshot& snapshot) {
    const QString provider = row.value(QStringLiteral("catalogue")).toString();
    if (provider.isEmpty()) {
        return row;
    }
    const QJsonObject models =
        snapshot.providers.value(provider).toObject().value(QStringLiteral("models")).toObject();
    if (models.isEmpty()) {
        return std::unexpected(
            QStringLiteral("vendor %1 names the catalog %2, which the models.dev snapshot lacks")
                .arg(row.value(QStringLiteral("id")).toString(), provider));
    }
    QJsonObject facts;
    QJsonObject prices;
    for (auto it = models.constBegin(); it != models.constEnd(); ++it) {
        const QString id = it.key().trimmed().toLower();
        const QJsonObject model = it.value().toObject();
        facts.insert(id, modelsDevFacts(model));
        if (model.value(QStringLiteral("cost")).isObject()) {
            prices.insert(id, model.value(QStringLiteral("cost")));
        }
    }
    row.insert(QStringLiteral("catalogue_facts"), facts);
    row.insert(QStringLiteral("catalogue_prices"), prices);
    row.insert(QStringLiteral("catalogue_fetched"), snapshot.fetched);
    return row;
}

std::optional<ModelPriceCard> priceCardFromModelsDevCost(const QJsonObject& cost) {
    const std::optional<qint64> input = microPerMillion(cost.value(QStringLiteral("input")));
    std::optional<qint64> output = microPerMillion(cost.value(QStringLiteral("output")));
    if (!input || !output) {
        return std::nullopt;
    }
    std::optional<qint64> reasoning;
    if (!optionalRate(cost, QStringLiteral("reasoning"), &reasoning)) {
        return std::nullopt;
    }
    ModelPriceCard card{
        .input = *input,
        .cached_input = {},
        .cache_write = {},
        .output = std::max(*output, reasoning.value_or(0)),
        .long_cached_input = {},
        .long_cache_write = {},
    };
    if (!optionalRate(cost, QStringLiteral("cache_read"), &card.cached_input) ||
        !optionalRate(cost, QStringLiteral("cache_write"), &card.cache_write)) {
        return std::nullopt;
    }
    const QJsonArray tiers = cost.value(QStringLiteral("tiers")).toArray();
    if (tiers.size() > 1) {
        return std::nullopt;
    }
    if (tiers.size() == 1 && !applyTier(tiers.at(0).toObject(), &card)) {
        return std::nullopt;
    }
    return card;
}

}  // namespace sak::ai
