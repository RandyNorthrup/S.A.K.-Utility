// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_vendor.h"

#include "sak/ai/ai_models_dev_catalogue.h"

#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>
#include <utility>

namespace sak::ai {

namespace {

constexpr auto kCatalogueResource = ":/ai/model_vendors.json";
constexpr int kCatalogueFormatVersion = 1;

/// A name-to-enum table; an unknown name is an error, never a default.
template <typename Enum>
using NameTable = QList<std::pair<QLatin1StringView, Enum>>;

const NameTable<ModelWireFamily>& familyNames() {
    static const NameTable<ModelWireFamily> kNames = {
        {QLatin1StringView("responses"), ModelWireFamily::Responses},
        {QLatin1StringView("chat"), ModelWireFamily::Chat},
        {QLatin1StringView("anthropic"), ModelWireFamily::Anthropic},
        {QLatin1StringView("gemini"), ModelWireFamily::Gemini},
        {QLatin1StringView("ollama"), ModelWireFamily::Ollama},
        {QLatin1StringView("bedrock-converse"), ModelWireFamily::BedrockConverse},
    };
    return kNames;
}

const NameTable<ModelAuthHeader>& authHeaderNames() {
    static const NameTable<ModelAuthHeader> kNames = {
        {QLatin1StringView("bearer"), ModelAuthHeader::Bearer},
        {QLatin1StringView("api-key"), ModelAuthHeader::ApiKey},
        {QLatin1StringView("x-goog-api-key"), ModelAuthHeader::XGoogApiKey},
        {QLatin1StringView("x-api-key"), ModelAuthHeader::XApiKey},
        {QLatin1StringView("sigv4"), ModelAuthHeader::SigV4},
    };
    return kNames;
}

const NameTable<ModelOriginKind>& originKindNames() {
    static const NameTable<ModelOriginKind> kNames = {
        {QLatin1StringView("fixed"), ModelOriginKind::Fixed},
        {QLatin1StringView("azure-resource"), ModelOriginKind::AzureResource},
        {QLatin1StringView("aws-region"), ModelOriginKind::AwsRegion},
        {QLatin1StringView("gcp-project"), ModelOriginKind::GcpProject},
        {QLatin1StringView("loopback"), ModelOriginKind::Loopback},
        {QLatin1StringView("custom"), ModelOriginKind::Custom},
    };
    return kNames;
}

template <typename Enum>
std::expected<Enum, QString> lookup(const NameTable<Enum>& table,
                                    const QString& name,
                                    const QString& what) {
    for (const auto& [known, value] : table) {
        if (name == known) {
            return value;
        }
    }
    return std::unexpected(QStringLiteral("unknown %1 \"%2\"").arg(what, name));
}

QStringList stringList(const QJsonValue& value) {
    QStringList out;
    for (const QJsonValue item : value.toArray()) {
        out.append(item.toString());
    }
    return out;
}

/// The quirks fields held as text or as a flag: a name in the catalogue and the member it sets.
struct TextQuirk {
    QLatin1StringView name;
    QString ModelWireQuirks::* member{nullptr};
};
struct FlagQuirk {
    QLatin1StringView name;
    bool ModelWireQuirks::* member{nullptr};
};

constexpr std::array kTextQuirks{
    TextQuirk{
        .name = QLatin1StringView("output_cap_param"),
        .member = &ModelWireQuirks::output_cap_param,
    },
    TextQuirk{
        .name = QLatin1StringView("tool_choice"),
        .member = &ModelWireQuirks::tool_choice,
    },
    TextQuirk{
        .name = QLatin1StringView("prompt_cache_key"),
        .member = &ModelWireQuirks::prompt_cache_key,
    },
    TextQuirk{
        .name = QLatin1StringView("call_id_format"),
        .member = &ModelWireQuirks::call_id_format,
    },
    TextQuirk{
        .name = QLatin1StringView("reasoning_param"),
        .member = &ModelWireQuirks::reasoning_param,
    },
    TextQuirk{
        .name = QLatin1StringView("thinking_off"),
        .member = &ModelWireQuirks::thinking_off,
    },
    TextQuirk{
        .name = QLatin1StringView("reasoning_format"),
        .member = &ModelWireQuirks::reasoning_format,
    },
    TextQuirk{
        .name = QLatin1StringView("reasoning_field"),
        .member = &ModelWireQuirks::reasoning_field,
    },
};
constexpr std::array kFlagQuirks{
    FlagQuirk{
        .name = QLatin1StringView("sends_parallel_tool_calls"),
        .member = &ModelWireQuirks::sends_parallel_tool_calls,
    },
    FlagQuirk{
        .name = QLatin1StringView("usage_needs_opt_in"),
        .member = &ModelWireQuirks::usage_needs_opt_in,
    },
    FlagQuirk{
        .name = QLatin1StringView("supports_strict_tools"),
        .member = &ModelWireQuirks::supports_strict_tools,
    },
    FlagQuirk{
        .name = QLatin1StringView("sends_store_false"),
        .member = &ModelWireQuirks::sends_store_false,
    },
    FlagQuirk{
        .name = QLatin1StringView("chatgpt_plan"),
        .member = &ModelWireQuirks::chatgpt_plan,
    },
    FlagQuirk{
        .name = QLatin1StringView("tool_result_name"),
        .member = &ModelWireQuirks::tool_result_name,
    },
    FlagQuirk{
        .name = QLatin1StringView("thinking_preserved"),
        .member = &ModelWireQuirks::thinking_preserved,
    },
    FlagQuirk{
        .name = QLatin1StringView("tool_stream"),
        .member = &ModelWireQuirks::tool_stream,
    },
};

/// The retry fields: the statuses worth another try, and the vendor's documented count (JSON
/// null when it documents none).
void applyRetryQuirks(ModelWireQuirks* quirks, const QJsonObject& object) {
    if (object.contains(QStringLiteral("retry_statuses"))) {
        quirks->retry_statuses.clear();
        for (const QJsonValue status : object.value(QStringLiteral("retry_statuses")).toArray()) {
            quirks->retry_statuses.append(status.toInt());
        }
    }
    if (object.contains(QStringLiteral("max_retries"))) {
        const QJsonValue retries = object.value(QStringLiteral("max_retries"));
        quirks->max_retries = std::nullopt;
        if (retries.isDouble()) {
            quirks->max_retries = retries.toInt();
        }
    }
}

/// Apply every field @p object names onto @p quirks; absent fields keep what is there.
void applyQuirks(ModelWireQuirks* quirks, const QJsonObject& object) {
    for (const TextQuirk& quirk : kTextQuirks) {
        if (object.contains(quirk.name)) {
            quirks->*quirk.member = object.value(quirk.name).toString();
        }
    }
    for (const FlagQuirk& quirk : kFlagQuirks) {
        if (object.contains(quirk.name)) {
            quirks->*quirk.member = object.value(quirk.name).toBool();
        }
    }
    if (object.contains(QStringLiteral("cached_usage_fields"))) {
        quirks->cached_usage_fields =
            stringList(object.value(QStringLiteral("cached_usage_fields")));
    }
    if (object.contains(QStringLiteral("quota_error_codes"))) {
        quirks->quota_error_codes = stringList(object.value(QStringLiteral("quota_error_codes")));
    }
    applyRetryQuirks(quirks, object);
}

std::expected<QHash<ModelWireFamily, ModelWireQuirks>, QString> parseFamilies(
    const QJsonObject& families) {
    QHash<ModelWireFamily, ModelWireQuirks> out;
    for (auto it = families.constBegin(); it != families.constEnd(); ++it) {
        const auto family = lookup(familyNames(), it.key(), QStringLiteral("wire family"));
        if (!family) {
            return std::unexpected(family.error());
        }
        ModelWireQuirks quirks;
        applyQuirks(&quirks, it.value().toObject());
        out.insert(*family, quirks);
    }
    if (out.size() != familyNames().size()) {
        return std::unexpected(QStringLiteral("the catalogue does not define every wire family"));
    }
    return out;
}

QVector<ModelVendorTerms> parseTerms(const QJsonArray& terms) {
    QVector<ModelVendorTerms> out;
    for (const QJsonValue value : terms) {
        const QJsonObject term = value.toObject();
        out.append({
            .quote = term.value(QStringLiteral("quote")).toString(),
            .url = term.value(QStringLiteral("url")).toString(),
            .checked = term.value(QStringLiteral("checked")).toString(),
        });
    }
    return out;
}

/// The enum-valued fields of a vendor row.
std::expected<void, QString> parseVendorKinds(const QJsonObject& row, ModelVendorPreset* preset) {
    const auto family = lookup(familyNames(),
                               row.value(QStringLiteral("family")).toString(),
                               QStringLiteral("family"));
    const auto header = lookup(authHeaderNames(),
                               row.value(QStringLiteral("auth_header")).toString(),
                               QStringLiteral("auth header"));
    const QJsonObject origin = row.value(QStringLiteral("origin")).toObject();
    const auto origin_kind = lookup(originKindNames(),
                                    origin.value(QStringLiteral("kind")).toString(),
                                    QStringLiteral("origin kind"));
    if (!family) {
        return std::unexpected(family.error());
    }
    if (!header) {
        return std::unexpected(header.error());
    }
    if (!origin_kind) {
        return std::unexpected(origin_kind.error());
    }
    preset->family = *family;
    preset->auth_header = *header;
    preset->origin_kind = *origin_kind;
    const QString origin_field = *origin_kind == ModelOriginKind::Loopback
                                     ? QStringLiteral("default_url")
                                     : QStringLiteral("url");
    preset->origin_url = origin.value(origin_field).toString();
    if (*origin_kind == ModelOriginKind::Fixed && !preset->origin_url.startsWith(u"https://")) {
        return std::unexpected(QStringLiteral("a fixed origin must be https"));
    }
    return {};
}

std::expected<ModelVendorPreset, QString> parseVendor(
    const QJsonObject& source_row,
    const QHash<ModelWireFamily, ModelWireQuirks>& families,
    const ModelsDevSnapshot* models_dev) {
    std::expected<QJsonObject, QString> merged =
        models_dev == nullptr ? std::expected<QJsonObject, QString>(source_row)
                              : withModelsDevCatalogue(source_row, *models_dev);
    if (!merged) {
        return std::unexpected(merged.error());
    }
    const QJsonObject& row = *merged;
    ModelVendorPreset preset;
    preset.id = row.value(QStringLiteral("id")).toString();
    preset.label = row.value(QStringLiteral("label")).toString();
    if (preset.id.isEmpty() || preset.label.isEmpty()) {
        return std::unexpected(QStringLiteral("a vendor row has no id or label"));
    }
    if (auto kinds = parseVendorKinds(row, &preset); !kinds) {
        return std::unexpected(QStringLiteral("vendor %1: %2").arg(preset.id, kinds.error()));
    }
    preset.auth_methods = stringList(row.value(QStringLiteral("auth")));
    if (preset.auth_methods.isEmpty()) {
        return std::unexpected(QStringLiteral("vendor %1 names no sign-in method").arg(preset.id));
    }
    preset.key_page = row.value(QStringLiteral("key_page")).toString();
    preset.catalogue = row.value(QStringLiteral("catalogue")).toString();
    const QJsonObject models = row.value(QStringLiteral("models")).toObject();
    preset.models_path = models.value(QStringLiteral("path")).toString();
    preset.window_field = models.value(QStringLiteral("window_field")).toString();
    preset.price_source = models.value(QStringLiteral("price_source")).toString();
    preset.server_side_state = row.value(QStringLiteral("server_side_state")).toBool();
    preset.fixture = row.value(QStringLiteral("fixture")).toBool();
    preset.exclude_models_matching =
        stringList(row.value(QStringLiteral("exclude_models_matching")));
    preset.exclude_reason = row.value(QStringLiteral("exclude_reason")).toString();
    preset.quirks = families.value(preset.family);
    applyQuirks(&preset.quirks, row.value(QStringLiteral("quirks")).toObject());
    preset.row = row;
    preset.terms = parseTerms(row.value(QStringLiteral("terms")).toArray());
    for (const QString& pattern : std::as_const(preset.exclude_models_matching)) {
        if (!QRegularExpression(pattern).isValid()) {
            return std::unexpected(
                QStringLiteral("vendor %1 has an invalid exclusion pattern").arg(preset.id));
        }
    }
    return preset;
}

}  // namespace

bool ModelVendorPreset::excludesModel(const QString& model_id) const {
    return std::ranges::any_of(exclude_models_matching, [&model_id](const QString& pattern) {
        return QRegularExpression(pattern).match(model_id).hasMatch();
    });
}

std::expected<ModelVendorRegistry, QString> ModelVendorRegistry::fromJson(
    const QByteArray& json, const ModelsDevSnapshot* models_dev) {
    QJsonParseError parse_error{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &parse_error);
    if (parse_error.error != QJsonParseError::NoError || !doc.isObject()) {
        return std::unexpected(QStringLiteral("The model vendor catalogue is not a JSON object"));
    }
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("format_version")).toInt(-1) != kCatalogueFormatVersion) {
        return std::unexpected(
            QStringLiteral("The model vendor catalogue's format is unsupported"));
    }
    const auto families = parseFamilies(root.value(QStringLiteral("families")).toObject());
    if (!families) {
        return std::unexpected(QStringLiteral("Model vendor catalogue: %1").arg(families.error()));
    }
    ModelVendorRegistry registry;
    registry.m_checked_on = root.value(QStringLiteral("checked_on")).toString();
    QSet<QString> ids;
    for (const QJsonValue value : root.value(QStringLiteral("vendors")).toArray()) {
        auto preset = parseVendor(value.toObject(), *families, models_dev);
        if (!preset) {
            return std::unexpected(
                QStringLiteral("Model vendor catalogue: %1").arg(preset.error()));
        }
        if (ids.contains(preset->id)) {
            return std::unexpected(
                QStringLiteral("Model vendor catalogue: vendor %1 appears twice").arg(preset->id));
        }
        ids.insert(preset->id);
        registry.m_vendors.append(std::move(*preset));
    }
    if (registry.m_vendors.isEmpty()) {
        return std::unexpected(QStringLiteral("The model vendor catalogue lists no vendor"));
    }
    return registry;
}

namespace {

/// The catalogue built into the program (ModelVendorRegistry::builtin reads it once).
std::expected<ModelVendorRegistry, QString> loadBuiltinRegistry() {
    QFile file(QString::fromLatin1(kCatalogueResource));
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("The model vendor catalogue is missing"));
    }
    const auto& models_dev = builtinModelsDevSnapshot();
    if (!models_dev) {
        return std::unexpected(models_dev.error());
    }
    return ModelVendorRegistry::fromJson(file.readAll(), &*models_dev);
}

}  // namespace

const std::expected<ModelVendorRegistry, QString>& ModelVendorRegistry::builtin() {
    static const std::expected<ModelVendorRegistry, QString> kBuiltin = loadBuiltinRegistry();
    return kBuiltin;
}

const ModelVendorPreset* ModelVendorRegistry::vendor(const QString& id) const {
    for (const ModelVendorPreset& preset : m_vendors) {
        if (preset.id == id) {
            return &preset;
        }
    }
    return nullptr;
}

QString modelWireFamilyName(ModelWireFamily family) {
    for (const auto& [name, value] : familyNames()) {
        if (value == family) {
            return {name};
        }
    }
    return {};
}

}  // namespace sak::ai
