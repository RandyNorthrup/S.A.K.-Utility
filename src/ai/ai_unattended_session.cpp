// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/ai_unattended_session.h"

#include "sak/elevated_pipe_protocol.h"
#include "sak/elevation_broker.h"
#include "sak/running_operations.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QJsonObject>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>
#include <QTimer>

#include <utility>

namespace sak::ai {

static_assert(kUnattendedHelperRefreshMs * 4 < kHelperTimeoutMs,
              "a held helper must be refreshed several times inside its idle timeout");

namespace {

// The tool errors the model gets, verbatim the ones the CHAT lane's permission engine sends
// (AiPermissionEngine), so the chat absorbs this class with no change in behavior.
QString catastrophicToolError() {
    return QStringLiteral("refused in Unattended; switch to Assisted to run this");
}

QString uninspectableToolError() {
    return QStringLiteral(
        "refused in Unattended: its content cannot be inspected; switch to Assisted to run this");
}

QString desktopControlToolError() {
    return QStringLiteral(
        "refused in Unattended: it drives another app or the clipboard; switch to Assisted to run "
        "this");
}

UnattendedStepDecision refusal(UnattendedRefusal kind,
                               const QString& tool_error,
                               const QString& chat_notice) {
    UnattendedStepDecision decision;
    decision.verdict = UnattendedVerdict::Refuse;
    decision.refusal = kind;
    decision.tool_error = tool_error;
    decision.chat_notice = chat_notice;
    return decision;
}

UnattendedStepDecision catastrophicRefusal(const QString& label) {
    return refusal(
        UnattendedRefusal::Catastrophic,
        catastrophicToolError(),
        QStringLiteral(
            "Unattended refused a %1 step that can erase a disk, change partitions, edit boot "
            "settings or delete backups. Switch to Assisted to run it.")
            .arg(label));
}

UnattendedStepDecision uninspectableRefusal(const QString& label) {
    return refusal(UnattendedRefusal::Uninspectable,
                   uninspectableToolError(),
                   QStringLiteral(
                       "Unattended refused a %1 step whose effect S.A.K. cannot inspect. Switch to "
                       "Assisted to run it.")
                       .arg(label));
}

UnattendedStepDecision policyDenial(const UnattendedStep& step) {
    return refusal(
        UnattendedRefusal::PolicyDenied,
        step.policy.reason,
        QStringLiteral("Tool policy blocked a %1 step: %2").arg(step.label, step.policy.reason));
}

UnattendedStepDecision ask(const UnattendedStep& step) {
    UnattendedStepDecision decision;
    decision.verdict = UnattendedVerdict::Ask;
    decision.catastrophic = step.policy.catastrophic_change;
    decision.guard_approval_reason = step.guard_approval_reason;
    return decision;
}

UnattendedStepDecision run() {
    UnattendedStepDecision decision;
    decision.verdict = UnattendedVerdict::Run;
    return decision;
}

// A Win32 MCP tool with no session: the gateway's confirm for input, clipboard, extension and
// unclassified tools and for anything that is not read-only, as Assisted asks today.
UnattendedStepDecision decideWin32WithoutSession(const UnattendedStep& step) {
    if (step.win32_requires_confirmation || !step.win32_read_only) {
        return ask(step);
    }
    return run();
}

// A command, workflow phase, tool or offline step in an Unattended session. Uninspectable first:
// an obfuscated command is also catastrophic_change (it cannot be proven otherwise), and the
// notice should name the real reason.
UnattendedStepDecision decideCommandInSession(const UnattendedStep& step) {
    if (step.policy.uninspectable) {
        return uninspectableRefusal(step.label);
    }
    if (step.policy.catastrophic_change) {
        return catastrophicRefusal(step.label);
    }
    if (!step.policy.allowed) {
        return policyDenial(step);
    }
    return run();
}

// The same step with no session: a hard policy denial denies, everything else asks. A blocked
// catastrophic step is the policy's human gate, not a denial: it asks with the catastrophic
// confirm, as authorizeCommandToolCall does.
UnattendedStepDecision decideCommandWithoutSession(const UnattendedStep& step) {
    if (!step.policy.allowed && !step.policy.catastrophic_change) {
        return policyDenial(step);
    }
    return ask(step);
}

class BrokerElevationHold final : public UnattendedElevationHold {
public:
    explicit BrokerElevationHold(ElevationBroker& broker) : m_broker(&broker) {}

    bool acquire() override {
        if (m_broker->refreshConnectedHelper()) {
            return true;
        }
        const auto result = m_broker->executeTask(
            QString::fromLatin1(kHelperKeepAliveTaskId),
            QStringLiteral("Hold administrator rights for this Unattended session"),
            QJsonObject{});
        return result.has_value() && result->success;
    }
    bool refresh() override { return m_broker->refreshConnectedHelper(); }
    void release() override { m_broker->shutdown(); }

private:
    ElevationBroker* m_broker;  // not owned; outlives the hold
};

}  // namespace

std::unique_ptr<UnattendedElevationHold> brokerElevationHold(ElevationBroker& broker) {
    return std::make_unique<BrokerElevationHold>(broker);
}

UnattendedQuestionDefault unattendedQuestionDefault(const UnattendedPrompt& prompt) {
    const UnattendedPromptChoice asked = prompt.default_choice;
    if (asked == UnattendedPromptChoice::Cancel) {
        return {};
    }
    if (asked != UnattendedPromptChoice::Accept && asked != UnattendedPromptChoice::Secondary) {
        return {
            .overruled = QStringLiteral("its default (%1) is not one of its choices")
                             .arg(static_cast<int>(asked)),
        };
    }
    if (prompt.kind == UnattendedPromptKind::RestorePoint ||
        prompt.kind == UnattendedPromptKind::RestorePointFailed) {
        return {
            .overruled = QStringLiteral(
                "a restore-point question always stops by default: any other answer is only "
                "ever a press of its button"),
        };
    }
    if (asked == UnattendedPromptChoice::Secondary && prompt.secondary_text.isEmpty()) {
        return {
            .overruled =
                QStringLiteral("its default is the second choice, and it has no second button"),
        };
    }
    return {.choice = asked, .overruled = {}};
}

std::optional<UnattendedStepDecision> unattendedWin32Refusal(const QString& tool_name,
                                                             bool input_tool,
                                                             bool requires_confirmation) {
    // Every tool the gateway would confirm in every mode (input, clipboard, an extension change,
    // an unclassified tool) is desktop control to the CHAT lane's engine: one refusal for all.
    if (!input_tool && !requires_confirmation) {
        return std::nullopt;
    }
    return refusal(UnattendedRefusal::DesktopInput,
                   desktopControlToolError(),
                   QStringLiteral(
                       "Unattended refused %1: it can drive another app or the clipboard out of "
                       "sight. Switch to Assisted to run it.")
                       .arg(tool_name));
}

UnattendedSession::UnattendedSession(UnattendedSessionSeams seams) : m_seams(std::move(seams)) {
    if (!m_seams.clock_ms) {
        const auto timer = std::make_shared<QElapsedTimer>();
        timer->start();
        m_seams.clock_ms = [timer] {
            return timer->elapsed();
        };
    }
}

UnattendedSession::~UnattendedSession() {
    cancelStart();  // a start still asking never answers a session that is gone
    end(UnattendedSessionEnd::Closed);
}

UnattendedPrompt UnattendedSession::dangerPrompt() {
    return {
        .kind = UnattendedPromptKind::Danger,
        .window_title = QStringLiteral("Turn On Unattended Full Access"),
        .heading = QStringLiteral("The assistant will change this PC without asking first."),
        .body = QStringLiteral(
            "Unattended runs every other change without asking, but it never erases "
            "disks, changes partitions, edits boot settings or deletes backups: those "
            "need Assisted. It also refuses commands it cannot inspect and desktop or "
            "clipboard input. Turn this on only for work you have reviewed."),
        .command_text = QStringLiteral("Local tool access: Unattended Full Access"),
        .accept_text = QStringLiteral("Turn On"),
        .secondary_text = {},
        .cancel_text = QStringLiteral("Cancel"),
        .default_choice = UnattendedPromptChoice::Cancel,
    };
}

UnattendedPrompt UnattendedSession::restorePointPrompt() {
    return {
        .kind = UnattendedPromptKind::RestorePoint,
        .window_title = QStringLiteral("Create Restore Point?"),
        .heading = QStringLiteral("Create a restore point before this Unattended session?"),
        .body = QStringLiteral(
            "Unattended will not ask again during this session. A restore point now "
            "gives you a way back from every change it makes."),
        .command_text = QStringLiteral("Windows restore point for this Unattended session"),
        .accept_text = QStringLiteral("Create Restore Point"),
        .secondary_text = QStringLiteral("Proceed Without"),
        .cancel_text = QStringLiteral("Cancel"),
        .default_choice = UnattendedPromptChoice::Cancel,
    };
}

UnattendedPrompt UnattendedSession::restorePointFailedPrompt(const QString& reason) {
    return {
        .kind = UnattendedPromptKind::RestorePointFailed,
        .window_title = QStringLiteral("Restore Point Failed"),
        .heading = QStringLiteral("Continue this Unattended session without a restore point?"),
        .body = QStringLiteral(
                    "The restore point was not created: %1. Unattended will not ask again "
                    "during this session.")
                    .arg(reason),
        .command_text = QStringLiteral("Windows restore point for this Unattended session"),
        .accept_text = QStringLiteral("Continue Anyway"),
        .secondary_text = {},
        .cancel_text = QStringLiteral("Stop"),
        .default_choice = UnattendedPromptChoice::Cancel,
    };
}

UnattendedPrompt UnattendedSession::dangerPrompt(const QStringList& listed) {
    UnattendedPrompt prompt = dangerPrompt();
    if (!listed.isEmpty()) {
        prompt.body += QStringLiteral(
                           "\n\nThe package changes this run makes, and the only ones "
                           "Unattended will make:\n- %1")
                           .arg(listed.join(QStringLiteral("\n- ")));
    }
    return prompt;
}

UnattendedStart UnattendedSession::begin(const QString& chat_id) {
    return begin(chat_id, {});
}

UnattendedStart UnattendedSession::begin(const QString& chat_id, const QStringList& listed) {
    std::optional<UnattendedStart> result;
    beginAsync(chat_id, listed, [&result](const UnattendedStart& start) { result = start; });
    if (result.has_value()) {
        return *result;
    }
    // An async seam is still waiting: this blocking form cannot wait for it.
    cancelStart();
    return {
        .outcome = UnattendedStartOutcome::NotConfigured,
        .notice = QStringLiteral("Unattended is not available here, so it stays off."),
    };
}

void UnattendedSession::beginAsync(const QString& chat_id,
                                   const QStringList& listed,
                                   std::function<void(const UnattendedStart&)> done) {
    if (m_start_done) {
        done({
            .outcome = UnattendedStartOutcome::NotConfigured,
            .notice = QStringLiteral("Unattended is already being turned on."),
        });
        return;
    }
    if (m_active && m_chat_id == chat_id) {
        done({
            .outcome = UnattendedStartOutcome::Started,
            .restore_point_created = false,
            .notice = {},
        });
        return;
    }
    end(UnattendedSessionEnd::NewChat);
    const bool can_ask = m_seams.ask || m_seams.prompt;
    const bool can_restore = m_seams.create_restore_point_async || m_seams.create_restore_point;
    if (!can_ask || !can_restore || !m_seams.elevation) {
        done({
            .outcome = UnattendedStartOutcome::NotConfigured,
            .notice = QStringLiteral("Unattended is not available here, so it stays off."),
        });
        return;
    }
    m_start_chat = chat_id;
    m_start_done = std::move(done);
    askPrompt(dangerPrompt(listed),
              [this](UnattendedPromptChoice choice) { onDangerAnswered(choice); });
}

void UnattendedSession::askPrompt(const UnattendedPrompt& prompt, UnattendedPromptAnswer answer) {
    const quint64 generation = ++*m_start_generation;
    const std::weak_ptr<quint64> alive = m_start_generation;
    UnattendedPromptAnswer guarded =
        [alive, generation, answer = std::move(answer)](UnattendedPromptChoice choice) {
            const std::shared_ptr<quint64> current = alive.lock();
            if (current && *current == generation) {
                answer(choice);
            }
        };
    if (m_seams.ask) {
        m_seams.ask(prompt, std::move(guarded));
        return;
    }
    guarded(m_seams.prompt(prompt));
}

void UnattendedSession::onDangerAnswered(UnattendedPromptChoice choice) {
    if (choice != UnattendedPromptChoice::Accept) {
        finishStart({.outcome = UnattendedStartOutcome::Declined, .notice = {}});
        return;
    }
    askPrompt(restorePointPrompt(),
              [this](UnattendedPromptChoice answer) { onRestorePointAnswered(answer); });
}

// The one restore-point question, the helper held (which the restore point needs anyway), then the
// restore point and, if it fails, the one continue question.
void UnattendedSession::onRestorePointAnswered(UnattendedPromptChoice choice) {
    if (choice == UnattendedPromptChoice::Cancel) {
        finishStart({.outcome = UnattendedStartOutcome::RestorePointCancelled, .notice = {}});
        return;
    }
    if (!m_seams.elevation->acquire()) {
        finishStart({
            .outcome = UnattendedStartOutcome::ElevationRefused,
            .notice = QStringLiteral(
                "Windows did not grant administrator rights for the session, so "
                "Unattended stays off."),
        });
        return;
    }
    m_start_elevated = true;
    if (choice == UnattendedPromptChoice::Secondary) {
        finishStart({
            .outcome = UnattendedStartOutcome::Started,
            .notice = QStringLiteral("Unattended is on, without a restore point."),
        });
        return;
    }
    const quint64 generation = ++*m_start_generation;
    const std::weak_ptr<quint64> alive = m_start_generation;
    UnattendedRestorePointDone created =
        [this, alive, generation](const std::expected<void, QString>& outcome) {
            const std::shared_ptr<quint64> current = alive.lock();
            if (current && *current == generation) {
                onRestorePointCreated(outcome);
            }
        };
    if (m_seams.create_restore_point_async) {
        m_seams.create_restore_point_async(std::move(created));
        return;
    }
    created(m_seams.create_restore_point());
}

void UnattendedSession::onRestorePointCreated(const std::expected<void, QString>& created) {
    if (created) {
        finishStart({
            .outcome = UnattendedStartOutcome::Started,
            .restore_point_created = true,
            .notice = QStringLiteral("Unattended is on; a restore point was created first."),
        });
        return;
    }
    const QString& reason = created.error();
    askPrompt(restorePointFailedPrompt(reason), [this, reason](UnattendedPromptChoice choice) {
        onRestorePointFailedAnswered(reason, choice);
    });
}

void UnattendedSession::onRestorePointFailedAnswered(const QString& reason,
                                                     UnattendedPromptChoice choice) {
    if (choice != UnattendedPromptChoice::Accept) {
        m_seams.elevation->release();  // acquired for the restore point; nothing holds it now
        finishStart({.outcome = UnattendedStartOutcome::RestorePointFailedStop, .notice = {}});
        return;
    }
    finishStart({
        .outcome = UnattendedStartOutcome::Started,
        .notice = QStringLiteral("Unattended is on, without a restore point: %1").arg(reason),
    });
}

void UnattendedSession::finishStart(const UnattendedStart& start) {
    const std::function<void(const UnattendedStart&)> done = std::exchange(m_start_done, {});
    m_start_elevated = false;
    const QString chat_id = std::exchange(m_start_chat, {});
    if (start.outcome == UnattendedStartOutcome::Started) {
        m_chat_id = chat_id;
        activate();
    }
    if (done) {
        done(start);
    }
}

void UnattendedSession::activate() {
    m_active = true;
    m_last_end.reset();
    m_last_refresh_ms = nowMs();
    if (m_seams.refresh_timer) {
        m_refresh_timer = std::make_unique<QTimer>();
        m_refresh_timer->setInterval(kUnattendedHelperRefreshMs);
        QObject::connect(m_refresh_timer.get(), &QTimer::timeout, m_refresh_timer.get(), [this] {
            pollElevation();
        });
        m_refresh_timer->start();
    }
}

void UnattendedSession::cancelStart() {
    if (!isStarting()) {
        return;
    }
    ++*m_start_generation;   // an answer or a restore point still on its way does nothing
    m_start_chat.clear();
    m_start_done = nullptr;  // a canceled start never answers
    if (m_seams.close_prompt) {
        m_seams.close_prompt();
    }
    if (std::exchange(m_start_elevated, false) && m_seams.elevation) {
        m_seams.elevation->release();  // acquired for the restore point; nothing holds it now
    }
}

void UnattendedSession::end(UnattendedSessionEnd reason) {
    cancelStart();
    if (!m_active) {
        return;
    }
    m_active = false;
    m_chat_id.clear();
    m_refresh_timer.reset();
    m_last_end = reason;
    if (m_seams.elevation) {
        m_seams.elevation->release();
    }
}

bool UnattendedSession::isActiveFor(const QString& chat_id) const {
    return m_active && m_chat_id == chat_id;
}

UnattendedStepDecision UnattendedSession::decide(const UnattendedStep& step) const {
    const bool in_session = isActiveFor(step.chat_id);
    if (step.path == UnattendedStepPath::Win32Tool) {
        if (!in_session) {
            return decideWin32WithoutSession(step);
        }
        const auto refused = unattendedWin32Refusal(step.label,
                                                    step.win32_input_tool,
                                                    step.win32_requires_confirmation);
        return refused ? *refused : run();
    }
    return in_session ? decideCommandInSession(step) : decideCommandWithoutSession(step);
}

void UnattendedSession::pollElevation() {
    if (!m_active || !m_seams.elevation) {
        return;
    }
    const qint64 now = nowMs();
    if (now - m_last_refresh_ms < kUnattendedHelperRefreshMs) {
        return;
    }
    m_last_refresh_ms = now;
    // A refresh that finds no helper (it died, or a task is in flight and keeping it awake) is
    // left alone: starting one here would be a UAC prompt in the middle of the run.
    static_cast<void>(m_seams.elevation->refresh());
}

qint64 UnattendedSession::nowMs() const {
    return m_seams.clock_ms();
}

// ======================================================================
// UnattendedRestorePointWorker
// ======================================================================

UnattendedRestorePointWorker::UnattendedRestorePointWorker(Maker maker, QObject* parent)
    : QObject(parent), m_maker(std::move(maker)) {}

UnattendedRestorePointWorker::~UnattendedRestorePointWorker() {
    // Joined, never left running: Checkpoint-Computer can take minutes, and a maker outliving
    // its owner would race the shutdown. Its watcher goes with this object, so done is dropped.
    if (m_future.isRunning()) {
        // SAK-ALLOW-BLOCKING: joined at teardown, on the owner's thread (the GUI thread at app
        // exit), so the restore-point maker never outlives its owner. Exit waits for a running
        // maker rather than orphaning it; the host's maker must be bounded (RestorePointManager
        // caps a restore point at 2 minutes), and this one waits for no other work.
        m_future.waitForFinished();
    }
}

std::function<void(UnattendedRestorePointDone)> UnattendedRestorePointWorker::seam() {
    return [self = QPointer<UnattendedRestorePointWorker>(this)](UnattendedRestorePointDone done) {
        if (self.isNull()) {
            done(std::unexpected(
                QStringLiteral("S.A.K. is closing, so no restore point was made.")));
            return;
        }
        self->start(std::move(done));
    };
}

bool UnattendedRestorePointWorker::isRunning() const {
    return m_future.isRunning();
}

void UnattendedRestorePointWorker::start(UnattendedRestorePointDone done) {
    if (m_future.isRunning() || !m_maker) {
        done(std::unexpected(QStringLiteral("A restore point is already being made.")));
        return;
    }
    auto* watcher = new QFutureWatcher<std::expected<void, QString>>(this);
    connect(watcher,
            &QFutureWatcher<std::expected<void, QString>>::finished,
            this,
            [watcher, done = std::move(done)] {
                const std::expected<void, QString> outcome = watcher->result();
                watcher->deleteLater();
                done(outcome);
            });
    m_future = QtConcurrent::run([maker = m_maker] { return maker(); });
    watcher->setFuture(m_future);
}

void registerRestorePointAsRunningOperation(UnattendedRestorePointWorker& worker) {
    const QPointer<UnattendedRestorePointWorker> guarded(&worker);
    const auto running = [guarded] {
        return !guarded.isNull() && guarded->isRunning();
    };
    RunningOperations::add(
        &worker,
        QCoreApplication::translate("UnattendedSession", "Making a restore point"),
        running,
        [] {},  // Checkpoint-Computer cannot be stopped: the close waits for it.
        [running] {
            return running() ? QCoreApplication::translate(
                                   "UnattendedSession",
                                   "Windows is making a restore point (up to 2 minutes). S.A.K. "
                                   "closes as soon as it is done.")
                             : QString();
        });
}

}  // namespace sak::ai
