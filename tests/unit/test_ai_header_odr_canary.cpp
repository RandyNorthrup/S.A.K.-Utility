// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// An ODR canary: one translation unit that includes the AI harness's headers together with the
// older AI headers they sit beside. Two different types of one name in one namespace (the
// transcript item's subagent result and the subagent runner's both were sak::ai::AiSubagentResult,
// which no single file included together until the tool families did) then fail to compile here
// instead of linking silently into one program as undefined behaviour. Add a header here when
// it declares types in sak::ai.

#include "sak/ai/agent/ai_agent_event.h"
#include "sak/ai/agent/ai_agent_event_json.h"
#include "sak/ai/agent/ai_chat_run_events.h"
#include "sak/ai/agent/ai_chat_run_routes.h"
#include "sak/ai/agent/ai_compaction_history.h"
#include "sak/ai/agent/ai_compaction_policy.h"
#include "sak/ai/agent/ai_context_meter.h"
#include "sak/ai/agent/ai_conversation.h"
#include "sak/ai/agent/ai_observation_pack.h"
#include "sak/ai/agent/ai_open_questions.h"
#include "sak/ai/agent/ai_question_cards.h"
#include "sak/ai/agent/ai_question_registry.h"
#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/agent/ai_session_run_items.h"
#include "sak/ai/agent/ai_session_tool_runner.h"
#include "sak/ai/agent/ai_todo_state.h"
#include "sak/ai/agent/ai_transcript_item.h"
#include "sak/ai/ai_execution_broker.h"
#include "sak/ai/ai_orchestrator.h"
#include "sak/ai/ai_subagent_runner.h"
#include "sak/ai/ai_subagent_tool_executor.h"
#include "sak/ai/ai_tool_dispatcher.h"
#include "sak/ai/ai_unattended_session.h"
#include "sak/ai/approval/ai_approval_service.h"
#include "sak/ai/approval/ai_native_confirm_presenter.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/tools/ai_tool_runner.h"

#include <QtTest/QtTest>

#include <type_traits>

class TestAiHeaderOdrCanary : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Compiling this file is the check; this names both former twins so neither include is
    // dropped as unused.
    void theFormerTwinsAreDistinctTypes() {
        QVERIFY((!std::is_same_v<sak::ai::AiSubagentItemResult, sak::ai::AiSubagentResult>));
    }
};

QTEST_GUILESS_MAIN(TestAiHeaderOdrCanary)
#include "test_ai_header_odr_canary.moc"
