// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_flow_harness_host.cpp
/// @brief The standalone workflow run's host over the AI harness's path, with fakes only: the
/// tool runner is the contract's scripted fake (support/ai_fake_tool_runner.h). The permission
/// engine's allow, ask and deny on the runner's own prepare() as the runner's verdict in Assisted
/// and in Unattended, the author's catastrophic mark raising it; Assisted asking on a card before
/// every step, never offering "for this session", and judging an approval again (a new
/// prepare()) before the step runs; a high-stakes step answered only natively; Unattended's two
/// up-front questions and its catastrophic refusal; a host with no runner refusing every step; a
/// pinned disk matched by number, model and size and never the system or boot disk, read off the
/// call; an approved call reaching run() once; a refused run() settled by the host; each
/// settlement kind as the step's result; a command stopped at its time limit told in words that
/// name the limit, the same whether it ran directly or in the elevated helper, and recovered from
/// as the command's own words were; a second settlement dropped; the change log written by
/// the settlement observer for this run's mutating calls only; Stop reaching the runner; and a
/// package step's stated intent (its own title and body and the run start, nothing else), listed
/// on Unattended's danger question, and refused in Unattended when it was not listed; a running
/// call's latest progress note as its step's note in the run view, this run's only, gone once the
/// call settles. Nothing reads a real disk; every file is in a temporary folder.

#include "sak/ai/ai_execution_broker.h"
#include "sak/ai/ai_recovery_policy.h"
#include "sak/ai/ai_unattended_session.h"
#include "sak/ai/approval/ai_native_confirm_presenter.h"
#include "sak/ai/tools/ai_command_tool_handler.h"
#include "sak/flow/flow_change_log.h"
#include "sak/flow/flow_harness_host.h"
#include "sak/flow/flow_run_store.h"

#include "flow_test_support.h"
#include "support/ai_fake_tool_runner.h"
#include "support/junction_fixture.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <optional>

using namespace sak::flow;
using namespace sak::flow::test;
using sak::ai::AiToolSettlementKind;
using sak::test::AiFakeToolRunner;

namespace {

constexpr auto kPinnedModel = "WD Blue SN570";
constexpr quint64 kPinnedSize = 500'107'862'016ULL;
constexpr unsigned kPinnedDisk = 3;
constexpr unsigned kSystemDisk = 0;
constexpr auto kReadCommand = "dir C:\\";
constexpr auto kChangeCommand = "Restart-Service Spooler";
constexpr auto kWipeCommand = "Clear-Disk -Number 3 -RemoveData";
/// The fake runner reads calls of this tool as changes (shell class), and every other tool as a
/// parallel read.
constexpr auto kMutatingTool = "run_powershell";
constexpr auto kReadTool = "run_cmd";
constexpr int kReportedExitCode = 7;
/// A command the indirection classifier flags: a script block run through the call operator.
constexpr auto kIndirectCommand = "$probe = { Get-Service }; & $probe";

QString text(const char* value) {
    return QString::fromLatin1(value);
}

/// A step that runs @p command in PowerShell, which the fake runner reads as a change. Its
/// author's risk is @p risk.
QJsonObject shellStep(const char* id, const char* command, const char* risk, int row) {
    return actionStep(text(id), text(command), text(risk), row);
}

/// A step that runs a cmd.exe command the fake runner reads as a read.
QJsonObject readStep(const char* id, int row) {
    QJsonObject step =
        node(text(id), QStringLiteral("step"), QStringLiteral("Run ") + text(id), row);
    step.insert(QStringLiteral("action"), shellAction(text(kReadCommand), text(kReadTool)));
    step.insert(QStringLiteral("risk"), QStringLiteral("read_only"));
    return step;
}

/// A read step (readStep) whose own time limit is @p timeout_seconds; none when 0.
QJsonObject timedReadStep(const char* id, int timeout_seconds, int row) {
    QJsonObject step = readStep(id, row);
    QJsonObject action = step.value(QStringLiteral("action")).toObject();
    QJsonObject args = action.value(QStringLiteral("args")).toObject();
    args.remove(QStringLiteral("timeout_seconds"));
    if (timeout_seconds > 0) {
        args.insert(QStringLiteral("timeout_seconds"), timeout_seconds);
    }
    action.insert(QStringLiteral("args"), args);
    step.insert(QStringLiteral("action"), action);
    return step;
}

/// What a command stopped at its time limit settles with: the command family's own result
/// (AiCommandToolHandler::resultJson), for a command run directly or, with @p elevated, by the
/// elevated helper, whose reply carries the same timed_out.
AiFakeToolRunner::Script timedOutScript(bool elevated) {
    sak::ai::AiCommandResult result;
    result.started = true;
    result.timed_out = true;
    result.elevated = elevated;
    result.exit_code = -1;
    result.error_message = QStringLiteral("Command timed out");
    const QJsonObject output = sak::ai::AiCommandToolHandler::resultJson(
        QStringLiteral("tool_cmd_001"), text(kReadCommand), result);
    return AiFakeToolRunner::Script{
        .kind = AiToolSettlementKind::Output,
        .output = QString::fromUtf8(QJsonDocument(output).toJson(QJsonDocument::Compact)),
        .visible_output = {},
        .failure_reason = result.error_message,
        .tool_reported_failure = true,
    };
}

/// The words a step stopped at its time limit fails with; @p when is "after <limit>" or "at its
/// time limit".
QString timedOutWords(const QString& when) {
    return QStringLiteral(
               "timed out %1 and S.A.K. stopped it. It may just need longer on this PC. "
               "Check its output before you run it again.")
        .arg(when);
}

QJsonObject downloadStep(const char* id, int row) {
    QJsonObject step = node(text(id), QStringLiteral("step"), QStringLiteral("Download"), row);
    step.insert(QStringLiteral("action"),
                QJsonObject{
                    {QStringLiteral("tool"), QStringLiteral("download_file")},
                    {QStringLiteral("operation"), QStringLiteral("download")},
                    {QStringLiteral("args"),
                     QJsonObject{
                         {QStringLiteral("url"), QStringLiteral("https://example.com/tool.zip")},
                         {QStringLiteral("filename"), QStringLiteral("tool.zip")},
                     }},
                });
    step.insert(QStringLiteral("risk"), QStringLiteral("download_only"));
    return step;
}

/// A package step: @p operation of @p package, with its own title and body.
QJsonObject packageStep(
    const char* id, const char* title, const char* body, const char* package, int row) {
    QJsonObject step = node(text(id), QStringLiteral("step"), text(title), row);
    step.insert(QStringLiteral("body"), text(body));
    step.insert(QStringLiteral("action"),
                QJsonObject{
                    {QStringLiteral("tool"), QStringLiteral("sak_package_manager")},
                    {QStringLiteral("operation"), QStringLiteral("install")},
                    {QStringLiteral("args"),
                     QJsonObject{{QStringLiteral("package_id"), text(package)}}},
                });
    step.insert(QStringLiteral("risk"), QStringLiteral("system_change"));
    return step;
}

/// @p step, run even when the run is stopped.
QJsonObject always(QJsonObject step) {
    step.insert(QStringLiteral("always"), true);
    return step;
}

/// What the command family's prepare() reads for kIndirectCommand: a shell change the policy
/// allows, flagged as uninspectable, with its exact text. With @p escalated, the policy made it
/// catastrophic for its indirection alone (catastrophic_from_indirection_only).
sak::ai::AiToolPreparation indirectPreparation(bool escalated = false) {
    sak::ai::AiToolPreparation preparation;
    preparation.query.tool_name = text(kMutatingTool);
    preparation.query.tool_class = sak::ai::AiToolClass::Shell;
    preparation.query.policy_decision.allowed = !escalated;
    preparation.query.policy_decision.risky_change = true;
    preparation.query.policy_decision.catastrophic_change = escalated;
    preparation.query.policy_decision.catastrophic_from_indirection_only = escalated;
    preparation.query.obfuscated = true;
    preparation.query.command_text = text(kIndirectCommand);
    preparation.subject.kind = QStringLiteral("command");
    preparation.subject.tool_name = text(kMutatingTool);
    preparation.subject.command = text(kIndirectCommand);
    preparation.mutating = true;
    return preparation;
}

/// The provenance the program gives a compiled-in built-in whose step @p node is pinned to
/// kIndirectCommand (any step when @p node is null): this build's pin and that command's hash.
FlowStepProvenance pinnedAt(const char* node) {
    const QString pinned_node = node != nullptr ? text(node) : QString();
    return [pinned_node](const QString& step,
                         const QString& command) -> std::optional<FlowCommandProvenance> {
        if ((!pinned_node.isEmpty() && step != pinned_node) || command != text(kIndirectCommand)) {
            return std::nullopt;
        }
        return FlowCommandProvenance{
            .manifest_sha256 = sak::ai::aiShippedBuiltInFlowManifestPin(),
            .command_sha256 = FlowBuiltinManifest::commandSha256(command),
        };
    };
}

QJsonObject pinned(QJsonObject step, const QString& model) {
    step.insert(QStringLiteral("pin"),
                QJsonObject{
                    {QStringLiteral("disk_number"), static_cast<int>(kPinnedDisk)},
                    {QStringLiteral("model"), model},
                    {QStringLiteral("size_bytes"), QString::number(kPinnedSize)},
                });
    return step;
}

/// begin -> each of @p steps, in order.
QJsonObject chain(const QJsonArray& steps) {
    QJsonArray nodes{
        node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0)};
    QJsonArray edges;
    QString previous = QStringLiteral("begin");
    for (const QJsonValue step : steps) {
        const QString id = step.toObject().value(QStringLiteral("id")).toString();
        nodes.append(step);
        edges.append(edge(previous, id));
        previous = id;
    }
    return flowWith(nodes, edges);
}

FlowActionRequest probe(const char* id, const char* tool, const char* command, const char* risk) {
    FlowActionRequest request;
    request.request_id = text(id);
    request.node_id = text(id);
    request.title = text(id);
    request.tool = text(tool);
    request.operation = QStringLiteral("diagnose");
    request.args = QJsonObject{{QStringLiteral("command"), text(command)}};
    request.risk = text(risk);
    return request;
}

sak::PartitionDiskInfo disk(unsigned number, const char* model) {
    sak::PartitionDiskInfo info;
    info.disk_number = sak::DiskNumber{number};
    info.model = text(model);
    info.size_bytes = kPinnedSize;
    return info;
}

/// The PC's system disk, and @p info.
sak::PartitionInventory inventoryWith(const sak::PartitionDiskInfo& info) {
    sak::PartitionDiskInfo system = disk(kSystemDisk, "System SSD");
    system.is_system = true;
    system.is_boot = true;
    sak::PartitionInventory inventory;
    inventory.disks.append(system);
    inventory.disks.append(info);
    return inventory;
}

QJsonObject pinOf(unsigned number, const char* model) {
    return QJsonObject{
        {QStringLiteral("disk_number"), static_cast<int>(number)},
        {QStringLiteral("model"), text(model)},
        {QStringLiteral("size_bytes"), QString::number(kPinnedSize)},
    };
}

QString compact(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

/// What the runner reports for the held call @p sent: its own output, an exit code, elevated.
sak::ai::AiToolSettlement reported(const sak::ai::AiToolRunRequest& sent,
                                   const QJsonObject& output,
                                   bool mutating) {
    sak::ai::AiToolSettlement settlement;
    settlement.call = sent.call;
    settlement.item_id = sent.item_id;
    settlement.turn_id = sent.turn_id;
    settlement.kind = AiToolSettlementKind::Output;
    settlement.output.call_id = sent.call.call_id;
    settlement.output.output = compact(output);
    settlement.mutating = mutating;
    settlement.started = true;
    settlement.elevated = true;
    return settlement;
}

class FakeHold final : public sak::ai::UnattendedElevationHold {
public:
    bool acquire() override { return true; }
    bool refresh() override { return true; }
    void release() override {}
};

class FakePresenter final : public sak::ai::IAiNativeConfirmPresenter {
public:
    void present(const sak::ai::AiNativeConfirmRequest& request) override {
        presented.append(request);
    }
    void withdraw(const QString& approval_id) override { withdrawn.append(approval_id); }

    QList<sak::ai::AiNativeConfirmRequest> presented;
    QStringList withdrawn;
};

/// The contract's fake tool runner (shared by a second Rig when a test points it there), a run
/// store in a temporary folder, an Unattended session whose questions the test answers, a native
/// dialog that records what it is shown, a lease the test turns on and off, and a disk reader
/// that answers on the next turn of the event loop with the test's inventory.
struct Rig {
    AiFakeToolRunner own_runner;  // first: it outlives the host
    AiFakeToolRunner* runner{&own_runner};
    bool with_runner{true};
    QTemporaryDir dir;
    std::optional<FlowRunStore> store;
    FakePresenter presenter;
    std::unique_ptr<sak::ai::UnattendedSession> session;
    QList<sak::ai::UnattendedPromptKind> prompts;
    /// What the last danger question said.
    QString danger_body;
    sak::ai::UnattendedPromptChoice danger_answer{sak::ai::UnattendedPromptChoice::Accept};
    /// Secondary: Unattended without a restore point; Accept: one is made first.
    sak::ai::UnattendedPromptChoice restore_answer{sak::ai::UnattendedPromptChoice::Secondary};
    /// The answer to "the restore point failed: continue without one?" (Stop by default).
    sak::ai::UnattendedPromptChoice failed_answer{sak::ai::UnattendedPromptChoice::Cancel};
    bool lease{true};
    bool with_presenter{true};
    sak::PartitionInventory inventory{inventoryWith(disk(kPinnedDisk, kPinnedModel))};
    int reads{0};
    /// The provenance the program gives this run's steps; empty: none (not a built-in).
    FlowStepProvenance provenance;
    /// The run ids the host asked for a store, and the store it was given (the program's: the
    /// run's own folder under the run store).
    QStringList artifact_runs;
    std::shared_ptr<const sak::ai::IAiArtifactStore> artifacts;
    std::unique_ptr<FlowHarnessHost> host;
    QString run_id;

    Rig() {
        own_runner.setMutatingTools({text(kMutatingTool)});
        auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
        if (root) {
            auto opened = FlowRunStore::open(*root);
            if (opened) {
                store.emplace(std::move(*opened));
            }
        }
        makeSession({});
    }

    /// The session, its restore point made by @p restore_point (async: answered later, as the
    /// program's is) or, when empty, at once.
    void makeSession(std::function<void(sak::ai::UnattendedRestorePointDone)> restore_point) {
        sak::ai::UnattendedSessionSeams seams;
        seams.prompt = [this](const sak::ai::UnattendedPrompt& prompt) {
            prompts.append(prompt.kind);
            if (prompt.kind == sak::ai::UnattendedPromptKind::Danger) {
                danger_body = prompt.body;
            }
            switch (prompt.kind) {
            case sak::ai::UnattendedPromptKind::Danger:
                return danger_answer;
            case sak::ai::UnattendedPromptKind::RestorePointFailed:
                return failed_answer;
            case sak::ai::UnattendedPromptKind::RestorePoint:
                break;
            }
            return restore_answer;
        };
        seams.create_restore_point = []() -> std::expected<void, QString> {
            return {};
        };
        seams.create_restore_point_async = std::move(restore_point);
        seams.elevation = std::make_unique<FakeHold>();
        seams.clock_ms = [] {
            return qint64{0};
        };
        seams.refresh_timer = false;
        session = std::make_unique<sak::ai::UnattendedSession>(std::move(seams));
    }

    FlowHarnessSeams seams() {
        FlowHarnessSeams out;
        const FlowRunStore* runs = &store.value();
        out.saver = [runs](const FlowRun& run) {
            return runs->save(run);
        };
        out.change_log = [runs](const QString& id) -> std::expected<FlowChangeLog, QString> {
            auto folder = runs->runFolder(id);
            if (!folder) {
                return std::unexpected(folder.error());
            }
            return FlowChangeLog(std::move(*folder));
        };
        out.read_disks = [this](std::function<void(FlowDiskRead)> done) {
            ++reads;
            QTimer::singleShot(0, [done = std::move(done), read = inventory] { done(read); });
        };
        out.unattended = session.get();
        out.presenter = with_presenter ? &presenter : nullptr;
        out.lease_manager_available = [this] {
            return lease;
        };
        out.provenance = provenance;
        out.artifacts = [this](const QString& run_id) {
            artifact_runs.append(run_id);
            artifacts = std::make_shared<const sak::ai::AiRunArtifactStore>(store->root().path(),
                                                                            run_id);
            return artifacts;
        };
        return out;
    }

    bool start(const QJsonObject& flow, FlowRunMode mode) {
        if (!store) {
            return false;
        }
        host = std::make_unique<FlowHarnessHost>(with_runner ? runner : nullptr, seams());
        run_id = FlowRunStore::newRunId();
        const FlowRunStart start{
            .run_id = run_id,
            .mode = mode,
            .driver = FlowRunDriver::Technician,
            .inputs = {},
            .user_message = {},
            .flow_rev = {},
        };
        return host->start(FlowDoc::fromJson(QStringLiteral("t-flow"), flow, {}), start)
            .has_value();
    }

    /// Whether a lease manager is there to serialize mutating calls (the host asks each time).
    void leaseManager(bool available) { lease = available; }

    [[nodiscard]] FlowItemStatus status(const char* node_id) const {
        const FlowRunItem* item = host->currentRun().item(text(node_id));
        return item != nullptr ? item->status : FlowItemStatus::Todo;
    }

    [[nodiscard]] QString reason(const char* node_id) const {
        const FlowRunItem* item = host->currentRun().item(text(node_id));
        return item != nullptr ? item->reason : QString();
    }

    std::expected<QVector<FlowChangeItem>, QString> changes() const {
        auto folder = store.value().runFolder(run_id);
        if (!folder) {
            return std::unexpected(folder.error());
        }
        return FlowChangeLog(std::move(*folder)).read();
    }

    [[nodiscard]] qsizetype changeCount() const {
        return changes().value_or(QVector<FlowChangeItem>()).size();
    }

    [[nodiscard]] bool offersSessionChoice() const {
        return std::ranges::any_of(host->cards(), [](const FlowRunCard& card) {
            return std::ranges::any_of(card.choices, [](const sak::ai::AiApprovalChoice& offer) {
                return offer.choice_id == sak::ai::kAiApprovalChoiceAllowSession ||
                       offer.scope == sak::ai::kAiApprovalScopeSession;
            });
        });
    }
};

/// The run view's progress note on step @p node_id; empty when it shows none.
QString viewNote(const FlowHarnessHost& host, const char* node_id) {
    const QJsonArray items = host.viewJson().value(QStringLiteral("items")).toArray();
    for (const QJsonValue item : items) {
        if (item.toObject().value(QStringLiteral("node_id")).toString() == text(node_id)) {
            return item.toObject().value(QStringLiteral("note")).toString();
        }
    }
    return {};
}

QStringList choiceIds(const FlowRunCard& card) {
    QStringList ids;
    for (const sak::ai::AiApprovalChoice& offer : card.choices) {
        ids.append(offer.choice_id);
    }
    return ids;
}

}  // namespace

class FlowHarnessHostTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void judgeMapsTheEnginesVerdictInAssisted();
    void judgeMapsTheEnginesVerdictInUnattended();
    void assistedAsksOnTheServicesCardBeforeAStep();
    void assistedAsksOnItsOwnCardForAStepTheEngineAllows();
    void approvalIsJudgedAgainBeforeTheStepRuns();
    void assistedCatastrophicStepIsConfirmedOnlyNatively();
    void highStakesStepWithoutANativeDialogIsRefused();
    void unattendedAsksOnceAndRefusesACatastrophicStep();
    void unattendedNotConfirmedDoesNotStart();
    void noRunnerRefusesEveryStepPlainly();
    void approvedCallReachesTheRunnerOnce();
    void refusedRunIsSettledByTheHostAndTheStepFails();
    void eachSettlementKindBecomesTheStepsResult();
    void aStepStoppedAtItsTimeLimitSaysSoAndNamesTheLimit();
    void aFailureThatIsNotATimeoutKeepsItsOwnReason();
    void theTimeoutWordsRecoverAsTheCommandsOwnDid();
    void settlementCarriesExitCodeOutputAndFields();
    void duplicateSettlementIsDropped();
    void mutatingCallIsLoggedByTheSettlementObserver();
    void changeLogHasOnlyThisRunsMutatingCalls();
    void plainStepNeverWritesTheChangeLog();
    void cancelReachesTheRunner();
    void packageStepIntentIsItsOwnStepAndTheRunStart();
    void unattendedDangerQuestionListsEveryPackageStep();
    void unlistedPackageStepIsRefusedInUnattended();
    void pinMatchesNumberModelAndSize();
    void pinRefusesAMismatchAndTheSystemAndBootDisks();
    void pinnedStepIsCheckedOnADiskReadMadeOffTheCall();
    void pinnedStepOnAnotherDiskIsRefusedAndStopsTheRun();
    void cardAnswersAreChecked();
    void runningStepShowsItsLatestNote();
    void anotherRunsNoteIsNotShown();
    void noteIsDroppedWhenTheCallSettles();
    void aPinnedBuiltInStepSkipsOnlyTheObfuscationCheck();
    void theAuthorsCatastrophicIsNeverLiftedByAPin();
    void anUnwatchedAlwaysRunStepIsJudgedWithThePinToo();
    void everyCallCarriesItsRunsArtifactStore();
    void anUnattendedRunMakesItsRestorePointBeforeItOpens();
    void aFailedRestorePointStopsTheRunByDefault();
    void goingOnWithoutTheRestorePointIsAnExplicitChoice();
    void aSlowRestorePointNeverBlocksTheWindow();
    void aRunsArtifactsAreInItsOwnFolderAndNeverThroughALink();

private:
    /// The request id (and call id) the host judged for step @p node_id; empty when none.
    static QString requestOf(const FlowHarnessHost& host, const char* node_id) {
        for (auto it = host.m_judged.cbegin(); it != host.m_judged.cend(); ++it) {
            if (it->request.node_id == text(node_id)) {
                return it.key();
            }
        }
        return {};
    }

    static bool runnable(const FlowHarnessHost& host, const QString& request_id) {
        return host.m_judged.value(request_id).runnable;
    }

    /// The progress notes the host keeps, by call id.
    static QHash<QString, QString> notesKept(const FlowHarnessHost& host) { return host.m_notes; }
};

// The engine's allow, ask and deny on the runner's own query become the runner's Allow, Ask and
// Refuse in Assisted; the author's catastrophic mark raises the query to the policy's own
// catastrophic treatment (a lease, a native confirmation).
void FlowHarnessHostTests::judgeMapsTheEnginesVerdictInAssisted() {
    Rig rig;
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Assisted));
    const FlowVerdict read = rig.host->judge(probe("p-read", kReadTool, kReadCommand, "read_only"));
    QCOMPARE(read.decision, FlowVerdict::Decision::Allow);  // a read follows the policy
    const FlowVerdict change =
        rig.host->judge(probe("p-change", kMutatingTool, kChangeCommand, "system_change"));
    QCOMPARE(change.decision, FlowVerdict::Decision::Ask);  // a command asks in Assisted (D-C7)
    QVERIFY(!change.catastrophic);
    rig.leaseManager(false);
    const FlowVerdict unleased =
        rig.host->judge(probe("p-unleased", kMutatingTool, kWipeCommand, "catastrophic"));
    QCOMPARE(unleased.decision, FlowVerdict::Decision::Refuse);
    QVERIFY2(unleased.reason.contains(QStringLiteral("lease")), qPrintable(unleased.reason));
    rig.leaseManager(true);
    const qsizetype shown = rig.presenter.presented.size();
    const FlowVerdict wipe =
        rig.host->judge(probe("p-wipe", kMutatingTool, kWipeCommand, "catastrophic"));
    QCOMPARE(wipe.decision, FlowVerdict::Decision::Ask);
    QVERIFY(wipe.catastrophic);
    QCOMPARE(rig.presenter.presented.size(), shown + 1);
    QVERIFY(rig.presenter.presented.last().catastrophic);
    QVERIFY(!runnable(*rig.host, QStringLiteral("p-wipe")));
    QVERIFY(rig.runner->startedRequests().isEmpty());  // judging runs nothing
}

// Unattended: allow runs, a call the runner's prepare() refuses is refused, and a catastrophic
// step is the runner's own Unattended refusal (non-refuse, catastrophic), never a step that may
// run.
void FlowHarnessHostTests::judgeMapsTheEnginesVerdictInUnattended() {
    Rig rig;
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    const FlowVerdict read = rig.host->judge(probe("p-read", kReadTool, kReadCommand, "read_only"));
    QCOMPARE(read.decision, FlowVerdict::Decision::Allow);
    QVERIFY(runnable(*rig.host, QStringLiteral("p-read")));
    const FlowVerdict change =
        rig.host->judge(probe("p-change", kMutatingTool, kChangeCommand, "system_change"));
    QCOMPARE(change.decision, FlowVerdict::Decision::Allow);
    rig.runner->setRefusedTool(QStringLiteral("download_file"),
                               QStringLiteral("the download link is not https"));
    const FlowVerdict refused =
        rig.host->judge(probe("p-fetch", "download_file", kReadCommand, "download_only"));
    QCOMPARE(refused.decision, FlowVerdict::Decision::Refuse);
    QCOMPARE(refused.reason, QStringLiteral("the download link is not https"));
    QVERIFY(!runnable(*rig.host, QStringLiteral("p-fetch")));
    const FlowVerdict wipe =
        rig.host->judge(probe("p-wipe", kMutatingTool, kWipeCommand, "catastrophic"));
    QVERIFY(wipe.decision != FlowVerdict::Decision::Allow);
    QVERIFY(wipe.catastrophic);
    QVERIFY(!runnable(*rig.host, QStringLiteral("p-wipe")));
    QVERIFY(rig.presenter.presented.isEmpty());
}

// Step by step: a call the runner reads as a change is asked about on the approval service's own
// card (its payload, its id, the subject the runner's prepare() gave), and nothing runs before
// it is answered.
void FlowHarnessHostTests::assistedAsksOnTheServicesCardBeforeAStep() {
    Rig rig;
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Assisted));
    QCOMPARE(rig.host->cards().size(), 1);
    const FlowRunCard card = rig.host->cards().first();
    QCOMPARE(card.kind, FlowRunCard::Kind::Approval);
    QVERIFY(!card.approval_id.isEmpty());
    QCOMPARE(card.id, card.approval_id);
    QCOMPARE(card.event.approval_id, card.approval_id);
    QVERIFY(!card.native);
    QVERIFY(!rig.offersSessionChoice());
    const QString subject = card.event.subject.command.value_or(QString());
    QVERIFY2(subject.contains(text(kChangeCommand)), qPrintable(subject));
    QTest::qWait(1);
    QCOMPARE(rig.status("restart"), FlowItemStatus::Waiting);
    QVERIFY(rig.runner->startedRequests().isEmpty());
}

// A step the engine allows outright (a download) still gets a card in Assisted, of the host's
// own, offering exactly "allow once" and "reject": never one "for this session". It shows the
// runner's subject, and its answer runs the step.
void FlowHarnessHostTests::assistedAsksOnItsOwnCardForAStepTheEngineAllows() {
    Rig rig;
    QVERIFY(rig.start(chain({downloadStep("fetch", 1)}), FlowRunMode::Assisted));
    QCOMPARE(rig.host->cards().size(), 1);
    const FlowRunCard card = rig.host->cards().first();
    QCOMPARE(card.kind, FlowRunCard::Kind::Approval);
    QVERIFY(card.approval_id.isEmpty());
    QCOMPARE(choiceIds(card),
             QStringList({QString(sak::ai::kAiApprovalChoiceAllowOnce),
                          QString(sak::ai::kAiApprovalChoiceAbort)}));
    QVERIFY(!rig.offersSessionChoice());
    const QString subject = card.event.subject.command.value_or(QString());
    QVERIFY2(subject.contains(QStringLiteral("example.com/tool.zip")), qPrintable(subject));
    QTest::qWait(1);
    QCOMPARE(rig.status("fetch"), FlowItemStatus::Waiting);
    QVERIFY(rig.host->answerCard(card.id, QString(sak::ai::kAiApprovalChoiceAllowOnce), {}));
    QTRY_COMPARE(rig.status("fetch"), FlowItemStatus::Done);
    QCOMPARE(rig.runner->startedRequests().size(), 1);
}

// An approval given, then the runner reads the call again before it runs and refuses it now:
// the step is refused, not run on the old answer.
void FlowHarnessHostTests::approvalIsJudgedAgainBeforeTheStepRuns() {
    Rig rig;
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Assisted));
    QCOMPARE(rig.host->cards().size(), 1);
    const QString card = rig.host->cards().first().id;
    QVERIFY(rig.host->answerCard(card, QString(sak::ai::kAiApprovalChoiceAllowOnce), {}));
    rig.runner->setRefusedTool(text(kMutatingTool), QStringLiteral("the service is gone now"));
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Skipped);
    QVERIFY2(rig.reason("restart").contains(QStringLiteral("the service is gone now")),
             qPrintable(rig.reason("restart")));
    QVERIFY(rig.runner->startedRequests().isEmpty());
}

// A step its author marked catastrophic, in Assisted: the native dialog asks; the page's card
// cannot answer it; the native answer runs it, with the human confirmation the policy needs.
void FlowHarnessHostTests::assistedCatastrophicStepIsConfirmedOnlyNatively() {
    Rig rig;
    QVERIFY(rig.start(chain({shellStep("wipe", kWipeCommand, "catastrophic", 1)}),
                      FlowRunMode::Assisted));
    QCOMPARE(rig.presenter.presented.size(), 1);
    QVERIFY(rig.presenter.presented.first().catastrophic);
    QCOMPARE(rig.host->cards().size(), 1);
    const FlowRunCard card = rig.host->cards().first();
    QVERIFY(card.native);
    const auto from_page =
        rig.host->answerCard(card.id, QString(sak::ai::kAiApprovalChoiceAllowOnce), {});
    QVERIFY(!from_page.has_value());
    QTest::qWait(1);
    QCOMPARE(rig.status("wipe"), FlowItemStatus::Waiting);
    QVERIFY(rig.runner->startedRequests().isEmpty());
    rig.host->decideNative(card.id, QString(sak::ai::kAiApprovalChoiceAllowOnce));
    QTRY_COMPARE(rig.status("wipe"), FlowItemStatus::Done);
    QCOMPARE(rig.runner->startedRequests().size(), 1);
    QVERIFY(rig.runner->startedRequests().first().human_confirmed);
}

void FlowHarnessHostTests::highStakesStepWithoutANativeDialogIsRefused() {
    Rig rig;
    rig.with_presenter = false;
    QVERIFY(rig.start(chain({shellStep("wipe", kWipeCommand, "catastrophic", 1)}),
                      FlowRunMode::Assisted));
    QVERIFY(rig.host->cards().isEmpty());
    QTRY_COMPARE(rig.status("wipe"), FlowItemStatus::Skipped);
    QVERIFY2(rig.reason("wipe").contains(QStringLiteral("native confirmation")),
             qPrintable(rig.reason("wipe")));
    QVERIFY(rig.runner->startedRequests().isEmpty());
}

// Run all: the danger question and the restore-point question, once, before any step; then no
// question at all; a catastrophic step is skipped "refused in Unattended" with a notice, the run
// goes on, and the finish lists the refusal.
void FlowHarnessHostTests::unattendedAsksOnceAndRefusesACatastrophicStep() {
    Rig rig;
    QVERIFY(
        rig.start(chain({shellStep("wipe", kWipeCommand, "catastrophic", 1), readStep("scan", 2)}),
                  FlowRunMode::Unattended));
    const QList<sak::ai::UnattendedPromptKind> up_front{
        sak::ai::UnattendedPromptKind::Danger,
        sak::ai::UnattendedPromptKind::RestorePoint,
    };
    QVERIFY(rig.prompts == up_front);
    QCOMPARE(rig.status("wipe"), FlowItemStatus::Skipped);
    QVERIFY2(rig.reason("wipe").contains(QStringLiteral("refused in Unattended")),
             qPrintable(rig.reason("wipe")));
    const QStringList notices = rig.host->currentRun().notices;
    QVERIFY(std::ranges::any_of(notices, [](const QString& notice) {
        return notice.contains(QStringLiteral("refused in Unattended"));
    }));
    QVERIFY(rig.host->cards().isEmpty());
    QTRY_VERIFY(rig.host->currentRun().state != FlowRunState::Open);
    QCOMPARE(rig.status("scan"), FlowItemStatus::Done);
    QCOMPARE(rig.runner->startedRequests().size(), 1);  // the scan; never the wipe
    QCOMPARE(rig.prompts.size(), 2);
    QVERIFY(rig.presenter.presented.isEmpty());
    const QJsonArray refused = rig.host->viewJson()
                                   .value(QStringLiteral("finish"))
                                   .toObject()
                                   .value(QStringLiteral("refused"))
                                   .toArray();
    QCOMPARE(refused.size(), 1);
    QCOMPARE(refused.at(0).toObject().value(QStringLiteral("title")).toString(),
             QStringLiteral("Run wipe"));
}

void FlowHarnessHostTests::unattendedNotConfirmedDoesNotStart() {
    Rig rig;
    rig.danger_answer = sak::ai::UnattendedPromptChoice::Cancel;
    QVERIFY(!rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    QCOMPARE(rig.prompts.size(), 1);
    QVERIFY(rig.host->currentRun().items.isEmpty());
    QVERIFY(!rig.host->isOpen());
}

// Until a tool runner is connected, every step is refused with one plain reason, in both modes,
// and nothing is asked about or run.
void FlowHarnessHostTests::noRunnerRefusesEveryStepPlainly() {
    Rig unattended;
    unattended.with_runner = false;
    QVERIFY(unattended.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                             FlowRunMode::Unattended));
    QTRY_COMPARE(unattended.status("restart"), FlowItemStatus::Skipped);
    QVERIFY2(unattended.reason("restart").contains(kFlowToolRunnerNotConnected),
             qPrintable(unattended.reason("restart")));

    Rig assisted;
    assisted.with_runner = false;
    QVERIFY(assisted.start(chain({readStep("scan", 1)}), FlowRunMode::Assisted));
    QVERIFY(assisted.host->cards().isEmpty());
    QCOMPARE(assisted.status("scan"), FlowItemStatus::Skipped);
    const FlowVerdict verdict =
        assisted.host->judge(probe("p-read", kReadTool, kReadCommand, "read_only"));
    QCOMPARE(verdict.decision, FlowVerdict::Decision::Refuse);
    QCOMPARE(verdict.reason, QString(kFlowToolRunnerNotConnected));
    QVERIFY(unattended.own_runner.startedRequests().isEmpty());
    QVERIFY(assisted.own_runner.startedRequests().isEmpty());
}

// An approved step reaches the runner's run() exactly once, as the harness's tool call: the flow
// tool's name, the real substituted command, the request id as its call id; it settles once.
void FlowHarnessHostTests::approvedCallReachesTheRunnerOnce() {
    Rig rig;
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Assisted));
    QCOMPARE(rig.host->cards().size(), 1);
    const QString card = rig.host->cards().first().id;
    QVERIFY(rig.host->answerCard(card, QString(sak::ai::kAiApprovalChoiceAllowOnce), {}));
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Done);
    QCOMPARE(rig.runner->startedRequests().size(), 1);
    const sak::ai::AiToolRunRequest sent = rig.runner->startedRequests().first();
    const QString request_id = requestOf(*rig.host, "restart");
    QCOMPARE(sent.call.call_id, request_id);
    QCOMPARE(sent.call.name, text(kMutatingTool));
    const QJsonObject args = QJsonDocument::fromJson(sent.call.arguments_json.toUtf8()).object();
    QCOMPARE(args.value(QStringLiteral("command")).toString(), text(kChangeCommand));
    QCOMPARE(sent.item_id, QStringLiteral("restart"));
    QCOMPARE(sent.context.access_mode, sak::ai::AiAccessMode::AssistedFullAccess);
    QVERIFY(!sent.human_confirmed);
    QCOMPARE(rig.runner->deliveryCount(request_id), 1);
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QCOMPARE(logged->size(), 1);
    QCOMPARE(
        logged->first().approval,
        QStringLiteral("approval %1: %2").arg(card, QString(sak::ai::kAiApprovalChoiceAllowOnce)));
}

// The runner refuses run() (too many calls in flight): it never settles there, so the host
// settles it as refused; the step fails with the refusal's words and nothing is logged.
void FlowHarnessHostTests::refusedRunIsSettledByTheHostAndTheStepFails() {
    Rig rig;
    rig.runner->setHoldRuns(true);
    for (qsizetype busy = 0; busy < sak::ai::kAiMaxParallelReadCalls; ++busy) {
        sak::ai::AiToolRunRequest other;
        other.call.call_id = QStringLiteral("busy-%1").arg(busy);
        other.call.name = text(kReadTool);
        QVERIFY(rig.runner->run(other).has_value());
    }
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Failed);
    QCOMPARE(rig.reason("restart"),
             sak::ai::aiToolRunRefusalText(sak::ai::AiToolRunRefusal::TooManyInFlight));
    QCOMPARE(rig.runner->startedRequests().size(), sak::ai::kAiMaxParallelReadCalls);
    QCOMPARE(rig.runner->deliveryCount(requestOf(*rig.host, "restart")), 0);
    QCOMPARE(rig.changeCount(), 0);
}

// Output is the tool's result (failed when the tool says so); Error, Cancelled and Interrupted
// fail the step with their reason.
void FlowHarnessHostTests::eachSettlementKindBecomesTheStepsResult() {
    struct Case {
        const char* name{""};
        AiToolSettlementKind kind{AiToolSettlementKind::Output};
        bool tool_failed{false};
        const char* failure{""};
        FlowItemStatus status{FlowItemStatus::Done};
    };
    const QList<Case> cases{
        {.name = "output", .kind = AiToolSettlementKind::Output, .status = FlowItemStatus::Done},
        {.name = "tool failure",
         .kind = AiToolSettlementKind::Output,
         .tool_failed = true,
         .failure = "the tool said no",
         .status = FlowItemStatus::Failed},
        {.name = "error",
         .kind = AiToolSettlementKind::Error,
         .failure = "the handler threw",
         .status = FlowItemStatus::Failed},
        {.name = "cancelled",
         .kind = AiToolSettlementKind::Cancelled,
         .failure = "cancelled: the batch ended",
         .status = FlowItemStatus::Failed},
        {.name = "interrupted",
         .kind = AiToolSettlementKind::Interrupted,
         .failure = "interrupted: stopped",
         .status = FlowItemStatus::Failed},
    };
    for (const Case& one : cases) {
        Rig rig;
        rig.runner->scriptTool(text(kReadTool),
                               AiFakeToolRunner::Script{
                                   .kind = one.kind,
                                   .output = {},
                                   .visible_output = {},
                                   .failure_reason = text(one.failure),
                                   .tool_reported_failure = one.tool_failed,
                               });
        QVERIFY2(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended), one.name);
        QTRY_VERIFY2(rig.status("scan") == one.status, one.name);
        QVERIFY2(rig.reason("scan") == text(one.failure),
                 qPrintable(QStringLiteral("%1: %2").arg(text(one.name), rig.reason("scan"))));
    }
}

// A command stopped at its time limit fails its step in words that name the limit, from the
// step's own timeout_seconds (seconds under two minutes, minutes and any seconds left over from
// two, one of a unit singular), and say it may just need longer, never that it is safe to run
// again. A command run by the elevated helper reads the same. The runner puts the step's name in
// front.
void FlowHarnessHostTests::aStepStoppedAtItsTimeLimitSaysSoAndNamesTheLimit() {
    struct Case {
        int timeout_seconds;
        bool elevated;
        const char* when;
    };
    const QList<Case> cases{
        {.timeout_seconds = 3600, .elevated = false, .when = "after 60 minutes"},
        {.timeout_seconds = 3600, .elevated = true, .when = "after 60 minutes"},
        {.timeout_seconds = 90, .elevated = false, .when = "after 90 seconds"},
        {.timeout_seconds = 120, .elevated = false, .when = "after 2 minutes"},
        {.timeout_seconds = 121, .elevated = true, .when = "after 2 minutes 1 second"},
        {.timeout_seconds = 3690, .elevated = false, .when = "after 61 minutes 30 seconds"},
        {.timeout_seconds = 0, .elevated = false, .when = "at its time limit"},
    };
    for (const Case& one : cases) {
        const QString row =
            QStringLiteral("%1 s, elevated %2").arg(one.timeout_seconds).arg(one.elevated);
        Rig rig;
        rig.runner->scriptTool(text(kReadTool), timedOutScript(one.elevated));
        QVERIFY2(rig.start(chain({timedReadStep("scan", one.timeout_seconds, 1)}),
                           FlowRunMode::Unattended),
                 qPrintable(row));
        QTRY_VERIFY2(rig.status("scan") == FlowItemStatus::Failed, qPrintable(row));
        const QString words = timedOutWords(text(one.when));
        QVERIFY2(rig.reason("scan") == words, qPrintable(row + u'\n' + rig.reason("scan")));
        QCOMPARE(rig.host->currentRun().stop_reason,
                 QStringLiteral("\"Run scan\" failed: ") + words);
    }
}

// Only a command's own timed_out makes a timeout: a failure that is not one, and a call canceled
// or interrupted whatever its output says, keep the reason they settled with.
void FlowHarnessHostTests::aFailureThatIsNotATimeoutKeepsItsOwnReason() {
    const QString timed_out_output = QStringLiteral(R"({"success":false,"timed_out":true})");
    const QList<AiFakeToolRunner::Script> scripts{
        {.kind = AiToolSettlementKind::Output,
         .output = QStringLiteral(R"({"success":false,"timed_out":false,"exit_code":5})"),
         .visible_output = {},
         .failure_reason = QStringLiteral("the tool said no"),
         .tool_reported_failure = true},
        {.kind = AiToolSettlementKind::Cancelled,
         .output = timed_out_output,
         .visible_output = {},
         .failure_reason = QStringLiteral("cancelled: the batch ended"),
         .tool_reported_failure = false},
        {.kind = AiToolSettlementKind::Interrupted,
         .output = timed_out_output,
         .visible_output = {},
         .failure_reason = QStringLiteral("interrupted: stopped"),
         .tool_reported_failure = false},
    };
    for (const AiFakeToolRunner::Script& script : scripts) {
        Rig rig;
        rig.runner->scriptTool(text(kReadTool), script);
        QVERIFY(rig.start(chain({timedReadStep("scan", 3600, 1)}), FlowRunMode::Unattended));
        QTRY_COMPARE(rig.status("scan"), FlowItemStatus::Failed);
        QCOMPARE(rig.reason("scan"), script.failure_reason);
    }
}

// The recovery policy reads a step's failure words: the timeout's words lead it where the
// command's own "Command timed out" did, for a read and for a change.
void FlowHarnessHostTests::theTimeoutWordsRecoverAsTheCommandsOwnDid() {
    const QString words = timedOutWords(QStringLiteral("after 60 minutes"));
    for (const char* risk : {"read_only", "system_change"}) {
        sak::ai::AiFailureContext context;
        context.workflow_id = QStringLiteral("t-flow");
        context.phase_id = QStringLiteral("scan");
        context.phase_type = QStringLiteral("tool_action");
        context.tool_name = text(kReadTool);
        context.risk = text(risk);
        context.error_message = QStringLiteral("Command timed out");
        const sak::ai::AiRecoveryDecision before =
            sak::ai::AiRecoveryPolicy::classifyFailure(context);
        context.error_message = words;
        const sak::ai::AiRecoveryDecision after =
            sak::ai::AiRecoveryPolicy::classifyFailure(context);
        // What the policy decides; its reason quotes the failure's own words, so it is left out.
        const auto decided = [](const sak::ai::AiRecoveryDecision& decision) {
            QJsonObject fields = decision.toJson();
            fields.remove(QStringLiteral("reason"));
            return fields;
        };
        QVERIFY2(decided(after) == decided(before),
                 qPrintable(QString::fromUtf8(QJsonDocument(after.toJson()).toJson())));
    }
}

// The runner's exit code, its output's hash and first lines, and the output's fields are what
// the step's evidence and a later step's ${result_...} read.
void FlowHarnessHostTests::settlementCarriesExitCodeOutputAndFields() {
    Rig rig;
    rig.runner->setHoldRuns(true);
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 1);
    const QJsonObject output{
        {QStringLiteral("success"), true},
        {QStringLiteral("path"), QStringLiteral("C:\\out\\report.txt")},
    };
    sak::ai::AiToolSettlement settlement =
        reported(rig.runner->startedRequests().first(), output, false);
    settlement.exit_code = kReportedExitCode;
    settlement.visible_output = QStringLiteral("first line\nsecond line");
    rig.runner->settleForTest(settlement);
    QTRY_COMPARE(rig.status("scan"), FlowItemStatus::Done);
    const FlowRunItem* item = rig.host->currentRun().item(QStringLiteral("scan"));
    QVERIFY(item != nullptr);
    QCOMPARE(item->result.value(QStringLiteral("exit_code")).toInt(), kReportedExitCode);
    QCOMPARE(item->result.value(QStringLiteral("path")).toString(),
             QStringLiteral("C:\\out\\report.txt"));
    const QString sha = QString::fromLatin1(
        QCryptographicHash::hash(compact(output).toUtf8(), QCryptographicHash::Sha256).toHex());
    QVERIFY2(item->evidence.contains(QStringLiteral("output sha256 ") + sha),
             qPrintable(item->evidence));
    QVERIFY2(item->evidence.contains(QStringLiteral("first line")), qPrintable(item->evidence));
}

// A second settlement of one call is dropped and counted: the step's result is taken once and
// the change log has the call once.
void FlowHarnessHostTests::duplicateSettlementIsDropped() {
    Rig rig;
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Done);
    QCOMPARE(rig.changeCount(), 1);
    QCOMPARE(rig.runner->deliveredSettlements().size(), 1);
    const sak::ai::AiToolSettlement once = rig.runner->deliveredSettlements().first();
    rig.host->toolCallSettled(once);   // the change log's hook, a second time
    Q_EMIT rig.runner->settled(once);  // the result's signal, a second time
    QCOMPARE(rig.host->duplicateSettlements(), 2);
    QCOMPARE(rig.changeCount(), 1);
    QCOMPARE(rig.status("restart"), FlowItemStatus::Done);
    QCOMPARE(rig.runner->contractViolations(), 0);
}

// The observer records a mutating call of this run when it settles: what ran (redacted), how it
// was approved, its exit code, whether it was elevated, its class and the restore point.
void FlowHarnessHostTests::mutatingCallIsLoggedByTheSettlementObserver() {
    Rig rig;
    rig.restore_answer = sak::ai::UnattendedPromptChoice::Accept;
    rig.runner->setHoldRuns(true);
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 1);
    QCOMPARE(rig.changeCount(), 0);  // nothing is recorded before the call settles
    sak::ai::AiToolSettlement settlement = reported(rig.runner->startedRequests().first(),
                                                    QJsonObject{{QStringLiteral("success"), true}},
                                                    true);
    settlement.exit_code = 0;
    rig.runner->settleForTest(settlement);
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Done);
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QCOMPARE(logged->size(), 1);
    const FlowChangeItem& item = logged->first();
    QCOMPARE(item.node_id, QStringLiteral("restart"));
    QCOMPARE(item.approval, QStringLiteral("unattended session %1").arg(rig.run_id));
    QCOMPARE(item.policy_class, QStringLiteral("system_change"));
    QCOMPARE(item.exit_code, 0);
    QVERIFY(item.elevated);
    QCOMPARE(item.status, QStringLiteral("succeeded"));
    QCOMPARE(item.restore_point, QStringLiteral("created when Unattended started"));
    QVERIFY2(item.command.contains(QStringLiteral("Restart-Service")), qPrintable(item.command));
}

// Two runs share one runner: each run's change log has its own mutating call only, never the
// other run's, and never a read-only call.
void FlowHarnessHostTests::changeLogHasOnlyThisRunsMutatingCalls() {
    Rig rig;
    rig.runner->setHoldRuns(true);
    Rig other;
    other.runner = rig.runner;
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1),
                             readStep("scan", 2)}),
                      FlowRunMode::Unattended));
    QVERIFY(other.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                        FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 2);
    const QString mine = requestOf(*rig.host, "restart");
    const QString theirs = requestOf(*other.host, "restart");
    QVERIFY(mine != theirs);

    QVERIFY(rig.runner->finish(theirs));
    QTRY_COMPARE(other.status("restart"), FlowItemStatus::Done);
    QCOMPARE(other.changeCount(), 1);
    QCOMPARE(rig.changeCount(), 0);  // another run's call is not this run's change
    QCOMPARE(rig.status("restart"), FlowItemStatus::Running);

    QVERIFY(rig.runner->finish(mine));
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Done);
    QTRY_COMPARE(rig.runner->startedRequests().size(), 3);
    QVERIFY(rig.runner->finish(requestOf(*rig.host, "scan")));
    QTRY_COMPARE(rig.status("scan"), FlowItemStatus::Done);
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QCOMPARE(logged->size(), 1);  // the change, never the read
    QCOMPARE(logged->first().node_id, QStringLiteral("restart"));
    QCOMPARE(other.changeCount(), 1);
}

void FlowHarnessHostTests::plainStepNeverWritesTheChangeLog() {
    Rig rig;
    const QJsonObject look =
        node(QStringLiteral("look"), QStringLiteral("step"), QStringLiteral("Look"), 1);
    QVERIFY(rig.start(chain({look}), FlowRunMode::Assisted));
    QCOMPARE(rig.host->cards().size(), 1);
    const FlowRunCard card = rig.host->cards().first();
    QCOMPARE(card.kind, FlowRunCard::Kind::Evidence);
    QVERIFY(rig.host->answerCard(card.id, QStringLiteral("done"), QStringLiteral("all clean")));
    QCOMPARE(rig.status("look"), FlowItemStatus::Done);
    QTest::qWait(1);
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QVERIFY(logged->isEmpty());
    QVERIFY(rig.runner->startedRequests().isEmpty());
}

// Stop reaches the runner's cancel: the running call is stopped, settles interrupted with the
// technician's reason, the step fails, and the run closes. It was running, so it is logged.
void FlowHarnessHostTests::cancelReachesTheRunner() {
    Rig rig;
    rig.runner->setHoldRuns(true);
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 1);
    const QString call = rig.runner->startedRequests().first().call.call_id;
    QVERIFY(rig.runner->isHeld(call));
    QCOMPARE(rig.status("restart"), FlowItemStatus::Running);
    rig.host->cancelRun(QStringLiteral("stopped by the test"));
    QVERIFY(!rig.runner->isHeld(call));
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Failed);
    QVERIFY2(rig.reason("restart").contains(QStringLiteral("stopped by the test")),
             qPrintable(rig.reason("restart")));
    QTRY_VERIFY(rig.host->currentRun().state != FlowRunState::Open);
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QCOMPARE(logged->size(), 1);
    QCOMPARE(logged->first().status, QStringLiteral("failed"));
}

// What the package guard reads as the request for a package step of the technician's run: that
// step's own title and body, and the run start naming the workflow. Never another step's words.
void FlowHarnessHostTests::packageStepIntentIsItsOwnStepAndTheRunStart() {
    Rig rig;
    QVERIFY(rig.start(chain({packageStep("browser",
                                         "Install the browser",
                                         "Put Firefox on the PC for the customer.",
                                         "firefox",
                                         1),
                             packageStep("viewer",
                                         "Install the viewer",
                                         "Add a PDF reader the office uses.",
                                         "sumatrapdf",
                                         2)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 2);
    const QString first = rig.runner->startedRequests().at(0).context.user_message;
    const QString second = rig.runner->startedRequests().at(1).context.user_message;
    const QString marker = QString(kFlowRunStartMarker).arg(QStringLiteral("Check the disk"));
    QCOMPARE(first,
             flowPackageIntent(QStringLiteral("Install the browser"),
                               QStringLiteral("Put Firefox on the PC for the customer."),
                               QStringLiteral("Check the disk")));
    QVERIFY2(first.startsWith(QStringLiteral("Install the browser\n")), qPrintable(first));
    QVERIFY2(first.endsWith(marker), qPrintable(first));
    QVERIFY2(!first.contains(QStringLiteral("viewer")) && !first.contains(QStringLiteral("PDF")),
             qPrintable(first));
    QVERIFY2(second.contains(QStringLiteral("Add a PDF reader the office uses.")) &&
                 second.endsWith(marker) && !second.contains(QStringLiteral("Firefox")),
             qPrintable(second));
}

// Run all names every package step on its one danger question: its title, its package operation
// and the package it names; a step that is no package step is not listed.
void FlowHarnessHostTests::unattendedDangerQuestionListsEveryPackageStep() {
    Rig rig;
    QVERIFY(rig.start(chain({packageStep("browser", "Install the browser", "", "firefox", 1),
                             readStep("scan", 2),
                             packageStep("viewer", "Install the viewer", "", "sumatrapdf", 3)}),
                      FlowRunMode::Unattended));
    QVERIFY2(rig.danger_body.contains(
                 QStringLiteral("Install the browser: sak_package_manager install (firefox)")),
             qPrintable(rig.danger_body));
    QVERIFY2(rig.danger_body.contains(
                 QStringLiteral("Install the viewer: sak_package_manager install (sumatrapdf)")),
             qPrintable(rig.danger_body));
    QVERIFY2(!rig.danger_body.contains(QStringLiteral("Run scan")), qPrintable(rig.danger_body));
    QTRY_COMPARE(rig.status("viewer"), FlowItemStatus::Done);  // listed steps run
}

// A package step the danger question did not list is refused in Unattended, plainly, and the
// runner is not asked; a listed one runs.
void FlowHarnessHostTests::unlistedPackageStepIsRefusedInUnattended() {
    Rig rig;
    QVERIFY(rig.start(chain({packageStep("browser", "Install the browser", "", "firefox", 1)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.status("browser"), FlowItemStatus::Done);
    FlowActionRequest extra = probe("p-extra", "sak_package_manager", "", "system_change");
    extra.operation = QStringLiteral("install");
    extra.args = QJsonObject{{QStringLiteral("package_id"), QStringLiteral("7zip")}};
    const FlowVerdict verdict = rig.host->judge(extra);
    QCOMPARE(verdict.decision, FlowVerdict::Decision::Refuse);
    QCOMPARE(verdict.reason, QString(kFlowUnlistedPackageRefusal));
    QVERIFY(!runnable(*rig.host, QStringLiteral("p-extra")));
    QCOMPARE(rig.runner->startedRequests().size(), 1);  // the listed step only
}

void FlowHarnessHostTests::pinMatchesNumberModelAndSize() {
    const sak::PartitionInventory inventory = inventoryWith(disk(kPinnedDisk, kPinnedModel));
    const auto matched = checkFlowPin(pinOf(kPinnedDisk, kPinnedModel), inventory);
    QVERIFY2(matched.has_value(), qPrintable(matched ? QString() : matched.error()));
    QJsonObject as_text = pinOf(kPinnedDisk, kPinnedModel);
    as_text.insert(QStringLiteral("disk_number"), QString::number(kPinnedDisk));
    QVERIFY(checkFlowPin(as_text, inventory).has_value());
}

void FlowHarnessHostTests::pinRefusesAMismatchAndTheSystemAndBootDisks() {
    const sak::PartitionInventory inventory = inventoryWith(disk(kPinnedDisk, kPinnedModel));
    const auto other_model = checkFlowPin(pinOf(kPinnedDisk, "Samsung T7"), inventory);
    QVERIFY2(!other_model && other_model.error().contains(QStringLiteral("not the pinned")),
             qPrintable(other_model ? QString() : other_model.error()));
    QJsonObject other_size = pinOf(kPinnedDisk, kPinnedModel);
    other_size.insert(QStringLiteral("size_bytes"), QString::number(kPinnedSize + 1));
    QVERIFY(!checkFlowPin(other_size, inventory).has_value());
    QVERIFY(!checkFlowPin(pinOf(kPinnedDisk + 1, kPinnedModel), inventory).has_value());

    sak::PartitionDiskInfo system = disk(kPinnedDisk, kPinnedModel);
    system.is_system = true;
    const auto as_system = checkFlowPin(pinOf(kPinnedDisk, kPinnedModel), inventoryWith(system));
    QVERIFY2(!as_system && as_system.error().contains(QStringLiteral("system/boot disk")),
             qPrintable(as_system ? QString() : as_system.error()));
    sak::PartitionDiskInfo boot = disk(kPinnedDisk, kPinnedModel);
    boot.is_boot = true;
    const auto as_boot = checkFlowPin(pinOf(kPinnedDisk, kPinnedModel), inventoryWith(boot));
    QVERIFY2(!as_boot && as_boot.error().contains(QStringLiteral("system/boot disk")),
             qPrintable(as_boot ? QString() : as_boot.error()));
}

// The disks are read off the call before the run starts (nothing waits for them on this
// thread), the pinned step is checked against that read and runs, and the read is made again
// after it. Its change names the pinned disk.
void FlowHarnessHostTests::pinnedStepIsCheckedOnADiskReadMadeOffTheCall() {
    Rig rig;
    QVERIFY(rig.start(chain({pinned(shellStep("tidy", "Remove-Item D:\\old", "destructive", 1),
                                    text(kPinnedModel))}),
                      FlowRunMode::Unattended));
    QCOMPARE(rig.reads, 1);
    QVERIFY(rig.host->currentRun().items.isEmpty());  // the start waits for the read
    QTRY_COMPARE(rig.status("tidy"), FlowItemStatus::Done);
    QCOMPARE(rig.reads, 2);
    QCOMPARE(rig.runner->startedRequests().size(), 1);
    const auto logged = rig.changes();
    QVERIFY2(logged.has_value(), qPrintable(logged ? QString() : logged.error()));
    QCOMPARE(logged->size(), 1);
    QVERIFY2(logged->first().target.startsWith(QStringLiteral("disk 3 (WD Blue SN570")),
             qPrintable(logged->first().target));
}

void FlowHarnessHostTests::pinnedStepOnAnotherDiskIsRefusedAndStopsTheRun() {
    Rig rig;
    rig.inventory = inventoryWith(disk(kPinnedDisk, "Samsung T7"));
    QVERIFY(rig.start(chain({pinned(shellStep("tidy", "Remove-Item D:\\old", "destructive", 1),
                                    text(kPinnedModel)),
                             readStep("scan", 2)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.status("tidy"), FlowItemStatus::Skipped);
    QVERIFY2(rig.reason("tidy").contains(QStringLiteral("pinned")), qPrintable(rig.reason("tidy")));
    QVERIFY(rig.host->currentRun().stopping);
    QCOMPARE(rig.status("scan"), FlowItemStatus::Skipped);
    QVERIFY(rig.runner->startedRequests().isEmpty());

    Rig system_rig;
    sak::PartitionDiskInfo system = disk(kPinnedDisk, kPinnedModel);
    system.is_system = true;
    system_rig.inventory = inventoryWith(system);
    QVERIFY(
        system_rig.start(chain({pinned(shellStep("tidy", "Remove-Item D:\\old", "destructive", 1),
                                       text(kPinnedModel))}),
                         FlowRunMode::Unattended));
    QTRY_COMPARE(system_rig.status("tidy"), FlowItemStatus::Skipped);
    QVERIFY2(system_rig.reason("tidy").contains(QStringLiteral("system/boot disk")),
             qPrintable(system_rig.reason("tidy")));
    QVERIFY(system_rig.runner->startedRequests().isEmpty());
}

void FlowHarnessHostTests::cardAnswersAreChecked() {
    Rig rig;
    QVERIFY(rig.start(chain({downloadStep("fetch", 1)}), FlowRunMode::Assisted));
    QVERIFY(!rig.host->answerCard(QStringLiteral("no-such-card"), QStringLiteral("x"), {}));
    const QString card = rig.host->cards().first().id;
    QVERIFY(!rig.host->answerCard(card, QString(sak::ai::kAiApprovalChoiceAllowSession), {}));
    QVERIFY(!rig.host->answerCard(card, QStringLiteral("approve"), {}));
    QCOMPARE(rig.host->cards().size(), 1);
    // An answer is taken once: the card is gone after the first.
    QVERIFY(rig.host->answerCard(card, QString(sak::ai::kAiApprovalChoiceAbort), {}));
    QVERIFY(!rig.host->answerCard(card, QString(sak::ai::kAiApprovalChoiceAllowOnce), {}));
    QTRY_COMPARE(rig.status("fetch"), FlowItemStatus::Skipped);
    QVERIFY(rig.runner->startedRequests().isEmpty());
}

// A running call's progress note (the runner's noteReported) is its step's note in the run view,
// the latest one, and the view is told each time.
void FlowHarnessHostTests::runningStepShowsItsLatestNote() {
    Rig rig;
    rig.runner->setHoldRuns(true);
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 1);
    const QString call = rig.runner->startedRequests().first().call.call_id;
    QVERIFY(viewNote(*rig.host, "restart").isEmpty());
    const QSignalSpy changed(rig.host.get(), &FlowHarnessHost::viewChanged);
    QVERIFY(rig.runner->emitNote(call, QStringLiteral("Stopping the spooler")));
    QVERIFY(rig.runner->emitNote(call, QStringLiteral("Starting the spooler")));
    QCOMPARE(viewNote(*rig.host, "restart"), QStringLiteral("Starting the spooler"));
    QCOMPARE(changed.count(), 2);
    QVERIFY(rig.runner->finish(call));
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Done);
}

// The runner is shared: another run's note is not this run's. Its view does not change and it
// keeps nothing; the other run shows the note on its own step.
void FlowHarnessHostTests::anotherRunsNoteIsNotShown() {
    Rig rig;
    rig.runner->setHoldRuns(true);
    Rig other;
    other.runner = rig.runner;
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Unattended));
    QVERIFY(other.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                        FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 2);
    const QString mine = requestOf(*rig.host, "restart");
    const QString theirs = requestOf(*other.host, "restart");
    const QSignalSpy changed(rig.host.get(), &FlowHarnessHost::viewChanged);
    QVERIFY(rig.runner->emitNote(theirs, QStringLiteral("Their note")));
    QVERIFY(viewNote(*rig.host, "restart").isEmpty());
    QVERIFY(notesKept(*rig.host).isEmpty());
    QCOMPARE(changed.count(), 0);
    QCOMPARE(viewNote(*other.host, "restart"), QStringLiteral("Their note"));
    QVERIFY(rig.runner->finish(mine));
    QVERIFY(rig.runner->finish(theirs));
    QTRY_COMPARE(other.status("restart"), FlowItemStatus::Done);
}

// The note goes with its call: once the call settles the step shows none and the host keeps
// none, and the runner takes no note for a settled call.
void FlowHarnessHostTests::noteIsDroppedWhenTheCallSettles() {
    Rig rig;
    rig.runner->setHoldRuns(true);
    QVERIFY(rig.start(chain({shellStep("restart", kChangeCommand, "system_change", 1)}),
                      FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 1);
    const QString call = rig.runner->startedRequests().first().call.call_id;
    QVERIFY(rig.runner->emitNote(call, QStringLiteral("Restarting the spooler")));
    QCOMPARE(viewNote(*rig.host, "restart"), QStringLiteral("Restarting the spooler"));
    QVERIFY(rig.runner->finish(call));
    QTRY_COMPARE(rig.status("restart"), FlowItemStatus::Done);
    QVERIFY(viewNote(*rig.host, "restart").isEmpty());
    QVERIFY(notesKept(*rig.host).isEmpty());
    QVERIFY(!rig.runner->emitNote(call, QStringLiteral("too late")));
    QVERIFY(notesKept(*rig.host).isEmpty());
}

// Unattended: a step whose command carries a compiled-in built-in's pin (the program's seam)
// skips only the uninspectable-command refusal and runs. The same step with no pin, or with a
// command one character away from the pinned one, is refused as before.
void FlowHarnessHostTests::aPinnedBuiltInStepSkipsOnlyTheObfuscationCheck() {
    Rig pinned_run;
    pinned_run.runner->scriptPreparation(text(kMutatingTool), indirectPreparation());
    pinned_run.provenance = pinnedAt("p-pin");
    QVERIFY(pinned_run.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    const FlowVerdict allowed =
        pinned_run.host->judge(probe("p-pin", kMutatingTool, kIndirectCommand, "system_change"));
    QCOMPARE(allowed.decision, FlowVerdict::Decision::Allow);
    QVERIFY(runnable(*pinned_run.host, QStringLiteral("p-pin")));
    FlowActionRequest other = probe("p-other", kMutatingTool, kIndirectCommand, "system_change");
    other.node_id = QStringLiteral("p-pin");
    other.args.insert(QStringLiteral("command"), text(kIndirectCommand) + u' ');
    const FlowVerdict refused_other = pinned_run.host->judge(other);
    QCOMPARE(refused_other.decision, FlowVerdict::Decision::Refuse);

    Rig plain_run;
    plain_run.runner->scriptPreparation(text(kMutatingTool), indirectPreparation());
    QVERIFY(plain_run.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    const FlowVerdict refused =
        plain_run.host->judge(probe("p-pin", kMutatingTool, kIndirectCommand, "system_change"));
    QCOMPARE(refused.decision, FlowVerdict::Decision::Refuse);
    QVERIFY2(refused.reason.contains(QStringLiteral("cannot be inspected")),
             qPrintable(refused.reason));
}

// A pin lifts a catastrophic gate only when the policy set it for indirection alone. A step the
// author marks catastrophic stays catastrophic with the same pin: Unattended refuses it.
void FlowHarnessHostTests::theAuthorsCatastrophicIsNeverLiftedByAPin() {
    Rig rig;
    rig.runner->scriptPreparation(text(kMutatingTool), indirectPreparation(true));
    rig.provenance = pinnedAt(nullptr);
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    const FlowVerdict lifted =
        rig.host->judge(probe("p-change", kMutatingTool, kIndirectCommand, "system_change"));
    QCOMPARE(lifted.decision, FlowVerdict::Decision::Allow);
    const FlowVerdict marked =
        rig.host->judge(probe("p-marked", kMutatingTool, kIndirectCommand, "catastrophic"));
    QVERIFY(marked.decision != FlowVerdict::Decision::Allow);
    QVERIFY(marked.catastrophic);
    QVERIFY(!runnable(*rig.host, QStringLiteral("p-marked")));
}

// Nobody watching (stopUnwatched): the always-run step the stop walks to is judged by the engine
// with the build's pin as well, so a pinned built-in step runs; with no pin it is not run.
void FlowHarnessHostTests::anUnwatchedAlwaysRunStepIsJudgedWithThePinToo() {
    const QJsonObject flow = chain({
        readStep("scan", 1),
        always(shellStep("tidy-always", kIndirectCommand, "system_change", 2)),
    });
    for (const bool with_pin : {true, false}) {
        Rig rig;
        rig.runner->setHoldRuns(true);
        rig.runner->scriptPreparation(text(kMutatingTool), indirectPreparation());
        if (with_pin) {
            rig.provenance = pinnedAt("tidy-always");
        }
        QVERIFY(rig.start(flow, FlowRunMode::Unattended));
        QTRY_COMPARE(rig.runner->startedRequests().size(), 1);  // the scan, held
        rig.host->stopUnwatched(QStringLiteral("the chat went away"));
        if (with_pin) {
            QTRY_COMPARE(rig.runner->startedRequests().size(), 2);
            QCOMPARE(rig.runner->startedRequests().last().call.name, text(kMutatingTool));
        } else {
            QTRY_VERIFY(rig.host->currentRun().state != FlowRunState::Open);
            QCOMPARE(rig.runner->startedRequests().size(), 1);
            QVERIFY(rig.status("tidy-always") != FlowItemStatus::Done);
        }
    }
}

// A run's files go to its own store, asked for once with the run's id, and every call of the
// run carries it (a download, an offline bundle, an app action's report are written there).
void FlowHarnessHostTests::everyCallCarriesItsRunsArtifactStore() {
    Rig rig;
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 1);
    QCOMPARE(rig.artifact_runs, QStringList{rig.run_id});
    QVERIFY(rig.artifacts != nullptr);
    QCOMPARE(rig.runner->startedRequests().first().context.artifacts.get(), rig.artifacts.get());
}

// The program's store (AiRunArtifactStore over the run store's held root) keeps a run's files
// in that run's own folder, so the run's folder holds everything of it; and a junction planted
// where the run's folder goes is refused, never followed out of the run store.
void FlowHarnessHostTests::aRunsArtifactsAreInItsOwnFolderAndNeverThroughALink() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(dir.path()));
    QVERIFY(root.has_value());
    auto store = FlowRunStore::open(*root);
    QVERIFY(store.has_value());
    const QString run_id = FlowRunStore::newRunId();
    const sak::ai::AiRunArtifactStore artifacts(store->root().path(), run_id);
    QString error;
    const QString downloads = artifacts.artifactSubdir(QStringLiteral("downloads"), &error);
    QVERIFY2(!downloads.isEmpty(), qPrintable(error));
    auto folder = store->runFolder(run_id);
    QVERIFY(folder.has_value());
    const QString inside = QDir::cleanPath(QDir::fromNativeSeparators(folder->path())) + u'/';
    QVERIFY2(QDir::cleanPath(QDir::fromNativeSeparators(downloads))
                 .startsWith(inside, Qt::CaseInsensitive),
             qPrintable(downloads + QStringLiteral(" is not under ") + folder->path()));

    QTemporaryDir elsewhere;
    QVERIFY(elsewhere.isValid());
    const QByteArray canary("still here");
    QVERIFY(sak::test::createCanary(elsewhere.path(), QStringLiteral("canary.txt"), canary));
    const QString linked = FlowRunStore::newRunId();
    QVERIFY(sak::test::createJunction(store->root().filePath(linked), elsewhere.path()));
    const sak::ai::AiRunArtifactStore through(store->root().path(), linked);
    QString refused;
    QVERIFY(through.artifactSubdir(QStringLiteral("downloads"), &refused).isEmpty());
    QVERIFY(!refused.isEmpty());
    QVERIFY(through
                .writeArtifactFile(QStringLiteral("downloads"),
                                   QStringLiteral("tool.zip"),
                                   QByteArray("zip"),
                                   &refused)
                .isEmpty());
    QVERIFY(sak::test::canaryIntact(elsewhere.path(), QStringLiteral("canary.txt"), canary));
    QVERIFY(!QDir(elsewhere.path()).exists(QStringLiteral("downloads")));
}

namespace {

/// A restore point answered from the event loop, as the program's is (made off the GUI thread):
/// @p outcome, counted in @p made.
std::function<void(sak::ai::UnattendedRestorePointDone)> laterRestorePoint(
    std::expected<void, QString> outcome, int* made) {
    return [outcome, made](sak::ai::UnattendedRestorePointDone done) {
        ++*made;
        QTimer::singleShot(0, [done = std::move(done), outcome] { done(outcome); });
    };
}

}  // namespace

// Run all with a restore point: the run does not open, and no step runs, until the restore point
// is made; then it opens as before.
void FlowHarnessHostTests::anUnattendedRunMakesItsRestorePointBeforeItOpens() {
    Rig rig;
    int made = 0;
    rig.makeSession(laterRestorePoint({}, &made));
    rig.restore_answer = sak::ai::UnattendedPromptChoice::Accept;
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    QVERIFY(rig.host->isStarting());
    QVERIFY(!rig.host->isOpen());
    QVERIFY(rig.runner->startedRequests().isEmpty());
    QTRY_COMPARE(rig.runner->startedRequests().size(), 1);
    QCOMPARE(made, 1);
    QVERIFY(!rig.host->isStarting());
}

// The restore point cannot be made: the session asks whether to go on without it, and its
// default, Stop, refuses the run before any step: startRefused says why and nothing runs.
void FlowHarnessHostTests::aFailedRestorePointStopsTheRunByDefault() {
    Rig rig;
    int made = 0;
    rig.makeSession(
        laterRestorePoint(std::unexpected(QStringLiteral("System Restore is turned off")), &made));
    rig.restore_answer = sak::ai::UnattendedPromptChoice::Accept;
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    QSignalSpy refused(rig.host.get(), &FlowHarnessHost::startRefused);
    QTRY_COMPARE(refused.size(), 1);
    QVERIFY(rig.prompts.contains(sak::ai::UnattendedPromptKind::RestorePointFailed));
    QVERIFY2(refused.first().first().toString().contains(QStringLiteral("did not start")),
             qPrintable(refused.first().first().toString()));
    QVERIFY(!rig.host->isOpen());
    QVERIFY(!rig.host->isStarting());
    constexpr int kNothingMoreMs = 200;
    QTest::qWait(kNothingMoreMs);  // nothing more arrives from the event loop
    QVERIFY(rig.runner->startedRequests().isEmpty());
}

// Going on without the restore point is the technician's explicit answer to that question, never
// the default: answered so, the run opens and runs.
void FlowHarnessHostTests::goingOnWithoutTheRestorePointIsAnExplicitChoice() {
    Rig rig;
    int made = 0;
    rig.makeSession(
        laterRestorePoint(std::unexpected(QStringLiteral("System Restore is turned off")), &made));
    rig.restore_answer = sak::ai::UnattendedPromptChoice::Accept;
    rig.failed_answer = sak::ai::UnattendedPromptChoice::Accept;
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    QTRY_COMPARE(rig.runner->startedRequests().size(), 1);
    QVERIFY(rig.prompts.contains(sak::ai::UnattendedPromptKind::RestorePointFailed));
}

// A restore point takes seconds to minutes: it is made on a worker, start() returns at once, and
// the GUI thread's event loop keeps turning while it is made. The run then opens and its first
// step starts (held, so the run stays open: a step that settled at once would finish the run
// before anyone could look).
void FlowHarnessHostTests::aSlowRestorePointNeverBlocksTheWindow() {
    constexpr unsigned long kSlowRestorePointMs = 2000;
    constexpr int kTickMs = 50;
    constexpr int kTicksWhileMade = 10;
    constexpr int kStartReturnsMs = 1000;
    constexpr int kOpenWithinMs = 15'000;
    Rig rig;
    sak::ai::UnattendedRestorePointWorker worker([] -> std::expected<void, QString> {
        QThread::msleep(kSlowRestorePointMs);
        return {};
    });
    rig.makeSession(worker.seam());
    rig.restore_answer = sak::ai::UnattendedPromptChoice::Accept;
    rig.runner->setHoldRuns(true);
    int ticks = 0;
    QTimer ticker;
    ticker.setInterval(kTickMs);
    QObject::connect(&ticker, &QTimer::timeout, [&ticks] { ++ticks; });
    ticker.start();
    QElapsedTimer elapsed;
    elapsed.start();
    QVERIFY(rig.start(chain({readStep("scan", 1)}), FlowRunMode::Unattended));
    QVERIFY2(elapsed.elapsed() < kStartReturnsMs,
             qPrintable(QStringLiteral("start() took %1 ms").arg(elapsed.elapsed())));
    QVERIFY(rig.host->isStarting());
    QVERIFY(rig.runner->startedRequests().isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(rig.runner->startedRequests().size(), 1, kOpenWithinMs);
    QVERIFY(rig.host->isOpen());
    QVERIFY2(ticks >= kTicksWhileMade,
             qPrintable(QStringLiteral("the event loop turned %1 times").arg(ticks)));
}

QTEST_GUILESS_MAIN(FlowHarnessHostTests)
#include "test_flow_harness_host.moc"
