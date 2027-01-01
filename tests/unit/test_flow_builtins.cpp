// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// Every built-in workflow and part: it loads, passes the linter in strict mode against S.A.K.'s
// real action registry, runs to finish with a host that approves everything and a technician
// who answers everything (nothing runs: the host only records), and no shell step of it reads to
// the engine as obfuscated or indirected (commandLooksObfuscated) except the steps recorded in
// tests/fixtures/flows/builtin_manifest_exemption_steps.json, nor as catastrophic unless its risk
// says so; and every package and downloader step names what it works on, as the tool runner
// requires.

#include "sak/ai/ai_tool_policy.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/tools/ai_command_tool_handler.h"
#include "sak/ai/tools/ai_family_tool_runner.h"
#include "sak/ai/tools/ai_product_tool_runner.h"
#include "sak/app_action_registry.h"
#include "sak/app_action_service.h"
#include "sak/app_mutating_actions.h"
#include "sak/app_readonly_actions.h"
#include "sak/flow/flow_builtin_manifest.h"
#include "sak/flow/flow_catalog.h"
#include "sak/flow/flow_goto.h"
#include "sak/flow/flow_harness_host.h"
#include "sak/flow/flow_library.h"
#include "sak/flow/flow_run_store.h"
#include "sak/flow/flow_runner.h"
#include "sak/flow/flow_schema.h"
#include "sak/no_follow_fs.h"
#include "sak/quick_action_controller.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTest>

#include <expected>
#include <memory>
#include <optional>

using namespace sak::flow;

namespace {

/// 25 converted from the old workflows, 10 written for 0.10.0.
constexpr int kExpectedFlows = 35;
constexpr int kExpectedParts = 7;
/// Bound on the answers one dry run gives before it is called stuck.
constexpr int kMaxAnswers = 200;
/// A compiled-in built-in with a pinned step that fills no input (an exemption-list step).
const QString kPinnedFlow = QStringLiteral("drive-health-deep-check");
const QString kPinnedStep = QStringLiteral("collect-health");

/// The host of a dry run: approves, allows, and answers at once; actions succeed.
class DryRunHost final : public IFlowRunHost {
public:
    FlowRunner* runner{nullptr};
    QStringList ran;
    QStringList questions;

    FlowVerdict judge(const FlowActionRequest& request) override {
        return {FlowVerdict::Decision::Allow, request.risk, false, {}};
    }
    std::expected<void, QString> verifyPin(const FlowActionRequest&, const QJsonObject&) override {
        return {};
    }
    void run(const FlowActionRequest& request) override { ran.append(request.request_id); }
    void cancel(const QString&) override {}
    void ask(const FlowQuestion& question) override {
        questions.append(question.question_id);
        m_open.append(question);
    }

    /// Answer what is open: an input gets a value of its kind, every choice its first option.
    bool answerOne() {
        if (m_open.isEmpty()) {
            return false;
        }
        const FlowQuestion question = m_open.takeFirst();
        QString choice = question.choices.value(0);
        QString text = QStringLiteral("dry run evidence");
        if (question.kind == FlowQuestion::Kind::Input) {
            text = question.choices.isEmpty() ? QStringLiteral("3") : question.choices.first();
        }
        return runner->answer({question.question_id, choice, text}).has_value();
    }

private:
    QVector<FlowQuestion> m_open;
};

FlowActionResult success() {
    FlowActionResult result;
    result.success = true;
    result.exit_code = 0;
    result.fields = QJsonObject{{QStringLiteral("path"), QStringLiteral("C:\\dry\\run.txt")},
                                {QStringLiteral("before_layout_hash"), QStringLiteral("0123abcd")},
                                {QStringLiteral("sha256"), QStringLiteral("00ff")}};
    return result;
}

/// A built-in shell step the engine reads as indirection, recorded with the forms that make it so;
/// each will rely on the built-in manifest exemption (H3).
struct Exempt {
    QStringList forms;
    /// kProvenancePinned or kProvenanceFillsInputs.
    QString provenance;
    bool seen{false};
};

/// A listed step whose call may carry provenance (pinned byte for byte, fills no input).
constexpr const char* kProvenancePinned = "built-in manifest";
/// A listed step that splices ${inputs}: never provenance, so it stays flagged.
constexpr const char* kProvenanceFillsInputs = "no provenance: fills inputs";

/// By "<collection>/<id>/<step id>" (a part's step id is empty).
std::expected<QHash<QString, Exempt>, QString> loadExempt() {
    QFile file(QStringLiteral(SAK_FLOW_FIXTURE_DIR "/builtin_manifest_exemption_steps.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("cannot read %1").arg(file.fileName()));
    }
    const QJsonArray listed =
        QJsonDocument::fromJson(file.readAll()).object().value(QStringLiteral("steps")).toArray();
    QHash<QString, Exempt> out;
    for (const QJsonValue value : listed) {
        const QJsonObject step = value.toObject();
        const QString key = QStringLiteral("%1/%2/%3")
                                .arg(step.value(QStringLiteral("collection")).toString(),
                                     step.value(QStringLiteral("id")).toString(),
                                     step.value(QStringLiteral("step")).toString());
        Exempt exempt;
        for (const QJsonValue form : step.value(QStringLiteral("forms")).toArray()) {
            exempt.forms.append(form.toString());
        }
        exempt.provenance = step.value(QStringLiteral("provenance")).toString();
        const bool provenance_known = exempt.provenance == QLatin1String(kProvenancePinned) ||
                                      exempt.provenance == QLatin1String(kProvenanceFillsInputs);
        if (out.contains(key) || exempt.forms.isEmpty() ||
            step.value(QStringLiteral("reason")).toString().isEmpty() || !provenance_known) {
            return std::unexpected(
                QStringLiteral("%1: listed twice, or with no form, reason or known provenance")
                    .arg(key));
        }
        out.insert(key, exempt);
    }
    return out;
}

/// The shell steps of a built-in document: a workflow's nodes, or the part itself.
QJsonArray stepsOf(FlowCollection collection, const QJsonObject& document) {
    return collection == FlowCollection::Flows ? document.value(QStringLiteral("nodes")).toArray()
                                               : QJsonArray{document};
}

/// What is wrong with a listed step's recorded provenance, against the built-in manifest.
QStringList provenanceProblems(const QString& key, const Exempt& listed, bool provenance_offered) {
    const QLatin1String expected(provenance_offered ? kProvenancePinned : kProvenanceFillsInputs);
    if (listed.provenance == expected) {
        return {};
    }
    return {key + QStringLiteral(": recorded as \"%1\", the built-in manifest says \"%2\"")
                      .arg(listed.provenance, expected)};
}

/// What is wrong with one built-in shell step, against the recorded exemptions.
QStringList inspectionProblems(const QString& key,
                               const QJsonObject& step,
                               bool provenance_offered,
                               QHash<QString, Exempt>* exempt) {
    QStringList problems;
    const QString command = step.value(QStringLiteral("action"))
                                .toObject()
                                .value(QStringLiteral("args"))
                                .toObject()
                                .value(QStringLiteral("command"))
                                .toString();
    const QString risk = step.value(QStringLiteral("risk")).toString();
    if (sak::ai::commandLooksCatastrophic(command) && risk != QLatin1String("catastrophic")) {
        problems.append(key + QStringLiteral(": reads as catastrophic but its risk is ") + risk);
    }
    const bool flagged = sak::ai::commandLooksObfuscated(command);
    const auto listed = exempt->find(key);
    if (listed == exempt->end()) {
        if (flagged) {
            problems.append(key + QStringLiteral(": reads as obfuscated or indirected"));
        }
        return problems;
    }
    listed->seen = true;
    problems.append(provenanceProblems(key, *listed, provenance_offered));
    if (!flagged) {
        problems.append(key + QStringLiteral(": listed as indirection but no longer flagged"));
    }
    if (FlowSchema::riskRank(risk) < FlowSchema::riskRank(QStringLiteral("system_change"))) {
        problems.append(key + QStringLiteral(": listed as indirection below system_change"));
    }
    QString without = command;
    for (const QString& form : listed->forms) {
        if (!command.contains(form)) {
            problems.append(key + QStringLiteral(": listed form is not in its command: ") + form);
        }
        without.remove(form);
    }
    if (sak::ai::commandLooksObfuscated(without)) {
        problems.append(key + QStringLiteral(": flagged for more than its listed forms"));
    }
    return problems;
}

/// What a package or downloader step lacks: the tool runner refuses one with no operation, and
/// one that names no package (package_id, or packages each with a package_id), or, for a
/// search, no query.
std::optional<QString> packageStepProblem(const QJsonObject& action) {
    const QString operation = action.value(QStringLiteral("operation")).toString();
    const QJsonObject args = action.value(QStringLiteral("args")).toObject();
    if (operation.isEmpty()) {
        return QStringLiteral("no operation");
    }
    if (operation == QLatin1String("search")) {
        return args.value(QStringLiteral("query")).toString().trimmed().isEmpty()
                   ? std::optional<QString>(QStringLiteral("a search with no query"))
                   : std::nullopt;
    }
    if (!args.value(QStringLiteral("package_id")).toString().trimmed().isEmpty()) {
        return std::nullopt;
    }
    const QJsonArray packages = args.value(QStringLiteral("packages")).toArray();
    bool named = !packages.isEmpty();
    for (const QJsonValue item : packages) {
        named = named &&
                !item.toObject().value(QStringLiteral("package_id")).toString().trimmed().isEmpty();
    }
    return named ? std::nullopt
                 : std::optional<QString>(
                       QStringLiteral("%1 names no package_id or packages").arg(operation));
}

bool isShellStep(const QJsonObject& step) {
    const QString tool =
        step.value(QStringLiteral("action")).toObject().value(QStringLiteral("tool")).toString();
    return FlowSchema::isShellTool(tool);
}

/// The action of step @p node of the compiled-in built-in workflow @p id; empty when none.
QJsonObject builtInAction(const FlowCatalog& catalog, const QString& id, const QString& node) {
    const std::optional<FlowCatalogEntry> entry = catalog.find(FlowCollection::Flows, id);
    if (!entry) {
        return {};
    }
    for (const QJsonValue value : entry->document.value(QStringLiteral("nodes")).toArray()) {
        if (value.toObject().value(QStringLiteral("id")).toString() == node) {
            return value.toObject().value(QStringLiteral("action")).toObject();
        }
    }
    return {};
}

/// The store in flows/ under @p data, opened as the program opens data/flows.
FlowStoreLocation storeIn(const QString& data) {
    const QString native = QDir::toNativeSeparators(data);
    return FlowStoreLocation{
        .folder = QDir(data).filePath(QStringLiteral("flows")),
        .open = [native]() -> std::expected<FlowStore, QString> {
            auto parent = sak::no_follow::HeldDirectory::open(native);
            if (!parent) {
                return std::unexpected(parent.error());
            }
            auto root = parent->child(QStringLiteral("flows"), true);
            if (!root) {
                return std::unexpected(root.error());
            }
            return FlowStore::open(std::move(*root));
        },
    };
}

/// Copies every compiled-in built-in file, byte for byte, under @p root (flows/ and parts/).
bool copyBuiltInsTo(const QString& root) {
    const QString source = QString::fromLatin1(FlowCatalog::kBuiltInRoot);
    QDirIterator files(source, QDir::Files, QDirIterator::Subdirectories);
    while (files.hasNext()) {
        const QString from = files.next();
        const QString relative = from.mid(source.size() + 1);
        const QString to = QDir(root).filePath(relative);
        if (!QDir().mkpath(QFileInfo(to).path()) || !QFile::copy(from, to)) {
            return false;
        }
    }
    return true;
}

/// Built-in step @p step of document @p id as the host hands it to the tool runner, or nothing
/// when an argument other than a shell command's text is filled from an input (that value exists
/// only at run time). A ${...} inside a shell command's text is filled with a sample.
std::optional<FlowActionRequest> builtInRequest(const QString& id, const QJsonObject& step) {
    const QJsonObject action = step.value(QStringLiteral("action")).toObject();
    QJsonObject args = action.value(QStringLiteral("args")).toObject();
    const bool shell = FlowSchema::isShellTool(action.value(QStringLiteral("tool")).toString());
    if (shell) {
        static const QRegularExpression kPlaceholder(QStringLiteral("\\$\\{[^}]*\\}"));
        QString command = args.value(QStringLiteral("command")).toString();
        args.insert(QStringLiteral("command"),
                    command.replace(kPlaceholder, QStringLiteral("sample")));
    }
    if (QJsonDocument(args).toJson(QJsonDocument::Compact).contains("${")) {
        return std::nullopt;
    }
    FlowActionRequest request;
    request.request_id = id + u'/' + step.value(QStringLiteral("id")).toString();
    request.flow_id = id;
    request.node_id = step.value(QStringLiteral("id")).toString();
    request.tool = action.value(QStringLiteral("tool")).toString();
    request.operation = action.value(QStringLiteral("operation")).toString();
    request.args = args;
    request.risk = step.value(QStringLiteral("risk")).toString();
    return request;
}

struct Registry {
    sak::AppActionRegistry registry;
    std::shared_ptr<sak::QuickActionController> quick = sak::createAppQuickActionController();
    Registry() {
        (void)sak::registerReadOnlyAppActionsInto(registry);
        (void)sak::registerMutatingAppActionsInto(registry);
        (void)sak::registerQuickActionsInto(*quick, registry);
    }
    FlowLintContext context() const {
        FlowLintContext out;
        out.action_lookup = [this](const QString& id) {
            return registry.descriptor(id);
        };
        return out;
    }
};

/// One listed built-in step judged end to end: the real command family's prepare() and the real
/// engine in Unattended, first as it comes, then with the provenance the program gives it. The
/// call carries only the step's command: this is about the command's provenance, and the step's
/// other arguments (a timeout, an output budget) are checked on their own elsewhere.
class ProvenanceProbe {
public:
    ProvenanceProbe()
        : m_library(QString::fromLatin1(FlowCatalog::kBuiltInRoot), nullptr, m_actions.context()) {
        m_ready = m_runner.addHandler(std::make_shared<sak::ai::AiCommandToolHandler>());
        m_context.access_mode = sak::ai::AiAccessMode::UnattendedFullAccess;
        m_context.unattended_confirmed = true;
        m_context.session_policy = sak::ai::AiToolPolicy::MutatingRequiresLease;
        m_context.user_message = QStringLiteral("run the built-in workflow");
    }

    [[nodiscard]] bool ready() const { return m_ready; }

    /// What is wrong with listed step @p key ("flows/<id>/<step>"); @p pinned: the list says its
    /// call may carry provenance.
    [[nodiscard]] QStringList check(const QString& key, bool pinned) const {
        const QStringList parts = key.split(u'/');
        const QJsonObject action =
            builtInAction(m_library.catalog(), parts.value(1), parts.value(2));
        const QString command = action.value(QStringLiteral("args"))
                                    .toObject()
                                    .value(QStringLiteral("command"))
                                    .toString();
        const sak::ai::OpenAIFunctionCall call{
            .call_id = key,
            .name = action.value(QStringLiteral("tool")).toString(),
            .arguments_json =
                QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("command"), command}})
                                      .toJson(QJsonDocument::Compact)),
        };
        const sak::ai::AiToolPreparation preparation = m_runner.prepare(call, m_context);
        if (!preparation.refusal.isEmpty() || !preparation.query.obfuscated) {
            return {key + QStringLiteral(": not prepared as an uninspectable call ") +
                    preparation.refusal};
        }
        QStringList problems;
        if (!refusedAsUninspectable(judge(preparation.query))) {
            problems.append(key +
                            QStringLiteral(": not refused as uninspectable without provenance"));
        }
        const std::optional<FlowCommandProvenance> given =
            provenanceOf(parts.value(1), parts.value(2), command);
        if (given.has_value() != pinned) {
            problems.append(key + (pinned ? QStringLiteral(": pinned but got no provenance")
                                          : QStringLiteral(": fills inputs but got provenance")));
            return problems;
        }
        if (given) {
            sak::ai::AiPermissionQuery query = preparation.query;
            query.provenance = sak::ai::AiCommandProvenance{
                .built_in_pinned = true,
                .manifest_sha256 = given->manifest_sha256,
                .command_sha256 = given->command_sha256,
            };
            const sak::ai::AiPermissionJudgement judged = judge(query);
            if (refusedAsUninspectable(judged) || judged.catastrophic) {
                problems.append(key + QStringLiteral(": still refused as uninspectable: ") +
                                judged.reason);
            }
        }
        return problems;
    }

private:
    [[nodiscard]] std::optional<FlowCommandProvenance> provenanceOf(const QString& id,
                                                                    const QString& node,
                                                                    const QString& command) const {
        const auto runnable = m_library.runnable(id);
        if (!runnable) {
            return std::nullopt;
        }
        const FlowStepProvenance provenance = flowRunProvenance(*runnable,
                                                                FlowBuiltinManifest::shipped());
        return provenance ? provenance(node, command) : std::nullopt;
    }

    [[nodiscard]] static sak::ai::AiPermissionJudgement judge(
        const sak::ai::AiPermissionQuery& query) {
        const sak::ai::AiPermissionSessionState state{
            .unattended_confirmed = true,
            .lease_manager_available = true,
            .read_session_rules = {},
            .built_in_flow_manifest_pin = sak::ai::aiShippedBuiltInFlowManifestPin(),
        };
        return sak::ai::AiPermissionEngine::judge(query,
                                                  sak::ai::AiAccessMode::UnattendedFullAccess,
                                                  state);
    }

    [[nodiscard]] static bool refusedAsUninspectable(
        const sak::ai::AiPermissionJudgement& judgement) {
        return judgement.settled_by == sak::ai::AiPermissionSettledBy::UnattendedObfuscated ||
               judgement.settled_by == sak::ai::AiPermissionSettledBy::UnattendedCatastrophic;
    }

    Registry m_actions;
    FlowLibrary m_library;
    sak::ai::AiFamilyToolRunner m_runner;
    sak::ai::AiToolCallContext m_context;
    bool m_ready{false};
};

}  // namespace

class FlowBuiltinsTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void everyBuiltInLoads();
    void everyBuiltInPassesStrictLint();
    void everyBuiltInRunsToFinish();
    void noBuiltInShellStepReadsAsObfuscatedOrUnmarkedCatastrophic();
    void everyPackageStepNamesWhatItWorksOn();
    void aCompiledInBuiltInsPinnedStepCarriesTheBuildsPin();
    void aCopyOfABuiltInCarriesNoProvenance();
    void everyListedStepIsJudgedWithItsProvenance();
    void everyBuiltInStepIsAcceptedByItsToolFamily();
};

void FlowBuiltinsTests::everyBuiltInLoads() {
    const FlowCatalog catalog(QString::fromLatin1(FlowCatalog::kBuiltInRoot), nullptr);
    QVERIFY2(catalog.errors().isEmpty(),
             qPrintable(catalog.errors().value(0).file + u' ' + catalog.errors().value(0).message));
    QCOMPARE(catalog.entries(FlowCollection::Flows).size(), kExpectedFlows);
    QCOMPARE(catalog.entries(FlowCollection::Parts).size(), kExpectedParts);
    for (const FlowCatalogEntry& entry : catalog.entries(FlowCollection::Flows)) {
        QVERIFY(entry.built_in);
    }
}

void FlowBuiltinsTests::everyBuiltInPassesStrictLint() {
    Registry actions;
    FlowCatalog catalog(QString::fromLatin1(FlowCatalog::kBuiltInRoot), nullptr);
    catalog.setLintContext(actions.context());
    const FlowLintReport report = catalog.lint();
    QStringList lines;
    for (const FlowLintFinding& finding : report.findings) {
        lines.append(
            QStringLiteral("%1 %2 %3 %4: %5")
                .arg(finding.level, finding.rule, finding.file, finding.path, finding.message));
    }
    QVERIFY2(!report.failed(true), qPrintable(lines.join(u'\n')));
}

void FlowBuiltinsTests::everyBuiltInRunsToFinish() {
    const FlowCatalog catalog(QString::fromLatin1(FlowCatalog::kBuiltInRoot), nullptr);
    const QHash<QString, QJsonObject> parts = catalog.documents(FlowCollection::Parts);
    const FlowDocLookup lookup = [&](const QString& id) -> std::optional<FlowDoc> {
        const auto entry = catalog.find(FlowCollection::Flows, id);
        return entry ? std::optional<FlowDoc>(FlowDoc::fromJson(id, entry->document, parts))
                     : std::nullopt;
    };
    for (const FlowCatalogEntry& entry : catalog.entries(FlowCollection::Flows)) {
        const auto doc = expandFlowGotos(FlowDoc::fromJson(entry.id, entry.document, parts),
                                         lookup);
        QVERIFY2(doc.has_value(), qPrintable(entry.id + u' ' + (doc ? QString() : doc.error())));
        DryRunHost host;
        FlowRunner runner(&host, {});
        host.runner = &runner;
        FlowRunStart start;
        start.run_id = QStringLiteral("20261119-221400-0a1b2c3d");
        start.mode = FlowRunMode::Assisted;
        QVERIFY(runner.start(*doc, start).has_value());
        int finished_actions = 0;
        for (int answers = 0; answers < kMaxAnswers; ++answers) {
            if (finished_actions < host.ran.size()) {
                runner.actionFinished(host.ran.at(finished_actions++), success());
                continue;
            }
            if (!host.answerOne()) {
                break;
            }
        }
        const auto finished = runner.finish();
        QVERIFY2(finished.has_value(),
                 qPrintable(entry.id + QStringLiteral(": ") +
                            (finished ? QString() : finished.error())));
    }
}

// The engine reads a spliced or indirected command as one it cannot inspect (asked about in
// Assisted, refused in Unattended), so no built-in is written that way unless recorded: each
// recorded step is flagged for exactly its listed forms, at system_change or above.
void FlowBuiltinsTests::noBuiltInShellStepReadsAsObfuscatedOrUnmarkedCatastrophic() {
    std::expected<QHash<QString, Exempt>, QString> exempt = loadExempt();
    QVERIFY2(exempt.has_value(), qPrintable(exempt ? QString() : exempt.error()));
    const auto manifest = FlowBuiltinManifest::load();
    QVERIFY2(manifest.has_value(), qPrintable(manifest ? QString() : manifest.error()));
    const FlowCatalog catalog(QString::fromLatin1(FlowCatalog::kBuiltInRoot), nullptr);
    QStringList problems;
    int shell_steps = 0;
    for (const FlowCollection collection : {FlowCollection::Flows, FlowCollection::Parts}) {
        const QString name = collection == FlowCollection::Flows ? QStringLiteral("flows")
                                                                 : QStringLiteral("parts");
        for (const FlowCatalogEntry& entry : catalog.entries(collection)) {
            for (const QJsonValue value : stepsOf(collection, entry.document)) {
                const QJsonObject step = value.toObject();
                if (!isShellStep(step)) {
                    continue;
                }
                ++shell_steps;
                const QString node = step.value(QStringLiteral("id")).toString();
                const QString key = QStringLiteral("%1/%2/%3").arg(name, entry.id, node);
                const QString command = step.value(QStringLiteral("action"))
                                            .toObject()
                                            .value(QStringLiteral("args"))
                                            .toObject()
                                            .value(QStringLiteral("command"))
                                            .toString();
                const bool offered =
                    manifest->provenanceFor(collection, entry.id, node, command).has_value();
                problems.append(inspectionProblems(key, step, offered, &*exempt));
            }
        }
    }
    for (auto it = exempt->cbegin(); it != exempt->cend(); ++it) {
        if (!it->seen) {
            problems.append(it.key() + QStringLiteral(": listed but names no built-in shell step"));
        }
    }
    QVERIFY(shell_steps > 0);
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(u'\n')));
}

void FlowBuiltinsTests::everyPackageStepNamesWhatItWorksOn() {
    const FlowCatalog catalog(QString::fromLatin1(FlowCatalog::kBuiltInRoot), nullptr);
    QStringList problems;
    int package_steps = 0;
    for (const FlowCollection collection : {FlowCollection::Flows, FlowCollection::Parts}) {
        for (const FlowCatalogEntry& entry : catalog.entries(collection)) {
            for (const QJsonValue value : stepsOf(collection, entry.document)) {
                const QJsonObject action =
                    value.toObject().value(QStringLiteral("action")).toObject();
                const QString tool = action.value(QStringLiteral("tool")).toString();
                if (tool != QLatin1String("sak_package_manager") &&
                    tool != QLatin1String("sak_offline_downloader")) {
                    continue;
                }
                ++package_steps;
                if (const std::optional<QString> problem = packageStepProblem(action)) {
                    problems.append(
                        QStringLiteral("%1/%2: %3")
                            .arg(entry.id,
                                 value.toObject().value(QStringLiteral("id")).toString(),
                                 *problem));
                }
            }
        }
    }
    QVERIFY(package_steps > 0);
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(u'\n')));
}

// The program's provenance for a compiled-in built-in's pinned step: the manifest compiled in
// is the one the permission engine pins, and the step's exact command gets that pin and its own
// hash; one character more gets nothing.
void FlowBuiltinsTests::aCompiledInBuiltInsPinnedStepCarriesTheBuildsPin() {
    const FlowBuiltinManifest* manifest = FlowBuiltinManifest::shipped();
    QVERIFY(manifest != nullptr);
    QCOMPARE(manifest->sha256(), sak::ai::aiShippedBuiltInFlowManifestPin());
    Registry actions;
    const FlowLibrary library(QString::fromLatin1(FlowCatalog::kBuiltInRoot),
                              nullptr,
                              actions.context());
    const auto runnable = library.runnable(kPinnedFlow);
    QVERIFY2(runnable.has_value(), qPrintable(runnable ? QString() : runnable.error()));
    QVERIFY(runnable->compiled_in);
    const FlowStepProvenance provenance = flowRunProvenance(*runnable, manifest);
    QVERIFY(static_cast<bool>(provenance));
    const QString command = builtInAction(library.catalog(), kPinnedFlow, kPinnedStep)
                                .value(QStringLiteral("args"))
                                .toObject()
                                .value(QStringLiteral("command"))
                                .toString();
    QVERIFY(!command.isEmpty());
    const std::optional<FlowCommandProvenance> pinned = provenance(kPinnedStep, command);
    QVERIFY(pinned.has_value());
    QCOMPARE(pinned->manifest_sha256, sak::ai::aiShippedBuiltInFlowManifestPin());
    QCOMPARE(pinned->command_sha256, FlowBuiltinManifest::commandSha256(command));
    QVERIFY(!provenance(kPinnedStep, command + u' ').has_value());
}

// Whether a run is a compiled-in built-in is the catalog's answer, never the document's: a
// technician's copy of a built-in (its steps' commands unchanged, under its own id) and the
// built-in's own file read from a folder on disk carry no provenance at all.
void FlowBuiltinsTests::aCopyOfABuiltInCarriesNoProvenance() {
    const FlowBuiltinManifest* manifest = FlowBuiltinManifest::shipped();
    QVERIFY(manifest != nullptr);
    Registry actions;
    QTemporaryDir data;
    QVERIFY(data.isValid());
    const std::unique_ptr<FlowLibrary> library = FlowLibrary::openAt(
        QString::fromLatin1(FlowCatalog::kBuiltInRoot), storeIn(data.path()), actions.context());
    const QString command = builtInAction(library->catalog(), kPinnedFlow, kPinnedStep)
                                .value(QStringLiteral("args"))
                                .toObject()
                                .value(QStringLiteral("command"))
                                .toString();
    const std::expected<QString, QString> copy = library->duplicate(kPinnedFlow);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QCOMPARE(builtInAction(library->catalog(), *copy, kPinnedStep)
                 .value(QStringLiteral("args"))
                 .toObject()
                 .value(QStringLiteral("command"))
                 .toString(),
             command);
    const auto copied = library->runnable(*copy);
    QVERIFY2(copied.has_value(), qPrintable(copied ? QString() : copied.error()));
    QVERIFY(!copied->compiled_in);
    QVERIFY(!static_cast<bool>(flowRunProvenance(*copied, manifest)));
    QVERIFY(
        !manifest->provenanceFor(FlowCollection::Flows, *copy, kPinnedStep, command).has_value());

    QTemporaryDir disk;
    QVERIFY(disk.isValid());
    QVERIFY(copyBuiltInsTo(disk.path()));
    const FlowLibrary from_disk(disk.path(), nullptr, actions.context());
    const auto read = from_disk.runnable(kPinnedFlow);
    QVERIFY2(read.has_value(), qPrintable(read ? QString() : read.error()));
    QVERIFY(from_disk.catalog().isBuiltIn(FlowCollection::Flows, kPinnedFlow));
    QVERIFY(!read->compiled_in);
    QVERIFY(!static_cast<bool>(flowRunProvenance(*read, manifest)));
}

// End to end over the real command family and the real engine: every listed built-in step is
// read by prepare() as uninspectable, and in Unattended is refused for that without provenance.
// A step pinned by the manifest gets its provenance from the program and is then not refused for
// it; a step that splices ${inputs} gets none and stays refused.
void FlowBuiltinsTests::everyListedStepIsJudgedWithItsProvenance() {
    const std::expected<QHash<QString, Exempt>, QString> exempt = loadExempt();
    QVERIFY2(exempt.has_value(), qPrintable(exempt ? QString() : exempt.error()));
    QVERIFY(FlowBuiltinManifest::shipped() != nullptr);
    ProvenanceProbe probe;
    QVERIFY(probe.ready());
    QStringList problems;
    int pinned_steps = 0;
    for (auto it = exempt->cbegin(); it != exempt->cend(); ++it) {
        const bool pinned = it->provenance == QLatin1String(kProvenancePinned);
        problems.append(probe.check(it.key(), pinned));
        pinned_steps += pinned ? 1 : 0;
    }
    QVERIFY(pinned_steps > 0);
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(u'\n')));
}

// Every built-in step, exactly as the host hands it to the tool runner (flowToolCall), is
// accepted by its tool family's prepare() on the program's own runner (makeProductToolRunner):
// no argument a step holds as written (a timeout, an output budget, an action id, a URL) is one
// its family refuses when the step runs. A step that fills an argument other than a shell
// command's text from an input is checked by its family when it runs, with the value given.
void FlowBuiltinsTests::everyBuiltInStepIsAcceptedByItsToolFamily() {
    Registry actions;
    sak::ai::AiToolServiceHost services(actions.quick, {});
    const std::unique_ptr<sak::ai::AiFamilyToolRunner> runner =
        sak::ai::makeProductToolRunner(services.services());
    QVERIFY(runner != nullptr);
    sak::ai::AiToolCallContext context;
    context.access_mode = sak::ai::AiAccessMode::AssistedFullAccess;
    context.session_policy = sak::ai::AiToolPolicy::MutatingRequiresLease;
    context.user_message = QStringLiteral("run the built-in workflow");
    // As the host gives every call of a run: the run's own folder for the files it makes.
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    context.artifacts =
        std::make_shared<const sak::ai::AiRunArtifactStore>(runs.path(), FlowRunStore::newRunId());
    const FlowCatalog catalog(QString::fromLatin1(FlowCatalog::kBuiltInRoot), nullptr);
    QStringList problems;
    int checked = 0;
    for (const FlowCollection collection : {FlowCollection::Flows, FlowCollection::Parts}) {
        for (const FlowCatalogEntry& entry : catalog.entries(collection)) {
            for (const QJsonValue value : stepsOf(collection, entry.document)) {
                if (!value.toObject().contains(QStringLiteral("action"))) {
                    continue;
                }
                const std::optional<FlowActionRequest> request = builtInRequest(entry.id,
                                                                                value.toObject());
                if (!request) {
                    continue;
                }
                ++checked;
                const sak::ai::AiToolPreparation preparation =
                    runner->prepare(flowToolCall(*request), context);
                if (!preparation.refusal.isEmpty()) {
                    problems.append(request->request_id + QStringLiteral(": ") +
                                    preparation.refusal);
                }
            }
        }
    }
    QVERIFY(checked > 0);
    if (!problems.isEmpty()) {
        // On stderr too: a CI log shows a test's stderr, not its results file.
        qWarning().noquote() << "refused by its tool family:\n" + problems.join(u'\n');
    }
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(u'\n')));
}

QTEST_GUILESS_MAIN(FlowBuiltinsTests)
#include "test_flow_builtins.moc"
