// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// FlowsPanel: a workflow run from the canvas. The run itself is a flow::FlowHarnessHost (the
// policy path, the cards, the change log); the panel keeps what is its own: where runs are kept,
// the native dialogs (every high-stakes confirmation, and Unattended's up-front questions), the
// push of the run view to the canvas, and the run's progress in the status bar.

#include "sak/ai/ai_unattended_session.h"
#include "sak/ai_chat/ai_native_confirm_dialog.h"
#include "sak/app_paths.h"
#include "sak/elevation_broker.h"
#include "sak/flows_panel.h"
#include "sak/format_utils.h"
#include "sak/logger.h"
#include "sak/panel_chrome.h"

#include <QAbstractButton>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QStringView>
#include <QTimer>

#include <memory>
#include <string>
#include <utility>

namespace sak {

namespace {

/// The panel's run item in the status bar.
constexpr QStringView kRunStatusKey = u"run";

/// Why a run cannot save or log: the panel has no run store (it opens one before any run).
QString kNoRunStore() {
    return QStringLiteral("the workflow run store is not open");
}

/// The Unattended session's elevated helper: the program's one session broker (the helper
/// Partition Manager shares). The session starts and refreshes it, and never releases it: shutting
/// the shared broker down from a workflow would take it from every other user of it, and its
/// shutdown is H3's (coordinator ruling), so the program's own teardown is what ends it.
class SessionBrokerHold final : public ai::UnattendedElevationHold {
public:
    SessionBrokerHold()
        : m_broker(ElevationBroker::sessionBroker()), m_hold(ai::brokerElevationHold(*m_broker)) {}

    bool acquire() override { return m_hold->acquire(); }
    bool refresh() override { return m_hold->refresh(); }
    void release() override {}

private:
    std::shared_ptr<ElevationBroker> m_broker;
    std::unique_ptr<ai::UnattendedElevationHold> m_hold;
};

/// One of Unattended's up-front questions, in a native dialog with the session's own words.
/// Enter and closing the dialog cancel: only a press of the accept button turns Unattended on.
ai::UnattendedPromptChoice askUnattendedQuestion(QWidget* parent,
                                                 const ai::UnattendedPrompt& prompt) {
    QMessageBox box(parent);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(prompt.window_title);
    box.setText(prompt.heading);
    box.setInformativeText(prompt.body + QStringLiteral("\n\n") + prompt.command_text);
    const QPushButton* accept = box.addButton(prompt.accept_text, QMessageBox::AcceptRole);
    const QPushButton* secondary = prompt.secondary_text.isEmpty()
                                       ? nullptr
                                       : box.addButton(prompt.secondary_text,
                                                       QMessageBox::ActionRole);
    QPushButton* cancel = box.addButton(prompt.cancel_text, QMessageBox::RejectRole);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    const QAbstractButton* pressed = box.clickedButton();
    if (pressed == accept) {
        return ai::UnattendedPromptChoice::Accept;
    }
    if (secondary != nullptr && pressed == secondary) {
        return ai::UnattendedPromptChoice::Secondary;
    }
    return ai::UnattendedPromptChoice::Cancel;
}

std::unique_ptr<ai::UnattendedSession> appUnattendedSession(QWidget* parent) {
    ai::UnattendedSessionSeams seams;
    const QPointer<QWidget> owner(parent);
    seams.prompt = [owner](const ai::UnattendedPrompt& prompt) {
        const ai::UnattendedPromptChoice choice = askUnattendedQuestion(owner.data(), prompt);
        logInfo("Workflows: Unattended question \"{}\" answered {}",
                prompt.window_title.toStdString(),
                std::to_string(static_cast<int>(choice)));
        return choice;
    };
    seams.create_restore_point = [] -> std::expected<void, QString> {
        // FIXME(H3): the session's restore point is created through H3's AiToolRunner (the
        // diagnostics.create_restore_point action's family handler), never from a panel. Until
        // it is connected the technician is told it was not made and chooses to go on or stop.
        return std::unexpected(QString(flow::kFlowToolRunnerNotConnected));
    };
    seams.elevation = std::make_unique<SessionBrokerHold>();
    return std::make_unique<ai::UnattendedSession>(std::move(seams));
}

/// The run's progress as the status bar says it, and its tone.
struct RunStatus {
    QString text;
    QString tip;
    StatusTone tone{StatusTone::Normal};
};

/// How the run's steps stand: closed, done, failed, skipped, and refused (skipped by a refusal).
struct RunCounts {
    int closed{0};
    int done{0};
    int failed{0};
    int skipped{0};
    int refused{0};
};

/// "1 step", "3 steps": the run's checklist.
QString stepsOf(const flow::FlowRun& run) {
    return countOf(run.items.size(), QObject::tr("step"), QObject::tr("steps"));
}

RunCounts countsOf(const flow::FlowRun& run) {
    RunCounts counts;
    for (const flow::FlowRunItem& item : run.items) {
        if (!item.open()) {
            ++counts.closed;
        }
        if (item.status == flow::FlowItemStatus::Done) {
            ++counts.done;
        } else if (item.status == flow::FlowItemStatus::Failed) {
            ++counts.failed;
        } else if (item.status == flow::FlowItemStatus::Skipped) {
            ++counts.skipped;
            if (item.reason.startsWith(QLatin1String("refused"))) {
                ++counts.refused;
            }
        }
    }
    return counts;
}

RunStatus closedRunStatus(const flow::FlowRun& run, const RunCounts& counts) {
    RunStatus status;
    status.tip = run.stopping ? run.stop_reason : run.flow_name;
    if (run.state == flow::FlowRunState::Abandoned) {
        status.text = QObject::tr("Workflow run closed before it finished: %1").arg(run.end_reason);
        status.tone = StatusTone::Warning;
        return status;
    }
    status.text = QObject::tr("Workflow run finished: %1 of %2 done, %3 failed, %4 skipped")
                      .arg(counts.done)
                      .arg(stepsOf(run))
                      .arg(counts.failed)
                      .arg(counts.skipped);
    if (counts.refused > 0) {
        status.text += QObject::tr(" (%1 refused)").arg(counts.refused);
    }
    status.tone = StatusTone::Success;
    if (counts.refused > 0 || run.stopping) {
        status.tone = StatusTone::Warning;
    }
    if (counts.failed > 0) {
        status.tone = StatusTone::Error;
    }
    return status;
}

RunStatus runStatusOf(const flow::FlowRun& run, qsizetype waiting) {
    const RunCounts counts = countsOf(run);
    if (run.state != flow::FlowRunState::Open) {
        return closedRunStatus(run, counts);
    }
    RunStatus status;
    status.tip = run.flow_name;
    status.text = QObject::tr("Workflow run: %1 of %2 closed").arg(counts.closed).arg(stepsOf(run));
    if (waiting > 0) {
        status.text += QObject::tr(", waiting for you");
        status.tone = StatusTone::Warning;
    }
    if (run.stopping) {
        status.tip = run.stop_reason;
        status.tone = counts.failed > 0 ? StatusTone::Error : StatusTone::Warning;
    }
    return status;
}

}  // namespace

// ======================================================================
// The program's run environment
// ======================================================================

FlowRunEnvironment FlowRunEnvironment::appRunEnvironment() {
    FlowRunEnvironment environment;
    environment.open_store = [] -> std::expected<flow::FlowRunStore, QString> {
        const std::expected<no_follow::HeldDirectory, QString> root =
            app_paths::openDataSubdirectory(QStringLiteral("flows"));
        if (!root) {
            return std::unexpected(
                QObject::tr("Cannot open the workflow folder in the data folder: %1")
                    .arg(root.error()));
        }
        return flow::FlowRunStore::open(*root);
    };
    environment.read_disks = flow::appFlowDiskReader();
    environment.make_unattended = &appUnattendedSession;
    // FIXME(H4): the chat mount lane owns the program's one shared tool runner (with its lease
    // manager) and calls FlowsPanel::connectToolRunner from the AI panel once it does. Until then
    // none is connected: FlowHarnessHost refuses every step with kFlowToolRunnerNotConnected.
    environment.tool_runner = {};
    return environment;
}

void FlowsPanel::connectToolRunner(FlowToolRunnerSource source) {
    m_run_env->tool_runner = std::move(source);
}

std::expected<std::reference_wrapper<flow::FlowChatRuns>, QString> FlowsPanel::chatRuns(
    ai::IAiToolRunner* runner, ai::AiApprovalService& approvals) {
    if (m_chat_runs) {
        if (runner != m_chat_runner || &approvals != m_chat_approvals) {
            logError(
                "Workflows: the chat's runs were asked for again with another tool runner "
                "or approval service; the first ones are kept");
            return std::unexpected(
                tr("The chat's workflow runs are already connected to another tool runner or "
                   "approval service"));
        }
        return std::ref(*m_chat_runs);
    }
    m_chat_runner = runner;
    m_chat_approvals = &approvals;
    m_chat_runs = std::make_unique<flow::FlowChatRuns>(
        *m_library, runner, approvals, [this](flow::FlowRunMode mode) -> flow::FlowHarnessSeams {
            if (openRunStore()) {
                return {};  // no saver: FlowChatRuns starts no run it cannot keep
            }
            prepareRunDialogs(mode);
            return runSeams(mode);
        });
    m_chat_runs->setStartGate([this](flow::FlowRunMode mode) { return unattendedHeldBy(mode); });
    return std::ref(*m_chat_runs);
}

std::optional<QString> FlowsPanel::unattendedHeldBy(flow::FlowRunMode mode) const {
    if (mode != flow::FlowRunMode::Unattended) {
        return std::nullopt;
    }
    std::optional<QString> holder;
    if (m_run && m_run->isOpen() && m_run->currentRun().mode == flow::FlowRunMode::Unattended) {
        holder = tr("the Workflows tab's run of \"%1\" (%2)")
                     .arg(m_run->currentRun().flow_name, m_run->currentRun().run_id);
    } else if (m_chat_runs) {
        holder = m_chat_runs->unattendedRunHolder();
    }
    if (!holder) {
        return std::nullopt;
    }
    return tr("Run all (Unattended) is in use by %1; only one workflow run at a time can run "
              "unattended")
        .arg(*holder);
}

// ======================================================================
// The run's life
// ======================================================================

std::optional<QString> FlowsPanel::openRunStore() {
    if (m_run_store) {
        return std::nullopt;
    }
    if (!m_run_env->open_store) {
        return tr("Workflow runs cannot be kept here");
    }
    std::expected<flow::FlowRunStore, QString> store = m_run_env->open_store();
    if (!store) {
        return tr("Workflow runs cannot be kept: %1").arg(store.error());
    }
    m_run_store.emplace(std::move(*store));
    return std::nullopt;
}

flow::FlowHarnessSeams FlowsPanel::runSeams(flow::FlowRunMode mode) {
    // The store outlives every run: it is made once and never replaced.
    Q_ASSERT(m_run_store.has_value());
    const flow::FlowRunStore* store = m_run_store ? &*m_run_store : nullptr;
    flow::FlowHarnessSeams seams;
    seams.saver = [store](const flow::FlowRun& run) -> std::expected<void, QString> {
        if (store == nullptr) {
            return std::unexpected(kNoRunStore());
        }
        return store->save(run);
    };
    seams.change_log =
        [store](const QString& run_id) -> std::expected<flow::FlowChangeLog, QString> {
        if (store == nullptr) {
            return std::unexpected(kNoRunStore());
        }
        std::expected<no_follow::HeldDirectory, QString> folder = store->runFolder(run_id);
        if (!folder) {
            return std::unexpected(folder.error());
        }
        return flow::FlowChangeLog(std::move(*folder));
    };
    if (store != nullptr) {
        // A run's files go to its own folder under the run store, held as they are opened.
        seams.artifacts = [root = store->root().path()](const QString& run_id) {
            return std::make_shared<const ai::AiRunArtifactStore>(root, run_id);
        };
    }
    seams.read_disks = m_run_env->read_disks;
    seams.action_lookup = m_library->lintContext().action_lookup;
    seams.unattended = mode == flow::FlowRunMode::Unattended ? m_unattended.get() : nullptr;
    seams.presenter = m_confirm.get();
    // From the runner's owner with the runner itself: empty while none is connected, and the
    // engine then refuses every call that needs a lease.
    seams.lease_manager_available = m_run_env->tool_runner.lease_manager_available;
    return seams;
}

void FlowsPanel::prepareRunDialogs(flow::FlowRunMode mode) {
    if (!m_confirm) {
        // Every high-stakes confirmation of a run is this native dialog (D-C27).
        m_confirm = std::make_unique<ai::AiNativeConfirmDialogPresenter>(
            window(), [this](const QString& approval_id, const QString& choice_id) {
                if (m_run) {
                    m_run->decideNative(approval_id, choice_id);
                }
            });
    }
    if (mode == flow::FlowRunMode::Unattended && !m_unattended && m_run_env->make_unattended) {
        m_unattended = m_run_env->make_unattended(window());
    }
}

std::expected<void, QString> FlowsPanel::startRun(const QString& id,
                                                  flow::FlowRunMode mode,
                                                  const QJsonObject& inputs) {
    if (m_run && m_run->isOpen()) {
        return std::unexpected(tr("A workflow run is open; cancel or close it first"));
    }
    std::expected<flow::FlowRunnable, QString> runnable = m_library->runnable(id);
    if (!runnable) {
        return std::unexpected(runnable.error());
    }
    if (const std::optional<QString> held = unattendedHeldBy(mode)) {
        return std::unexpected(*held);
    }
    if (const std::optional<QString> why = openRunStore()) {
        return std::unexpected(*why);
    }
    prepareRunDialogs(mode);
    const FlowToolRunnerSource& source = m_run_env->tool_runner;
    ai::IAiToolRunner* runner = source.runner ? source.runner() : nullptr;
    flow::FlowHarnessSeams seams = runSeams(mode);
    // Provenance only for a compiled-in built-in, as the catalog says (never the document).
    seams.provenance = flow::flowRunProvenance(*runnable, flow::FlowBuiltinManifest::shipped());
    auto next = std::make_unique<flow::FlowHarnessHost>(runner, std::move(seams));
    flow::FlowRunStart start;
    start.run_id = flow::FlowRunStore::newRunId();
    start.mode = mode;
    start.driver = flow::FlowRunDriver::Technician;
    start.inputs = inputs;
    start.flow_rev = runnable->rev;
    if (const std::expected<void, QString> started = next->start(runnable->doc, start); !started) {
        // The last run, if any, stays shown.
        return std::unexpected(started.error());
    }
    m_run = std::move(next);  // the last run (closed) goes with the old pointer
    connect(m_run.get(), &flow::FlowHarnessHost::viewChanged, this, &FlowsPanel::runChanged);
    logInfo("Workflows: started run {} of {} ({})",
            start.run_id.toStdString(),
            id.toStdString(),
            mode == flow::FlowRunMode::Unattended ? std::string("Unattended")
                                                  : std::string("Assisted"));
    pushRun();
    return {};
}

std::expected<void, QString> FlowsPanel::answerRun(const QString& card,
                                                   const QString& choice,
                                                   const QString& text) {
    if (!m_run || !m_run->isOpen()) {
        return std::unexpected(tr("No workflow run is open"));
    }
    return m_run->answerCard(card, choice, text);
}

std::expected<void, QString> FlowsPanel::cancelRun() {
    if (!m_run || !m_run->isOpen()) {
        return std::unexpected(tr("No workflow run is open"));
    }
    m_run->cancelRun(tr("cancelled by the technician"));
    return {};
}

std::expected<void, QString> FlowsPanel::abandonRun(const QString& reason) {
    if (!m_run || !m_run->isOpen()) {
        return std::unexpected(tr("No workflow run is open"));
    }
    return m_run->abandonRun(reason);
}

// ======================================================================
// The run view and the status bar
// ======================================================================

void FlowsPanel::runChanged() {
    if (m_run_push_queued) {
        return;
    }
    m_run_push_queued = true;
    QTimer::singleShot(0, this, [this] {
        m_run_push_queued = false;
        pushRun();
    });
}

void FlowsPanel::pushRun() {
    if (m_run && m_bridge) {
        m_bridge->pushRunEvent(m_run->viewJson());
    }
    publishRunStatus();
}

void FlowsPanel::publishRunStatus() {
    PanelChrome* chrome = PanelChrome::of(this);
    if (!m_run) {
        chrome->setSecondary(kRunStatusKey.toString(), QString());
        return;
    }
    const RunStatus status = runStatusOf(m_run->currentRun(), m_run->cards().size());
    chrome->setSecondary(kRunStatusKey.toString(), status.text, status.tip, status.tone);
}

}  // namespace sak
