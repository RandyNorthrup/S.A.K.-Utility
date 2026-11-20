// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_capability.h
/// @brief What one model can do, each fact with where it came from.
///
/// A capability fact is yes, no or unknown, and a known fact carries its source. Sources rank
/// catalogue < preset < models-list < fixture < user (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.1,
/// 4.5; a port of prior research's capability record, MIT, same owner): a layer replaces a fact
/// only from a source that ranks at least as high, and a layer that does not know a fact never
/// erases one. A price never proves a feature, and a model whose tool calling is not known to be
/// "yes" cannot run S.A.K.'s tool turns.
///
/// The preset facts are data in resources/ai/model_vendors.json: a vendor row's
/// "hosted_web_search", its quirks' strict-tool support, and its "model_facts" rules (first
/// matching rule that names a fact gives it), which hold the context windows the AI Assistant
/// panel carried as a hard-coded prefix table until 2026-11-18. A rule matches by exact model id
/// ("equals", for facts a vendor documents per model: Z.ai's GLM-5.2) or by prefix and substring.

#include "sak/ai/ai_model_vendor.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <optional>

namespace sak::ai {

enum class CapabilityState : std::uint8_t {
    Unknown,
    Yes,
    No,
};

/// Where a fact came from, in rising rank.
enum class CapabilitySource : std::uint8_t {
    None,        ///< nothing is known
    Catalogue,   ///< a vendored third-party catalogue (models.dev, P3)
    Preset,      ///< vendor documentation carried in model_vendors.json
    ModelsList,  ///< the vendor's own live model list
    Fixture,     ///< a recorded wire capture
    User,        ///< the technician's own setting
};

struct CapabilityFlag {
    CapabilityState state{CapabilityState::Unknown};
    CapabilitySource source{CapabilitySource::None};
};

struct CapabilityCount {
    std::optional<qint64> value;
    CapabilitySource source{CapabilitySource::None};
};

struct CapabilityList {
    std::optional<QStringList> value;
    CapabilitySource source{CapabilitySource::None};
};

struct CapabilityText {
    std::optional<QString> value;
    CapabilitySource source{CapabilitySource::None};
};

struct ModelCapabilityRecord {
    QString vendor_id;
    QString model_id;
    CapabilityCount context_window;
    CapabilityCount max_output_tokens;
    CapabilityFlag tool_calling;
    CapabilityFlag strict_tools;
    CapabilityList effort_levels;
    /// Whether the model's thinking can be switched off (a vendor whose quirks name a thinking-off
    /// switch sends it only where this is "yes", and refuses "none" where it is not).
    CapabilityFlag thinking_off;
    /// How the model's thinking is switched off where it is not the family's own form: Anthropic's
    /// Sonnet 5.x, whose thinking is adaptive, take thinking {type: "between_tools"} and refuse
    /// {type: "disabled"} (the live run of 2026-11-19). Empty: the wire's own rule.
    CapabilityText thinking_off_form;
    CapabilityFlag image_input;
    CapabilityFlag pdf_input;
    CapabilityFlag hosted_web_search;

    /// Lay @p layer over this record, fact by fact, by source rank (see the file comment).
    void overlay(const ModelCapabilityRecord& layer);

    /// The known facts among tool calling, effort levels, window, output limit, image and PDF
    /// input, in the shape of a row's fact layers ("catalogue_facts", "list_facts",
    /// "user_facts"), whatever their source.
    [[nodiscard]] QJsonObject factsJson() const;

    /// True only when tool calling is known to be "yes": an unknown model is refused tool turns.
    [[nodiscard]] bool canRunToolTurns() const noexcept {
        return tool_calling.state == CapabilityState::Yes;
    }

    /// The facts @p vendor's catalogue row gives @p model_id: its "catalogue_facts" for exactly
    /// that id (source Catalogue: the vendored models.dev snapshot), then its preset rules (source
    /// Preset), which replace a catalogue fact they name, then, where a request's row carries them
    /// (ModelPriceBook::withKnownFacts), its "list_facts" (source ModelsList: the vendor's own
    /// list) and "user_facts" (source User: the technician's). A blank model id gets the
    /// vendor-level facts only.
    [[nodiscard]] static ModelCapabilityRecord fromVendorRow(const ModelVendorPreset& vendor,
                                                             const QString& model_id);
    /// The facts one entry of @p vendor's models list gives (source ModelsList): the model id
    /// ("id", else "name" without Gemini's "models/"), the context window and the output limit
    /// from the fields the vendor row names (models.window_field, models.max_output_field) when
    /// the entry holds a positive number there, and what its "capabilities" say: Anthropic's
    /// image and PDF input and effort levels, Ollama's "tools".
    [[nodiscard]] static ModelCapabilityRecord fromModelsListEntry(const ModelVendorPreset& vendor,
                                                                   const QJsonObject& entry);
    /// fromVendorRow over the built-in catalogue. With no catalogue, or no such vendor, every fact
    /// is unknown.
    [[nodiscard]] static ModelCapabilityRecord forModel(const QString& vendor_id,
                                                        const QString& model_id);
};

}  // namespace sak::ai
