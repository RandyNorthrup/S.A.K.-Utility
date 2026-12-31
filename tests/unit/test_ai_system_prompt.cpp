// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_system_prompt.cpp
/// @brief D-C18: the turn engine's assembled system prompt presents the assistant as S.A.K.'s AI
/// Assistant in every mode, and never as the reference harness: not its product name (matched as
/// scripts/check_branding.ps1 does, the pattern assembled from parts so this file does not name
/// it), not a coding agent, not an editor or a workspace (S.A.K.'s own browser extension is
/// named in its tool text, so the word alone is not foreign). Plus: the trusted and untrusted text
/// stay apart, today's date is stated, and an invalid mode assembles nothing.

#include "sak/ai/agent/ai_system_prompt.h"

#include <QRegularExpression>
#include <QtTest/QtTest>

using namespace sak::ai;

namespace {

/// The harness product's name in its hyphenated, spaced, underscored and run-together forms.
QRegularExpression harnessProductName() {
    const QString short_name = QStringLiteral("mu") + QStringLiteral("se");
    const QString product = short_name + QStringLiteral("[-_ ]?") + QStringLiteral("spa") +
                            QStringLiteral("rk") + QStringLiteral("[-_ ]?") + QStringLiteral("co") +
                            QStringLiteral("de");
    return QRegularExpression(product, QRegularExpression::CaseInsensitiveOption);
}

/// What the reference harness's own identity says about itself.
const QStringList kForeignIdentity{QStringLiteral("coding agent"),
                                   QStringLiteral("Visual Studio Code"),
                                   QStringLiteral("VS Code"),
                                   QStringLiteral("workspace root")};

}  // namespace

class TestAiSystemPrompt : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void everyModeCarriesTheSakIdentityAndNotTheHarnesses_data();
    void everyModeCarriesTheSakIdentityAndNotTheHarnesses();
    void untrustedContextStaysOutOfTheInstructions();
    void invalidModeAssemblesNothing();
};

void TestAiSystemPrompt::everyModeCarriesTheSakIdentityAndNotTheHarnesses_data() {
    QTest::addColumn<int>("mode");
    QTest::newRow("chat") << static_cast<int>(AiAccessMode::ChatAndResearch);
    QTest::newRow("assisted") << static_cast<int>(AiAccessMode::AssistedFullAccess);
    QTest::newRow("unattended") << static_cast<int>(AiAccessMode::UnattendedFullAccess);
}

void TestAiSystemPrompt::everyModeCarriesTheSakIdentityAndNotTheHarnesses() {
    QFETCH(int, mode);
    const AiSystemPrompt prompt = aiAssembleSystemPrompt(
        AiSystemPromptInput{.mode = static_cast<AiAccessMode>(mode),
                            .today = QStringLiteral("2026-11-24"),
                            .workflow_catalog = QStringLiteral("Workflows: disk cleanup"),
                            .skill_catalog = QStringLiteral("Skills: none"),
                            .context_notes = QString(),
                            .session_memory = QString()});
    QVERIFY2(prompt.ok(), qPrintable(prompt.error_message));
    const QString identity = aiAssistantIdentityLine();
    QVERIFY(identity.contains(QStringLiteral("S.A.K. Utility AI Assistant")));
    QVERIFY(prompt.instructions.startsWith(identity));
    const QString everything = prompt.instructions + QLatin1Char('\n') + prompt.untrusted_context;
    const QRegularExpressionMatch hit = harnessProductName().match(everything);
    QVERIFY2(!hit.hasMatch(),
             qPrintable(QStringLiteral("harness identity at ") +
                        QString::number(hit.capturedStart())));
    for (const QString& foreign : kForeignIdentity) {
        QVERIFY2(!everything.contains(foreign, Qt::CaseInsensitive), qPrintable(foreign));
    }
    // One identity: no second "You are" line gives the assistant another name.
    QCOMPARE(everything.count(QStringLiteral("You are ")), qsizetype{1});
    QVERIFY(prompt.instructions.contains(QStringLiteral("Today's date: 2026-11-24")));
    QVERIFY(prompt.instructions.contains(QStringLiteral("# How to work")));
}

void TestAiSystemPrompt::untrustedContextStaysOutOfTheInstructions() {
    const AiSystemPrompt prompt = aiAssembleSystemPrompt(
        AiSystemPromptInput{.mode = AiAccessMode::AssistedFullAccess,
                            .today = QString(),
                            .workflow_catalog = QString(),
                            .skill_catalog = QString(),
                            .context_notes = QStringLiteral("NOTE-FROM-A-FILE"),
                            .session_memory = QStringLiteral("MEMORY-FROM-EARLIER")});
    QVERIFY(prompt.ok());
    QVERIFY(!prompt.instructions.contains(QStringLiteral("NOTE-FROM-A-FILE")));
    QVERIFY(!prompt.instructions.contains(QStringLiteral("MEMORY-FROM-EARLIER")));
    QVERIFY(!prompt.instructions.contains(QStringLiteral("# Environment")));
}

void TestAiSystemPrompt::invalidModeAssemblesNothing() {
    const AiSystemPrompt prompt = aiAssembleSystemPrompt(AiSystemPromptInput{});
    QVERIFY(!prompt.ok());
    QVERIFY(prompt.instructions.isEmpty());
}

QTEST_GUILESS_MAIN(TestAiSystemPrompt)
#include "test_ai_system_prompt.moc"
