// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_user_facts.h
/// @brief The technician's own facts about a model, kept in data/config.
///
/// Some facts only the technician can give (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 4.1, 4.5): that a
/// local model calls tools (no catalogue knows what was pulled into an Ollama or LM Studio), the
/// context a local server runs it with (Ollama's num_ctx), and a price for a model no vendor list
/// or catalogue prices (a custom server's). They are capability source User, the highest rank, and
/// a user price is the last source before "price unknown". They live in
/// data/config/ai_model_user_facts.json, written through sak::no_follow; nothing in them is secret.

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_cost.h"

#include <QHash>
#include <QString>

#include <expected>
#include <optional>

namespace sak::ai {

/// The largest user-facts file read back, and the most entries it may hold.
inline constexpr qint64 kModelUserFactsMaxBytes = 1024LL * 1024;
inline constexpr qsizetype kModelUserFactsMaxEntries = 4096;
/// The largest context a technician may give: well above any model's (a few million tokens).
inline constexpr qint64 kModelUserMaxContextTokens = 100'000'000;

struct ModelUserFacts {
    /// The technician confirmed the model calls tools (or that it does not).
    std::optional<bool> tool_calling;
    /// The context the technician runs the model with, in tokens.
    std::optional<qint64> context_window;
    /// The price the technician entered.
    std::optional<ModelPriceCard> price;

    [[nodiscard]] bool isEmpty() const noexcept {
        return !tool_calling.has_value() && !context_window.has_value() && !price.has_value();
    }
};

/// Every user fact, by vendor id and model id (model ids compared case-blind, as capability
/// lookups compare them).
class ModelUserFactBook {
public:
    /// The facts for @p vendor_id's @p model_id; empty when there are none.
    [[nodiscard]] std::optional<ModelUserFacts> facts(const QString& vendor_id,
                                                      const QString& model_id) const;
    /// Replaces the facts for one model; empty facts remove it.
    void set(const QString& vendor_id, const QString& model_id, const ModelUserFacts& facts);
    [[nodiscard]] qsizetype size() const noexcept { return m_facts.size(); }

    /// The capability layer (source User) the facts give: tool calling and the context window;
    /// every fact unknown when there are none. Lay it over the record with overlay().
    [[nodiscard]] ModelCapabilityRecord capabilityLayer(const QString& vendor_id,
                                                        const QString& model_id) const;

    [[nodiscard]] const QHash<QString, ModelUserFacts>& entries() const noexcept { return m_facts; }

private:
    QHash<QString, ModelUserFacts> m_facts;  ///< key: vendor id + '\n' + lower-case model id
};

/// data/config/ai_model_user_facts.json.
[[nodiscard]] QString modelUserFactsPath();
/// Writes the whole book to @p path through sak::no_follow (staged, published by a rename in the
/// held folder, never through a link at the name).
[[nodiscard]] std::expected<void, QString> saveModelUserFacts(const QString& path,
                                                              const ModelUserFactBook& book);
/// The book at @p path; an empty book when there is no file. Refuses (never guesses) a file over
/// kModelUserFactsMaxBytes or kModelUserFactsMaxEntries, another format, or an entry that is not a
/// fact (a non-positive context, a price that does not parse).
[[nodiscard]] std::expected<ModelUserFactBook, QString> loadModelUserFacts(const QString& path);

}  // namespace sak::ai
