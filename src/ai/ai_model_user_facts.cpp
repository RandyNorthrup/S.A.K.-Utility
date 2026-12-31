// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_user_facts.h"

#include "sak/app_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace sak::ai {

namespace {

constexpr int kFormatVersion = 1;
constexpr qsizetype kIdMaxChars = 256;


QString keyFor(const QString& vendor_id, const QString& model_id) {
    return vendor_id.trimmed() + QLatin1Char('\n') + model_id.trimmed().toLower();
}

bool isId(const QString& id) {
    return !id.isEmpty() && id.size() <= kIdMaxChars && !id.contains(QLatin1Char('\n'));
}

QJsonObject priceToJson(const ModelPriceCard& price) {
    QJsonObject out{
        {QStringLiteral("input"), formatUsdPerMillion(price.input)},
        {QStringLiteral("output"), formatUsdPerMillion(price.output)},
    };
    if (price.cached_input.has_value()) {
        out.insert(QStringLiteral("cached_input"), formatUsdPerMillion(*price.cached_input));
    }
    if (price.cache_write.has_value()) {
        out.insert(QStringLiteral("cache_write"), formatUsdPerMillion(*price.cache_write));
    }
    return out;
}

std::expected<std::optional<qint64>, QString> optionalRate(const QJsonObject& price,
                                                           const QString& field) {
    if (!price.contains(field)) {
        return std::optional<qint64>{};
    }
    const std::expected<qint64, QString> rate = parseUsdPerMillion(price.value(field).toString());
    if (!rate) {
        return std::unexpected(rate.error());
    }
    return std::optional<qint64>(*rate);
}

std::expected<ModelPriceCard, QString> priceFromJson(const QJsonObject& price) {
    const auto input = parseUsdPerMillion(price.value(QStringLiteral("input")).toString());
    const auto output = parseUsdPerMillion(price.value(QStringLiteral("output")).toString());
    const auto cached = optionalRate(price, QStringLiteral("cached_input"));
    const auto write = optionalRate(price, QStringLiteral("cache_write"));
    if (!input || !output || !cached || !write) {
        return std::unexpected(QStringLiteral("a price that is not a price"));
    }
    return ModelPriceCard{
        .input = *input,
        .cached_input = *cached,
        .cache_write = *write,
        .output = *output,
        .long_cached_input = {},
        .long_cache_write = {},
    };
}

std::expected<ModelUserFacts, QString> factsFromJson(const QJsonObject& entry) {
    ModelUserFacts facts;
    const QJsonValue tools = entry.value(QStringLiteral("tool_calling"));
    if (!tools.isUndefined()) {
        if (!tools.isBool()) {
            return std::unexpected(QStringLiteral("a tool-calling fact that is not yes or no"));
        }
        facts.tool_calling = tools.toBool();
    }
    const QJsonValue window = entry.value(QStringLiteral("context_window"));
    if (!window.isUndefined()) {
        const qint64 tokens = window.toInteger(-1);
        if (!window.isDouble() || tokens <= 0 || tokens > kModelUserMaxContextTokens) {
            return std::unexpected(QStringLiteral("a context window that is not a token count"));
        }
        facts.context_window = tokens;
    }
    if (entry.value(QStringLiteral("price")).isObject()) {
        auto price = priceFromJson(entry.value(QStringLiteral("price")).toObject());
        if (!price) {
            return std::unexpected(price.error());
        }
        facts.price = *price;
    }
    return facts;
}

std::expected<ModelUserFactBook, QString> parseBook(const QByteArray& bytes) {
    const QJsonObject root = QJsonDocument::fromJson(bytes).object();
    if (root.value(QStringLiteral("format_version")).toInt() != kFormatVersion) {
        return std::unexpected(QStringLiteral("it is not a version %1 file").arg(kFormatVersion));
    }
    const QJsonArray models = root.value(QStringLiteral("models")).toArray();
    if (models.size() > kModelUserFactsMaxEntries) {
        return std::unexpected(
            QStringLiteral("it holds more than %1 models").arg(kModelUserFactsMaxEntries));
    }
    ModelUserFactBook book;
    for (const QJsonValue value : models) {
        const QJsonObject entry = value.toObject();
        const QString vendor = entry.value(QStringLiteral("vendor")).toString().trimmed();
        const QString model = entry.value(QStringLiteral("model")).toString().trimmed();
        if (!isId(vendor) || !isId(model)) {
            return std::unexpected(QStringLiteral("an entry names no vendor or model"));
        }
        std::expected<ModelUserFacts, QString> facts = factsFromJson(entry);
        if (!facts) {
            return std::unexpected(
                QStringLiteral("%1 / %2 holds %3").arg(vendor, model, facts.error()));
        }
        book.set(vendor, model, *facts);
    }
    return book;
}

}  // namespace

std::optional<ModelUserFacts> ModelUserFactBook::facts(const QString& vendor_id,
                                                       const QString& model_id) const {
    const auto it = m_facts.constFind(keyFor(vendor_id, model_id));
    if (it == m_facts.constEnd()) {
        return std::nullopt;
    }
    return *it;
}

void ModelUserFactBook::set(const QString& vendor_id,
                            const QString& model_id,
                            const ModelUserFacts& facts) {
    const QString key = keyFor(vendor_id, model_id);
    if (facts.isEmpty()) {
        m_facts.remove(key);
        return;
    }
    m_facts.insert(key, facts);
}

ModelCapabilityRecord ModelUserFactBook::capabilityLayer(const QString& vendor_id,
                                                         const QString& model_id) const {
    ModelCapabilityRecord layer;
    layer.vendor_id = vendor_id.trimmed();
    layer.model_id = model_id.trimmed();
    const std::optional<ModelUserFacts> found = facts(vendor_id, model_id);
    if (!found.has_value()) {
        return layer;
    }
    if (found->tool_calling.has_value()) {
        layer.tool_calling = {
            .state = *found->tool_calling ? CapabilityState::Yes : CapabilityState::No,
            .source = CapabilitySource::User,
        };
    }
    if (found->context_window.has_value()) {
        layer.context_window = {.value = *found->context_window, .source = CapabilitySource::User};
    }
    return layer;
}

QString modelUserFactsPath() {
    return QDir(sak::app_paths::configDirectory())
        .filePath(QStringLiteral("ai_model_user_facts.json"));
}

std::expected<void, QString> saveModelUserFacts(const QString& path,
                                                const ModelUserFactBook& book) {
    if (book.size() > kModelUserFactsMaxEntries) {
        return std::unexpected(QStringLiteral("More than %1 models have the technician's facts")
                                   .arg(kModelUserFactsMaxEntries));
    }
    QJsonArray models;
    for (auto it = book.entries().constBegin(); it != book.entries().constEnd(); ++it) {
        const qsizetype split = it.key().indexOf(QLatin1Char('\n'));
        QJsonObject entry{
            {QStringLiteral("vendor"), it.key().left(split)},
            {QStringLiteral("model"), it.key().mid(split + 1)},
        };
        if (it->tool_calling.has_value()) {
            entry.insert(QStringLiteral("tool_calling"), *it->tool_calling);
        }
        if (it->context_window.has_value()) {
            entry.insert(QStringLiteral("context_window"), *it->context_window);
        }
        if (it->price.has_value()) {
            entry.insert(QStringLiteral("price"), priceToJson(*it->price));
        }
        models.append(entry);
    }
    const QJsonObject root{
        {QStringLiteral("format_version"), kFormatVersion},
        {QStringLiteral("models"), models},
    };
    const auto folder = sak::app_paths::holdFolder(QFileInfo(path).absolutePath(), true);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return sak::app_paths::saveFile(path, QJsonDocument(root).toJson(QJsonDocument::Indented));
}

std::expected<ModelUserFactBook, QString> loadModelUserFacts(const QString& path) {
    if (!QFileInfo::exists(path)) {
        return ModelUserFactBook{};
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(
            QStringLiteral("The technician's model facts %1 could not be read: %2")
                .arg(path, file.errorString()));
    }
    const QByteArray bytes = file.read(kModelUserFactsMaxBytes + 1);
    if (bytes.size() > kModelUserFactsMaxBytes) {
        return std::unexpected(
            QStringLiteral("The technician's model facts %1 were not used: it is larger than %2 "
                           "bytes")
                .arg(path)
                .arg(kModelUserFactsMaxBytes));
    }
    std::expected<ModelUserFactBook, QString> book = parseBook(bytes);
    if (!book) {
        return std::unexpected(QStringLiteral("The technician's model facts %1 were not used: %2")
                                   .arg(path, book.error()));
    }
    return book;
}

}  // namespace sak::ai
