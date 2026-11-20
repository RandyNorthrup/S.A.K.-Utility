// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// FlowHarnessHost: the start, the judgement of each step through the tool runner's prepare(), the
// approvals, the one call of the tool runner, the one result point, and the change log's one
// writer (the settlement observer). The cards and the run view are in flow_harness_cards.cpp; the
// disks a pinned step is checked against in flow_harness_disks.cpp.

#include "sak/flow/flow_harness_host.h"

#include "sak/ai/ai_secret_redaction.h"
#include "sak/flow/flow_policy.h"
#include "sak/flow/flow_schema.h"
#include "sak/logger.h"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <utility>

namespace sak::flow {

namespace {

/// Lines, and characters, of a call's output a step's result summary keeps.
constexpr qsizetype kSummaryLines = 5;
constexpr qsizetype kSummaryChars = 500;
/// Characters one result field keeps.
constexpr qsizetype kFieldChars = 1000;
/// Seconds in a minute.
constexpr qint64 kSecondsPerMinute = 60;
/// A time limit under this many seconds is told in seconds, at or over it in minutes.
constexpr qint64 kLimitInMinutesFrom = 2 * kSecondsPerMinute;

QString compactJson(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString higherRisk(const QString& first, const QString& second) {
    return FlowSchema::riskRank(second) > FlowSchema::riskRank(first) ? second : first;
}

FlowAction actionOf(const FlowActionRequest& request) {
    return FlowAction{.tool = request.tool, .operation = request.operation, .args = request.args};
}

/// The harness tool's arguments for @p request: the step's own (substituted) arguments, in the
/// shape the harness tool of the same name takes. A command and a download take them as they
/// are; an S.A.K. action's id and arguments object are its action_id and its arguments string;
/// a package or downloader step carries its operation as the tool's "operation" argument.
QJsonObject toolArguments(const FlowActionRequest& request) {
    if (request.tool == QLatin1String("sak_app_action")) {
        return QJsonObject{
            {QStringLiteral("operation"), request.operation},
            {QStringLiteral("action_id"), request.args.value(QStringLiteral("id")).toString()},
            {
                QStringLiteral("arguments"),
                compactJson(request.args.value(QStringLiteral("args")).toObject()),
            },
        };
    }
    if (request.tool == QLatin1String("sak_package_manager") ||
        request.tool == QLatin1String("sak_offline_downloader")) {
        QJsonObject args = request.args;
        args.insert(QStringLiteral("operation"), request.operation);
        return args;
    }
    return request.args;
}

/// The harness's tool call a step is. The flow tool's name is the harness tool's. The runner's
/// request id names the run (action-<run id>-<n>), so as the call id it is unique on a runner
/// other runs share.
ai::OpenAIFunctionCall toolCallOf(const FlowActionRequest& request) {
    return ai::OpenAIFunctionCall{
        .call_id = request.request_id,
        .name = request.tool,
        .arguments_json = compactJson(toolArguments(request)),
    };
}

bool isPackageTool(const QString& tool) {
    return tool == QLatin1String("sak_package_manager") ||
           tool == QLatin1String("sak_offline_downloader");
}

/// The packages @p args names, when the step names them outright (a placeholder is not known yet).
QStringList packagesNamed(const QJsonObject& args) {
    QStringList names;
    const auto add = [&names](const QJsonValue& value) {
        const QString name = value.toString().trimmed();
        if (!name.isEmpty() && !name.contains(QLatin1String("${"))) {
            names.append(name);
        }
    };
    add(args.value(QStringLiteral("package_id")));
    for (const QJsonValue item : args.value(QStringLiteral("packages")).toArray()) {
        add(item.toObject().value(QStringLiteral("package_id")));
    }
    return names;
}

/// One package step as the Unattended danger question lists it.
QString packageLine(const FlowNode& node) {
    if (!node.action) {
        return node.title;
    }
    const FlowAction& action = *node.action;
    QString line = QStringLiteral("%1: %2 %3").arg(node.title, action.tool, action.operation);
    const QStringList names = packagesNamed(action.args);
    if (!names.isEmpty()) {
        line += QStringLiteral(" (%1)").arg(names.join(QStringLiteral(", ")));
    }
    return line;
}

/// A refusal before the engine is asked: no runner, or a call the runner's prepare() refuses.
ai::AiPermissionJudgement refusedJudgement(const QString& reason) {
    ai::AiPermissionJudgement judgement;
    judgement.verdict = ai::AiPermissionVerdict::Deny;
    judgement.settled_by = ai::AiPermissionSettledBy::Policy;
    judgement.reason = reason;
    return judgement;
}

/// The words of a refused Unattended start.
QString unattendedRefusal(const ai::UnattendedStart& began) {
    if (!began.notice.isEmpty()) {
        return began.notice;
    }
    switch (began.outcome) {
    case ai::UnattendedStartOutcome::Declined:
        return QStringLiteral("Unattended was not turned on, so the workflow did not start");
    case ai::UnattendedStartOutcome::RestorePointCancelled:
        return QStringLiteral(
            "The restore point question was cancelled, so the workflow did not start");
    case ai::UnattendedStartOutcome::RestorePointFailedStop:
        return QStringLiteral(
            "The restore point was not created and you chose to stop, so the workflow did not "
            "start");
    case ai::UnattendedStartOutcome::ElevationRefused:
    case ai::UnattendedStartOutcome::NotConfigured:
    case ai::UnattendedStartOutcome::Started:
        break;
    }
    return QStringLiteral("Unattended is not available here, so the workflow did not start");
}

bool unattendedCatastrophic(const ai::AiPermissionJudgement& judgement) {
    return judgement.settled_by == ai::AiPermissionSettledBy::UnattendedCatastrophic;
}

/// The call ran to its end and its own result is not a failure.
bool endedCleanly(const ai::AiToolSettlement& settlement) {
    return settlement.kind == ai::AiToolSettlementKind::Output && !settlement.tool_reported_failure;
}

/// Why a call that did not end cleanly ended, in the settlement's words when it has some.
QString failureOf(const ai::AiToolSettlement& settlement) {
    if (!settlement.failure_reason.isEmpty()) {
        return settlement.failure_reason;
    }
    switch (settlement.kind) {
    case ai::AiToolSettlementKind::Output:
        return QStringLiteral("the tool reported a failure");
    case ai::AiToolSettlementKind::Cancelled:
        return QStringLiteral("cancelled before it started");
    case ai::AiToolSettlementKind::Interrupted:
        return QStringLiteral("interrupted while it ran");
    case ai::AiToolSettlementKind::Error:
        break;
    }
    return QStringLiteral("the tool call failed");
}

/// "1 second", "5 minutes": @p count of a unit named @p one or @p many.
QString countOf(qint64 count, const char* one, const char* many) {
    return QStringLiteral("%1 %2").arg(count).arg(QLatin1String(count == 1 ? one : many));
}

/// A time limit of @p seconds in words: seconds under two minutes ("90 seconds"), else minutes
/// and any seconds left over ("60 minutes", "61 minutes 30 seconds").
QString limitWords(qint64 seconds) {
    if (seconds < kLimitInMinutesFrom) {
        return countOf(seconds, "second", "seconds");
    }
    QString words = countOf(seconds / kSecondsPerMinute, "minute", "minutes");
    if (const qint64 rest = seconds % kSecondsPerMinute; rest != 0) {
        words += QLatin1Char(' ') + countOf(rest, "second", "seconds");
    }
    return words;
}

/// Whether @p settlement is a command stopped at its time limit: the tool's own result says
/// timed_out, as a command run directly and one run by the elevated helper both report it.
bool stoppedAtItsLimit(const ai::AiToolSettlement& settlement) {
    if (settlement.kind != ai::AiToolSettlementKind::Output || !settlement.tool_reported_failure) {
        return false;
    }
    const QJsonDocument result = QJsonDocument::fromJson(settlement.output.output.toUtf8());
    return result.isObject() && result.object().value(QStringLiteral("timed_out")).toBool(false);
}

/// Why a step stopped at its time limit: the limit, from the call's own timeout_seconds, and that
/// it may just need longer, never that it is safe to run again (the step's own text says that
/// when it is). The step's name goes in front of it where it is shown. "timed out" stays in the
/// words, so the recovery policy reads them as it read the command's own "Command timed out".
QString timedOutReason(const ai::AiToolSettlement& settlement) {
    const QJsonObject args =
        QJsonDocument::fromJson(settlement.call.arguments_json.toUtf8()).object();
    const qint64 seconds = args.value(QStringLiteral("timeout_seconds")).toInteger(0);
    const QString when = seconds > 0 ? QStringLiteral("after %1").arg(limitWords(seconds))
                                     : QStringLiteral("at its time limit");
    return QStringLiteral(
               "timed out %1 and S.A.K. stopped it. It may just need longer on this PC. "
               "Check its output before you run it again.")
        .arg(when);
}

/// The first lines of @p text, redacted.
QString summaryOf(const QString& text) {
    const QStringList lines = ai::redactSecrets(text).split(QLatin1Char('\n'));
    return lines.mid(0, kSummaryLines).join(QLatin1Char('\n')).left(kSummaryChars);
}

/// The scalar fields of an output that is a JSON object, redacted: what a later step's
/// ${result_<step>_<field>} reads (a path, a hash).
QJsonObject fieldsOf(const QString& output) {
    const QJsonDocument document = QJsonDocument::fromJson(output.toUtf8());
    if (!document.isObject()) {
        return {};
    }
    const QJsonObject redacted = ai::redactSecretsInJson(document.object());
    QJsonObject fields;
    for (auto it = redacted.constBegin(); it != redacted.constEnd(); ++it) {
        if (it.value().isString()) {
            fields.insert(it.key(), it.value().toString().left(kFieldChars));
        } else if (it.value().isDouble() || it.value().isBool()) {
            fields.insert(it.key(), it.value());
        }
    }
    return fields;
}

/// What one settlement means for its step: Output is the tool's result (failed when the tool
/// says so); Error, Cancelled and Interrupted fail the step with their reason.
FlowActionResult resultOf(const ai::AiToolSettlement& settlement) {
    FlowActionResult result;
    result.success = endedCleanly(settlement);
    if (settlement.exit_code) {
        result.exit_code = static_cast<int>(*settlement.exit_code);
    }
    result.elevated = settlement.elevated;
    const QString& output = settlement.output.output;
    result.summary = summaryOf(settlement.visible_output.isEmpty() ? output
                                                                   : settlement.visible_output);
    result.output_sha256 = QString::fromLatin1(
        QCryptographicHash::hash(output.toUtf8(), QCryptographicHash::Sha256).toHex());
    result.fields = fieldsOf(output);
    if (!result.success) {
        result.error = stoppedAtItsLimit(settlement) ? timedOutReason(settlement)
                                                     : failureOf(settlement);
    }
    return result;
}

}  // namespace

ai::OpenAIFunctionCall flowToolCall(const FlowActionRequest& request) {
    return toolCallOf(request);
}

QString flowPackageIntent(const QString& title, const QString& body, const QString& flow_name) {
    QStringList lines{title};
    if (!body.trimmed().isEmpty()) {
        lines.append(body);
    }
    lines.append(QString(kFlowRunStartMarker).arg(flow_name));
    return lines.join(u'\n');
}

// ======================================================================
// Construction and the run
// ======================================================================

FlowHarnessHost::FlowHarnessHost(ai::IAiToolRunner* tool_runner,
                                 FlowHarnessSeams seams,
                                 QObject* parent)
    : QObject(parent)
    , m_tool_runner(tool_runner)
    , m_seams(std::move(seams))
    , m_own_approvals([this] { return approvalContext(); })
    , m_approvals(m_seams.approvals != nullptr ? m_seams.approvals : &m_own_approvals)
    , m_runner(this, m_seams.saver) {
    // The program's one service shows its native questions with its owner's presenter; only a
    // service of the run's own is given the run's.
    m_own_approvals.setNativePresenter(m_seams.presenter);
    connect(m_approvals,
            &ai::AiApprovalService::approvalRequested,
            this,
            &FlowHarnessHost::onApprovalRequested);
    connect(m_approvals,
            &ai::AiApprovalService::approvalSettled,
            this,
            &FlowHarnessHost::onApprovalSettled);
    connect(&m_runner, &FlowRunner::runChanged, this, &FlowHarnessHost::onRunChanged);
    connect(&m_runner, &FlowRunner::noticeAdded, this, [this] { Q_EMIT viewChanged(); });
    if (tool_runner != nullptr) {
        // The change log's writer sees every settlement first; the step's result follows the
        // runner's settled().
        tool_runner->addSettlementObserver(this);
        connect(tool_runner, &ai::IAiToolRunner::settled, this, &FlowHarnessHost::finishCall);
        connect(
            tool_runner, &ai::IAiToolRunner::noteReported, this, &FlowHarnessHost::onNoteReported);
    }
}

FlowHarnessHost::~FlowHarnessHost() {
    // Every open native dialog is closed and every approval settled once, answering nothing.
    m_closing = true;
    if (!m_tool_runner.isNull()) {
        // A run closes with no step out (finish and abandon refuse while one runs); a call still
        // out when the program closes the host is stopped, and its settlement finds no writer.
        for (auto it = m_calls.cbegin(); it != m_calls.cend(); ++it) {
            if (!m_finished.contains(it.key()) &&
                m_tool_runner->cancel(it.key(), QString(kFlowRunStoppedReason))) {
                logError(
                    "Workflow run {}: call {} was still running when the run closed; it was "
                    "stopped, and what it changed is not in the run's change log",
                    m_run_id.toStdString(),
                    it.key().toStdString());
            }
        }
        m_tool_runner->removeSettlementObserver(this);
    }
    cancelApprovals(QStringLiteral("the workflow run was closed"));
    m_own_approvals.setNativePresenter(nullptr);
    if (m_starting && m_seams.unattended != nullptr) {
        m_seams.unattended->cancelStart();
    }
    endUnattended();
}

bool FlowHarnessHost::isOpen() const {
    return m_started && currentRun().state == FlowRunState::Open;
}

ai::AiApprovalContext FlowHarnessHost::approvalContext() const {
    const bool unattended = m_mode == FlowRunMode::Unattended;
    return ai::AiApprovalContext{
        .mode = unattended ? ai::AiAccessMode::UnattendedFullAccess
                           : ai::AiAccessMode::AssistedFullAccess,
        .unattended_confirmed = unattended && m_seams.unattended != nullptr &&
                                m_seams.unattended->isActiveFor(m_run_id),
        .lease_manager_available = m_seams.lease_manager_available &&
                                   m_seams.lease_manager_available(),
    };
}

QStringList FlowHarnessHost::readSteps(const FlowDoc& doc, QSet<QString>* package_steps) {
    QStringList package_lines;
    for (const FlowNode& node : doc.nodes) {
        m_step_text.insert(node.id, {node.title, node.body});
        if (node.action && isPackageTool(node.action->tool)) {
            package_lines.append(packageLine(node));
            package_steps->insert(node.id);
        }
    }
    return package_lines;
}

std::expected<void, QString> FlowHarnessHost::start(const FlowDoc& doc, const FlowRunStart& start) {
    if (m_started) {
        return std::unexpected(QStringLiteral("this workflow run has already started"));
    }
    if (doc.startNode() == nullptr) {
        return std::unexpected(QStringLiteral("the workflow has no single start step"));
    }
    m_mode = start.mode;
    m_run_id = start.run_id;
    m_artifacts = m_seams.artifacts ? m_seams.artifacts(m_run_id) : nullptr;
    m_user_message = start.user_message;
    m_flow_name = doc.name;
    m_driver = start.driver;
    QSet<QString> package_steps;
    const QStringList package_lines = readSteps(doc, &package_steps);
    m_cancel = ai::CancellationToken::createRoot(start.run_id);
    m_has_pins = std::ranges::any_of(doc.nodes,
                                     [](const FlowNode& node) { return !node.pin.isEmpty(); });
    if (start.mode != FlowRunMode::Unattended) {
        openRun(doc, start);
        return {};
    }
    if (m_seams.unattended == nullptr) {
        return std::unexpected(
            QStringLiteral("Unattended is not available here, so the workflow did not start"));
    }
    // The one danger question (listing every package step) and the one restore-point question,
    // natively, up front; the restore point is made off the GUI thread. The run opens only once
    // the session is on.
    m_starting = true;
    m_start_returned = false;
    m_start_refusal.reset();
    m_seams.unattended->beginAsync(
        start.run_id,
        package_lines,
        [this, doc, start, package_steps, alive = QPointer<FlowHarnessHost>(this)](
            const ai::UnattendedStart& began) {
            if (!alive.isNull()) {
                unattendedStarted(began, doc, start, package_steps);
            }
        });
    m_start_returned = true;
    if (m_start_refusal && !m_starting && !m_started) {
        return std::unexpected(*m_start_refusal);  // answered at once
    }
    return {};
}

void FlowHarnessHost::unattendedStarted(const ai::UnattendedStart& began,
                                        const FlowDoc& doc,
                                        const FlowRunStart& start,
                                        const QSet<QString>& package_steps) {
    m_starting = false;
    const bool start_returned = m_start_returned;
    if (began.outcome != ai::UnattendedStartOutcome::Started) {
        m_start_refusal = unattendedRefusal(began);
        if (start_returned) {
            Q_EMIT startRefused(*m_start_refusal);
            Q_EMIT viewChanged();
        }
        return;
    }
    m_listed_package_steps = package_steps;
    if (began.restore_point_created) {
        m_restore_point = QStringLiteral("created when Unattended started");
    }
    addNotice(began.notice);
    openRun(doc, start);
    if (start_returned) {
        Q_EMIT viewChanged();
    }
}

void FlowHarnessHost::openRun(const FlowDoc& doc, const FlowRunStart& start) {
    m_started = true;
    deliver([this, doc, start] {
        if (const std::expected<void, QString> started = m_runner.start(doc, start); !started) {
            addNotice(started.error());
        }
    });
}

void FlowHarnessHost::cancelRun(const QString& reason) {
    if (m_starting) {
        // Nothing has run: the start under way is abandoned (an open question closed, a restore
        // point still being made answers nothing) and the run never opens.
        m_starting = false;
        m_seams.unattended->cancelStart();
        m_start_refusal = reason.simplified().isEmpty()
                              ? QStringLiteral("The workflow run was stopped before it started")
                              : reason.simplified();
        Q_EMIT startRefused(*m_start_refusal);
        Q_EMIT viewChanged();
        return;
    }
    if (!isOpen()) {
        return;
    }
    m_stop_reason = reason.simplified();
    // Each open approval settles once, as cancelled, and its native dialog closes.
    cancelApprovals(QStringLiteral("the workflow run was cancelled"));
    m_cards.clear();
    m_runner.cancel(reason);
    Q_EMIT viewChanged();
}

void FlowHarnessHost::stopUnwatched(const QString& reason) {
    // Set first: the always-run steps the cancel walks to are judged with nobody to ask.
    m_unwatched = true;
    cancelRun(reason);
}

std::expected<void, QString> FlowHarnessHost::abandonRun(const QString& reason) {
    const std::expected<void, QString> abandoned = m_runner.abandon(reason);
    if (!abandoned) {
        return abandoned;
    }
    cancelApprovals(QStringLiteral("the workflow run was abandoned"));
    m_cards.clear();
    endUnattended();
    Q_EMIT viewChanged();
    return {};
}

void FlowHarnessHost::cancelApprovals(const QString& reason) {
    QStringList open;
    for (const Judged& judged : std::as_const(m_judged)) {
        if (!judged.approval_id.isEmpty()) {
            open.append(judged.approval_id);
        }
    }
    // Collected first: each cancel settles at once, and its settlement changes m_judged.
    for (const QString& approval_id : std::as_const(open)) {
        m_approvals->cancel(approval_id, reason);
    }
}

void FlowHarnessHost::onRunChanged() {
    closeRunIfDone();
    Q_EMIT viewChanged();
}

void FlowHarnessHost::closeRunIfDone() {
    // Every step closed and nothing waits: the run is finished (finish refuses otherwise).
    if (!isOpen() || currentRun().hasOpenItems() || !m_cards.isEmpty() || !m_held.isEmpty() ||
        currentRun().items.isEmpty()) {
        return;
    }
    if (m_runner.finish()) {
        endUnattended();
    }
}

void FlowHarnessHost::endUnattended() {
    if (m_seams.unattended != nullptr && m_seams.unattended->isActiveFor(m_run_id)) {
        m_seams.unattended->end(ai::UnattendedSessionEnd::LeftUnattended);
    }
}

void FlowHarnessHost::addNotice(const QString& text) {
    if (text.isEmpty() || m_notices.contains(text)) {
        return;
    }
    m_notices.append(text);
    Q_EMIT viewChanged();
}

// ======================================================================
// Judging, through the tool runner's prepare()
// ======================================================================

std::expected<ai::IAiToolRunner*, QString> FlowHarnessHost::connectedRunner() const {
    if (m_tool_runner.isNull()) {
        // The one place a missing runner refuses a step: prepare() and run() both ask here, so
        // without a runner nothing is judged runnable and nothing reaches the PC.
        return std::unexpected(QString(kFlowToolRunnerNotConnected));
    }
    return m_tool_runner.data();
}

ai::AiToolCallContext FlowHarnessHost::callContext(const FlowActionRequest& request) const {
    ai::AiToolCallContext context;
    context.access_mode = approvalContext().mode;
    context.session_policy = kFlowToolPolicy;
    context.cancel_token = m_cancel;
    context.artifacts = m_artifacts;
    context.user_message = intentFor(request);
    return context;
}

QString FlowHarnessHost::intentFor(const FlowActionRequest& request) const {
    if (m_driver != FlowRunDriver::Technician || !isPackageTool(request.tool)) {
        return m_user_message;
    }
    // The technician's run start and this step's own words: what the person asked for here.
    const auto step = m_step_text.constFind(request.node_id);
    return step != m_step_text.cend() ? flowPackageIntent(step->first, step->second, m_flow_name)
                                      : flowPackageIntent(request.title, QString(), m_flow_name);
}

std::optional<QString> FlowHarnessHost::unlistedPackageRefusal(
    const FlowActionRequest& request) const {
    if (m_mode != FlowRunMode::Unattended || !isPackageTool(request.tool) ||
        m_listed_package_steps.contains(request.node_id)) {
        return std::nullopt;
    }
    return QString(kFlowUnlistedPackageRefusal);
}

std::expected<ai::AiToolPreparation, QString> FlowHarnessHost::prepare(const Judged& judged,
                                                                       bool human_confirmed) const {
    if (const std::optional<QString> unlisted = unlistedPackageRefusal(judged.request)) {
        return std::unexpected(*unlisted);  // the runner is not even asked
    }
    const std::expected<ai::IAiToolRunner*, QString> runner = connectedRunner();
    if (!runner) {
        return std::unexpected(runner.error());
    }
    ai::AiToolPreparation preparation = (*runner)->prepare(judged.call,
                                                           callContext(judged.request));
    if (!preparation.refusal.isEmpty()) {
        return std::unexpected(preparation.refusal);  // never run; the runner refuses it as asked
    }
    // The author's risk can only raise the judgement: a step marked catastrophic is judged as one.
    // Whether a call changes the PC is the runner's answer alone (its settlement's mutating flag).
    flowRaiseToAuthorRisk(&preparation.query, judged.request.risk, human_confirmed);
    preparation.query.provenance = provenanceOf(judged.request);
    return preparation;
}

ai::AiCommandProvenance FlowHarnessHost::provenanceOf(const FlowActionRequest& request) const {
    // Only the program's seam gives provenance (a compiled-in built-in), keyed by the step's node
    // and the command it runs; the engine checks it again against the text prepare() read.
    if (!m_seams.provenance) {
        return {};
    }
    const QJsonValue command = request.args.value(QStringLiteral("command"));
    if (!command.isString()) {
        return {};
    }
    const std::optional<FlowCommandProvenance> pinned = m_seams.provenance(request.node_id,
                                                                           command.toString());
    if (!pinned) {
        return {};
    }
    return ai::AiCommandProvenance{
        .built_in_pinned = true,
        .manifest_sha256 = pinned->manifest_sha256,
        .command_sha256 = pinned->command_sha256,
    };
}

FlowVerdict FlowHarnessHost::judge(const FlowActionRequest& request) {
    const auto known = m_judged.find(request.request_id);
    if (known != m_judged.end() && known->answered) {
        return judgeAgain(*known);
    }
    Judged judged;
    judged.request = request;
    judged.call = toolCallOf(request);
    const FlowVerdict verdict = firstJudgement(judged);
    m_judged.insert(request.request_id, judged);
    return verdict;
}

FlowVerdict FlowHarnessHost::firstJudgement(Judged& judged) {
    judged.policy_class = flowPolicyClass(actionOf(judged.request), m_seams.action_lookup);
    const std::expected<ai::AiToolPreparation, QString> prepared = prepare(judged, false);
    if (!prepared) {
        judged.judgement = refusedJudgement(prepared.error());
        return verdictOf(judged);
    }
    judged.preparation = *prepared;
    if (m_unwatched) {
        // Nobody can answer a card now: the engine judges the step as it judges any call, and
        // no card is opened (askUnwatched skips a step whose verdict would need one).
        judged.judgement = engineJudgement(judged.preparation.query);
    } else {
        const ai::AiApprovalTicket ticket = m_approvals->request(approvalRequest(judged));
        judged.judgement = ticket.judgement;
        judged.approval_id = ticket.approval_id;
    }
    if (m_mode == FlowRunMode::Unattended) {
        unattendedJudgement(judged);
    }
    return verdictOf(judged);
}

ai::AiApprovalRequest FlowHarnessHost::approvalRequest(const Judged& judged) const {
    ai::AiApprovalRequest approval;
    approval.item_id = judged.request.request_id;
    if (m_seams.approval_row) {
        // A chat run's card belongs to its workflow item, under the turn of its open call.
        const FlowApprovalRow row = m_seams.approval_row();
        approval.item_id = row.item_id;
        approval.turn_id = row.turn_id;
    }
    approval.raw_args = judged.call.arguments_json;
    approval.subject = judged.preparation.subject;
    approval.query = judged.preparation.query;
    return approval;
}

void FlowHarnessHost::unattendedJudgement(Judged& judged) {
    // The service opens a card exactly when its verdict asks.
    if (judged.judgement.verdict == ai::AiPermissionVerdict::Ask) {
        // Unattended asks nothing during a run (D-C6): a question here is a refusal.
        if (!judged.approval_id.isEmpty()) {
            m_approvals->cancel(judged.approval_id,
                                QStringLiteral("Unattended asks nothing during a run"));
            judged.approval_id.clear();
        }
        judged.judgement.verdict = ai::AiPermissionVerdict::Deny;
        judged.judgement.reason = QStringLiteral(
            "refused in Unattended: S.A.K.'s policy asks about this step; run it Step by step");
    }
    judged.runnable = judged.judgement.verdict == ai::AiPermissionVerdict::Allow;
    judged.approval = QStringLiteral("unattended session %1").arg(m_run_id);
}

ai::AiPermissionJudgement FlowHarnessHost::engineJudgement(
    const ai::AiPermissionQuery& query) const {
    const ai::AiApprovalContext context = approvalContext();
    return ai::AiPermissionEngine::judge(
        query,
        context.mode,
        ai::AiPermissionSessionState{
            .unattended_confirmed = context.unattended_confirmed,
            .lease_manager_available = context.lease_manager_available,
            .read_session_rules = m_approvals->readSessionRules(),
            .built_in_flow_manifest_pin = ai::aiShippedBuiltInFlowManifestPin(),
        });
}

FlowVerdict FlowHarnessHost::judgeAgain(Judged& judged) {
    // After an answer the PC, the mode or the session may have changed: the runner reads the call
    // again and the engine judges it with what holds now; an approved catastrophic step carries
    // its confirmation.
    const std::expected<ai::AiToolPreparation, QString> prepared = prepare(judged,
                                                                           judged.human_confirmed);
    if (!prepared) {
        judged.judgement = refusedJudgement(prepared.error());
        judged.runnable = false;
        return verdictOf(judged);
    }
    judged.preparation = *prepared;
    judged.judgement = engineJudgement(judged.preparation.query);
    // An answer settles the question it was asked: the service's card answers the engine's own
    // question, the host's card only "go ahead" on a step the engine allowed. A new question is
    // refused, never taken as answered.
    const bool asks_anew = judged.judgement.verdict == ai::AiPermissionVerdict::Ask &&
                           !judged.from_service;
    if (asks_anew) {
        judged.judgement.verdict = ai::AiPermissionVerdict::Deny;
        judged.judgement.reason = QStringLiteral(
            "S.A.K.'s policy now asks about this step, and the answer given did not settle that");
    }
    judged.runnable = judged.approved && judged.judgement.verdict != ai::AiPermissionVerdict::Deny;
    return verdictOf(judged);
}

FlowVerdict FlowHarnessHost::verdictOf(const Judged& judged) {
    FlowVerdict verdict;
    verdict.policy_class = judged.policy_class;
    verdict.catastrophic = judged.judgement.catastrophic;
    verdict.reason = judged.judgement.reason.isEmpty() ? judged.judgement.notice
                                                       : judged.judgement.reason;
    switch (judged.judgement.verdict) {
    case ai::AiPermissionVerdict::Allow:
        verdict.decision = FlowVerdict::Decision::Allow;
        break;
    case ai::AiPermissionVerdict::Ask:
        verdict.decision = FlowVerdict::Decision::Ask;
        break;
    case ai::AiPermissionVerdict::Deny:
        // Unattended's catastrophic refusal is the runner's own rule: the step is skipped
        // "refused in Unattended" with its notice, and run() refuses it anyway.
        verdict.decision = unattendedCatastrophic(judged.judgement) ? FlowVerdict::Decision::Ask
                                                                    : FlowVerdict::Decision::Refuse;
        break;
    }
    return verdict;
}

// ======================================================================
// Approvals
// ======================================================================

void FlowHarnessHost::onApprovalRequested(const ai::AiApprovalRequestedEvent& event) {
    // Kept until the runner's approval question for this step turns it into a card.
    m_requested.insert(event.approval_id, event);
}

void FlowHarnessHost::onApprovalSettled(const ai::AiApprovalOutcome& outcome) {
    m_requested.remove(outcome.approval_id);
    if (m_closing) {
        return;
    }
    const auto card = std::ranges::find_if(m_cards, [&outcome](const FlowRunCard& open) {
        return open.approval_id == outcome.approval_id;
    });
    Judged* judged = judgedOfApproval(outcome.approval_id);
    if (card == m_cards.end() && judged == nullptr) {
        return;  // another run's approval, or the chat's own, on the program's one service
    }
    if (outcome.cancelled) {
        if (card != m_cards.end()) {
            m_cards.erase(card);
        }
        if (judged != nullptr) {
            judged->approval_id.clear();
        }
        Q_EMIT viewChanged();
        return;
    }
    if (judged != nullptr) {
        recordServiceAnswer(*judged, outcome);
    }
    if (card == m_cards.end()) {
        return;
    }
    // Taken out of the list before it is answered: answering may change the list.
    const FlowRunCard answered = std::move(*card);
    m_cards.erase(card);
    deliverApproval(answered,
                    outcome.approved,
                    outcome.approved ? outcome.feedback : outcome.reason);
    Q_EMIT viewChanged();
}

FlowHarnessHost::Judged* FlowHarnessHost::judgedOfApproval(const QString& approval_id) {
    // By its approval id: a chat run's card names the chat's row, not the step.
    for (Judged& judged : m_judged) {
        if (judged.approval_id == approval_id) {
            return &judged;
        }
    }
    return nullptr;
}

void FlowHarnessHost::recordServiceAnswer(Judged& judged, const ai::AiApprovalOutcome& outcome) {
    judged.answered = true;
    judged.approved = outcome.approved;
    judged.human_confirmed = outcome.human_confirmed;
    judged.from_service = true;
    judged.approval_id.clear();
    judged.approval = QStringLiteral("approval %1: %2").arg(outcome.approval_id, outcome.choice_id);
}

void FlowHarnessHost::decideNative(const QString& approval_id, const QString& choice_id) {
    const auto decided =
        m_approvals->decide(approval_id, choice_id, QString(), ai::AiApprovalChannel::Native);
    if (!decided) {
        logWarning("Workflow run: the confirmation for {} was not taken: {}",
                   approval_id.toStdString(),
                   ai::aiApprovalErrorText(decided.error()).toStdString());
    }
}

void FlowHarnessHost::deliverApproval(const FlowRunCard& card, bool approved, const QString& text) {
    const FlowAnswer answer{
        .question_id = card.question_id,
        .choice = approved ? QStringLiteral("approve") : QStringLiteral("decline"),
        .text = text,
    };
    // Queued: the runner moves on after the service (or the page's message) has returned, never
    // inside its signal.
    QMetaObject::invokeMethod(
        this,
        [this, answer] {
            deliver([this, answer] {
                if (const std::expected<void, QString> taken = m_runner.answer(answer); !taken) {
                    logWarning("Workflow run: an approval was not taken: {}",
                               taken.error().toStdString());
                }
                Q_EMIT viewChanged();
            });
        },
        Qt::QueuedConnection);
}

// ======================================================================
// Running: the one call of the tool runner, and the one result point
// ======================================================================

void FlowHarnessHost::run(const FlowActionRequest& request) {
    // A step reaches the tool runner only on a judgement that lets it run: in Unattended an
    // allow, in Assisted a person's approval judged again (judgeAgain). Nothing else gets past.
    const auto judged = m_judged.constFind(request.request_id);
    const bool runnable = judged != m_judged.cend() && judged->runnable;
    if (m_has_pins) {
        m_disks.reset();  // the step may change the disks: the next pin needs a new read
    }
    ai::AiToolRunRequest call;
    call.call = runnable ? judged->call : toolCallOf(request);  // what was judged is what runs
    call.item_id = request.node_id;
    call.turn_id = m_run_id;
    call.context = callContext(request);
    call.human_confirmed = runnable && judged->human_confirmed;
    m_calls.insert(call.call.call_id, request.request_id);
    if (!runnable) {
        settleRefused(call, QStringLiteral("not run: S.A.K.'s policy did not let this step run"));
        return;
    }
    const std::expected<ai::IAiToolRunner*, QString> runner = connectedRunner();
    if (!runner) {
        settleRefused(call, runner.error());
        return;
    }
    // Accepted: the call settles exactly once, later, through the observer and settled().
    // Refused: it never settles through the runner, so it is settled here.
    const std::expected<void, ai::AiToolRunRefusal> accepted = (*runner)->run(call);
    if (!accepted) {
        settleRefused(call, ai::aiToolRunRefusalText(accepted.error()));
    }
}

void FlowHarnessHost::cancel(const QString& request_id) {
    const std::expected<ai::IAiToolRunner*, QString> runner = connectedRunner();
    if (!runner) {
        return;  // nothing of this run ever ran
    }
    const QString call_id = m_calls.key(request_id);
    const QString why = m_stop_reason.isEmpty() ? QString(kFlowRunStoppedReason) : m_stop_reason;
    // The runner settles a call that has not started as cancelled, and stops a running one; its
    // settlement still arrives and closes the step. A call it no longer holds (a refusal on its
    // way, or one settling now) settles on its own.
    if (!(*runner)->cancel(call_id, QStringLiteral("cancelled: %1").arg(why))) {
        logInfo("Workflow run {}: call {} was not running when the run was cancelled",
                m_run_id.toStdString(),
                call_id.toStdString());
    }
}

void FlowHarnessHost::settleRefused(const ai::AiToolRunRequest& request, const QString& reason) {
    // A call the runner did not accept is settled by its caller, from the event loop like every
    // other settlement. No observer sees it, so a refusal never writes the change log.
    QMetaObject::invokeMethod(
        this,
        [this, refused = ai::aiToolRefusedSettlement(request, reason)] { finishCall(refused); },
        Qt::QueuedConnection);
}

std::optional<QString> FlowHarnessHost::requestOfCall(const QString& call_id) const {
    const auto call = m_calls.constFind(call_id);
    if (call == m_calls.cend()) {
        return std::nullopt;  // another run's call on the same runner
    }
    return *call;
}

bool FlowHarnessHost::firstSettlement(QSet<QString>* seen,
                                      const QString& call_id,
                                      const char* what) {
    if (seen->contains(call_id)) {
        ++m_duplicate_settlements;
        logError("Workflow run {}: dropped a second settlement of call {} (its {})",
                 m_run_id.toStdString(),
                 call_id.toStdString(),
                 std::string(what));
        return false;
    }
    seen->insert(call_id);
    return true;
}

void FlowHarnessHost::finishCall(const ai::AiToolSettlement& settlement) {
    const std::optional<QString> request_id = requestOfCall(settlement.call.call_id);
    if (!request_id) {
        return;
    }
    if (m_notes.remove(settlement.call.call_id)) {
        Q_EMIT viewChanged();  // a settled call's progress note goes with it
    }
    if (!firstSettlement(&m_finished, settlement.call.call_id, "result")) {
        return;
    }
    if (m_has_pins) {
        m_disks.reset();
    }
    deliver([this, request_id = *request_id, result = resultOf(settlement)] {
        m_runner.actionFinished(request_id, result);
    });
}

void FlowHarnessHost::onNoteReported(const QString& call_id, const QString& text) {
    // The runner is shared: another run's call (or the chat's) is not this run's to show. The
    // runner emits a note only while its call runs, so none arrives after the settlement.
    if (!requestOfCall(call_id)) {
        return;
    }
    const QString note = ai::redactSecrets(text).simplified();
    if (note.isEmpty()) {
        return;
    }
    m_notes.insert(call_id, note);
    Q_EMIT viewChanged();
}

QHash<QString, QString> FlowHarnessHost::stepNotes() const {
    QHash<QString, QString> notes;
    for (auto it = m_notes.cbegin(); it != m_notes.cend(); ++it) {
        const auto judged = m_judged.constFind(m_calls.value(it.key()));
        if (judged != m_judged.cend()) {
            notes.insert(judged->request.node_id, it.value());
        }
    }
    return notes;
}

// ======================================================================
// The change log's one writer
// ======================================================================

void FlowHarnessHost::toolCallSettled(const ai::AiToolSettlement& settlement) {
    const std::optional<QString> request_id = requestOfCall(settlement.call.call_id);
    if (!request_id || !firstSettlement(&m_observed, settlement.call.call_id, "change log entry")) {
        return;
    }
    const auto judged = m_judged.constFind(*request_id);
    if (judged != m_judged.cend() && changesThePc(settlement)) {
        logChange(*judged, settlement);
    }
}

bool FlowHarnessHost::changesThePc(const ai::AiToolSettlement& settlement) {
    // Exactly what the runner says the call is (H3: any call that writes outside the app's own data
    // folder, and Edit, Shell and lease calls); a call that never started changed nothing.
    return settlement.started && settlement.mutating;
}

QString FlowHarnessHost::targetOf(const FlowActionRequest& request) const {
    const QJsonObject pin = m_pins.value(request.request_id);
    if (!pin.isEmpty()) {
        return QStringLiteral("disk %1 (%2, %3 bytes)")
            .arg(pin.value(QStringLiteral("disk_number")).toVariant().toString(),
                 pin.value(QStringLiteral("model")).toString(),
                 pin.value(QStringLiteral("size_bytes")).toVariant().toString());
    }
    for (const QString& key : {
             QStringLiteral("id"),
             QStringLiteral("package"),
             QStringLiteral("packages"),
             QStringLiteral("url"),
         }) {
        const QJsonValue value = request.args.value(key);
        if (value.isString()) {
            return value.toString();
        }
        if (value.isArray()) {
            return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
        }
    }
    return {};
}

void FlowHarnessHost::logChange(const Judged& judged, const ai::AiToolSettlement& settlement) {
    const QString title = judged.request.title;
    FlowChangeItem item;  // append() stamps its id and time and redacts its command
    item.run_id = m_run_id;
    item.flow_id = judged.request.flow_id;
    item.node_id = judged.request.node_id;
    item.tool = judged.request.tool;
    item.operation = judged.request.operation;
    item.command = flowCommandPreview(actionOf(judged.request));
    item.elevated = settlement.elevated;
    if (settlement.exit_code) {
        item.exit_code = static_cast<int>(*settlement.exit_code);
    }
    item.policy_class = higherRisk(judged.request.risk, judged.policy_class);
    item.approval = judged.approval;
    item.restore_point = m_restore_point;
    item.target = targetOf(judged.request);
    item.status = endedCleanly(settlement) ? QStringLiteral("succeeded") : QStringLiteral("failed");
    QString failure;
    if (!m_seams.change_log) {
        failure = QStringLiteral("no change log is available here");
    } else if (const std::expected<FlowChangeLog, QString> log = m_seams.change_log(m_run_id);
               !log) {
        failure = log.error();
    } else if (const std::expected<QString, QString> appended = log->append(item); !appended) {
        failure = appended.error();
    }
    if (failure.isEmpty()) {
        return;
    }
    logError("Workflow run {}: \"{}\" was not recorded in the change log: {}",
             m_run_id.toStdString(),
             title.toStdString(),
             failure.toStdString());
    addNotice(QStringLiteral("\"%1\" changed the PC but was not recorded in the run's change log: "
                             "%2")
                  .arg(title, failure));
}

}  // namespace sak::flow
