// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/ai/agent/ai_model_requester.h"
#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_cost.h"
#include "sak/ai/ai_model_vendor.h"

#include "ai_compaction_eval_tasks.h"

#include <QJsonObject>
#include <QString>
#include <QVector>

#include <functional>
#include <memory>
#include <optional>

/// @file ai_compaction_eval.h
/// @brief The paired evaluation of automatic compaction (docs/AI_HARNESS_PORT_PLAN.md F1, H7):
/// the reference harness's paired runner and report, ported, with an automatic-compaction arm.
///
/// Every task runs once per arm, task by task, with the arms taking turns going first (a task's
/// first run warms the vendor's prompt cache for both). Each run gets a fresh chat in its own
/// folder and the product's own turn engine, request composer (system prompt, tools, packing),
/// scheduler, approval service and context stage; only the tools are replaced, by the task's
/// seeded outputs, and every approval card is allowed once, as a technician would. The arms differ
/// in ONE thing: whether automatic compaction runs. The policy sees an evaluation window
/// (kEvalWindowTokens), not the model's own, so the economics fire on cheap runs; the model's own
/// window is untouched.
///
/// The verdict, fixed before any live run (plan F1): pass when both arms hold both floors (0.75
/// accept, 0.75 held-out), the automatic arm compacted on every long-context task, its recall of
/// the facts read before compaction is at least 0.75 and at least the manual-only arm's minus one
/// fact, and its input tokens on the long-context tasks are no more than the manual-only arm's.
/// "incomplete" when a split did not run (a budget stop); "fail" otherwise.

namespace sak::test::eval {

/// The window the compaction policy is given in the evaluation (plan F1).
inline constexpr qint64 kEvalWindowTokens = 32'000;
/// Capability floors, fixed in advance (the reference's): an arm below either fails the run.
inline constexpr double kEvalFloorAcceptPassRate = 0.75;
inline constexpr double kEvalFloorHeldoutPassRate = 0.75;
/// The automatic arm's recall of facts read before compaction, at least.
inline constexpr double kEvalFloorRecallRate = 0.75;
/// The report's shape.
inline constexpr int kEvalReportVersion = 1;

struct EvalArm {
    QString name;
    /// What the arm changes, for the report; empty on the baseline.
    QString mechanism;
    bool automatic_compaction{false};
};

[[nodiscard]] EvalArm evalManualOnlyArm();
[[nodiscard]] EvalArm evalAutoCompactionArm();

struct EvalTaskResult {
    QString task_id;
    QString title;
    EvalSplit split{EvalSplit::Accept};
    bool passed{false};
    /// The last turn's terminal, or "timedOut" / "notRun".
    QString terminal;
    /// When the last turn did not complete: its error kind (empty when the turn had none) and its
    /// reason, with anything key-like redacted and at most kEvalReasonMaxChars characters.
    QString error_kind;
    QString error_reason;
    QStringList failures;
    int requests{0};
    qint64 input_tokens{0};
    qint64 cached_tokens{0};
    qint64 output_tokens{0};
    ai::PicoUsd cost{0};
    int tool_calls{0};
    int approvals{0};
    /// Where this arm's run fell among the arms for the task: 1 when it went first.
    int order{0};
    int compactions{0};
    int recalls{0};
    qint64 packed_tokens_avoided{0};
    bool long_output{false};
    bool long_context{false};
    int facts_before_compaction{0};
    int facts_before_compaction_recalled{0};
};

/// The longest reason a result keeps for a failed turn.
inline constexpr qsizetype kEvalReasonMaxChars = 600;

struct EvalSplitSummary {
    EvalSplit split{EvalSplit::Accept};
    int tasks{0};
    int passed{0};
    double pass_rate{0.0};
    qint64 input_tokens{0};
    qint64 output_tokens{0};
    ai::PicoUsd cost{0};
};

struct EvalArmReport {
    EvalArm arm;
    QVector<EvalTaskResult> results;
    QVector<EvalSplitSummary> summaries;
};

struct EvalFloorResult {
    QString arm;
    EvalSplit split{EvalSplit::Accept};
    int tasks{0};
    double pass_rate{0.0};
    double floor{0.0};
    bool held{false};
};

/// The automatic arm's own acceptance beside the floors.
struct EvalCompactionCriteria {
    QStringList long_context_tasks;
    /// Long-context tasks on which the automatic arm never compacted.
    QStringList unengaged;
    bool engaged{false};
    double auto_recall{0.0};
    double baseline_recall{0.0};
    int facts_asked{0};
    bool recall_held{false};
    qint64 auto_input_tokens{0};
    qint64 baseline_input_tokens{0};
    bool tokens_held{false};
};

struct EvalReport {
    int version{kEvalReportVersion};
    QString vendor_id;
    QString model_id;
    qint64 window_tokens{kEvalWindowTokens};
    QString generated_at;
    QVector<EvalArmReport> arms;
    QVector<EvalFloorResult> floors;
    EvalCompactionCriteria compaction;
    QString stop_reason;
    /// "pass", "fail" or "incomplete".
    QString verdict;
};

/// What the runs need from their host: the model (the live client, or a scripted stand-in), the
/// route, the prices, a folder for the chats, a budget.
struct EvalRunDeps {
    using Ledger = std::shared_ptr<ai::ChatSpendLedger>;
    /// A fresh spend ledger for one run: each run is its own chat, at the chat's own cap, so one
    /// run's spend never counts against another's (the pair's limit is budget). Empty: none.
    std::function<Ledger()> make_ledger;
    /// A model requester for one run (each run gets its own), given that run's ledger (null when
    /// make_ledger is empty).
    std::function<std::unique_ptr<ai::AiModelRequester>(const Ledger& ledger)> make_requester;
    std::function<const ai::ModelVendorPreset*(const QString& vendor_id)> vendor_for;
    QString vendor_id;
    QString model_id;
    QString effort;
    std::optional<ai::ModelPriceCard> price;
    /// The folder each run's chat is made in (one subfolder per run, removed after it).
    QString root;
    qint64 window_tokens{kEvalWindowTokens};
    int turn_timeout_ms{0};
    /// The run stops before a task whose arms would start past this spend (0: no limit).
    ai::PicoUsd budget{0};
    QString generated_at;
};

/// Runs @p tasks on every arm of @p arms (the first is the baseline) and builds the report.
[[nodiscard]] EvalReport runPairedEval(const QVector<EvalTask>& tasks,
                                       const QVector<EvalArm>& arms,
                                       const EvalRunDeps& deps);

/// The verdict of @p report's floors and compaction criteria (filled in place).
void evalJudge(EvalReport* report);

[[nodiscard]] QJsonObject evalReportJson(const EvalReport& report);
[[nodiscard]] QString evalReportMarkdown(const EvalReport& report);

}  // namespace sak::test::eval
