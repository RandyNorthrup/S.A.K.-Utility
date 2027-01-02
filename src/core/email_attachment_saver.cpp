// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_attachment_saver.cpp
/// @brief Shared attachment-saving utilities

#include "sak/email_attachment_saver.h"

#include "sak/app_paths.h"
#include "sak/format_utils.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"

#include <QByteArray>
#include <QHashFunctions>
#include <QRegularExpression>

#include <utility>

namespace sak {

// ============================================================================
// Attachment identity
// ============================================================================

size_t qHash(const AttachmentRef& ref, size_t seed) noexcept {
    return qHashMulti(seed, ref.message_id, ref.index);
}

// ============================================================================
// Filename sanitization
// ============================================================================

QString sanitizeAttachmentFilename(const QString& filename) {
    if (filename.isEmpty()) {
        return QStringLiteral("attachment");
    }
    QString result = filename;
    static const QRegularExpression kInvalidChars(QStringLiteral(R"([<>:"/\\|?*])"));
    result.replace(kInvalidChars, QStringLiteral("_"));
    result = result.trimmed();
    while (result.endsWith(QLatin1Char('.'))) {
        result.chop(1);
    }
    if (result.isEmpty()) {
        return QStringLiteral("attachment");
    }
    return result;
}

// ============================================================================
// Save to exact path
// ============================================================================

namespace {

/// Write @p data to @p path through a file staged under a random name in the held folder and
/// published with @p mode, so a short or failed write never leaves a truncated file reported as
/// saved, and a link at the folder is refused, never followed (an unpublished file is discarded).
AttachmentSaveResult saveAttachment(const QString& path,
                                    const QByteArray& data,
                                    no_follow::Publish mode) {
    auto staged = app_paths::stageFile(path);
    if (!staged) {
        const QString error = QStringLiteral("Failed to save attachment: %1").arg(path);
        sak::logError("Failed to save attachment: {}: {}",
                      path.toStdString(),
                      staged.error().toStdString());
        return {.success = false, .saved_path = path, .error_message = error};
    }
    const qint64 written = staged->device().write(data);
    if (written != static_cast<qint64>(data.size())) {
        const QString error = QStringLiteral("Short write saving attachment: %1").arg(path);
        sak::logError("Short write saving attachment: {}", path.toStdString());
        return {.success = false, .saved_path = path, .error_message = error};
    }
    const auto published = staged->publish(mode);
    if (!published) {
        const QString error = QStringLiteral("Failed to finalize attachment: %1").arg(path);
        sak::logError("Failed to finalize attachment: {}: {}",
                      path.toStdString(),
                      published.error().toStdString());
        return {.success = false, .saved_path = path, .error_message = error};
    }
    return {.success = true, .saved_path = path, .error_message = {}};
}

}  // namespace

AttachmentSaveResult saveAttachmentToPath(const QString& path, const QByteArray& data) {
    // The exact path the caller chose: an existing file there is replaced, as before.
    return saveAttachment(path, data, no_follow::Publish::ReplaceName);
}

// ============================================================================
// Save to directory (sanitize + dedupe)
// ============================================================================

AttachmentSaveResult saveAttachmentToDirectory(const QString& dir,
                                               const QString& filename,
                                               const QByteArray& data) {
    if (dir.isEmpty()) {
        // An empty dir would produce a root-relative "/<name>" target. Refuse rather than
        // write to a guessed location.
        return {
            .success = false,
            .saved_path = {},
            .error_message = QStringLiteral("No attachment directory specified"),
        };
    }
    if (data.isNull()) {
        // A null (absent) payload means the content was never delivered. Saving a zero-byte
        // file and reporting success would hide that failure. A genuinely empty attachment
        // arrives as a non-null zero-length QByteArray and is still saved.
        return {
            .success = false,
            .saved_path = {},
            .error_message = QStringLiteral("No attachment content to save"),
        };
    }
    const QString safe_name = sanitizeAttachmentFilename(filename);
    QString file_path = dir + QStringLiteral("/") + safe_name;

    // A name is taken when anything has it, a link included: QFile::exists follows a link, so a
    // dangling one looked free and the save then failed instead of moving on to the next name.
    if (no_follow::entryKind(file_path) != no_follow::EntryKind::Missing) {
        const int dot = static_cast<int>(safe_name.lastIndexOf(QLatin1Char('.')));
        const QString base = (dot > 0) ? safe_name.left(dot) : safe_name;
        const QString ext = (dot > 0) ? safe_name.mid(dot) : QString();
        int counter = 1;
        constexpr int kMaxDedupeAttempts = 999;
        do {
            file_path = QStringLiteral("%1/%2_%3%4").arg(dir, base, QString::number(counter), ext);
            ++counter;
        } while (no_follow::entryKind(file_path) != no_follow::EntryKind::Missing &&
                 counter <= kMaxDedupeAttempts);
    }

    // Never write onto an existing file: when every dedupe slot is taken the loop
    // above exits with a path that still exists, and saveAttachmentToPath would
    // otherwise truncate it.
    if (no_follow::entryKind(file_path) != no_follow::EntryKind::Missing) {
        const QString error = QStringLiteral("No unique attachment name available in: %1").arg(dir);
        sak::logError("No unique attachment name available in: {}", dir.toStdString());
        return {.success = false, .saved_path = file_path, .error_message = error};
    }

    // The name was chosen as free above: publish it without replacing a file made since.
    return saveAttachment(file_path, data, no_follow::Publish::NoReplace);
}

// ============================================================================
// AttachmentBatchSave
// ============================================================================

bool AttachmentBatchSave::begin(const QString& dir, const QVector<AttachmentRef>& expected) {
    // Refuse to overlap batches: two live expectation sets would interleave their
    // arrivals, and each batch would record payloads the other asked for.
    if (isActive() || dir.isEmpty() || expected.isEmpty()) {
        return false;
    }
    QSet<AttachmentRef> outstanding;
    outstanding.reserve(expected.size());
    for (const auto& ref : expected) {
        outstanding.insert(ref);
    }
    m_dir = dir;
    m_outstanding = std::move(outstanding);
    m_expected_count = static_cast<int>(m_outstanding.size());
    m_succeeded = 0;
    m_failed = 0;
    return true;
}

bool AttachmentBatchSave::expects(const AttachmentRef& ref) const {
    return isActive() && m_outstanding.contains(ref);
}

AttachmentSaveResult AttachmentBatchSave::recordOne(const AttachmentRef& ref,
                                                    const QString& filename,
                                                    const QByteArray& data) {
    // An arrival this batch did not ask for, or already recorded, is refused
    // outright. Writing it would put the wrong payload in one of the batch's
    // slots and let the batch report a full count it never actually filled.
    if (!expects(ref)) {
        return {
            .success = false,
            .saved_path = {},
            .error_message =
                QStringLiteral("Attachment %1 of message %2 is not outstanding in this batch")
                    .arg(ref.index)
                    .arg(ref.message_id),
        };
    }
    m_outstanding.remove(ref);
    auto result = saveAttachmentToDirectory(m_dir, filename, data);
    if (result.success) {
        ++m_succeeded;
    } else {
        ++m_failed;
    }
    return result;
}

bool AttachmentBatchSave::recordError(const AttachmentRef& ref) {
    // Symmetric to recordOne(): a failure may only be counted for an attachment this
    // batch is still waiting on. Anything else -- a failure for an attachment the batch
    // never asked for, or a second failure for one already resolved -- is refused, so an
    // unrelated upstream error (an inline-image fetch, a leftover from a previous batch,
    // an "operation in progress" rejection meant for a different request) can never be
    // charged against this batch or push it to a premature complete count.
    if (!expects(ref)) {
        return false;
    }
    m_outstanding.remove(ref);
    ++m_failed;
    return true;
}

bool AttachmentBatchSave::isComplete() const {
    return m_expected_count > 0 && (m_succeeded + m_failed >= m_expected_count);
}

bool AttachmentBatchSave::isActive() const {
    return !m_dir.isEmpty();
}

QString AttachmentBatchSave::summaryText() const {
    if (m_failed == 0) {
        return QStringLiteral("Saved %1 to %2")
            .arg(countOf(m_succeeded, QStringLiteral("attachment"), QStringLiteral("attachments")),
                 m_dir);
    }
    return QStringLiteral("Saved %1 of %2 (%3 failed)")
        .arg(m_succeeded)
        .arg(countOf(m_expected_count, QStringLiteral("attachment"), QStringLiteral("attachments")))
        .arg(m_failed);
}

void AttachmentBatchSave::reset() {
    m_dir.clear();
    m_outstanding.clear();
    m_expected_count = 0;
    m_succeeded = 0;
    m_failed = 0;
}

}  // namespace sak
