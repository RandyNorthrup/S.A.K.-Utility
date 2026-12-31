// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/approval/ai_restore_point_service.h"

#include "sak/ai/tools/ai_elevation_holds.h"
#include "sak/elevation_broker.h"
#include "sak/logger.h"

#include <QDateTime>
#include <QtConcurrent>
#include <QThread>

#include <string_view>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kNoBrokerText{
    "No elevation broker is set, so no restore point can be created"};
constexpr QLatin1StringView kAlreadyRunningText{"A restore point is already being created"};
constexpr QLatin1StringView kTimedOutReason{"The restore point script timed out"};
constexpr QLatin1StringView kCancelledReason{"The restore point script was canceled"};
constexpr QLatin1StringView kExitCodeReason{"The restore point script exited with code %1"};
constexpr QLatin1StringView kUnconfirmedReason{
    "The restore point script ended without confirming a restore point"};

/// Why @p result is not a created restore point, with what the script or the helper said.
QString failureReason(const AiRestorePointResult& result, const QJsonObject& response) {
    QString reason;
    if (result.timed_out) {
        reason = QString(kTimedOutReason);
    } else if (result.cancelled) {
        reason = QString(kCancelledReason);
    } else if (result.exit_code != kAiRestorePointSuccessExitCode) {
        reason = QString(kExitCodeReason).arg(result.exit_code);
    } else {
        reason = QString(kUnconfirmedReason);
    }
    // The helper's own error (it could not start PowerShell) when the script said nothing.
    const QString detail =
        result.output_detail.isEmpty()
            ? response.value(QStringLiteral("error_message")).toString().trimmed()
            : result.output_detail;
    return detail.isEmpty() ? reason : reason + QStringLiteral(": ") + detail;
}

/// The result of a run the helper never answered.
AiRestorePointResult requestFailure(const QString& description, const QString& error_message) {
    AiRestorePointResult result;
    result.description = description;
    result.request_failed = true;
    result.error_message = error_message;
    return result;
}

void logOutcome(const AiRestorePointResult& result) {
    if (result.created) {
        sak::logInfo("AI restore point created: {}", result.description.toStdString());
        return;
    }
    sak::logWarning("AI restore point was not created: {}", result.error_message.toStdString());
}

}  // namespace

QString aiRestorePointStartRefusalText(AiRestorePointStartRefusal refusal) {
    switch (refusal) {
    case AiRestorePointStartRefusal::NoBroker:
        return {kNoBrokerText};
    case AiRestorePointStartRefusal::AlreadyRunning:
        return {kAlreadyRunningText};
    }
    return {kNoBrokerText};
}

AiRestorePointService::AiRestorePointService(ElevationBroker* broker,
                                             std::shared_ptr<AiElevationHolds> holds,
                                             QObject* parent)
    : QObject(parent), m_broker(broker), m_holds(std::move(holds)) {}

AiRestorePointService::AiRestorePointService(Creator creator, QObject* parent)
    : QObject(parent), m_creator(std::move(creator)) {}

AiRestorePointService::~AiRestorePointService() {
    if (m_watcher == nullptr) {
        return;
    }
    // The worker calls m_broker, which the owner destroys after this service: stop its task and
    // wait for the worker to return before anything it uses goes away. Nothing is delivered.
    sak::logWarning("AI restore point service destroyed while creating one; its task is canceled");
    m_watcher->disconnect(this);
    if (m_broker != nullptr) {
        m_broker->cancelCurrentTask();
    }
    // SAK-ALLOW-BLOCKING: the worker reads m_broker and this service's state; giving up would
    // leave it running into objects the owner is destroying. The task was canceled first.
    m_watcher->waitForFinished();
}

std::expected<void, AiRestorePointStartRefusal> AiRestorePointService::start(
    const QString& reason) {
    Q_ASSERT(QThread::currentThread() == thread());
    if (m_broker == nullptr && !m_creator) {
        sak::logWarning("AI restore point start refused: no elevation broker is set");
        return std::unexpected(AiRestorePointStartRefusal::NoBroker);
    }
    if (m_watcher != nullptr) {
        sak::logWarning("AI restore point start refused: one is already being created");
        return std::unexpected(AiRestorePointStartRefusal::AlreadyRunning);
    }
    auto work = [broker = m_broker,
                 holds = m_holds,
                 creator = m_creator,
                 reason,
                 description = newDescription()] {
        return creator ? creator(reason, description)
                       : createBlocking(broker, reason, description, holds);
    };
    auto* watcher = new QFutureWatcher<AiRestorePointResult>(this);
    connect(watcher, &QFutureWatcher<AiRestorePointResult>::finished, this, [this, watcher] {
        onWorkFinished(watcher);
    });
    m_watcher = watcher;
    // QFutureWatcher reports the end through the event loop, never from setFuture() itself.
    watcher->setFuture(QtConcurrent::run(std::move(work)));
    return {};
}

void AiRestorePointService::onWorkFinished(QFutureWatcher<AiRestorePointResult>* watcher) {
    if (watcher != m_watcher) {
        return;
    }
    m_watcher = nullptr;
    const AiRestorePointResult result = watcher->result();
    watcher->deleteLater();
    Q_EMIT finished(result);
}

AiRestorePointResult AiRestorePointService::create(const QString& reason) const {
    return createBlocking(m_broker, reason, newDescription(), m_holds);
}

std::function<std::expected<void, QString>()> AiRestorePointService::unattendedSeam(
    const QString& reason) const {
    return [broker = m_broker, holds = m_holds, reason] -> std::expected<void, QString> {
        const AiRestorePointResult result = createBlocking(broker, reason, newDescription(), holds);
        if (result.created) {
            return {};
        }
        return std::unexpected(result.error_message);
    };
}

AiRestorePointResult AiRestorePointService::createBlocking(
    ElevationBroker* broker,
    const QString& reason,
    const QString& description,
    const std::shared_ptr<AiElevationHolds>& holds) {
    if (broker == nullptr) {
        const AiRestorePointResult result = requestFailure(description, QString(kNoBrokerText));
        logOutcome(result);
        return result;
    }
    // Marked for the whole task: a last release of the holds meanwhile waits for it to end.
    std::unique_ptr<AiElevationHolds::TaskScope> task;
    if (holds) {
        task = holds->beginTask();
    }
    const auto reply =
        broker->executeTask(QString(kAiRestorePointTask), reason, payload(script(description)));
    AiRestorePointResult result;
    if (reply) {
        result = parseResponse(reply->data);
        result.description = description;
    } else {
        const std::string_view error_text = to_string(reply.error());
        result = requestFailure(description,
                                QString::fromUtf8(error_text.data(),
                                                  static_cast<qsizetype>(error_text.size())));
    }
    logOutcome(result);
    return result;
}

AiRestorePointResult AiRestorePointService::parseResponse(const QJsonObject& response) {
    AiRestorePointResult result;
    const QString stdout_text = response.value(QStringLiteral("stdout")).toString();
    const QString stderr_text = response.value(QStringLiteral("stderr")).toString().trimmed();
    result.exit_code = response.value(QStringLiteral("exit_code")).toInt(kAiRestorePointNoExitCode);
    // A canceled or timed-out helper run can still carry a zero exit code and a partial
    // stdout; neither may be read as a created restore point.
    result.timed_out = response.value(QStringLiteral("timed_out")).toBool(false);
    result.cancelled = response.value(QStringLiteral("cancelled")).toBool(false);
    result.output_detail = stderr_text.isEmpty() ? stdout_text.trimmed() : stderr_text;
    const bool confirmed = stdout_text.contains(kAiRestorePointCreatedMarker);
    result.created = !result.timed_out && !result.cancelled &&
                     result.exit_code == kAiRestorePointSuccessExitCode && confirmed;
    if (!result.created) {
        result.error_message = failureReason(result, response);
    }
    return result;
}

QString AiRestorePointService::newDescription() {
    return QStringLiteral("SAK AI session %1")
        .arg(QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss")));
}

QString AiRestorePointService::script(const QString& description) {
    // $ErrorActionPreference + -ErrorAction Stop are load-bearing: without them a
    // NON-terminating Checkpoint-Computer error never reaches catch, and the success
    // marker would be printed with exit 0 for a restore point that was never created.
    // Windows skips a restore point inside its once-a-day limit with a WARNING only, so the
    // warning is captured and refused too (as RestorePointManager does): without it the marker
    // was printed with exit 0 for a restore point Windows never made.
    // The description goes into a single-quoted string, so a quote in it is doubled.
    QString quoted = description;
    quoted.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QStringLiteral(
               "$ErrorActionPreference = 'Stop'; "
               "try { Checkpoint-Computer -Description '%1' -RestorePointType MODIFY_SETTINGS "
               "-ErrorAction Stop -WarningVariable wv -WarningAction Continue; "
               "if ($wv) { Write-Error ($wv | Out-String); exit 1 }; "
               "Write-Output '%2' } "
               "catch { Write-Error $_; exit 1 }")
        .arg(quoted, kAiRestorePointCreatedMarker);
}

QJsonObject AiRestorePointService::payload(const QString& script) {
    QJsonObject payload;
    payload.insert(QStringLiteral("command"), script);
    payload.insert(QStringLiteral("timeout_seconds"), kAiRestorePointTimeoutSec);
    payload.insert(QStringLiteral("max_output_bytes"), kAiRestorePointMaxOutputBytes);
    return payload;
}

}  // namespace sak::ai
