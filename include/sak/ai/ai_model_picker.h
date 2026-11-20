// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_picker.h
/// @brief What the AI Assistant's provider picker and model list show, as data.
///
/// docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 5 ("Provider" list above Model, the Model list, the
/// accounts dialog's status line) and 4.5 (D1). The widgets are the panel's; everything they show
/// and every rule behind it is here, so it is tested without a window:
///
///  - the vendors, those S.A.K. can offer (a recorded fixture of the wire, a wire S.A.K. speaks)
///    first, set up before not set up, each with its set-up state in the words the dialog uses;
///  - each vendor's models (its live list joined with every fact source, filtered to models that
///    call tools: D1), every model left out or greyed with the reason, a vendor's own refusal of
///    a model shown as the vendor wrote it, and the context window and price for the tooltip;
///  - whether the vendor has hosted web search (a request asks for it only where it does: every
///    vendor without it refuses the tool);
///  - the technician's confirmation that a local model calls tools, and the context a local
///    server runs it with (capability source User, kept in data/config).

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_list.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_user_facts.h"
#include "sak/ai/ai_model_vendor.h"

#include <QString>
#include <QVector>

#include <expected>

namespace sak::ai {

struct ModelVendorChoice {
    QString vendor_id;
    QString label;
    /// S.A.K. can offer it: a recorded fixture of its wire exists and S.A.K. speaks that wire.
    bool offered{false};
    bool set_up{false};
    /// "Not set up", "API key saved (vault)", "API key saved (session)", "Local server at
    /// http://127.0.0.1:11434".
    QString state;
    /// Why a vendor that is not offered is not (its row's fixture note, or the missing wire).
    QString not_offered_reason;
};

/// The picker's vendors: offered and set up, then offered and not set up, then those not offered;
/// each group in catalogue order.
[[nodiscard]] QVector<ModelVendorChoice> modelVendorChoices(const ModelVendorRegistry& vendors,
                                                            const ModelCredentialStore& store);

/// True when @p vendor's @p model_id has hosted web search (the record's fact is "yes").
[[nodiscard]] bool vendorHasHostedWebSearch(const ModelVendorPreset& vendor,
                                            const QString& model_id);

struct ModelChoice {
    QString model_id;
    /// Offered for S.A.K.'s tool turns; a model that is not is listed greyed with its reason.
    bool offered{false};
    /// Why it is greyed: the vendor row's exclusion, the vendor's own refusal, "does not call
    /// tools", "tool calling not confirmed". Empty when it is offered.
    QString reason;
    ModelCapabilityRecord record;
    ModelPriceQuote price;

    /// "Context 400,000 tokens; $0.05 in / $0.40 out per 1M tokens" (the window and the price,
    /// each when known), then the reason when greyed.
    [[nodiscard]] QString tooltip() const;
};

/// D1 with the reasons: every model of @p model_ids (blank and repeated ids dropped, in the list's
/// order), joined with @p vendor's row, the vendor's own list and the technician's facts
/// (@p book), priced by @p book, the vendor's refusals greyed with its words.
[[nodiscard]] QVector<ModelChoice> modelChoices(const ModelVendorPreset& vendor,
                                                const QStringList& model_ids,
                                                const ModelPriceBook& book);

/// The technician confirms that a local model calls tools (or that it does not): saved as a User
/// fact in the file at @p path (data/config/ai_model_user_facts.json) and laid into @p book.
/// Refused for a vendor that is not a local or custom server (a hosted vendor's facts come from
/// its list, its documentation and the catalogue).
[[nodiscard]] std::expected<void, QString> confirmLocalModelToolCalling(
    ModelPriceBook* book,
    const QString& path,
    const ModelVendorPreset& vendor,
    const QString& model_id,
    bool calls_tools);

/// The context a local server runs @p model_id with (Ollama's num_ctx), as a User fact; the same
/// refusal for a hosted vendor, and for a context that is not a positive token count.
[[nodiscard]] std::expected<void, QString> setLocalModelContextWindow(
    ModelPriceBook* book,
    const QString& path,
    const ModelVendorPreset& vendor,
    const QString& model_id,
    qint64 context_tokens);

}  // namespace sak::ai
