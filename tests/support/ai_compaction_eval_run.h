// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "ai_compaction_eval.h"

/// @file ai_compaction_eval_run.h
/// @brief One task on one arm of the paired evaluation (see ai_compaction_eval.h).

namespace sak::test::eval {

class EvalRun {
public:
    /// Runs @p task on @p arm in a fresh chat under @p deps.root and returns what it did.
    [[nodiscard]] static EvalTaskResult run(const EvalTask& task,
                                            const EvalArm& arm,
                                            const EvalRunDeps& deps);

private:
    class Rig;
};

}  // namespace sak::test::eval
