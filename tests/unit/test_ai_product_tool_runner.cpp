// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// makeProductToolRunner and AiToolServiceHost: the runner the chat session and the Workflows
// engine run every tool call through carries every headless family, wires the lease manager,
// and a family whose service is missing refuses plainly instead of the runner failing. The host
// owns one set of services without starting any helper process.

#include "sak/ai/tools/ai_product_tool_runner.h"
#include "sak/flow/flow_chat_runs.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

using namespace sak::ai;

namespace {

constexpr int kSettleWaitMs = 10'000;

/// A Workflows engine that refuses everything: enough for the runner to carry the family.
class RefusingFlowChatRuns final : public sak::flow::IFlowChatRuns {
public:
    [[nodiscard]] QList<sak::flow::FlowChatCatalogEntry> catalog() const override { return {}; }
    [[nodiscard]] std::expected<void, sak::flow::FlowChatRefusal> runFlow(
        const sak::flow::FlowChatRunRequest& /*request*/,
        sak::flow::IFlowChatSink* /*sink*/) override {
        return std::unexpected(sak::flow::FlowChatRefusal{});
    }
    [[nodiscard]] std::expected<void, sak::flow::FlowChatRefusal> flowStep(
        const sak::flow::FlowChatStepRequest& /*request*/) override {
        return std::unexpected(sak::flow::FlowChatRefusal{});
    }
    [[nodiscard]] std::expected<void, sak::flow::FlowChatRefusal> answerQuestion(
        const QString& /*chat_id*/, const AiQuestionSettledEvent& /*settled*/) override {
        return std::unexpected(sak::flow::FlowChatRefusal{});
    }
    void callAbandoned(const QString& /*chat_id*/,
                       const QString& /*call_id*/,
                       const QString& /*reason*/) override {}
    void cancelChat(const QString& /*chat_id*/, const QString& /*reason*/) override {}
};

}  // namespace

class TestAiProductToolRunner : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // run_workflow and flow_step ride with the Workflows engine's chat runs, and only then.
    void carriesTheWorkflowFamilyOnlyWithTheEnginesRuns() {
        const auto without = makeProductToolRunner(AiToolServices{});
        QVERIFY(without != nullptr);
        QVERIFY(!without->hasTool(QStringLiteral("run_workflow")));
        QVERIFY(!without->hasTool(QStringLiteral("flow_step")));
        RefusingFlowChatRuns runs;
        AiToolServices services;
        services.flow_runs = &runs;
        const auto with = makeProductToolRunner(services);
        QVERIFY(with != nullptr);
        QVERIFY(with->hasTool(QStringLiteral("run_workflow")));
        QVERIFY(with->hasTool(QStringLiteral("flow_step")));
    }

    void carriesEveryHeadlessFamily() {
        const auto runner = makeProductToolRunner(AiToolServices{});
        QVERIFY(runner != nullptr);
        for (const char* name : {
                 "sak_package_manager",
                 "sak_offline_downloader",
                 "download_file",
                 "run_powershell",
                 "run_cmd",
                 "run_process",
                 "sak_app_action",
                 "sak_skill",
                 "sak_session_search",
                 "take_screenshot",
                 "web_fetch",
                 "sak_provider_gateway",
                 "delegate_subagent",
             }) {
            QVERIFY2(runner->hasTool(QString::fromLatin1(name)), name);
        }
    }

    void aMissingServiceRefusesPlainly() {
        const auto runner = makeProductToolRunner(AiToolServices{});
        QVERIFY(runner != nullptr);
        QList<AiToolSettlement> settled;
        connect(runner.get(),
                &IAiToolRunner::settled,
                this,
                [&settled](const AiToolSettlement& settlement) { settled.append(settlement); });
        AiToolRunRequest request;
        request.call.call_id = QStringLiteral("c1");
        request.call.name = QStringLiteral("sak_skill");
        request.call.arguments_json = QStringLiteral("{\"operation\":\"list\"}");
        request.context.access_mode = AiAccessMode::AssistedFullAccess;
        request.context.session_policy = AiToolPolicy::ReadOnlyPc;
        QVERIFY(runner->run(request));
        QTRY_COMPARE_WITH_TIMEOUT(settled.size(), 1, kSettleWaitMs);
        QVERIFY(settled.first().kind == AiToolSettlementKind::Output ||
                settled.first().kind == AiToolSettlementKind::Error);
        QVERIFY(settled.first().kind == AiToolSettlementKind::Error ||
                settled.first().tool_reported_failure);
        QVERIFY(!settled.first().output.output.isEmpty());
    }

    void theHostOwnsOneSetOfServices() {
        AiToolServiceHost host(nullptr, {});
        const AiToolServices services = host.services();
        QVERIFY(services.leases != nullptr);
        QVERIFY(services.chocolatey != nullptr);
        QVERIFY(services.package_lists != nullptr);
        QVERIFY(services.elevation != nullptr);
        QVERIFY(services.elevation_holds != nullptr);
        QVERIFY(services.app_actions != nullptr);
        QVERIFY(services.app_action_registry != nullptr);
        QVERIFY(services.skills != nullptr);
        QVERIFY(services.offline_running != nullptr);
        QCOMPARE(services.elevation_holds->holderCount(), 0);
        const auto runner = makeProductToolRunner(services);
        QVERIFY(runner != nullptr);
    }
};

QTEST_GUILESS_MAIN(TestAiProductToolRunner)
#include "test_ai_product_tool_runner.moc"
