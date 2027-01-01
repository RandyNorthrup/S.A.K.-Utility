// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// The old built-in workflows, converted, against their reviewed goldens
// (tests/fixtures/flows/converted), and the shipped copies (resources/flows/store) against those
// goldens. A golden is what the converter wrote when it was reviewed, and this test compared the
// tool calls of every conversion with the old orchestrator's own over the same workflow until the
// old engine was taken out of the build (B7); a golden is now that orchestrator's stand-in:
//  - a conversion today issues the same tool calls, in the same order, with the same substituted
//    arguments, as its golden does when every step succeeds (test_flow_converter also pins the
//    bytes);
//  - a shipped copy issues the same calls as its golden except exactly what
//    tests/fixtures/flows/rewritten_commands.json records: the shell commands whose string
//    building was rewritten to -f formatting, the package and downloader steps given the
//    arguments the tool runner requires, the inputs those name, the timeouts lowered to what the
//    command family accepts, and the steps split into several. The golden with those changes
//    made is what the shipped copy must issue, byte for byte.
// Every side runs on the workflow runner against fakes: nothing reaches a real tool.

#include "sak/flow/flow_catalog.h"
#include "sak/flow/flow_legacy_converter.h"
#include "sak/flow/flow_legacy_reader.h"
#include "sak/flow/flow_runner.h"

#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QTest>

#include <expected>
#include <optional>

using namespace sak::flow;

namespace {

constexpr int kMaxAnswers = 400;
/// The old built-in workflows (resources/ai/workflows).
constexpr int kBuiltInCount = 25;

/// What every tool reports, so a later step's ${result_...} reads the same value on every side.
QJsonObject toolFields() {
    return QJsonObject{{QStringLiteral("path"), QStringLiteral("C:\\dry\\tool.exe")},
                       {QStringLiteral("sha256"), QStringLiteral("00ff")},
                       {QStringLiteral("source_url"),
                        QStringLiteral("https://example.invalid/tool")},
                       {QStringLiteral("exit_code"), 0}};
}

/// The inputs every workflow is given: each legacy input id, and each of @p added, gets a plain
/// value.
QJsonObject inputsFor(const LegacyWorkflow& legacy, const QStringList& added = {}) {
    QJsonObject inputs;
    for (const LegacyWorkflowInput& input : legacy.required_inputs) {
        inputs.insert(input.id, QStringLiteral("value-%1").arg(input.id));
    }
    for (const QString& id : added) {
        inputs.insert(id, QStringLiteral("value-%1").arg(id));
    }
    return inputs;
}

QString callOf(const QString& node_id,
               const QString& tool,
               const QString& operation,
               const QJsonObject& args) {
    return QStringLiteral("%1 %2 %3 %4")
        .arg(node_id,
             tool,
             operation,
             QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)));
}

/// Answers every question at once (plain steps done, checks passed, choices the first way), and
/// every action succeeds.
class RecordingHost final : public IFlowRunHost {
public:
    QStringList calls;
    QStringList finished;
    QVector<FlowQuestion> open;

    FlowVerdict judge(const FlowActionRequest& request) override {
        return {FlowVerdict::Decision::Allow, request.risk, false, {}};
    }
    std::expected<void, QString> verifyPin(const FlowActionRequest&, const QJsonObject&) override {
        return {};
    }
    void run(const FlowActionRequest& request) override {
        calls.append(callOf(request.node_id, request.tool, request.operation, request.args));
        finished.append(request.request_id);
    }
    void cancel(const QString&) override {}
    void ask(const FlowQuestion& question) override { open.append(question); }
};

/// The calls @p doc issues when every question is answered at once and every action succeeds.
QStringList callsOf(const FlowDoc& doc, const QJsonObject& inputs) {
    RecordingHost host;
    FlowRunner runner(&host, {});
    FlowRunStart start;
    start.run_id = QStringLiteral("run-equivalence");
    start.mode = FlowRunMode::Unattended;
    start.inputs = inputs;
    start.user_message = QStringLiteral("dry run");
    if (!runner.start(doc, start)) {
        return {QStringLiteral("(did not start)")};
    }
    int done = 0;
    for (int step = 0; step < kMaxAnswers; ++step) {
        if (done < host.finished.size()) {
            FlowActionResult ok;
            ok.success = true;
            ok.exit_code = 0;
            ok.fields = toolFields();
            runner.actionFinished(host.finished.at(done++), ok);
            continue;
        }
        if (host.open.isEmpty()) {
            break;
        }
        const FlowQuestion question = host.open.takeFirst();
        (void)runner.answer(
            {question.question_id, question.choices.value(0), QStringLiteral("done")});
    }
    return host.calls;
}

/// The old built-ins, read as the Workflows tab reads an old file. One that cannot be read is
/// left out, so the count check names it.
QVector<LegacyWorkflow> builtInWorkflows() {
    QVector<LegacyWorkflow> out;
    const QDir folder(QStringLiteral(":/ai/workflows"));
    for (const QString& name :
         folder.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(folder.filePath(name));
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const std::expected<LegacyWorkflow, QString> read = FlowLegacyReader::read(file.readAll());
        if (read) {
            out.append(*read);
        }
    }
    return out;
}

/// The reviewed golden conversion of workflow @p id; empty when there is none.
QJsonObject goldenOf(const QString& id) {
    QFile file(QStringLiteral(SAK_FLOW_FIXTURE_DIR "/converted/%1.json").arg(id));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

/// Whether any phase names a tool, so at least one call must be issued. A workflow whose only
/// tool-less phase is cleanup (security_advisory_check) issues none.
bool namesATool(const LegacyWorkflow& legacy) {
    for (const LegacyWorkflowPhase& phase : legacy.phases) {
        if (!phase.tool.trimmed().isEmpty()) {
            return true;
        }
    }
    return false;
}

/// The ids of a workflow document's inputs, in order.
QStringList inputIdsOf(const QJsonObject& flow) {
    QStringList ids;
    for (const QJsonValue input : flow.value(QStringLiteral("inputs")).toArray()) {
        ids.append(input.toObject().value(QStringLiteral("id")).toString());
    }
    return ids;
}

/// One recorded change of a shipped step: what it was converted as and what ships (a command, or
/// the arguments with the operation they belong to; null arguments when there were none).
struct Change {
    QJsonValue before;
    QJsonValue after;
    QString operation;
    bool used{false};
};

/// One recorded split of a shipped step: its arguments once the other recorded changes are made,
/// and the steps it became, in order (each {step, tool, operation, args}).
struct Split {
    QJsonObject old_args;
    QJsonArray into;
    bool used{false};
};

/// tests/fixtures/flows/rewritten_commands.json: changes by "<workflow id>/<step id>", the inputs
/// added by workflow id.
struct Record {
    QHash<QString, Change> commands;
    QHash<QString, Change> arguments;
    QHash<QString, Change> timeouts;
    QHash<QString, Split> splits;
    QHash<QString, QStringList> added_inputs;
};

std::expected<void, QString> readChanges(const QJsonArray& listed,
                                         const char* before,
                                         const char* after,
                                         QHash<QString, Change>* out) {
    for (const QJsonValue value : listed) {
        const QJsonObject entry = value.toObject();
        const QString key = entry.value(QStringLiteral("workflow")).toString() + u'/' +
                            entry.value(QStringLiteral("step")).toString();
        if (out->contains(key)) {
            return std::unexpected(QStringLiteral("%1 is listed twice").arg(key));
        }
        out->insert(key,
                    Change{
                        .before = entry.value(QLatin1String(before)),
                        .after = entry.value(QLatin1String(after)),
                        .operation = entry.value(QStringLiteral("operation")).toString(),
                    });
    }
    return {};
}

std::expected<void, QString> readSplits(const QJsonArray& listed, QHash<QString, Split>* out) {
    for (const QJsonValue value : listed) {
        const QJsonObject entry = value.toObject();
        const QString key = entry.value(QStringLiteral("workflow")).toString() + u'/' +
                            entry.value(QStringLiteral("step")).toString();
        if (out->contains(key)) {
            return std::unexpected(QStringLiteral("%1 is split twice").arg(key));
        }
        out->insert(key,
                    Split{
                        .old_args = entry.value(QStringLiteral("old_args")).toObject(),
                        .into = entry.value(QStringLiteral("into")).toArray(),
                    });
    }
    return {};
}

std::expected<Record, QString> loadRecord() {
    QFile file(QStringLiteral(SAK_FLOW_FIXTURE_DIR "/rewritten_commands.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("cannot read %1").arg(file.fileName()));
    }
    const QJsonObject document = QJsonDocument::fromJson(file.readAll()).object();
    Record record;
    const std::expected<void, QString> commands = readChanges(
        document.value(QStringLiteral("rewritten")).toArray(), "old", "new", &record.commands);
    if (!commands) {
        return std::unexpected(commands.error());
    }
    const std::expected<void, QString> arguments =
        readChanges(document.value(QStringLiteral("rewritten_arguments")).toArray(),
                    "old_args",
                    "new_args",
                    &record.arguments);
    if (!arguments) {
        return std::unexpected(arguments.error());
    }
    const std::expected<void, QString> timeouts =
        readChanges(document.value(QStringLiteral("rewritten_timeouts")).toArray(),
                    "old",
                    "new",
                    &record.timeouts);
    if (!timeouts) {
        return std::unexpected(timeouts.error());
    }
    const std::expected<void, QString> splits =
        readSplits(document.value(QStringLiteral("split_steps")).toArray(), &record.splits);
    if (!splits) {
        return std::unexpected(splits.error());
    }
    for (const QJsonValue value : document.value(QStringLiteral("added_inputs")).toArray()) {
        const QJsonObject entry = value.toObject();
        record.added_inputs[entry.value(QStringLiteral("workflow")).toString()].append(
            entry.value(QStringLiteral("input")).toObject().value(QStringLiteral("id")).toString());
    }
    if (record.commands.isEmpty() || record.arguments.isEmpty() || record.added_inputs.isEmpty()) {
        return std::unexpected(QStringLiteral("%1 records nothing").arg(file.fileName()));
    }
    return record;
}

/// Makes the recorded change @p change (keyed @p key) to the action of a golden step, or says why
/// it does not fit: the recorded old value is not the step's, or the change changes nothing.
void applyChange(QJsonObject* action,
                 const QString& key,
                 Change* change,
                 bool arguments,
                 QStringList* problems) {
    change->used = true;
    QJsonObject args = action->value(QStringLiteral("args")).toObject();
    const QJsonValue current = arguments ? (args.isEmpty() ? QJsonValue() : QJsonValue(args))
                                         : args.value(QStringLiteral("command"));
    if (current != change->before ||
        (arguments && action->value(QStringLiteral("operation")).toString() != change->operation)) {
        problems->append(key + QStringLiteral(": the recorded old value is not this step's"));
        return;
    }
    if (change->after == change->before) {
        problems->append(key + QStringLiteral(": the recorded change changes nothing"));
    }
    if (arguments) {
        args = change->after.toObject();
    } else {
        args.insert(QStringLiteral("command"), change->after);
    }
    action->insert(QStringLiteral("args"), args);
}

/// Applies the recorded timeout change @p change to @p action's timeout_seconds.
void applyTimeout(QJsonObject* action, const QString& key, Change* change, QStringList* problems) {
    change->used = true;
    QJsonObject args = action->value(QStringLiteral("args")).toObject();
    if (args.value(QStringLiteral("timeout_seconds")) != change->before) {
        problems->append(key + QStringLiteral(": the recorded old timeout is not this step's"));
        return;
    }
    args.insert(QStringLiteral("timeout_seconds"), change->after);
    action->insert(QStringLiteral("args"), args);
}

/// The recorded changes that name no step, and the added inputs of no workflow in @p seen.
QStringList staleRecords(const Record& record, const QSet<QString>& seen) {
    QStringList problems;
    for (const QHash<QString, Change>* changes :
         {&record.commands, &record.arguments, &record.timeouts}) {
        for (auto it = changes->cbegin(); it != changes->cend(); ++it) {
            if (!it->used) {
                problems.append(it.key() +
                                QStringLiteral(": names no step of a built-in workflow"));
            }
        }
    }
    for (auto it = record.splits.cbegin(); it != record.splits.cend(); ++it) {
        if (!it->used) {
            problems.append(it.key() + QStringLiteral(": splits no step of a built-in workflow"));
        }
    }
    for (auto it = record.added_inputs.cbegin(); it != record.added_inputs.cend(); ++it) {
        if (!seen.contains(it.key())) {
            problems.append(it.key() + QStringLiteral(": added inputs of no built-in workflow"));
        }
    }
    return problems;
}

/// The step nodes golden step @p step becomes by the recorded split @p split: a copy of it for
/// each recorded step, with that step's id and action.
QJsonArray splitNodes(const QJsonObject& step, const Split& split) {
    QJsonArray nodes;
    for (const QJsonValue value : split.into) {
        const QJsonObject piece = value.toObject();
        QJsonObject node = step;
        node.insert(QStringLiteral("id"), piece.value(QStringLiteral("step")));
        node.insert(QStringLiteral("action"),
                    QJsonObject{
                        {QStringLiteral("tool"), piece.value(QStringLiteral("tool"))},
                        {QStringLiteral("operation"), piece.value(QStringLiteral("operation"))},
                        {QStringLiteral("args"), piece.value(QStringLiteral("args"))},
                    });
        nodes.append(node);
    }
    return nodes;
}

/// @p edges with step @p from's place taken by the chain @p first .. @p last: what led to it
/// leads to the first, what followed it follows the last, and each link of the chain is added.
QJsonArray splitEdges(const QJsonArray& edges, const QString& from, const QJsonArray& chain) {
    const QString first = chain.first().toObject().value(QStringLiteral("id")).toString();
    const QString last = chain.last().toObject().value(QStringLiteral("id")).toString();
    QJsonArray out;
    for (const QJsonValue value : edges) {
        QJsonObject edge = value.toObject();
        if (edge.value(QStringLiteral("to")).toString() == from) {
            edge.insert(QStringLiteral("to"), first);
        }
        if (edge.value(QStringLiteral("from")).toString() == from) {
            edge.insert(QStringLiteral("from"), last);
        }
        out.append(edge);
    }
    for (qsizetype link = 1; link < chain.size(); ++link) {
        out.append(QJsonObject{
            {QStringLiteral("from"), chain.at(link - 1).toObject().value(QStringLiteral("id"))},
            {QStringLiteral("to"), chain.at(link).toObject().value(QStringLiteral("id"))},
            {QStringLiteral("type"), QStringLiteral("flow")},
        });
    }
    return out;
}

/// Makes the recorded split of golden step @p index of @p golden (keyed @p key): the step becomes
/// the recorded steps in a chain, and a decision on its result decides on the last one's. Says
/// why it does not fit: the recorded old arguments are not the step's, or it splits into one.
void applySplit(
    QJsonObject* golden, qsizetype index, const QString& key, Split* split, QStringList* problems) {
    split->used = true;
    QJsonArray nodes = golden->value(QStringLiteral("nodes")).toArray();
    const QJsonObject step = nodes.at(index).toObject();
    const QJsonObject args =
        step.value(QStringLiteral("action")).toObject().value(QStringLiteral("args")).toObject();
    if (args != split->old_args || split->into.size() < 2) {
        problems->append(key + QStringLiteral(": the recorded split does not fit this step"));
        return;
    }
    const QString from = step.value(QStringLiteral("id")).toString();
    const QJsonArray chain = splitNodes(step, *split);
    const QString decide = QStringLiteral("result:") +
                           chain.last().toObject().value(QStringLiteral("id")).toString();
    QJsonArray out;
    for (qsizetype at = 0; at < nodes.size(); ++at) {
        QJsonObject node = nodes.at(at).toObject();
        if (at == index) {
            for (const QJsonValue piece : chain) {
                out.append(piece);
            }
            continue;
        }
        if (node.value(QStringLiteral("decide")).toString() == QStringLiteral("result:") + from) {
            node.insert(QStringLiteral("decide"), decide);
        }
        out.append(node);
    }
    golden->insert(QStringLiteral("nodes"), out);
    golden->insert(QStringLiteral("edges"),
                   splitEdges(golden->value(QStringLiteral("edges")).toArray(), from, chain));
}

/// Makes every recorded split of workflow @p id in @p golden, once its other changes are made.
void applySplits(const QString& id, QJsonObject* golden, Record* record, QStringList* problems) {
    for (auto it = record->splits.begin(); it != record->splits.end(); ++it) {
        if (!it.key().startsWith(id + u'/')) {
            continue;
        }
        const QString step_id = it.key().mid(id.size() + 1);
        const QJsonArray nodes = golden->value(QStringLiteral("nodes")).toArray();
        qsizetype index = -1;
        for (qsizetype at = 0; at < nodes.size(); ++at) {
            if (nodes.at(at).toObject().value(QStringLiteral("id")).toString() == step_id) {
                index = at;
            }
        }
        if (index >= 0) {
            applySplit(golden, index, it.key(), &*it, problems);
        }
    }
}

/// The golden @p golden of workflow @p id with every recorded change of it made.
QJsonObject withRecord(const QString& id,
                       QJsonObject golden,
                       Record* record,
                       QStringList* problems) {
    QJsonArray nodes = golden.value(QStringLiteral("nodes")).toArray();
    for (qsizetype index = 0; index < nodes.size(); ++index) {
        QJsonObject node = nodes.at(index).toObject();
        QJsonObject action = node.value(QStringLiteral("action")).toObject();
        const QString key = id + u'/' + node.value(QStringLiteral("id")).toString();
        if (const auto command = record->commands.find(key); command != record->commands.end()) {
            applyChange(&action, key, &*command, false, problems);
        }
        if (const auto args = record->arguments.find(key); args != record->arguments.end()) {
            applyChange(&action, key, &*args, true, problems);
        }
        if (const auto timeout = record->timeouts.find(key); timeout != record->timeouts.end()) {
            applyTimeout(&action, key, &*timeout, problems);
        }
        if (!action.isEmpty()) {
            node.insert(QStringLiteral("action"), action);
            nodes.replace(index, node);
        }
    }
    golden.insert(QStringLiteral("nodes"), nodes);
    applySplits(id, &golden, record, problems);
    return golden;
}

}  // namespace

class FlowEquivalenceTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void convertedWorkflowsIssueTheGoldenToolCalls();
    void shippedWorkflowsDifferOnlyByTheRecordedRewrites();
};

void FlowEquivalenceTests::convertedWorkflowsIssueTheGoldenToolCalls() {
    const QVector<LegacyWorkflow> workflows = builtInWorkflows();
    QCOMPARE(workflows.size(), kBuiltInCount);
    // Every workflow is compared before the test fails, so one run names every difference.
    QStringList differing;
    for (const LegacyWorkflow& legacy : workflows) {
        const FlowConversion converted = FlowLegacyConverter::convert(legacy);
        const QJsonObject golden = goldenOf(converted.id);
        QVERIFY2(!golden.isEmpty(), qPrintable(converted.id + QStringLiteral(": no golden")));
        const QJsonObject inputs = inputsFor(legacy);
        const QStringList expected = callsOf(FlowDoc::fromJson(converted.id, golden, {}), inputs);
        const QStringList after = callsOf(FlowDoc::fromJson(converted.id, converted.flow, {}),
                                          inputs);
        QVERIFY2(!expected.isEmpty() || !namesATool(legacy), qPrintable(legacy.id));
        if (expected != after) {
            qWarning().noquote() << legacy.id << "\ngolden:\n"
                                 << expected.join(u'\n') << "\nconverted:\n"
                                 << after.join(u'\n');
            differing.append(legacy.id);
        }
    }
    QVERIFY2(differing.isEmpty(), qPrintable(differing.join(QStringLiteral(", "))));
}

// What ships is its golden's tool calls byte for byte, except the recorded changes: nothing
// unlisted differs, and nothing listed is stale (each names a step, carries that step's old
// value, and changes it). A shipped workflow's inputs are its golden's and the recorded added
// ones, nothing else.
void FlowEquivalenceTests::shippedWorkflowsDifferOnlyByTheRecordedRewrites() {
    std::expected<Record, QString> record = loadRecord();
    QVERIFY2(record.has_value(), qPrintable(record ? QString() : record.error()));
    const FlowCatalog catalog(QString::fromLatin1(FlowCatalog::kBuiltInRoot), nullptr);
    QVERIFY(catalog.errors().isEmpty());
    const QHash<QString, QJsonObject> parts = catalog.documents(FlowCollection::Parts);
    const QVector<LegacyWorkflow> workflows = builtInWorkflows();
    QCOMPARE(workflows.size(), kBuiltInCount);
    QStringList problems;
    QStringList differing;
    QSet<QString> seen;
    for (const LegacyWorkflow& legacy : workflows) {
        const QString id = FlowLegacyConverter::idFor(legacy.id);
        seen.insert(id);
        const std::optional<FlowCatalogEntry> entry = catalog.find(FlowCollection::Flows, id);
        const QJsonObject golden = goldenOf(id);
        if (!entry || golden.isEmpty()) {
            problems.append(id + QStringLiteral(": not shipped, or no golden"));
            continue;
        }
        const QStringList added = record->added_inputs.value(id);
        if (inputIdsOf(entry->document) != inputIdsOf(golden) + added) {
            problems.append(id + QStringLiteral(": its inputs are not the golden's and the "
                                                "recorded added ones"));
        }
        const QJsonObject inputs = inputsFor(legacy, added);
        const QStringList expected =
            callsOf(FlowDoc::fromJson(id, withRecord(id, golden, &*record, &problems), {}), inputs);
        const QStringList shipped = callsOf(FlowDoc::fromJson(id, entry->document, parts), inputs);
        if (shipped != expected) {
            qWarning().noquote() << legacy.id << "\nexpected:\n"
                                 << expected.join(u'\n') << "\nshipped:\n"
                                 << shipped.join(u'\n');
            differing.append(legacy.id);
        }
    }
    problems.append(staleRecords(*record, seen));
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(u'\n')));
    QVERIFY2(differing.isEmpty(), qPrintable(differing.join(QStringLiteral(", "))));
}

QTEST_GUILESS_MAIN(FlowEquivalenceTests)
#include "test_flow_equivalence.moc"
