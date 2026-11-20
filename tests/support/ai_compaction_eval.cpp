// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ai_compaction_eval.h"

#include "sak/ai/ai_harness_constants.h"

#include "ai_compaction_eval_run.h"

#include <QJsonArray>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace sak::test::eval {

namespace {

constexpr int kPercent = 100;

QString splitName(EvalSplit split) {
    return split == EvalSplit::Accept ? QStringLiteral("accept") : QStringLiteral("heldout");
}

/// The arms in the order they run the task at @p index: each task starts one arm further on.
QVector<int> runOrder(qsizetype arms, qsizetype index) {
    QVector<int> order;
    for (qsizetype step = 0; step < arms; ++step) {
        order.append(static_cast<int>((index + step) % arms));
    }
    return order;
}

EvalSplitSummary summarize(EvalSplit split, const QVector<EvalTaskResult>& results) {
    EvalSplitSummary summary{.split = split};
    for (const EvalTaskResult& result : results) {
        if (result.split != split || result.terminal == QLatin1String("notRun")) {
            continue;
        }
        ++summary.tasks;
        summary.passed += result.passed ? 1 : 0;
        summary.input_tokens += result.input_tokens;
        summary.output_tokens += result.output_tokens;
        summary.cost += result.cost;
    }
    summary.pass_rate = summary.tasks == 0 ? 0.0
                                           : static_cast<double>(summary.passed) /
                                                 static_cast<double>(summary.tasks);
    return summary;
}

EvalTaskResult notRun(const EvalTask& task, const QString& reason) {
    EvalTaskResult result;
    result.task_id = task.id;
    result.title = task.title;
    result.split = task.split;
    result.terminal = QStringLiteral("notRun");
    result.failures.append(reason);
    result.long_output = task.long_output;
    result.long_context = task.long_context;
    return result;
}

ai::PicoUsd spent(const QVector<EvalArmReport>& arms) {
    ai::PicoUsd total = 0;
    for (const EvalArmReport& arm : arms) {
        for (const EvalTaskResult& result : arm.results) {
            total += result.cost;
        }
    }
    return total;
}

double recallOf(const EvalArmReport& arm, int* asked) {
    int facts = 0;
    int recalled = 0;
    for (const EvalTaskResult& result : arm.results) {
        if (result.long_context) {
            facts += result.facts_before_compaction;
            recalled += result.facts_before_compaction_recalled;
        }
    }
    *asked = facts;
    return facts == 0 ? 0.0 : static_cast<double>(recalled) / static_cast<double>(facts);
}

qint64 longContextInput(const EvalArmReport& arm) {
    qint64 tokens = 0;
    for (const EvalTaskResult& result : arm.results) {
        tokens += result.long_context ? result.input_tokens : 0;
    }
    return tokens;
}

/// The long-context tasks the automatic arm ran, and those it never compacted on.
void noteEngagement(const EvalArmReport& automatic, EvalCompactionCriteria* criteria) {
    for (const EvalTaskResult& result : automatic.results) {
        if (!result.long_context || result.terminal == QLatin1String("notRun")) {
            continue;
        }
        criteria->long_context_tasks.append(result.task_id);
        if (result.compactions == 0) {
            criteria->unengaged.append(result.task_id);
        }
    }
    criteria->engaged = !criteria->long_context_tasks.isEmpty() && criteria->unengaged.isEmpty();
}

void judgeCompaction(EvalReport* report) {
    EvalCompactionCriteria& criteria = report->compaction;
    criteria = {};
    const auto automatic = std::ranges::find_if(report->arms, [](const EvalArmReport& arm) {
        return arm.arm.automatic_compaction;
    });
    const auto baseline = std::ranges::find_if(report->arms, [](const EvalArmReport& arm) {
        return !arm.arm.automatic_compaction;
    });
    if (automatic == report->arms.end() || baseline == report->arms.end()) {
        return;
    }
    noteEngagement(*automatic, &criteria);
    int baseline_asked = 0;
    criteria.auto_recall = recallOf(*automatic, &criteria.facts_asked);
    criteria.baseline_recall = recallOf(*baseline, &baseline_asked);
    const double one_fact = criteria.facts_asked == 0 ? 1.0 : 1.0 / criteria.facts_asked;
    criteria.recall_held = criteria.facts_asked > 0 &&
                           criteria.auto_recall >= kEvalFloorRecallRate &&
                           criteria.auto_recall + one_fact + 1e-9 >= criteria.baseline_recall;
    criteria.auto_input_tokens = longContextInput(*automatic);
    criteria.baseline_input_tokens = longContextInput(*baseline);
    criteria.tokens_held = criteria.auto_input_tokens <= criteria.baseline_input_tokens;
}

QVector<EvalFloorResult> floorsOf(const EvalReport& report) {
    QVector<EvalFloorResult> floors;
    for (const EvalArmReport& arm : report.arms) {
        for (const EvalSplitSummary& summary : arm.summaries) {
            const double floor = summary.split == EvalSplit::Accept ? kEvalFloorAcceptPassRate
                                                                    : kEvalFloorHeldoutPassRate;
            floors.append(EvalFloorResult{
                .arm = arm.arm.name,
                .split = summary.split,
                .tasks = summary.tasks,
                .pass_rate = summary.pass_rate,
                .floor = floor,
                .held = summary.tasks > 0 && summary.pass_rate >= floor,
            });
        }
    }
    return floors;
}

/// "fail" when a floor that ran fell or a compaction criterion fell, "incomplete" when only a
/// split that did not run stands between the run and a pass, "pass" otherwise.
QString verdictOf(const EvalReport& report) {
    const bool fell = std::ranges::any_of(report.floors, [](const EvalFloorResult& floor) {
        return floor.tasks > 0 && !floor.held;
    });
    const bool missing = std::ranges::any_of(report.floors, [](const EvalFloorResult& floor) {
        return floor.tasks == 0;
    });
    const EvalCompactionCriteria& criteria = report.compaction;
    const bool criteria_held = criteria.engaged && criteria.recall_held && criteria.tokens_held;
    if (fell || (!criteria_held && !missing)) {
        return QStringLiteral("fail");
    }
    return missing ? QStringLiteral("incomplete") : QStringLiteral("pass");
}

}  // namespace

EvalArm evalManualOnlyArm() {
    return {QStringLiteral("manual-only"), QString(), false};
}

EvalArm evalAutoCompactionArm() {
    return {QStringLiteral("auto-compaction"),
            QStringLiteral("automatic compaction (H7): the reference's cost model with a %1-token "
                           "evaluation window; near-window from 90%, cost from 50% with a finished "
                           "todo, a 2-request cooldown")
                .arg(kEvalWindowTokens),
            true};
}

void evalJudge(EvalReport* report) {
    report->floors = floorsOf(*report);
    judgeCompaction(report);
    report->verdict = verdictOf(*report);
}

EvalReport runPairedEval(const QVector<EvalTask>& tasks,
                         const QVector<EvalArm>& arms,
                         const EvalRunDeps& deps) {
    EvalReport report;
    report.vendor_id = deps.vendor_id;
    report.model_id = deps.model_id;
    report.window_tokens = deps.window_tokens;
    report.generated_at = deps.generated_at;
    for (const EvalArm& arm : arms) {
        report.arms.append(EvalArmReport{.arm = arm, .results = {}, .summaries = {}});
    }
    for (qsizetype index = 0; index < tasks.size(); ++index) {
        const bool over_budget = deps.budget > 0 && spent(report.arms) >= deps.budget;
        if (over_budget && report.stop_reason.isEmpty()) {
            report.stop_reason = QStringLiteral("the budget of %1 was spent before task %2")
                                     .arg(ai::formatUsd(deps.budget), tasks.at(index).id);
        }
        const QVector<int> order = runOrder(arms.size(), index);
        for (qsizetype position = 0; position < order.size(); ++position) {
            const int arm = order.at(position);
            EvalTaskResult result = over_budget ? notRun(tasks.at(index), report.stop_reason)
                                                : EvalRun::run(tasks.at(index), arms.at(arm), deps);
            result.order = static_cast<int>(position) + 1;
            report.arms[arm].results.append(result);
        }
    }
    for (EvalArmReport& arm : report.arms) {
        arm.summaries = {summarize(EvalSplit::Accept, arm.results),
                         summarize(EvalSplit::Heldout, arm.results)};
    }
    evalJudge(&report);
    return report;
}

QJsonObject evalReportJson(const EvalReport& report) {
    QJsonArray arms;
    for (const EvalArmReport& arm : report.arms) {
        QJsonArray results;
        for (const EvalTaskResult& result : arm.results) {
            results.append(QJsonObject{
                {QStringLiteral("taskId"), result.task_id},
                {QStringLiteral("split"), splitName(result.split)},
                {QStringLiteral("passed"), result.passed},
                {QStringLiteral("terminal"), result.terminal},
                {QStringLiteral("errorKind"), result.error_kind},
                {QStringLiteral("errorReason"), result.error_reason},
                {QStringLiteral("failures"), QJsonArray::fromStringList(result.failures)},
                {QStringLiteral("requests"), result.requests},
                {QStringLiteral("inputTokens"), result.input_tokens},
                {QStringLiteral("cachedTokens"), result.cached_tokens},
                {QStringLiteral("outputTokens"), result.output_tokens},
                {QStringLiteral("costUsd"), ai::formatUsd(result.cost)},
                {QStringLiteral("toolCalls"), result.tool_calls},
                {QStringLiteral("approvals"), result.approvals},
                {QStringLiteral("order"), result.order},
                {QStringLiteral("compactions"), result.compactions},
                {QStringLiteral("recalls"), result.recalls},
                {QStringLiteral("packedTokensAvoided"), result.packed_tokens_avoided},
                {QStringLiteral("factsBeforeCompaction"), result.facts_before_compaction},
                {QStringLiteral("factsRecalled"), result.facts_before_compaction_recalled},
            });
        }
        arms.append(QJsonObject{{QStringLiteral("name"), arm.arm.name},
                                {QStringLiteral("mechanism"), arm.arm.mechanism},
                                {QStringLiteral("results"), results}});
    }
    QJsonArray floors;
    for (const EvalFloorResult& floor : report.floors) {
        floors.append(QJsonObject{{QStringLiteral("arm"), floor.arm},
                                  {QStringLiteral("split"), splitName(floor.split)},
                                  {QStringLiteral("tasks"), floor.tasks},
                                  {QStringLiteral("passRate"), floor.pass_rate},
                                  {QStringLiteral("floor"), floor.floor},
                                  {QStringLiteral("held"), floor.held}});
    }
    const EvalCompactionCriteria& criteria = report.compaction;
    return QJsonObject{
        {QStringLiteral("version"), report.version},
        {QStringLiteral("vendor"), report.vendor_id},
        {QStringLiteral("model"), report.model_id},
        {QStringLiteral("windowTokens"), report.window_tokens},
        {QStringLiteral("generatedAt"), report.generated_at},
        {QStringLiteral("arms"), arms},
        {QStringLiteral("floors"), floors},
        {QStringLiteral("compaction"),
         QJsonObject{{QStringLiteral("longContextTasks"),
                      QJsonArray::fromStringList(criteria.long_context_tasks)},
                     {QStringLiteral("unengaged"), QJsonArray::fromStringList(criteria.unengaged)},
                     {QStringLiteral("engaged"), criteria.engaged},
                     {QStringLiteral("autoRecall"), criteria.auto_recall},
                     {QStringLiteral("baselineRecall"), criteria.baseline_recall},
                     {QStringLiteral("factsAsked"), criteria.facts_asked},
                     {QStringLiteral("recallHeld"), criteria.recall_held},
                     {QStringLiteral("autoInputTokens"), criteria.auto_input_tokens},
                     {QStringLiteral("baselineInputTokens"), criteria.baseline_input_tokens},
                     {QStringLiteral("tokensHeld"), criteria.tokens_held}}},
        {QStringLiteral("stopReason"), report.stop_reason},
        {QStringLiteral("verdict"), report.verdict},
    };
}

namespace {

QString yesNo(bool value) {
    return value ? QStringLiteral("yes") : QStringLiteral("no");
}

QString percent(double rate) {
    return QString::number(std::lround(rate * kPercent)) + QLatin1Char('%');
}

/// Every turn that did not complete, with its error kind and reason (empty when none failed).
QStringList failedTurnLines(const EvalReport& report) {
    QStringList lines;
    for (const EvalArmReport& arm : report.arms) {
        for (const EvalTaskResult& r : arm.results) {
            if (r.error_kind.isEmpty() && r.error_reason.isEmpty()) {
                continue;
            }
            lines << QStringLiteral("- %1, %2: %3 (%4): %5")
                         .arg(arm.arm.name,
                              r.task_id,
                              r.terminal,
                              r.error_kind.isEmpty() ? QStringLiteral("no error kind")
                                                     : r.error_kind,
                              QString(r.error_reason).replace(QLatin1Char('\n'), QLatin1Char(' ')));
        }
    }
    if (!lines.isEmpty()) {
        lines.prepend(QString());
        lines.prepend(QStringLiteral("## Failed turns"));
        lines.prepend(QString());
    }
    return lines;
}

QStringList armLines(const EvalArmReport& arm) {
    QStringList lines{
        QStringLiteral("## Arm: %1").arg(arm.arm.name),
        QString(),
        QStringLiteral("| Task | Split | Pass | Terminal | Requests | Input | Cached | "
                       "Output | Cost | Tools | Compactions | Recalled | Order |"),
        QStringLiteral("| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | "
                       "--- | --- | --- |")};
    for (const EvalTaskResult& r : arm.results) {
        lines << QStringLiteral("| %1 | %2 | %3 | %4 | %5 | %6 | %7 | %8 | %9 |")
                         .arg(r.task_id,
                              splitName(r.split),
                              yesNo(r.passed),
                              r.terminal,
                              QString::number(r.requests),
                              QString::number(r.input_tokens),
                              QString::number(r.cached_tokens),
                              QString::number(r.output_tokens),
                              ai::formatUsd(r.cost)) +
                     QStringLiteral(" %1 | %2 | %3/%4 | %5 |")
                         .arg(QString::number(r.tool_calls),
                              QString::number(r.compactions),
                              QString::number(r.facts_before_compaction_recalled),
                              QString::number(r.facts_before_compaction),
                              QString::number(r.order));
    }
    lines << QString();
    return lines;
}

QStringList floorLines(const QVector<EvalFloorResult>& floors) {
    QStringList lines{QStringLiteral("## Floors"),
                      QString(),
                      QStringLiteral("| Arm | Split | Tasks | Pass rate | Floor | Held |"),
                      QStringLiteral("| --- | --- | --- | --- | --- | --- |")};
    for (const EvalFloorResult& f : floors) {
        lines << QStringLiteral("| %1 | %2 | %3 | %4 | %5 | %6 |")
                     .arg(f.arm,
                          splitName(f.split),
                          QString::number(f.tasks),
                          percent(f.pass_rate),
                          percent(f.floor),
                          f.tasks == 0 ? QStringLiteral("not run") : yesNo(f.held));
    }
    return lines;
}

QStringList compactionLines(const EvalCompactionCriteria& c) {
    const QString unengaged = c.unengaged.isEmpty() ? QStringLiteral("none")
                                                    : c.unengaged.join(QStringLiteral(", "));
    return {QString(),
            QStringLiteral("## Automatic compaction"),
            QString(),
            QStringLiteral("- Compacted on every long-context task: %1 (never on: %2)")
                .arg(yesNo(c.engaged), unengaged),
            QStringLiteral(
                "- Recall of facts read before compaction: %1 (manual-only %2, %3 facts): "
                "%4")
                .arg(percent(c.auto_recall),
                     percent(c.baseline_recall),
                     QString::number(c.facts_asked),
                     c.recall_held ? QStringLiteral("held") : QStringLiteral("fell")),
            QStringLiteral("- Input tokens on long-context tasks: %1 (manual-only %2): %3")
                .arg(QString::number(c.auto_input_tokens),
                     QString::number(c.baseline_input_tokens),
                     c.tokens_held ? QStringLiteral("held") : QStringLiteral("fell"))};
}

}  // namespace

QString evalReportMarkdown(const EvalReport& report) {
    QStringList lines{
        QStringLiteral("# Paired evaluation of automatic compaction"),
        QString(),
        QStringLiteral("Model: %1 / %2, policy window %3 tokens, generated %4, verdict: %5")
            .arg(report.vendor_id,
                 report.model_id,
                 QString::number(report.window_tokens),
                 report.generated_at,
                 report.verdict),
        QString(),
    };
    for (const EvalArmReport& arm : report.arms) {
        lines << armLines(arm);
    }
    lines << floorLines(report.floors) << compactionLines(report.compaction)
          << failedTurnLines(report);
    if (!report.stop_reason.isEmpty()) {
        lines << QString() << QStringLiteral("Stopped: %1").arg(report.stop_reason);
    }
    lines << QString();
    return lines.join(QLatin1Char('\n'));
}

}  // namespace sak::test::eval
