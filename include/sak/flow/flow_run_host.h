// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_run_host.h
/// @brief What the workflow runner asks of the program around it: judge an action, run it, ask
/// a person. The runner never runs anything itself and never blocks: a host starts the work and
/// reports back through FlowRunner::actionFinished and FlowRunner::answer.
///
/// The harness implements this over its approval service, unattended session and tool runner, so
/// a workflow run and a chat request share one policy path; the tests use a fake.

#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>

namespace sak::flow {

/// How a run asks before acting (owner rulings): Assisted asks before every command and never
/// offers "always"; Unattended asks nothing, and refuses a catastrophic step with a notice.
enum class FlowRunMode : std::uint8_t {
    Assisted,
    Unattended,
};

/// Who does a step that runs nothing: the technician in the Workflows tab, or the AI in a chat.
enum class FlowRunDriver : std::uint8_t {
    Technician,
    Ai,
};

/// One action, with its placeholders already substituted.
struct FlowActionRequest {
    QString request_id;
    QString run_id;
    QString flow_id;
    QString node_id;
    QString title;
    QString tool;
    QString operation;
    QJsonObject args;
    QString risk;  ///< the author's risk class
    FlowRunMode mode{FlowRunMode::Assisted};
};

/// The policy's answer for one action, decided from the real substituted command.
struct FlowVerdict {
    enum class Decision : std::uint8_t {
        Allow,
        Ask,
        Refuse,
    };
    Decision decision{Decision::Refuse};
    QString policy_class;  ///< a risk name from FlowSchema::risks()
    bool catastrophic{false};
    QString reason;
};

/// What an action produced.
struct FlowActionResult {
    bool success{false};
    int exit_code{-1};
    QString summary;        ///< the output's first lines, already redacted
    QString output_sha256;  ///< of the whole output
    QJsonObject fields;  ///< result fields a later ${result_<step>_<field>} reads (path, sha256...)
    QString error;
    bool elevated{false};
};

/// Something the runner needs a person (or, in a chat run, the AI) to answer.
struct FlowQuestion {
    enum class Kind : std::uint8_t {
        Input,     ///< a workflow input: the answer is its value
        Approval,  ///< run this action? choices "approve" / "decline"
        Evidence,  ///< a plain step or a finish: the answer is the evidence, or a skip reason
        Check,     ///< a check: "pass" with evidence, or "fail" with a reason
        Choice,    ///< a decision: one of choices
    };
    QString question_id;
    Kind kind{Kind::Evidence};
    QString node_id;
    QString title;
    QString text;
    QStringList choices;
    FlowActionRequest action;  ///< Approval only
    QString policy_class;      ///< Approval only
};

/// The answer to a FlowQuestion.
struct FlowAnswer {
    QString question_id;
    QString choice;  ///< Approval: approve|decline; Check: pass|fail; Evidence: done|skip; Choice
    QString text;    ///< the value, the evidence or the reason
};

class IFlowRunHost {
public:
    virtual ~IFlowRunHost() = default;
    IFlowRunHost() = default;
    IFlowRunHost(const IFlowRunHost&) = delete;
    IFlowRunHost& operator=(const IFlowRunHost&) = delete;
    IFlowRunHost(IFlowRunHost&&) = delete;
    IFlowRunHost& operator=(IFlowRunHost&&) = delete;

    /// Judge @p request before it is dispatched (and again after a person approves it).
    [[nodiscard]] virtual FlowVerdict judge(const FlowActionRequest& request) = 0;
    /// Check that the disk @p pin names (disk_number, model, size_bytes, placeholders filled) is
    /// the disk the PC has under that number now, and is not the system or boot disk. Asked
    /// before every run of a pinned step; an error refuses the step.
    [[nodiscard]] virtual std::expected<void, QString> verifyPin(const FlowActionRequest& request,
                                                                 const QJsonObject& pin) = 0;
    /// Start @p request; report with FlowRunner::actionFinished. Must not block.
    virtual void run(const FlowActionRequest& request) = 0;
    /// Stop the action @p request_id if it is running (a cancel).
    virtual void cancel(const QString& request_id) = 0;
    /// Ask @p question; answer with FlowRunner::answer. Must not block.
    virtual void ask(const FlowQuestion& question) = 0;
};

}  // namespace sak::flow
