// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>

/// @file ai_compaction_eval_tasks.h
/// @brief The paired evaluation's task set (docs/AI_HARNESS_PORT_PLAN.md F1, H7): the reference
/// harness's set ported in structure, as S.A.K. technician tasks on S.A.K.'s own tools.
///
/// The reference's tasks are JavaScript fixes verified by Node in a workspace with its file tools.
/// S.A.K. is a technician tool with other tools, so each task here keeps the reference's shape
/// (one planted fault, a verifier the model never sees, the accept and held-out splits, the two
/// long-output tasks whose needed record sits in the middle of an output that packs, the floors),
/// on a PC whose tool outputs are SEEDED: a call is matched by its tool and a pattern over its
/// argument JSON and answered with fixed text, the same for both arms, so the arms differ only in
/// the mechanism under test. Nothing runs on the PC. A verifier is a set of facts the final answer
/// must state (patterns), and for a fix task the call that applies the fix.
///
/// Four long-context tasks (two accept, two held-out) are added for automatic compaction: several
/// user messages, each reading one long export, so the context passes the evaluation window, and a
/// last question about facts from the FIRST export, before any compaction. Those facts are the
/// recall measure.

namespace sak::test::eval {

enum class EvalSplit : std::uint8_t {
    Accept,
    Heldout,
};

/// One seeded answer: a call to @c tool whose argument JSON matches @c pattern (case-insensitive)
/// gets @c output. The first match wins.
struct EvalSeed {
    QString tool;
    QString pattern;
    QString output;
};

/// A fact the final answer must state (a case-insensitive pattern).
struct EvalFact {
    QString name;
    QString pattern;
    /// The fact was read before the context passed the window: recall after compaction.
    bool before_compaction{false};
};

/// A call the model must have made (a fix): its tool and a pattern over its argument JSON.
struct EvalCall {
    QString tool;
    QString pattern;
};

struct EvalTask {
    QString id;
    QString title;
    EvalSplit split{EvalSplit::Accept};
    /// The user's messages, each sent when the previous turn has finished.
    QStringList messages;
    QVector<EvalSeed> seeds;
    /// What any other call gets.
    QString unmatched_output;
    QVector<EvalFact> facts;
    QVector<EvalCall> calls;
    /// An output long enough to pack is needed again after it would have packed (packing must
    /// engage on it).
    bool long_output{false};
    /// The context passes the evaluation window (automatic compaction must engage on it).
    bool long_context{false};
};

/// The task set, in order: accept tasks, held-out tasks, the long-output pair, the long-context
/// four.
[[nodiscard]] QVector<EvalTask> aiCompactionEvalTasks();

}  // namespace sak::test::eval
