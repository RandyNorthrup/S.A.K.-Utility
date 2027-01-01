// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_model_list.h
/// @brief Which of a vendor's models the AI Assistant offers, and the last list it fetched.
///
/// Owner decision D1 (docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md 0, 4.5), which retired the GPT-5.6-only
/// rule of 2026-07-30: the vendor's live model list, joined with each model's capability record,
/// filtered to the models that call tools. A model whose tool calling is not known to be "yes" is
/// left out (it cannot run S.A.K.'s tool turns), as is one the vendor row excludes (Meta's
/// Contributor models), and the result says how many were left out and why.
///
/// Lists are fetched only when a credential is loaded into the key box (and, from P3, on Refresh):
/// never on a timer and never while typing (owner ruling 2026-10-24). The last list is kept in
/// data/config/ai_models_<vendor>.json with the time it was fetched, so the next start offers it
/// without asking the vendor again.

#include "sak/ai/ai_model_vendor.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>
#include <optional>

namespace sak::ai {

/// The largest model-list cache read back (a real list is a few KiB).
inline constexpr qint64 kModelListCacheMaxBytes = 1024LL * 1024;
/// The most model ids a list or a cache may hold.
inline constexpr qsizetype kModelListMaxModels = 4096;

struct ModelListSelection {
    /// The models offered, in the list's order.
    QStringList offered;
    /// Left out because their tool calling is not known to be "yes".
    QStringList without_tools;
    /// Left out because the vendor row excludes them, with the row's reason.
    QStringList excluded;
    QString exclude_reason;

    /// One line for the technician: how many are offered, how many left out and why.
    [[nodiscard]] QString summary() const;
};

/// The entries of a models-list body as the vendor sent them: the objects of its "data" array
/// (OpenAI, Anthropic, OpenRouter, the Chat family) or its "models" array (Gemini, Ollama, xAI's
/// language-models). Refuses a body with neither, or with more than kModelListMaxModels entries.
[[nodiscard]] std::expected<QVector<QJsonObject>, QString> modelsListEntries(
    const QByteArray& body);

/// D1: the models of @p model_ids that @p vendor offers for S.A.K.'s tool turns. Blank and
/// repeated ids are dropped.
[[nodiscard]] ModelListSelection selectToolCallingModels(const ModelVendorPreset& vendor,
                                                         const QStringList& model_ids);

struct CachedModelList {
    QString vendor_id;
    QDateTime fetched_at;
    QStringList models;
    /// The list's entries, each cut to the fields S.A.K. reads (modelsListEntryFacts): their
    /// facts and prices reach the picker on the next start without asking the vendor again.
    QVector<QJsonObject> entries;
    /// The vendor's refusals of models its list holds, in its own words, by model id.
    QHash<QString, QString> refused;
};

/// @p entry cut to what S.A.K. reads of it: its id and name, the window and output-limit fields
/// the vendor row names, "capabilities", "pricing" and xAI's price fields. Everything else
/// (descriptions, benchmarks) stays with the vendor.
[[nodiscard]] QJsonObject modelsListEntryFacts(const ModelVendorPreset& vendor,
                                               const QJsonObject& entry);

/// data/config/ai_models_<vendor>.json.
[[nodiscard]] QString modelListCachePath(const QString& vendor_id);
/// Writes @p list to @p path through sak::no_follow (staged and published by a rename in the held
/// folder, never through a link at the name).
[[nodiscard]] std::expected<void, QString> saveModelListCache(const QString& path,
                                                              const CachedModelList& list);
/// The list cached at @p path for @p vendor_id; empty optional when there is none. Refuses (never
/// guesses) a file over kModelListCacheMaxBytes, one for another vendor, or one that is not a
/// list of model ids.
[[nodiscard]] std::expected<std::optional<CachedModelList>, QString> loadModelListCache(
    const QString& path, const QString& vendor_id);

}  // namespace sak::ai
