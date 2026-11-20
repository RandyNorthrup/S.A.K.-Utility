// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_model_capability.h"

#include <QJsonArray>
#include <QJsonValue>
#include <QLatin1StringView>

#include <algorithm>

namespace sak::ai {

namespace {

/// A layer's fact replaces the current one when the layer knows it and ranks at least as high.
[[nodiscard]] bool replaces(CapabilitySource layer, CapabilitySource current) {
    return layer != CapabilitySource::None && layer >= current;
}

void overlayFlag(CapabilityFlag* target, const CapabilityFlag& layer) {
    if (layer.state != CapabilityState::Unknown && replaces(layer.source, target->source)) {
        *target = layer;
    }
}

void overlayCount(CapabilityCount* target, const CapabilityCount& layer) {
    if (layer.value.has_value() && replaces(layer.source, target->source)) {
        *target = layer;
    }
}

void overlayList(CapabilityList* target, const CapabilityList& layer) {
    if (layer.value.has_value() && replaces(layer.source, target->source)) {
        *target = layer;
    }
}

void overlayText(CapabilityText* target, const CapabilityText& layer) {
    if (layer.value.has_value() && replaces(layer.source, target->source)) {
        *target = layer;
    }
}

/// A non-empty string fact; unknown otherwise.
[[nodiscard]] CapabilityText textFrom(const QJsonValue& value, CapabilitySource source) {
    const QString text = value.toString().trimmed();
    if (!value.isString() || text.isEmpty()) {
        return {};
    }
    return {.value = text, .source = source};
}

QStringList lowerStrings(const QJsonValue& value) {
    QStringList out;
    for (const QJsonValue item : value.toArray()) {
        out.append(item.toString().toLower());
    }
    return out;
}

/// A "model_facts" rule: every equals id and every starts_with prefix is an alternative, every
/// contains_all needle is required, and no starts_with_excluded prefix may match. An empty list
/// does not constrain.
[[nodiscard]] bool ruleMatches(const QJsonObject& rule, const QString& model) {
    const QStringList exact = lowerStrings(rule.value(QStringLiteral("equals")));
    if (!exact.isEmpty() && !exact.contains(model)) {
        return false;
    }
    const QStringList starts = lowerStrings(rule.value(QStringLiteral("starts_with")));
    const QStringList needles = lowerStrings(rule.value(QStringLiteral("contains_all")));
    const QStringList excluded = lowerStrings(rule.value(QStringLiteral("starts_with_excluded")));
    const auto starts_with = [&model](const QString& prefix) {
        return model.startsWith(prefix);
    };
    const bool starts_ok = starts.isEmpty() || std::ranges::any_of(starts, starts_with);
    const bool contains_ok = std::ranges::all_of(needles, [&model](const QString& needle) {
        return model.contains(needle);
    });
    return starts_ok && contains_ok && !std::ranges::any_of(excluded, starts_with);
}

/// The first rule that matches @p model and names @p field.
[[nodiscard]] QJsonValue ruleFact(const QJsonArray& rules,
                                  const QString& model,
                                  const QString& field) {
    for (const QJsonValue value : rules) {
        const QJsonObject rule = value.toObject();
        if (rule.contains(field) && ruleMatches(rule, model)) {
            return rule.value(field);
        }
    }
    return {};
}

[[nodiscard]] CapabilityFlag flagFrom(const QJsonValue& value, CapabilitySource source) {
    if (!value.isBool()) {
        return {};
    }
    return {.state = value.toBool() ? CapabilityState::Yes : CapabilityState::No, .source = source};
}

/// The reasoning efforts a model takes, from a JSON array of names; unknown when there is none.
[[nodiscard]] CapabilityList effortLevels(const QJsonValue& value, CapabilitySource source) {
    if (!value.isArray() || value.toArray().isEmpty()) {
        return {};
    }
    QStringList levels;
    for (const QJsonValue level : value.toArray()) {
        levels.append(level.toString().trimmed().toLower());
    }
    return {.value = levels, .source = source};
}

[[nodiscard]] CapabilityFlag presetFlag(const QJsonValue& value) {
    return flagFrom(value, CapabilitySource::Preset);
}

[[nodiscard]] CapabilityCount positiveCount(const QJsonValue& value, CapabilitySource source) {
    if (!value.isDouble() || value.toInteger() <= 0) {
        return {};
    }
    return {.value = value.toInteger(), .source = source};
}

/// The vendored catalogue's facts for exactly @p model (the row's "catalogue_facts", keyed by
/// model id; for the built-in catalogue, the models.dev snapshot's, ai_models_dev_catalogue.h):
/// the lowest-ranked layer, which any preset fact replaces.
void applyCatalogueFacts(ModelCapabilityRecord* record,
                         const QJsonObject& facts,
                         const QString& model) {
    const QJsonObject fact = facts.value(model).toObject();
    constexpr CapabilitySource kSource = CapabilitySource::Catalogue;
    record->tool_calling = flagFrom(fact.value(QStringLiteral("tool_calling")), kSource);
    record->effort_levels = effortLevels(fact.value(QStringLiteral("effort_levels")), kSource);
    record->thinking_off = flagFrom(fact.value(QStringLiteral("thinking_off")), kSource);
    record->context_window = positiveCount(fact.value(QStringLiteral("context_window")), kSource);
    record->max_output_tokens = positiveCount(fact.value(QStringLiteral("max_output_tokens")),
                                              kSource);
    record->image_input = flagFrom(fact.value(QStringLiteral("image_input")), kSource);
    record->pdf_input = flagFrom(fact.value(QStringLiteral("pdf_input")), kSource);
}

/// The model id a models-list entry names: its "id" (most vendors), else its "name" (Ollama), with
/// Gemini's "models/" prefix taken off.
[[nodiscard]] QString entryModelId(const QJsonObject& entry) {
    QString id = entry.value(QStringLiteral("id")).toString().trimmed();
    if (!id.isEmpty()) {
        return id;
    }
    const QString name = entry.value(QStringLiteral("name")).toString().trimmed();
    const QLatin1StringView gemini_prefix("models/");
    return name.startsWith(gemini_prefix) ? name.sliced(gemini_prefix.size()) : name;
}

/// Anthropic's {"supported": true|false} flag; no fact when the entry says nothing.
[[nodiscard]] CapabilityFlag supportedFlag(const QJsonValue& value) {
    return flagFrom(value.toObject().value(QStringLiteral("supported")),
                    CapabilitySource::ModelsList);
}

/// Anthropic's effort object ({"supported": true, "low": {"supported": true}, ...}): the levels it
/// marks supported, none when effort is not supported, no fact when the entry says nothing.
[[nodiscard]] CapabilityList supportedEfforts(const QJsonValue& value) {
    const QJsonObject effort = value.toObject();
    if (!effort.value(QStringLiteral("supported")).isBool()) {
        return {};
    }
    QStringList levels;
    for (auto it = effort.constBegin(); it != effort.constEnd(); ++it) {
        if (it.value().toObject().value(QStringLiteral("supported")).toBool()) {
            levels.append(it.key().toLower());
        }
    }
    if (!effort.value(QStringLiteral("supported")).toBool()) {
        levels.clear();
    }
    return {.value = levels, .source = CapabilitySource::ModelsList};
}

/// What an entry's "capabilities" say: Ollama's words (["completion", "tools", ...]: tool calling
/// is "tools" being there) or Anthropic's flags (image and PDF input, effort levels).
void applyListedCapabilities(ModelCapabilityRecord* record, const QJsonValue& capabilities) {
    if (capabilities.isArray()) {
        const bool tools = capabilities.toArray().contains(QJsonValue(QStringLiteral("tools")));
        record->tool_calling = {
            .state = tools ? CapabilityState::Yes : CapabilityState::No,
            .source = CapabilitySource::ModelsList,
        };
        return;
    }
    const QJsonObject flags = capabilities.toObject();
    record->image_input = supportedFlag(flags.value(QStringLiteral("image_input")));
    record->pdf_input = supportedFlag(flags.value(QStringLiteral("pdf_input")));
    record->effort_levels = supportedEfforts(flags.value(QStringLiteral("effort")));
}

/// A layer of facts for exactly @p model, in the catalogue facts' shape, laid over @p record from
/// @p source: the row's "list_facts" (the vendor's live models list) and "user_facts" (the
/// technician's own), which ModelPriceBook::withKnownFacts puts there for a request.
void applyFactLayer(ModelCapabilityRecord* record,
                    const QJsonObject& facts,
                    const QString& model,
                    CapabilitySource source) {
    const QJsonObject fact = facts.value(model).toObject();
    if (fact.isEmpty()) {
        return;
    }
    overlayFlag(&record->tool_calling,
                flagFrom(fact.value(QStringLiteral("tool_calling")), source));
    overlayList(&record->effort_levels,
                effortLevels(fact.value(QStringLiteral("effort_levels")), source));
    overlayCount(&record->context_window,
                 positiveCount(fact.value(QStringLiteral("context_window")), source));
    overlayCount(&record->max_output_tokens,
                 positiveCount(fact.value(QStringLiteral("max_output_tokens")), source));
    overlayFlag(&record->image_input, flagFrom(fact.value(QStringLiteral("image_input")), source));
    overlayFlag(&record->pdf_input, flagFrom(fact.value(QStringLiteral("pdf_input")), source));
}

void applyModelRules(ModelCapabilityRecord* record, const QJsonArray& rules, const QString& model) {
    overlayCount(&record->context_window,
                 positiveCount(ruleFact(rules, model, QStringLiteral("context_window")),
                               CapabilitySource::Preset));
    overlayCount(&record->max_output_tokens,
                 positiveCount(ruleFact(rules, model, QStringLiteral("max_output_tokens")),
                               CapabilitySource::Preset));
    overlayFlag(&record->tool_calling,
                presetFlag(ruleFact(rules, model, QStringLiteral("tool_calling"))));
    overlayFlag(&record->image_input,
                presetFlag(ruleFact(rules, model, QStringLiteral("image_input"))));
    overlayFlag(&record->pdf_input,
                presetFlag(ruleFact(rules, model, QStringLiteral("pdf_input"))));
    overlayList(&record->effort_levels,
                effortLevels(ruleFact(rules, model, QStringLiteral("effort_levels")),
                             CapabilitySource::Preset));
    overlayFlag(&record->thinking_off,
                presetFlag(ruleFact(rules, model, QStringLiteral("thinking_off"))));
    overlayText(&record->thinking_off_form,
                textFrom(ruleFact(rules, model, QStringLiteral("thinking_off_form")),
                         CapabilitySource::Preset));
}

}  // namespace

void ModelCapabilityRecord::overlay(const ModelCapabilityRecord& layer) {
    overlayCount(&context_window, layer.context_window);
    overlayCount(&max_output_tokens, layer.max_output_tokens);
    overlayFlag(&tool_calling, layer.tool_calling);
    overlayFlag(&strict_tools, layer.strict_tools);
    overlayList(&effort_levels, layer.effort_levels);
    overlayFlag(&thinking_off, layer.thinking_off);
    overlayText(&thinking_off_form, layer.thinking_off_form);
    overlayFlag(&image_input, layer.image_input);
    overlayFlag(&pdf_input, layer.pdf_input);
    overlayFlag(&hosted_web_search, layer.hosted_web_search);
}

ModelCapabilityRecord ModelCapabilityRecord::fromVendorRow(const ModelVendorPreset& vendor,
                                                           const QString& model_id) {
    ModelCapabilityRecord record;
    record.vendor_id = vendor.id;
    record.model_id = model_id.trimmed();
    record.strict_tools = {
        .state = vendor.quirks.supports_strict_tools ? CapabilityState::Yes : CapabilityState::No,
        .source = CapabilitySource::Preset,
    };
    record.hosted_web_search = presetFlag(vendor.row.value(QStringLiteral("hosted_web_search")));
    const QString model = record.model_id.toLower();
    if (!model.isEmpty()) {
        applyCatalogueFacts(&record,
                            vendor.row.value(QStringLiteral("catalogue_facts")).toObject(),
                            model);
        applyModelRules(&record, vendor.row.value(QStringLiteral("model_facts")).toArray(), model);
        applyFactLayer(&record,
                       vendor.row.value(QStringLiteral("list_facts")).toObject(),
                       model,
                       CapabilitySource::ModelsList);
        applyFactLayer(&record,
                       vendor.row.value(QStringLiteral("user_facts")).toObject(),
                       model,
                       CapabilitySource::User);
    }
    return record;
}

QJsonObject ModelCapabilityRecord::factsJson() const {
    QJsonObject facts;
    if (tool_calling.state != CapabilityState::Unknown) {
        facts.insert(QStringLiteral("tool_calling"), tool_calling.state == CapabilityState::Yes);
    }
    if (effort_levels.value.has_value()) {
        facts.insert(QStringLiteral("effort_levels"),
                     QJsonArray::fromStringList(*effort_levels.value));
    }
    if (context_window.value.has_value()) {
        facts.insert(QStringLiteral("context_window"), *context_window.value);
    }
    if (max_output_tokens.value.has_value()) {
        facts.insert(QStringLiteral("max_output_tokens"), *max_output_tokens.value);
    }
    if (image_input.state != CapabilityState::Unknown) {
        facts.insert(QStringLiteral("image_input"), image_input.state == CapabilityState::Yes);
    }
    if (pdf_input.state != CapabilityState::Unknown) {
        facts.insert(QStringLiteral("pdf_input"), pdf_input.state == CapabilityState::Yes);
    }
    return facts;
}

ModelCapabilityRecord ModelCapabilityRecord::fromModelsListEntry(const ModelVendorPreset& vendor,
                                                                 const QJsonObject& entry) {
    ModelCapabilityRecord record;
    record.vendor_id = vendor.id;
    record.model_id = entryModelId(entry);
    if (!vendor.window_field.isEmpty()) {
        record.context_window = positiveCount(entry.value(vendor.window_field),
                                              CapabilitySource::ModelsList);
    }
    const QString output_field = vendor.row.value(QStringLiteral("models"))
                                     .toObject()
                                     .value(QStringLiteral("max_output_field"))
                                     .toString();
    if (!output_field.isEmpty()) {
        record.max_output_tokens = positiveCount(entry.value(output_field),
                                                 CapabilitySource::ModelsList);
    }
    applyListedCapabilities(&record, entry.value(QStringLiteral("capabilities")));
    return record;
}

ModelCapabilityRecord ModelCapabilityRecord::forModel(const QString& vendor_id,
                                                      const QString& model_id) {
    const auto& registry = ModelVendorRegistry::builtin();
    const ModelVendorPreset* vendor = registry ? registry->vendor(vendor_id) : nullptr;
    if (vendor == nullptr) {
        ModelCapabilityRecord unknown;
        unknown.vendor_id = vendor_id;
        unknown.model_id = model_id.trimmed();
        return unknown;
    }
    return fromVendorRow(*vendor, model_id);
}

}  // namespace sak::ai
