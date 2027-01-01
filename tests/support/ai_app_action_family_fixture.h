// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_app_action_family_fixture.h
/// @brief The sak_app_action family as the AI panel builds it, for the suites ported from the
/// panel's tool-dispatch suite (test_ai_app_action_family_ported_*). One AppActionService over
/// the quick-action controller the panel was given (none unless the test passes one), the
/// registry seeded exactly as AiAssistantPanel::ensureAppActionService seeds it (the built-in
/// quick actions, then the read-only ops, then the mutating ops), and the family over both. A
/// call's context is filled the way AiAssistantPanel::captureToolCallContext fills it: the open
/// chat of a store of the fixture's own (a fresh panel has none open), the access mode (Chat and
/// Research, as a fresh panel starts) with its policy ceiling, and the run token.
///
/// The panel's in-call question (appActionRunGate) stays with the panel and is tested there.
/// run() and runAction() hand the family a stand-in for it that records every question and
/// answers it without a dialog: an ungated read-only action runs, anything else is
/// policy_blocked in a session that may not change the PC, and elsewhere it runs, as the panel's
/// suite answered its prompts (confirm Accept, restore point "Proceed Without").

#include "sak/ai/ai_cancellation_token.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_prompt_assembler.h"
#include "sak/ai/ai_tool_call_context.h"
#include "sak/ai/ai_tool_error.h"
#include "sak/ai/ai_tool_policy.h"
#include "sak/ai/tools/ai_app_action_tool_handler.h"
#include "sak/app_action_registry.h"
#include "sak/app_action_service.h"
#include "sak/app_mutating_actions.h"
#include "sak/app_readonly_actions.h"
#include "sak/quick_action_controller.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace sak_test {

class AppActionFamilyFixture {
public:
    /// One question the family put to its gate.
    struct GateAsk {
        sak::AppActionDescriptor descriptor;
        QString detail;
    };

    explicit AppActionFamilyFixture(std::shared_ptr<sak::QuickActionController> quick_actions = {})
        : m_service(std::move(quick_actions))
        , m_handler(sak::ai::AiAppActionToolHandler::Services{
              .service = &m_service,
              .registry = &m_registry,
          }) {
        // A store on an empty root is the program's own (data/ai_sessions), which no case may
        // reach; refuse before anything could write there. QTest reports the case as failed.
        if (!m_session_root.isValid()) {
            throw std::runtime_error("AppActionFamilyFixture: no temporary folder for its chats");
        }
        // The panel reports these counts in its event list; nothing here reads them.
        static_cast<void>(m_service.registerInto(m_registry));
        static_cast<void>(sak::registerReadOnlyAppActionsInto(m_registry));
        static_cast<void>(sak::registerMutatingAppActionsInto(m_registry));
    }

    AppActionFamilyFixture(const AppActionFamilyFixture&) = delete;
    AppActionFamilyFixture& operator=(const AppActionFamilyFixture&) = delete;
    AppActionFamilyFixture(AppActionFamilyFixture&&) = delete;
    AppActionFamilyFixture& operator=(AppActionFamilyFixture&&) = delete;
    ~AppActionFamilyFixture() = default;

    [[nodiscard]] sak::AppActionRegistry& registry() { return m_registry; }
    [[nodiscard]] const sak::AppActionService& service() const { return m_service; }
    [[nodiscard]] sak::ai::ConversationStore& store() { return m_store; }
    [[nodiscard]] sak::ai::CancellationToken& runToken() { return m_run_token; }
    void setAccessMode(sak::ai::AiAccessMode mode) { m_access_mode = mode; }

    /// What captureToolCallContext() fills for the call dispatched now.
    [[nodiscard]] sak::ai::AiToolCallContext context() const {
        sak::ai::AiToolCallContext context;
        context.session_store = m_store.sessionSnapshot();
        context.session_id = context.session_store->currentSessionId();
        context.access_mode = m_access_mode;
        context.session_policy = policyFor(m_access_mode);
        context.cancel_token = m_run_token;
        return context;
    }

    /// One sak_app_action call, as AiAssistantPanel::runAppActionTool makes it.
    [[nodiscard]] QJsonObject run(const QJsonObject& arguments) {
        return m_handler.run(context(), arguments, gate());
    }
    /// One action run, as AiAssistantPanel::runAppActionRun makes it.
    [[nodiscard]] QJsonObject runAction(const QString& action_id, const QJsonObject& action_args) {
        return m_handler.runAction(context(), action_id, action_args, gate());
    }

    /// Every question the family asked the gate, in order.
    [[nodiscard]] const QList<GateAsk>& gateAsks() const { return m_gate_asks; }
    /// The questions the panel's gate answers with a prompt or a refusal: an action that is not
    /// ungated read-only.
    [[nodiscard]] int promptingAsks() const {
        int count = 0;
        for (const GateAsk& ask : m_gate_asks) {
            count += sak::ai::AiAppActionToolHandler::isUngatedReadOnly(ask.descriptor) ? 0 : 1;
        }
        return count;
    }

private:
    /// AiAssistantPanel::accessToolPolicy.
    [[nodiscard]] static sak::ai::AiToolPolicy policyFor(sak::ai::AiAccessMode mode) {
        return sak::ai::aiAccessModeAllowsLocalExecution(mode)
                   ? sak::ai::AiToolPolicy::MutatingRequiresLease
                   : sak::ai::AiToolPolicy::NoLocalExecution;
    }

    [[nodiscard]] sak::ai::AiAppActionToolHandler::RunGate gate() {
        return [this](const sak::ai::AiToolCallContext& call,
                      const sak::AppActionDescriptor& descriptor,
                      const QString& detail) -> std::optional<QJsonObject> {
            m_gate_asks.append(GateAsk{.descriptor = descriptor, .detail = detail});
            if (sak::ai::AiAppActionToolHandler::isUngatedReadOnly(descriptor) ||
                sak::ai::aiAccessModeAllowsLocalExecution(call.access_mode)) {
                return std::nullopt;
            }
            QJsonObject refusal = sak::ai::toolError(
                QStringLiteral(
                    "App action '%1' changes the system and is blocked in a chat/research session")
                    .arg(descriptor.title));
            refusal.insert(QStringLiteral("failure_class"), QStringLiteral("policy_blocked"));
            return refusal;
        };
    }

    QTemporaryDir m_session_root;
    sak::ai::ConversationStore m_store{m_session_root.path()};
    sak::AppActionService m_service;
    sak::AppActionRegistry m_registry;
    sak::ai::AiAppActionToolHandler m_handler;
    sak::ai::AiAccessMode m_access_mode{sak::ai::AiAccessMode::ChatAndResearch};
    sak::ai::CancellationToken m_run_token;
    QList<GateAsk> m_gate_asks;
};

/// Runs @p action_id with @p arguments sent as the JSON-object string the model sends.
[[nodiscard]] inline QJsonObject runArchiveOp(AppActionFamilyFixture& fixture,
                                              const QString& action_id,
                                              const QJsonObject& arguments) {
    const QString args = QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
    return fixture.run(QJsonObject{
        {QStringLiteral("operation"), QStringLiteral("run")},
        {QStringLiteral("action_id"), action_id},
        {QStringLiteral("arguments"), args},
    });
}

inline void writeTextFile(const QString& path, const QByteArray& content) {
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(content), static_cast<qint64>(content.size()));
}

/// Writes the deterministic two-message mailbox the read_mbox test uses.
inline void writeSampleMbox(const QString& path) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray mbox =
        "From alice@example.com Mon Jan  1 00:00:00 2024\n"
        "From: alice@example.com\n"
        "To: bob@example.com\n"
        "Subject: First message\n"
        "Date: Mon, 1 Jan 2024 00:00:00 +0000\n"
        "\n"
        "Body one.\n"
        "\n"
        "From carol@example.com Mon Jan  1 00:01:00 2024\n"
        "From: carol@example.com\n"
        "Subject: Second message\n"
        "\n"
        "Body two.\n";
    QCOMPARE(file.write(mbox), static_cast<qint64>(mbox.size()));
}

}  // namespace sak_test
