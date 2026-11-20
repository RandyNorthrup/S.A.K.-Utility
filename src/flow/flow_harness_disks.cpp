// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// FlowHarnessHost: the disk a pinned step may touch. The runner asks verifyPin() synchronously
// just before it runs the step; the disks are read off the GUI thread beforehand (deliver()), so
// the answer comes from a read made after the last step ran and nothing waits on the GUI thread.

#include "sak/app_mutating_actions.h"
#include "sak/flow/flow_harness_host.h"
#include "sak/logger.h"
#include "sak/storage_inventory_worker.h"

#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <exception>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace sak::flow {

namespace {

/// Largest whole number a JSON number carries exactly (2^53).
constexpr double kLargestExactWhole = 9'007'199'254'740'992.0;

std::optional<quint64> wholeOf(const QJsonValue& value) {
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (number < 0 || number > kLargestExactWhole || std::floor(number) != number) {
            return std::nullopt;
        }
        return static_cast<quint64>(number);
    }
    if (value.isString()) {
        bool ok = false;
        const quint64 parsed = value.toString().trimmed().toULongLong(&ok);
        if (ok) {
            return parsed;
        }
    }
    return std::nullopt;
}

std::optional<int> diskNumberOf(const QJsonValue& value) {
    const std::optional<quint64> whole = wholeOf(value);
    if (!whole || *whole > static_cast<quint64>(std::numeric_limits<int>::max())) {
        return std::nullopt;
    }
    return static_cast<int>(*whole);
}

FlowDiskRead scanThisPc() {
    try {
        // Never asks for elevation: a check of which disk is which must not raise a UAC prompt.
        PartitionInventory inventory = StorageInventoryWorker::scanCurrentSystem(false, {});
        if (inventory.scan_did_not_finish) {
            return std::unexpected(QStringLiteral("the disk scan did not finish: %1")
                                       .arg(inventory.warnings.join(QStringLiteral("; "))));
        }
        return inventory;
    } catch (const std::exception& error) {
        return std::unexpected(
            QStringLiteral("the disk scan failed: %1").arg(QString::fromUtf8(error.what())));
    }
}

}  // namespace

std::expected<void, QString> checkFlowPin(const QJsonObject& pin,
                                          const PartitionInventory& inventory) {
    const std::optional<int> number = diskNumberOf(pin.value(QStringLiteral("disk_number")));
    const std::optional<quint64> size = wholeOf(pin.value(QStringLiteral("size_bytes")));
    const QString model = pin.value(QStringLiteral("model")).toString().trimmed();
    if (!number || !size || model.isEmpty()) {
        return std::unexpected(
            QStringLiteral("the pin does not name a disk: it needs a disk number, a model and a "
                           "size in bytes"));
    }
    const int wanted = *number;
    const quint64 wanted_size = *size;
    const auto disk =
        std::ranges::find_if(inventory.disks, [wanted](const PartitionDiskInfo& candidate) {
            return std::cmp_equal(candidate.disk_number.value(), wanted);
        });
    if (disk == inventory.disks.cend()) {
        return std::unexpected(QStringLiteral("this PC has no disk %1 now").arg(wanted));
    }
    if (disk->model.trimmed() != model) {
        return std::unexpected(QStringLiteral("disk %1 is now \"%2\", not the pinned \"%3\"")
                                   .arg(QString::number(wanted), disk->model.trimmed(), model));
    }
    if (disk->size_bytes != wanted_size) {
        return std::unexpected(QStringLiteral("disk %1 now holds %2 bytes, not the pinned %3")
                                   .arg(QString::number(wanted),
                                        QString::number(disk->size_bytes),
                                        QString::number(wanted_size)));
    }
    // The flash guard's own rules, not a second copy: never the system or boot disk, one that
    // hosts the running Windows, a read-only disk, a pool member, or a scan that had warnings.
    const FlashTargetResolution target = resolveFlashTarget(inventory, wanted);
    if (!target.ok) {
        return std::unexpected(QStringLiteral("S.A.K. does not let a workflow touch disk %1: %2")
                                   .arg(QString::number(wanted), target.error.message));
    }
    return {};
}

FlowDiskReader appFlowDiskReader() {
    return [](std::function<void(FlowDiskRead)> done) {
        // The watcher lives on the caller's (the GUI) thread, so the result comes back there.
        auto* watcher = new QFutureWatcher<FlowDiskRead>();
        QObject::connect(watcher,
                         &QFutureWatcher<FlowDiskRead>::finished,
                         watcher,
                         [watcher, done = std::move(done)] {
                             done(watcher->result());
                             watcher->deleteLater();
                         });
        watcher->setFuture(QtConcurrent::run(&scanThisPc));
    };
}

// ======================================================================
// The host's side
// ======================================================================

std::expected<void, QString> FlowHarnessHost::verifyPin(const FlowActionRequest& request,
                                                        const QJsonObject& pin) {
    m_pins.insert(request.request_id, pin);
    if (!m_disks.has_value() || !disksFresh()) {
        return std::unexpected(
            QStringLiteral("the disks were not read just before this step, so S.A.K. cannot "
                           "vouch that the disk is still the pinned one"));
    }
    const FlowDiskRead& read = *m_disks;
    if (!read) {
        return std::unexpected(QStringLiteral("the disks could not be read: %1").arg(read.error()));
    }
    return checkFlowPin(pin, *read);
}

bool FlowHarnessHost::disksFresh() const {
    return m_disks.has_value() && m_disks_read_at.isValid() &&
           m_disks_read_at.elapsed() <= kFlowPinReadMaxAgeMs;
}

void FlowHarnessHost::deliver(std::function<void()> step) {
    // A run with no pinned step never reads a disk: nothing here asks for one.
    if (!m_has_pins || (m_held.isEmpty() && disksFresh())) {
        step();
        return;
    }
    if (m_held.size() >= kFlowMaxHeldDeliveries) {
        logError("Workflow run {}: more than {} answers wait for the disk read",
                 m_run_id.toStdString(),
                 std::to_string(kFlowMaxHeldDeliveries));
        addNotice(
            QStringLiteral("Too many answers are waiting for S.A.K. to read the disks; this "
                           "one was not taken. Cancel the run if it does not move on."));
        return;
    }
    m_held.append(std::move(step));
    readDisks();
}

void FlowHarnessHost::readDisks() {
    if (m_reading) {
        return;
    }
    if (!m_seams.read_disks) {
        onDisksRead(std::unexpected(QStringLiteral("S.A.K. cannot read the disks here")));
        return;
    }
    m_reading = true;
    const std::weak_ptr<bool> alive = m_alive;
    m_seams.read_disks([this, alive](FlowDiskRead read) {
        if (alive.expired()) {
            return;  // the run was closed while the disks were read
        }
        onDisksRead(std::move(read));
    });
}

void FlowHarnessHost::onDisksRead(FlowDiskRead read) {
    m_reading = false;
    m_disks = std::move(read);
    m_disks_read_at.start();
    // In order; a step that ran (and so made this read stale) sends the rest to a new read.
    while (!m_held.isEmpty()) {
        if (!disksFresh()) {
            readDisks();
            return;
        }
        const std::function<void()> step = m_held.takeFirst();
        step();
    }
    closeRunIfDone();
}

}  // namespace sak::flow
