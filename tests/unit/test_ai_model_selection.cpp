// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_model_selection.cpp
/// @brief The provider -> model -> reasoning -> thinking choice (the owner's picker ruling,
///        2026-11-19): providers only when set up or keyless, then Accounts; each model's effort
///        and thinking steps shown only where its capability record has them and hidden
///        otherwise; a provider change resets the model and a model change keeps only what the new
///        model has; the choice saved in the app folder's config only and read back through the
///        chain; and a change during a turn applied from the next turn.

#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_selection.h"
#include "sak/app_paths.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>
#include <optional>

using sak::ai::ModelChoice;
using sak::ai::ModelCredentialPlace;
using sak::ai::ModelSelection;
using sak::ai::ModelSelectionStepState;
using sak::ai::ModelThinking;

namespace {

const sak::ai::ModelVendorRegistry& registry() {
    return *sak::ai::ModelVendorRegistry::builtin();
}

QString testKey(char16_t fill) {
    return QStringLiteral("test-key-") + QString(40, fill);
}

struct Rig {
    QTemporaryDir dir;
    std::shared_ptr<sak::ai::ModelCredentialSource> source =
        std::make_shared<sak::ai::ModelCredentialSource>();
    sak::ai::ModelCredentialStore store{source, QDir(dir.path()).filePath(QStringLiteral("cred"))};
    sak::ai::ModelPriceBook book;

    Rig() {
        for (const char* id : {"anthropic", "zai"}) {
            const auto* vendor = registry().vendor(QString::fromLatin1(id));
            if (vendor != nullptr) {
                static_cast<void>(
                    store.saveApiKey(*vendor, testKey(u'k'), ModelCredentialPlace::Session));
            }
        }
    }
    [[nodiscard]] QString settingsPath() const {
        return QDir(dir.path()).filePath(QStringLiteral("config/ai_model_selection.json"));
    }
    [[nodiscard]] std::unique_ptr<ModelSelection> make() {
        // No kept live list: the catalogue rows only.
        return std::make_unique<ModelSelection>(
            registry(), store, book, settingsPath(), [](const sak::ai::ModelVendorPreset&) {
                return QStringList{};
            });
    }
};

bool hasEffort(const ModelChoice& choice) {
    return choice.record.effort_levels.value.has_value() &&
           !choice.record.effort_levels.value->isEmpty();
}

bool hasThinkingSwitch(const ModelChoice& choice) {
    return choice.record.thinking_off.state == sak::ai::CapabilityState::Yes;
}

std::optional<ModelChoice> firstOffered(const QVector<ModelChoice>& models,
                                        bool (*wanted)(const ModelChoice&),
                                        bool want) {
    for (const ModelChoice& choice : models) {
        if (choice.offered && wanted(choice) == want) {
            return choice;
        }
    }
    return std::nullopt;
}

}  // namespace

class AiModelSelectionTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void providersAreTheSetUpOnesThenAccounts();
    void effortAndThinkingShowOnlyWhereTheModelHasThem();
    void aProviderChangeResetsTheModelAndAModelChangeRevalidates();
    void refusedChoicesChangeNothing();
    void theChoiceIsKeptInTheAppFolderOnlyAndReadBack();
    void aChangeDuringATurnAppliesFromTheNextTurn();
    void modelsOfListsASetUpProvidersModelsWithoutChoosingIt();
    void modelsOfAProviderNotSetUpIsEmpty();
    void modelsAreModelsOfThePendingProvider();
};

void AiModelSelectionTests::initTestCase() {
    QVERIFY(sak::ai::ModelVendorRegistry::builtin());
}

void AiModelSelectionTests::providersAreTheSetUpOnesThenAccounts() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const auto selection = rig.make();
    const auto providers = selection->providers();
    QVERIFY(!providers.isEmpty());
    QVERIFY(providers.back().opens_accounts);
    QVERIFY(providers.back().vendor_id.isEmpty());
    QStringList ids;
    for (qsizetype index = 0; index + 1 < providers.size(); ++index) {
        QVERIFY(!providers.at(index).opens_accounts);
        ids.append(providers.at(index).vendor_id);
    }
    QVERIFY(ids.contains(QStringLiteral("anthropic")));
    QVERIFY(ids.contains(QStringLiteral("zai")));
    QVERIFY(ids.contains(QStringLiteral("ollama")));   // keyless local server
    QVERIFY(!ids.contains(QStringLiteral("openai")));  // no key
    QVERIFY(!ids.contains(QStringLiteral("gemini")));
    // Only the four steps: nothing that picks an agent, a role or a persona.
    QVERIFY(selection->models().isEmpty());
    QCOMPARE(selection->steps().effort, ModelSelectionStepState::Hidden);
    QCOMPARE(selection->steps().thinking, ModelSelectionStepState::Hidden);
}

void AiModelSelectionTests::effortAndThinkingShowOnlyWhereTheModelHasThem() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const auto selection = rig.make();
    int effort_shown = 0;
    int effort_hidden = 0;
    int thinking_shown = 0;
    for (const char* id : {"anthropic", "zai"}) {
        QVERIFY(selection->setProvider(QString::fromLatin1(id)));
        const auto models = selection->models();
        QVERIFY2(!models.isEmpty(), id);
        for (const ModelChoice& choice : models) {
            if (!choice.offered) {
                QVERIFY(!selection->setModel(choice.model_id));
                continue;
            }
            QVERIFY2(selection->setModel(choice.model_id), qPrintable(choice.model_id));
            const auto steps = selection->steps();
            QCOMPARE(steps.effort == ModelSelectionStepState::Shown, hasEffort(choice));
            QCOMPARE(steps.thinking == ModelSelectionStepState::Shown, hasThinkingSwitch(choice));
            if (hasEffort(choice)) {
                QCOMPARE(steps.effort_levels, *choice.record.effort_levels.value);
                ++effort_shown;
            } else {
                QVERIFY(steps.effort_levels.isEmpty());
                ++effort_hidden;
            }
            thinking_shown += hasThinkingSwitch(choice) ? 1 : 0;
        }
    }
    // The catalogue has both kinds, or this proves nothing.
    QVERIFY(effort_shown > 0);
    QVERIFY(effort_hidden > 0);
    QVERIFY(thinking_shown > 0);
}

void AiModelSelectionTests::aProviderChangeResetsTheModelAndAModelChangeRevalidates() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const auto selection = rig.make();
    QVERIFY(selection->setProvider(QStringLiteral("anthropic")));
    const auto with_effort = firstOffered(selection->models(), hasEffort, true);
    QVERIFY(with_effort);
    QVERIFY(selection->setModel(with_effort->model_id));
    const QString level = with_effort->record.effort_levels.value->front();
    QVERIFY(selection->setEffort(level));
    QCOMPARE(selection->pending().effort, level);

    // The same provider again keeps everything.
    QVERIFY(selection->setProvider(QStringLiteral("anthropic")));
    QCOMPARE(selection->pending().model_id, with_effort->model_id);

    // A model without effort drops the chosen level.
    if (const auto without = firstOffered(selection->models(), hasEffort, false)) {
        QVERIFY(selection->setModel(without->model_id));
        QVERIFY(selection->pending().effort.isEmpty());
        QCOMPARE(selection->steps().effort, ModelSelectionStepState::Hidden);
        QVERIFY(selection->setModel(with_effort->model_id));
        QVERIFY(selection->setEffort(level));
    }

    // Another provider resets the model and everything after it.
    QVERIFY(selection->setProvider(QStringLiteral("zai")));
    QCOMPARE(selection->pending().vendor_id, QStringLiteral("zai"));
    QVERIFY(selection->pending().model_id.isEmpty());
    QVERIFY(selection->pending().effort.isEmpty());
    QCOMPARE(selection->pending().thinking, ModelThinking::Unset);
    QCOMPARE(selection->steps().effort, ModelSelectionStepState::Hidden);

    // Thinking is kept only where the new model has the switch.
    const auto switchable = firstOffered(selection->models(), hasThinkingSwitch, true);
    QVERIFY(switchable);
    QVERIFY(selection->setModel(switchable->model_id));
    QVERIFY(selection->setThinking(ModelThinking::Off));
    if (const auto fixed = firstOffered(selection->models(), hasThinkingSwitch, false)) {
        QVERIFY(selection->setModel(fixed->model_id));
        QCOMPARE(selection->pending().thinking, ModelThinking::Unset);
    }
}

void AiModelSelectionTests::refusedChoicesChangeNothing() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const auto selection = rig.make();
    QVERIFY(!selection->setProvider(QStringLiteral("openai")));  // not set up
    QVERIFY(!selection->setProvider(QString()));                 // the Accounts entry
    QVERIFY(selection->pending().vendor_id.isEmpty());
    QVERIFY(selection->setProvider(QStringLiteral("anthropic")));
    QVERIFY(!selection->setModel(QStringLiteral("no-such-model")));
    QVERIFY(selection->pending().model_id.isEmpty());
    const auto model = firstOffered(selection->models(), hasEffort, true);
    QVERIFY(model);
    QVERIFY(selection->setModel(model->model_id));
    QVERIFY(!selection->setEffort(QStringLiteral("not-a-level")));
    QVERIFY(selection->pending().effort.isEmpty());
    if (!hasThinkingSwitch(*model)) {
        QVERIFY(!selection->setThinking(ModelThinking::On));
        QCOMPARE(selection->pending().thinking, ModelThinking::Unset);
    }
}

void AiModelSelectionTests::theChoiceIsKeptInTheAppFolderOnlyAndReadBack() {
    QVERIFY(sak::ai::modelSelectionSettingsPath().startsWith(sak::app_paths::configDirectory()));
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const QStringList before =
        QDir(rig.dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
    sak::ai::ModelSelectionValue chosen;
    {
        const auto selection = rig.make();
        QVERIFY(selection->setProvider(QStringLiteral("anthropic")));
        const auto model = firstOffered(selection->models(), hasEffort, true);
        QVERIFY(model);
        QVERIFY(selection->setModel(model->model_id));
        QVERIFY(selection->setEffort(model->record.effort_levels.value->back()));
        chosen = selection->pending();
    }
    QVERIFY(QFileInfo::exists(rig.settingsPath()));
    // The one file the choice writes, in the config folder it was given.
    const QStringList config =
        QDir(QFileInfo(rig.settingsPath()).absolutePath()).entryList(QDir::Files);
    QCOMPARE(config, QStringList{QStringLiteral("ai_model_selection.json")});
    QStringList after = QDir(rig.dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
    after.removeAll(QStringLiteral("config"));
    QCOMPARE(after, before);
    const auto reopened = rig.make();
    QVERIFY(reopened->pending() == chosen);
    QVERIFY(reopened->active() == chosen);
    QVERIFY(reopened->restoreError().isEmpty());

    const auto readSaved = [&rig]() {
        QFile file(rig.settingsPath());
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    // A saved model the provider no longer offers is dropped and the provider kept, without
    // rewriting the file: reading the choice back never writes it.
    QByteArray saved = readSaved();
    QByteArray gone = saved;
    gone.replace(chosen.model_id.toUtf8(), QByteArrayLiteral("model-no-longer-offered"));
    QVERIFY(gone != saved);
    {
        QFile file(rig.settingsPath());
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QVERIFY(file.write(gone) == gone.size());
    }
    const auto model_gone = rig.make();
    QCOMPARE(model_gone->pending().vendor_id, QStringLiteral("anthropic"));
    QVERIFY(model_gone->pending().model_id.isEmpty());
    QVERIFY(model_gone->pending().effort.isEmpty());
    QCOMPARE(readSaved(), gone);

    // A provider that is no longer set up drops the saved choice, again without a write.
    saved = readSaved();
    QVERIFY(rig.store.forgetApiKey(QStringLiteral("anthropic")));
    const auto without_key = rig.make();
    QVERIFY(without_key->pending().vendor_id.isEmpty());
    QFile file(rig.settingsPath());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), saved);
}

void AiModelSelectionTests::aChangeDuringATurnAppliesFromTheNextTurn() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const auto selection = rig.make();
    QVERIFY(selection->setProvider(QStringLiteral("anthropic")));
    const auto first = firstOffered(selection->models(), hasEffort, true);
    QVERIFY(first);
    QVERIFY(selection->setModel(first->model_id));
    const auto turn_one = selection->takeForTurn();
    QCOMPARE(turn_one.model_id, first->model_id);
    // Mid-turn the technician picks another provider: the running turn keeps its choice.
    QVERIFY(selection->setProvider(QStringLiteral("zai")));
    QCOMPARE(selection->active().vendor_id, QStringLiteral("anthropic"));
    QCOMPARE(selection->active().model_id, first->model_id);
    QCOMPARE(selection->pending().vendor_id, QStringLiteral("zai"));
    const auto turn_two = selection->takeForTurn();
    QCOMPARE(turn_two.vendor_id, QStringLiteral("zai"));
    QVERIFY(selection->active() == selection->pending());
}

void AiModelSelectionTests::modelsOfListsASetUpProvidersModelsWithoutChoosingIt() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const auto selection = rig.make();
    QVERIFY(selection->setProvider(QStringLiteral("anthropic")));
    const sak::ai::ModelSelectionValue before = selection->pending();
    const auto zai = selection->modelsOf(QStringLiteral("zai"));
    QVERIFY(!zai.isEmpty());
    // The pending choice is untouched.
    QVERIFY(selection->pending() == before);
    // The same list models() gives once zai is chosen, its offered ones included.
    QVERIFY(selection->setProvider(QStringLiteral("zai")));
    const auto chosen = selection->models();
    QCOMPARE(zai.size(), chosen.size());
    for (qsizetype index = 0; index < zai.size(); ++index) {
        QCOMPARE(zai.at(index).model_id, chosen.at(index).model_id);
        QCOMPARE(zai.at(index).offered, chosen.at(index).offered);
    }
    QVERIFY(firstOffered(zai, hasEffort, true) || firstOffered(zai, hasEffort, false));
}

void AiModelSelectionTests::modelsOfAProviderNotSetUpIsEmpty() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const auto selection = rig.make();
    QVERIFY(selection->modelsOf(QStringLiteral("openai")).isEmpty());  // no key
    QVERIFY(selection->modelsOf(QStringLiteral("no-such-vendor")).isEmpty());
    QVERIFY(selection->modelsOf(QString()).isEmpty());                 // the Accounts entry
}

void AiModelSelectionTests::modelsAreModelsOfThePendingProvider() {
    Rig rig;
    QVERIFY(rig.dir.isValid());
    const auto selection = rig.make();
    QVERIFY(selection->models().isEmpty());  // no provider chosen
    QVERIFY(selection->setProvider(QStringLiteral("anthropic")));
    const auto models = selection->models();
    const auto of_pending = selection->modelsOf(selection->pending().vendor_id);
    QVERIFY(!models.isEmpty());
    QCOMPARE(models.size(), of_pending.size());
    for (qsizetype index = 0; index < models.size(); ++index) {
        QCOMPARE(models.at(index).model_id, of_pending.at(index).model_id);
    }
}

QTEST_GUILESS_MAIN(AiModelSelectionTests)
#include "test_ai_model_selection.moc"
