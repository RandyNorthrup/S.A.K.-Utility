// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_selection.h"

#include "sak/ai/ai_model_list.h"
#include "sak/app_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>

#include <tuple>
#include <utility>

namespace sak::ai {

namespace {

constexpr int kFormatVersion = 1;
constexpr qint64 kSettingsMaxBytes = 4096;

QString thinkingName(ModelThinking thinking) {
    switch (thinking) {
    case ModelThinking::On:
        return QStringLiteral("on");
    case ModelThinking::Off:
        return QStringLiteral("off");
    case ModelThinking::Unset:
        break;
    }
    return {};
}

ModelThinking thinkingFromName(const QString& name) {
    if (name == QLatin1String("on")) {
        return ModelThinking::On;
    }
    return name == QLatin1String("off") ? ModelThinking::Off : ModelThinking::Unset;
}

// The kept live list, plus the catalog rows the list does not hold, in that order.
QStringList modelIdsFor(const ModelVendorPreset& vendor, const ModelSelection::LiveModelIds& live) {
    QStringList ids = live ? live(vendor) : QStringList{};
    const QJsonObject catalogue = vendor.row.value(QStringLiteral("catalogue_facts")).toObject();
    for (auto it = catalogue.begin(); it != catalogue.end(); ++it) {
        if (!ids.contains(it.key())) {
            ids.append(it.key());
        }
    }
    return ids;
}

QStringList keptLiveIds(const ModelVendorPreset& vendor) {
    const auto kept = loadModelListCache(modelListCachePath(vendor.id), vendor.id);
    return kept && kept->has_value() ? (*kept)->models : QStringList{};
}

std::expected<QJsonObject, QString> readSettings(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("The model choice %1 could not be read: %2")
                                   .arg(path, file.errorString()));
    }
    const QByteArray bytes = file.read(kSettingsMaxBytes + 1);
    QJsonObject root = QJsonDocument::fromJson(bytes).object();
    if (bytes.size() > kSettingsMaxBytes ||
        root.value(QStringLiteral("format_version")).toInt() != kFormatVersion) {
        return std::unexpected(
            QStringLiteral("The model choice %1 was not used: it is not the setting").arg(path));
    }
    return root;
}

}  // namespace

QString modelSelectionSettingsPath() {
    return QDir(sak::app_paths::configDirectory())
        .filePath(QStringLiteral("ai_model_selection.json"));
}

ModelSelection::ModelSelection(const ModelVendorRegistry& vendors,
                               const ModelCredentialStore& store,
                               const ModelPriceBook& book,
                               QString settings_path,
                               LiveModelIds live_ids)
    : m_vendors(&vendors)
    , m_store(&store)
    , m_book(&book)
    , m_settings_path(std::move(settings_path))
    , m_live_ids(live_ids ? std::move(live_ids) : LiveModelIds(keptLiveIds)) {
    restore();
}

QVector<ModelProviderEntry> ModelSelection::providers() const {
    QVector<ModelProviderEntry> entries;
    for (const ModelVendorChoice& choice : modelVendorChoices(*m_vendors, *m_store)) {
        if (choice.offered && choice.set_up) {
            entries.append(ModelProviderEntry{
                .vendor_id = choice.vendor_id,
                .label = choice.label,
                .state = choice.state,
                .opens_accounts = false,
            });
        }
    }
    entries.append(ModelProviderEntry{
        .vendor_id = {},
        .label = QStringLiteral("Accounts..."),
        .state = QStringLiteral("Add or manage a provider"),
        .opens_accounts = true,
    });
    return entries;
}

QVector<ModelChoice> ModelSelection::models() const {
    return modelsOf(m_pending.vendor_id);
}

QVector<ModelChoice> ModelSelection::modelsOf(const QString& vendor_id) const {
    bool listed = false;
    for (const ModelProviderEntry& entry : providers()) {
        listed = listed || (!entry.opens_accounts && entry.vendor_id == vendor_id);
    }
    const ModelVendorPreset* vendor = listed ? m_vendors->vendor(vendor_id) : nullptr;
    if (vendor == nullptr) {
        return {};
    }
    return modelChoices(*vendor, modelIdsFor(*vendor, m_live_ids), *m_book);
}

ModelSelectionSteps ModelSelection::steps() const {
    const auto model = offeredModel(m_pending.model_id);
    return model ? stepsFor(*model) : ModelSelectionSteps{};
}

ModelSelectionSteps ModelSelection::stepsFor(const ModelChoice& model) {
    ModelSelectionSteps steps;
    const auto& levels = model.record.effort_levels.value;
    if (levels.has_value() && !levels->isEmpty()) {
        steps.effort = ModelSelectionStepState::Shown;
        steps.effort_levels = *levels;
    }
    if (model.record.thinking_off.state == CapabilityState::Yes) {
        steps.thinking = ModelSelectionStepState::Shown;
    }
    return steps;
}

std::expected<void, QString> ModelSelection::setProvider(const QString& vendor_id) {
    bool listed = false;
    for (const ModelProviderEntry& entry : providers()) {
        listed = listed || (!entry.opens_accounts && entry.vendor_id == vendor_id);
    }
    if (!listed) {
        return std::unexpected(
            QStringLiteral("%1 is not set up; add it in Accounts first").arg(vendor_id));
    }
    if (vendor_id != m_pending.vendor_id) {
        m_pending = ModelSelectionValue{.vendor_id = vendor_id, .model_id = {}, .effort = {}};
    }
    return save();
}

std::expected<void, QString> ModelSelection::setModel(const QString& model_id) {
    if (!offeredModel(model_id)) {
        return std::unexpected(
            QStringLiteral("%1 is not one of this provider's models S.A.K. can use").arg(model_id));
    }
    m_pending.model_id = model_id;
    keepOnlyWhatTheModelHas();
    return save();
}

std::expected<void, QString> ModelSelection::setEffort(const QString& effort) {
    const ModelSelectionSteps current = steps();
    if (current.effort != ModelSelectionStepState::Shown ||
        !current.effort_levels.contains(effort)) {
        return std::unexpected(
            QStringLiteral("This model has no reasoning effort \"%1\"").arg(effort));
    }
    m_pending.effort = effort;
    return save();
}

std::expected<void, QString> ModelSelection::setThinking(ModelThinking thinking) {
    if (steps().thinking != ModelSelectionStepState::Shown || thinking == ModelThinking::Unset) {
        return std::unexpected(QStringLiteral("This model's thinking cannot be switched"));
    }
    m_pending.thinking = thinking;
    return save();
}

const ModelSelectionValue& ModelSelection::takeForTurn() {
    m_active = m_pending;
    return m_active;
}

std::optional<ModelChoice> ModelSelection::offeredModel(const QString& model_id) const {
    if (model_id.isEmpty()) {
        return std::nullopt;
    }
    for (const ModelChoice& choice : models()) {
        if (choice.offered && choice.model_id == model_id) {
            return choice;
        }
    }
    return std::nullopt;
}

void ModelSelection::keepOnlyWhatTheModelHas() {
    const ModelSelectionSteps current = steps();
    if (current.effort != ModelSelectionStepState::Shown ||
        !current.effort_levels.contains(m_pending.effort)) {
        m_pending.effort.clear();
    }
    if (current.thinking != ModelSelectionStepState::Shown) {
        m_pending.thinking = ModelThinking::Unset;
    }
}

std::expected<void, QString> ModelSelection::save() const {
    if (m_restoring) {
        return {};  // reading the saved choice back never rewrites it
    }
    const QJsonObject root{
        {QStringLiteral("format_version"), kFormatVersion},
        {QStringLiteral("vendor_id"), m_pending.vendor_id},
        {QStringLiteral("model_id"), m_pending.model_id},
        {QStringLiteral("effort"), m_pending.effort},
        {QStringLiteral("thinking"), thinkingName(m_pending.thinking)},
    };
    const auto folder = sak::app_paths::holdFolder(QFileInfo(m_settings_path).absolutePath(), true);
    if (!folder) {
        return std::unexpected(folder.error());
    }
    return sak::app_paths::saveFile(m_settings_path,
                                    QJsonDocument(root).toJson(QJsonDocument::Indented));
}

// The saved choice, each part only as far as the chain still allows it.
void ModelSelection::restore() {
    if (!QFileInfo::exists(m_settings_path)) {
        return;
    }
    m_restoring = true;
    // Whatever part of the saved choice the chain kept is also the first turn's choice.
    const auto done = qScopeGuard([this] {
        m_restoring = false;
        m_active = m_pending;
    });
    const auto root = readSettings(m_settings_path);
    if (!root) {
        m_restore_error = root.error();
        return;
    }
    if (!setProvider(root->value(QStringLiteral("vendor_id")).toString()) ||
        !setModel(root->value(QStringLiteral("model_id")).toString())) {
        return;
    }
    // An effort or thinking setting the restored model does not have stays unset.
    std::ignore = setEffort(root->value(QStringLiteral("effort")).toString());
    std::ignore = setThinking(thinkingFromName(root->value(QStringLiteral("thinking")).toString()));
}

}  // namespace sak::ai
