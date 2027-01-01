// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// FlowChatRuns: a chat's workflow runs, each a FlowHarnessHost run the AI drives. Here are the
// calls and their one finish, the person's input questions, the workflow item and its checklist,
// and the stop when nobody watches any more; the run itself, its judge, its approvals and its
// record are the host's.

#include "sak/flow/flow_chat_runs_service.h"

#include "sak/ai/ai_secret_redaction.h"
#include "sak/flow/flow_run_store.h"
#include "sak/flow/flow_substitution.h"
#include "sak/logger.h"

#include <QJsonArray>
#include <QMetaObject>

#include <algorithm>
#include <cmath>
#include <utility>

namespace sak::flow {

namespace {

/// Longest text of one field the model reads in a call's output.
constexpr qsizetype kOutputTextMax = 1000;
/// What the chat's workflow item names as what started it.
constexpr QLatin1StringView kChatTrigger{"chat"};
/// The outcome of a questionSettled a run posts: only ever a withdrawal of its own question.
constexpr QLatin1StringView kWithdrawnOutcome{"cancelled"};
/// The selection of an input question: one value (an option, or what the person types).
constexpr QLatin1StringView kSingleSelection{"single"};

using Refused = std::unexpected<FlowChatRefusal>;

Refused refused(FlowChatRefusalCode code, const QString& message) {
    return Refused(FlowChatRefusal{.code = code, .message = message});
}

/// Text the model reads: secrets redacted (as the run's own step results are), and bounded.
QString forModel(const QString& text) {
    return ai::redactSecrets(text).left(kOutputTextMax);
}

/// The chat's todo statuses: pending, inProgress, completed and cancelled.
QString todoStatus(FlowItemStatus status) {
    switch (status) {
    case FlowItemStatus::Running:
    case FlowItemStatus::Waiting:
        return QStringLiteral("inProgress");
    case FlowItemStatus::Done:
        return QStringLiteral("completed");
    case FlowItemStatus::Failed:
    case FlowItemStatus::Skipped:
        return QStringLiteral("cancelled");
    case FlowItemStatus::Todo:
        break;
    }
    return QStringLiteral("pending");
}

bool closedStatus(FlowItemStatus status) {
    return status == FlowItemStatus::Done || status == FlowItemStatus::Failed ||
           status == FlowItemStatus::Skipped;
}

QString stateName(FlowChatRunState state) {
    switch (state) {
    case FlowChatRunState::WaitingForAi:
        return QStringLiteral("waiting_for_ai");
    case FlowChatRunState::Finished:
        return QStringLiteral("finished");
    case FlowChatRunState::Stopped:
        break;
    }
    return QStringLiteral("stopped");
}

/// The question kind of a step card the AI answers; nothing for an input or an approval.
std::optional<FlowQuestion::Kind> stepKindOf(FlowRunCard::Kind kind) {
    switch (kind) {
    case FlowRunCard::Kind::Evidence:
        return FlowQuestion::Kind::Evidence;
    case FlowRunCard::Kind::Check:
        return FlowQuestion::Kind::Check;
    case FlowRunCard::Kind::Choice:
        return FlowQuestion::Kind::Choice;
    case FlowRunCard::Kind::Input:
    case FlowRunCard::Kind::Approval:
        break;
    }
    return std::nullopt;
}

/// FlowChatOpenStep::kind: "evidence" (a plain step or a finish), "check" or "choice".
QString stepKindName(FlowQuestion::Kind kind) {
    if (kind == FlowQuestion::Kind::Check) {
        return QStringLiteral("check");
    }
    if (kind == FlowQuestion::Kind::Choice) {
        return QStringLiteral("choice");
    }
    return QStringLiteral("evidence");
}

/// A value for @p input as a run keeps it: text, a whole number written out, or a list input's
/// texts joined the way the assistant joins a list (flowListEntries reads them back).
std::optional<QString> inputText(const FlowInput& input, const QJsonValue& value) {
    if (value.isArray() && input.type == QLatin1String("list")) {
        const std::optional<QStringList> entries = flowListEntries(value);
        return entries ? std::optional<QString>(entries->join(QStringLiteral(", "))) : std::nullopt;
    }
    if (value.isString()) {
        return value.toString();
    }
    if (value.isDouble() && std::floor(value.toDouble()) == value.toDouble()) {
        return QString::number(value.toDouble(), 'f', 0);
    }
    return std::nullopt;
}

/// The person's value in @p answer: the option chosen, else what they typed.
QString answerValue(const ai::AiQuestionAnswer& answer) {
    if (answer.selected_label && !answer.selected_label->isEmpty()) {
        return *answer.selected_label;
    }
    if (answer.free_text) {
        return *answer.free_text;
    }
    if (answer.selected_labels && !answer.selected_labels->isEmpty()) {
        return answer.selected_labels->first();
    }
    return {};
}

/// The run's notices as its view lists them: the runner's and the host's.
QStringList noticesOf(const FlowHarnessHost& host) {
    QStringList notices;
    for (const QJsonValue notice : host.viewJson().value(QStringLiteral("notices")).toArray()) {
        notices.append(notice.toString());
    }
    return notices;
}

QJsonObject stepJson(const FlowRunItem& item) {
    return QJsonObject{
        {QStringLiteral("node_id"), item.node_id},
        {QStringLiteral("title"), forModel(item.title)},
        {QStringLiteral("status"), flowItemStatusName(item.status)},
        {QStringLiteral("outcome"), item.outcome},
        {QStringLiteral("evidence"), forModel(item.evidence)},
        {QStringLiteral("reason"), forModel(item.reason)},
    };
}

QJsonObject openStepJson(const FlowChatOpenStep& step) {
    return QJsonObject{
        {QStringLiteral("node_id"), step.node_id},
        {QStringLiteral("kind"), step.kind},
        {QStringLiteral("title"), forModel(step.title)},
        {QStringLiteral("text"), forModel(step.text)},
        {QStringLiteral("choices"), QJsonArray::fromStringList(step.choices)},
    };
}

/// The steps of @p run closed since a call opened with @p closed_before closed, in run order.
QJsonArray stepsSince(const FlowRun& run, const QSet<QString>& closed_before) {
    QJsonArray steps;
    for (const FlowRunItem& item : run.items) {
        if (closedStatus(item.status) && !closed_before.contains(item.node_id)) {
            steps.append(stepJson(item));
        }
    }
    return steps;
}

QJsonArray noticesSince(const QStringList& now, const QStringList& before) {
    QJsonArray notices;
    for (const QString& notice : now) {
        if (!before.contains(notice)) {
            notices.append(forModel(notice));
        }
    }
    return notices;
}

/// The run still moves with no card open: a step runs or waits for its approval to be delivered,
/// or the start waits for a disk read. Otherwise it takes no further step on its own.
bool runMoves(const FlowRun& run) {
    return run.items.isEmpty() || std::ranges::any_of(run.items, [](const FlowRunItem& item) {
               return item.status == FlowItemStatus::Running ||
                      item.status == FlowItemStatus::Waiting;
           });
}

QString orStopped(const QString& reason) {
    return reason.trimmed().isEmpty() ? QString(kFlowChatStopped) : reason;
}

/// Why a run_flow request names no chat to show the run in, or nothing.
std::optional<QString> missingIds(const FlowChatRunRequest& request, const IFlowChatSink* sink) {
    if (sink == nullptr || request.chat_id.isEmpty() || request.call_id.isEmpty()) {
        return QStringLiteral("the request names no chat or call to show the workflow run in");
    }
    if (request.item_id.isEmpty() || request.item_id == request.call_id) {
        // The run is its own transcript item, never the tool call's row.
        return QStringLiteral("the workflow run needs a transcript item id of its own");
    }
    return std::nullopt;
}

}  // namespace

QString flowStoppedItemStatus(const QString& stop_reason) {
    // "canceled: " is what FlowRunner::cancel() writes; "cancelled" is how a stop reason read
    // before the US English sweep, in runs kept from then and from a producer not changed yet.
    const bool canceled = stop_reason.startsWith(QLatin1String("canceled")) ||
                          stop_reason.startsWith(QLatin1String("cancelled"));
    return canceled ? QString(ai::kAiItemStatusCancelled) : QString(ai::kAiItemStatusFailed);
}

QList<FlowChatCatalogEntry> flowChatCatalog(const FlowLibrary& library) {
    QList<FlowChatCatalogEntry> entries;
    for (const FlowLibraryItem& item : library.items()) {
        // Exactly what runFlow() would start: runnable() refuses a workflow whose check finds an
        // error in it or in a part it uses.
        if (!library.runnable(item.id).has_value()) {
            continue;
        }
        const std::optional<FlowCatalogEntry> stored = library.catalog().find(FlowCollection::Flows,
                                                                              item.id);
        if (!stored) {
            continue;
        }
        entries.append(FlowChatCatalogEntry{
            .flow_id = item.id,
            .name = item.name,
            .summary = stored->document.value(QStringLiteral("summary")).toString(),
            .built_in = item.built_in,
            .inputs = stored->document.value(QStringLiteral("inputs")).toArray(),
        });
    }
    return entries;
}

std::expected<QJsonObject, QString> flowChatInputs(const QVector<FlowInput>& declared,
                                                   const QJsonObject& given) {
    QJsonObject inputs;
    for (auto it = given.constBegin(); it != given.constEnd(); ++it) {
        const QString id = it.key();
        const auto input =
            std::ranges::find_if(declared, [&id](const FlowInput& one) { return one.id == id; });
        if (input == declared.cend()) {
            return std::unexpected(QStringLiteral("the workflow has no input \"%1\"").arg(id));
        }
        const std::optional<QString> text = inputText(*input, it.value());
        if (!text) {
            return std::unexpected(
                QStringLiteral("the input \"%1\" takes text, a whole number or, for a list, "
                               "texts")
                    .arg(id));
        }
        if (text->trimmed().isEmpty()) {
            continue;  // left out: the run asks the person for it
        }
        if (const std::optional<QString> problem = flowInputValueProblem(*input, *text)) {
            return std::unexpected(
                QStringLiteral("the input \"%1\" was not taken: %2").arg(id, *problem));
        }
        inputs.insert(id, text->trimmed());
    }
    return inputs;
}

// ======================================================================
// Construction
// ======================================================================

FlowChatRuns::FlowChatRuns(const FlowLibrary& library,
                           ai::IAiToolRunner* tool_runner,
                           ai::AiApprovalService& approvals,
                           FlowChatHarnessSeams harness_seams,
                           QObject* parent)
    : QObject(parent)
    , m_library(&library)
    , m_tool_runner(tool_runner)
    , m_approvals(&approvals)
    , m_harness_seams(std::move(harness_seams)) {}

FlowChatRuns::~FlowChatRuns() {
    QSet<QString> chats;
    for (const auto& [run_id, run] : m_runs) {
        if (run->sink != nullptr) {
            chats.insert(run->chat_id);
        }
    }
    for (const QString& chat_id : std::as_const(chats)) {
        cancelChat(chat_id, QString(kFlowChatClosing));
    }
    // No run reports back while the runs are taken down.
    for (const auto& [run_id, run] : m_runs) {
        if (run->host != nullptr) {
            run->host->disconnect(this);
        }
    }
    m_runs.clear();
}

QList<FlowChatCatalogEntry> FlowChatRuns::catalog() const {
    return flowChatCatalog(*m_library);
}

// ======================================================================
// Finding a run
// ======================================================================

FlowChatRuns::ChatRun* FlowChatRuns::runById(const QString& run_id) const {
    const auto found = m_runs.find(run_id);
    return found != m_runs.end() ? found->second.get() : nullptr;
}

FlowChatRuns::ChatRun* FlowChatRuns::openRun(const QString& chat_id, const QString& run_id) const {
    ChatRun* run = runById(run_id);
    return run != nullptr && run->sink != nullptr && run->chat_id == chat_id ? run : nullptr;
}

FlowChatRuns::ChatRun* FlowChatRuns::runOfCall(const QString& chat_id,
                                               const QString& call_id) const {
    for (const auto& [run_id, run] : m_runs) {
        if (run->sink != nullptr && run->chat_id == chat_id && run->call &&
            run->call->call_id == call_id) {
            return run.get();
        }
    }
    return nullptr;
}

FlowChatRuns::ChatRun* FlowChatRuns::runOfQuestion(const QString& chat_id,
                                                   const QString& user_input_id) const {
    for (const auto& [run_id, run] : m_runs) {
        if (run->sink != nullptr && run->chat_id == chat_id && run->question &&
            run->question->user_input_id == user_input_id) {
            return run.get();
        }
    }
    return nullptr;
}

QStringList FlowChatRuns::watchedRunsOf(const QString& chat_id) const {
    QStringList run_ids;
    for (const auto& [run_id, run] : m_runs) {
        if (run->sink != nullptr && run->chat_id == chat_id) {
            run_ids.append(run_id);
        }
    }
    return run_ids;
}

bool FlowChatRuns::itemInUse(const QString& chat_id, const QString& item_id) const {
    return std::ranges::any_of(m_runs, [&](const auto& entry) {
        const ChatRun& run = *entry.second;
        return run.sink != nullptr && run.chat_id == chat_id && run.item_id == item_id;
    });
}

// ======================================================================
// run_flow
// ======================================================================

std::optional<FlowChatRefusal> FlowChatRuns::requestProblem(const FlowChatRunRequest& request,
                                                            const IFlowChatSink* sink) const {
    if (m_closed_chats.contains(request.chat_id)) {
        return FlowChatRefusal{
            .code = FlowChatRefusalCode::ChatClosed,
            .message = QStringLiteral("this chat was closed, so it starts no workflow"),
        };
    }
    if (const std::optional<QString> missing = missingIds(request, sink)) {
        return FlowChatRefusal{.code = FlowChatRefusalCode::FlowNotRunnable, .message = *missing};
    }
    if (runOfCall(request.chat_id, request.call_id) != nullptr) {
        return FlowChatRefusal{
            .code = FlowChatRefusalCode::CallAlreadyOpen,
            .message = QStringLiteral("a workflow call with this id is already open"),
        };
    }
    if (itemInUse(request.chat_id, request.item_id)) {
        return FlowChatRefusal{
            .code = FlowChatRefusalCode::FlowNotRunnable,
            .message = QStringLiteral("another workflow run of this chat is shown as that item"),
        };
    }
    if (!m_harness_seams) {
        return FlowChatRefusal{
            .code = FlowChatRefusalCode::FlowNotRunnable,
            .message = QStringLiteral("workflow runs cannot be kept here, so none starts"),
        };
    }
    return std::nullopt;
}

std::expected<FlowRunnable, FlowChatRefusal> FlowChatRuns::readyFlow(const QString& flow_id) const {
    if (!m_library->item(flow_id)) {
        return refused(FlowChatRefusalCode::UnknownFlow,
                       QStringLiteral("no workflow has the id \"%1\"").arg(flow_id));
    }
    std::expected<FlowRunnable, QString> ready = m_library->runnable(flow_id);
    if (!ready) {
        return refused(
            FlowChatRefusalCode::FlowNotRunnable,
            QStringLiteral("the workflow \"%1\" cannot run: %2").arg(flow_id, ready.error()));
    }
    return std::move(*ready);
}

QList<FlowUnattendedHolder> FlowChatRuns::unattendedRunHolders() const {
    QList<FlowUnattendedHolder> holders;
    for (const auto& [run_id, run] : m_runs) {
        const bool open = run->ready.has_value() ||
                          (run->host && (run->host->isOpen() || run->host->isStarting()));
        if (run->mode == FlowRunMode::Unattended && open) {
            holders.append(FlowUnattendedHolder{
                .chat_id = run->chat_id,
                .name = QStringLiteral("the chat's run of \"%1\" (%2)").arg(run->flow_name, run_id),
            });
        }
    }
    return holders;
}

std::expected<void, FlowChatRefusal> FlowChatRuns::runFlow(const FlowChatRunRequest& request,
                                                           IFlowChatSink* sink) {
    if (const std::optional<FlowChatRefusal> problem = requestProblem(request, sink)) {
        return std::unexpected(*problem);
    }
    if (m_start_gate) {
        if (const std::optional<QString> why = m_start_gate(request.mode, request.chat_id)) {
            return refused(FlowChatRefusalCode::FlowNotRunnable, *why);
        }
    }
    std::expected<FlowRunnable, FlowChatRefusal> ready = readyFlow(request.flow_id);
    if (!ready) {
        return std::unexpected(ready.error());
    }
    const std::expected<QJsonObject, QString> inputs = flowChatInputs(ready->doc.inputs,
                                                                      request.inputs);
    if (!inputs) {
        return refused(FlowChatRefusalCode::FlowNotRunnable, inputs.error());
    }
    auto run = std::make_unique<ChatRun>();
    run->chat_id = request.chat_id;
    run->run_id = FlowRunStore::newRunId();
    run->item_id = request.item_id;
    run->flow_id = request.flow_id;
    run->flow_name = ready->doc.name;
    run->user_message = request.user_message;  // the package guard's intent: the user's words
    run->mode = request.mode;
    run->inputs = *inputs;
    run->declared_inputs = ready->doc.inputs;
    run->ready = std::move(*ready);
    run->sink = sink;
    openCall(*run, request.call_id, request.turn_id);
    const QString run_id = run->run_id;
    m_runs.insert_or_assign(run_id, std::move(run));
    // Started from the event loop: run_flow never blocks and never asks anyone anything before it
    // returns, and an Unattended start asks its up-front questions natively.
    QMetaObject::invokeMethod(this, [this, run_id] { startRun(run_id); }, Qt::QueuedConnection);
    logInfo("Workflows: chat {} starts run {} of {}",
            request.chat_id.toStdString(),
            run_id.toStdString(),
            request.flow_id.toStdString());
    return {};
}

FlowHarnessSeams FlowChatRuns::seamsFor(const ChatRun& run) const {
    FlowHarnessSeams seams = m_harness_seams(run.mode);
    seams.approvals = m_approvals;
    seams.approval_row = [this, run_id = run.run_id] {
        const ChatRun* owner = runById(run_id);
        return owner != nullptr
                   ? FlowApprovalRow{.item_id = owner->item_id, .turn_id = owner->turn_id}
                   : FlowApprovalRow{};
    };
    return seams;
}

void FlowChatRuns::startRun(const QString& run_id) {
    ChatRun* run = runById(run_id);
    if (run == nullptr || !run->ready || run->sink == nullptr) {
        return;  // a run the chat stopped before it started is forgotten from the event loop
    }
    const FlowRunnable ready = std::move(*run->ready);
    run->ready.reset();
    FlowHarnessSeams seams = seamsFor(*run);
    // Provenance only for a compiled-in built-in, as the catalog says (never the request).
    seams.provenance = flowRunProvenance(ready, FlowBuiltinManifest::shipped());
    if (!seams.saver) {
        // Unseen is never unrecorded: a run that cannot be kept does not start.
        finishCall(*run,
                   CallEnd{
                       .state = FlowChatRunState::Stopped,
                       .reason = QStringLiteral("workflow runs cannot be kept here"),
                       .open_step = std::nullopt,
                       .item_status = QString(ai::kAiItemStatusFailed),
                   });
        stopWatching(*run, QString());
        return;
    }
    run->host = std::make_unique<FlowHarnessHost>(m_tool_runner, std::move(seams));
    watchHost(*run);
    postItem(*run, QString(ai::kAiItemStatusInProgress));
    const FlowRunStart start{
        .run_id = run_id,
        .mode = run->mode,
        .driver = FlowRunDriver::Ai,
        .inputs = run->inputs,
        .user_message = run->user_message,
        .flow_rev = ready.rev,
    };
    // An Unattended start asks natively and waits for the answer: nothing forgets the run then.
    run->starting = true;
    const std::expected<void, QString> started = run->host->start(ready.doc, start);
    run->starting = false;
    if (!started) {
        finishCall(*run,
                   CallEnd{
                       .state = FlowChatRunState::Stopped,
                       .reason = started.error(),
                       .open_step = std::nullopt,
                       .item_status = QString(ai::kAiItemStatusFailed),
                   });
        stopWatching(*run, started.error());
        return;
    }
    if (!run->host->watched()) {
        // The chat stopped while the start waited on its questions: the run stops as it starts.
        run->host->cancelRun(QString(kFlowChatStopped));
    }
    scheduleReconcile(run_id);
}

void FlowChatRuns::watchHost(const ChatRun& run) {
    const QString run_id = run.run_id;
    connect(run.host.get(), &FlowHarnessHost::viewChanged, this, [this, run_id] {
        scheduleReconcile(run_id);
    });
    // An Unattended start answered after start() returned (its restore point is made off the
    // GUI thread) and refused: the call ends as a refusal at once would have.
    connect(
        run.host.get(), &FlowHarnessHost::startRefused, this, [this, run_id](const QString& why) {
            ChatRun* refused = runById(run_id);
            if (refused == nullptr) {
                return;
            }
            if (refused->call) {
                finishCall(*refused,
                           CallEnd{
                               .state = FlowChatRunState::Stopped,
                               .reason = why,
                               .open_step = std::nullopt,
                               .item_status = QString(ai::kAiItemStatusFailed),
                           });
            }
            stopWatching(*refused, why);
        });
}

void FlowChatRuns::openCall(ChatRun& run, const QString& call_id, const QString& turn_id) {
    OpenCall call;
    call.call_id = call_id;
    call.turn_id = turn_id;
    if (run.host != nullptr) {
        for (const FlowRunItem& item : run.host->currentRun().items) {
            if (closedStatus(item.status)) {
                call.closed_before.insert(item.node_id);
            }
        }
        call.notices_before = noticesOf(*run.host);
    }
    run.call = std::move(call);
    run.turn_id = turn_id;
}

// ======================================================================
// flow_step and the person's answers
// ======================================================================

std::expected<void, FlowChatRefusal> FlowChatRuns::flowStep(const FlowChatStepRequest& request) {
    if (m_closed_chats.contains(request.chat_id)) {
        return refused(FlowChatRefusalCode::ChatClosed,
                       QStringLiteral("this chat was closed, so its workflow runs stopped"));
    }
    ChatRun* run = openRun(request.chat_id, request.run_id);
    if (run == nullptr) {
        return refused(
            FlowChatRefusalCode::UnknownRun,
            QStringLiteral("this chat has no open workflow run \"%1\"").arg(request.run_id));
    }
    if (run->call || runOfCall(request.chat_id, request.call_id) != nullptr) {
        return refused(FlowChatRefusalCode::CallAlreadyOpen,
                       QStringLiteral("the workflow run is still working on a call; wait for its "
                                      "result"));
    }
    if (!run->open_step || run->open_step->node_id != request.node_id) {
        return refused(FlowChatRefusalCode::NotWaitingForAi,
                       QStringLiteral("the workflow run does not wait for an answer to step "
                                      "\"%1\"")
                           .arg(request.node_id));
    }
    if (!run->open_step->choices.contains(request.choice)) {
        return refused(FlowChatRefusalCode::AnswerNotOffered,
                       QStringLiteral("\"%1\" is not an answer this step offers; it offers: %2")
                           .arg(request.choice,
                                run->open_step->choices.join(QStringLiteral(", "))));
    }
    openCall(*run, request.call_id, request.turn_id);
    answerStep(*run, request);
    run->item_update_due = true;
    scheduleReconcile(run->run_id);
    return {};
}

void FlowChatRuns::answerStep(ChatRun& run, const FlowChatStepRequest& request) {
    if (!run.call || !run.open_step) {
        return;  // flowStep opened the call on the open step
    }
    const QString card_id = run.open_card;
    const FlowAnswer answer{.question_id = card_id, .choice = request.choice, .text = request.text};
    const std::optional<QString> problem =
        flowAnswerProblem(run.open_kind, run.open_step->choices, answer);
    run.call->answered_card = card_id;
    run.open_step.reset();
    run.open_card.clear();
    if (problem) {
        // Never given to the runner: the step stays open and the call's result says why.
        run.call->answer_error = *problem;
        return;
    }
    const std::expected<void, QString> taken =
        run.host->answerCard(card_id, request.choice, request.text);
    if (!taken) {
        run.call->answer_error = taken.error();
    }
}

std::expected<void, FlowChatRefusal> FlowChatRuns::answerQuestion(
    const QString& chat_id, const ai::AiQuestionSettledEvent& settled) {
    if (m_closed_chats.contains(chat_id)) {
        return refused(FlowChatRefusalCode::ChatClosed,
                       QStringLiteral("this chat was closed, so its workflow runs stopped"));
    }
    ChatRun* run = runOfQuestion(chat_id, settled.user_input_id);
    if (run == nullptr || !run->question) {
        return refused(FlowChatRefusalCode::UnknownQuestion,
                       QStringLiteral("no workflow run of this chat has the question \"%1\" open")
                           .arg(settled.user_input_id));
    }
    const OpenQuestion question = *run->question;
    run->question.reset();  // the person settled it
    for (const ai::AiQuestionAnswer& answer : settled.answers) {
        if (question.card_ids.contains(answer.question_id)) {
            answerInput(*run, answer.question_id, answerValue(answer));
        }
    }
    if (settled.answers.isEmpty()) {
        // Nothing given: the run cannot go on without its inputs. It stops as a watched run
        // stops (the call is open, so an always-run step may still ask as usual).
        const QString clarification = settled.clarification.value_or(QString()).trimmed();
        run->host->cancelRun(
            clarification.isEmpty()
                ? QString(kFlowChatInputsNotGiven)
                : QStringLiteral("%1: %2").arg(QString(kFlowChatInputsNotGiven), clarification));
    }
    scheduleReconcile(run->run_id);
    return {};
}

void FlowChatRuns::answerInput(ChatRun& run, const QString& card_id, const QString& value) {
    const QList<FlowRunCard>& cards = run.host->cards();
    const auto card = std::ranges::find_if(cards, [&card_id](const FlowRunCard& open) {
        return open.id == card_id;
    });
    if (card == cards.cend()) {
        return;  // closed meanwhile (the run stopped)
    }
    // An input's question names the input by its id (FlowRunner::askInputs).
    const QString input_id = card->text;
    const auto input = std::ranges::find_if(run.declared_inputs, [&input_id](const FlowInput& one) {
        return one.id == input_id;
    });
    if (input == run.declared_inputs.cend()) {
        run.input_errors.insert(card_id, QStringLiteral("the workflow has no such input"));
        return;
    }
    // Checked here with the runner's own rule, so the runner never refuses a value given to it.
    if (const std::optional<QString> problem = flowInputValueProblem(*input, value)) {
        run.input_errors.insert(card_id, *problem);
        return;
    }
    const std::expected<void, QString> taken = run.host->answerCard(card_id, QString(), value);
    if (!taken) {
        run.input_errors.insert(card_id, taken.error());
        return;
    }
    run.input_errors.remove(card_id);
    run.answered_inputs.insert(card_id);
}

// ======================================================================
// The chat stops watching
// ======================================================================

void FlowChatRuns::callAbandoned(const QString& chat_id,
                                 const QString& call_id,
                                 const QString& reason) {
    ChatRun* run = runOfCall(chat_id, call_id);
    if (run == nullptr) {
        logWarning("Workflows: chat {} abandoned call {}, which none of its runs has open",
                   chat_id.toStdString(),
                   call_id.toStdString());
        return;
    }
    // The harness settled the call itself: no callFinished follows, and the chat closes the item.
    run->call.reset();
    withdrawQuestion(*run);
    stopWatching(*run, reason);
}

void FlowChatRuns::cancelChat(const QString& chat_id, const QString& reason) {
    m_closed_chats.insert(chat_id);
    const QString why = orStopped(reason);
    for (const QString& run_id : watchedRunsOf(chat_id)) {
        ChatRun* run = runById(run_id);
        if (run == nullptr || run->sink == nullptr) {
            continue;
        }
        if (run->host != nullptr && run->host->watched()) {
            run->host->stopUnwatched(why);  // first, so the call's result shows the stop
        }
        if (run->call) {
            finishCall(*run,
                       CallEnd{
                           .state = FlowChatRunState::Stopped,
                           .reason = why,
                           .open_step = std::nullopt,
                           .item_status = QString(ai::kAiItemStatusCancelled),
                       });
        } else if (run->item_started) {
            withdrawQuestion(*run);
            postItem(*run, QString(ai::kAiItemStatusCancelled), why);
        }
        stopWatching(*run, why);
    }
}

void FlowChatRuns::stopWatching(ChatRun& run, const QString& reason) {
    run.sink = nullptr;
    run.call.reset();
    run.question.reset();
    run.open_step.reset();
    if (run.host != nullptr && run.host->watched()) {
        run.host->stopUnwatched(orStopped(reason));
    }
    // Forgotten from the event loop once it closes (a run never started, at once).
    scheduleReconcile(run.run_id);
}

void FlowChatRuns::forget(const QString& run_id) {
    m_runs.erase(run_id);
}

// ======================================================================
// Where a run stands, from the event loop
// ======================================================================

void FlowChatRuns::scheduleReconcile(const QString& run_id) {
    ChatRun* run = runById(run_id);
    if (run == nullptr || run->reconcile_queued) {
        return;
    }
    run->reconcile_queued = true;
    QMetaObject::invokeMethod(this, [this, run_id] { reconcile(run_id); }, Qt::QueuedConnection);
}

void FlowChatRuns::reconcile(const QString& run_id) {
    ChatRun* run = runById(run_id);
    if (run == nullptr) {
        return;
    }
    run->reconcile_queued = false;
    if (run->starting) {
        return;  // startRun reconciles once the start has returned
    }
    if (run->sink == nullptr) {
        reconcileAlone(run_id);
        return;
    }
    if (run->host == nullptr) {
        return;  // its start is queued
    }
    if (run->item_update_due) {
        run->item_update_due = false;
        postItem(*run, QString(ai::kAiItemStatusInProgress));
    }
    postTodos(*run);
    if (run->call && run->sink != nullptr) {
        advanceCall(*run);  // between calls only the checklist moves
    }
}

void FlowChatRuns::reconcileAlone(const QString& run_id) {
    const ChatRun* run = runById(run_id);
    // Going on alone: kept until it closes. Nothing it does reaches the chat.
    if (run != nullptr &&
        (run->host == nullptr || (!run->host->isOpen() && !run->host->isStarting()))) {
        forget(run_id);
    }
}

void FlowChatRuns::advanceCall(ChatRun& run) {
    switch (phaseOf(run)) {
    case Phase::Working:
        return;
    case Phase::NeedsInputs:
        raiseQuestion(run);
        return;
    case Phase::WaitingForAi:
        finishWaiting(run);
        return;
    case Phase::Closed:
        finishClosed(run);
        return;
    case Phase::Stalled:
        finishStalled(run);
        return;
    }
}

FlowChatRuns::Phase FlowChatRuns::phaseOf(const ChatRun& run) {
    if (run.host->isStarting()) {
        return Phase::Working;  // its Unattended questions or its restore point are under way
    }
    if (!run.host->isOpen()) {
        return Phase::Closed;
    }
    bool someone_asked = false;
    bool step_waits = false;
    for (const FlowRunCard& card : run.host->cards()) {
        const Phase phase = phaseOfCard(run, card);
        if (phase == Phase::NeedsInputs) {
            return phase;
        }
        someone_asked = someone_asked || phase == Phase::Working;
        step_waits = step_waits || phase == Phase::WaitingForAi;
    }
    if (someone_asked) {
        return Phase::Working;
    }
    if (step_waits) {
        return Phase::WaitingForAi;
    }
    return runMoves(run.host->currentRun()) ? Phase::Working : Phase::Stalled;
}

FlowChatRuns::Phase FlowChatRuns::phaseOfCard(const ChatRun& run, const FlowRunCard& card) {
    if (card.kind == FlowRunCard::Kind::Input) {
        const bool asked = run.answered_inputs.contains(card.id) ||
                           (run.question && run.question->card_ids.contains(card.id));
        return asked ? Phase::Working : Phase::NeedsInputs;
    }
    if (card.kind == FlowRunCard::Kind::Approval) {
        return Phase::Working;  // a person is asked on the approval service's card
    }
    // The AI's answer to this card is on its way (held for a disk read), unless it was not given.
    const bool answering = run.call && card.id == run.call->answered_card &&
                           run.call->answer_error.isEmpty();
    return answering ? Phase::Working : Phase::WaitingForAi;
}

const FlowRunCard* FlowChatRuns::stepCardOf(const ChatRun& run) {
    const QList<FlowRunCard>& cards = run.host->cards();
    const auto card = std::ranges::find_if(cards, [](const FlowRunCard& open) {
        return stepKindOf(open.kind).has_value();
    });
    return card != cards.cend() ? &*card : nullptr;
}

// ======================================================================
// The one finish of a call
// ======================================================================

void FlowChatRuns::finishWaiting(ChatRun& run) {
    const FlowRunCard* card = stepCardOf(run);
    if (card == nullptr) {
        return;
    }
    const FlowQuestion::Kind kind = stepKindOf(card->kind).value_or(FlowQuestion::Kind::Evidence);
    FlowChatOpenStep step;
    step.node_id = card->node_id;
    step.kind = stepKindName(kind);
    step.title = card->title;
    step.text = card->text;
    for (const ai::AiApprovalChoice& choice : card->choices) {
        step.choices.append(choice.choice_id);
    }
    run.open_kind = kind;
    run.open_card = card->id;
    run.open_step = step;
    finishCall(run,
               CallEnd{
                   .state = FlowChatRunState::WaitingForAi,
                   .reason = {},
                   .open_step = step,
                   .item_status = {},
               });
}

void FlowChatRuns::finishClosed(ChatRun& run) {
    const FlowRun& closed = run.host->currentRun();
    const bool stopped = !closed.stop_reason.isEmpty() || closed.state == FlowRunState::Abandoned;
    CallEnd end;
    end.state = stopped ? FlowChatRunState::Stopped : FlowChatRunState::Finished;
    end.reason = closed.stop_reason.isEmpty() ? closed.end_reason : closed.stop_reason;
    end.item_status = stopped ? flowStoppedItemStatus(end.reason)
                              : QString(ai::kAiItemStatusCompleted);
    finishCall(run, end);
    stopWatching(run, QString());  // closed: forgotten from the event loop
}

void FlowChatRuns::finishStalled(ChatRun& run) {
    const QStringList notices = noticesOf(*run.host);
    const QString reason = notices.isEmpty()
                               ? QString(kFlowChatRunStalled)
                               : QStringLiteral("%1: %2").arg(QString(kFlowChatRunStalled),
                                                              notices.last());
    logWarning("Workflows: run {} stopped: {}", run.run_id.toStdString(), reason.toStdString());
    finishCall(run,
               CallEnd{
                   .state = FlowChatRunState::Stopped,
                   .reason = reason,
                   .open_step = std::nullopt,
                   .item_status = QString(ai::kAiItemStatusFailed),
               });
    stopWatching(run, reason);
}

void FlowChatRuns::finishCall(ChatRun& run, const CallEnd& end) {
    if (!run.call || run.sink == nullptr) {
        return;
    }
    const QString call_id = run.call->call_id;
    // A card the run raised under this call closes before the call does, and a run that closed
    // completes its item first.
    withdrawQuestion(run);
    if (end.state != FlowChatRunState::WaitingForAi && run.item_started) {
        postItem(run, end.item_status, end.reason);
    }
    if (!run.call || run.call->call_id != call_id || run.sink == nullptr) {
        return;  // the chat stopped the run meanwhile, and that finished the call
    }
    const FlowChatCallResult result{
        .chat_id = run.chat_id,
        .call_id = call_id,
        .run_id = run.run_id,
        .state = end.state,
        .open_step = end.open_step,
        .output = callOutput(run, *run.call, end),
        .reason = end.reason,
    };
    IFlowChatSink* sink = run.sink;
    run.call.reset();  // before the sink hears of it: exactly once, whatever it does next
    sink->callFinished(result);
}

QJsonObject FlowChatRuns::callOutput(const ChatRun& run, const OpenCall& call, const CallEnd& end) {
    QJsonObject output{
        {QStringLiteral("run_id"), run.run_id},
        {QStringLiteral("workflow"), run.flow_name},
        {QStringLiteral("state"), stateName(end.state)},
    };
    if (run.host != nullptr) {
        output.insert(QStringLiteral("steps"),
                      stepsSince(run.host->currentRun(), call.closed_before));
        output.insert(QStringLiteral("notices"),
                      noticesSince(noticesOf(*run.host), call.notices_before));
    }
    if (end.open_step) {
        output.insert(QStringLiteral("open_step"), openStepJson(*end.open_step));
    }
    if (!call.answer_error.isEmpty()) {
        output.insert(QStringLiteral("answer_error"), forModel(call.answer_error));
    }
    if (!end.reason.isEmpty()) {
        output.insert(QStringLiteral("reason"), forModel(end.reason));
    }
    return output;
}

// ======================================================================
// What the chat is shown
// ======================================================================

void FlowChatRuns::raiseQuestion(ChatRun& run) {
    ai::AiQuestionRequestedEvent event;
    OpenQuestion question;
    for (const FlowRunCard& card : run.host->cards()) {
        if (card.kind != FlowRunCard::Kind::Input || run.answered_inputs.contains(card.id)) {
            continue;
        }
        ai::AiQuestion asked;
        asked.id = card.id;
        asked.header = run.flow_name;
        const QString why = run.input_errors.value(card.id);
        asked.question = why.isEmpty() ? card.title
                                       : QStringLiteral("%1 (%2)").arg(card.title, why);
        asked.selection.mode = QString(kSingleSelection);
        for (const ai::AiApprovalChoice& choice : card.choices) {
            asked.options.append(
                ai::AiQuestionOption{.label = choice.choice_id, .description = std::nullopt});
        }
        event.questions.append(asked);
        question.card_ids.append(card.id);
    }
    if (question.card_ids.isEmpty()) {
        return;
    }
    question.user_input_id =
        QStringLiteral("workflow-input-%1-%2").arg(run.run_id).arg(++run.questions_asked);
    event.user_input_id = question.user_input_id;
    event.item_id = run.item_id;  // the run's open workflow item
    run.question = question;
    postEvent(run, ai::AiAgentEvent{event});
}

void FlowChatRuns::withdrawQuestion(ChatRun& run) {
    if (!run.question) {
        return;
    }
    const QString user_input_id = run.question->user_input_id;
    run.question.reset();
    postEvent(run,
              ai::AiAgentEvent{ai::AiQuestionSettledEvent{
                  .user_input_id = user_input_id,
                  .outcome = QString(kWithdrawnOutcome),
                  .answers = {},
                  .clarification = std::nullopt,
              }});
}

void FlowChatRuns::postTodos(ChatRun& run) {
    QList<ai::AiTodoItem> todos;
    for (const FlowRunItem& item : run.host->currentRun().items) {
        todos.append(ai::AiTodoItem{
            .text = item.title,
            .status = todoStatus(item.status),
            .active_form = std::nullopt,
        });
    }
    if (todos == run.todos) {
        return;
    }
    run.todos = todos;
    postEvent(run, ai::AiAgentEvent{ai::AiTodoChangedEvent{.items = todos}});
}

void FlowChatRuns::postItem(ChatRun& run, const QString& status, const QString& message) {
    ai::AiTranscriptItem item;
    item.item_id = run.item_id;
    item.kind = QString(ai::kAiItemKindWorkflow);
    item.status = status;
    item.turn_id = run.turn_id;
    item.workflow_run_id = run.run_id;
    item.entry_id = run.flow_id;
    item.trigger_source = QString(kChatTrigger);
    item.fallback_text = QStringLiteral("Workflow: %1").arg(run.flow_name);
    if (status != ai::kAiItemStatusInProgress) {
        item.message = message.isEmpty() ? QStringLiteral("finished") : forModel(message);
        run.item_started = false;
        postEvent(run, ai::AiAgentEvent{ai::AiItemCompletedEvent{.item = item}});
        return;
    }
    if (run.item_started) {
        postEvent(run, ai::AiAgentEvent{ai::AiItemUpdatedEvent{.item = item}});
        return;
    }
    run.item_started = true;
    postEvent(run, ai::AiAgentEvent{ai::AiItemStartedEvent{.item = item}});
}

void FlowChatRuns::postEvent(const ChatRun& run, const ai::AiAgentEvent& event) {
    if (run.sink != nullptr) {
        run.sink->postEvent(event);
    }
}

}  // namespace sak::flow
