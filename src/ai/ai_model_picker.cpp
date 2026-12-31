// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_picker.h"

#include "sak/ai/ai_model_client.h"

#include <QLocale>
#include <QSet>

#include <algorithm>
#include <cstdint>
#include <functional>

namespace sak::ai {

namespace {

/// A local server's row offers "none" among its sign-in methods: it is reached without a key.
bool isLocalServer(const ModelVendorPreset& vendor) {
    return vendor.auth_methods.contains(QStringLiteral("none"));
}

bool takesTechnicianFacts(const ModelVendorPreset& vendor) {
    return vendor.origin_kind == ModelOriginKind::Loopback ||
           vendor.origin_kind == ModelOriginKind::Custom;
}

/// The ChatGPT plan's row: signed in when the vault holds its token record (or this session holds
/// its token).
void setPlanSignInState(const ModelVendorPreset& vendor,
                        const ModelCredentialStore& store,
                        ModelVendorChoice* choice) {
    const auto record = store.loadRecord(vendor.id, ModelCredentialKind::OAuth);
    choice->set_up = (record && record->has_value()) || store.source().hasSignInToken(vendor.id);
    choice->state = choice->set_up ? QStringLiteral("Signed in to ChatGPT (plan usage)")
                                   : QStringLiteral("Not set up");
}

ModelVendorChoice choiceFor(const ModelVendorPreset& vendor, const ModelCredentialStore& store) {
    ModelVendorChoice choice{
        .vendor_id = vendor.id,
        .label = vendor.label,
        .state = {},
        .not_offered_reason = {},
    };
    const bool speaks = modelWireFor(vendor.family) != nullptr;
    choice.offered = vendor.fixture && speaks;
    if (!vendor.fixture) {
        choice.not_offered_reason = vendor.row.value(QStringLiteral("fixture_note")).toString();
        if (choice.not_offered_reason.isEmpty()) {
            choice.not_offered_reason =
                QStringLiteral("No recorded capture of %1's wire exists yet").arg(vendor.label);
        }
    } else if (!speaks) {
        choice.not_offered_reason = QStringLiteral("S.A.K. cannot talk to %1 yet (%2 wire)")
                                        .arg(vendor.label, modelWireFamilyName(vendor.family));
    }
    if (isLocalServer(vendor)) {
        const std::expected<QString, QString> origin = store.source().resolvedOrigin(vendor);
        choice.set_up = origin.has_value();
        choice.state = origin ? QStringLiteral("Local server at %1").arg(*origin)
                              : QStringLiteral("Not set up");
        return choice;
    }
    if (isChatGptPlanRoute(vendor)) {
        setPlanSignInState(vendor, store, &choice);
        return choice;
    }
    const ModelCredentialPlace place = store.apiKeyPlace(vendor.id);
    choice.set_up = place != ModelCredentialPlace::None;
    choice.state = choice.set_up
                       ? QStringLiteral("API key saved (%1)").arg(modelCredentialPlaceLabel(place))
                       : QStringLiteral("Not set up");
    return choice;
}

/// The picker's groups, in the order they are shown.
enum class PickerGroup : std::uint8_t {
    OfferedSetUp,
    OfferedNotSetUp,
    NotOffered,
};

PickerGroup pickerGroup(const ModelVendorChoice& choice) {
    if (choice.offered) {
        return choice.set_up ? PickerGroup::OfferedSetUp : PickerGroup::OfferedNotSetUp;
    }
    return PickerGroup::NotOffered;
}

QString reasonFor(const ModelVendorPreset& vendor,
                  const QString& model,
                  const ModelCapabilityRecord& record,
                  const ModelPriceBook& book) {
    if (vendor.excludesModel(model)) {
        return QStringLiteral("Left out: %1").arg(vendor.exclude_reason);
    }
    const QString refused = book.refusal(vendor.id, model);
    if (!refused.isEmpty()) {
        return QStringLiteral("%1 refused it: %2").arg(vendor.label, refused);
    }
    if (record.tool_calling.state == CapabilityState::No) {
        return QStringLiteral("Does not call tools");
    }
    if (record.tool_calling.state == CapabilityState::Unknown) {
        return takesTechnicianFacts(vendor)
                   ? QStringLiteral(
                         "Tool calling not confirmed; confirm it if this model calls "
                         "tools")
                   : QStringLiteral("Tool calling not confirmed");
    }
    return {};
}

std::expected<void, QString> saveLocalFact(ModelPriceBook* book,
                                           const QString& path,
                                           const ModelVendorPreset& vendor,
                                           const QString& model_id,
                                           const std::function<void(ModelUserFacts*)>& change) {
    if (!takesTechnicianFacts(vendor)) {
        return std::unexpected(
            QStringLiteral("%1 is not a local or custom server: its models' facts come from its "
                           "own list, its documentation and the catalog")
                .arg(vendor.label));
    }
    if (model_id.trimmed().isEmpty()) {
        return std::unexpected(QStringLiteral("No model is named"));
    }
    ModelUserFactBook facts = book->userFacts();
    ModelUserFacts entry = facts.facts(vendor.id, model_id).value_or(ModelUserFacts{});
    change(&entry);
    facts.set(vendor.id, model_id, entry);
    if (auto saved = saveModelUserFacts(path, facts); !saved) {
        return saved;
    }
    book->setUserFacts(facts);
    return {};
}

}  // namespace

QVector<ModelVendorChoice> modelVendorChoices(const ModelVendorRegistry& vendors,
                                              const ModelCredentialStore& store) {
    QVector<ModelVendorChoice> choices;
    for (const ModelVendorPreset& vendor : vendors.vendors()) {
        choices.append(choiceFor(vendor, store));
    }
    std::ranges::stable_sort(choices, {}, pickerGroup);
    return choices;
}

bool vendorHasHostedWebSearch(const ModelVendorPreset& vendor, const QString& model_id) {
    return ModelCapabilityRecord::fromVendorRow(vendor, model_id).hosted_web_search.state ==
           CapabilityState::Yes;
}

QString ModelChoice::tooltip() const {
    QStringList parts;
    if (record.context_window.value.has_value()) {
        parts.append(QStringLiteral("Context %1 tokens")
                         .arg(QLocale().toString(*record.context_window.value)));
    }
    parts.append(price.label());
    if (!reason.isEmpty()) {
        parts.append(reason);
    }
    return parts.join(QStringLiteral("; "));
}

QVector<ModelChoice> modelChoices(const ModelVendorPreset& vendor,
                                  const QStringList& model_ids,
                                  const ModelPriceBook& book) {
    const ModelVendorPreset known = book.withKnownFacts(vendor);
    QVector<ModelChoice> choices;
    QSet<QString> seen;
    for (const QString& raw : model_ids) {
        const QString id = raw.trimmed();
        if (id.isEmpty() || seen.contains(id)) {
            continue;
        }
        seen.insert(id);
        ModelChoice choice;
        choice.model_id = id;
        choice.record = ModelCapabilityRecord::fromVendorRow(known, id);
        choice.price = book.quote(vendor, id);
        choice.reason = reasonFor(vendor, id, choice.record, book);
        choice.offered = choice.reason.isEmpty();
        choices.append(choice);
    }
    return choices;
}

std::expected<void, QString> confirmLocalModelToolCalling(ModelPriceBook* book,
                                                          const QString& path,
                                                          const ModelVendorPreset& vendor,
                                                          const QString& model_id,
                                                          bool calls_tools) {
    return saveLocalFact(book, path, vendor, model_id, [calls_tools](ModelUserFacts* entry) {
        entry->tool_calling = calls_tools;
    });
}

std::expected<void, QString> setLocalModelContextWindow(ModelPriceBook* book,
                                                        const QString& path,
                                                        const ModelVendorPreset& vendor,
                                                        const QString& model_id,
                                                        qint64 context_tokens) {
    if (context_tokens <= 0 || context_tokens > kModelUserMaxContextTokens) {
        return std::unexpected(QStringLiteral("A context window is a positive number of tokens"));
    }
    return saveLocalFact(book, path, vendor, model_id, [context_tokens](ModelUserFacts* entry) {
        entry->context_window = context_tokens;
    });
}

}  // namespace sak::ai
