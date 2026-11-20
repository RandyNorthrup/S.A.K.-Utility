// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_selection.h"
#include "sak/ai_chat/ai_webview_protocol.h"

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>

/// @file ai_chat_picker_catalog.h
/// @brief The chat page's provider and model picker (selectionCatalog), from L4c's ModelSelection,
/// and the page's pick applied back to it (D-C20: a turn takes the choice with takeForTurn, so a
/// pick applies from the next turn).
///
/// What the catalog offers is what ModelSelection knows: its set-up providers (the "Accounts..."
/// entry is the page's own Add provider, which asks for the accounts) and every one's offered
/// models (ModelSelection::modelsOf; a greyed model cannot be chosen, so it is not offered), each
/// with the effort levels and thinking switch it has (ModelSelection::stepsFor), so a provider
/// and its model are picked in one go. Only when all of them would pass the catalog's model count
/// does it list the chosen provider's models alone, and it says why. Vendor ids are the catalog's
/// provider ids unchanged.
///
/// Nothing is trimmed or guessed. Each provider and model is checked alone by the protocol's own
/// check (aiCheckHostMessage of a catalog holding just it), so the schema's limits live only
/// there; one that does not fit is left out, with its plain reason in left_out, and so is an
/// effort word the schema does not know and anything past the catalog's counts.
///
/// A provider is marked local (isLocal) from its vendor descriptor: a Loopback origin (a server on
/// this PC), or a Custom one whose technician-set address is on this PC (localhost, 127.0.0.0/8,
/// ::1); never from a list of names.

namespace sak::ai {

/// What the catalog is made from (ModelSelection's state; a test gives its own).
struct AiChatPickerSource {
    QVector<ModelProviderEntry> providers;
    /// Each set-up provider's models, by vendor id (ModelSelection::modelsOf).
    QHash<QString, QVector<ModelChoice>> models_by_vendor;
    ModelSelectionValue pending;
    /// The providers that are servers on this PC (aiChatVendorIsLocal).
    QSet<QString> local_vendor_ids;
};

/// The catalog, and what was left out of it with why.
struct AiChatPickerCatalog {
    AiChatSelectionCatalog catalog;
    QStringList left_out;
};

/// True for a host on this PC: "localhost" by name, or a loopback address (127.0.0.0/8, ::1).
[[nodiscard]] bool aiChatHostIsLocal(const QString& host);

/// True when @p vendor is a server on this PC: its descriptor's Loopback origin, or a Custom
/// origin whose technician-set address (@p server_url, the endpoint setting's url) is local.
[[nodiscard]] bool aiChatVendorIsLocal(const ModelVendorPreset& vendor, const QString& server_url);

/// @p selection's state as a picker source. @p vendors is the registry @p selection was made
/// with; @p endpoints holds the technician's server addresses (null: a Custom server is never
/// counted local).
[[nodiscard]] AiChatPickerSource aiChatPickerSourceOf(const ModelSelection& selection,
                                                      const ModelVendorRegistry& vendors,
                                                      const ModelCredentialSource* endpoints);

/// The catalog for @p source (see the file comment). Pure.
[[nodiscard]] AiChatPickerCatalog aiChatPickerCatalogFor(const AiChatPickerSource& source);

/// Applies the page's @p pick to @p selection in one go: the provider first (a new provider
/// resets the model), then that provider's model, effort and thinking, each only where it
/// differs. @p offered is the catalog the page picked from: a provider, or a model of that
/// provider, it does not offer is refused. The first refusal stops and is returned in plain
/// words; what was applied before it holds.
[[nodiscard]] std::expected<void, QString> aiChatApplyPick(ModelSelection& selection,
                                                           const AiChatSelectionCatalog& offered,
                                                           const AiChatSelection& pick);

}  // namespace sak::ai
