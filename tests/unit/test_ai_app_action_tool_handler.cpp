// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// sak_app_action as a headless tool family: what prepare() refuses and what it tells the judge and
// the card about the action (its class, the catastrophic confirmation, the UAC prompt, the
// confirmation preview), that the in-call gate is asked only when its caller passes one, the
// catalog listing, an unknown operation, Stop reaching a running action, and a read-only action
// run end to end through AiFamilyToolRunner with its staged output published into the chat. Every
// action here is a probe registered by the test; none touches the PC. The family's full behavior
// (moved here unchanged from the AI panel) is also covered through the panel's tool-dispatch suite
// until phase F.

#include "sak/ai/ai_cancellation_token.h"
#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_lease_manager.h"
#include "sak/ai/tools/ai_app_action_tool_handler.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/app_action_registry.h"
#include "sak/app_action_service.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest/QtTest>

#include <memory>
#include <optional>

using namespace sak;
using namespace sak::ai;

namespace {

constexpr int kSettleWaitMs = 10'000;
/// How long the Stop probe waits for the cancel check before it reports that Stop never came.
constexpr int kStopProbeCeilingMs = 10'000;
constexpr int kStopProbePollMs = 5;
/// One item over what a human can review in one catastrophic confirmation.
constexpr int kOverReviewableItems = 101;
constexpr qint64 kProbeBytes = 5;

AiToolCallContext assistedContext() {
    AiToolCallContext context;
    context.access_mode = AiAccessMode::AssistedFullAccess;
    context.session_policy = AiToolPolicy::MutatingRequiresLease;
    context.user_message = QStringLiteral("check this PC");
    return context;
}

QString errorOf(const QJsonObject& result) {
    return result.value(QStringLiteral("error_message")).toString();
}

QJsonObject runArguments(const QString& action_id,
                         const QJsonValue& action_args = QJsonValue(QJsonValue::Undefined)) {
    QJsonObject arguments{
        {QStringLiteral("operation"), QStringLiteral("run")},
        {QStringLiteral("action_id"), action_id},
    };
    if (!action_args.isUndefined()) {
        arguments.insert(QStringLiteral("arguments"), action_args);
    }
    return arguments;
}

OpenAIFunctionCall appActionCall(const QString& call_id, const QJsonObject& arguments) {
    OpenAIFunctionCall call;
    call.call_id = call_id;
    call.name = QStringLiteral("sak_app_action");
    call.arguments_json =
        QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
    return call;
}

AppActionDescriptor readOnlyDescriptor(const QString& id) {
    AppActionDescriptor descriptor;
    descriptor.id = id;
    descriptor.title = QStringLiteral("Read-only probe");
    descriptor.category = QStringLiteral("diagnostics");
    descriptor.read_only = true;
    return descriptor;
}

AppActionDescriptor riskyDescriptor(const QString& id, bool requires_admin, bool catastrophic) {
    AppActionDescriptor descriptor;
    descriptor.id = id;
    descriptor.title = QStringLiteral("Risky probe");
    descriptor.category = QStringLiteral("disk");
    descriptor.mutating = true;
    descriptor.destructive = catastrophic;
    descriptor.requires_admin = requires_admin;
    descriptor.catastrophic = catastrophic;
    return descriptor;
}

AppActionResult probeRan(const QJsonObject&) {
    return AppActionResult{true, QStringLiteral("probe ran"), {}};
}

/// The service, the registry and the family over both, as the panel builds them.
class AppActionFixture {
public:
    AppActionFixture()
        : m_handler(std::make_shared<AiAppActionToolHandler>(
              AiAppActionToolHandler::Services{.service = &m_service, .registry = &m_registry})) {}

    AppActionRegistry& registry() { return m_registry; }
    const AppActionService& service() const { return m_service; }
    const AiAppActionToolHandler& handler() const { return *m_handler; }
    std::shared_ptr<const AiAppActionToolHandler> shared() const { return m_handler; }

private:
    AppActionService m_service{nullptr};
    AppActionRegistry m_registry;
    std::shared_ptr<AiAppActionToolHandler> m_handler;
};

AiToolPreparation prepared(const AiAppActionToolHandler& handler, const QJsonObject& arguments) {
    AiToolPreparation preparation;
    handler.prepare(QStringLiteral("sak_app_action"), arguments, assistedContext(), &preparation);
    return preparation;
}

}  // namespace

class TestAiAppActionToolHandler : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void refusesWithoutItsService() {
        const AiAppActionToolHandler missing(AiAppActionToolHandler::Services{});
        QVERIFY(!missing.available());
        QCOMPARE(missing.toolNames(), QStringList{QStringLiteral("sak_app_action")});
        QVERIFY(errorOf(missing.run(assistedContext(), {}, {}))
                    .contains(QStringLiteral("App action service is not available")));
        QVERIFY(prepared(missing, runArguments(QStringLiteral("test.any")))
                    .refusal.contains(QStringLiteral("App action service is not available")));
    }

    void listReturnsTheCatalogAndIsTheDefault() {
        AppActionFixture fixture;
        QVERIFY(fixture.registry().registerAction(readOnlyDescriptor(QStringLiteral("test.a")),
                                                  probeRan));
        for (const QJsonObject& arguments : {
                 QJsonObject{},
                 QJsonObject{{QStringLiteral("operation"), QStringLiteral(" LIST ")}},
             }) {
            const QJsonObject result = fixture.handler().run(assistedContext(), arguments, {});
            QVERIFY(result.value(QStringLiteral("success")).toBool());
            QCOMPARE(result.value(QStringLiteral("operation")).toString(), QStringLiteral("list"));
            QCOMPARE(result.value(QStringLiteral("action_count")).toInt(), 1);
            QVERIFY(prepared(fixture.handler(), arguments).refusal.isEmpty());
            // An omitted operation is judged as the read it is.
            QCOMPARE(fixture.handler()
                         .policyRequest(QStringLiteral("sak_app_action"), arguments)
                         .operation,
                     QStringLiteral("list"));
        }
    }

    void unknownOperationIsRefused() {
        AppActionFixture fixture;
        const QJsonObject arguments{{QStringLiteral("operation"), QStringLiteral("explode")}};
        const QJsonObject result = fixture.handler().run(assistedContext(), arguments, {});
        QCOMPARE(result.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("invalid_operation"));
        QCOMPARE(prepared(fixture.handler(), arguments).refusal, errorOf(result));
        QVERIFY(errorOf(result).contains(QStringLiteral("explode")));
    }

    void prepareRefusesWhatCannotRun_data() {
        QTest::addColumn<QJsonObject>("arguments");
        QTest::addColumn<QString>("expected");
        QTest::newRow("unknown action")
            << runArguments(QStringLiteral("test.does_not_exist"))
            << QStringLiteral("Unknown app action: test.does_not_exist");
        QTest::newRow("wrong-typed arguments")
            << runArguments(QStringLiteral("test.catastrophic"), QJsonValue(1))
            << QStringLiteral("arguments must be a JSON object");
        QTest::newRow("unparsable arguments")
            << runArguments(QStringLiteral("test.catastrophic"), QStringLiteral("{not json"))
            << QStringLiteral("arguments must be a JSON object");
        QJsonArray items;
        for (int i = 0; i < kOverReviewableItems; ++i) {
            items.append(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("file")},
                {QStringLiteral("path"), QStringLiteral("C:/x/%1").arg(i)},
            });
        }
        QTest::newRow("catastrophic batch too large to review")
            << runArguments(QStringLiteral("test.catastrophic"),
                            QJsonObject{{QStringLiteral("items"), items}})
            << QStringLiteral("more than the 100 a human can review");
    }

    void prepareRefusesWhatCannotRun() {
        QFETCH(QJsonObject, arguments);
        QFETCH(QString, expected);
        AppActionFixture fixture;
        QVERIFY(fixture.registry().registerAction(
            riskyDescriptor(QStringLiteral("test.catastrophic"), false, true), probeRan));
        const QString refusal = prepared(fixture.handler(), arguments).refusal;
        QVERIFY2(refusal.contains(expected), qPrintable(refusal));
        // The same check refuses the run itself, so nothing reaches the action.
        QVERIFY(
            errorOf(fixture.handler().run(assistedContext(), arguments, {})).contains(expected));
    }

    void prepareTellsTheJudgeWhatTheActionIs() {
        AppActionFixture fixture;
        const AppActionDescriptor admin =
            riskyDescriptor(QStringLiteral("test.admin_wipe"), true, true);
        QVERIFY(fixture.registry().registerAction(admin, probeRan));
        QVERIFY(fixture.registry().registerAction(readOnlyDescriptor(QStringLiteral("test.read")),
                                                  probeRan));
        AiFamilyToolRunner runner;
        QVERIFY(runner.addHandler(fixture.shared()));

        const QJsonObject wipe_args{{QStringLiteral("disk_number"), QStringLiteral("2")}};
        const OpenAIFunctionCall wipe = appActionCall(QStringLiteral("c1"),
                                                      runArguments(admin.id, wipe_args));
        const AiToolPreparation preparation = runner.prepare(wipe, assistedContext());
        QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
        QVERIFY(preparation.query.policy_decision.catastrophic_change);
        QVERIFY(preparation.query.needs_elevation);
        QVERIFY(preparation.query.tool_class != AiToolClass::Read);
        QVERIFY(preparation.mutating);
        QCOMPARE(preparation.subject.kind, QStringLiteral("app_action"));
        QCOMPARE(preparation.subject.target.value_or(QString()), admin.id);
        bool too_large = true;
        const QString detail = AiAppActionToolHandler::confirmDetail(admin, wipe_args, &too_large);
        QVERIFY(!too_large);
        QCOMPARE(preparation.subject.command.value_or(QString()),
                 AiAppActionToolHandler::runPreview(admin, detail));
        QVERIFY(preparation.subject.command->contains(QStringLiteral("(requires administrator)")));
        QVERIFY(preparation.subject.command->contains(QStringLiteral("disk_number = \"2\"")));

        // Inside an elevated S.A.K. the same action leads to no UAC prompt.
        runner.setHostElevated(true);
        QVERIFY(!runner.prepare(wipe, assistedContext()).query.needs_elevation);

        // A read-only action with no risk flag is judged as a read.
        const AiToolPreparation read = runner.prepare(
            appActionCall(QStringLiteral("c2"), runArguments(QStringLiteral("test.read"))),
            assistedContext());
        QVERIFY(read.refusal.isEmpty());
        QCOMPARE(read.query.tool_class, AiToolClass::Read);
        QVERIFY(!read.query.policy_decision.catastrophic_change);
        QVERIFY(!read.query.needs_elevation);
    }

    void gateIsAskedOnlyWhenItsCallerPassesOne() {
        AppActionFixture fixture;
        int ran = 0;
        QVERIFY(fixture.registry().registerAction(
            riskyDescriptor(QStringLiteral("test.change"), false, false),
            [&ran](const QJsonObject&) {
                ++ran;
                return AppActionResult{true, QStringLiteral("changed"), {}};
            }));
        int asked = 0;
        QString asked_detail;
        const AiAppActionToolHandler::RunGate refuse =
            [&asked, &asked_detail](const AiToolCallContext&,
                                    const AppActionDescriptor& descriptor,
                                    const QString& detail) -> std::optional<QJsonObject> {
            ++asked;
            asked_detail = detail;
            return QJsonObject{
                {QStringLiteral("success"), false},
                {QStringLiteral("error_message"), QStringLiteral("declined %1").arg(descriptor.id)},
            };
        };
        const QJsonObject args{{QStringLiteral("target"), QStringLiteral("x")}};

        // The gate's refusal is the call's result and the action never runs.
        const QJsonObject refused = fixture.handler().run(
            assistedContext(), runArguments(QStringLiteral("test.change"), args), refuse);
        QCOMPARE(errorOf(refused), QStringLiteral("declined test.change"));
        QCOMPARE(asked, 1);
        QCOMPARE(asked_detail, QStringLiteral("target = \"x\""));
        QCOMPARE(ran, 0);

        // Nothing the family cannot run reaches the gate.
        (void)fixture.handler().run(assistedContext(),
                                    runArguments(QStringLiteral("test.missing")),
                                    refuse);
        QCOMPARE(asked, 1);

        // execute() is the judged and approved call: it asks nobody and runs the action.
        const QJsonObject executed =
            fixture.handler().execute(QStringLiteral("sak_app_action"),
                                      assistedContext(),
                                      runArguments(QStringLiteral("test.change"), args),
                                      AiToolPolicyDecision{});
        QVERIFY2(executed.value(QStringLiteral("success")).toBool(), qPrintable(errorOf(executed)));
        QCOMPARE(executed.value(QStringLiteral("action_id")).toString(),
                 QStringLiteral("test.change"));
        QCOMPARE(asked, 1);
        QCOMPARE(ran, 1);
    }

    void confirmDetailShowsEveryTargetVisibly() {
        const AppActionDescriptor catastrophic =
            riskyDescriptor(QStringLiteral("test.catastrophic"), false, true);
        bool too_large = true;
        const QString spoofed = AiAppActionToolHandler::confirmDetail(
            catastrophic,
            QJsonObject{{QStringLiteral("path"), QStringLiteral("C:/safe\u202Eexe.txt\nnext")}},
            &too_large);
        QVERIFY(!too_large);
        QVERIFY2(spoofed.contains(QStringLiteral("<U+202E>")), qPrintable(spoofed));
        QVERIFY(spoofed.contains(QStringLiteral("<LF>")));

        const QString batch = AiAppActionToolHandler::confirmDetail(
            catastrophic,
            QJsonObject{
                {QStringLiteral("use_recycle_bin"), false},
                {QStringLiteral("items"),
                 QJsonArray{
                     QJsonObject{
                         {QStringLiteral("type"), QStringLiteral("service")},
                         {QStringLiteral("path"), QStringLiteral("Svc")},
                     },
                 }},
            },
            &too_large);
        QVERIFY(!too_large);
        QVERIFY(batch.contains(QStringLiteral("PERMANENT deletion")));
        QVERIFY(batch.contains(QStringLiteral("1 item (registry/service/task/firewall)")));
        QVERIFY(batch.contains(QStringLiteral("1. [service] \"Svc\"")));
        QVERIFY(batch.contains(QStringLiteral("use_recycle_bin = \"false\"")));

        QVERIFY(AiAppActionToolHandler::isUngatedReadOnly(readOnlyDescriptor(QStringLiteral("r"))));
        AppActionDescriptor flagged = readOnlyDescriptor(QStringLiteral("r"));
        flagged.requires_admin = true;
        QVERIFY(!AiAppActionToolHandler::isUngatedReadOnly(flagged));
        QVERIFY(!AiAppActionToolHandler::isUngatedReadOnly(AppActionDescriptor{}));
    }

    void stopReachesARunningAction() {
        AppActionFixture fixture;
        QVERIFY(fixture.registry().registerCancellableAction(
            readOnlyDescriptor(QStringLiteral("test.waits_for_stop")),
            [](const QJsonObject&, const AppActionCancelCheck& should_cancel) {
                QElapsedTimer waited;
                waited.start();
                while (!(should_cancel && should_cancel())) {
                    if (waited.elapsed() > kStopProbeCeilingMs) {
                        return AppActionResult{
                            false,
                            QStringLiteral("Stop never reached the probe"),
                            {},
                        };
                    }
                    QThread::msleep(kStopProbePollMs);
                }
                return appActionCancelledResult();
            }));
        AiToolCallContext context = assistedContext();
        context.cancel_token = CancellationToken::createRoot(QStringLiteral("app-action-stop"));
        context.cancel_token.cancel(QStringLiteral("user_cancelled"));
        const QJsonObject result =
            fixture.handler().execute(QStringLiteral("sak_app_action"),
                                      context,
                                      runArguments(QStringLiteral("test.waits_for_stop")),
                                      AiToolPolicyDecision{});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 appActionCancelledResult().message);
    }

    void readOnlyActionRunsThroughTheProductRunner() {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        ConversationStore store(root.path());
        QString error;
        QVERIFY2(store.startSession(QStringLiteral("App action family"), &error),
                 qPrintable(error));

        AppActionFixture fixture;
        QString staging_seen;
        QVERIFY(fixture.registry().registerAction(
            readOnlyDescriptor(QStringLiteral("test.writes_output")),
            [service = &fixture.service(), &staging_seen](const QJsonObject&) {
                staging_seen = service->outputDirectory();
                const QString staged = QDir(staging_seen).filePath(QStringLiteral("probe.txt"));
                QFile file(staged);
                if (staging_seen.isEmpty() || !file.open(QIODevice::WriteOnly) ||
                    file.write("probe") != kProbeBytes || !file.flush()) {
                    return AppActionResult{false, QStringLiteral("probe staging failed"), {}};
                }
                return AppActionResult{
                    true,
                    QStringLiteral("written"),
                    QJsonObject{{QStringLiteral("output_path"), staged}},
                };
            }));

        AiLeaseManager leases;
        AiFamilyToolRunner runner;
        runner.setLeaseManager(&leases);
        QVERIFY(runner.addHandler(fixture.shared()));
        QList<AiToolSettlement> settled;
        connect(&runner,
                &IAiToolRunner::settled,
                this,
                [&settled](const AiToolSettlement& settlement) { settled.append(settlement); });

        AiToolRunRequest request;
        request.call =
            appActionCall(QStringLiteral("a1"),
                          runArguments(QStringLiteral("test.writes_output"), QStringLiteral("{}")));
        request.context = assistedContext();
        request.context.session_store = store.sessionSnapshot();
        request.context.session_id = store.currentSessionId();
        const AiToolPreparation preparation = runner.prepare(request.call, request.context);
        QVERIFY2(preparation.refusal.isEmpty(), qPrintable(preparation.refusal));
        QCOMPARE(preparation.query.tool_class, AiToolClass::Read);
        QVERIFY(runner.run(request));
        QTRY_COMPARE_WITH_TIMEOUT(settled.size(), 1, kSettleWaitMs);

        const AiToolSettlement& settlement = settled.first();
        QCOMPARE(settlement.kind, AiToolSettlementKind::Output);
        QVERIFY2(!settlement.tool_reported_failure, qPrintable(settlement.failure_reason));
        const QJsonObject result =
            QJsonDocument::fromJson(settlement.output.output.toUtf8()).object();
        const QString published = result.value(QStringLiteral("data"))
                                      .toObject()
                                      .value(QStringLiteral("output_path"))
                                      .toString();
        QVERIFY2(published.contains(QStringLiteral("/artifacts/")), qPrintable(published));
        QFile published_file(published);
        QVERIFY(published_file.open(QIODevice::ReadOnly));
        QCOMPARE(published_file.readAll(), QByteArray("probe"));
        // The staging folder was the call's own and went with it.
        QVERIFY(!staging_seen.isEmpty());
        QVERIFY(!QFileInfo::exists(staging_seen));
        QCOMPARE(fixture.service().outputDirectory(), QString());
    }
};

QTEST_GUILESS_MAIN(TestAiAppActionToolHandler)
#include "test_ai_app_action_tool_handler.moc"
