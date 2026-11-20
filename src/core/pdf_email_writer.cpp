// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file pdf_email_writer.cpp
/// @brief Renders emails as PDF documents using QTextDocument + QPdfWriter

#include "sak/pdf_email_writer.h"

#include "sak/app_paths.h"
#include "sak/email_html_sanitizer.h"
#include "sak/html_email_writer.h"
#include "sak/no_follow_fs.h"
#include "sak/report_style_constants.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QIODevice>
#include <QMarginsF>
#include <QPageLayout>
#include <QPageSize>
#include <QPdfWriter>
#include <QRegularExpression>
#include <QTextDocument>
#include <QUrl>
#include <QVariant>

#include <vector>

#include <windows.h>

namespace sak {

namespace {
constexpr qsizetype kPdfHtmlInitialReserveChars = 4096;
}

namespace {
constexpr int kPdfDpi = 300;
constexpr int kPdfMarginMm = 15;
constexpr int kMaxSubjectLength = 80;

/// A QTextDocument that refuses to load ANY external resource. An email body's
/// <img src="file:///C:/secret"> (or a relative/UNC/remote ref) would otherwise be resolved by
/// QTextDocument::loadResource and its bytes embedded into the rendered PDF -- a local-file
/// disclosure. Only self-contained data: URIs are allowed through; everything else returns empty,
/// so no disk or network access ever happens during rendering.
class ResourceDenyingTextDocument : public QTextDocument {
public:
    using QTextDocument::QTextDocument;

protected:
    QVariant loadResource(int type, const QUrl& name) override {
        if (name.scheme().compare(QLatin1String("data"), Qt::CaseInsensitive) == 0) {
            return QTextDocument::loadResource(type, name);
        }
        return {};  // deny file://, http(s)://, cid:, absolute/UNC paths -- no resource load
    }
};

/// Reject a subfolder_path that escapes the output directory (a ".." traversal or
/// an absolute/UNC root). Defense-in-depth: current callers sanitize, but the
/// writer must not trust raw input and quietly write outside its tree.
bool subfolderEscapes(const QString& output_dir, const QString& target_dir) {
    const QString base = QDir::cleanPath(output_dir);
    const QString resolved = QDir::cleanPath(target_dir);
    return resolved != base && !resolved.startsWith(base + QLatin1Char('/'));
}

/// Compose the target directory under @p output_dir: the export root itself, or the root plus
/// @p subfolder_path when folder preservation is on and a subfolder was given. Applies the lexical
/// subfolderEscapes guard so a ".."/absolute/UNC subfolder fails closed before any directory is
/// created. The deeper reparse-point containment check runs later, after the folder is created.
std::expected<QString, error_code> composeTargetDir(const QString& output_dir,
                                                    const QString& subfolder_path,
                                                    bool preserve_folders) {
    if (!preserve_folders || subfolder_path.isEmpty()) {
        return output_dir;
    }
    const QString target_dir = output_dir + QStringLiteral("/") + subfolder_path;
    if (subfolderEscapes(output_dir, target_dir)) {
        return std::unexpected(error_code::path_traversal_attempt);
    }
    return target_dir;
}

/// wchar_t capacity for the GetFinalPathNameByHandleW output buffer.
constexpr int kFinalPathBufferChars = 4096;
/// Length of the Win32 "\\?\" extended-length path prefix stripped from a resolved path.
constexpr int kWin32ExtendedPrefixLength = 4;

/// Fully resolve an EXISTING path through every reparse point (junction AND symlink) to its real
/// on-disk location via GetFinalPathNameByHandleW. QFileInfo::canonicalFilePath does NOT follow
/// directory junctions on Windows, so it cannot detect a junction-based escape. Returns a
/// forward-slash path with the \\?\ prefix stripped, or empty if the path cannot be opened.
QString realCanonicalPath(const QString& path) {
    HANDLE handle = CreateFileW(reinterpret_cast<const wchar_t*>(path.utf16()),
                                0,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                nullptr,
                                OPEN_EXISTING,
                                FILE_FLAG_BACKUP_SEMANTICS,  // required to open a directory handle
                                nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }
    std::vector<wchar_t> buffer(kFinalPathBufferChars);
    const DWORD written = GetFinalPathNameByHandleW(
        handle, buffer.data(), static_cast<DWORD>(buffer.size()), FILE_NAME_NORMALIZED);
    CloseHandle(handle);
    if (written == 0 || written >= buffer.size()) {
        return {};
    }
    QString result = QString::fromWCharArray(buffer.data(), static_cast<int>(written));
    if (result.startsWith(QStringLiteral("\\\\?\\"))) {
        result = result.mid(kWin32ExtendedPrefixLength);
    }
    return QDir::fromNativeSeparators(result);
}

/// Deepest existing ancestor directory of @p abs_path (which itself may not exist yet), or empty if
/// none of its ancestors exist. A junction/symlink can only redirect through an EXISTING reparse
/// point, so this is the component that must be canonicalized for a real containment check.
QString deepestExistingAncestor(const QString& abs_path) {
    QString existing = abs_path;
    while (!existing.isEmpty() && !QFileInfo::exists(existing)) {
        const QString parent = QFileInfo(existing).path();
        if (parent == existing) {
            return {};  // reached the filesystem root without finding an existing component
        }
        existing = parent;
    }
    return existing;
}

/// True iff @p target_dir's real on-disk location -- junctions/symlinks resolved -- stays inside
/// the real @p output_dir. The lexical subfolderEscapes check collapses "..", but a junction
/// pre-planted under the output dir would pass a textual prefix check while redirecting the write
/// elsewhere. Mirrors EmailProfileManager::destinationWithinRoot.
bool targetWithinRoot(const QString& output_dir, const QString& target_dir) {
    QString root_real = realCanonicalPath(output_dir);
    if (root_real.isEmpty()) {
        root_real = QDir::cleanPath(QDir(output_dir).absolutePath());
    }
    const QString abs = QDir::cleanPath(QFileInfo(target_dir).absoluteFilePath());
    const QString existing = deepestExistingAncestor(abs);
    if (existing.isEmpty()) {
        return false;
    }
    const QString existing_real = realCanonicalPath(existing);
    if (existing_real.isEmpty()) {
        return false;
    }
    QString root_slash = root_real;
    if (!root_slash.endsWith(QLatin1Char('/'))) {
        root_slash += QLatin1Char('/');
    }
    return existing_real.compare(root_real, Qt::CaseInsensitive) == 0 ||
           (existing_real + QLatin1Char('/')).startsWith(root_slash, Qt::CaseInsensitive);
}

/// Render the message HTML into an open device via QPdfWriter/QTextDocument. The writer is gone
/// when this returns, so the PDF is fully written to @p out_file.
void renderPdfDocument(QIODevice& out_file, const QString& html, const PstItemDetail& item) {
    QPdfWriter writer(&out_file);
    const QPageLayout layout(QPageSize(QPageSize::Letter),
                             QPageLayout::Portrait,
                             QMarginsF(kPdfMarginMm, kPdfMarginMm, kPdfMarginMm, kPdfMarginMm),
                             QPageLayout::Millimeter);
    writer.setPageLayout(layout);
    writer.setResolution(kPdfDpi);
    writer.setTitle(item.subject);
    writer.setCreator(QStringLiteral("S.A.K. Utility"));

    // ResourceDenyingTextDocument refuses external resource loads (no local-file disclosure).
    ResourceDenyingTextDocument doc;
    doc.setHtml(html);
    doc.setPageSize(QSizeF(writer.width(), writer.height()));
    doc.print(&writer);
}

/// A nonzero render is not proof of a valid PDF: a partial render can produce a
/// truncated/corrupt file. Verify the %PDF- magic and the trailing %%EOF marker
/// so a structurally-broken PDF is reported failed rather than counted a success.
bool pdfLooksValid(const QByteArray& pdf) {
    constexpr qsizetype kTrailerScan = 1024;
    return pdf.startsWith("%PDF-") && pdf.right(kTrailerScan).contains("%%EOF");
}

/// Render @p html as a PDF and check it is whole before anything reaches the disk, so a corrupt
/// render is never left behind. It is then written through a file staged under a random name in
/// the held folder (a link there is refused, never followed), so a locked or read-only
/// destination fails loudly instead of leaving a stale file. resolveCollisionPath() chose a name
/// that was free, but a concurrent writer could have created it since, so it is published without
/// replacing a name that exists.
std::expected<void, error_code> renderAndPublishPdf(const QString& path,
                                                    const QString& html,
                                                    const PstItemDetail& item) {
    QBuffer pdf;
    if (!pdf.open(QIODevice::WriteOnly)) {
        return std::unexpected(error_code::write_error);
    }
    renderPdfDocument(pdf, html, item);
    if (!pdfLooksValid(pdf.data())) {
        return std::unexpected(error_code::write_error);
    }
    if (!app_paths::saveFile(path, pdf.data(), no_follow::Publish::NoReplace)) {
        return std::unexpected(no_follow::entryKind(path) != no_follow::EntryKind::Missing
                                   ? error_code::file_already_exists
                                   : error_code::write_error);
    }
    return {};
}
}  // namespace

// ======================================================================
// Construction
// ======================================================================

PdfEmailWriter::PdfEmailWriter(const QString& output_dir,
                               bool prefix_with_date,
                               bool preserve_folders)
    : m_output_dir(output_dir)
    , m_prefix_with_date(prefix_with_date)
    , m_preserve_folders(preserve_folders) {}

// ======================================================================
// Public API
// ======================================================================

std::expected<QString, error_code> PdfEmailWriter::writeMessage(
    const PstItemDetail& item,
    const QVector<QPair<QString, QByteArray>>& attachment_data,
    const QString& subfolder_path) {
    const auto target_dir = resolveTargetDirectory(subfolder_path);
    if (!target_dir) {
        return std::unexpected(target_dir.error());
    }

    const QString filename = sanitizeFilename(item.subject, item.date);
    const QString full_path = resolveCollisionPath(*target_dir, filename);

    // Build HTML content for the PDF
    const QString html_content = buildHtmlForPdf(item, attachment_data);

    // Render, verify the result is a structurally-complete PDF (not just nonzero), and only
    // then publish it under its name.
    const auto published = renderAndPublishPdf(full_path, html_content, item);
    if (!published) {
        return std::unexpected(published.error());
    }

    m_bytes_written += QFileInfo(full_path).size();
    return full_path;
}

// ======================================================================
// Private helpers
// ======================================================================

std::expected<QString, error_code> PdfEmailWriter::resolveTargetDirectory(
    const QString& subfolder_path) const {
    // Fail closed on a blank or relative output directory: it would otherwise resolve
    // against the process current directory / current drive and write the PDF to a
    // guessed location. The export root must be an explicit absolute path.
    if (m_output_dir.isEmpty() || !QDir::isAbsolutePath(m_output_dir)) {
        return std::unexpected(error_code::invalid_path);
    }

    const auto target_dir = composeTargetDir(m_output_dir, subfolder_path, m_preserve_folders);
    if (!target_dir) {
        return std::unexpected(target_dir.error());
    }

    // Each folder on the way is created and opened without following a link.
    if (!app_paths::holdFolder(*target_dir, true)) {
        return std::unexpected(error_code::write_error);
    }

    // The lexical subfolderEscapes check is prefix-only; a junction/symlink pre-planted under the
    // output dir would redirect the created target elsewhere while still passing it. Resolve the
    // target through every reparse point and fail closed if its real location leaves the root.
    if (m_preserve_folders && !subfolder_path.isEmpty() &&
        !targetWithinRoot(m_output_dir, *target_dir)) {
        return std::unexpected(error_code::path_traversal_attempt);
    }
    return *target_dir;
}

// De-duplicate by re-checking existence (mirrors EmlWriter). A counter-only scheme
// never verifies the "_N" candidate is free, so a crafted subject could overwrite a
// distinct earlier message's .pdf whose name collided.
QString PdfEmailWriter::resolveCollisionPath(const QString& target_dir, const QString& filename) {
    QString name = filename;
    QString full_path = target_dir + QStringLiteral("/") + name;
    // A link at a name takes it too (QFile::exists follows a link, so a dangling one looked free).
    if (no_follow::entryKind(full_path) != no_follow::EntryKind::Missing) {
        const QString base = QFileInfo(name).completeBaseName();
        int& counter = m_filename_counters[target_dir + QStringLiteral("/") + base];
        do {
            ++counter;
            name = base + QStringLiteral("_%1.pdf").arg(counter);
            full_path = target_dir + QStringLiteral("/") + name;
        } while (no_follow::entryKind(full_path) != no_follow::EntryKind::Missing);
    }
    return full_path;
}

QString PdfEmailWriter::buildHtmlForPdf(const PstItemDetail& item,
                                        const QVector<QPair<QString, QByteArray>>& attachments) {
    QString html;
    html.reserve(kPdfHtmlInitialReserveChars);

    html += QString::fromLatin1(report::kPdfEmailDocumentOpen).arg(report::pdfEmailStyleSheet());

    // Header table
    html += QStringLiteral("<table class='hdr'>");

    auto add_row = [&](const QString& label, const QString& value) {
        if (!value.isEmpty()) {
            html += QStringLiteral("<tr><td class='lbl'>") + label.toHtmlEscaped() +
                    QStringLiteral(":</td><td>") + value.toHtmlEscaped() +
                    QStringLiteral("</td></tr>");
        }
    };

    add_row(QStringLiteral("From"),
            item.sender_name + QStringLiteral(" <") + item.sender_email + QStringLiteral(">"));
    add_row(QStringLiteral("To"), item.display_to);
    add_row(QStringLiteral("Cc"), item.display_cc);
    add_row(QStringLiteral("Date"), item.date.toString(Qt::RFC2822Date));
    add_row(QStringLiteral("Subject"), item.subject);

    html += QStringLiteral("</table><hr>");

    // Body
    if (!item.body_html.isEmpty()) {
        // Strip active content from the untrusted body first; loadResource denial (above) is the
        // hard guarantee against local-file disclosure, this removes script/handlers as well.
        // Inline pictures then become data: URIs, the one kind of image that denial lets through.
        QString body =
            embedInlineImagesInHtml(item, sanitizeEmailBodyHtml(item.body_html), attachments);
        // Strip outer html/head/body tags if present and use inner content
        const qsizetype body_start = body.indexOf(QStringLiteral("<body"), Qt::CaseInsensitive);
        if (body_start >= 0) {
            const qsizetype close = body.indexOf(QStringLiteral(">"), body_start);
            if (close >= 0) {
                const qsizetype body_end = body.indexOf(QStringLiteral("</body>"),
                                                        Qt::CaseInsensitive);
                if (body_end > close) {
                    body = body.mid(close + 1, body_end - close - 1);
                }
            }
        }
        html += body;
    } else if (!item.body_plain.isEmpty()) {
        html += QStringLiteral("<pre>") + item.body_plain.toHtmlEscaped() +
                QStringLiteral("</pre>");
    }

    // Attachment list (names only -- not embedded in PDF)
    const QVector<QPair<QString, QByteArray>> files = attachmentsNotInBody(item, attachments);
    if (!files.isEmpty()) {
        html += QStringLiteral("<div class='att'><b>Attachments:</b><ul>");
        for (const auto& att : files) {
            html += QStringLiteral("<li>") + att.first.toHtmlEscaped() + QStringLiteral("</li>");
        }
        html += QStringLiteral("</ul></div>");
    }

    html += QStringLiteral("</body></html>");
    return html;
}

QString PdfEmailWriter::sanitizeFilename(const QString& subject, const QDateTime& date) const {
    QString safe = subject.left(kMaxSubjectLength);
    safe.replace(QRegularExpression(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1F]")),
                 QStringLiteral("_"));
    safe = safe.trimmed();
    if (safe.isEmpty()) {
        safe = QStringLiteral("untitled");
    }

    if (m_prefix_with_date && date.isValid()) {
        safe = date.toString(QStringLiteral("yyyy-MM-dd_HHmmss")) + QStringLiteral("_") + safe;
    }

    return safe + QStringLiteral(".pdf");
}

}  // namespace sak
