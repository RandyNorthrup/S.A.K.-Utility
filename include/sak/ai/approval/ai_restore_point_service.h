// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "sak/layout_constants.h"

#include <QFutureWatcher>
#include <QJsonObject>
#include <QLatin1StringView>
#include <QObject>
#include <QString>

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>

/// @file ai_restore_point_service.h
/// @brief Creates the AI session's Windows restore point through the elevated helper, off the
/// GUI thread (D2: the window froze for the UAC prompt plus up to 180 s while it was created on
/// the GUI thread). The one implementation of the restore-point script, the helper payload and
/// the rules that read the helper's reply.
///
/// It never asks anything. Whether to create one is the session's question
/// (AiApprovalService::requestSessionConfirmation with AiNativeConfirmKind::RestorePoint, or
/// L4c's UnattendedSession prompt); this service runs only once the user said yes.
///
/// Two ways in, one implementation:
///   - start() runs the helper task on a worker and returns at once; finished() follows exactly
///     once per accepted start, later, from this object's thread's event loop, never inside
///     start(). The GUI thread never waits on the helper.
///   - create() and createBlocking() run it on the calling thread and return the result: for a
///     caller already on a worker, and for UnattendedSessionSeams::create_restore_point through
///     unattendedSeam(). The chat panel still calls createBlocking() on the GUI thread until
///     phase F hands its restore point to start().
///
/// When the elevation holds (AiElevationHolds) are given, the task is marked with beginTask() for
/// its whole run, so a last release of the holds meanwhile does not shut the helper down under
/// it. The holds must be on the same broker this service runs the task through.

namespace sak {
class ElevationBroker;
}

namespace sak::ai {

class AiElevationHolds;

/// The helper task the script runs as (ElevationBroker::executeTask).
inline constexpr QLatin1StringView kAiRestorePointTask{"RunPowerShell"};
/// What the script prints only after Checkpoint-Computer returned without an error.
inline constexpr QLatin1StringView kAiRestorePointCreatedMarker{"restore-point-created"};
/// The helper's time limit for the script.
inline constexpr int kAiRestorePointTimeoutSec = 180;
/// The most output the helper keeps from the script.
inline constexpr int kAiRestorePointMaxOutputBytes = 32 * sak::kBytesPerKB;
/// The only exit code a created restore point has.
inline constexpr int kAiRestorePointSuccessExitCode = 0;
/// The exit code of a reply that carried none.
inline constexpr int kAiRestorePointNoExitCode = -1;

/// How one restore-point run ended.
struct AiRestorePointResult {
    /// The helper reported the script's success marker with exit code 0, and the run was neither
    /// timed out nor canceled. Nothing else counts as a created restore point.
    bool created{false};
    /// The restore point's description (newDescription()).
    QString description;
    /// The script's exit code; kAiRestorePointNoExitCode when the reply carried none.
    int exit_code{kAiRestorePointNoExitCode};
    bool timed_out{false};
    bool cancelled{false};
    /// No reply to read: the helper could not run the task (UAC declined, no connection, another
    /// task in flight) or no broker is set. error_message says which.
    bool request_failed{false};
    /// The script's stderr, or its stdout when stderr is empty, trimmed: what the chat logs.
    QString output_detail;
    /// Why no restore point was created, in one line; empty exactly when created is true.
    QString error_message;
};

/// Why start() did not accept a run. A refused start never emits finished().
enum class AiRestorePointStartRefusal : std::uint8_t {
    NoBroker,        ///< no elevation broker is set
    AlreadyRunning,  ///< a restore point is already being created
};

/// The fixed text of each start() refusal.
[[nodiscard]] QString aiRestorePointStartRefusalText(AiRestorePointStartRefusal refusal);

class AiRestorePointService final : public QObject {
    Q_OBJECT

public:
    /// @p broker (not owned; must outlive this service): the AI and flow side's own broker, never
    /// ElevationBroker::sessionBroker(). Null: every start is refused and every create fails.
    /// @p holds: the holds on @p broker's helper, or null when nothing holds it.
    explicit AiRestorePointService(ElevationBroker* broker,
                                   std::shared_ptr<AiElevationHolds> holds = {},
                                   QObject* parent = nullptr);
    /// What start() runs on its worker in place of createBlocking: (reason, description) to the
    /// result.
    using Creator =
        std::function<AiRestorePointResult(const QString& reason, const QString& description)>;
    /// TEST SEAM: start() runs @p creator on its worker, exactly as it runs createBlocking for
    /// the broker (no broker is involved, so no helper and no real restore point).
    explicit AiRestorePointService(Creator creator, QObject* parent = nullptr);
    /// With a run in flight: cancels the broker's current task and waits for the worker, because
    /// the worker uses the broker its owner destroys next; finished() is not emitted. The wait is
    /// bounded by the broker's own cancel and time limits (a UAC prompt on screen is answered
    /// first). The owner normally waits for finished() before destroying the service.
    ~AiRestorePointService() override;
    AiRestorePointService(const AiRestorePointService&) = delete;
    AiRestorePointService& operator=(const AiRestorePointService&) = delete;
    AiRestorePointService(AiRestorePointService&&) = delete;
    AiRestorePointService& operator=(AiRestorePointService&&) = delete;

    /// Starts creating a restore point on a worker and returns at once. @p reason is shown with
    /// the UAC prompt. Accepted: finished() follows exactly once, later. Call on this object's
    /// thread.
    [[nodiscard]] std::expected<void, AiRestorePointStartRefusal> start(const QString& reason);
    /// True from an accepted start() until its finished() is emitted.
    [[nodiscard]] bool isRunning() const { return m_watcher != nullptr; }

    /// Creates a restore point on the calling thread and returns how it ended (blocks for the UAC
    /// prompt and the script, up to kAiRestorePointTimeoutSec). Never call it on the GUI thread
    /// in new code; any thread may call it.
    [[nodiscard]] AiRestorePointResult create(const QString& reason) const;
    /// UnattendedSessionSeams::create_restore_point: create() on the calling thread, its
    /// error_message the reason the technician reads. Holds the broker pointer and the holds, not
    /// this service.
    [[nodiscard]] std::function<std::expected<void, QString>()> unattendedSeam(
        const QString& reason) const;

    /// The one implementation behind start() and create(): runs the script for @p description
    /// through @p broker (null: request_failed) with @p holds' task marked while it runs.
    [[nodiscard]] static AiRestorePointResult createBlocking(
        ElevationBroker* broker,
        const QString& reason,
        const QString& description,
        const std::shared_ptr<AiElevationHolds>& holds = {});

    /// The response rules: created only with the success marker in stdout, exit code 0, and the
    /// run neither timed out nor canceled. Pure.
    [[nodiscard]] static AiRestorePointResult parseResponse(const QJsonObject& response);
    /// "SAK AI session <UTC time>".
    [[nodiscard]] static QString newDescription();
    /// The PowerShell the helper runs for @p description.
    [[nodiscard]] static QString script(const QString& description);
    /// The RunPowerShell payload for @p script, with the time and output limits above.
    [[nodiscard]] static QJsonObject payload(const QString& script);

Q_SIGNALS:
    /// One accepted start() ended: exactly once per accepted start, never inside start().
    void finished(const sak::ai::AiRestorePointResult& result);

private:
    void onWorkFinished(QFutureWatcher<AiRestorePointResult>* watcher);

    ElevationBroker* m_broker{nullptr};  // not owned; outlives the service
    std::shared_ptr<AiElevationHolds> m_holds;
    /// The test seam's creation; empty in the product.
    Creator m_creator;
    QFutureWatcher<AiRestorePointResult>* m_watcher{nullptr};
};

}  // namespace sak::ai
