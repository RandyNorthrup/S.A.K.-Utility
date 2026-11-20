// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_capability.cpp
/// @brief Model capability records: source ranking, and the panel's context windows as data.
///
/// The AI Assistant panel's hard-coded context-window table became catalogue data
/// (resources/ai/model_vendors.json "model_facts"). referenceWindow() below is that table exactly
/// as the panel carried it (src/gui/ai_assistant_panel.cpp modelContextWindowInfo at 18d2d91a),
/// and the record must give the same window and the same documented flag for every prefix the
/// table named, for ids built on each, and for ids it never matched.

#include "sak/ai/ai_model_capability.h"
#include "sak/ai/ai_model_vendor.h"

#include <QJsonObject>
#include <QStringList>
#include <QtTest/QtTest>

#include <algorithm>

using sak::ai::CapabilitySource;
using sak::ai::CapabilityState;
using sak::ai::ModelCapabilityRecord;

namespace {

// ---- the panel's table at 18d2d91a, verbatim but for its names -------------------------------
constexpr qint64 kDefaultContextWindowTokens = 128'000;
constexpr qint64 kGptFiveFrontierContextWindowTokens = 1'050'000;
constexpr qint64 kGptFourOneContextWindowTokens = 1'047'576;
constexpr qint64 kGptFiveContextWindowTokens = 400'000;
constexpr qint64 kReasoningContextWindowTokens = 200'000;
constexpr qint64 kLegacyGptFourContextWindowTokens = 8192;

struct ModelContextWindow {
    qint64 tokens{kDefaultContextWindowTokens};
    bool documented{false};
};

struct ModelContextRule {
    QStringList starts_with;
    QStringList contains_all;
    QStringList starts_with_excluded;
    qint64 tokens{kDefaultContextWindowTokens};
};

bool modelStartsWithAny(const QString& model, const QStringList& prefixes) {
    return std::ranges::any_of(prefixes,
                               [&](const QString& prefix) { return model.startsWith(prefix); });
}

bool modelContainsAll(const QString& model, const QStringList& needles) {
    return std::ranges::all_of(needles,
                               [&](const QString& needle) { return model.contains(needle); });
}

bool modelMatchesRule(const QString& model, const ModelContextRule& rule) {
    const bool starts_ok = rule.starts_with.isEmpty() ||
                           modelStartsWithAny(model, rule.starts_with);
    return starts_ok && modelContainsAll(model, rule.contains_all) &&
           !modelStartsWithAny(model, rule.starts_with_excluded);
}

ModelContextWindow referenceWindow(const QString& model_id) {
    const QString model = model_id.trimmed().toLower();
    if (model.isEmpty()) {
        return {};
    }
    const QVector<ModelContextRule> rules{
        {.starts_with = {QStringLiteral("gpt-5.6"),
                         QStringLiteral("gpt-5.5"),
                         QStringLiteral("gpt-5.4")},
         .contains_all = {},
         .starts_with_excluded = {QStringLiteral("gpt-5.4-mini"), QStringLiteral("gpt-5.4-nano")},
         .tokens = kGptFiveFrontierContextWindowTokens},
        {.starts_with = {},
         .contains_all = {QStringLiteral("gpt-5"), QStringLiteral("chat")},
         .starts_with_excluded = {},
         .tokens = kGptFiveContextWindowTokens},
        {.starts_with = {QStringLiteral("gpt-5")},
         .contains_all = {},
         .starts_with_excluded = {},
         .tokens = kGptFiveContextWindowTokens},
        {.starts_with = {QStringLiteral("gpt-4.1")},
         .contains_all = {},
         .starts_with_excluded = {},
         .tokens = kGptFourOneContextWindowTokens},
        {.starts_with = {QStringLiteral("o3"), QStringLiteral("o4")},
         .contains_all = {},
         .starts_with_excluded = {},
         .tokens = kReasoningContextWindowTokens},
        {.starts_with = {},
         .contains_all = {QStringLiteral("deep-research")},
         .starts_with_excluded = {},
         .tokens = kReasoningContextWindowTokens},
        {.starts_with = {QStringLiteral("gpt-4o"), QStringLiteral("gpt-4-turbo")},
         .contains_all = {},
         .starts_with_excluded = {},
         .tokens = kDefaultContextWindowTokens},
        {.starts_with = {QStringLiteral("gpt-4")},
         .contains_all = {},
         .starts_with_excluded = {},
         .tokens = kLegacyGptFourContextWindowTokens},
    };
    for (const auto& rule : rules) {
        if (modelMatchesRule(model, rule)) {
            return {.tokens = rule.tokens, .documented = true};
        }
    }
    return {};
}
// ---- end of the panel's table -----------------------------------------------------------------

/// What the panel now computes from the record (ai_assistant_panel.cpp modelContextWindowInfo).
/// The preset rules' window: the table this replaced. The models.dev catalogue lays windows under
/// them for ids no rule names (test_ai_model_price), which the table never had.
ModelContextWindow recordWindow(const QString& model_id) {
    const ModelCapabilityRecord record = ModelCapabilityRecord::forModel(QStringLiteral("openai"),
                                                                         model_id);
    if (!record.context_window.value.has_value() ||
        record.context_window.source != CapabilitySource::Preset) {
        return {};
    }
    return {.tokens = *record.context_window.value, .documented = true};
}

/// Every prefix and needle the table named, ids built on each, and ids it never matched.
QStringList modelIds() {
    const QStringList stems = {QStringLiteral("gpt-5.6"),
                               QStringLiteral("gpt-5.5"),
                               QStringLiteral("gpt-5.4"),
                               QStringLiteral("gpt-5.4-mini"),
                               QStringLiteral("gpt-5.4-nano"),
                               QStringLiteral("gpt-5"),
                               QStringLiteral("gpt-4.1"),
                               QStringLiteral("o3"),
                               QStringLiteral("o4"),
                               QStringLiteral("gpt-4o"),
                               QStringLiteral("gpt-4-turbo"),
                               QStringLiteral("gpt-4"),
                               QStringLiteral("deep-research")};
    const QStringList suffixes = {QString(),
                                  QStringLiteral("-sol"),
                                  QStringLiteral("-mini"),
                                  QStringLiteral("-chat-latest"),
                                  QStringLiteral("-deep-research"),
                                  QStringLiteral("-2026-01-01")};
    QStringList ids;
    for (const QString& stem : stems) {
        for (const QString& suffix : suffixes) {
            ids.append(stem + suffix);
        }
    }
    ids << QStringLiteral("  GPT-5.6-Terra  ") << QStringLiteral("o3-deep-research")
        << QStringLiteral("chat-gpt-5") << QStringLiteral("x-gpt-5-chat") << QString()
        << QStringLiteral("   ") << QStringLiteral("o1") << QStringLiteral("gpt-3.5-turbo")
        << QStringLiteral("text-embedding-3-large") << QStringLiteral("claude-opus")
        << QStringLiteral("muse-spark-1.3") << QStringLiteral("gpt-4.1-nano")
        << QStringLiteral("gpt-5.4-nano-2026") << QStringLiteral("deep-research-gpt-4");
    return ids;
}

ModelCapabilityRecord layer(CapabilitySource source, qint64 window, CapabilityState tools) {
    ModelCapabilityRecord record;
    record.context_window = {.value = window, .source = source};
    record.tool_calling = {.state = tools, .source = source};
    return record;
}

}  // namespace

class AiModelCapabilityTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void recordGivesThePanelTablesWindowsForEveryPrefix();
    void higherSourceReplacesLowerAndNeverTheReverse();
    void unknownNeverErasesAFact();
    void toolTurnsNeedAConfirmedYes();
    void vendorRowFactsHaveThePresetSource();
    void modelsListWindowComesFromTheVendorsField();
    void unknownVendorKnowsNothing();
};

void AiModelCapabilityTests::recordGivesThePanelTablesWindowsForEveryPrefix() {
    int documented = 0;
    for (const QString& id : modelIds()) {
        const ModelContextWindow expected = referenceWindow(id);
        const ModelContextWindow actual = recordWindow(id);
        QVERIFY2(actual.tokens == expected.tokens && actual.documented == expected.documented,
                 qPrintable(QStringLiteral("%1: table %2/%3, record %4/%5")
                                .arg(id)
                                .arg(expected.tokens)
                                .arg(expected.documented)
                                .arg(actual.tokens)
                                .arg(actual.documented)));
        documented += expected.documented ? 1 : 0;
    }
    QVERIFY(documented > 50);  // the ids above reach every rule, not only the default
}

void AiModelCapabilityTests::higherSourceReplacesLowerAndNeverTheReverse() {
    ModelCapabilityRecord record = layer(CapabilitySource::Preset, 1000, CapabilityState::No);
    record.overlay(layer(CapabilitySource::ModelsList, 2000, CapabilityState::Yes));
    QCOMPARE(*record.context_window.value, qint64{2000});
    QCOMPARE(record.context_window.source, CapabilitySource::ModelsList);
    QCOMPARE(record.tool_calling.state, CapabilityState::Yes);
    record.overlay(layer(CapabilitySource::Catalogue, 3000, CapabilityState::No));
    QCOMPARE(*record.context_window.value, qint64{2000});
    QCOMPARE(record.tool_calling.state, CapabilityState::Yes);
    record.overlay(layer(CapabilitySource::User, 4000, CapabilityState::No));
    QCOMPARE(*record.context_window.value, qint64{4000});
    QCOMPARE(record.tool_calling.state, CapabilityState::No);
    QCOMPARE(record.tool_calling.source, CapabilitySource::User);
}

void AiModelCapabilityTests::unknownNeverErasesAFact() {
    ModelCapabilityRecord record = layer(CapabilitySource::Preset, 1000, CapabilityState::Yes);
    ModelCapabilityRecord empty_user;
    empty_user.tool_calling.source = CapabilitySource::User;  // a source with no fact
    empty_user.context_window.source = CapabilitySource::User;
    record.overlay(empty_user);
    QCOMPARE(*record.context_window.value, qint64{1000});
    QCOMPARE(record.tool_calling.state, CapabilityState::Yes);
    QCOMPARE(record.tool_calling.source, CapabilitySource::Preset);
}

void AiModelCapabilityTests::toolTurnsNeedAConfirmedYes() {
    QVERIFY(!ModelCapabilityRecord{}.canRunToolTurns());
    QVERIFY(!layer(CapabilitySource::User, 1, CapabilityState::No).canRunToolTurns());
    QVERIFY(layer(CapabilitySource::Preset, 1, CapabilityState::Yes).canRunToolTurns());
    QVERIFY(ModelCapabilityRecord::forModel(QStringLiteral("openai"), QStringLiteral("gpt-5.6-sol"))
                .canRunToolTurns());
    // gpt-4o calls tools by the vendored catalogue (D1); a model no layer names does not.
    QVERIFY(ModelCapabilityRecord::forModel(QStringLiteral("openai"), QStringLiteral("gpt-4o"))
                .canRunToolTurns());
    QVERIFY(!ModelCapabilityRecord::forModel(QStringLiteral("openai"),
                                             QStringLiteral("text-embedding-3-small"))
                 .canRunToolTurns());
    // Meta's Spark line calls tools by its recorded capture (P2a), Wonder by the catalogue; a
    // model no layer names is not known to.
    QVERIFY(
        ModelCapabilityRecord::forModel(QStringLiteral("meta"), QStringLiteral("muse-spark-1.3"))
            .canRunToolTurns());
    QVERIFY(
        ModelCapabilityRecord::forModel(QStringLiteral("meta"), QStringLiteral("muse-wonder-1.0"))
            .canRunToolTurns());
    QVERIFY(
        !ModelCapabilityRecord::forModel(QStringLiteral("meta"), QStringLiteral("muse-unknown-9"))
             .canRunToolTurns());
}

void AiModelCapabilityTests::vendorRowFactsHaveThePresetSource() {
    const ModelCapabilityRecord openai =
        ModelCapabilityRecord::forModel(QStringLiteral("openai"), QStringLiteral(" gpt-5.6-luna "));
    QCOMPARE(openai.model_id, QStringLiteral("gpt-5.6-luna"));
    QCOMPARE(*openai.context_window.value, qint64{1'050'000});
    QCOMPARE(openai.context_window.source, CapabilitySource::Preset);
    QCOMPARE(openai.hosted_web_search.state, CapabilityState::Yes);
    QCOMPARE(openai.strict_tools.state, CapabilityState::Yes);
    QCOMPARE(openai.tool_calling.source, CapabilitySource::Preset);
    // The facts no preset names come from the models.dev catalogue, at its rank.
    QVERIFY(openai.max_output_tokens.value == std::optional<qint64>(128'000));
    QCOMPARE(openai.max_output_tokens.source, CapabilitySource::Catalogue);
    QVERIFY(openai.effort_levels.value.has_value() &&
            openai.effort_levels.value->contains(QStringLiteral("xhigh")));
    QCOMPARE(openai.effort_levels.source, CapabilitySource::Catalogue);
    QCOMPARE(openai.image_input.state, CapabilityState::Yes);
    QCOMPARE(openai.image_input.source, CapabilitySource::Catalogue);
    const ModelCapabilityRecord meta =
        ModelCapabilityRecord::forModel(QStringLiteral("meta"), QStringLiteral("muse-spark-1.3"));
    QCOMPARE(meta.hosted_web_search.state, CapabilityState::No);  // priced apart, not offered
    QCOMPARE(meta.strict_tools.state, CapabilityState::No);
    QCOMPARE(*meta.context_window.value, qint64{1'048'576});
    QCOMPARE(meta.context_window.source, CapabilitySource::Preset);
    const ModelCapabilityRecord wonder =
        ModelCapabilityRecord::forModel(QStringLiteral("meta"), QStringLiteral("muse-wonder-1.0"));
    QVERIFY(wonder.context_window.value == std::optional<qint64>(1'048'576));
    QCOMPARE(wonder.context_window.source, CapabilitySource::Catalogue);
}

void AiModelCapabilityTests::modelsListWindowComesFromTheVendorsField() {
    const auto& registry = sak::ai::ModelVendorRegistry::builtin();
    QVERIFY(registry);
    const sak::ai::ModelVendorPreset* openrouter = registry->vendor(QStringLiteral("openrouter"));
    QVERIFY(openrouter != nullptr);
    const ModelCapabilityRecord entry = ModelCapabilityRecord::fromModelsListEntry(
        *openrouter,
        QJsonObject{{QStringLiteral("id"), QStringLiteral("vendor/model")},
                    {QStringLiteral("context_length"), 131'072}});
    QCOMPARE(entry.model_id, QStringLiteral("vendor/model"));
    QCOMPARE(*entry.context_window.value, qint64{131'072});
    QCOMPARE(entry.context_window.source, CapabilitySource::ModelsList);
    // A missing, zero or wrong-typed field is no fact.
    for (const QJsonValue& bad :
         {QJsonValue(0), QJsonValue(-5), QJsonValue(QStringLiteral("8k")), QJsonValue()}) {
        const ModelCapabilityRecord none = ModelCapabilityRecord::fromModelsListEntry(
            *openrouter,
            QJsonObject{{QStringLiteral("id"), QStringLiteral("m")},
                        {QStringLiteral("context_length"), bad}});
        QVERIFY(!none.context_window.value.has_value());
    }
    // OpenAI's list names no window: the preset's stays, and a models-list layer would win.
    ModelCapabilityRecord record = ModelCapabilityRecord::forModel(QStringLiteral("openai"),
                                                                   QStringLiteral("gpt-5.6-sol"));
    record.overlay(ModelCapabilityRecord::fromModelsListEntry(
        *registry->vendor(QStringLiteral("openai")),
        QJsonObject{{QStringLiteral("id"), QStringLiteral("gpt-5.6-sol")}}));
    QCOMPARE(*record.context_window.value, qint64{1'050'000});
}

void AiModelCapabilityTests::unknownVendorKnowsNothing() {
    const ModelCapabilityRecord record = ModelCapabilityRecord::forModel(
        QStringLiteral("no-such-vendor"), QStringLiteral("gpt-5.6"));
    QVERIFY(!record.context_window.value.has_value());
    QCOMPARE(record.tool_calling.state, CapabilityState::Unknown);
    QCOMPARE(record.strict_tools.state, CapabilityState::Unknown);
}

QTEST_GUILESS_MAIN(AiModelCapabilityTests)
#include "test_ai_model_capability.moc"
