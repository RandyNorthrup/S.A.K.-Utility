// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_tool_families_ported.cpp
/// @brief sak_package_manager, sak_offline_downloader and sak_skill, headless: the cases of the
/// AI panel's tool-dispatch suite whose subject was one of these families, ported with every
/// assertion kept. Each now drives the family over the managers the panel builds it on (an
/// uninitialized ChocolateyManager, a PackageListManager, the offline operation flag, a skill
/// store), with the context a fresh panel's captureToolCallContext() fills (Chat and Research, no
/// chat open), and no AiAssistantPanel. Nothing here reaches the package manager or the network:
/// each case is refused before the family does anything.

#include "sak/ai/ai_prompt_assembler.h"
#include "sak/ai/ai_skill.h"
#include "sak/ai/ai_skill_store.h"
#include "sak/ai/ai_tool_call_context.h"
#include "sak/ai/ai_tool_policy.h"
#include "sak/ai/tools/ai_offline_tool_handler.h"
#include "sak/ai/tools/ai_package_tool_handler.h"
#include "sak/ai/tools/ai_skill_tool_handler.h"
#include "sak/chocolatey_manager.h"
#include "sak/package_list_manager.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QtTest/QtTest>

#include <atomic>
#include <memory>

namespace sak {

namespace {

/// What a fresh panel's captureToolCallContext() fills: Chat and Research (the mode a panel
/// starts in) with its policy ceiling, no chat open, no run token.
ai::AiToolCallContext freshPanelContext() {
    ai::AiToolCallContext context;
    context.access_mode = ai::AiAccessMode::ChatAndResearch;
    context.session_policy = ai::AiToolPolicy::NoLocalExecution;
    return context;
}

/// The panel's offline gate in a Chat and Research session: authorizeOfflineOperation refuses
/// every operation there.
bool chatSessionOfflineGate(const ai::AiToolCallContext& /*context*/,
                            const QString& /*operation*/,
                            const QJsonObject& /*arguments*/) {
    return false;
}

/// The offline family over the managers the panel builds it on.
class OfflineFamily {
public:
    [[nodiscard]] const ai::AiOfflineToolHandler& handler() const { return m_handler; }

private:
    ChocolateyManager m_chocolatey;
    PackageListManager m_package_lists;
    ai::AiPackageToolHandler m_packages{&m_chocolatey};
    ai::AiOfflineToolHandler m_handler{ai::AiOfflineToolHandler::Services{
        .package_lists = &m_package_lists,
        .packages = &m_packages,
        .operation_running = std::make_shared<std::atomic_bool>(false),
    }};
};

}  // namespace

class TestAiToolFamiliesPorted : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // ------------------------------------------------------------------ sak_package_manager

    // A Chat and Research call is refused before the package manager is looked at, in the one
    // strict error shape: exactly success=false and error_message.
    void packageErrorUsesCanonicalStrictSchema() {
        ChocolateyManager chocolatey;
        const ai::AiPackageToolHandler handler(&chocolatey);
        const QJsonObject result =
            handler.run(freshPanelContext(),
                        QJsonObject{
                            {QStringLiteral("operation"), QStringLiteral("search")},
                            {QStringLiteral("query"), QStringLiteral("7zip")},
                        },
                        {});
        QCOMPARE(result.size(), 2);
        QVERIFY(result.value(QStringLiteral("success")).isBool());
        QCOMPARE(result.value(QStringLiteral("success")).toBool(true), false);
        QVERIFY(result.value(QStringLiteral("error_message")).isString());
        QCOMPARE(result.value(QStringLiteral("error_message")).toString(),
                 QStringLiteral("Local package management is disabled in Chat mode"));
    }

    // ------------------------------------------------------------------ sak_offline_downloader

    // Offline install_bundle with a wrong-typed 'packed_only' (a JSON number, which
    // QJsonValue::toBool() would silently read as false) is REJECTED up front, so a
    // stringified/mistyped flag can never quietly disable the air-gap and let the
    // install fetch from the network.
    void offlineInstallRejectsWrongTypedPackedOnly() {
        OfflineFamily family;
        const QJsonObject result = family.handler().runOperation(
            freshPanelContext(),
            QJsonObject{
                {QStringLiteral("manifest_path"), QStringLiteral("m.json")},
                {QStringLiteral("packed_only"), 1},
            },
            QStringLiteral("install_bundle"),
            chatSessionOfflineGate);
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // Exact text: "packed_only" alone also appears in the missing-manifest and
        // unknown-operation refusals, so only the full message proves the TYPE guard fired.
        QCOMPARE(result.value(QStringLiteral("error_message")).toString(),
                 QStringLiteral("install_bundle 'packed_only' must be a boolean (or the string "
                                "\"true\"/\"false\")"));
    }

    // A malformed package_id (a path-like 'fire/fox') is rejected rather than
    // silently repaired into a DIFFERENT valid package ('firefox'), which would
    // redirect the install to the wrong product.
    void offlineDownloadRejectsMalformedPackageId() {
        OfflineFamily family;
        QJsonArray packages;
        packages.append(QJsonObject{{QStringLiteral("package_id"), QStringLiteral("fire/fox")}});
        const QJsonObject result =
            family.handler().runOperation(freshPanelContext(),
                                          QJsonObject{{QStringLiteral("packages"), packages}},
                                          QStringLiteral("direct_download"),
                                          chatSessionOfflineGate);
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // The refusal must ECHO the rejected id: that is what proves nothing was silently
        // repaired into a different, valid package before the check ran.
        QCOMPARE(result.value(QStringLiteral("error_message")).toString(),
                 QStringLiteral("Package item has an invalid package_id: fire/fox"));
    }

    // ------------------------------------------------------------------ sak_skill

    // Wave 3: the sak_skill tool lists the catalog (no bodies), loads a full body
    // on demand by id, and reports an error for an unknown id.
    void skillToolListsLoadsAndRejectsUnknown() {
        ai::SkillStore skills;
        const ai::AiSkillToolHandler handler(&skills);
        const ai::Skill skill = ai::Skill::fromMarkdown(
            QByteArray("---\nid: cert-skill\ndescription: cert desc.\nwhen_to_use: x\n---\n"
                       "# Cert Skill\nthe full guidance body\n"),
            QStringLiteral("/x/cert-skill.md"));
        QVERIFY(skills.addSkill(skill));

        const QJsonObject list = handler.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("list")},
            {QStringLiteral("skill_id"), QString()},
        });
        QVERIFY(list.value(QStringLiteral("success")).toBool());
        const QJsonArray catalog = list.value(QStringLiteral("skills")).toArray();
        bool found = false;
        for (const auto& entry : catalog) {
            const QJsonObject obj = entry.toObject();
            if (obj.value(QStringLiteral("id")).toString() == QLatin1String("cert-skill")) {
                found = true;
                QVERIFY(!obj.contains(QStringLiteral("body")));  // list never leaks bodies
            }
        }
        QVERIFY(found);

        const QJsonObject loaded = handler.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("load")},
            {QStringLiteral("skill_id"), QStringLiteral("cert-skill")},
        });
        QVERIFY(loaded.value(QStringLiteral("success")).toBool());
        QVERIFY(loaded.value(QStringLiteral("body"))
                    .toString()
                    .contains(QStringLiteral("the full guidance body")));

        const QJsonObject unknown = handler.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("load")},
            {QStringLiteral("skill_id"), QStringLiteral("does-not-exist")},
        });
        QVERIFY(!unknown.value(QStringLiteral("success")).toBool());
    }
};

}  // namespace sak

QTEST_GUILESS_MAIN(sak::TestAiToolFamiliesPorted)
#include "test_ai_tool_families_ported.moc"
