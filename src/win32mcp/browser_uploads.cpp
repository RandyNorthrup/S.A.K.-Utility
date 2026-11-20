// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/win32mcp/browser_uploads.h"

#include "sak/no_follow_fs.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QMimeType>

#include <algorithm>

namespace sak::win32mcp::browser {
namespace {

// The separator an operator writes between roots: what the platform already
// uses for lists of paths, so the variable reads like PATH does.
constexpr QChar rootsSeparator() {
    return QLatin1Char(';');
}

// Inside @p root, or the root itself, as both really are: each is resolved through a handle with
// every link followed (no_follow::pathWithinRoot). QFileInfo::canonicalFilePath, used here before,
// does not resolve a directory junction in Qt 6, so a junction under a root that led out of it
// passed. The comparison stops at a separator, so "C:/work-secrets" is not inside "C:/work", and a
// root that does not exist admits nothing.
bool insideRoot(const QString& canonical_path, const QString& root) {
    return sak::no_follow::pathWithinRoot(canonical_path, root);
}

}  // namespace

bool uploadPathAllowed(const QString& canonical_path, const QString& roots) {
    const QString trimmed = roots.trimmed();
    if (trimmed.isEmpty()) {
        return true;  // no restriction configured
    }
    const QStringList entries = trimmed.split(rootsSeparator(), Qt::SkipEmptyParts);
    return std::ranges::any_of(entries, [&canonical_path](const QString& entry) {
        const QString root = entry.trimmed();
        return !root.isEmpty() && insideRoot(canonical_path, root);
    });
}

QString uploadMimeForName(const QString& name) {
    static const QMimeDatabase kDatabase;
    const QMimeType type = kDatabase.mimeTypeForFile(name, QMimeDatabase::MatchExtension);
    if (!type.isValid() || type.isDefault()) {
        return {};
    }
    return type.name();
}

namespace {

// What one call's files are checked against: the folders they may come from,
// the cap on one file and what to say about it, and the tool its refusals name.
struct UploadLimits {
    QString roots;
    qint64 max_bytes{0};
    QString over_cap;
    QString tool;
};

// Check one of a call's paths without reading it. Returns why it may not be
// sent, or empty with @p source filled.
QString checkUploadSource(const QString& raw, const UploadLimits& limits, UploadSource* source) {
    const QString path = raw.trimmed();
    const QFileInfo info(path);
    // Absolute only: a relative path would resolve against whatever directory
    // this server happens to run in, which the caller cannot see and did not
    // choose.
    if (!info.isAbsolute()) {
        return QStringLiteral("%1 needs an absolute path: %2").arg(limits.tool, path);
    }
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty() || !info.exists() || !info.isFile()) {
        return QStringLiteral("No such file: %1").arg(path);
    }
    if (!uploadPathAllowed(canonical, limits.roots)) {
        return QStringLiteral("That file is outside the folders uploads may come from: %1")
            .arg(canonical);
    }
    QFile file(canonical);
    if (!file.open(QIODevice::ReadOnly)) {
        return QStringLiteral("Cannot read %1: %2").arg(canonical, file.errorString());
    }
    const qint64 size = file.size();
    if (size > limits.max_bytes) {
        return QStringLiteral("%1 is %2 bytes; %3 carries at most %4.%5")
            .arg(canonical)
            .arg(size)
            .arg(limits.tool)
            .arg(limits.max_bytes)
            .arg(limits.over_cap.isEmpty() ? QString() : QStringLiteral(" ") + limits.over_cap);
    }
    *source = {
        .path = canonical,
        .name = info.fileName(),
        .mime = uploadMimeForName(info.fileName()),
        .size = size,
    };
    return {};
}

}  // namespace

UploadPlan planUploadFiles(const QStringList& paths,
                           const QString& roots,
                           qint64 max_bytes,
                           const QString& over_cap,
                           const QString& tool) {
    UploadPlan plan;
    if (paths.isEmpty()) {
        plan.error = QStringLiteral("%1 needs at least one path.").arg(tool);
        return plan;
    }
    if (paths.size() > kMaxUploadFiles) {
        plan.error = QStringLiteral("%1 takes at most %2 files.").arg(tool).arg(kMaxUploadFiles);
        return plan;
    }
    const UploadLimits limits{
        .roots = roots,
        .max_bytes = max_bytes,
        .over_cap = over_cap,
        .tool = tool,
    };
    for (const QString& raw : paths) {
        UploadSource source;
        const QString error = checkUploadSource(raw, limits, &source);
        if (!error.isEmpty()) {
            plan.error = error;
            return plan;
        }
        plan.files.append(source);
    }
    plan.ok = true;
    return plan;
}

UploadPieceReader::UploadPieceReader(const UploadSource& source)
    : m_file(source.path)
    , m_name(source.name)
    , m_size(source.size)
    , m_total(static_cast<int>(
          std::max<qint64>(1, (source.size + kUploadPieceBytes - 1) / kUploadPieceBytes))) {}

bool UploadPieceReader::next(QString* base64, QString* error) {
    if (m_sent >= m_total) {
        *error = QStringLiteral("%1 has no more pieces.").arg(m_name);
        return false;
    }
    if (!m_file.isOpen() && !m_file.open(QIODevice::ReadOnly)) {
        *error = QStringLiteral("Cannot read %1: %2").arg(m_name, m_file.errorString());
        return false;
    }
    const qint64 want = std::min(kUploadPieceBytes, m_size - m_read);
    const QByteArray piece = m_file.read(want);
    // The last piece must end the file exactly: a short read, or bytes past the
    // size that was checked, mean this is no longer the file that was checked.
    const bool last = m_sent + 1 == m_total;
    if (piece.size() != want || (last && !m_file.atEnd())) {
        *error = QStringLiteral(
                     "%1 changed while it was being sent; nothing was "
                     "assigned.")
                     .arg(m_name);
        return false;
    }
    m_read += piece.size();
    ++m_sent;
    *base64 = QString::fromLatin1(piece.toBase64());
    return true;
}

UploadBatch readUploadFiles(const QStringList& paths,
                            const QString& roots,
                            const QString& tool,
                            qint64 max_bytes,
                            const QString& over_cap) {
    UploadBatch batch;
    const UploadPlan plan = planUploadFiles(paths, roots, max_bytes, over_cap, tool);
    if (!plan.ok) {
        batch.error = plan.error;
        return batch;
    }
    for (const UploadSource& source : plan.files) {
        QFile file(source.path);
        if (!file.open(QIODevice::ReadOnly)) {
            batch.error = QStringLiteral("Cannot read %1: %2").arg(source.path, file.errorString());
            return batch;
        }
        const QByteArray contents = file.readAll();
        if (contents.size() != source.size) {
            batch.error = QStringLiteral("Could not read all of %1.").arg(source.path);
            return batch;
        }
        const QByteArray encoded = contents.toBase64();
        UploadFile upload;
        upload.name = source.name;
        upload.mime = source.mime;
        upload.size = source.size;
        // An empty file still needs one (empty) piece: the extension counts the
        // pieces it was promised, and zero of them would never assemble.
        for (qsizetype offset = 0; offset < encoded.size(); offset += kUploadChunkBase64Chars) {
            upload.chunks.append(QString::fromLatin1(encoded.mid(offset, kUploadChunkBase64Chars)));
        }
        if (upload.chunks.isEmpty()) {
            upload.chunks.append(QString());
        }
        batch.files.append(upload);
    }
    batch.ok = true;
    return batch;
}

}  // namespace sak::win32mcp::browser
