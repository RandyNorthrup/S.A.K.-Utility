// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// sak_provider_gateway as a headless tool family: the policy request it is judged by, what
// prepare() tells the permission judge and the card about a Win32 MCP tool (desktop control for
// every tool the gateway confirms, a read for the read-only allowlist, the plan's preview) and
// about a catalog read, what it refuses before the judge, that execute() runs a judged call
// without asking anyone, and that the old panel's in-call questions are asked only when its caller
// passes them. The Win32 MCP server is a stand-in catalog over a file that is never started: no
// call here reaches a server process (the handlers that could have one get no session pool).

#include "sak/ai/ai_lease_manager.h"
#include "sak/ai/ai_mcp_session_pool.h"
#include "sak/ai/ai_provider_gateway.h"
#include "sak/ai/ai_provider_gateway_tool_runner.h"
#include "sak/ai/ai_provider_registry.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/ai/tools/ai_gateway_tool_handler.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <functional>
#include <memory>
#include <utility>

using namespace sak::ai;

namespace {

constexpr int kSettleWaitMs = 10'000;
constexpr QLatin1StringView kGatewayTool{"sak_provider_gateway"};
constexpr QLatin1StringView kServerCommand{"tools/mcp/win32-mcp-server/server.exe"};
/// What callWin32Mcp says when no pool is wired: the call got past every question.
constexpr QLatin1StringView kReachedTheGateway{"Win32 MCP session pool is unavailable"};

AiToolCallContext contextFor(AiAccessMode mode) {
    AiToolCallContext context;
    context.access_mode = mode;
    context.session_policy = AiToolPolicy::MutatingRequiresLease;
    context.user_message = QStringLiteral("look at the open windows");
    return context;
}

QJsonObject win32Call(const QString& mcp_tool) {
    return QJsonObject{
        {QStringLiteral("operation"), QStringLiteral("win32_mcp_call")},
        {QStringLiteral("arguments"),
         QJsonObject{
             {QStringLiteral("tool_name"), mcp_tool},
             {QStringLiteral("tool_arguments"),
              QJsonObject{{QStringLiteral("ref"), QStringLiteral("e5")}}},
         }},
    };
}

QJsonObject providersCall() {
    return QJsonObject{{QStringLiteral("operation"), QStringLiteral("providers")}};
}

QString errorOf(const QJsonObject& result) {
    return result.value(QStringLiteral("error_message")).toString();
}

OpenAIFunctionCall gatewayCall(const QString& call_id, const QJsonObject& arguments) {
    OpenAIFunctionCall call;
    call.call_id = call_id;
    call.name = QString(kGatewayTool);
    call.arguments_json =
        QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
    return call;
}

/// An access mode as a data column (a plain int, so the column needs no registered type).
int modeColumn(AiAccessMode mode) {
    return static_cast<int>(mode);
}

AiPermissionSessionState sessionState() {
    AiPermissionSessionState state;
    state.unattended_confirmed = true;
    state.lease_manager_available = true;
    return state;
}

/// A catalog whose Win32 MCP server is a file nothing starts: an input tool of each kind, two
/// reads, the high-risk tool and one the gateway classifies nowhere.
class GatewayFixture {
public:
    GatewayFixture() {
        const QString command = QDir(m_root.path()).filePath(QString(kServerCommand));
        QDir().mkpath(QFileInfo(command).absolutePath());
        QFile file(command);
        m_ready = m_root.isValid() && file.open(QIODevice::WriteOnly) && file.write("stub") > 0;
    }

    [[nodiscard]] bool ready() const { return m_ready; }
    [[nodiscard]] QString serverPath() const {
        return QDir(m_root.path()).filePath(QString(kServerCommand));
    }

    [[nodiscard]] AiProviderRegistry registry() const {
        const QJsonObject provider{
            {QStringLiteral("id"), QStringLiteral("win32_mcp")},
            {QStringLiteral("transport"), QStringLiteral("stdio")},
            {QStringLiteral("command"), QString(kServerCommand)},
            {QStringLiteral("tools"),
             QJsonArray{
                 QStringLiteral("browser_click"),
                 QStringLiteral("type_text"),
                 QStringLiteral("clipboard_write"),
                 QStringLiteral("browser_extension_install"),
                 QStringLiteral("browser_snapshot"),
                 QStringLiteral("list_windows"),
                 QStringLiteral("close_window"),
                 QStringLiteral("mystery_tool"),
             }},
        };
        return AiProviderRegistry::withCatalogForTesting(
            m_root.path(), QJsonObject{{QStringLiteral("providers"), QJsonArray{provider}}});
    }

    /// The family on this catalog; @p pool may be null (then no Win32 MCP call can reach a
    /// server, and prepare() refuses one).
    [[nodiscard]] std::shared_ptr<AiGatewayToolHandler> handler(
        std::shared_ptr<AiMcpSessionPool> pool, std::function<void()> call_finished = {}) const {
        return std::make_shared<AiGatewayToolHandler>(AiGatewayToolHandler::Services{
            .mcp_pool = std::move(pool),
            .call_finished = std::move(call_finished),
            .registry = registry(),
        });
    }

    /// The preview the gateway plans for @p arguments: the line the old confirmation showed.
    [[nodiscard]] QString previewOf(const QJsonObject& arguments) const {
        const AiProviderGateway gateway(registry());
        QString error;
        const AiProviderGateway::Win32McpCallPlan plan = gateway.planWin32McpCall(arguments,
                                                                                  &error);
        return error.isEmpty() ? plan.preview : QString();
    }

private:
    QTemporaryDir m_root;
    bool m_ready{false};
};

/// The old panel's questions, scripted: each counts, records what it was shown and declines.
struct RecordingGate {
    int gate_calls{0};
    int confirms{0};
    int restore_offers{0};
    QString confirm_title;
    QString confirm_preview;
    bool confirm_risky{false};

    AiGatewayToolHandler::CallGate gate() {
        return [this](const AiToolCallContext&) {
            ++gate_calls;
            return AiProviderGatewayToolCallbacks{
                .confirm =
                    [this](const QString& title, const QString& preview, bool risky) {
                        ++confirms;
                        confirm_title = title;
                        confirm_preview = preview;
                        confirm_risky = risky;
                        return false;
                    },
                .offer_restore_point =
                    [this](const QString&, bool) {
                        ++restore_offers;
                        return false;
                    },
            };
        };
    }
};

}  // namespace

class TestAiGatewayToolHandler : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void answersToTheGatewayToolAndItsPolicyRequest() {
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        const auto handler = fixture.handler(nullptr);
        QCOMPARE(handler->toolNames(), QStringList{QString(kGatewayTool)});
        QVERIFY(!handler->hasSessionPool());

        QJsonObject shouted = win32Call(QStringLiteral("browser_click"));
        shouted.insert(QStringLiteral("operation"), QStringLiteral(" WIN32_MCP_CALL "));
        const AiToolCallRequest win32 = handler->policyRequest(QString(kGatewayTool), shouted);
        QCOMPARE(win32.tool_name, QString(kGatewayTool));
        QCOMPARE(win32.operation, QStringLiteral("win32_mcp_call"));
        QVERIFY(win32.command_preview.isEmpty());
        // The gateway asks for no administrator rights: no call leads to a UAC prompt.
        QVERIFY(!win32.requires_admin);

        const QJsonObject docs{
            {QStringLiteral("operation"), QStringLiteral("docs_query")},
            {QStringLiteral("provider_id"), QStringLiteral("docs")},
            {QStringLiteral("query"), QStringLiteral("QTimer")},
        };
        const AiToolCallRequest read = handler->policyRequest(QString(kGatewayTool), docs);
        QCOMPARE(read.operation, QStringLiteral("docs_query"));
        QCOMPARE(read.command_preview, QStringLiteral("QTimer"));
        QVERIFY(!read.requires_admin);
    }

    void prepareTellsTheJudgeWhatAWin32ToolDoes_data() {
        QTest::addColumn<QString>("mcp_tool");
        QTest::addColumn<bool>("desktop_control");
        QTest::addColumn<bool>("judged_as_read");
        QTest::newRow("browser input") << QStringLiteral("browser_click") << true << false;
        QTest::newRow("desktop input") << QStringLiteral("type_text") << true << false;
        QTest::newRow("clipboard write") << QStringLiteral("clipboard_write") << true << false;
        QTest::newRow("extension change")
            << QStringLiteral("browser_extension_install") << true << false;
        QTest::newRow("unclassified tool") << QStringLiteral("mystery_tool") << true << false;
        QTest::newRow("high-risk tool") << QStringLiteral("close_window") << false << false;
        QTest::newRow("browser read") << QStringLiteral("browser_snapshot") << false << true;
        QTest::newRow("desktop read") << QStringLiteral("list_windows") << false << true;
    }

    void prepareTellsTheJudgeWhatAWin32ToolDoes() {
        QFETCH(QString, mcp_tool);
        QFETCH(bool, desktop_control);
        QFETCH(bool, judged_as_read);
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(fixture.handler(std::make_shared<AiMcpSessionPool>())));

        const QJsonObject arguments = win32Call(mcp_tool);
        const AiToolPreparation preparation =
            runner.prepare(gatewayCall(QStringLiteral("g1"), arguments),
                           contextFor(AiAccessMode::AssistedFullAccess));
        QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
        const AiPermissionQuery& query = preparation.query;
        QCOMPARE(query.desktop_control, desktop_control);
        QCOMPARE(query.tool_class, judged_as_read ? AiToolClass::Read : AiToolClass::Edit);
        // No Win32 MCP tool is catastrophic to the gateway, and none needs a UAC prompt.
        QVERIFY(!query.policy_decision.catastrophic_change);
        QVERIFY(!query.needs_elevation);
        QVERIFY(preparation.mutating);
        const QString target = QStringLiteral("win32_mcp/") + mcp_tool;
        QCOMPARE(query.rule_key, target);
        QCOMPARE(preparation.subject.kind, QStringLiteral("mcp"));
        QCOMPARE(preparation.subject.tool_name.value_or(QString()), QString(kGatewayTool));
        QCOMPARE(preparation.subject.target.value_or(QString()), target);
        const QString preview = fixture.previewOf(arguments);
        QVERIFY(preview.contains(mcp_tool));
        QCOMPARE(preparation.subject.command.value_or(QString()), preview);

        // What the judge then decides is what the old in-call questions decided: Assisted asks
        // before desktop control and every edit and runs a read straight through; Unattended
        // refuses desktop control without a question and runs the rest.
        const AiPermissionJudgement assisted =
            AiPermissionEngine::judge(query, AiAccessMode::AssistedFullAccess, sessionState());
        QCOMPARE(assisted.verdict,
                 judged_as_read ? AiPermissionVerdict::Allow : AiPermissionVerdict::Ask);
        if (desktop_control) {
            QCOMPARE(assisted.settled_by, AiPermissionSettledBy::DesktopControl);
        }
        const AiPermissionJudgement unattended =
            AiPermissionEngine::judge(query, AiAccessMode::UnattendedFullAccess, sessionState());
        QCOMPARE(unattended.verdict,
                 desktop_control ? AiPermissionVerdict::Deny : AiPermissionVerdict::Allow);
        if (desktop_control) {
            QCOMPARE(unattended.reason, QString(kAiUnattendedDesktopControlRefusal));
        }
    }

    void prepareJudgesACatalogReadAsARead() {
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(fixture.handler(nullptr)));
        const QJsonObject status{
            {QStringLiteral("operation"), QStringLiteral("provider_status")},
            {QStringLiteral("provider_id"), QStringLiteral("win32_mcp")},
        };
        for (const QJsonObject& arguments : {providersCall(), status}) {
            const AiToolPreparation preparation =
                runner.prepare(gatewayCall(QStringLiteral("r1"), arguments),
                               contextFor(AiAccessMode::AssistedFullAccess));
            QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
            QCOMPARE(preparation.query.tool_class, AiToolClass::Read);
            QVERIFY(!preparation.query.desktop_control);
            QVERIFY(!preparation.query.policy_decision.catastrophic_change);
            QVERIFY(!preparation.mutating);
            QCOMPARE(preparation.subject.kind, QStringLiteral("mcp"));
            const AiPermissionJudgement judged = AiPermissionEngine::judge(
                preparation.query, AiAccessMode::AssistedFullAccess, sessionState());
            QCOMPARE(judged.verdict, AiPermissionVerdict::Allow);
        }
        const AiToolPreparation named = runner.prepare(gatewayCall(QStringLiteral("r2"), status),
                                                       contextFor(AiAccessMode::ChatAndResearch));
        QCOMPARE(named.subject.target.value_or(QString()), QStringLiteral("win32_mcp"));
    }

    void prepareRefusesWhatCannotRun_data() {
        QTest::addColumn<QJsonObject>("arguments");
        QTest::addColumn<QString>("expected");
        QTest::newRow("no operation")
            << QJsonObject{} << QStringLiteral("Provider gateway requires operation");
        QTest::newRow("unknown operation")
            << QJsonObject{{QStringLiteral("operation"), QStringLiteral("explode")}}
            << QStringLiteral("Unsupported provider gateway operation: explode");
        QTest::newRow("tool not in the manifest")
            << win32Call(QStringLiteral("format_disk"))
            << QStringLiteral("Win32 MCP tool is not in bundled provider manifest: format_disk");
        QTest::newRow("no tool name")
            << QJsonObject{{QStringLiteral("operation"), QStringLiteral("win32_mcp_call")}}
            << QStringLiteral("win32_mcp_call requires arguments.tool_name");
        QTest::newRow("arguments as a string")
            << QJsonObject{{QStringLiteral("operation"), QStringLiteral("win32_mcp_call")},
                           {QStringLiteral("arguments"),
                            QStringLiteral("{\"tool_name\":\"browser_click\"}")},}
            << QStringLiteral("win32_mcp_call arguments must be an object");
        QTest::newRow("status of no provider")
            << QJsonObject{{QStringLiteral("operation"), QStringLiteral("provider_status")}}
            << QStringLiteral("provider_status requires provider_id");
    }

    void prepareRefusesWhatCannotRun() {
        QFETCH(QJsonObject, arguments);
        QFETCH(QString, expected);
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        AiFamilyToolRunner runner;
        const auto handler = fixture.handler(std::make_shared<AiMcpSessionPool>());
        QVERIFY(runner.addHandler(handler));
        const AiToolPreparation preparation =
            runner.prepare(gatewayCall(QStringLiteral("x1"), arguments),
                           contextFor(AiAccessMode::AssistedFullAccess));
        QVERIFY2(preparation.refusal.contains(expected), qPrintable(preparation.refusal));
        // The panel's dispatcher refuses the same call on the same check.
        QVERIFY(!handler->availability(arguments).value(QStringLiteral("success")).toBool(true));
    }

    void prepareRefusesAWin32CallWithNoSessionPoolOrServer() {
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        AiToolPreparation no_pool;
        fixture.handler(nullptr)->prepare(QString(kGatewayTool),
                                          win32Call(QStringLiteral("list_windows")),
                                          contextFor(AiAccessMode::AssistedFullAccess),
                                          &no_pool);
        QVERIFY2(no_pool.refusal.contains(QStringLiteral("no session pool")),
                 qPrintable(no_pool.refusal));
        // A catalog read needs no pool.
        AiToolPreparation read;
        fixture.handler(nullptr)->prepare(QString(kGatewayTool),
                                          providersCall(),
                                          contextFor(AiAccessMode::AssistedFullAccess),
                                          &read);
        QVERIFY2(read.refusal.isEmpty(), qPrintable(read.refusal));

        // The server's file gone: refused before the judge, on the gateway's own reason.
        QVERIFY(QFile::remove(fixture.serverPath()));
        AiToolPreparation no_server;
        fixture.handler(std::make_shared<AiMcpSessionPool>())
            ->prepare(QString(kGatewayTool),
                      win32Call(QStringLiteral("list_windows")),
                      contextFor(AiAccessMode::AssistedFullAccess),
                      &no_server);
        QVERIFY(!no_server.refusal.isEmpty());
        QVERIFY(!no_server.refusal.contains(QStringLiteral("no session pool")));
    }

    void executeRunsAJudgedCallWithoutAsking_data() {
        QTest::addColumn<int>("mode_column");
        QTest::addColumn<QString>("mcp_tool");
        QTest::addColumn<QString>("expected");
        // The hard confirmation the panel asked for is the judge's question, answered already.
        QTest::newRow("assisted input")
            << modeColumn(AiAccessMode::AssistedFullAccess) << QStringLiteral("browser_click")
            << QString(kReachedTheGateway);
        QTest::newRow("assisted high-risk")
            << modeColumn(AiAccessMode::AssistedFullAccess) << QStringLiteral("close_window")
            << QString(kReachedTheGateway);
        // No per-call restore-point offer: the session's restore point is Unattended's own.
        QTest::newRow("unattended high-risk")
            << modeColumn(AiAccessMode::UnattendedFullAccess) << QStringLiteral("close_window")
            << QString(kReachedTheGateway);
        // Still refused without a question, should a call ever arrive unjudged.
        QTest::newRow("unattended input")
            << modeColumn(AiAccessMode::UnattendedFullAccess) << QStringLiteral("type_text")
            << QString(kAiUnattendedDesktopControlRefusal);
        QTest::newRow("chat") << modeColumn(AiAccessMode::ChatAndResearch)
                              << QStringLiteral("list_windows")
                              << QStringLiteral(
                                     "Win32 MCP local automation is disabled in Chat mode");
        QTest::newRow("invalid mode")
            << modeColumn(AiAccessMode::Invalid) << QStringLiteral("list_windows")
            << QStringLiteral("Provider gateway is disabled: invalid access mode");
    }

    void executeRunsAJudgedCallWithoutAsking() {
        QFETCH(int, mode_column);
        QFETCH(QString, mcp_tool);
        QFETCH(QString, expected);
        const auto mode = static_cast<AiAccessMode>(mode_column);
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        int finished = 0;
        // No pool: a call that gets past every question ends at the gateway's own pool check,
        // and no server process is ever started.
        const auto handler = fixture.handler(nullptr, [&finished] { ++finished; });
        const QJsonObject result = handler->execute(
            QString(kGatewayTool), contextFor(mode), win32Call(mcp_tool), AiToolPolicyDecision{});
        QVERIFY(!result.value(QStringLiteral("success")).toBool(true));
        QCOMPARE(errorOf(result), expected);
        QCOMPARE(finished, mode == AiAccessMode::Invalid ? 0 : 1);
    }

    void executeRunsACatalogRead() {
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        int finished = 0;
        const auto handler = fixture.handler(nullptr, [&finished] { ++finished; });
        const QJsonObject result = handler->execute(QString(kGatewayTool),
                                                    contextFor(AiAccessMode::AssistedFullAccess),
                                                    providersCall(),
                                                    AiToolPolicyDecision{});
        QVERIFY2(result.value(QStringLiteral("success")).toBool(), qPrintable(errorOf(result)));
        QCOMPARE(result.value(QStringLiteral("operation")).toString(), QStringLiteral("providers"));
        QCOMPARE(finished, 1);
    }

    void gateIsAskedOnlyWhenItsCallerPassesOne() {
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        const auto handler = fixture.handler(nullptr);
        RecordingGate recorded;
        const QJsonObject click = win32Call(QStringLiteral("browser_click"));

        // Assisted input: the hard confirmation, with the plan's preview, declined.
        const QJsonObject declined =
            handler->run(contextFor(AiAccessMode::AssistedFullAccess), click, recorded.gate());
        QCOMPARE(errorOf(declined), QStringLiteral("User declined Win32 MCP action"));
        QCOMPARE(recorded.gate_calls, 1);
        QCOMPARE(recorded.confirms, 1);
        QCOMPARE(recorded.confirm_title, QStringLiteral("Win32 MCP action"));
        QCOMPARE(recorded.confirm_preview, fixture.previewOf(click));

        // Assisted high-risk: the risk-flagged confirmation.
        const QJsonObject risky = handler->run(contextFor(AiAccessMode::AssistedFullAccess),
                                               win32Call(QStringLiteral("close_window")),
                                               recorded.gate());
        QCOMPARE(errorOf(risky), QStringLiteral("User declined Win32 MCP automation"));
        QCOMPARE(recorded.confirms, 2);
        QVERIFY(recorded.confirm_risky);

        // Unattended high-risk: the restore-point offer, declined.
        const QJsonObject no_restore = handler->run(contextFor(AiAccessMode::UnattendedFullAccess),
                                                    win32Call(QStringLiteral("close_window")),
                                                    recorded.gate());
        QCOMPARE(errorOf(no_restore),
                 QStringLiteral("Restore point handling cancelled Win32 MCP high-risk automation"));
        QCOMPARE(recorded.restore_offers, 1);

        // Unattended input: refused with no question at all, gate or not.
        const QJsonObject refused =
            handler->run(contextFor(AiAccessMode::UnattendedFullAccess), click, recorded.gate());
        QCOMPARE(errorOf(refused), QString(kAiUnattendedDesktopControlRefusal));
        QCOMPARE(recorded.confirms, 2);
        QCOMPARE(recorded.restore_offers, 1);

        // execute() is the judged and approved call: the same input asks nobody.
        const int gate_calls = recorded.gate_calls;
        const QJsonObject executed = handler->execute(QString(kGatewayTool),
                                                      contextFor(AiAccessMode::AssistedFullAccess),
                                                      click,
                                                      AiToolPolicyDecision{});
        QCOMPARE(errorOf(executed), QString(kReachedTheGateway));
        QCOMPARE(recorded.gate_calls, gate_calls);
        QCOMPARE(recorded.confirms, 2);
    }

    void aJudgedCallRunsThroughTheRunnerWithoutAsking() {
        GatewayFixture fixture;
        QVERIFY(fixture.ready());
        AiLeaseManager leases;
        AiFamilyToolRunner runner;
        runner.setLeaseManager(&leases);
        QVERIFY(runner.addHandler(fixture.handler(nullptr)));
        QList<AiToolSettlement> settled;
        connect(&runner,
                &IAiToolRunner::settled,
                this,
                [&settled](const AiToolSettlement& settlement) { settled.append(settlement); });

        AiToolRunRequest read;
        read.call = gatewayCall(QStringLiteral("t1"), providersCall());
        read.context = contextFor(AiAccessMode::AssistedFullAccess);
        QVERIFY(runner.run(read));
        QTRY_COMPARE_WITH_TIMEOUT(settled.size(), 1, kSettleWaitMs);
        QCOMPARE(settled.at(0).kind, AiToolSettlementKind::Output);
        QVERIFY2(!settled.at(0).tool_reported_failure, qPrintable(settled.at(0).failure_reason));

        // An input tool the judge approved: it runs to the gateway's own pool check (this
        // family has none), never to a question.
        AiToolRunRequest input;
        input.call = gatewayCall(QStringLiteral("t2"), win32Call(QStringLiteral("browser_click")));
        input.context = contextFor(AiAccessMode::AssistedFullAccess);
        QVERIFY(runner.run(input));
        QTRY_COMPARE_WITH_TIMEOUT(settled.size(), 2, kSettleWaitMs);
        QCOMPARE(settled.at(1).kind, AiToolSettlementKind::Output);
        QVERIFY(settled.at(1).tool_reported_failure);
        QCOMPARE(settled.at(1).failure_reason, QString(kReachedTheGateway));
        QVERIFY(settled.at(1).mutating);
    }
};

QTEST_GUILESS_MAIN(TestAiGatewayToolHandler)
#include "test_ai_gateway_tool_handler.moc"
