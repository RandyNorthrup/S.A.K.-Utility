// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_chat_picker_catalog.h"

#include "sak/ai/ai_model_transport.h"

#include <QCoreApplication>
#include <QUrl>

#include <algorithm>
#include <optional>
#include <utility>

namespace sak::ai {

namespace {

QString trPicker(const char* text) {
    return QCoreApplication::translate("AiChatPicker", text);
}

/// Why @p catalog does not pass the protocol's check; empty when it does.
QString refusalOf(const AiChatSelectionCatalog& catalog) {
    const auto checked = aiCheckHostMessage(aiSelectionCatalogMessage(catalog));
    return checked ? QString() : checked.error();
}

std::optional<AiChatProviderChoice> providerChoice(const ModelProviderEntry& entry,
                                                   const AiChatPickerSource& source,
                                                   QStringList& left_out) {
    AiChatProviderChoice choice{
        .id = entry.vendor_id,
        .label = entry.label,
        .is_local = source.local_vendor_ids.contains(entry.vendor_id),
    };
    AiChatSelectionCatalog alone;
    alone.providers = {choice};
    if (const QString refusal = refusalOf(alone); !refusal.isEmpty()) {
        left_out << trPicker("Provider %1 is left out of the chat's picker: %2")
                        .arg(entry.vendor_id, refusal);
        return std::nullopt;
    }
    return choice;
}

/// The effort words of @p levels the schema knows, in order; the others are left out.
QStringList knownEfforts(const QStringList& levels,
                         const QString& model_id,
                         QStringList& left_out) {
    const QStringList known = aiChatEffortLevels();
    QStringList efforts;
    for (const QString& level : levels) {
        if (known.contains(level)) {
            efforts << level;
        } else {
            left_out << trPicker(
                            "Effort '%1' of model %2 is left out of the chat's picker: the "
                            "chat has no such effort")
                            .arg(level, model_id);
        }
    }
    return efforts;
}

/// @p model's effort words and thinking switch on its choice (ModelSelection::stepsFor).
void addSteps(AiChatModelChoice& choice, const ModelChoice& model, QStringList& left_out) {
    const ModelSelectionSteps steps = ModelSelection::stepsFor(model);
    if (steps.effort == ModelSelectionStepState::Shown) {
        choice.efforts = knownEfforts(steps.effort_levels, choice.model_id, left_out);
    }
    if (steps.thinking == ModelSelectionStepState::Shown) {
        // The model thinks unless the user switches it off (ModelSelection's switch).
        choice.thinking = AiChatThinkingChoice{
            .kind = AiChatThinkingChoice::Kind::Toggle,
            .is_on_by_default = true,
            .budgets = {},
            .can_turn_off = false,
        };
    }
}

std::optional<AiChatModelChoice> modelChoice(const ModelChoice& model,
                                             const AiChatProviderChoice& provider,
                                             QStringList& left_out) {
    AiChatModelChoice choice;
    choice.provider_id = provider.id;
    choice.model_id = model.model_id;
    choice.label = model.model_id;
    if (const auto window = model.record.context_window.value; window && *window > 0) {
        choice.context_limit = *window;
    }
    addSteps(choice, model, left_out);
    AiChatSelectionCatalog alone;
    alone.providers = {provider};
    alone.models = {choice};
    if (const QString refusal = refusalOf(alone); !refusal.isEmpty()) {
        left_out << trPicker("Model %1 of %2 is left out of the chat's picker: %3")
                        .arg(model.model_id, provider.id, refusal);
        return std::nullopt;
    }
    return choice;
}

void addProviders(AiChatPickerCatalog& out, const AiChatPickerSource& source) {
    for (const ModelProviderEntry& entry : source.providers) {
        if (entry.opens_accounts) {
            continue;  // The page's own Add provider asks for the accounts.
        }
        if (out.catalog.providers.size() >= kAiChatMaxSelectionProviders) {
            out.left_out << trPicker(
                                "Provider %1 is left out of the chat's picker: it offers "
                                "at most %2 providers")
                                .arg(entry.vendor_id)
                                .arg(kAiChatMaxSelectionProviders);
            continue;
        }
        if (auto choice = providerChoice(entry, source, out.left_out)) {
            out.catalog.providers.append(*choice);
        }
    }
}

const AiChatProviderChoice* offeredProvider(const AiChatSelectionCatalog& catalog,
                                            const QString& id) {
    const auto found = std::ranges::find_if(
        catalog.providers, [&id](const AiChatProviderChoice& choice) { return choice.id == id; });
    return found == catalog.providers.cend() ? nullptr : &*found;
}

/// @p provider's offered models that fit, each checked alone.
QList<AiChatModelChoice> fittingModelsOf(const AiChatProviderChoice& provider,
                                         const AiChatPickerSource& source,
                                         QStringList& left_out) {
    QList<AiChatModelChoice> fitting;
    for (const ModelChoice& model : source.models_by_vendor.value(provider.id)) {
        if (!model.offered) {
            continue;  // Greyed: it cannot be chosen (ModelSelection::setModel refuses it).
        }
        if (auto choice = modelChoice(model, provider, left_out)) {
            fitting.append(*choice);
        }
    }
    return fitting;
}

/// The chosen provider's models alone, up to the catalog's count (the fallback).
void addPendingProvidersModels(AiChatPickerCatalog& out, const AiChatPickerSource& source) {
    const AiChatProviderChoice* provider = offeredProvider(out.catalog, source.pending.vendor_id);
    if (provider == nullptr) {
        return;
    }
    for (const AiChatModelChoice& choice : fittingModelsOf(*provider, source, out.left_out)) {
        if (out.catalog.models.size() >= kAiChatMaxSelectionModels) {
            out.left_out << trPicker(
                                "Model %1 is left out of the chat's picker: it offers at "
                                "most %2 models")
                                .arg(choice.model_id)
                                .arg(kAiChatMaxSelectionModels);
            continue;
        }
        out.catalog.models.append(choice);
    }
}

void addModels(AiChatPickerCatalog& out, const AiChatPickerSource& source) {
    QList<AiChatModelChoice> every;
    QStringList every_left_out;
    for (const AiChatProviderChoice& provider : std::as_const(out.catalog.providers)) {
        every += fittingModelsOf(provider, source, every_left_out);
    }
    if (every.size() <= kAiChatMaxSelectionModels) {
        out.catalog.models = std::move(every);
        out.left_out += every_left_out;
        return;
    }
    out.left_out << trPicker(
                        "The chat's picker lists only the chosen provider's models: the "
                        "set-up providers have %1 models, more than the %2 it offers")
                        .arg(every.size())
                        .arg(kAiChatMaxSelectionModels);
    addPendingProvidersModels(out, source);
}

bool offersModel(const AiChatSelectionCatalog& catalog,
                 const QString& provider_id,
                 const QString& model_id) {
    return std::ranges::any_of(catalog.models,
                               [&provider_id, &model_id](const AiChatModelChoice& choice) {
                                   return choice.provider_id == provider_id &&
                                          choice.model_id == model_id;
                               });
}

void setSelection(AiChatPickerCatalog& out, const AiChatPickerSource& source) {
    const ModelSelectionValue& pending = source.pending;
    if (offeredProvider(out.catalog, pending.vendor_id) == nullptr) {
        return;
    }
    out.catalog.selection.provider_id = pending.vendor_id;
    if (!offersModel(out.catalog, pending.vendor_id, pending.model_id)) {
        return;
    }
    out.catalog.selection.model_id = pending.model_id;
    if (!pending.effort.isEmpty() && aiChatEffortLevels().contains(pending.effort)) {
        out.catalog.selection.effort = pending.effort;
    }
    if (pending.thinking != ModelThinking::Unset) {
        out.catalog.selection.thinking_on = pending.thinking == ModelThinking::On;
    }
}

std::expected<void, QString> applyProvider(ModelSelection& selection,
                                           const AiChatSelectionCatalog& offered,
                                           const QString& provider_id) {
    if (offeredProvider(offered, provider_id) == nullptr) {
        return std::unexpected(
            trPicker("The chat's picker does not offer the provider %1.").arg(provider_id));
    }
    if (provider_id == selection.pending().vendor_id) {
        return {};
    }
    return selection.setProvider(provider_id);
}

/// @p model_id of the provider now pending (the pick's own, once applied).
std::expected<void, QString> applyModel(ModelSelection& selection,
                                        const AiChatSelectionCatalog& offered,
                                        const QString& model_id) {
    if (model_id == selection.pending().model_id) {
        return {};
    }
    const QString& provider_id = selection.pending().vendor_id;
    if (!offersModel(offered, provider_id, model_id)) {
        return std::unexpected(trPicker("The chat's picker does not offer the model %1 of %2.")
                                   .arg(model_id, provider_id));
    }
    return selection.setModel(model_id);
}

std::expected<void, QString> applyEffortAndThinking(ModelSelection& selection,
                                                    const AiChatSelection& pick) {
    if (pick.effort && *pick.effort != selection.pending().effort) {
        if (auto applied = selection.setEffort(*pick.effort); !applied) {
            return applied;
        }
    }
    if (pick.thinking_budget) {
        return std::unexpected(trPicker("The chat offers no thinking budgets."));
    }
    if (!pick.thinking_on) {
        return {};
    }
    const ModelThinking wanted = *pick.thinking_on ? ModelThinking::On : ModelThinking::Off;
    if (wanted == selection.pending().thinking) {
        return {};
    }
    return selection.setThinking(wanted);
}

}  // namespace

bool aiChatHostIsLocal(const QString& host) {
    return host.compare(QLatin1String("localhost"), Qt::CaseInsensitive) == 0 ||
           ModelTransport::isLoopbackAddress(host);
}

bool aiChatVendorIsLocal(const ModelVendorPreset& vendor, const QString& server_url) {
    if (vendor.origin_kind == ModelOriginKind::Loopback) {
        return true;
    }
    return vendor.origin_kind == ModelOriginKind::Custom &&
           aiChatHostIsLocal(QUrl(server_url).host());
}

AiChatPickerSource aiChatPickerSourceOf(const ModelSelection& selection,
                                        const ModelVendorRegistry& vendors,
                                        const ModelCredentialSource* endpoints) {
    AiChatPickerSource source{
        .providers = selection.providers(),
        .models_by_vendor = {},
        .pending = selection.pending(),
        .local_vendor_ids = {},
    };
    for (const ModelProviderEntry& entry : std::as_const(source.providers)) {
        if (entry.opens_accounts) {
            continue;
        }
        source.models_by_vendor.insert(entry.vendor_id, selection.modelsOf(entry.vendor_id));
        const ModelVendorPreset* vendor = vendors.vendor(entry.vendor_id);
        const QString url = endpoints != nullptr ? endpoints->endpointSetting(entry.vendor_id).url
                                                 : QString();
        if (vendor != nullptr && aiChatVendorIsLocal(*vendor, url)) {
            source.local_vendor_ids.insert(entry.vendor_id);
        }
    }
    return source;
}

AiChatPickerCatalog aiChatPickerCatalogFor(const AiChatPickerSource& source) {
    AiChatPickerCatalog out;
    addProviders(out, source);
    addModels(out, source);
    setSelection(out, source);
    return out;
}

std::expected<void, QString> aiChatApplyPick(ModelSelection& selection,
                                             const AiChatSelectionCatalog& offered,
                                             const AiChatSelection& pick) {
    if (pick.provider_id) {
        if (auto applied = applyProvider(selection, offered, *pick.provider_id); !applied) {
            return applied;
        }
    }
    if (pick.model_id) {
        if (auto applied = applyModel(selection, offered, *pick.model_id); !applied) {
            return applied;
        }
    }
    return applyEffortAndThinking(selection, pick);
}

}  // namespace sak::ai
