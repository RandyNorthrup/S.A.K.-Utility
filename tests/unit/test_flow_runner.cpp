// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/agent/ai_transcript_item.h"
#include "sak/flow/flow_chat_runs_service.h"
#include "sak/flow/flow_goto.h"
#include "sak/flow/flow_run_store.h"
#include "sak/flow/flow_runner.h"
#include "sak/flow/flow_substitution.h"

#include "flow_test_support.h"

#include <QDir>
#include <QHash>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QTest>

#include <functional>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

/// A host that records what the runner asks of it; the test plays the policy and the person.
class FakeHost final : public IFlowRunHost {
public:
    QVector<FlowActionRequest> judged;
    QVector<FlowActionRequest> ran;
    QStringList cancelled;
    QVector<FlowQuestion> asked;
    std::function<FlowVerdict(const FlowActionRequest&)> verdict;

    FlowVerdict judge(const FlowActionRequest& request) override {
        judged.append(request);
        if (verdict) {
            return verdict(request);
        }
        return {FlowVerdict::Decision::Allow, QStringLiteral("read_only"), false, {}};
    }
    void run(const FlowActionRequest& request) override { ran.append(request); }
    void cancel(const QString& request_id) override { cancelled.append(request_id); }
    std::expected<void, QString> verifyPin(const FlowActionRequest&,
                                           const QJsonObject& pin) override {
        pins.append(pin);
        return pin_error.isEmpty() ? std::expected<void, QString>() : std::unexpected(pin_error);
    }
    QVector<QJsonObject> pins;
    QString pin_error;
    void ask(const FlowQuestion& question) override { asked.append(question); }
};

FlowActionResult succeeded(const QJsonObject& fields = {}) {
    FlowActionResult result;
    result.success = true;
    result.exit_code = 0;
    result.summary = QStringLiteral("ok");
    result.output_sha256 = QStringLiteral("ab12");
    result.fields = fields;
    return result;
}

FlowActionResult failedWith(const QString& error) {
    FlowActionResult result;
    result.exit_code = 1;
    result.error = error;
    return result;
}

FlowDoc docOf(const QJsonObject& flow, const QString& id = QStringLiteral("disk-check")) {
    return FlowDoc::fromJson(id, flow, {});
}

/// The element at @p index, or a default one. A mutant that stops the runner short must fail an
/// assertion, never crash the test program: a crash is not a caught mutant.
template <typename T>
T at(const QList<T>& list, qsizetype index) {
    return index >= 0 && index < list.size() ? list.at(index) : T{};
}

/// The last element, or a default one (see at()).
template <typename T>
T lastOf(const QList<T>& list) {
    return list.isEmpty() ? T{} : list.last();
}

struct Harness {
    FakeHost host;
    QVector<FlowRun> saved;
    FlowRunner runner{&host, [this](const FlowRun& run) -> std::expected<void, QString> {
                          saved.append(run);
                          return {};
                      }};

    void start(const QJsonObject& flow, FlowRunMode mode, const QJsonObject& inputs = {}) {
        FlowRunStart start;
        start.run_id = QStringLiteral("20261119-221400-0a1b2c3d");
        start.mode = mode;
        start.inputs = inputs;
        QVERIFY(runner.start(docOf(flow), start).has_value());
    }
    const FlowRunItem& item(const QString& id) const {
        static const FlowRunItem kNone;
        const FlowRunItem* found = runner.run().item(id);
        return found != nullptr ? *found : kNone;
    }
    FlowQuestion lastQuestion() const { return lastOf(host.asked); }
    std::expected<void, QString> reply(const QString& choice, const QString& text) {
        return runner.answer({lastQuestion().question_id, choice, text});
    }
};

QJsonObject flowWithAlways() {
    QJsonObject cleanup = actionStep(
        QStringLiteral("cleanup"), QStringLiteral("Get-ChildItem"), QStringLiteral("read_only"), 2);
    cleanup.insert(QStringLiteral("always"), true);
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            actionStep(QStringLiteral("scan"),
                       QStringLiteral("Get-Volume"),
                       QStringLiteral("read_only"),
                       1),
            cleanup,
            node(QStringLiteral("report"), QStringLiteral("output"), QStringLiteral("Report"), 3)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                   edge(QStringLiteral("scan"), QStringLiteral("cleanup")),
                   edge(QStringLiteral("cleanup"), QStringLiteral("report"))});
}

QJsonObject gatedFlow() {
    QJsonObject gate = node(QStringLiteral("gate"),
                            QStringLiteral("decision"),
                            QStringLiteral("Did the scan pass?"),
                            2);
    gate.insert(QStringLiteral("decide"), QStringLiteral("result:scan"));
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            actionStep(QStringLiteral("scan"),
                       QStringLiteral("Get-Volume"),
                       QStringLiteral("read_only"),
                       1),
            gate,
            node(QStringLiteral("good"), QStringLiteral("output"), QStringLiteral("Healthy"), 3),
            node(QStringLiteral("bad"), QStringLiteral("output"), QStringLiteral("Failing"), 4)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                   edge(QStringLiteral("scan"), QStringLiteral("gate")),
                   edge(QStringLiteral("gate"),
                        QStringLiteral("good"),
                        QStringLiteral("flow"),
                        QStringLiteral("succeeded")),
                   edge(QStringLiteral("gate"),
                        QStringLiteral("bad"),
                        QStringLiteral("flow"),
                        QStringLiteral("otherwise"))});
}

QJsonObject withScanCommand(const QString& command, const QString& risk) {
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.replace(1, actionStep(QStringLiteral("scan"), command, risk, 1));
    flow.insert(QStringLiteral("nodes"), nodes);
    return flow;
}

/// The decommission shape: a disk named by number, model and size; a catastrophic wipe pinned to
/// it.
QJsonObject wipeFlow() {
    QJsonObject wipe =
        node(QStringLiteral("wipe"), QStringLiteral("step"), QStringLiteral("Wipe the disk"), 1);
    wipe.insert(
        QStringLiteral("action"),
        QJsonObject{
            {QStringLiteral("tool"), QStringLiteral("sak_app_action")},
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("args"),
             QJsonObject{{QStringLiteral("id"), QStringLiteral("partition.apply_operation")},
                         {QStringLiteral("args"),
                          QJsonObject{{QStringLiteral("operation"), QStringLiteral("wipe_disk")},
                                      {QStringLiteral("disk_number"),
                                       QStringLiteral("${disk_number}")}}}}}});
    wipe.insert(QStringLiteral("risk"), QStringLiteral("catastrophic"));
    wipe.insert(QStringLiteral("pin"),
                QJsonObject{{QStringLiteral("disk_number"), QStringLiteral("${disk_number}")},
                            {QStringLiteral("model"), QStringLiteral("${disk_model}")},
                            {QStringLiteral("size_bytes"), QStringLiteral("${disk_size}")}});
    QJsonObject flow = flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            wipe,
            node(QStringLiteral("report"), QStringLiteral("output"), QStringLiteral("Report"), 2)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("wipe")),
                   edge(QStringLiteral("wipe"), QStringLiteral("report"))});
    const auto input = [](const char* id, const char* type) {
        return QJsonObject{{QStringLiteral("id"), QLatin1String(id)},
                           {QStringLiteral("label"), QLatin1String(id)},
                           {QStringLiteral("type"), QLatin1String(type)},
                           {QStringLiteral("required"), true}};
    };
    flow.insert(QStringLiteral("inputs"),
                QJsonArray{input("disk_number", "number"),
                           input("disk_model", "text"),
                           input("disk_size", "number")});
    return flow;
}

const QJsonObject kDisk{{QStringLiteral("disk_number"), QStringLiteral("3")},
                        {QStringLiteral("disk_model"), QStringLiteral("Samsung T7")},
                        {QStringLiteral("disk_size"), QStringLiteral("1000204886016")}};

}  // namespace

/// A downloader step whose packages are one item per entry of the list input package_ids.
FlowNode bundleStep() {
    FlowNode node;
    node.id = QStringLiteral("build-bundle");
    node.action = FlowAction{
        .tool = QStringLiteral("sak_offline_downloader"),
        .operation = QStringLiteral("build_bundle"),
        .args = QJsonObject{{QStringLiteral("packages"),
                             QJsonArray{QJsonObject{
                                 {QStringLiteral("package_id"), QStringLiteral("${package_ids}")},
                                 {QStringLiteral("version"), QString()},
                             }}}},
    };
    return node;
}

QVector<FlowInput> listInput(const QString& type) {
    return {FlowInput{.id = QStringLiteral("package_ids"),
                      .label = QStringLiteral("Packages"),
                      .type = type,
                      .required = true,
                      .choices = {}}};
}

/// The package ids the bundle step is given when package_ids is @p value.
FlowSubstitution bundleWith(const QJsonValue& value, const QString& type = QStringLiteral("list")) {
    FlowRun run;
    run.run_id = QStringLiteral("20261124-120000-00000000");
    run.inputs.insert(QStringLiteral("package_ids"), value);
    return substituteFlowStep(bundleStep(), run, listInput(type));
}

QStringList packageIdsOf(const FlowSubstitution& filled) {
    QStringList ids;
    for (const QJsonValue item : filled.args.value(QStringLiteral("packages")).toArray()) {
        ids.append(item.toObject().value(QStringLiteral("package_id")).toString());
        if (item.toObject().value(QStringLiteral("version")) != QJsonValue(QString())) {
            ids.append(QStringLiteral("(version lost)"));
        }
    }
    return ids;
}

class FlowRunnerTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void unattendedRunsActionsWithoutAsking();
    void finishIsRefusedWhileAStepIsOpen();
    void emptyEvidenceIsRefused();
    void assistedAsksBeforeEveryCommandAndNeverOffersAlways();
    void approvalIsJudgedAgainBeforeItRuns();
    void declinedActionIsSkipped();
    void unattendedRefusesACatastrophicStepWithANotice();
    void policyRefusalNeverReachesTheRunner();
    void branchNotTakenIsSkipped();
    void failureHandledByADecisionContinues();
    void alwaysStepRunsAfterACancel();
    void aCanceledRunReadsAsCanceledToTheChat();
    void missingValueRefusesTheStep();
    void requiredInputsAreAskedFirstAndQuoted();
    void resultFieldsFeedLaterSteps();
    void resumeMarksAnInterruptedStepFailed();
    void abandonNeedsAReason();
    void runSealDetectsAnEdit();
    void runStoreSavesAndLoads();
    void pinnedStepIsCheckedBeforeItRuns();
    void pinMismatchRefusesTheStepAndStops();
    void unattendedNeverReachesAPinnedCatastrophicStep();
    void numberInputMustBeAWholeNumber();
    void failedCheckStopsTheRun();
    void gotoPullsInTheOpenedWorkflow();
    void gotoLoopIsRefused();
    void listInputExpandsIntoOneItemPerEntry();
    void listInputWithNoEntryRefusesTheStep();
    void nonListInputIsNeverExpanded();
};

void FlowRunnerTests::unattendedRunsActionsWithoutAsking() {
    Harness h;
    h.start(minimalFlow(), FlowRunMode::Unattended);
    QCOMPARE(h.host.ran.size(), 1);
    QVERIFY(h.host.asked.isEmpty());
    QCOMPARE(at(h.host.ran, 0).args.value(QStringLiteral("command")).toString(),
             QStringLiteral("Get-Volume"));
    h.runner.actionFinished(at(h.host.ran, 0).request_id, succeeded());
    QCOMPARE(h.item(QStringLiteral("scan")).status, FlowItemStatus::Done);
    QVERIFY(h.item(QStringLiteral("scan")).evidence.contains(QStringLiteral("exit code 0")));
    QCOMPARE(h.lastQuestion().kind, FlowQuestion::Kind::Evidence);
    QVERIFY(
        h.reply(QStringLiteral("done"), QStringLiteral("Report saved as disk.txt")).has_value());
    QVERIFY(h.runner.finish().has_value());
    QCOMPARE(h.runner.run().state, FlowRunState::Finished);
    QVERIFY(!h.saved.isEmpty());
}

void FlowRunnerTests::finishIsRefusedWhileAStepIsOpen() {
    Harness h;
    h.start(minimalFlow(), FlowRunMode::Unattended);
    QVERIFY(!h.runner.finish().has_value());
    h.runner.actionFinished(at(h.host.ran, 0).request_id, succeeded());
    const auto refused = h.runner.finish();
    QVERIFY(!refused.has_value());
    QVERIFY(refused.error().contains(QStringLiteral("Write the report")));
    QCOMPARE(h.runner.run().state, FlowRunState::Open);
}

void FlowRunnerTests::emptyEvidenceIsRefused() {
    Harness h;
    h.start(minimalFlow(), FlowRunMode::Unattended);
    h.runner.actionFinished(at(h.host.ran, 0).request_id, succeeded());
    QVERIFY(!h.reply(QStringLiteral("done"), QStringLiteral("   ")).has_value());
    QVERIFY(!h.reply(QStringLiteral("skip"), QString()).has_value());
    QVERIFY(!h.reply(QStringLiteral("maybe"), QStringLiteral("x")).has_value());
    QCOMPARE(h.item(QStringLiteral("report")).status, FlowItemStatus::Waiting);
    QVERIFY(h.reply(QStringLiteral("skip"), QStringLiteral("customer left")).has_value());
    QCOMPARE(h.item(QStringLiteral("report")).status, FlowItemStatus::Skipped);
    QCOMPARE(h.item(QStringLiteral("report")).reason, QStringLiteral("customer left"));
}

void FlowRunnerTests::assistedAsksBeforeEveryCommandAndNeverOffersAlways() {
    Harness h;
    h.start(flowWithAlways(), FlowRunMode::Assisted);
    QVERIFY(h.host.ran.isEmpty());
    QCOMPARE(h.lastQuestion().kind, FlowQuestion::Kind::Approval);
    QCOMPARE(h.lastQuestion().choices,
             (QStringList{QStringLiteral("approve"), QStringLiteral("decline")}));
    QVERIFY(h.reply(QStringLiteral("approve"), {}).has_value());
    QCOMPARE(h.host.ran.size(), 1);
    h.runner.actionFinished(at(h.host.ran, 0).request_id, succeeded());
    // The next command asks again: an approval is for one command, never "from now on".
    QCOMPARE(h.host.ran.size(), 1);
    QCOMPARE(h.lastQuestion().kind, FlowQuestion::Kind::Approval);
    QCOMPARE(h.lastQuestion().node_id, QStringLiteral("cleanup"));
}

void FlowRunnerTests::approvalIsJudgedAgainBeforeItRuns() {
    Harness h;
    int calls = 0;
    h.host.verdict = [&calls](const FlowActionRequest&) {
        ++calls;
        // Allowed when asked, refused by the time the technician answers.
        return calls == 1
                   ? FlowVerdict{FlowVerdict::Decision::Ask, QStringLiteral("read_only"), false, {}}
                   : FlowVerdict{FlowVerdict::Decision::Refuse,
                                 QStringLiteral("read_only"),
                                 false,
                                 QStringLiteral("a lease is held")};
    };
    h.start(minimalFlow(), FlowRunMode::Assisted);
    QVERIFY(h.reply(QStringLiteral("approve"), {}).has_value());
    QCOMPARE(calls, 2);
    QVERIFY(h.host.ran.isEmpty());
    QCOMPARE(h.item(QStringLiteral("scan")).status, FlowItemStatus::Skipped);
    QVERIFY(h.item(QStringLiteral("scan")).reason.contains(QStringLiteral("a lease is held")));
}

void FlowRunnerTests::declinedActionIsSkipped() {
    Harness h;
    h.start(minimalFlow(), FlowRunMode::Assisted);
    QVERIFY(h.reply(QStringLiteral("decline"), QStringLiteral("not today")).has_value());
    QVERIFY(h.host.ran.isEmpty());
    QCOMPARE(h.item(QStringLiteral("scan")).status, FlowItemStatus::Skipped);
    QVERIFY(h.item(QStringLiteral("scan")).reason.startsWith(QStringLiteral("declined")));
}

void FlowRunnerTests::unattendedRefusesACatastrophicStepWithANotice() {
    Harness h;
    h.start(withScanCommand(QStringLiteral("Clear-Disk -Number 3 -RemoveData"),
                            QStringLiteral("catastrophic")),
            FlowRunMode::Unattended);
    QVERIFY(h.host.ran.isEmpty());
    QCOMPARE(h.item(QStringLiteral("scan")).status, FlowItemStatus::Skipped);
    QCOMPARE(h.item(QStringLiteral("scan")).reason, QStringLiteral("refused in Unattended"));
    QCOMPARE(h.runner.run().notices.size(), 1);
    // The host's own catastrophic flag refuses too, whatever the author wrote.
    Harness flagged;
    flagged.host.verdict = [](const FlowActionRequest&) {
        return FlowVerdict{FlowVerdict::Decision::Allow, QStringLiteral("system_change"), true, {}};
    };
    flagged.start(minimalFlow(), FlowRunMode::Unattended);
    QVERIFY(flagged.host.ran.isEmpty());
    QCOMPARE(flagged.item(QStringLiteral("scan")).reason, QStringLiteral("refused in Unattended"));
}

void FlowRunnerTests::policyRefusalNeverReachesTheRunner() {
    Harness h;
    h.host.verdict = [](const FlowActionRequest&) {
        return FlowVerdict{FlowVerdict::Decision::Refuse,
                           QStringLiteral("system_change"),
                           false,
                           QStringLiteral("blocked by the session ceiling")};
    };
    h.start(minimalFlow(), FlowRunMode::Unattended);
    QVERIFY(h.host.ran.isEmpty());
    QCOMPARE(h.item(QStringLiteral("scan")).status, FlowItemStatus::Skipped);
    QVERIFY(at(h.runner.run().notices, 0).contains(QStringLiteral("session ceiling")));
}

void FlowRunnerTests::branchNotTakenIsSkipped() {
    Harness h;
    h.start(gatedFlow(), FlowRunMode::Unattended);
    h.runner.actionFinished(at(h.host.ran, 0).request_id, succeeded());
    QCOMPARE(h.item(QStringLiteral("gate")).status, FlowItemStatus::Done);
    QCOMPARE(h.lastQuestion().node_id, QStringLiteral("good"));
    QVERIFY(h.reply(QStringLiteral("done"), QStringLiteral("healthy")).has_value());
    // The way not taken is closed as such when the path ends, so finish can be honest.
    QCOMPARE(h.item(QStringLiteral("bad")).status, FlowItemStatus::Skipped);
    QCOMPARE(h.item(QStringLiteral("bad")).reason, QStringLiteral("not on the path this run took"));
    QVERIFY(h.runner.finish().has_value());
}

void FlowRunnerTests::failureHandledByADecisionContinues() {
    Harness h;
    h.start(gatedFlow(), FlowRunMode::Unattended);
    h.runner.actionFinished(at(h.host.ran, 0).request_id,
                            failedWith(QStringLiteral("access denied")));
    QCOMPARE(h.item(QStringLiteral("scan")).status, FlowItemStatus::Failed);
    QVERIFY(!h.runner.run().stopping);
    QCOMPARE(h.lastQuestion().node_id, QStringLiteral("bad"));
}

void FlowRunnerTests::alwaysStepRunsAfterACancel() {
    Harness h;
    h.start(flowWithAlways(), FlowRunMode::Unattended);
    QCOMPARE(h.host.ran.size(), 1);
    h.runner.cancel(QStringLiteral("customer needs the PC"));
    QCOMPARE(h.host.cancelled, QStringList{at(h.host.ran, 0).request_id});
    QCOMPARE(h.item(QStringLiteral("report")).status, FlowItemStatus::Skipped);
    QVERIFY(h.item(QStringLiteral("report")).reason.startsWith(QStringLiteral("canceled: ")));
    h.runner.actionFinished(at(h.host.ran, 0).request_id, failedWith(QStringLiteral("cancelled")));
    QCOMPARE(h.host.ran.size(), 2);
    QCOMPARE(lastOf(h.host.ran).node_id, QStringLiteral("cleanup"));
    h.runner.actionFinished(lastOf(h.host.ran).request_id, succeeded());
    QCOMPARE(h.item(QStringLiteral("cleanup")).status, FlowItemStatus::Done);
    QVERIFY(h.runner.finish().has_value());
}

// The stop reason a cancel writes and the chat's reading of it change together: a run canceled
// here reads as a canceled workflow item to the chat that started it (flowStoppedItemStatus). A
// reason written before the US English sweep ("cancelled: ...") reads the same, and any other
// stop reads as failed.
void FlowRunnerTests::aCanceledRunReadsAsCanceledToTheChat() {
    Harness h;
    h.start(flowWithAlways(), FlowRunMode::Unattended);
    h.runner.cancel(QStringLiteral("customer needs the PC"));
    const QString stopped = h.runner.run().stop_reason;
    QCOMPARE(stopped, QStringLiteral("canceled: customer needs the PC"));
    QCOMPARE(flowStoppedItemStatus(stopped), QString(sak::ai::kAiItemStatusCancelled));
    QCOMPARE(flowStoppedItemStatus(QStringLiteral("cancelled: the chat was closed")),
             QString(sak::ai::kAiItemStatusCancelled));
    QCOMPARE(flowStoppedItemStatus(QString(kFlowChatStopped)),
             QString(sak::ai::kAiItemStatusFailed));
}

void FlowRunnerTests::missingValueRefusesTheStep() {
    Harness h;
    QJsonObject flow = withScanCommand(QStringLiteral("Get-Item '${app_name}'"),
                                       QStringLiteral("read_only"));
    flow.insert(QStringLiteral("inputs"),
                QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("app_name")},
                                       {QStringLiteral("label"), QStringLiteral("App")},
                                       {QStringLiteral("type"), QStringLiteral("text")}}});
    h.start(flow, FlowRunMode::Unattended);
    QVERIFY(h.host.ran.isEmpty());
    QCOMPARE(h.item(QStringLiteral("scan")).status, FlowItemStatus::Failed);
    QVERIFY(h.item(QStringLiteral("scan")).reason.contains(QStringLiteral("${app_name}")));
    QVERIFY(h.runner.run().stopping);
}

void FlowRunnerTests::requiredInputsAreAskedFirstAndQuoted() {
    Harness h;
    QJsonObject flow = withScanCommand(QStringLiteral("Get-Item '${app_name}'"),
                                       QStringLiteral("read_only"));
    flow.insert(QStringLiteral("inputs"),
                QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("app_name")},
                                       {QStringLiteral("label"), QStringLiteral("App")},
                                       {QStringLiteral("type"), QStringLiteral("text")},
                                       {QStringLiteral("required"), true}}});
    h.start(flow, FlowRunMode::Unattended);
    QCOMPARE(h.lastQuestion().kind, FlowQuestion::Kind::Input);
    QVERIFY(h.host.ran.isEmpty());
    QVERIFY(!h.runner.answer({h.lastQuestion().question_id, {}, QString()}).has_value());
    QVERIFY(h.runner.answer({h.lastQuestion().question_id, {}, QStringLiteral("O'Brien Tools")})
                .has_value());
    QCOMPARE(h.host.ran.size(), 1);
    QCOMPARE(at(h.host.ran, 0).args.value(QStringLiteral("command")).toString(),
             QStringLiteral("Get-Item 'O''Brien Tools'"));
}

void FlowRunnerTests::resultFieldsFeedLaterSteps() {
    Harness h;
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.replace(2,
                  actionStep(QStringLiteral("hash-file"),
                             QStringLiteral("Get-FileHash '${result_scan_path}'"),
                             QStringLiteral("read_only"),
                             2));
    flow.insert(QStringLiteral("nodes"), nodes);
    flow.insert(QStringLiteral("edges"),
                QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                           edge(QStringLiteral("scan"), QStringLiteral("hash-file"))});
    h.start(flow, FlowRunMode::Unattended);
    h.runner.actionFinished(
        at(h.host.ran, 0).request_id,
        succeeded(QJsonObject{{QStringLiteral("path"), QStringLiteral("C:\\Temp\\log.txt")}}));
    QCOMPARE(h.host.ran.size(), 2);
    QCOMPARE(lastOf(h.host.ran).args.value(QStringLiteral("command")).toString(),
             QStringLiteral("Get-FileHash 'C:\\Temp\\log.txt'"));
}

void FlowRunnerTests::resumeMarksAnInterruptedStepFailed() {
    Harness first;
    first.start(flowWithAlways(), FlowRunMode::Unattended);
    const FlowRun snapshot = first.runner.run();
    QVERIFY(snapshot.item(QStringLiteral("scan")) != nullptr);
    QCOMPARE(snapshot.item(QStringLiteral("scan"))->status, FlowItemStatus::Running);
    Harness second;
    QVERIFY(second.runner.resume(docOf(flowWithAlways()), snapshot).has_value());
    QCOMPARE(second.item(QStringLiteral("scan")).status, FlowItemStatus::Failed);
    QVERIFY(second.runner.run().stopping);
    // Only the always-run step runs; the interrupted one is never started again on its own.
    QCOMPARE(second.host.ran.size(), 1);
    QCOMPARE(at(second.host.ran, 0).node_id, QStringLiteral("cleanup"));
}

void FlowRunnerTests::abandonNeedsAReason() {
    Harness h;
    h.start(minimalFlow(), FlowRunMode::Assisted);
    QVERIFY(!h.runner.abandon(QStringLiteral("  ")).has_value());
    QVERIFY(h.runner.abandon(QStringLiteral("wrong workflow")).has_value());
    QCOMPARE(h.runner.run().state, FlowRunState::Abandoned);
    QCOMPARE(h.item(QStringLiteral("report")).status, FlowItemStatus::Skipped);
}

void FlowRunnerTests::runSealDetectsAnEdit() {
    Harness h;
    h.start(minimalFlow(), FlowRunMode::Unattended);
    const QJsonObject stored = h.runner.run().toJson();
    const auto back = FlowRun::fromJson(stored);
    QVERIFY2(back.has_value(), qPrintable(back ? QString() : back.error()));
    QCOMPARE(back->items.size(), h.runner.run().items.size());
    QJsonObject edited = stored;
    edited.insert(QStringLiteral("mode"), QStringLiteral("assisted"));
    QVERIFY(!FlowRun::fromJson(edited).has_value());
}

void FlowRunnerTests::runStoreSavesAndLoads() {
    QTemporaryDir dir;
    auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
    QVERIFY(root.has_value());
    auto store = FlowRunStore::open(*root);
    QVERIFY(store.has_value());
    Harness h;
    h.start(minimalFlow(), FlowRunMode::Unattended);
    QVERIFY(store->save(h.runner.run()).has_value());
    const auto loaded = store->load(h.runner.run().run_id);
    QVERIFY2(loaded.has_value(), qPrintable(loaded ? QString() : loaded.error()));
    QCOMPARE(loaded->flow_id, QStringLiteral("disk-check"));
    QCOMPARE(store->list()->size(), 1);
    QVERIFY(FlowRunStore::validRunId(FlowRunStore::newRunId()));
    QVERIFY(!store->load(QStringLiteral("..\\x")).has_value());
}

void FlowRunnerTests::pinnedStepIsCheckedBeforeItRuns() {
    Harness h;
    h.start(wipeFlow(), FlowRunMode::Assisted, kDisk);
    QCOMPARE(h.lastQuestion().kind, FlowQuestion::Kind::Approval);
    QCOMPARE(h.lastQuestion().policy_class, QStringLiteral("catastrophic"));
    QVERIFY(h.host.pins.isEmpty());
    QVERIFY(h.reply(QStringLiteral("approve"), {}).has_value());
    QCOMPARE(h.host.pins.size(), 1);
    QCOMPARE(at(h.host.pins, 0).value(QStringLiteral("model")).toString(),
             QStringLiteral("Samsung T7"));
    QCOMPARE(at(h.host.pins, 0).value(QStringLiteral("disk_number")), QJsonValue(3));
    QCOMPARE(h.host.ran.size(), 1);
    const QJsonObject inner = at(h.host.ran, 0).args.value(QStringLiteral("args")).toObject();
    QVERIFY(inner.value(QStringLiteral("disk_number")).isDouble());
    QCOMPARE(inner.value(QStringLiteral("disk_number")).toInt(), 3);
}

void FlowRunnerTests::pinMismatchRefusesTheStepAndStops() {
    Harness h;
    h.host.pin_error = QStringLiteral("disk 3 is now a WD Blue 500 GB");
    h.start(wipeFlow(), FlowRunMode::Assisted, kDisk);
    QVERIFY(h.reply(QStringLiteral("approve"), {}).has_value());
    QVERIFY(h.host.ran.isEmpty());
    QCOMPARE(h.item(QStringLiteral("wipe")).status, FlowItemStatus::Skipped);
    QVERIFY(h.item(QStringLiteral("wipe")).reason.contains(QStringLiteral("WD Blue")));
    QVERIFY(h.runner.run().stopping);
    QCOMPARE(h.item(QStringLiteral("report")).status, FlowItemStatus::Skipped);
}

void FlowRunnerTests::unattendedNeverReachesAPinnedCatastrophicStep() {
    Harness h;
    h.start(wipeFlow(), FlowRunMode::Unattended, kDisk);
    QVERIFY(h.host.ran.isEmpty());
    QVERIFY(h.host.pins.isEmpty());
    QCOMPARE(h.item(QStringLiteral("wipe")).reason, QStringLiteral("refused in Unattended"));
}

void FlowRunnerTests::numberInputMustBeAWholeNumber() {
    Harness h;
    QJsonObject partial = kDisk;
    partial.remove(QStringLiteral("disk_number"));
    h.start(wipeFlow(), FlowRunMode::Assisted, partial);
    QCOMPARE(h.lastQuestion().kind, FlowQuestion::Kind::Input);
    QVERIFY(
        !h.runner.answer({h.lastQuestion().question_id, {}, QStringLiteral("three")}).has_value());
    QVERIFY(h.runner.answer({h.lastQuestion().question_id, {}, QStringLiteral("3")}).has_value());
    QCOMPARE(h.lastQuestion().kind, FlowQuestion::Kind::Approval);
}

void FlowRunnerTests::failedCheckStopsTheRun() {
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.replace(
        1, node(QStringLiteral("scan"), QStringLiteral("check"), QStringLiteral("Right disk?"), 1));
    flow.insert(QStringLiteral("nodes"), nodes);
    Harness h;
    h.start(flow, FlowRunMode::Assisted);
    QCOMPARE(h.lastQuestion().kind, FlowQuestion::Kind::Check);
    QVERIFY(!h.reply(QStringLiteral("fail"), {}).has_value());
    QVERIFY(h.reply(QStringLiteral("fail"), QStringLiteral("the model differs")).has_value());
    QCOMPARE(h.item(QStringLiteral("scan")).status, FlowItemStatus::Failed);
    QVERIFY(h.runner.run().stopping);
    QCOMPARE(h.item(QStringLiteral("report")).status, FlowItemStatus::Skipped);
    QVERIFY(h.runner.finish().has_value());
}

void FlowRunnerTests::gotoPullsInTheOpenedWorkflow() {
    QJsonObject jump =
        node(QStringLiteral("report"), QStringLiteral("goto"), QStringLiteral("Open"), 2);
    jump.insert(QStringLiteral("goto"), QStringLiteral("hash-check"));
    QJsonObject outer = minimalFlow();
    QJsonArray nodes = outer.value(QStringLiteral("nodes")).toArray();
    nodes.replace(2, jump);
    outer.insert(QStringLiteral("nodes"), nodes);
    const QJsonObject inner = withScanCommand(QStringLiteral("Get-FileHash '${result_scan_path}'"),
                                              QStringLiteral("read_only"));
    const FlowDocLookup lookup = [&inner](const QString& id) -> std::optional<FlowDoc> {
        if (id == QLatin1String("hash-check")) {
            return FlowDoc::fromJson(id, inner, {});
        }
        return std::nullopt;
    };
    const auto expanded = expandFlowGotos(docOf(outer), lookup);
    QVERIFY2(expanded.has_value(), qPrintable(expanded ? QString() : expanded.error()));
    QVERIFY(expanded->node(QStringLiteral("report")) == nullptr);
    QVERIFY(expanded->node(QStringLiteral("report--begin")) != nullptr);
    QCOMPARE(expanded->startNode()->id, QStringLiteral("begin"));
    QCOMPARE(at(expanded->mainPathFrom(QStringLiteral("scan")), 0).to,
             QStringLiteral("report--begin"));
    QCOMPARE(expanded->node(QStringLiteral("report--scan"))->action->commandText(),
             QStringLiteral("Get-FileHash '${result_report__scan_path}'"));
}

void FlowRunnerTests::gotoLoopIsRefused() {
    QJsonObject jump =
        node(QStringLiteral("report"), QStringLiteral("goto"), QStringLiteral("Open"), 2);
    jump.insert(QStringLiteral("goto"), QStringLiteral("disk-check"));
    QJsonObject flow = minimalFlow();
    QJsonArray nodes = flow.value(QStringLiteral("nodes")).toArray();
    nodes.replace(2, jump);
    flow.insert(QStringLiteral("nodes"), nodes);
    const FlowDocLookup lookup = [&flow](const QString& id) -> std::optional<FlowDoc> {
        return FlowDoc::fromJson(id, flow, {});
    };
    const auto expanded = expandFlowGotos(docOf(flow), lookup);
    QVERIFY(!expanded.has_value());
    QVERIFY(expanded.error().contains(QStringLiteral("loop")));
}

// An item that is exactly a list input's placeholder becomes one item per entry: 1 and 3
// entries, from a text split at its commas or from an array, trimmed, empty entries dropped.
void FlowRunnerTests::listInputExpandsIntoOneItemPerEntry() {
    const FlowSubstitution one = bundleWith(QStringLiteral("7zip"));
    QVERIFY2(one.missing.isEmpty(), qPrintable(one.missing.join(u',')));
    QCOMPARE(packageIdsOf(one), QStringList{QStringLiteral("7zip")});
    const QStringList three{QStringLiteral("7zip"), QStringLiteral("vlc"), QStringLiteral("git")};
    QCOMPARE(packageIdsOf(bundleWith(QStringLiteral("7zip,vlc,git"))), three);
    QCOMPARE(packageIdsOf(bundleWith(QStringLiteral("  7zip , ,vlc,, git  ,"))), three);
    QCOMPARE(
        packageIdsOf(bundleWith(QJsonArray{
            QStringLiteral(" 7zip"), QString(), QStringLiteral("vlc "), QStringLiteral("git")})),
        three);
}

// A list with no entry (nothing, blanks and commas only, or a member that is not a text) is a
// value missing, so the step is refused with that reason; it is never an empty array.
void FlowRunnerTests::listInputWithNoEntryRefusesTheStep() {
    for (const QJsonValue& value : {QJsonValue(QString()),
                                    QJsonValue(QStringLiteral(" , ,")),
                                    QJsonValue(QJsonArray{}),
                                    QJsonValue(QJsonArray{QStringLiteral("7zip"), 3})}) {
        const FlowSubstitution filled = bundleWith(value);
        QCOMPARE(filled.missing, QStringList{QStringLiteral("${package_ids}")});
        QVERIFY(filled.args.value(QStringLiteral("packages")).toArray().isEmpty());
    }
}

// Only a list input is expanded: a text input in the same place stays one item, its value as
// it is.
void FlowRunnerTests::nonListInputIsNeverExpanded() {
    const FlowSubstitution filled = bundleWith(QStringLiteral("7zip,vlc"), QStringLiteral("text"));
    QCOMPARE(packageIdsOf(filled), QStringList{QStringLiteral("7zip,vlc")});
    QHash<QString, QString> types{{QStringLiteral("package_ids"), QStringLiteral("text")}};
    const QJsonValue item =
        bundleStep().action->args.value(QStringLiteral("packages")).toArray().at(0);
    QVERIFY(flowListExpansionInput(item, types).isEmpty());
    types.insert(QStringLiteral("package_ids"), QStringLiteral("list"));
    QCOMPARE(flowListExpansionInput(item, types), QStringLiteral("package_ids"));
}

QTEST_GUILESS_MAIN(FlowRunnerTests)
#include "test_flow_runner.moc"
