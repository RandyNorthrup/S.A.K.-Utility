// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_selection.h
/// @brief The chat's provider -> model -> reasoning -> thinking choice, headless.
///
/// The owner's picker ruling (2026-11-19): "we will not have a default agent or agents or roles.
/// We should still need to choose the provider, then the model, then the reasoning and thinking
/// if available." A dependent chain that any chat UI draws and nothing else decides:
///  1. Provider: the vendors S.A.K. offers that are set up (an API key saved in the vault or for
///     this session) or need no key (a local server), then one entry that opens Accounts.
///  2. Model: that provider's models, its live list (the kept list, ai_model_list.h) and its
///     catalogue rows, through modelChoices: greyed ones carry their reason, a vendor's refusal
///     in its own words.
///  3. Reasoning effort: shown only when the model's record lists effort levels, with only those.
///  4. Thinking: shown only when the record says the model's thinking can be switched off (on or
///     off). No vendor fact gives a thinking budget yet, so a budget is never shown.
/// A step that does not apply is Hidden, never disabled. Choosing a provider resets the model, and
/// choosing a model keeps the effort and thinking only where the new model has them. Capability
/// data come only from the capability layer (ModelCapabilityRecord through modelChoices). There is
/// no agent, role or persona choice of any kind.
///
/// The choice is saved in the app folder (data/config/ai_model_selection.json) and nowhere else.
/// A change while a turn runs is pending: the chat takes the choice for each turn with
/// takeForTurn(), so a change applies from the next turn, never mid-turn.

#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_picker.h"
#include "sak/ai/ai_model_price.h"
#include "sak/ai/ai_model_vendor.h"

#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

namespace sak::ai {

enum class ModelThinking : std::uint8_t {
    Unset,  ///< not chosen, or the model has no switch
    On,
    Off,
};

/// One full choice.
struct ModelSelectionValue {
    QString vendor_id;
    QString model_id;
    QString effort;
    ModelThinking thinking{ModelThinking::Unset};
    friend bool operator==(const ModelSelectionValue&, const ModelSelectionValue&) = default;
};

/// One provider entry. The last entry of providers() opens the Accounts dialog instead.
struct ModelProviderEntry {
    QString vendor_id;
    QString label;
    /// The set-up state in the Accounts dialog's words ("API key saved (vault)").
    QString state;
    bool opens_accounts{false};
};

enum class ModelSelectionStepState : std::uint8_t {
    Hidden,
    Shown,
};

/// What the effort and thinking steps show for the pending model.
struct ModelSelectionSteps {
    ModelSelectionStepState effort{ModelSelectionStepState::Hidden};
    QStringList effort_levels;
    ModelSelectionStepState thinking{ModelSelectionStepState::Hidden};
};

/// data/config/ai_model_selection.json.
[[nodiscard]] QString modelSelectionSettingsPath();

class ModelSelection {
public:
    /// The ids of @p vendor's models a choice may come from (its kept live list, by default).
    using LiveModelIds = std::function<QStringList(const ModelVendorPreset& vendor)>;

    /// @p vendors, @p store and @p book are not owned and must outlive the selection. The saved
    /// choice at @p settings_path is read back through the chain: a part that no longer applies
    /// (the vendor is no longer set up, the model is greyed, the effort is gone) is dropped.
    ModelSelection(const ModelVendorRegistry& vendors,
                   const ModelCredentialStore& store,
                   const ModelPriceBook& book,
                   QString settings_path = modelSelectionSettingsPath(),
                   LiveModelIds live_ids = {});

    [[nodiscard]] QVector<ModelProviderEntry> providers() const;
    /// The pending provider's models (empty with no provider chosen): modelsOf the pending one.
    [[nodiscard]] QVector<ModelChoice> models() const;
    /// @p vendor_id's models as models() lists them once it is the pending provider, without
    /// choosing it; empty for a provider providers() does not list (not set up, or unknown).
    [[nodiscard]] QVector<ModelChoice> modelsOf(const QString& vendor_id) const;
    /// The effort and thinking steps @p model offers: what steps() shows once it is chosen.
    [[nodiscard]] static ModelSelectionSteps stepsFor(const ModelChoice& model);
    /// The effort and thinking steps for the pending model (both Hidden with no model chosen).
    [[nodiscard]] ModelSelectionSteps steps() const;

    /// Each change is checked against the chain and saved; a refused change changes nothing.
    [[nodiscard]] std::expected<void, QString> setProvider(const QString& vendor_id);
    [[nodiscard]] std::expected<void, QString> setModel(const QString& model_id);
    [[nodiscard]] std::expected<void, QString> setEffort(const QString& effort);
    [[nodiscard]] std::expected<void, QString> setThinking(ModelThinking thinking);

    /// The choice as changed so far.
    [[nodiscard]] const ModelSelectionValue& pending() const noexcept { return m_pending; }
    /// The choice the current turn runs with (the last takeForTurn()).
    [[nodiscard]] const ModelSelectionValue& active() const noexcept { return m_active; }
    /// A turn starts: the pending choice becomes the active one and is returned.
    [[nodiscard]] const ModelSelectionValue& takeForTurn();
    /// Why the saved choice was not read back (a file that is not the setting); empty otherwise.
    [[nodiscard]] const QString& restoreError() const noexcept { return m_restore_error; }

private:
    [[nodiscard]] std::optional<ModelChoice> offeredModel(const QString& model_id) const;
    [[nodiscard]] std::expected<void, QString> save() const;
    void restore();
    void keepOnlyWhatTheModelHas();

    const ModelVendorRegistry* m_vendors{nullptr};
    const ModelCredentialStore* m_store{nullptr};
    const ModelPriceBook* m_book{nullptr};
    QString m_settings_path;
    LiveModelIds m_live_ids;
    ModelSelectionValue m_pending;
    ModelSelectionValue m_active;
    QString m_restore_error;
    bool m_restoring{false};
};

}  // namespace sak::ai
