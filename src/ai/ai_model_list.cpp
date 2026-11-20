// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_list.h"

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_picker.h"
#include "sak/app_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>

namespace sak::ai {

namespace {

constexpr int kCacheFormatVersion = 1;
constexpr qsizetype kModelIdMaxChars = 256;

/// A model id as a vendor sends one: printable, no spaces, not absurdly long.
bool isModelId(const QString& id) {
    return !id.isEmpty() && id.size() <= kModelIdMaxChars &&
           std::ranges::none_of(id, [](QChar ch) { return ch.isSpace() || !ch.isPrint(); });
}

std::expected<QStringList, QString> modelIdsFrom(const QJsonValue& value) {
    if (!value.isArray() || value.toArray().size() > kModelListMaxModels) {
        return std::unexpected(QStringLiteral("its models are not a list of model ids"));
    }
    QStringList ids;
    for (const QJsonValue item : value.toArray()) {
        if (!item.isString() || !isModelId(item.toString())) {
            return std::unexpected(QStringLiteral("it holds an entry that is not a model id"));
        }
        ids.append(item.toString());
    }
    return ids;
}

std::expected<QByteArray, QString> readBounded(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(file.errorString());
    }
    QByteArray bytes = file.read(kModelListCacheMaxBytes + 1);
    if (bytes.size() > kModelListCacheMaxBytes) {
        return std::unexpected(
            QStringLiteral("it is larger than %1 bytes").arg(kModelListCacheMaxBytes));
    }
    return bytes;
}

/// The cache's optional entries and refusals; refused (never guessed) when they are not a list of
/// objects and a map of strings within the bounds.
std::expected<void, QString> parseKnown(const QJsonObject& root, CachedModelList* list) {
    const QJsonValue entries = root.value(QStringLiteral("entries"));
    if (!entries.isUndefined()) {
        if (!entries.isArray() || entries.toArray().size() > kModelListMaxModels) {
            return std::unexpected(QStringLiteral("its entries are not a list of models"));
        }
        for (const QJsonValue entry : entries.toArray()) {
            if (!entry.isObject()) {
                return std::unexpected(QStringLiteral("it holds an entry that is not a model"));
            }
            list->entries.append(entry.toObject());
        }
    }
    const QJsonObject refused = root.value(QStringLiteral("refused")).toObject();
    if (refused.size() > kModelListMaxModels) {
        return std::unexpected(QStringLiteral("it holds too many refusals"));
    }
    for (auto it = refused.constBegin(); it != refused.constEnd(); ++it) {
        if (!it.value().isString() || !isModelId(it.key())) {
            return std::unexpected(QStringLiteral("it holds a refusal that is not one"));
        }
        list->refused.insert(it.key(), it.value().toString());
    }
    return {};
}

std::expected<CachedModelList, QString> parseCache(const QByteArray& bytes,
                                                   const QString& vendor_id) {
    const QJsonObject root = QJsonDocument::fromJson(bytes).object();
    if (root.value(QStringLiteral("format_version")).toInt() != kCacheFormatVersion) {
        return std::unexpected(
            QStringLiteral("it is not a version %1 model list").arg(kCacheFormatVersion));
    }
    CachedModelList list;
    list.vendor_id = root.value(QStringLiteral("vendor")).toString();
    if (list.vendor_id != vendor_id) {
        return std::unexpected(QStringLiteral("it is the list of another vendor"));
    }
    list.fetched_at = QDateTime::fromString(root.value(QStringLiteral("fetched_at")).toString(),
                                            Qt::ISODate);
    if (!list.fetched_at.isValid()) {
        return std::unexpected(QStringLiteral("it does not say when it was fetched"));
    }
    std::expected<QStringList, QString> models = modelIdsFrom(root.value(QStringLiteral("models")));
    if (!models) {
        return std::unexpected(models.error());
    }
    list.models = std::move(*models);
    if (auto known = parseKnown(root, &list); !known) {
        return std::unexpected(known.error());
    }
    return list;
}

}  // namespace

std::expected<QVector<QJsonObject>, QString> modelsListEntries(const QByteArray& body) {
    const QJsonObject root = QJsonDocument::fromJson(body).object();
    const QJsonValue data = root.contains(QStringLiteral("data"))
                                ? root.value(QStringLiteral("data"))
                                : root.value(QStringLiteral("models"));
    if (!data.isArray() || data.toArray().size() > kModelListMaxModels) {
        return std::unexpected(QStringLiteral("The models list holds no list of models"));
    }
    QVector<QJsonObject> entries;
    for (const QJsonValue value : data.toArray()) {
        if (value.isObject()) {
            entries.append(value.toObject());
        }
    }
    return entries;
}

QJsonObject modelsListEntryFacts(const ModelVendorPreset& vendor, const QJsonObject& entry) {
    QStringList fields{
        QStringLiteral("id"),
        QStringLiteral("name"),
        QStringLiteral("capabilities"),
        QStringLiteral("pricing"),
        QStringLiteral("prompt_text_token_price"),
        QStringLiteral("cached_prompt_text_token_price"),
        QStringLiteral("completion_text_token_price"),
        QStringLiteral("prompt_text_token_price_long_context"),
        QStringLiteral("cached_prompt_text_token_price_long_context"),
        QStringLiteral("completion_text_token_price_long_context"),
        QStringLiteral("long_context_threshold"),
    };
    fields.append(vendor.window_field);
    fields.append(vendor.row.value(QStringLiteral("models"))
                      .toObject()
                      .value(QStringLiteral("max_output_field"))
                      .toString());
    QJsonObject kept;
    for (const QString& field : std::as_const(fields)) {
        if (!field.isEmpty() && entry.contains(field)) {
            kept.insert(field, entry.value(field));
        }
    }
    return kept;
}

QString ModelListSelection::summary() const {
    QString text = QStringLiteral("models that call tools offered: %1").arg(offered.size());
    if (!without_tools.isEmpty()) {
        text +=
            QStringLiteral("; left out, tool calling not confirmed: %1").arg(without_tools.size());
    }
    if (!excluded.isEmpty()) {
        text += QStringLiteral("; left out, %1: %2")
                    .arg(exclude_reason, QString::number(excluded.size()));
    }
    return text;
}

ModelListSelection selectToolCallingModels(const ModelVendorPreset& vendor,
                                           const QStringList& model_ids) {
    // The picker's rule (modelChoices) with nothing known beyond the vendor's row.
    ModelListSelection selection;
    selection.exclude_reason = vendor.exclude_reason;
    for (const ModelChoice& choice : modelChoices(vendor, model_ids, ModelPriceBook())) {
        if (choice.offered) {
            selection.offered.append(choice.model_id);
        } else if (vendor.excludesModel(choice.model_id)) {
            selection.excluded.append(choice.model_id);
        } else {
            selection.without_tools.append(choice.model_id);
        }
    }
    return selection;
}

QString modelListCachePath(const QString& vendor_id) {
    return QDir(sak::app_paths::configDirectory())
        .filePath(QStringLiteral("ai_models_%1.json").arg(vendor_id));
}

std::expected<void, QString> saveModelListCache(const QString& path, const CachedModelList& list) {
    if (list.models.size() > kModelListMaxModels || !std::ranges::all_of(list.models, isModelId)) {
        return std::unexpected(
            QStringLiteral("The model list holds an entry that is not a model id"));
    }
    QJsonArray entries;
    for (const QJsonObject& entry : list.entries) {
        entries.append(entry);
    }
    QJsonObject refused;
    for (auto it = list.refused.constBegin(); it != list.refused.constEnd(); ++it) {
        refused.insert(it.key(), it.value());
    }
    const QJsonObject root{
        {QStringLiteral("format_version"), kCacheFormatVersion},
        {QStringLiteral("vendor"), list.vendor_id},
        {
            QStringLiteral("fetched_at"),
            list.fetched_at.toUTC().toString(Qt::ISODate),
        },
        {QStringLiteral("models"), QJsonArray::fromStringList(list.models)},
        {QStringLiteral("entries"), entries},
        {QStringLiteral("refused"), refused},
    };
    const auto folder = sak::app_paths::holdFolder(QFileInfo(path).absolutePath(), true);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return sak::app_paths::saveFile(path, QJsonDocument(root).toJson(QJsonDocument::Indented));
}

std::expected<std::optional<CachedModelList>, QString> loadModelListCache(
    const QString& path, const QString& vendor_id) {
    if (!QFileInfo::exists(path)) {
        return std::optional<CachedModelList>{};
    }
    const std::expected<QByteArray, QString> bytes = readBounded(path);
    std::expected<CachedModelList, QString> list =
        bytes ? parseCache(*bytes, vendor_id)
              : std::expected<CachedModelList, QString>(std::unexpected(bytes.error()));
    if (!list) {
        return std::unexpected(
            QStringLiteral("The cached model list %1 was not used: %2").arg(path, list.error()));
    }
    return std::optional<CachedModelList>(std::move(*list));
}

}  // namespace sak::ai
