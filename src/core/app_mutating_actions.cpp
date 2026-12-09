// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

// Mutating technician ops exposed to the AI assistant. Each invoke thunk calls an
// existing headless src/core service (no re-implementation) and serializes its
// result to a compact, model-facing QJsonObject. Every op is marked mutating (and
// destructive / requires_admin where that applies) so the panel's per-action gate
// is enforced -- these thunks never gate themselves and never pop a dialog.

#include "sak/app_mutating_actions.h"

#include "sak/advanced_uninstall_types.h"
#include "sak/app_action_guards.h"
#include "sak/app_action_registry.h"
#include "sak/app_action_service.h"
#include "sak/app_organizer_helpers.h"
#include "sak/app_partition_op_parse.h"
#include "sak/cleanup_worker.h"
#include "sak/dns_diagnostic_tool.h"
#include "sak/elevation_manager.h"
#include "sak/email_attachment_saver.h"
#include "sak/email_constants.h"
#include "sak/email_export_worker.h"
#include "sak/email_types.h"
#include "sak/ethernet_config_manager.h"
#include "sak/file_explorer_archive_service.h"
#include "sak/file_recovery_engine.h"
#include "sak/flash_coordinator.h"
#include "sak/format_utils.h"
#include "sak/image_source.h"
#include "sak/layout_constants.h"
#include "sak/leftover_cleanup_item_guard.h"
#include "sak/leftover_scan_provenance.h"
#include "sak/logger.h"
#include "sak/mbox_parser.h"
#include "sak/network_adapter_admin.h"
#include "sak/offline_profile_source.h"
#include "sak/organizer_worker.h"
#include "sak/ost_conversion_worker.h"
#include "sak/ost_converter_types.h"
#include "sak/partition_apply_worker.h"
#include "sak/partition_executor.h"
#include "sak/partition_manager_types.h"
#include "sak/partition_operation_planner.h"
#include "sak/partition_operation_requests.h"
#include "sak/partition_safety_validator.h"
#include "sak/program_enumerator.h"
#include "sak/pst_parser.h"
#include "sak/recycle_bin.h"
#include "sak/restore_point_manager.h"
#include "sak/storage_inventory_worker.h"
#include "sak/uninstall_worker.h"
#include "sak/user_profile_backup_worker.h"
#include "sak/user_profile_restore_worker.h"
#include "sak/wifi_setup_script.h"
#include "sak/windows_user_scanner.h"
#include "sak/worker_base.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QSysInfo>

#include <algorithm>
#include <cmath>
#include <expected>
#include <functional>
#include <optional>
#include <string>

#include <windows.h>

namespace sak {

namespace {

// Bound how many messages one headless export may write, so a model-supplied (or
// prompt-injected) call cannot spray hundreds of thousands of files onto disk in a
// single gated action. Larger exports use the GUI panel. Truncation is reported.
constexpr int kMaxExportItems = 5000;

// Bound the PST/OST size a headless export will open. PstParser::open() parses ALL node/block
// metadata synchronously up front, so a multi-GB store would spend minutes and a lot of memory
// before a single message is written; larger stores use the GUI. (Matches email.read_pst's cap.)
constexpr qint64 kMaxPstExportBytes = 2LL * 1024 * 1024 * 1024;

// A PST/OST message node id (NID) is an unsigned 32-bit value (0 .. 0xFFFFFFFF). It is
// range-checked as a double because a NID can exceed INT_MAX yet is still exactly representable as
// a double.
constexpr double kMaxPstNodeId = 4294967295.0;

// Number base for formatting/parsing hexadecimal values (e.g. QString::number(x, kHexBase)).
constexpr int kHexBase = 16;

QString itemsCount(qint64 count) {
    return countOf(count, QStringLiteral("item"), QStringLiteral("items"));
}

QString filesCount(qint64 count) {
    return countOf(count, QStringLiteral("file"), QStringLiteral("files"));
}

// Map the model-facing format string to the MBOX-capable ExportFormat set. MBOX
// export only supports per-message file formats (eml/html/text/pdf); the CSV / VCF /
// ICS formats are PST-only, so they are intentionally not offered here.
// Returns nullopt for an unrecognized format so the op fails CLOSED (never silently downgrades a
// mistyped format to EML). An omitted/empty format is the documented default (EML).
std::optional<ExportFormat> exportFormatFromArg(const QString& value) {
    const QString v = value.trimmed().toLower();
    if (v.isEmpty() || v == QLatin1String("eml")) {
        return ExportFormat::Eml;
    }
    if (v == QLatin1String("html")) {
        return ExportFormat::Html;
    }
    if (v == QLatin1String("text") || v == QLatin1String("txt")) {
        return ExportFormat::Text;
    }
    if (v == QLatin1String("pdf")) {
        return ExportFormat::Pdf;
    }
    return std::nullopt;
}

QString exportFormatLabel(ExportFormat format) {
    switch (format) {
    case ExportFormat::Html:
        return QStringLiteral("html");
    case ExportFormat::Text:
        return QStringLiteral("text");
    case ExportFormat::Pdf:
        return QStringLiteral("pdf");
    default:
        return QStringLiteral("eml");
    }
}

// Read the optional item_ids array (MBOX message indices) into @p out. An OMITTED item_ids => whole
// mailbox (documented). Fails CLOSED: a wrong-typed item_ids, or ANY entry that is not a
// non-negative whole number, is REFUSED rather than silently dropped -- otherwise an all-invalid
// array would collapse to an empty set and silently widen the export to the WHOLE mailbox. The
// count is capped (reported via @p capped) so the export cannot write an unbounded number of files.
std::optional<AppActionResult> exportItemIdsFromArgs(const QJsonObject& args,
                                                     QVector<uint64_t>& out,
                                                     bool& capped) {
    capped = false;
    if (!args.contains(QStringLiteral("item_ids"))) {
        return std::nullopt;
    }
    const QJsonValue raw_val = args.value(QStringLiteral("item_ids"));
    if (!raw_val.isArray()) {
        return AppActionResult{false,
                               QStringLiteral("item_ids must be an array of message indices"),
                               {}};
    }
    for (const QJsonValue& value : raw_val.toArray()) {
        if (out.size() >= kMaxExportItems) {
            capped = true;
            break;
        }
        const double index = value.isDouble() ? value.toDouble() : -1.0;
        if (!(index >= 0.0) || std::isinf(index) || std::floor(index) != index) {
            return AppActionResult{
                false, QStringLiteral("item_ids entries must be non-negative whole numbers"), {}};
        }
        out.append(static_cast<uint64_t>(index));
    }
    return std::nullopt;
}

QJsonObject serializeExportResult(const EmailExportResult& result, bool item_ids_capped) {
    QJsonArray errors;
    for (const QString& error : result.errors) {
        errors.append(error);
    }
    return QJsonObject{{QStringLiteral("export_path"), result.export_path},
                       {QStringLiteral("export_format"), result.export_format},
                       {QStringLiteral("items_exported"), result.items_exported},
                       {QStringLiteral("items_failed"), result.items_failed},
                       {QStringLiteral("total_bytes"), static_cast<double>(result.total_bytes)},
                       {QStringLiteral("item_ids_capped"), item_ids_capped},
                       {QStringLiteral("errors"), errors}};
}

// Validate the source/destination paths BEFORE opening anything. Returns an error result to
// short-circuit on, or nullopt when both paths are acceptable. Shared by export_mbox and export_pst
// (op_name/file_kind/max_bytes vary; the security-critical guards must NOT be duplicated or they
// could drift). Guards BOTH paths against UNC/device forms: the source must not open an SMB/device
// path (credential leak) and the destination must not write onto a network/device path.
// Field/verb labels so the shared path validators emit the CALLER's schema field names -- a model
// reading the error must be able to correct the RIGHT argument (extract_zip uses archive_path /
// destination_dir, not path / output_path). Defaults match the email export ops so their messages
// stay byte-identical.
struct ExportPathLabels {
    QString op_name;    // e.g. "export_mbox" / "extract_zip"
    QString file_kind;  // e.g. "MBOX" / "archive"
    QString source_field{QStringLiteral("path")};
    QString dest_field{QStringLiteral("output_path")};
    QString action_noun{QStringLiteral("export")};  // e.g. "export" / "extraction"
};

// Require a NEW or EMPTY output directory (returns a failure result, else nullopt). This is what
// keeps a "writes into a directory" op non-destructive: writers open WriteOnly / QSaveFile with no
// exists-check, so writing into a directory that already holds a same-named file would silently
// overwrite it. Into an empty/new directory nothing pre-existing can be clobbered, so the op only
// ever ADDS files -- hence destructive=false stays honest. Refuses a reparse-point destination
// (a symlink/junction target could be off-box or redirect the writes). Shared by email export
// (validateExportPaths) and files.extract_zip.
// TOCTOU: this is a pathname-based check, so a co-located local attacker with write access to the
// destination could plant a file in the check->write window. That residual is ACCEPTED for these
// directory-adding writers: they only ever add per-item files, the human gate + reparse guard bound
// the exposure, and there is no single file whose exclusive-create (O_EXCL) would close it -- an
// atomic guarantee would have to live inside each writer, not this shared pathname pre-check.
std::optional<AppActionResult> requireNewOrEmptyDir(const QString& output_path,
                                                    const QString& dest_field) {
    const QFileInfo out_info(output_path);
    if (pathReparseUnsafe(output_path)) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "%1 must not be a symlink or junction (or under one): %2")
                                   .arg(dest_field, output_path),
                               {}};
    }
    if (out_info.exists()) {
        if (!out_info.isDir()) {
            return AppActionResult{
                false,
                QStringLiteral("%1 exists and is not a directory: %2").arg(dest_field, output_path),
                {}};
        }
        if (!QDir(output_path).isEmpty()) {
            return AppActionResult{
                false,
                QStringLiteral(
                    "%1 must be a new or empty directory (refusing to write "
                    "into a non-empty directory to avoid overwriting existing files): %2")
                    .arg(dest_field, output_path),
                {}};
        }
    }
    return std::nullopt;
}

std::optional<AppActionResult> validateExportPaths(const QString& path,
                                                   const QString& output_path,
                                                   qint64 max_bytes,
                                                   const ExportPathLabels& labels) {
    if (path.isEmpty() || output_path.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("%1 requires '%2' and '%3'")
                                   .arg(labels.op_name, labels.source_field, labels.dest_field),
                               {}};
    }
    if (isNetworkOrDevicePath(path) || isNetworkOrDevicePath(output_path)) {
        return AppActionResult{
            false,
            QStringLiteral("%1 does not allow network/UNC or device paths").arg(labels.op_name),
            {}};
    }
    const QFileInfo info(path);
    if (pathReparseUnsafe(path)) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "%1 must not be a symlink or junction (or under one): "
                                   "%2")
                                   .arg(labels.source_field, path),
                               {}};
    }
    if (!info.isFile()) {
        return AppActionResult{false,
                               QStringLiteral("No such %1 file: %2").arg(labels.file_kind, path),
                               {}};
    }
    if (info.size() > max_bytes) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "%1 file is too large for a headless %2 (%3 bytes > %4 limit)")
                                   .arg(labels.file_kind, labels.action_noun)
                                   .arg(info.size())
                                   .arg(max_bytes),
                               {}};
    }
    return requireNewOrEmptyDir(output_path, labels.dest_field);
}

// Map a completed export into the tool result. Success = something was written, OR
// a clean run with nothing to export; failure only when nothing was exported AND
// the engine reported an error/failure.
AppActionResult buildExportResult(const EmailExportResult& captured,
                                  ExportFormat format,
                                  const QString& output_path,
                                  bool item_ids_capped,
                                  const QString& source_label) {
    const bool ok = captured.items_exported > 0 ||
                    (captured.errors.isEmpty() && captured.items_failed == 0);
    QString message;
    if (ok) {
        message = QStringLiteral("Exported %1 as %2 to %3")
                      .arg(countOf(captured.items_exported,
                                   QStringLiteral("message"),
                                   QStringLiteral("messages")),
                           exportFormatLabel(format),
                           output_path);
        // Surface partial failures in the human-readable message too, not only in
        // the structured payload, so a consumer reading just the message is not
        // misled into thinking every message exported.
        if (captured.items_failed > 0) {
            message += QStringLiteral(" (%1 failed)").arg(captured.items_failed);
        }
    } else if (captured.errors.isEmpty()) {
        message = QStringLiteral("%1 export failed (%2 failed)")
                      .arg(source_label,
                           countOf(captured.items_failed,
                                   QStringLiteral("item"),
                                   QStringLiteral("items")));
    } else {
        message = captured.errors.first();
    }
    return {ok, message, serializeExportResult(captured, item_ids_capped)};
}

// Enumerate the whole mailbox's message indices, capped at kMaxExportItems so a huge mailbox cannot
// spray an unbounded number of files. The byte cap alone would still permit that with many tiny
// messages, so bound the COUNT too. Sets @p capped on truncation. Fails CLOSED (returns an error
// result) on a page read error rather than exporting a silently incomplete set. Mirrors
// EmailExportWorker's whole-store MBOX paging (readMessages), but bounded -- the worker never
// sees an empty item_ids for the whole-store case, so it does not re-enumerate.
std::optional<AppActionResult> collectCappedMboxItemIds(MboxParser& parser,
                                                        QVector<uint64_t>& out,
                                                        bool& capped) {
    for (int offset = 0;; offset += email::kMaxItemsPerLoad) {
        const auto messages = parser.readMessages(offset, email::kMaxItemsPerLoad);
        if (!messages.has_value()) {
            return AppActionResult{false,
                                   QStringLiteral("MBOX read error at offset %1").arg(offset),
                                   {}};
        }
        const auto& page = messages.value();
        for (const auto& msg : page) {
            if (out.size() >= kMaxExportItems) {
                capped = true;
                return std::nullopt;
            }
            out.append(static_cast<uint64_t>(msg.message_index));
        }
        if (page.size() < email::kMaxItemsPerLoad) {
            break;
        }
    }
    return std::nullopt;
}

// Fill config.item_ids for an MBOX export: explicit (already capped) ids, or the whole mailbox
// capped at kMaxExportItems (item_ids_capped set on truncation). Fails closed on a read error.
std::optional<AppActionResult> resolveMboxExportIds(MboxParser& parser,
                                                    const QVector<uint64_t>& item_ids,
                                                    EmailExportConfig& config,
                                                    bool& item_ids_capped) {
    if (!item_ids.isEmpty()) {
        config.item_ids = item_ids;
        return std::nullopt;
    }
    return collectCappedMboxItemIds(parser, config.item_ids, item_ids_capped);
}

AppActionResult exportMbox(const QJsonObject& args) {
    const QString path = args.value(QStringLiteral("path")).toString().trimmed();
    const QString output_path = args.value(QStringLiteral("output_path")).toString().trimmed();
    if (const std::optional<AppActionResult> error = validateExportPaths(
            path,
            output_path,
            kMaxMboxBytes,
            ExportPathLabels{QStringLiteral("export_mbox"), QStringLiteral("MBOX")})) {
        return *error;
    }

    const std::optional<ExportFormat> format =
        exportFormatFromArg(args.value(QStringLiteral("format")).toString());
    if (!format) {
        return {false, QStringLiteral("format must be one of eml/html/text/pdf"), {}};
    }
    bool item_ids_capped = false;
    QVector<uint64_t> item_ids;
    if (const std::optional<AppActionResult> error =
            exportItemIdsFromArgs(args, item_ids, item_ids_capped)) {
        return *error;
    }

    // MboxParser opens READ-ONLY; writer creates NEW files under output_path (required new/empty),
    // so nothing pre-existing is overwritten -- the op only ADDS files, not destructive.
    MboxParser parser;
    parser.open(path);
    if (!parser.isOpen()) {
        return {false, QStringLiteral("Not a valid MBOX file: %1").arg(path), {}};
    }

    // item_ids omitted => whole mailbox, count-capped (resolveMboxExportIds).
    EmailExportConfig config;
    config.output_path = output_path;
    if (const std::optional<AppActionResult> error =
            resolveMboxExportIds(parser, item_ids, config, item_ids_capped)) {
        return *error;
    }

    // exportMboxItems() runs synchronously and emits exportComplete inline on THIS
    // thread (early failures too, via emitEarlyFailure), so a direct connection
    // captures the result without any event loop. errorOccurred is not used by the
    // MBOX path, but is captured defensively in case a writer emits it.
    EmailExportWorker worker;
    EmailExportResult captured;
    bool completed = false;
    QString error_text;
    QObject::connect(&worker,
                     &EmailExportWorker::exportComplete,
                     &worker,
                     [&captured, &completed](const EmailExportResult& result) {
                         captured = result;
                         completed = true;
                     });
    QObject::connect(&worker,
                     &EmailExportWorker::errorOccurred,
                     &worker,
                     [&error_text](const QString& error) { error_text = error; });
    worker.exportMboxItems(&parser, config);

    if (!completed) {
        return {false,
                error_text.isEmpty() ? QStringLiteral("MBOX export did not complete") : error_text,
                {}};
    }
    return buildExportResult(
        captured, *format, output_path, item_ids_capped, QStringLiteral("MBOX"));
}

QJsonObject stringProp(const QString& description) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("description"), description}};
}

// Shared JSON-Schema for the email export ops (export_mbox / export_pst). Only the source-path and
// item_ids descriptions differ; the format enum + output_path + required set are identical.
QJsonObject emailExportParamsSchema(const QString& path_desc, const QString& ids_desc) {
    QJsonObject format_prop{{QStringLiteral("type"), QStringLiteral("string")},
                            {QStringLiteral("enum"),
                             QJsonArray{QStringLiteral("eml"),
                                        QStringLiteral("html"),
                                        QStringLiteral("text"),
                                        QStringLiteral("pdf")}},
                            {QStringLiteral("description"),
                             QStringLiteral("Output format per message (default eml)")}};
    QJsonObject ids_prop{{QStringLiteral("type"), QStringLiteral("array")},
                         {QStringLiteral("items"),
                          QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")}}},
                         {QStringLiteral("description"), ids_desc}};
    QJsonObject properties{
        {QStringLiteral("path"), stringProp(path_desc)},
        {QStringLiteral("output_path"),
         stringProp(QStringLiteral("Directory to write exported message files into"))},
        {QStringLiteral("format"), format_prop},
        {QStringLiteral("item_ids"), ids_prop}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("path"), QStringLiteral("output_path")}},
                       {QStringLiteral("additionalProperties"), false}};
}

QJsonObject exportMboxParamsSchema() {
    return emailExportParamsSchema(
        QStringLiteral("Absolute path to the source MBOX file"),
        QStringLiteral("Message indices to export; omit or empty to export all messages"));
}

// ---------------------------------------------------------------------------
// email.export_pst
// ---------------------------------------------------------------------------

// Read the optional item_ids array for a PST/OST export. PST message ids are 32-bit node IDs (NIDs)
// that can exceed INT_MAX, so parse them as doubles with an explicit unsigned-32-bit range check --
// never toInt (which would silently drop a high NID) and never a raw double->uint cast of an
// out-of-range value (UB). Empty => whole store. The count is capped like the MBOX path.
std::optional<AppActionResult> pstExportItemIdsFromArgs(const QJsonObject& args,
                                                        QVector<uint64_t>& out,
                                                        bool& capped) {
    capped = false;
    if (!args.contains(QStringLiteral("item_ids"))) {
        return std::nullopt;
    }
    const QJsonValue raw_val = args.value(QStringLiteral("item_ids"));
    if (!raw_val.isArray()) {
        return AppActionResult{
            false, QStringLiteral("item_ids must be an array of message node IDs (NIDs)"), {}};
    }
    for (const QJsonValue& value : raw_val.toArray()) {
        if (out.size() >= kMaxExportItems) {
            capped = true;
            break;
        }
        const double raw_id = value.isDouble() ? value.toDouble() : -1.0;
        // Fail CLOSED on a wrong-typed, negative, fractional, NaN/inf, or out-of-range NID: a
        // silently-dropped entry could collapse the set to empty and widen the export to the whole
        // store. NIDs are 32-bit whole numbers (0 .. 0xFFFFFFFF).
        if (!(raw_id >= 0.0) || raw_id > kMaxPstNodeId || std::isinf(raw_id) ||
            std::floor(raw_id) != raw_id) {
            return AppActionResult{false,
                                   QStringLiteral(
                                       "item_ids entries must be whole node IDs in 0..4294967295"),
                                   {}};
        }
        out.append(static_cast<uint64_t>(raw_id));
    }
    return std::nullopt;
}

// Collect every folder's node id from a PST folder tree (depth-first). Used to seed a whole-store
// export when the caller omits item_ids: PST item enumeration is folder-based (unlike MBOX, which
// pages messages directly), so without at least one folder EmailExportWorker::collectItemIds
// returns nothing and the documented "omit item_ids => export everything" mode would silently
// export zero files. The tree comes from the fan-out-hardened PstParser (bounded, acyclic), so this
// walk terminates. A container folder with no messages contributes an id whose page is simply
// empty.
void collectPstFolderNodeIds(const QVector<PstFolder>& folders, QVector<uint64_t>& out) {
    for (const PstFolder& folder : folders) {
        out.append(folder.node_id);
        collectPstFolderNodeIds(folder.children, out);
    }
}

// Append one folder's item node ids to @p out, stopping at kMaxExportItems (sets @p capped).
// Returns false if a page could not be read so the caller can fail closed. Mirrors the worker's
// pageFolderItemIds paging, but bounded by the export item cap.
bool pageCappedPstFolderItems(PstParser& parser,
                              uint64_t folder_id,
                              QVector<uint64_t>& out,
                              bool& capped) {
    for (int offset = 0;; offset += email::kMaxItemsPerLoad) {
        const auto items = parser.readFolderItems(folder_id, offset, email::kMaxItemsPerLoad);
        if (!items.has_value()) {
            return false;
        }
        const auto& page = items.value();
        for (const auto& item : page) {
            if (out.size() >= kMaxExportItems) {
                capped = true;
                return true;
            }
            out.append(item.node_id);
        }
        if (page.size() < email::kMaxItemsPerLoad) {
            return true;
        }
    }
}

// Enumerate every item node id in the store (all folders, depth-first), capped at kMaxExportItems
// so a whole-store export cannot write an unbounded number of files -- the byte cap alone would
// still permit that with many tiny messages. Sets @p capped on truncation. Fails CLOSED (returns an
// error result) if a folder's item page cannot be read, rather than exporting an incomplete set.
std::optional<AppActionResult> collectCappedPstItemIds(PstParser& parser,
                                                       QVector<uint64_t>& out,
                                                       bool& capped) {
    QVector<uint64_t> folder_ids;
    collectPstFolderNodeIds(parser.folderTree(), folder_ids);
    for (const uint64_t folder_id : folder_ids) {
        if (!pageCappedPstFolderItems(parser, folder_id, out, capped)) {
            return AppActionResult{
                false,
                QStringLiteral("Failed to read items from PST folder %1").arg(folder_id),
                {}};
        }
        if (capped) {
            break;
        }
    }
    return std::nullopt;
}

// Fill config.item_ids for a PST export: explicit (already capped) ids, or the whole store's items
// capped at kMaxExportItems (item_ids_capped set on truncation). Fails closed on a folder read
// error. Enumerating here (rather than seeding folder_ids) is what bounds the whole-store COUNT.
std::optional<AppActionResult> resolvePstExportIds(PstParser& parser,
                                                   const QVector<uint64_t>& item_ids,
                                                   EmailExportConfig& config,
                                                   bool& item_ids_capped) {
    if (!item_ids.isEmpty()) {
        config.item_ids = item_ids;
        return std::nullopt;
    }
    return collectCappedPstItemIds(parser, config.item_ids, item_ids_capped);
}

QJsonObject exportPstParamsSchema() {
    return emailExportParamsSchema(
        QStringLiteral("Absolute path to the source PST or OST file"),
        QStringLiteral("Message node IDs (NIDs, from email.read_pst) to export; omit or empty to "
                       "export every message in the store"));
}

// Export messages from a PST/OST file to eml/html/text/pdf files, driving the app's OWN
// EmailExportWorker::exportItems (the same engine the email panel drives). SYNC: exportItems runs
// inline and emits exportComplete on THIS thread (early failures via emitEarlyFailure too), so a
// direct connection captures the result without any event loop -- the export_mbox pattern. The
// source is opened READ-ONLY through the fan-out-hardened PstParser that email.read_pst already
// exposes (no new parser attack surface); the writer only ADDS files under the required-new/empty
// output_path. Mutating, not destructive (no overwrite/delete), no elevation.
AppActionResult exportPst(const QJsonObject& args) {
    const QString path = args.value(QStringLiteral("path")).toString().trimmed();
    const QString output_path = args.value(QStringLiteral("output_path")).toString().trimmed();
    if (const std::optional<AppActionResult> error = validateExportPaths(
            path,
            output_path,
            kMaxPstExportBytes,
            ExportPathLabels{QStringLiteral("export_pst"), QStringLiteral("PST/OST")})) {
        return *error;
    }

    const std::optional<ExportFormat> format =
        exportFormatFromArg(args.value(QStringLiteral("format")).toString());
    if (!format) {
        return {false, QStringLiteral("format must be one of eml/html/text/pdf"), {}};
    }
    bool item_ids_capped = false;
    QVector<uint64_t> item_ids;
    if (const std::optional<AppActionResult> error =
            pstExportItemIdsFromArgs(args, item_ids, item_ids_capped)) {
        return *error;
    }

    PstParser parser;
    parser.open(path);
    if (!parser.isOpen()) {
        return {false, QStringLiteral("Not a valid PST/OST file: %1").arg(path), {}};
    }

    // No explicit item_ids => export the WHOLE store, but bound the ITEM count (not only the byte
    // size): resolvePstExportIds enumerates + caps the items so a store with a huge number of tiny
    // messages cannot spray an unbounded number of files (truncation reported via item_ids_capped).
    EmailExportConfig config;
    config.output_path = output_path;
    if (const std::optional<AppActionResult> error =
            resolvePstExportIds(parser, item_ids, config, item_ids_capped)) {
        return *error;
    }

    EmailExportWorker worker;
    EmailExportResult captured;
    bool completed = false;
    QString error_text;
    QObject::connect(&worker,
                     &EmailExportWorker::exportComplete,
                     &worker,
                     [&captured, &completed](const EmailExportResult& result) {
                         captured = result;
                         completed = true;
                     });
    QObject::connect(&worker,
                     &EmailExportWorker::errorOccurred,
                     &worker,
                     [&error_text](const QString& error) { error_text = error; });
    worker.exportItems(&parser, config);

    if (!completed) {
        return {false,
                error_text.isEmpty() ? QStringLiteral("PST export did not complete") : error_text,
                {}};
    }
    return buildExportResult(
        captured, *format, output_path, item_ids_capped, QStringLiteral("PST"));
}

// ---------------------------------------------------------------------------
// email.save_mbox_attachments
// ---------------------------------------------------------------------------
// Extract every attachment of ONE message in an MBOX file to an existing directory, driving the
// app's OWN sak::AttachmentBatchSave / saveAttachmentToDirectory (the same saver the email
// inspector panel and the attachments browser dialog use). Attachment filenames come from untrusted
// email input, so the saver's sanitizeAttachmentFilename neutralizes path separators / traversal,
// and it dedupes rather than overwriting -- the op only ever ADDS files. Mutating, not destructive
// (no overwrite/delete), no elevation.

// Bound how many attachments one gated call will write, so a crafted message with a huge attachment
// list cannot spray files onto disk. Truncation is reported in the result.
constexpr int kMaxSavedAttachments = 256;

// A logon auto-run location: the per-user and all-users Startup folders, where a NEW .lnk/.exe/
// .cmd runs at the next sign-in. Their on-disk path is language-neutral
// ("...\Start Menu\Programs\Startup") even on localized Windows, so match that suffix
// case-insensitively. filePathDeletionRefusal covers the Windows/ProgramData/Program Files
// trees, but the per-user Startup sits deep under the profile and is not a protected ROOT.
bool isLogonAutoRunDir(const QString& dir) {
    QString norm = QDir::fromNativeSeparators(dir).toLower();
    while (norm.endsWith(QLatin1Char('/'))) {
        norm.chop(1);
    }
    return norm.endsWith(QLatin1String("/start menu/programs/startup"));
}

// Refuse a headless-write destination that is a system or logon auto-run location. The
// attachment-save and offline-recovery ops are mutating-but-not-destructive, so in Unattended
// mode the offer-restore-point branch runs them with no per-call human review of the target
// path: a prompt-injected "save to <Startup>" (or into the Windows tree) must FAIL CLOSED rather
// than plant a logon executable. The CANONICAL directory is screened so trailing-dot / alias /
// relative spellings resolve to the real location.
std::optional<AppActionResult> protectedSaveDirRefusal(const QString& output_dir,
                                                       const QString& dir_field) {
    const QString canonical = QFileInfo(output_dir).canonicalFilePath();
    if (canonical.isEmpty()) {
        // Did not resolve; validateSaveOutputDir's isDir() check reports that separately.
        return std::nullopt;
    }
    if (QDir(canonical).isRoot()) {
        return AppActionResult{
            false,
            QStringLiteral("%1 must not be a drive/volume root: %2").arg(dir_field, canonical),
            {}};
    }
    if (const QString refusal = filePathDeletionRefusal(canonical); !refusal.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("%1 is a protected system location (%2): %3")
                                   .arg(dir_field, refusal, canonical),
                               {}};
    }
    if (isLogonAutoRunDir(canonical)) {
        return AppActionResult{
            false,
            QStringLiteral("%1 must not be a logon Startup folder (a new file there would run at "
                           "next sign-in): %2")
                .arg(dir_field, canonical),
            {}};
    }
    return std::nullopt;
}

// Validate the destination: an EXISTING directory we write NEW files into. Screens for a reparse
// point (leaf + ancestors) BEFORE the target-following isDir(), so a symlink/junction to a UNC
// share cannot leak the NTLM hash here. dir_field is the op's JSON arg name for this directory, so
// the error text matches the schema (never a "field the schema doesn't have" dead-end).
std::optional<AppActionResult> validateSaveOutputDir(const QString& output_dir,
                                                     const QString& dir_field) {
    if (pathReparseUnsafe(output_dir)) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "%1 must not be a symlink or junction (or under one): %2")
                                   .arg(dir_field, output_dir),
                               {}};
    }
    if (!QFileInfo(output_dir).isDir()) {
        return AppActionResult{
            false,
            QStringLiteral("%1 must be an existing directory: %2").arg(dir_field, output_dir),
            {}};
    }
    if (std::optional<AppActionResult> refusal = protectedSaveDirRefusal(output_dir, dir_field)) {
        return refusal;
    }
    return std::nullopt;
}

// Names + limits for validateAttachmentSaveSource, bundled so its signature stays within the arg
// budget. src_field / dir_field are the op's JSON arg names, so error text matches the schema.
struct SaveSourceSpec {
    qint64 max_bytes;
    QString op_name;
    QString file_kind;
    QString src_field;
    QString dir_field;
};

// Shared source+destination validation for the file-writing ops (MBOX/PST attachment save, offline
// image recovery). The source file is opened READ-ONLY; the destination must be an EXISTING
// directory we write NEW files into. Screens both paths for network/UNC/device and reparse points
// (leaf + ancestors) BEFORE any target-following stat, so a symlink/junction to a UNC share cannot
// leak the NTLM hash here.
std::optional<AppActionResult> validateAttachmentSaveSource(const QString& path,
                                                            const QString& output_dir,
                                                            const SaveSourceSpec& spec) {
    if (path.isEmpty() || output_dir.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("%1 requires '%2' and '%3'")
                                   .arg(spec.op_name, spec.src_field, spec.dir_field),
                               {}};
    }
    if (isNetworkOrDevicePath(path) || isNetworkOrDevicePath(output_dir)) {
        return AppActionResult{
            false,
            QStringLiteral("%1 does not allow network/UNC or device paths").arg(spec.op_name),
            {}};
    }
    if (pathReparseUnsafe(path)) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "%1 file must not be a symlink or junction (or under one): %2")
                                   .arg(spec.file_kind, path),
                               {}};
    }
    const QFileInfo info(path);
    if (!info.isFile()) {
        return AppActionResult{false,
                               QStringLiteral("No such %1 file: %2").arg(spec.file_kind, path),
                               {}};
    }
    if (info.size() > spec.max_bytes) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "%1 file is too large for a headless op (%2 bytes > %3 limit)")
                                   .arg(spec.file_kind)
                                   .arg(info.size())
                                   .arg(spec.max_bytes),
                               {}};
    }
    return validateSaveOutputDir(output_dir, spec.dir_field);
}

// Validate email.save_mbox_attachments inputs (shared source/dest checks + a valid message_index).
std::optional<AppActionResult> validateMboxAttachmentSaveInputs(const QString& path,
                                                                const QString& output_dir,
                                                                int message_index) {
    if (message_index < 0) {
        return AppActionResult{
            false, QStringLiteral("save_mbox_attachments requires a message_index >= 0"), {}};
    }
    return validateAttachmentSaveSource(path,
                                        output_dir,
                                        SaveSourceSpec{kMaxMboxBytes,
                                                       QStringLiteral("save_mbox_attachments"),
                                                       QStringLiteral("MBOX"),
                                                       QStringLiteral("path"),
                                                       QStringLiteral("output_dir")});
}

// One save-attachments run's parameters, bundled to keep the helper signatures within the argument
// budget. total = attachments in the message; attempted = min(total, kMaxSavedAttachments). id_key
// / id_value carry the source's message identifier into the result payload without hard-coding a
// name
// ("message_index" for MBOX, "message_node_id" for PST -- a NID that would overflow an int).
struct AttachmentSaveRequest {
    QString id_key;
    QJsonValue id_value;
    // The same identifier as id_value, in the form the batch saver keys arrivals by: MBOX
    // message_index or PST node id. Kept as a plain integer because AttachmentRef pairs it with an
    // attachment index to identify exactly one attachment.
    uint64_t message_id = 0;
    int total = 0;
    int attempted = 0;
    bool truncated = false;
    QString output_dir;
};

// Expected set for one save run: attachment indices 0 .. attempted-1 of the request's message. The
// batch accepts only these, so a record can never be written into a slot it does not name.
QVector<sak::AttachmentRef> attachmentRefsFor(const AttachmentSaveRequest& req) {
    QVector<sak::AttachmentRef> refs;
    refs.reserve(req.attempted);
    for (int i = 0; i < req.attempted; ++i) {
        refs.append(sak::AttachmentRef{req.message_id, i});
    }
    return refs;
}

// Running tally for a save-attachments run: the saved file paths, per-item error strings, and the
// success/failure counts. Kept separate from AttachmentBatchSave's internal counters because the
// batch does not expose the individual deduped output paths.
struct AttachmentSaveTally {
    QJsonArray saved_paths;
    QJsonArray errors;
    int saved = 0;
    int failed = 0;
};

// Save the first req.attempted attachments, driving the app's OWN AttachmentBatchSave (which calls
// saveAttachmentToDirectory -> sanitize + dedupe + atomic QSaveFile). Each payload already carries
// its decoded bytes paired with the matching name from ONE recursive parse, so name and content
// always correspond; only a write failure can fail an item.
void runAttachmentSaves(const QVector<MboxAttachmentPayload>& payloads,
                        const AttachmentSaveRequest& req,
                        AttachmentSaveTally& tally) {
    sak::AttachmentBatchSave batch;
    if (!batch.begin(req.output_dir, attachmentRefsFor(req))) {
        tally.errors.append(QStringLiteral("Could not start the attachment save batch"));
        tally.failed = req.attempted;
        return;
    }
    for (int i = 0; i < req.attempted; ++i) {
        const sak::AttachmentSaveResult result = batch.recordOne(
            sak::AttachmentRef{req.message_id, i}, payloads[i].filename, payloads[i].data);
        if (result.success) {
            tally.saved_paths.append(result.saved_path);
            ++tally.saved;
        } else {
            tally.errors.append(result.error_message);
            ++tally.failed;
        }
    }
}

// Map a save run into the tool result. Honest: success only when EVERY attempted attachment was
// saved (failed == 0); any read/write failure -> success=false with a partial-save message and the
// per-item errors in the payload, so a partial run is never reported as a full one.
AppActionResult buildAttachmentSaveResult(const AttachmentSaveTally& tally,
                                          const AttachmentSaveRequest& req) {
    const QJsonObject data{{QStringLiteral("output_dir"), req.output_dir},
                           {req.id_key, req.id_value},
                           {QStringLiteral("attachment_total"), req.total},
                           {QStringLiteral("attachments_attempted"), req.attempted},
                           {QStringLiteral("saved_count"), tally.saved},
                           {QStringLiteral("failed_count"), tally.failed},
                           {QStringLiteral("truncated"), req.truncated},
                           {QStringLiteral("saved_paths"), tally.saved_paths},
                           {QStringLiteral("errors"), tally.errors}};
    if (tally.failed == 0 && tally.saved == req.attempted) {
        QString msg = QStringLiteral("Saved %1 to %2")
                          .arg(countOf(tally.saved,
                                       QStringLiteral("attachment"),
                                       QStringLiteral("attachments")),
                               req.output_dir);
        if (req.truncated) {
            msg += QStringLiteral(" (capped at %1 of %2)").arg(req.attempted).arg(req.total);
        }
        return {true, msg, data};
    }
    return {false,
            QStringLiteral("Saved %1 of %2; %3 failed")
                .arg(tally.saved)
                .arg(countOf(
                    req.attempted, QStringLiteral("attachment"), QStringLiteral("attachments")))
                .arg(tally.failed),
            data};
}

AppActionResult saveMboxAttachments(const QJsonObject& args) {
    const QString path = args.value(QStringLiteral("path")).toString().trimmed();
    const QString output_dir = args.value(QStringLiteral("output_dir")).toString().trimmed();
    const int message_index = args.value(QStringLiteral("message_index")).toInt(-1);
    if (const std::optional<AppActionResult> error =
            validateMboxAttachmentSaveInputs(path, output_dir, message_index)) {
        return *error;
    }

    MboxParser parser;
    parser.open(path);
    if (!parser.isOpen()) {
        return {false, QStringLiteral("Not a valid MBOX file: %1").arg(path), {}};
    }

    // ONE recursive pass yields each attachment's name paired with its decoded bytes, so name and
    // content always correspond (readMessageDetail's recursive index does NOT align with the
    // non-recursive readAttachmentData extractor), and the message is parsed only once.
    const std::expected<QVector<MboxAttachmentPayload>, sak::error_code> payloads =
        parser.readAllAttachments(message_index);
    if (!payloads) {
        return {false,
                QStringLiteral("Could not read message %1 from %2").arg(message_index).arg(path),
                {}};
    }
    if (payloads->isEmpty()) {
        return {false,
                QStringLiteral("Message %1 has no attachments to save").arg(message_index),
                {}};
    }

    AttachmentSaveRequest req;
    req.id_key = QStringLiteral("message_index");
    req.id_value = message_index;
    req.message_id = static_cast<uint64_t>(message_index);
    req.total = static_cast<int>(payloads->size());
    req.truncated = req.total > kMaxSavedAttachments;
    req.attempted = req.truncated ? kMaxSavedAttachments : req.total;
    req.output_dir = output_dir;

    AttachmentSaveTally tally;
    runAttachmentSaves(*payloads, req, tally);
    return buildAttachmentSaveResult(tally, req);
}

QJsonObject saveMboxAttachmentsParamsSchema() {
    QJsonObject idx_prop{
        {QStringLiteral("type"), QStringLiteral("integer")},
        {QStringLiteral("description"),
         QStringLiteral("0-based index of the message whose attachments to save")}};
    QJsonObject properties{
        {QStringLiteral("path"),
         stringProp(QStringLiteral("Absolute path to the source MBOX file"))},
        {QStringLiteral("message_index"), idx_prop},
        {QStringLiteral("output_dir"),
         stringProp(QStringLiteral("Existing directory to save the attachments into"))}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("path"),
                                   QStringLiteral("message_index"),
                                   QStringLiteral("output_dir")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// ---------------------------------------------------------------------------
// email.save_pst_attachments
// ---------------------------------------------------------------------------
// The PST/OST pair to save_mbox_attachments. Saves one message's attachments (the message is a node
// id / NID, from email.read_pst) into an EXISTING directory via the same app-OWNED AttachmentBatch
// Save. UNLIKE the MBOX parser, PstParser::readAttachments (names) and readAttachmentData (bytes)
// are DELIBERATELY index-aligned -- both walk the message's attachment sub-nodes with the SAME
// readSingleAttachment success gate + compacted index (the GUI's loadAttachmentContent composes
// them the same way), so pairing name[i] with readAttachmentData(nid,i) is safe here. Mutating, not
// destructive (dedupe never overwrites -> only ADDS files), no admin.

// Parse a PST message node id (NID). NIDs are 32-bit and can exceed INT_MAX, so read as a double
// with an explicit unsigned-32-bit range check (never toInt, which would silently drop a high NID).
quint64 parsePstNodeIdArg(const QJsonValue& value, bool& ok) {
    ok = false;
    if (!value.isDouble()) {
        return 0;
    }
    const double raw = value.toDouble(-1.0);
    if (!(raw >= 0.0) || raw > kMaxPstNodeId) {  // NaN-safe; 0 .. 0xFFFFFFFF
        return 0;
    }
    ok = true;
    return static_cast<quint64>(raw);
}

// Save the first req.attempted attachments of a PST message, driving the app's OWN AttachmentBatch
// Save. metas (from readAttachments) and readAttachmentData(node_id, i) share the same compacted
// attachment index, so metas[i]'s name pairs with the bytes at index i. A per-attachment read
// failure is recorded and the run continues.
void runPstAttachmentSaves(PstParser& parser,
                           const QVector<sak::PstAttachmentInfo>& metas,
                           const AttachmentSaveRequest& req,
                           AttachmentSaveTally& tally) {
    sak::AttachmentBatchSave batch;
    if (!batch.begin(req.output_dir, attachmentRefsFor(req))) {
        tally.errors.append(QStringLiteral("Could not start the attachment save batch"));
        tally.failed = req.attempted;
        return;
    }
    for (int i = 0; i < req.attempted; ++i) {
        const std::expected<QByteArray, sak::error_code> bytes =
            parser.readAttachmentData(req.message_id, i);
        if (!bytes) {
            batch.recordError(sak::AttachmentRef{req.message_id, i});
            tally.errors.append(QStringLiteral("attachment %1: could not read bytes").arg(i));
            ++tally.failed;
            continue;
        }
        const QString name = metas[i].long_filename.isEmpty() ? metas[i].filename
                                                              : metas[i].long_filename;
        const sak::AttachmentSaveResult result =
            batch.recordOne(sak::AttachmentRef{req.message_id, i}, name, *bytes);
        if (result.success) {
            tally.saved_paths.append(result.saved_path);
            ++tally.saved;
        } else {
            tally.errors.append(result.error_message);
            ++tally.failed;
        }
    }
}

AppActionResult savePstAttachments(const QJsonObject& args) {
    const QString path = args.value(QStringLiteral("path")).toString().trimmed();
    const QString output_dir = args.value(QStringLiteral("output_dir")).toString().trimmed();
    bool node_ok = false;
    const quint64 node_id = parsePstNodeIdArg(args.value(QStringLiteral("message_node_id")),
                                              node_ok);
    if (!node_ok) {
        return {false,
                QStringLiteral(
                    "save_pst_attachments requires a numeric message_node_id (a NID from "
                    "email.read_pst)"),
                {}};
    }
    if (const std::optional<AppActionResult> error =
            validateAttachmentSaveSource(path,
                                         output_dir,
                                         SaveSourceSpec{kMaxPstExportBytes,
                                                        QStringLiteral("save_pst_attachments"),
                                                        QStringLiteral("PST/OST"),
                                                        QStringLiteral("path"),
                                                        QStringLiteral("output_dir")})) {
        return *error;
    }

    PstParser parser;
    parser.open(path);
    if (!parser.isOpen()) {
        return {false, QStringLiteral("Not a valid PST/OST file: %1").arg(path), {}};
    }

    const std::expected<QVector<sak::PstAttachmentInfo>, sak::error_code> metas =
        parser.readAttachments(node_id);
    if (!metas) {
        return {false,
                QStringLiteral("Could not read attachments for node 0x%1 in %2")
                    .arg(node_id, 0, kHexBase)
                    .arg(path),
                {}};
    }
    if (metas->isEmpty()) {
        return {false,
                QStringLiteral("Message node 0x%1 has no attachments to save")
                    .arg(node_id, 0, kHexBase),
                {}};
    }

    AttachmentSaveRequest req;
    req.id_key = QStringLiteral("message_node_id");
    req.id_value = static_cast<double>(node_id);  // NID up to 0xFFFFFFFF -> exact as a double
    req.message_id = node_id;
    req.total = static_cast<int>(metas->size());
    req.truncated = req.total > kMaxSavedAttachments;
    req.attempted = req.truncated ? kMaxSavedAttachments : req.total;
    req.output_dir = output_dir;

    AttachmentSaveTally tally;
    runPstAttachmentSaves(parser, *metas, req, tally);
    return buildAttachmentSaveResult(tally, req);
}

QJsonObject savePstAttachmentsParamsSchema() {
    QJsonObject nid_prop{
        {QStringLiteral("type"), QStringLiteral("integer")},
        {QStringLiteral("description"),
         QStringLiteral("Message node id (NID, from email.read_pst) whose attachments to save")}};
    QJsonObject properties{
        {QStringLiteral("path"),
         stringProp(QStringLiteral("Absolute path to the source PST or OST file"))},
        {QStringLiteral("message_node_id"), nid_prop},
        {QStringLiteral("output_dir"),
         stringProp(QStringLiteral("Existing directory to save the attachments into"))}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("path"),
                                   QStringLiteral("message_node_id"),
                                   QStringLiteral("output_dir")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// ---------------------------------------------------------------------------
// organizer.organize_directory
// ---------------------------------------------------------------------------
// categoryMappingFromArgs / isSafeCategoryName / firstUnsafeCategory are shared with the
// read-only organizer.preview_organize op (app_organizer_helpers.h) so the preview and the
// apply categorize + containment-check a model-supplied mapping identically.

// Validate the target directory itself: present, on-box, not a reparse point, an existing
// directory. Returns an error result to short-circuit on, or nullopt when it is acceptable.
std::optional<AppActionResult> validateOrganizeTarget(const QString& target) {
    if (target.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("organize_directory requires a 'target_directory'"),
                               {}};
    }
    if (isNetworkOrDevicePath(target)) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "organize_directory does not allow network/UNC or device paths"),
                               {}};
    }
    const QFileInfo info(target);
    // Screen the leaf AND ancestors for a reparse point before the following exists()/isDir() stat
    // (a symlink/junction -- at the target OR any ancestor -- to a UNC share would leak the NTLM
    // hash; and this op RELOCATES files, so following a link off the intended tree is doubly
    // wrong).
    if (pathReparseUnsafe(target)) {
        return AppActionResult{
            false,
            QStringLiteral("target_directory must not be a symlink or junction (or under one): %1")
                .arg(target),
            {}};
    }
    if (!info.exists() || !info.isDir()) {
        return AppActionResult{
            false,
            QStringLiteral("target_directory is not an existing directory: %1").arg(target),
            {}};
    }
    return std::nullopt;
}

// Validate the category mapping: non-empty, every category a safe subfolder NAME, and no
// category folder that already exists on disk as a reparse point. Returns an error result to
// short-circuit on, or nullopt when the mapping is acceptable.
std::optional<AppActionResult> validateOrganizeCategories(
    const QString& target, const QMap<QString, QStringList>& mapping) {
    if (mapping.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "organize_directory requires a non-empty 'category_mapping' of "
                                   "category -> file extensions"),
                               {}};
    }
    if (const QString unsafe = firstUnsafeCategory(mapping); !unsafe.isEmpty()) {
        return AppActionResult{
            false,
            QStringLiteral("category name '%1' is not a valid subfolder name (no path separators, "
                           "':', '.' or '..'): it must not escape the target directory")
                .arg(unsafe),
            {}};
    }
    // A safe category NAME (checked above) still names a directory that may ALREADY EXIST on disk
    // as a pre-planted junction/symlink: target\<category> -> \\host\share or C:\elsewhere. The
    // worker moves each categorized file into target\<category>\file, and create_directories()/
    // rename() FOLLOW that reparse point, so a matching junction silently relocates every file in
    // the category off the target tree -- and a UNC target performs the SMB/NTLM handshake this
    // module exists to prevent. Screening only the target itself (above) does not cover it. So
    // screen each resolved category directory the same way, before any move is planned. A category
    // folder that does not yet exist is NOT a reparse point, so the common create-it-fresh case
    // passes untouched; only an existing symlink/junction (or one under a reparse ancestor) is
    // refused.
    for (auto it = mapping.begin(); it != mapping.end(); ++it) {
        const QString category_dir = target + QLatin1Char('/') + it.key();
        if (pathReparseUnsafe(category_dir)) {
            return AppActionResult{
                false,
                QStringLiteral("category folder must not be an existing symlink or junction (or "
                               "under one): %1")
                    .arg(category_dir),
                {}};
        }
    }
    return std::nullopt;
}

// Validate the collision strategy. Returns an error result to short-circuit on, or nullopt when
// it is acceptable.
std::optional<AppActionResult> validateOrganizeCollision(const QString& collision_strategy) {
    // "overwrite" would let the move silently replace an existing file in the target
    // category folder (data loss). A headless run only ever relocates or renames, so
    // the destructive-but-recoverable classification stays honest.
    if (collision_strategy != QLatin1String("rename") &&
        collision_strategy != QLatin1String("skip")) {
        return AppActionResult{
            false,
            QStringLiteral("collision_strategy must be 'rename' or 'skip' (got '%1'); 'overwrite' "
                           "is not allowed for a headless organize")
                .arg(collision_strategy),
            {}};
    }
    return std::nullopt;
}

// Validate the target directory + collision strategy. Returns an error result to
// short-circuit on, or nullopt when the inputs are acceptable.
std::optional<AppActionResult> validateOrganizeInputs(const QString& target,
                                                      const QString& collision_strategy,
                                                      const QMap<QString, QStringList>& mapping) {
    if (std::optional<AppActionResult> error = validateOrganizeTarget(target)) {
        return error;
    }
    if (std::optional<AppActionResult> error = validateOrganizeCategories(target, mapping)) {
        return error;
    }
    if (std::optional<AppActionResult> error = validateOrganizeCollision(collision_strategy)) {
        return error;
    }
    return std::nullopt;
}

AppActionResult organizeDirectory(const QJsonObject& args,
                                  const AppActionCancelCheck& should_cancel) {
    const QString target = args.value(QStringLiteral("target_directory")).toString().trimmed();
    const QString collision_strategy =
        args.value(QStringLiteral("collision_strategy")).toString().trimmed().isEmpty()
            ? QStringLiteral("rename")
            : args.value(QStringLiteral("collision_strategy")).toString().trimmed().toLower();
    const QMap<QString, QStringList> mapping =
        categoryMappingFromArgs(args.value(QStringLiteral("category_mapping")).toObject());
    if (const std::optional<AppActionResult> error =
            validateOrganizeInputs(target, collision_strategy, mapping)) {
        return *error;
    }
    // Reject a present-but-non-bool create_subdirectories rather than coercing it to the default
    // via toBool: a wrong-typed optional must fail closed, not silently pick a behavior.
    if (args.contains(QStringLiteral("create_subdirectories")) &&
        !args.value(QStringLiteral("create_subdirectories")).isBool()) {
        return {false,
                QStringLiteral("create_subdirectories must be a boolean (true or false)"),
                {}};
    }

    OrganizerWorker::Config config;
    config.target_directory = target;
    config.category_mapping = mapping;
    config.preview_mode = false;
    config.create_subdirectories = args.value(QStringLiteral("create_subdirectories")).toBool(true);
    config.collision_strategy = collision_strategy;

    // Drive the worker (a QThread) directly through the async->sync bridge, like the
    // read-only search. Declared before the invocation so it is destroyed LAST: on a
    // timeout its WorkerPtr requests stop and joins the thread after run() returns (or
    // reports an overrun and retains it until it finishes), never into a destroyed context.
    const sak::WorkerPtr<OrganizerWorker> owned_worker = sak::makeWorker<OrganizerWorker>(config);
    OrganizerWorker& worker = *owned_worker;
    AsyncActionInvocation inv(kDefaultAsyncActionTimeoutMs, should_cancel);
    // A Stop leaves the files already moved where they are: say how many.
    inv.setStopRequest([&worker]() { worker.requestStop(); });
    QObject::connect(&worker, &WorkerBase::cancelled, inv.context(), [&inv, &worker, target]() {
        const int moved = worker.movedCount();
        inv.finish({false,
                    QStringLiteral("Organize of %1 cancelled after %2 moved")
                        .arg(target, filesCount(moved)),
                    {{QStringLiteral("target_directory"), target},
                     {QStringLiteral("files_moved"), moved},
                     {QStringLiteral("cancelled"), true}}});
    });
    QObject::connect(&worker, &WorkerBase::finished, inv.context(), [&inv, &worker, target]() {
        const int moved = worker.movedCount();
        const QJsonObject data{{QStringLiteral("target_directory"), target},
                               {QStringLiteral("files_moved"), moved}};
        inv.finish(
            {true, QStringLiteral("Organized %1 (%2 moved)").arg(target, filesCount(moved)), data});
    });
    QObject::connect(
        &worker, &WorkerBase::failed, inv.context(), [&inv, &worker](int, const QString& error) {
            inv.finish({false,
                        error.isEmpty() ? QStringLiteral("Organize failed") : error,
                        {{QStringLiteral("files_moved"), worker.movedCount()},
                         {QStringLiteral("failed_moves"),
                          QJsonArray::fromStringList(worker.failedMoves())}}});
        });

    const AppActionResult result = inv.run([&worker]() { worker.start(); });
    worker.requestStop();  // cooperative stop before teardown (no-op if already finished)
    return result;
}

QJsonObject organizeParamsSchema() {
    QJsonObject mapping_prop{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("additionalProperties"),
         QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                     {QStringLiteral("items"),
                      QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}}},
        {QStringLiteral("description"),
         QStringLiteral("Map of category name -> list of file extensions (no dot); files are "
                        "moved into a same-named subfolder of the target")}};
    QJsonObject collision_prop{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("enum"), QJsonArray{QStringLiteral("rename"), QStringLiteral("skip")}},
        {QStringLiteral("description"),
         QStringLiteral("On name collision: 'rename' (append a counter) or 'skip' (leave in "
                        "place). Default rename. 'overwrite' is not allowed.")}};
    QJsonObject subdirs_prop{
        {QStringLiteral("type"), QStringLiteral("boolean")},
        {QStringLiteral("description"),
         QStringLiteral("Create the category subfolders if missing (default true)")}};
    QJsonObject properties{
        {QStringLiteral("target_directory"),
         stringProp(QStringLiteral("Absolute path to the directory whose top-level files to "
                                   "organize (not recursive)"))},
        {QStringLiteral("category_mapping"), mapping_prop},
        {QStringLiteral("collision_strategy"), collision_prop},
        {QStringLiteral("create_subdirectories"), subdirs_prop}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("target_directory"),
                                   QStringLiteral("category_mapping")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// ---------------------------------------------------------------------------
// imaging.flash_image (CATASTROPHIC)
// ---------------------------------------------------------------------------

// Flashing a disk can legitimately run for many minutes; give the bridge a generous
// ceiling (the assistant tool layer applies its own outer timeout too).
constexpr int kFlashTimeoutMs = 60 * 60 * 1000;

QString flashTargetDescription(int disk_number, const PartitionDiskInfo& disk) {
    const QString model = disk.model.isEmpty() ? QStringLiteral("unknown model") : disk.model;
    const QString bus = disk.bus_type.isEmpty() ? QStringLiteral("?") : disk.bus_type;
    const QString removable = disk.is_removable ? QStringLiteral(", removable") : QString();
    return QStringLiteral("disk %1: %2 (%3, %4 bytes%5)")
        .arg(disk_number)
        .arg(model, bus)
        .arg(static_cast<double>(disk.size_bytes))
        .arg(removable);
}

// Leading letter of the running OS drive (e.g. "C"). Read from %SystemDrive%; this
// is a Get-Disk-INDEPENDENT signal, so it still identifies the OS disk even if
// Get-Disk's IsSystem/IsBoot came back null (coerced to false).
QString systemDriveLetter() {
    const QString drive = qEnvironmentVariable("SystemDrive");  // "C:" on a normal install
    return drive.isEmpty() ? QStringLiteral("C") : drive.left(1).toUpper();
}

// True if any partition on @p disk is an OS boot/system/EFI partition, or hosts the
// running system volume (%SystemDrive%). Uses per-partition data + drive letters,
// which do not all silently degrade to "safe" the way a single disk-level bool can.
bool diskHostsSystemVolume(const PartitionDiskInfo& disk, const QString& system_letter) {
    for (const PartitionInfoEx& part : disk.partitions) {
        if (part.is_boot || part.is_system || part.is_efi) {
            return true;
        }
        if (part.hasVolume() && part.volume->hasDriveLetter() &&
            part.volume->drive_letter.left(1).toUpper() == system_letter) {
            return true;
        }
    }
    return false;
}

// Reason a disk must NOT be flashed, or empty if it is a safe target. Fail CLOSED
// with several INDEPENDENT signals so no single null-coerced Get-Disk flag can
// expose the OS disk, and refuse whole-pool/mirror members (dynamic / Storage
// Spaces) whose loss cascades beyond the one disk.
QString unsafeFlashReason(const PartitionDiskInfo& disk, const QString& system_letter) {
    if (disk.is_system || disk.is_boot) {
        return QStringLiteral("it is the system/boot disk");
    }
    if (disk.is_dynamic || disk.is_storage_spaces) {
        return QStringLiteral(
            "it is a dynamic / Storage Spaces disk (flashing it would destroy "
            "the whole volume set or pool)");
    }
    if (disk.is_read_only) {
        return QStringLiteral("it is read-only/write-protected");
    }
    if (diskHostsSystemVolume(disk, system_letter)) {
        return QStringLiteral("it hosts a system/boot/EFI partition or the running OS volume");
    }
    return QString();
}

QJsonObject serializeFlashResult(const sak::FlashResult& result, const QString& device_path) {
    QJsonArray errors;
    for (const QString& error : result.errorMessages) {
        errors.append(error);
    }
    return QJsonObject{
        {QStringLiteral("device_path"), device_path},
        {QStringLiteral("bytes_written"), static_cast<double>(result.bytesWritten)},
        {QStringLiteral("elapsed_seconds"), result.elapsedSeconds},
        {QStringLiteral("source_checksum"), result.sourceChecksum},
        {QStringLiteral("successful_drives"), QJsonArray::fromStringList(result.successfulDrives)},
        {QStringLiteral("failed_drives"), QJsonArray::fromStringList(result.failedDrives)},
        {QStringLiteral("errors"), errors}};
}

// Run the flash to completion synchronously via the async->sync bridge. The
// coordinator is declared before the invocation so it is destroyed LAST (its dtor
// cancels + joins the flash workers); on timeout the invocation returns and cancel()
// stops the in-flight write.
AppActionResult runFlash(const QString& image_path,
                         const FlashTargetResolution& target,
                         const AppActionCancelCheck& should_cancel) {
    FlashCoordinator coordinator;
    AsyncActionInvocation inv(kFlashTimeoutMs, should_cancel);
    bool stop_requested = false;
    inv.setStopRequest([&coordinator, &stop_requested]() {
        stop_requested = true;
        coordinator.cancel();
    });
    const QString device_path = target.device_path;
    QObject::connect(&coordinator,
                     &FlashCoordinator::flashCompleted,
                     inv.context(),
                     [&inv, &stop_requested, device_path](const sak::FlashResult& result) {
                         const bool ok = result.success && !result.hasErrors();
                         const QString message =
                             ok ? QStringLiteral("Flashed image to %1").arg(device_path)
                             : stop_requested
                                 ? QStringLiteral("Flash to %1 was cancelled").arg(device_path)
                                 : QStringLiteral("Flash to %1 failed").arg(device_path);
                         inv.finish({ok, message, serializeFlashResult(result, device_path)});
                     });
    QObject::connect(&coordinator,
                     &FlashCoordinator::flashError,
                     inv.context(),
                     [&inv](const QString& error) { inv.finish({false, error, {}}); });

    const AppActionResult result = inv.run([&coordinator, &inv, image_path, device_path]() {
        // startFlash emits flashError synchronously (same-thread, direct) on an early
        // failure, which finishes the invocation; only synthesize an error if it
        // returned false without doing so.
        if (!coordinator.startFlash(image_path, QStringList{device_path}) && !inv.isDone()) {
            inv.finish({false, QStringLiteral("Flash failed to start"), {}});
        }
    });
    coordinator.cancel();  // stop any in-flight write before teardown (no-op if done)
    return result;
}

AppActionResult flashImage(const QJsonObject& args, const AppActionCancelCheck& should_cancel) {
    const QString image_path = args.value(QStringLiteral("image_path")).toString().trimmed();
    if (image_path.isEmpty() || !args.value(QStringLiteral("disk_number")).isDouble()) {
        return {false,
                QStringLiteral("flash_image requires 'image_path' and a numeric 'disk_number'"),
                {}};
    }
    if (isNetworkOrDevicePath(image_path)) {
        return {false, QStringLiteral("flash_image does not allow a network/UNC image path"), {}};
    }
    const QFileInfo info(image_path);
    // Screen the leaf AND ancestors for a reparse point before the following isFile() stat (a
    // symlink/junction -- at the image OR any ancestor -- to a UNC image would leak the NTLM hash).
    if (pathReparseUnsafe(image_path)) {
        return {false,
                QStringLiteral("image_path must not be a symlink or junction (or under one): %1")
                    .arg(image_path),
                {}};
    }
    if (!info.isFile()) {
        return {false, QStringLiteral("No such image file: %1").arg(image_path), {}};
    }
    // Before the inventory or any device: this action only writes raw, and the answer does not
    // depend on the target.
    const WindowsUSBCreator::InstallImageCheck install_image =
        CompressedImageSource::isCompressed(image_path)
            ? WindowsUSBCreator::InstallImageCheck::NotFound
            : WindowsUSBCreator::checkInstallImage(image_path);
    if (const QString refusal = flashImageRefusal(install_image); !refusal.isEmpty()) {
        return {false, refusal, {}};
    }
    const int disk_number = args.value(QStringLiteral("disk_number")).toInt(-1);

    // Resolve + SAFETY-validate the target against the authoritative synchronous
    // inventory (no elevation) BEFORE touching any device. The gate has already shown
    // the disk to the human and forced a confirm; this refuses the OS/read-only disk.
    const PartitionInventory inventory = StorageInventoryWorker::scanCurrentSystem(false);
    const FlashTargetResolution target = resolveFlashTarget(inventory, disk_number);
    if (!target.ok) {
        return target.error;
    }
    return runFlash(image_path, target, should_cancel);
}

QJsonObject flashParamsSchema() {
    QJsonObject disk_prop{
        {QStringLiteral("type"), QStringLiteral("integer")},
        {QStringLiteral("description"),
         QStringLiteral("Physical disk number to OVERWRITE (from partition.list_inventory). The "
                        "system/boot disk and read-only disks are always refused.")}};
    QJsonObject properties{
        {QStringLiteral("image_path"),
         stringProp(QStringLiteral("Absolute path to the local disk-image file to write"))},
        {QStringLiteral("disk_number"), disk_prop}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("image_path"), QStringLiteral("disk_number")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// ---------------------------------------------------------------------------
// imaging.restore_recoverable
// ---------------------------------------------------------------------------
// The MUTATING pair to imaging.scan_recoverable: recover carved files out of an offline disk-image
// FILE into a directory, driving the app's OWN FileRecoveryEngine::restoreCandidates (the Partition
// Manager data-recovery restore path). The image is opened READ-ONLY and hashed before+after to
// prove it was not mutated. overwrite_existing is forced OFF (only ADDS files -> mutating, not
// destructive), no elevation. The output filename is DERIVED here (recovered_<hexoffset>.<ext>)
// with a sanitized extension -- the model never supplies a raw name that could traverse out of the
// destination.

constexpr int kMaxRestoreCandidates = 256;
constexpr qint64 kMaxRecoverImageBytes = 512LL * 1024 * 1024;  // cap the double-hashed image read

// Reduce a model-supplied extension to a safe [a-z0-9]{1,8} token (default "bin"), so the derived
// output name can never contain a path separator, "..", drive letter, or other traversal.
QString sanitizeRecoverExtension(const QString& raw) {
    constexpr int kMaxSanitizedExtLength = 8;  // [a-z0-9]{1,8} token
    QString ext;
    for (const QChar c : raw) {
        if (ext.size() >= kMaxSanitizedExtLength) {
            break;
        }
        if (c.isLetterOrNumber()) {
            ext.append(c.toLower());
        }
    }
    return ext.isEmpty() ? QStringLiteral("bin") : ext;
}

// Build the safe, fully-derived output basename for a recovered file.
QString recoveredBaseName(quint64 offset, const QString& safe_ext) {
    constexpr int kOffsetHexDigits = 16;  // a quint64 byte offset is 16 hex digits wide
    return QStringLiteral("recovered_%1.%2")
        .arg(QString::number(offset, kHexBase).rightJustified(kOffsetHexDigits, QLatin1Char('0')),
             safe_ext);
}

// Executable / auto-run extensions a headless write must never emit. restore_recoverable writes
// files whose extension the model chooses, at content it carves from an untrusted image, so a
// "recovered_<hex>.exe" (or .lnk/.bat/...) is a planted executable, not a recovery. Reject the
// extension outright rather than write it.
bool isExecutableOrAutoRunExtension(const QString& ext) {
    static const QStringList kBlocked = {
        QStringLiteral("exe"), QStringLiteral("com"), QStringLiteral("scr"), QStringLiteral("bat"),
        QStringLiteral("cmd"), QStringLiteral("ps1"), QStringLiteral("vbs"), QStringLiteral("vbe"),
        QStringLiteral("js"),  QStringLiteral("jse"), QStringLiteral("wsf"), QStringLiteral("wsh"),
        QStringLiteral("msi"), QStringLiteral("msp"), QStringLiteral("lnk"), QStringLiteral("url"),
        QStringLiteral("dll"), QStringLiteral("cpl"), QStringLiteral("hta"), QStringLiteral("reg"),
        QStringLiteral("msc"), QStringLiteral("scf"), QStringLiteral("pif"), QStringLiteral("sct"),
        QStringLiteral("jar")};
    return kBlocked.contains(ext.toLower());
}

// Parse the model's candidate list into engine candidates. Each candidate carries only an
// offset/size range into the image (bytes are re-read by the engine) and a sanitized extension; the
// id (output name) is derived here, never taken from the model. Rejects an out-of-image or
// oversized range. Caps the count (reports truncation).
// Read a candidate's offset_bytes/size_bytes as WHOLE non-negative byte counts. Fails CLOSED on a
// missing, negative, fractional, or NaN value -- matching the item_ids parsers -- rather than
// truncating a fractional model-supplied value via static_cast. offset may be 0; size must be > 0.
std::optional<AppActionResult> readCandidateExtent(const QJsonObject& obj,
                                                   double& off,
                                                   double& size) {
    off = obj.value(QStringLiteral("offset_bytes")).toDouble(-1.0);
    size = obj.value(QStringLiteral("size_bytes")).toDouble(-1.0);
    if (!(off >= 0.0) || !(size > 0.0) || std::floor(off) != off || std::floor(size) != size) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "each candidate needs whole-number offset_bytes >= 0 and "
                                   "size_bytes > 0"),
                               {}};
    }
    return std::nullopt;
}

std::optional<AppActionResult> parseRecoverCandidates(const QJsonArray& raw,
                                                      qint64 image_size,
                                                      QVector<sak::FileRecoveryCandidate>& out,
                                                      bool& truncated) {
    truncated = false;
    double total_size = 0.0;
    for (const QJsonValue& value : raw) {
        if (out.size() >= kMaxRestoreCandidates) {
            truncated = true;
            break;
        }
        const QJsonObject obj = value.toObject();
        double off = 0.0;
        double size = 0.0;
        if (const std::optional<AppActionResult> extent_error =
                readCandidateExtent(obj, off, size)) {
            return *extent_error;
        }
        if (size > static_cast<double>(sak::kFileRecoveryDefaultMaxCandidateBytes)) {
            return AppActionResult{
                false,
                QStringLiteral("a candidate size_bytes exceeds the per-file recovery limit"),
                {}};
        }
        if (off + size > static_cast<double>(image_size)) {
            return AppActionResult{false,
                                   QStringLiteral("a candidate byte range falls outside the image"),
                                   {}};
        }
        // Bound the TOTAL bytes written, not just per-file + count: a real carve yields
        // non-overlapping candidates whose sizes sum to at most the image size. Capping the sum at
        // the image size stops overlapping/duplicated ranges from amplifying a small image into a
        // disk-filling write (the sibling ops cap file COUNT for the same reason).
        total_size += size;
        if (total_size > static_cast<double>(image_size)) {
            return AppActionResult{false,
                                   QStringLiteral("the combined candidate size exceeds the image "
                                                  "size (overlapping or duplicated ranges are not "
                                                  "recoverable)"),
                                   {}};
        }
        sak::FileRecoveryCandidate candidate;
        candidate.offset_bytes = static_cast<uint64_t>(off);
        candidate.size_bytes = static_cast<uint64_t>(size);
        candidate.extension =
            sanitizeRecoverExtension(obj.value(QStringLiteral("extension")).toString());
        if (isExecutableOrAutoRunExtension(candidate.extension)) {
            return AppActionResult{
                false,
                QStringLiteral("a candidate extension '%1' is an executable/auto-run type and is "
                               "not allowed for a headless recovery")
                    .arg(candidate.extension),
                {}};
        }
        candidate.id = recoveredBaseName(candidate.offset_bytes, candidate.extension);
        out.append(std::move(candidate));
    }
    if (out.isEmpty()) {
        return AppActionResult{
            false, QStringLiteral("restore_recoverable requires at least one candidate"), {}};
    }
    return std::nullopt;
}

// Maximum entries copied from a variable-length result list into a model-facing JSON array, so a
// large list cannot bloat the tool result.
constexpr int kMaxReportedListEntries = 50;

// Copy up to max strings into a JSON array (bounds the model-facing list).
QJsonArray jsonStringArrayCapped(const QStringList& values, int max) {
    QJsonArray out;
    for (const QString& value : values) {
        if (out.size() >= max) {
            break;
        }
        out.append(value);
    }
    return out;
}

// The human-readable reason a restore did not fully succeed.
QString restoreFailureReason(const sak::FileRecoveryRestoreResult& res) {
    if (!res.source_opened_read_only) {
        return QStringLiteral("could not open the image read-only");
    }
    if (!res.source_not_mutated) {
        return QStringLiteral("could not verify the source image stayed unchanged");
    }
    if (!res.source_hash_covered_whole) {
        return QStringLiteral("could only verify a prefix of the source stayed unchanged");
    }
    return res.warnings.isEmpty() ? QStringLiteral("no files were recovered")
                                  : res.warnings.first();
}

// Map the engine restore result into the tool result. Honest: success only when files were actually
// written AND the engine confirmed the source was opened read-only and stayed byte-identical
// (source_not_mutated); per-candidate skips are surfaced as warnings, never as silent success.
AppActionResult buildRestoreResult(const sak::FileRecoveryRestoreResult& res,
                                   int requested,
                                   bool truncated,
                                   const QString& image_path,
                                   const QString& destination) {
    const int restored = static_cast<int>(res.restored_paths.size());
    const QJsonObject data{
        {QStringLiteral("image_path"), image_path},
        {QStringLiteral("destination_directory"), destination},
        {QStringLiteral("requested_count"), requested},
        {QStringLiteral("restored_count"), restored},
        {QStringLiteral("truncated"), truncated},
        {QStringLiteral("source_opened_read_only"), res.source_opened_read_only},
        {QStringLiteral("source_not_mutated"), res.source_not_mutated},
        {QStringLiteral("source_hash_covered_whole"), res.source_hash_covered_whole},
        {QStringLiteral("restored_paths"),
         jsonStringArrayCapped(res.restored_paths, kMaxRestoreCandidates)},
        {QStringLiteral("warnings"), jsonStringArrayCapped(res.warnings, kMaxReportedListEntries)}};
    if (restored > 0 && res.source_opened_read_only && res.source_not_mutated &&
        res.source_hash_covered_whole) {
        return {true,
                QStringLiteral("Recovered %1 of %2 to %3")
                    .arg(QString::number(restored), filesCount(requested), destination),
                data};
    }
    return {false, QStringLiteral("Recovery failed: %1").arg(restoreFailureReason(res)), data};
}

AppActionResult restoreRecoverable(const QJsonObject& args) {
    const QString image_path = args.value(QStringLiteral("image_path")).toString().trimmed();
    const QString destination =
        args.value(QStringLiteral("destination_directory")).toString().trimmed();
    if (const std::optional<AppActionResult> error =
            validateAttachmentSaveSource(image_path,
                                         destination,
                                         SaveSourceSpec{kMaxRecoverImageBytes,
                                                        QStringLiteral("restore_recoverable"),
                                                        QStringLiteral("image"),
                                                        QStringLiteral("image_path"),
                                                        QStringLiteral("destination_directory")})) {
        return *error;
    }

    const qint64 image_size = QFileInfo(image_path).size();
    QVector<sak::FileRecoveryCandidate> candidates;
    bool truncated = false;
    if (const std::optional<AppActionResult> error =
            parseRecoverCandidates(args.value(QStringLiteral("candidates")).toArray(),
                                   image_size,
                                   candidates,
                                   truncated)) {
        return *error;
    }

    sak::FileRecoveryRestoreOptions options;
    options.image_path = image_path;
    options.destination_directory = destination;
    options.candidates = candidates;
    options.source_hash_bytes = 0;  // hash the whole (capped) image -> strongest not-mutated proof
    options.overwrite_existing = false;  // only ADD files; never overwrite -> not destructive

    const sak::FileRecoveryRestoreResult res = sak::FileRecoveryEngine::restoreCandidates(options);
    return buildRestoreResult(
        res, static_cast<int>(candidates.size()), truncated, image_path, destination);
}

// ---------------------------------------------------------------------------
// User-profile backup/restore (live + offline rescue): the headless seam the
// wizards have always driven through their own workers. Each op builds the
// worker's inputs here and drives the SAME worker (UserProfileBackupWorker /
// UserProfileRestoreWorker) through the AsyncActionInvocation bridge, so the
// GUI and the assistant share one implementation -- the GUI rule.
// ---------------------------------------------------------------------------
namespace {

// A whole multi-GB profile tree legitimately runs far past the default action
// timeout, so every profile copy -- live backup, restore, offline rescue -- gets
// the long-running bound. These live at the top of the profile block because the
// live backup, the restore and the offline flow all read them from this same
// anonymous namespace.
constexpr int kProfileMountedBackupTimeoutMs = 40 * 60 * sak::kMillisecondsPerSecond;
constexpr int kProfileCopyTimeoutMs = kProfileMountedBackupTimeoutMs - sak::kMillisecondsPerSecond;
static_assert(kProfileCopyTimeoutMs > kDefaultAsyncActionTimeoutMs,
              "a profile copy may not be cut short while the worker still copies");
static_assert(kProfileMountedBackupTimeoutMs > kProfileCopyTimeoutMs,
              "a mounted source gets the full window; a raw one, one second less");

constexpr int kProfileResultListCap = 50;

// Enumerated arg vocabularies, lowercase snake_case like the other op enums.
template <typename T>
struct ProfileStringChoice {
    const char* name;
    T value;
};

template <typename T>
std::optional<T> profileChoiceFromArg(const QJsonObject& args,
                                      const QString& field,
                                      const ProfileStringChoice<T>* choices,
                                      size_t count,
                                      std::optional<T> fallback) {
    const QString value = args.value(field).toString().trimmed().toLower();
    if (value.isEmpty()) {
        return fallback;
    }
    for (size_t i = 0; i < count; ++i) {
        if (value == QLatin1String(choices[i].name)) {
            return choices[i].value;
        }
    }
    return std::nullopt;  // fail closed: a mistyped enum is never silently downgraded
}

std::optional<sak::PermissionMode> permissionModeFromArg(
    const QJsonObject& args, const QString& field, std::optional<sak::PermissionMode> fallback) {
    static const ProfileStringChoice<sak::PermissionMode> kChoices[] = {
        {"strip_all", sak::PermissionMode::StripAll},
        {"preserve_original", sak::PermissionMode::PreserveOriginal},
        {"assign_to_destination", sak::PermissionMode::AssignToDestination}};
    return profileChoiceFromArg<sak::PermissionMode>(
        args, field, kChoices, std::size(kChoices), fallback);
}

std::optional<sak::ConflictResolution> conflictModeFromArg(const QJsonObject& args) {
    static const ProfileStringChoice<sak::ConflictResolution> kChoices[] = {
        {"skip_duplicate", sak::ConflictResolution::SkipDuplicate},
        {"rename_with_suffix", sak::ConflictResolution::RenameWithSuffix},
        {"keep_newer", sak::ConflictResolution::KeepNewer},
        {"keep_larger", sak::ConflictResolution::KeepLarger}};
    return profileChoiceFromArg<sak::ConflictResolution>(args,
                                                         QStringLiteral("conflict_mode"),
                                                         kChoices,
                                                         std::size(kChoices),
                                                         sak::ConflictResolution::SkipDuplicate);
}

std::optional<sak::MergeMode> mergeModeFromArg(const QJsonObject& args) {
    static const ProfileStringChoice<sak::MergeMode> kChoices[] = {
        {"merge_into_destination", sak::MergeMode::MergeIntoDestination},
        {"replace_destination", sak::MergeMode::ReplaceDestination},
        {"create_new_user", sak::MergeMode::CreateNewUser}};
    return profileChoiceFromArg<sak::MergeMode>(args,
                                                QStringLiteral("mode"),
                                                kChoices,
                                                std::size(kChoices),
                                                sak::MergeMode::MergeIntoDestination);
}

// A boolean arg must really be a boolean: a string "true" from the model is a
// malformed call, and guessing here is how a flag silently inverts.
std::optional<AppActionResult> boolArgRefusal(const QJsonObject& args, const QString& field) {
    const QJsonValue value = args.value(field);
    if (!value.isUndefined() && !value.isBool()) {
        return AppActionResult{false, QStringLiteral("'%1' must be a boolean").arg(field), {}};
    }
    return std::nullopt;
}

// A string-list arg must really be an array of strings. A number or null inside
// it is refused rather than dropped: dropping a name is how a backup silently
// covers LESS than the caller asked for.
std::optional<AppActionResult> stringListArgRefusal(const QJsonObject& args, const QString& field) {
    const QJsonValue value = args.value(field);
    if (value.isUndefined()) {
        return std::nullopt;
    }
    if (!value.isArray()) {
        return AppActionResult{false,
                               QStringLiteral("'%1' must be an array of usernames").arg(field),
                               {}};
    }
    for (const QJsonValue& item : value.toArray()) {
        if (!item.isString()) {
            return AppActionResult{
                false, QStringLiteral("every entry of '%1' must be a string").arg(field), {}};
        }
        // A blank name is refused, never trimmed away: stringListArg drops it, and an empty list
        // means "every profile", so dropping one would widen the backup past what was asked.
        if (item.toString().trimmed().isEmpty()) {
            return AppActionResult{false,
                                   QStringLiteral("every entry of '%1' must name a profile; a "
                                                  "blank name would mean every profile")
                                       .arg(field),
                                   {}};
        }
    }
    return std::nullopt;
}

QStringList stringListArg(const QJsonObject& args, const QString& field) {
    QStringList result;
    for (const QJsonValue& item : args.value(field).toArray()) {
        const QString text = item.toString().trimmed();
        if (!text.isEmpty()) {
            result.append(text);
        }
    }
    return result;
}

std::optional<AppActionResult> validateBackupOptions(const QJsonObject& args) {
    for (const QString& field :
         {QStringLiteral("compress"), QStringLiteral("encrypt"), QStringLiteral("verify")}) {
        if (const auto refusal = boolArgRefusal(args, field)) {
            return refusal;
        }
    }
    // A misspelled mode is refused, never read as strip_all: that would quietly drop the
    // permissions the caller asked to keep.
    if (!permissionModeFromArg(
            args, QStringLiteral("permission_mode"), sak::PermissionMode::StripAll)) {
        return AppActionResult{false,
                               QStringLiteral("Unknown 'permission_mode'; use strip_all, "
                                              "preserve_original or assign_to_destination"),
                               {}};
    }
    if (const auto refusal = stringListArgRefusal(args, QStringLiteral("usernames"))) {
        return refusal;
    }
    if (args.value(QStringLiteral("encrypt")).toBool(false) &&
        args.value(QStringLiteral("password")).toString().isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("'password' is required when 'encrypt' is true; a "
                                              "backup never silently degrades to plaintext"),
                               {}};
    }
    return std::nullopt;
}

sak::UserProfileBackupWorker::BackupOptions backupOptionsFromArgs(const QJsonObject& args) {
    sak::UserProfileBackupWorker::BackupOptions options;
    options.compress = args.value(QStringLiteral("compress")).toBool(false);
    options.encrypt = args.value(QStringLiteral("encrypt")).toBool(false);
    options.password = args.value(QStringLiteral("password")).toString();
    options.verify = args.value(QStringLiteral("verify")).toBool(false);
    options.permission_mode = permissionModeFromArg(args,
                                                    QStringLiteral("permission_mode"),
                                                    sak::PermissionMode::StripAll)
                                  .value_or(sak::PermissionMode::StripAll);
    return options;
}

// Keep the profiles the caller named (case-insensitive). An empty request keeps
// everything. Unknown or deliberately-skipped names come back as refusal text
// naming each one -- a rescue never quietly backs up LESS than was asked.
template <typename T>
std::optional<QString> filterProfilesByName(const QVector<T>& profiles,
                                            const QStringList& requested,
                                            std::function<QString(const T&)> name_of,
                                            std::function<QString(const T&)> skip_reason_of) {
    if (requested.isEmpty()) {
        return std::nullopt;
    }
    QStringList problems;
    for (const QString& wanted : requested) {
        bool found = false;
        for (const T& entry : profiles) {
            if (name_of(entry).compare(wanted, Qt::CaseInsensitive) == 0) {
                found = true;
                if (!skip_reason_of(entry).isEmpty()) {
                    problems.append(
                        QStringLiteral("'%1' is skipped: %2").arg(wanted, skip_reason_of(entry)));
                }
                break;
            }
        }
        if (!found) {
            problems.append(QStringLiteral("no profile named '%1' on this source").arg(wanted));
        }
    }
    if (!problems.isEmpty()) {
        return problems.join(QStringLiteral("; "));
    }
    return std::nullopt;
}

QStringList includedProfileNames(const QVector<sak::OfflineProfileEntry>& entries) {
    QStringList names;
    for (const sak::OfflineProfileEntry& entry : entries) {
        if (entry.included) {
            names.append(entry.folder_name);
        }
    }
    return names;
}

QStringList offlineSkipWarnings(const QVector<sak::OfflineProfileEntry>& entries) {
    QStringList warnings;
    for (const sak::OfflineProfileEntry& entry : entries) {
        if (!entry.included) {
            warnings.append(QStringLiteral("%1: %2").arg(entry.folder_name, entry.skip_reason));
        }
    }
    return warnings;
}

QStringList profileUserNames(const QVector<sak::UserProfile>& users) {
    QStringList names;
    for (const sak::UserProfile& user : users) {
        names.append(user.username);
    }
    return names;
}

// Drive UserProfileBackupWorker to its terminal backupComplete through the
// certified async bridge (same lifetime discipline as runApplyOperation):
// worker declared before inv so its destructor joins AFTER inv.context() is gone.
struct ProfileBackupRun {
    AppActionResult result;
    QStringList warnings;
    sak::BackupManifest manifest;  // the worker's final manifest with the real stats
};

// The whole request, bundled: the options reference may bind a backupOptionsFromArgs temporary
// at the call site, which lives to the end of that full expression -- and runBackupInvocation
// is synchronous, so every reference here is read inside it.
struct ProfileBackupRequest {
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const QVector<sak::UserProfile>& users;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const QString& destination;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const sak::BackupManifest& manifest;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const sak::UserProfileBackupWorker::BackupOptions& options;
    int timeout_ms{};
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const AppActionCancelCheck& should_cancel;
};

ProfileBackupRun runBackupInvocation(const ProfileBackupRequest& request) {
    UserProfileBackupWorker worker;
    QStringList warnings;
    sak::BackupManifest final_manifest;
    AsyncActionInvocation inv(request.timeout_ms, request.should_cancel);
    inv.setStopRequest([&worker]() { worker.cancel(); });
    QObject::connect(&worker,
                     &UserProfileBackupWorker::backupComplete,
                     inv.context(),
                     [&inv, &warnings, &final_manifest](bool success,
                                                        const QString& message,
                                                        const sak::BackupManifest& done_manifest) {
                         final_manifest = done_manifest;
                         inv.finish({success, message, {}});
                     });
    QObject::connect(&worker,
                     &UserProfileBackupWorker::logMessage,
                     inv.context(),
                     [&warnings](const QString& message, bool is_warning) {
                         if (is_warning && warnings.size() < kProfileResultListCap) {
                             warnings.append(message);
                         }
                     });
    worker.startBackup(
        request.manifest, request.users, request.destination, sak::SmartFilter(), request.options);
    const AppActionResult result = inv.run([]() {});
    worker.cancel();  // timeout/teardown: cooperative stop before the destructor's bounded join
    return {result, warnings, final_manifest};
}

AppActionResult backupUserProfiles(const QJsonObject& args,
                                   const AppActionCancelCheck& should_cancel) {
    const QString destination =
        args.value(QStringLiteral("destination_directory")).toString().trimmed();
    if (const auto refusal = validateSaveOutputDir(destination,
                                                   QStringLiteral("destination_directory"))) {
        return *refusal;
    }
    if (const auto refusal = validateBackupOptions(args)) {
        return *refusal;
    }

    bool scan_ok = false;
    const QVector<sak::UserProfile> all_users = WindowsUserScanner().scanUsers(scan_ok);
    if (!scan_ok) {
        return {false,
                QStringLiteral("This PC's local accounts could not be enumerated (Windows "
                               "refused the account query). Nothing was backed up."),
                {}};
    }

    const QStringList requested = stringListArg(args, QStringLiteral("usernames"));
    if (const auto refusal = filterProfilesByName<sak::UserProfile>(
            all_users,
            requested,
            [](const sak::UserProfile& user) { return user.username; },
            [](const sak::UserProfile&) { return QString(); })) {
        return {false, QStringLiteral("backup_user_profiles: %1").arg(*refusal), {}};
    }
    QVector<sak::UserProfile> users;
    for (const sak::UserProfile& user : all_users) {
        if (requested.isEmpty() || requested.contains(user.username, Qt::CaseInsensitive)) {
            sak::UserProfile selected = user;
            selected.is_selected = true;
            users.append(selected);
        }
    }
    if (users.isEmpty()) {
        return {false, QStringLiteral("This PC has no local user profiles to back up."), {}};
    }

    sak::BackupManifest manifest;
    manifest.version = QStringLiteral("1.0");
    manifest.source_machine = QSysInfo::machineHostName();

    const sak::UserProfileBackupWorker::BackupOptions options = backupOptionsFromArgs(args);
    const ProfileBackupRun run = runBackupInvocation(
        {users, destination, manifest, options, kProfileCopyTimeoutMs, should_cancel});
    QJsonObject merged = run.result.data;
    merged.insert(QStringLiteral("destination_directory"), destination);
    merged.insert(QStringLiteral("usernames"),
                  jsonStringArrayCapped(profileUserNames(users), kProfileResultListCap));
    merged.insert(QStringLiteral("total_backup_size_bytes"), run.manifest.total_backup_size_bytes);
    merged.insert(QStringLiteral("warnings"),
                  jsonStringArrayCapped(run.warnings, kProfileResultListCap));
    return {run.result.success, run.result.message, merged};
}

}  // namespace

// ---------------------------------------------------------------------------
// backup_offline_profiles: rescue LOCAL profiles from another Windows install.
// Elevation is required (hive reads); a locked source must be unlocked in the
// wizard first -- headless refuses it plainly, never as an empty success.
// ---------------------------------------------------------------------------
namespace {

// kProfileMountedBackupTimeoutMs / kProfileCopyTimeoutMs /
// kProfileResultListCap are declared at the top of the profile block above,
// in this same anonymous namespace.

// prepareOfflineVolume(), findOfflineVolumeSource() and offlineProfileUser() lived here; they
// moved into OfflineProfileSource (prepareVolume, matchVolumeRequest, toUserProfile) so the
// wizard's offline page and this action run ONE mount lifecycle, not two that can drift.

// The refusal of a failed offline run, with the mount this attempt made taken back down. A
// release that could not be proven is named in the message: the technician must know the
// mount point is still on their PC.
AppActionResult offlineRefusalWithMount(const QString& refusal,
                                        std::optional<sak::OfflineVolumeMount>& mount) {
    if (mount.has_value()) {
        const auto released = mount->release();
        if (!released) {
            return {false,
                    QStringLiteral("%1 The mount could not be removed either: %2")
                        .arg(refusal, released.error()),
                    {}};
        }
    }
    return {false, QStringLiteral("backup_offline_profiles: %1").arg(refusal), {}};
}

// The profiles the run asked for (all included ones with no username list), turned into the
// worker's own user records.
QVector<sak::UserProfile> offlineUsersToBack(const QVector<sak::OfflineProfileEntry>& included,
                                             const QStringList& requested) {
    QVector<sak::UserProfile> users;
    for (const sak::OfflineProfileEntry& entry : included) {
        if (requested.isEmpty() || requested.contains(entry.folder_name, Qt::CaseInsensitive)) {
            users.append(sak::OfflineProfileSource::toUserProfile(entry));
        }
    }
    return users;
}

// Takes the mounted volume back down after the backup ran. Empty when the release was proven;
// the warning naming the leftover mount point when it was not.
QString offlineMountReleaseWarning(std::optional<sak::OfflineVolumeMount>& mount) {
    if (!mount.has_value()) {
        return {};
    }
    const QString mount_directory = mount->directory();
    const auto released = mount->release();
    if (released) {
        return {};
    }
    return QStringLiteral(
               "The offline mount '%1' could not be removed: %2. "
               "Remove it from an administrator prompt.")
        .arg(mount_directory, released.error());
}

// The result object an offline run reports: where the files came FROM (the offline machine,
// not this PC), who went in the run, and what was skipped with why.
QJsonObject offlineBackupResultData(const sak::OfflineVolumeSource& source,
                                    const QString& destination,
                                    const QVector<sak::UserProfile>& users,
                                    const sak::BackupManifest& final_manifest,
                                    const QStringList& warnings) {
    QJsonObject data;
    data.insert(QStringLiteral("source_machine"), source.computer_name);
    data.insert(QStringLiteral("source_volume"), source.volume_name);
    data.insert(QStringLiteral("destination_directory"), destination);
    data.insert(QStringLiteral("usernames"),
                jsonStringArrayCapped(profileUserNames(users), kProfileResultListCap));
    data.insert(QStringLiteral("skipped"),
                jsonStringArrayCapped(offlineSkipWarnings(source.profiles), kProfileResultListCap));
    data.insert(QStringLiteral("hive_warning"), source.hive_error);
    data.insert(QStringLiteral("total_backup_size_bytes"), final_manifest.total_backup_size_bytes);
    data.insert(QStringLiteral("warnings"), jsonStringArrayCapped(warnings, kProfileResultListCap));
    return data;
}

// The limit of this version, named at the point the run would have hit it.
QString offlineNoLocalProfilesRefusal(const sak::OfflineVolumeSource& source) {
    return QStringLiteral(
               "'%1' has no rescuable LOCAL profiles. Domain and Entra ID profiles, "
               "and any whose local ownership could not be proven, are listed but skipped.")
        .arg(source.display_name);
}

// The profiles the scan marked for backup, so the name filter sees only real candidates.
QVector<sak::OfflineProfileEntry> includedOfflineProfiles(const sak::OfflineVolumeSource& source) {
    QVector<sak::OfflineProfileEntry> included;
    for (const sak::OfflineProfileEntry& entry : source.profiles) {
        if (entry.included) {
            included.append(entry);
        }
    }
    return included;
}

// The run's own result fields plus the offline-specific ones; the offline fields are
// names the worker never writes, so nothing overwrites a worker value.
QJsonObject withOfflineFields(QJsonObject data, const QJsonObject& offline) {
    for (auto it = offline.cbegin(); it != offline.cend(); ++it) {
        data.insert(it.key(), it.value());
    }
    return data;
}

AppActionResult backupOfflineProfiles(const QJsonObject& args,
                                      const AppActionCancelCheck& should_cancel) {
    const QString destination =
        args.value(QStringLiteral("destination_directory")).toString().trimmed();
    if (const auto refusal = validateSaveOutputDir(destination,
                                                   QStringLiteral("destination_directory"))) {
        return *refusal;
    }
    if (const auto refusal = validateBackupOptions(args)) {
        return *refusal;
    }

    auto prep = sak::OfflineProfileSource::prepareVolume(
        args.value(QStringLiteral("source_volume")).toString(),
        QStringLiteral("backup_offline_profiles"),
        sak::ElevationManager::isElevated());
    if (!prep) {
        return {false, prep.error(), {}};
    }
    const sak::OfflineVolumeSource& source = prep->source;

    const QStringList requested = stringListArg(args, QStringLiteral("usernames"));
    // Matched against every listed folder, so a skipped one is refused with its own reason.
    if (const auto refusal = filterProfilesByName<sak::OfflineProfileEntry>(
            source.profiles,
            requested,
            [](const sak::OfflineProfileEntry& entry) { return entry.folder_name; },
            [](const sak::OfflineProfileEntry& entry) {
                return entry.included ? QString() : entry.skip_reason;
            })) {
        return offlineRefusalWithMount(*refusal, prep->mount);
    }

    const QVector<sak::UserProfile> users = offlineUsersToBack(includedOfflineProfiles(source),
                                                               requested);
    if (users.isEmpty()) {
        return offlineRefusalWithMount(offlineNoLocalProfilesRefusal(source), prep->mount);
    }

    sak::BackupManifest manifest;
    manifest.version = QStringLiteral("1.0");
    manifest.source_machine = source.computer_name;
    manifest.offline_source = true;

    // A volume mounted into this run's temp folder is one more hop per file, so it gets the
    // longer bound the old prep carried here.
    const int timeout_ms = prep->mount.has_value() ? kProfileMountedBackupTimeoutMs
                                                   : kProfileCopyTimeoutMs;
    const sak::UserProfileBackupWorker::BackupOptions options = backupOptionsFromArgs(args);
    const ProfileBackupRun run =
        runBackupInvocation({users, destination, manifest, options, timeout_ms, should_cancel});

    QStringList warnings = run.warnings;
    if (const QString release_warning = offlineMountReleaseWarning(prep->mount);
        !release_warning.isEmpty()) {
        warnings.append(release_warning);
    }

    const QJsonObject offline =
        offlineBackupResultData(source, destination, users, run.manifest, warnings);
    return {run.result.success, run.result.message, withOfflineFields(run.result.data, offline)};
}

}  // namespace

// ---------------------------------------------------------------------------
// restore_user_profiles: drive UserProfileRestoreWorker from a backup folder.
// NTUSER.DAT is not part of any backup, so a restore puts FILES and settings
// data back and never rewrites the destination's registry hive.
// ---------------------------------------------------------------------------
namespace {

QString resolveManifestPath(const QString& given, QString& refusal) {
    const QString path = given.trimmed();
    if (path.isEmpty()) {
        refusal = QStringLiteral("restore_user_profiles requires 'backup_path'");
        return {};
    }
    const QFileInfo info(path);
    if (info.isFile() && info.fileName() == QStringLiteral("manifest.json")) {
        return info.absoluteFilePath();
    }
    if (info.isDir()) {
        return QDir(path).filePath(QStringLiteral("manifest.json"));
    }
    refusal =
        QStringLiteral("'backup_path' must be a backup directory or its manifest.json file: %1")
            .arg(path);
    return {};
}

std::optional<AppActionResult> loadRestoreManifest(const QString& manifest_path,
                                                   sak::BackupManifest& manifest) {
    if (manifest_path.isEmpty() || pathReparseUnsafe(manifest_path)) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "Manifest is missing or sits on a symlink/junction: %1")
                                   .arg(manifest_path),
                               {}};
    }
    manifest = sak::BackupManifest::loadFromFile(manifest_path);
    if (manifest.version.isEmpty()) {
        return AppActionResult{
            false, QStringLiteral("Could not read the backup manifest: %1").arg(manifest_path), {}};
    }
    if (!manifest.verifyManifestChecksum()) {
        return AppActionResult{false,
                               QStringLiteral("The backup manifest checksum does not match; the "
                                              "backup is corrupted and the restore refused"),
                               {}};
    }
    if (manifest.backup_type != QStringLiteral("user_profiles")) {
        return AppActionResult{false,
                               QStringLiteral("This backup is not a user-profile backup"),
                               {}};
    }
    if (manifest.users.isEmpty()) {
        return AppActionResult{false, QStringLiteral("This backup holds no users"), {}};
    }
    return std::nullopt;
}

std::optional<AppActionResult> buildRestoreMappings(const sak::BackupManifest& manifest,
                                                    const QJsonArray& requested,
                                                    QVector<sak::UserMapping>& mappings) {
    // A mapping for a user this backup does not hold is a typo or the wrong backup; restoring
    // the others under their own names instead would not be what was asked.
    for (const QJsonValue& value : requested) {
        const QString wanted = value.toObject().value(QStringLiteral("source_username")).toString();
        const bool held = std::any_of(
            manifest.users.cbegin(), manifest.users.cend(), [&](const sak::BackupUserData& user) {
                return user.username.compare(wanted, Qt::CaseInsensitive) == 0;
            });
        if (!held) {
            return AppActionResult{
                false, QStringLiteral("This backup holds no user '%1' to restore").arg(wanted), {}};
        }
    }
    for (const sak::BackupUserData& user : manifest.users) {
        sak::UserMapping mapping;
        mapping.source_username = user.username;
        mapping.source_sid = user.sid;
        QString dest_name = user.username;
        QString mode_name;
        for (const QJsonValue& value : requested) {
            const QJsonObject obj = value.toObject();
            if (obj.value(QStringLiteral("source_username"))
                    .toString()
                    .compare(user.username, Qt::CaseInsensitive) == 0) {
                dest_name = obj.value(QStringLiteral("destination_username")).toString().trimmed();
                if (dest_name.isEmpty()) {
                    dest_name = user.username;
                }
                mode_name = obj.value(QStringLiteral("mode")).toString();
                break;
            }
        }
        const auto mode = mergeModeFromArg(QJsonObject{{QStringLiteral("mode"), mode_name}});
        if (!mode) {
            return AppActionResult{
                false, QStringLiteral("Unknown restore mode for '%1'").arg(user.username), {}};
        }
        mapping.mode = *mode;
        mapping.destination_username = dest_name;
        if (mapping.mode != sak::MergeMode::CreateNewUser) {
            const QString profile = WindowsUserScanner::getProfilePath(dest_name);
            if (profile.isEmpty()) {
                return AppActionResult{false,
                                       QStringLiteral(
                                           "'%1' is not a local account on this PC. Restore to an "
                                           "existing account or use mode 'create_new_user' (a new "
                                           "profile folder; no Windows account is created).")
                                           .arg(dest_name),
                                       {}};
            }
            mapping.destination_sid = WindowsUserScanner::getUserSID(dest_name);
        }
        mappings.append(mapping);
    }
    return std::nullopt;
}

std::optional<AppActionResult> parseRestoreArgs(
    const QJsonObject& args,
    const sak::BackupManifest& manifest,
    sak::UserProfileRestoreWorker::RestoreConfig& config) {
    if (const auto refusal = boolArgRefusal(args, QStringLiteral("verify"))) {
        return refusal;
    }
    const auto conflict = conflictModeFromArg(args);
    const auto perm = permissionModeFromArg(args,
                                            QStringLiteral("permission_mode"),
                                            sak::PermissionMode::StripAll);
    if (!conflict || !perm) {
        return AppActionResult{false,
                               QStringLiteral("Unknown 'conflict_mode' or 'permission_mode'"),
                               {}};
    }
    config.conflict_mode = *conflict;
    config.perm_mode = *perm;
    config.verify = args.value(QStringLiteral("verify")).toBool(false);
    config.password = args.value(QStringLiteral("password")).toString();
    if (manifest.encrypted && config.password.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("This backup is encrypted; 'password' is required"),
                               {}};
    }
    return std::nullopt;
}

// The whole restore request, bundled the same way the backup one is; every reference is read
// inside the synchronous runRestoreInvocation below.
struct ProfileRestoreRequest {
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const QString& manifest_path;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const sak::BackupManifest& manifest;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const QVector<sak::UserMapping>& mappings;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const sak::UserProfileRestoreWorker::RestoreConfig& config;
    // cppcheck-suppress uninitMemberVarNoCtor ; reference member, always bound
    const AppActionCancelCheck& should_cancel;
};

// Drive UserProfileRestoreWorker to its terminal restoreComplete through the certified async
// bridge. The counters come from the worker's own progress signals; a run that stopped early
// simply has fewer of them, which is what the worker says.
struct ProfileRestoreRun {
    AppActionResult result;
    QStringList warnings;
    qint64 bytes_restored = 0;
    qint64 bytes_total = 0;
    int files_errored = 0;
    int network_not_applied = 0;
};

ProfileRestoreRun runRestoreInvocation(const ProfileRestoreRequest& request) {
    const QString backup_dir = QFileInfo(request.manifest_path).absolutePath();
    UserProfileRestoreWorker worker;
    ProfileRestoreRun run;
    AsyncActionInvocation inv(kProfileCopyTimeoutMs, request.should_cancel);
    inv.setStopRequest([&worker]() { worker.cancel(); });
    QObject::connect(&worker,
                     &UserProfileRestoreWorker::overallProgress,
                     inv.context(),
                     [&run](int, int, qint64 copied, qint64 total) {
                         run.bytes_restored = copied;
                         run.bytes_total = total;
                     });
    QObject::connect(&worker,
                     &UserProfileRestoreWorker::restoreRanToEnd,
                     inv.context(),
                     [&run](int errored, int network) {
                         run.files_errored = errored;
                         run.network_not_applied = network;
                     });
    QObject::connect(&worker,
                     &UserProfileRestoreWorker::restoreComplete,
                     inv.context(),
                     [&inv](bool success, const QString& message) {
                         inv.finish({success, message, {}});
                     });
    QObject::connect(&worker,
                     &UserProfileRestoreWorker::logMessage,
                     inv.context(),
                     [&run](const QString& message, bool is_warning) {
                         if (is_warning && run.warnings.size() < kProfileResultListCap) {
                             run.warnings.append(message);
                         }
                     });
    if (!worker.startRestore(backup_dir, request.manifest, request.mappings, request.config, {})) {
        run.result = {false,
                      QStringLiteral("The restore did not start (encrypted without a password)"),
                      {}};
        return run;
    }
    run.result = inv.run([]() {});
    worker.cancel();
    return run;
}

AppActionResult restoreUserProfiles(const QJsonObject& args,
                                    const AppActionCancelCheck& should_cancel) {
    QString path_refusal;
    const QString manifest_path =
        resolveManifestPath(args.value(QStringLiteral("backup_path")).toString(), path_refusal);
    if (!path_refusal.isEmpty()) {
        return {false, path_refusal, {}};
    }
    sak::BackupManifest manifest;
    if (const auto refusal = loadRestoreManifest(manifest_path, manifest)) {
        return *refusal;
    }
    QVector<sak::UserMapping> mappings;
    if (const auto refusal = buildRestoreMappings(
            manifest, args.value(QStringLiteral("mappings")).toArray(), mappings)) {
        return *refusal;
    }
    sak::UserProfileRestoreWorker::RestoreConfig config;
    if (const auto refusal = parseRestoreArgs(args, manifest, config)) {
        return *refusal;
    }

    const ProfileRestoreRun run =
        runRestoreInvocation({manifest_path, manifest, mappings, config, should_cancel});

    QJsonObject data = run.result.data;
    data.insert(QStringLiteral("backup_path"), QFileInfo(manifest_path).absolutePath());
    data.insert(QStringLiteral("bytes_restored"), run.bytes_restored);
    data.insert(QStringLiteral("total_bytes"), run.bytes_total);
    data.insert(QStringLiteral("files_errored"), run.files_errored);
    data.insert(QStringLiteral("network_not_applied"), run.network_not_applied);
    data.insert(QStringLiteral("warnings"),
                jsonStringArrayCapped(run.warnings, kProfileResultListCap));
    return {run.result.success, run.result.message, data};
}

}  // namespace

QJsonObject restoreRecoverableParamsSchema() {
    QJsonObject int_prop{{QStringLiteral("type"), QStringLiteral("integer")}};
    QJsonObject candidate_props{
        {QStringLiteral("offset_bytes"), int_prop},
        {QStringLiteral("size_bytes"), int_prop},
        {QStringLiteral("extension"),
         stringProp(QStringLiteral("Output file extension (letters/digits only; sanitized)"))}};
    QJsonObject candidate_item{{QStringLiteral("type"), QStringLiteral("object")},
                               {QStringLiteral("properties"), candidate_props},
                               {QStringLiteral("required"),
                                QJsonArray{QStringLiteral("offset_bytes"),
                                           QStringLiteral("size_bytes")}},
                               {QStringLiteral("additionalProperties"), false}};
    QJsonObject candidates_prop{
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("items"), candidate_item},
        {QStringLiteral("description"),
         QStringLiteral(
             "Files to recover (from imaging.scan_recoverable): offset_bytes + size_bytes "
             "locate each file's bytes in the image")}};
    QJsonObject properties{
        {QStringLiteral("image_path"),
         stringProp(QStringLiteral(
             "Absolute path to the offline disk-image FILE to recover from (opened read-only)"))},
        {QStringLiteral("destination_directory"),
         stringProp(QStringLiteral("Existing directory to write recovered files into"))},
        {QStringLiteral("candidates"), candidates_prop}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("image_path"),
                                   QStringLiteral("destination_directory"),
                                   QStringLiteral("candidates")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Base descriptor for a mutating op: read_only=false, mutating=true, and both
// destructive and requires_admin default false. A caller sets params_schema and,
// for a destructive or admin op, flips those flags on the returned descriptor.
AppActionDescriptor mutatingDescriptor(const QString& id,
                                       const QString& title,
                                       const QString& description,
                                       const QString& category) {
    AppActionDescriptor descriptor;
    descriptor.id = id;
    descriptor.title = title;
    descriptor.description = description;
    descriptor.category = category;
    descriptor.read_only = false;
    descriptor.mutating = true;
    descriptor.destructive = false;
    descriptor.requires_admin = false;
    return descriptor;
}

namespace {

QJsonObject profileBoolProp(const QString& description) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("boolean")},
                       {QStringLiteral("description"), description}};
}

QJsonObject profileStringEnumProp(const QString& description, const QJsonArray& allowed) {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                       {QStringLiteral("description"), description},
                       {QStringLiteral("enum"), allowed}};
}

// The options every profile backup accepts, shared so the live and offline
// schemas cannot drift apart.
QJsonObject backupProfileOptionProps() {
    return QJsonObject{
        {QStringLiteral("usernames"),
         QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                     {QStringLiteral("items"), stringProp(QStringLiteral("Username to include"))},
                     {QStringLiteral("description"),
                      QStringLiteral("Usernames to include; empty includes every profile")}}},
        {QStringLiteral("compress"),
         profileBoolProp(QStringLiteral("Compress each stored file (zlib). Default false"))},
        {QStringLiteral("encrypt"),
         profileBoolProp(
             QStringLiteral("Encrypt each stored file (AES-256); requires 'password'"))},
        {QStringLiteral("password"),
         stringProp(QStringLiteral("Encryption password; required when encrypt is true"))},
        {QStringLiteral("verify"),
         profileBoolProp(QStringLiteral("Re-read each stored file and check it matches"))},
        {QStringLiteral("permission_mode"),
         profileStringEnumProp(QStringLiteral("Stored-file permissions; preserve_original and "
                                              "assign_to_destination need administrator rights"),
                               QJsonArray{QStringLiteral("strip_all"),
                                          QStringLiteral("preserve_original"),
                                          QStringLiteral("assign_to_destination")})}};
}

QJsonObject mergeJsonProps(QJsonObject base, const QJsonObject& extra) {
    for (const auto& key : extra.keys()) {
        base.insert(key, extra.value(key));
    }
    return base;
}

}  // namespace

QJsonObject backupUserProfilesParamsSchema() {
    QJsonObject properties = mergeJsonProps(
        backupProfileOptionProps(),
        QJsonObject{{QStringLiteral("destination_directory"),
                     stringProp(QStringLiteral("Existing directory to write the backup "
                                               "folder into"))}});
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("destination_directory")}},
                       {QStringLiteral("additionalProperties"), false}};
}

QJsonObject backupOfflineProfilesParamsSchema() {
    QJsonObject properties = mergeJsonProps(
        backupProfileOptionProps(),
        QJsonObject{
            {QStringLiteral("destination_directory"),
             stringProp(QStringLiteral("Existing directory to write the backup folder into"))},
            {QStringLiteral("source_volume"),
             stringProp(
                 QStringLiteral("The offline Windows installation: volume GUID path, drive letter, "
                                "volume label or GUID tail (from the offline scan list)"))}});
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("source_volume"),
                                   QStringLiteral("destination_directory")}},
                       {QStringLiteral("additionalProperties"), false}};
}

QJsonObject restoreUserProfilesParamsSchema() {
    QJsonObject mapping_item{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"),
         QJsonObject{{QStringLiteral("source_username"),
                      stringProp(QStringLiteral("Username as stored in the backup"))},
                     {QStringLiteral("destination_username"),
                      stringProp(QStringLiteral("Existing local account on this PC; defaults to "
                                                "the source name"))},
                     {QStringLiteral("mode"),
                      profileStringEnumProp(QStringLiteral("How to pair with the destination"),
                                            QJsonArray{QStringLiteral("merge_into_destination"),
                                                       QStringLiteral("replace_destination"),
                                                       QStringLiteral("create_new_user")})}}},
        {QStringLiteral("additionalProperties"), false}};
    QJsonObject properties{
        {QStringLiteral("backup_path"),
         stringProp(QStringLiteral("Backup directory or its manifest.json file"))},
        {QStringLiteral("mappings"),
         QJsonObject{{QStringLiteral("type"), QStringLiteral("array")},
                     {QStringLiteral("items"), mapping_item},
                     {QStringLiteral("description"),
                      QStringLiteral("Source-to-destination pairings; empty restores every "
                                     "stored user onto an account of the same name")}}},
        {QStringLiteral("password"),
         stringProp(QStringLiteral("Password for an encrypted backup"))},
        {QStringLiteral("conflict_mode"),
         profileStringEnumProp(QStringLiteral("What to do when a file already exists"),
                               QJsonArray{QStringLiteral("skip_duplicate"),
                                          QStringLiteral("rename_with_suffix"),
                                          QStringLiteral("keep_newer"),
                                          QStringLiteral("keep_larger")})},
        {QStringLiteral("permission_mode"),
         profileStringEnumProp(QStringLiteral(
                                   "Permissions on restored files; preserve_original "
                                   "and assign_to_destination need administrator rights"),
                               QJsonArray{QStringLiteral("strip_all"),
                                          QStringLiteral("preserve_original"),
                                          QStringLiteral("assign_to_destination")})},
        {QStringLiteral("verify"),
         profileBoolProp(QStringLiteral("Re-read each restored file and check it matches"))}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"), QJsonArray{QStringLiteral("backup_path")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// ---------------------------------------------------------------------------
// partition.apply_operation: apply ONE partition-layout operation to a disk.
// ---------------------------------------------------------------------------

// A partition op can legitimately run for up to the executor's own per-op ceiling
// (kPartitionLongTaskTimeoutSeconds). Set the outer bridge timeout just above that so it never
// preempts a legitimate long op -- the executor's own timeout ends the op first; this only fires
// if the executor itself wedges.
constexpr int kApplyTimeoutMarginSeconds = 300;
constexpr int kApplyTimeoutMs = (kPartitionLongTaskTimeoutSeconds + kApplyTimeoutMarginSeconds) *
                                sak::kMillisecondsPerSecond;
static_assert(kApplyTimeoutMs / sak::kMillisecondsPerSecond > kPartitionLongTaskTimeoutSeconds,
              "the assistant must not cancel a job the executor still allows");

QJsonObject serializeApplyStep(const PartitionExecutionStep& step) {
    QJsonObject obj{{QStringLiteral("summary"), step.summary},
                    {QStringLiteral("success"), step.success},
                    {QStringLiteral("skipped"), step.skipped}};
    if (!step.error_message.isEmpty()) {
        obj.insert(QStringLiteral("error"), step.error_message);
    }
    if (step.may_still_run_in_windows) {
        obj.insert(QStringLiteral("may_still_run_in_windows"), true);
    }
    if (step.cancelled) {
        obj.insert(QStringLiteral("cancelled"), true);
    }
    if (!step.stop_cleanup_removed.isEmpty()) {
        obj.insert(QStringLiteral("stop_cleanup_removed"),
                   QJsonArray::fromStringList(step.stop_cleanup_removed));
    }
    if (!step.stop_cleanup_not_removed.isEmpty()) {
        obj.insert(QStringLiteral("stop_cleanup_not_removed"),
                   QJsonArray::fromStringList(step.stop_cleanup_not_removed));
    }
    // A dry run performs no I/O; it puts the script it WOULD run into stdout_text.
    // Surface that (capped) so the model can inspect the plan.
    if (step.skipped && !step.stdout_text.isEmpty()) {
        QString preview = step.stdout_text;
        if (preview.size() > kPartitionReportOutputPreviewChars) {
            preview = preview.left(kPartitionReportOutputPreviewChars) + QStringLiteral("...");
        }
        obj.insert(QStringLiteral("script_preview"), preview);
    }
    return obj;
}

QJsonObject serializeApplyResult(const PartitionExecutionResult& result) {
    QJsonArray steps;
    for (const PartitionExecutionStep& step : result.steps) {
        steps.append(serializeApplyStep(step));
    }
    return QJsonObject{{QStringLiteral("success"), result.success},
                       {QStringLiteral("dry_run"), result.dry_run},
                       {QStringLiteral("cancelled"), result.cancelled},
                       {QStringLiteral("message"), result.message},
                       {QStringLiteral("steps"), steps}};
}

// Validate the numeric args + require confirm_layout_hash. Returns an error result to
// return verbatim, or nullopt when everything is well-formed. Split out to keep
// applyPartitionOperation within the cyclomatic-complexity budget.
// Validate ONE optional byte-count field. Present => it must be a JSON number that is finite,
// non-negative, and integral. A wrong-typed (string/bool/object/null) or fractional/NaN/inf value
// is REFUSED here rather than silently coerced to 0 or truncated by a later toDouble() -- a
// mistyped size on a destructive partition op must fail closed, not become a zero-byte operation.
std::optional<AppActionResult> partitionByteFieldError(const QJsonObject& args, const char* key) {
    const QString name = QString::fromLatin1(key);
    if (!args.contains(name)) {
        return std::nullopt;
    }
    const QJsonValue value = args.value(name);
    if (!value.isDouble()) {
        return AppActionResult{false, QStringLiteral("%1 must be a number of bytes").arg(name), {}};
    }
    const double bytes = value.toDouble();
    if (!(bytes >= 0.0) || std::isinf(bytes) || std::floor(bytes) != bytes) {
        return AppActionResult{
            false,
            QStringLiteral("%1 must be a finite, non-negative, whole number of bytes").arg(name),
            {}};
    }
    return std::nullopt;
}

std::optional<AppActionResult> nonNegativeByteArgsError(const QJsonObject& args) {
    for (const char* key : {"offset_bytes", "size_bytes"}) {
        if (std::optional<AppActionResult> error = partitionByteFieldError(args, key)) {
            return error;
        }
    }
    return std::nullopt;
}

// Validate the payload / confirm_layout_hash / dry_run gate arguments. payload (when present) must
// be a JSON object -- a wrong type must NOT coerce to an empty {} that silently drops every
// operation field. confirm_layout_hash is required (drift guard). dry_run (when present) must be a
// real boolean: a present-but-non-bool value read as false via toBool would silently escalate a
// plan-only request into a destructive apply. Split out to keep validatePartitionApplyArgs within
// the cyclomatic-complexity budget.
std::optional<AppActionResult> partitionApplyGateArgsError(const QJsonObject& args) {
    if (args.contains(QStringLiteral("payload")) &&
        !args.value(QStringLiteral("payload")).isObject()) {
        return AppActionResult{false,
                               QStringLiteral("payload must be an object of operation fields"),
                               {}};
    }
    if (args.value(QStringLiteral("confirm_layout_hash")).toString().trimmed().isEmpty()) {
        return AppActionResult{
            false,
            QStringLiteral("apply_operation requires 'confirm_layout_hash' (the layout_hash from a "
                           "prior list_inventory/preview_operation, to detect layout drift)"),
            {}};
    }
    if (args.contains(QStringLiteral("dry_run")) &&
        !args.value(QStringLiteral("dry_run")).isBool()) {
        return AppActionResult{false,
                               QStringLiteral("dry_run must be a boolean (true or false)"),
                               {}};
    }
    return std::nullopt;
}

// A Stop that landed while Windows was carrying out a step on its own did not stop that step:
// the result says the step may still be running in Windows, not that the apply was cancelled.
AppActionResult cancelledApplyResult(const PartitionExecutionResult& result) {
    // The same holds for a cleanup after the stop: what it removed, and what it could not.
    const bool worth_reporting =
        std::ranges::any_of(result.steps, [](const PartitionExecutionStep& step) {
            return step.may_still_run_in_windows || !step.stop_cleanup_removed.isEmpty() ||
                   !step.stop_cleanup_not_removed.isEmpty();
        });
    if (!worth_reporting) {
        return {false, QStringLiteral("Partition apply was cancelled"), {}};
    }
    return {false, result.message, serializeApplyResult(result)};
}

AppActionResult applyResultFromExecution(const PartitionExecutionResult& result,
                                         PartitionOperationType type,
                                         const QString& description,
                                         bool dry_run) {
    // A batch a cancel stopped did not fail, and says what it is, as the worker's cancel does.
    if (result.cancelled) {
        return cancelledApplyResult(result);
    }
    const QString verb = dry_run ? QStringLiteral("Dry-run") : QStringLiteral("Apply");
    const QString message = QStringLiteral("%1 of %2 on %3: %4")
                                .arg(verb)
                                .arg(toDisplayString(type))
                                .arg(description)
                                .arg(result.success ? QStringLiteral("OK")
                                                    : QStringLiteral("FAILED"));
    return {result.success, message, serializeApplyResult(result)};
}

// Validate the op against the safety validator, then run it on a WORKER THREAD via the
// AsyncActionInvocation bridge (the certified flash-path lifetime). Running the blocking,
// possibly-ELEVATED PartitionExecutor off the tool worker thread keeps it cancellable
// (worker.cancelExecution -> PartitionExecutor::cancel) and bounds teardown (its WorkerPtr
// joins within the stop deadline or retains the worker until it finishes; it is never
// terminated). A dry run performs no I/O and never elevates; use_elevation is true only for a
// real apply.
AppActionResult runApplyOperation(const ParsedPartitionOp& parsed,
                                  const QJsonObject& args,
                                  const PartitionApplyResolution& target,
                                  const PartitionInventory& inventory,
                                  const AppActionCancelCheck& should_cancel) {
    // dry_run is validated as a boolean by validatePartitionApplyArgs before this runs.
    const bool dry_run = args.value(QStringLiteral("dry_run")).toBool(false);
    const int disk_number = args.value(QStringLiteral("disk_number")).toInt(-1);
    const PartitionTarget pt =
        buildPartitionOpTarget(args, static_cast<uint32_t>(disk_number), parsed.kind);
    // The model states intent; what only the app may set (tool routing, the raw path, the
    // confirmation the person gave in the app's own dialog) the app derives.
    const auto requested = assistantPartitionOperation(
        parsed.type, pt, args.value(QStringLiteral("payload")).toObject(), inventory);
    if (!requested) {
        return {false, requested.error(), {}};
    }
    const PartitionOperation& op = *requested;

    // Independent of the OS-disk guard: refuse an op the safety validator blocks (the
    // same rules preview_operation reports), so a knowingly-invalid or
    // protected-partition op never reaches the executor.
    const PartitionSafetyValidator validator;
    const PartitionValidationResult validation = validator.validate(inventory, op);
    if (!validation.allowed()) {
        return {false,
                QStringLiteral("Operation is blocked by the safety validator: %1")
                    .arg(validation.blockers.join(QStringLiteral("; "))),
                {}};
    }

    // worker declared BEFORE inv so it is destroyed AFTER inv: by the time the worker
    // destructor joins the thread, inv.context() is already gone, so a late finished()
    // is dropped rather than delivered to a dangling bridge.
    const PartitionOperationType type = parsed.type;
    const QString description = target.description;
    const sak::WorkerPtr<PartitionApplyWorker> owned_worker = sak::makeWorker<PartitionApplyWorker>(
        QVector<PartitionOperation>{op}, dry_run, /*use_elevation=*/!dry_run);
    PartitionApplyWorker& worker = *owned_worker;
    AsyncActionInvocation inv(kApplyTimeoutMs, should_cancel);
    inv.setStopRequest([&worker]() { worker.cancelExecution(); });
    QObject::connect(&worker,
                     &WorkerBase::finished,
                     inv.context(),
                     [&inv, &worker, type, description, dry_run]() {
                         inv.finish(
                             applyResultFromExecution(worker.result(), type, description, dry_run));
                     });
    QObject::connect(&worker,
                     &WorkerBase::failed,
                     inv.context(),
                     [&inv](int, const QString& error) { inv.finish({false, error, {}}); });
    QObject::connect(&worker, &WorkerBase::cancelled, inv.context(), [&inv, &worker]() {
        inv.finish(cancelledApplyResult(worker.result()));
    });

    // worker.start() (QThread::start) returns void; an OS thread-creation failure only logs
    // and never runs execute(), so no signal fires and inv.run() falls back to its timeout.
    // Accepted (matches the organizer/search worker path): a launch failure needs thread
    // exhaustion and merely delays the failure result rather than misreporting it.
    const AppActionResult result = inv.run([&worker]() { worker.start(); });
    worker.cancelExecution();  // cooperative cancel on timeout/teardown before the release joins
    return result;
}

AppActionResult applyPartitionOperation(const QJsonObject& args,
                                        const AppActionCancelCheck& should_cancel) {
    const QString type_name = args.value(QStringLiteral("operation")).toString().trimmed();
    const std::optional<ParsedPartitionOp> parsed = parsePartitionOpType(type_name);
    if (!parsed) {
        return {false,
                QStringLiteral("Unsupported or missing operation '%1'. Supported: %2")
                    .arg(type_name, supportedPartitionOpTypes()),
                {}};
    }
    if (const std::optional<AppActionResult> error = validatePartitionApplyArgs(args)) {
        return *error;
    }
    const int disk_number = args.value(QStringLiteral("disk_number")).toInt(-1);
    const QString confirm_hash =
        args.value(QStringLiteral("confirm_layout_hash")).toString().trimmed();

    // Authoritative synchronous inventory (no elevation). The guard refuses a degraded
    // scan, a drifted layout, a missing disk, and the OS/dynamic/read-only disk BEFORE
    // anything is written. The catastrophic gate has already forced a human confirm.
    const PartitionInventory inventory = StorageInventoryWorker::scanCurrentSystem(false);
    const PartitionApplyResolution target =
        resolvePartitionApplyTarget(inventory, disk_number, confirm_hash);
    if (!target.ok) {
        return target.error;
    }
    return runApplyOperation(*parsed, args, target, inventory, should_cancel);
}

QJsonObject applyParamsSchema() {
    const auto intProp = [](const QString& description) {
        return QJsonObject{{QStringLiteral("type"), QStringLiteral("integer")},
                           {QStringLiteral("description"), description}};
    };
    QJsonObject payload_prop{{QStringLiteral("type"), QStringLiteral("object")},
                             {QStringLiteral("description"),
                              partitionOperationPayloadDescription()},
                             {QStringLiteral("additionalProperties"), true}};
    QJsonObject dry_prop{
        {QStringLiteral("type"), QStringLiteral("boolean")},
        {QStringLiteral("description"),
         QStringLiteral("If true, return the exact script this operation WOULD run WITHOUT "
                        "elevating or writing (plan only). If false (default), apply it for real "
                        "(elevated, ERASES data) once the human confirm is granted.")}};
    QJsonObject properties{
        {QStringLiteral("operation"),
         stringProp(QStringLiteral("Operation to apply (one of: ") + supportedPartitionOpTypes() +
                    QStringLiteral(")"))},
        {QStringLiteral("disk_number"),
         intProp(
             QStringLiteral("Target disk number (from list_inventory). The OS/system, "
                            "dynamic/Storage-Spaces, and read-only disks are always refused."))},
        {QStringLiteral("partition_number"),
         intProp(QStringLiteral("Target partition number (1-based) for a partition-scoped op"))},
        {QStringLiteral("offset_bytes"),
         intProp(QStringLiteral("Byte offset of the unallocated region for a create"))},
        {QStringLiteral("size_bytes"), intProp(QStringLiteral("Size in bytes where applicable"))},
        {QStringLiteral("payload"), payload_prop},
        {QStringLiteral("confirm_layout_hash"),
         stringProp(QStringLiteral("The layout_hash observed from a prior list_inventory or "
                                   "preview_operation; the apply is REFUSED if the disk layout "
                                   "changed since (drift guard)"))},
        {QStringLiteral("dry_run"), dry_prop}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("operation"),
                                   QStringLiteral("disk_number"),
                                   QStringLiteral("confirm_layout_hash")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// ---------------------------------------------------------------------------
// software.uninstall_uwp_app / software.uninstall_program: remove an installed
// Store/UWP app or a Win32 program, silently.
// ---------------------------------------------------------------------------

// Outer bridge ceilings. Each is above the worker's own internal ceiling (UWP: a 60s
// PowerShell removal; Win32: a 20-min silent native uninstall + a fast leftover scan), so it
// only fires if the worker itself fails to bound the run.
constexpr int kUwpUninstallTimeoutMs = 3 * 60 * 1000;
constexpr int kWin32UninstallTimeoutMs = 22 * 60 * 1000;

QJsonObject uninstallProgramParamsSchema(const QString& name_description) {
    QJsonObject name_prop{{QStringLiteral("type"), QStringLiteral("string")},
                          {QStringLiteral("description"), name_description}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"),
                        QJsonObject{{QStringLiteral("program_name"), name_prop}}},
                       {QStringLiteral("required"), QJsonArray{QStringLiteral("program_name")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Drive a prepared UninstallWorker to completion with a hard timeout and a real cancel, then
// map the terminal signal to a tool result. uninstallComplete carries a result code (Success for
// the Standard/UWP paths this drives; Skipped for ForcedUninstall), so the ok==Success branch is
// real handling, not dead code; a failed removal returns unexpected -> WorkerBase::failed; a stop
// -> cancelled. The caller owns the worker through a WorkerPtr: after the stop request below, that
// owner joins it within the stop deadline, or reports the overrun and retains it until it finishes.
// It is never terminated mid-uninstall.
AppActionResult driveUninstallWorker(UninstallWorker& worker,
                                     const QString& name,
                                     int timeout_ms,
                                     const AppActionCancelCheck& should_cancel) {
    AsyncActionInvocation inv(timeout_ms, should_cancel);
    inv.setStopRequest([&worker]() { worker.requestStop(); });
    QObject::connect(&worker,
                     &UninstallWorker::uninstallComplete,
                     inv.context(),
                     [&inv, name](const UninstallReport& report) {
                         const bool ok = report.uninstallResult ==
                                         UninstallReport::UninstallResult::Success;
                         const QJsonObject data{
                             {QStringLiteral("program"), name},
                             {QStringLiteral("result"),
                              ok ? QStringLiteral("success") : QStringLiteral("failed")},
                             {QStringLiteral("leftovers_found"), report.foundLeftovers.size()}};
                         inv.finish({ok,
                                     ok ? QStringLiteral("Uninstalled '%1'").arg(name)
                                        : QStringLiteral("Uninstall of '%1' failed").arg(name),
                                     data});
                     });
    QObject::connect(
        &worker, &WorkerBase::failed, inv.context(), [&inv, name](int, const QString& error) {
            inv.finish(
                {false,
                 error.isEmpty() ? QStringLiteral("Uninstall of '%1' failed").arg(name) : error,
                 {}});
        });
    QObject::connect(&worker, &WorkerBase::cancelled, inv.context(), [&inv]() {
        inv.finish({false, QStringLiteral("Uninstall was cancelled"), {}});
    });

    const AppActionResult result = inv.run([&worker]() { worker.start(); });
    worker.requestStop();
    return result;
}

// Match the model-supplied display name against the SYSTEM's UWP package list and return the
// single authoritative match in @p out. Returns an error result (to return verbatim) on a
// failed scan or no/ambiguous match. The resolved ProgramInfo carries a system-sourced
// PackageFullName -- the model never supplies the value that reaches PowerShell.
std::optional<AppActionResult> resolveUwpProgram(const QString& name, ProgramInfo& out) {
    ProgramEnumerator enumerator;
    bool scan_ok = true;
    const QVector<ProgramInfo> packages = enumerator.enumerateUwpPackagesSync(scan_ok);
    if (!scan_ok) {
        return AppActionResult{false,
                               QStringLiteral("Could not enumerate installed Store/UWP apps "
                                              "(package scan failed); refusing to uninstall"),
                               {}};
    }
    QVector<ProgramInfo> matches;
    for (const ProgramInfo& program : packages) {
        if (program.displayName.compare(name, Qt::CaseInsensitive) == 0) {
            matches.append(program);
        }
    }
    if (matches.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("No installed Store/UWP app named '%1' (for a Win32 "
                                              "program use software.uninstall_program)")
                                   .arg(name),
                               {}};
    }
    if (matches.size() > 1) {
        return AppActionResult{false,
                               QStringLiteral("'%1' matches %2 installed packages; use a more "
                                              "specific name")
                                   .arg(name)
                                   .arg(matches.size()),
                               {}};
    }
    out = matches.first();
    if (!isSafePackageFullName(out.packageFullName)) {
        return AppActionResult{false,
                               QStringLiteral("The resolved package has no valid PackageFullName; "
                                              "cannot uninstall it safely"),
                               {}};
    }
    return std::nullopt;
}

// The name-matches from a raw registry list, reduced to what resolution needs: the set of
// DISTINCT silent uninstall commands (same-name entries double-registered across hives collapse
// here; genuinely different programs do not), a representative program, and whether the name hit
// a system component or existed at all.
struct Win32MatchSummary {
    QSet<QString> distinct_commands;
    ProgramInfo representative;
    bool saw_name = false;
    bool saw_system_component = false;
};

Win32MatchSummary collectWin32Matches(const QVector<ProgramInfo>& programs, const QString& name) {
    Win32MatchSummary summary;
    for (const ProgramInfo& program : programs) {
        if (program.displayName.compare(name, Qt::CaseInsensitive) != 0) {
            continue;
        }
        summary.saw_name = true;
        if (program.isSystemComponent) {
            summary.saw_system_component = true;  // hidden runtime/driver -- never silent-removed
            continue;
        }
        QString cmd;
        if (UninstallWorker::buildSilentUninstallCommand(program, cmd)) {
            summary.distinct_commands.insert(cmd);
            summary.representative = program;
        }
    }
    return summary;
}

// Resolve @p name against the SYSTEM's Win32 registry list. Enumerate + delegate to the pure
// core so the safety logic (system-component refusal, distinct-program ambiguity, interactive
// refusal) is unit-testable without a live registry.
std::optional<AppActionResult> resolveWin32Program(const QString& name, ProgramInfo& out) {
    ProgramEnumerator enumerator;
    return resolveWin32ProgramFromList(enumerator.enumerateRegistryProgramsSync(), name, out);
}

AppActionResult uninstallUwpApp(const QJsonObject& args,
                                const AppActionCancelCheck& should_cancel) {
    const QString name = args.value(QStringLiteral("program_name")).toString().trimmed();
    if (name.isEmpty()) {
        return {false, QStringLiteral("uninstall_uwp_app requires a 'program_name' argument"), {}};
    }
    ProgramInfo program;
    if (const std::optional<AppActionResult> error = resolveUwpProgram(name, program)) {
        return *error;
    }
    // UwpRemove mode: Remove-AppxPackage / -Provisioned is silent, bounded (60s), cancellable,
    // and early-returns BEFORE the leftover scan, so this ONLY removes the package (no cleanup).
    // createRestorePoint false: a Store app is reinstallable and a restore point needs admin.
    const sak::WorkerPtr<UninstallWorker> worker = sak::makeWorker<UninstallWorker>(
        program, UninstallWorker::Mode::UwpRemove, ScanLevel::Safe, false);
    return driveUninstallWorker(*worker, name, kUwpUninstallTimeoutMs, should_cancel);
}

AppActionResult uninstallWin32Program(const QJsonObject& args,
                                      const AppActionCancelCheck& should_cancel) {
    const QString name = args.value(QStringLiteral("program_name")).toString().trimmed();
    if (name.isEmpty()) {
        return {false, QStringLiteral("uninstall_program requires a 'program_name' argument"), {}};
    }
    ProgramInfo program;
    if (const std::optional<AppActionResult> error = resolveWin32Program(name, program)) {
        return *error;
    }
    // Standard mode + setHeadlessSilent: run the SILENT native uninstaller (quietUninstallString
    // or msiexec /qn, hard 20-min cap; interactive-only was already refused in resolve) then a
    // fast, REPORT-ONLY leftover scan (ScanLevel::Safe -- it never deletes; cleanup is a separate
    // step). createRestorePoint false: the gate offers a restore point (a worker one needs admin).
    //
    // ACCEPTED RESIDUALS (adversarial review, all bounded, none corrupting): (a) a publisher that
    // mislabels QuietUninstallString with an interactive command slips past the silent check and
    // pops UI until the 20-min cap kills its tree; (b) an MSI removal's real work runs in the
    // Installer service, so a timeout-kill of the msiexec client may report failure while the
    // service completes the removal; (c) exit code 3010 (reboot-required) is reported as success
    // without a reboot notice (the worker does not surface nativeExitCode). Interactive hang and
    // wrong-program/system-component removal are PREVENTED (resolve refuses them up front).
    const sak::WorkerPtr<UninstallWorker> worker = sak::makeWorker<UninstallWorker>(
        program, UninstallWorker::Mode::Standard, ScanLevel::Safe, false);
    worker->setHeadlessSilent(true);
    return driveUninstallWorker(*worker, name, kWin32UninstallTimeoutMs, should_cancel);
}

using AddMutatingActionFn = AppActionAdder;

// Register the software-management ops. Split out to keep registerMutatingAppActionsInto
// within the length budget as the op set grows.
// ---------------------------------------------------------------------------
// software.clean_leftovers: PERMANENTLY delete selected uninstall-leftover items.
// ---------------------------------------------------------------------------
// The mutating counterpart to software.scan_leftovers: drives CleanupWorker (the WORKER, not the
// AdvancedUninstallController, which persists prefs), which deletes files/folders, whole registry
// key trees, registry values, services (sc delete), scheduled tasks (schtasks /delete /f), and
// firewall rules (netsh ... delete rule). This is the technician's arbitrary-destruction surface,
// so it is gated CATASTROPHIC (a human confirms every item even in Unattended) AND every item is
// screened fail-closed by leftover_cleanup_guard.h before the worker is built -- an OS-critical /
// unrecoverable / injection target (HKLM\SYSTEM, a core service, the \Microsoft\Windows task tree,
// firewall name=all, the Windows dir, a drive/Program Files/Users root, a UNC/symlink path) is
// refused outright. Refusal is ALL-OR-NOTHING: any bad item blocks the whole batch, so a poisoned
// batch cannot smuggle a real deletion past a blocked one. The guard's empty-target rejections also
// satisfy CleanupWorker's Q_ASSERT(!x.isEmpty()) preconditions.

constexpr int kMaxCleanupItems = 500;
constexpr int kCleanupTimeoutMinutes = 10;
constexpr int kSecondsPerMinute = 60;
constexpr int kMillisecondsPerSecond = 1000;
// ceiling above many ~10s sc/schtasks/netsh calls
constexpr int kCleanupTimeoutMs = kCleanupTimeoutMinutes * kSecondsPerMinute *
                                  kMillisecondsPerSecond;

// Truncate a path/name to a bounded single line for reporting (clampLine is file-local to the
// read-only module; this is the mutating module's own small equivalent).
QString clampCleanupLine(const QString& value) {
    constexpr int kMaxCleanupLineChars = 400;
    QString line = value;
    line.replace(QLatin1Char('\n'), QLatin1Char(' ')).replace(QLatin1Char('\r'), QLatin1Char(' '));
    if (line.size() > kMaxCleanupLineChars) {
        line.truncate(kMaxCleanupLineChars);
        line += QStringLiteral("...");
    }
    return line;
}

std::optional<LeftoverItem::Type> leftoverTypeFromString(const QString& raw) {
    static const QMap<QString, LeftoverItem::Type> kMap = {
        {QStringLiteral("file"), LeftoverItem::Type::File},
        {QStringLiteral("folder"), LeftoverItem::Type::Folder},
        {QStringLiteral("registry_key"), LeftoverItem::Type::RegistryKey},
        {QStringLiteral("registry_value"), LeftoverItem::Type::RegistryValue},
        {QStringLiteral("service"), LeftoverItem::Type::Service},
        {QStringLiteral("scheduled_task"), LeftoverItem::Type::ScheduledTask},
        {QStringLiteral("firewall_rule"), LeftoverItem::Type::FirewallRule},
        {QStringLiteral("startup_entry"), LeftoverItem::Type::StartupEntry},
        {QStringLiteral("shell_extension"), LeftoverItem::Type::ShellExtension}};
    const auto it = kMap.constFind(raw.toLower());
    if (it == kMap.constEnd()) {
        return std::nullopt;
    }
    return *it;
}

// Parse + validate ONE model-supplied item and fill @p out. Returns a refusal reason (empty =
// allowed).
QString validateCleanupItem(const QJsonObject& obj, LeftoverItem& out) {
    const QString type_str = obj.value(QStringLiteral("type")).toString().trimmed();
    const std::optional<LeftoverItem::Type> type = leftoverTypeFromString(type_str);
    if (!type) {
        return QStringLiteral("unknown item type '%1'").arg(clampCleanupLine(type_str));
    }
    out.type = *type;
    out.path = obj.value(QStringLiteral("path")).toString().trimmed();
    // Do NOT trim the registry value name: a value name's leading/trailing spaces are significant,
    // so trimming could target a DIFFERENT value than the model named and the human confirmed. The
    // guard (registryValueDeletionRefusal) still rejects an all-whitespace name and screens
    // control/wildcard characters, so preserving the raw name opens no new risk while keeping the
    // deletion exact.
    out.registryValueName = obj.value(QStringLiteral("registry_value_name")).toString();
    out.selected = true;
    out.sizeBytes = 0;
    return cleanupItemRefusal(out);
}

// Accumulated CleanupWorker signal state: filled by the per-item, error, and summary slots; read
// once by the finished slot.
struct CleanupTally {
    int succeeded = 0;
    int failed = 0;
    QStringList recycle_fallback_paths;  // items PERMANENTLY deleted after the Recycle Bin failed
    QStringList errors;
    QMap<QString, QString> errors_by_path;
    QJsonArray per_item;
};

// Build the tool result from the accumulated tally. ok = no item outright FAILED. Exact failure
// reasons and recycle-to-permanent escalations remain explicit in structured output.
AppActionResult buildCleanupResult(int items_total, const CleanupTally& tally) {
    const bool ok = tally.failed == 0;
    const QJsonObject data{
        {QStringLiteral("items_total"), items_total},
        {QStringLiteral("succeeded"), tally.succeeded},
        {QStringLiteral("failed"), tally.failed},
        {QStringLiteral("error_count"), tally.errors.size()},
        {QStringLiteral("errors"), jsonStringArrayCapped(tally.errors, kMaxReportedListEntries)},
        {QStringLiteral("permanently_deleted_count"), tally.recycle_fallback_paths.size()},
        {QStringLiteral("permanently_deleted"),
         jsonStringArrayCapped(tally.recycle_fallback_paths, kMaxReportedListEntries)},
        {QStringLiteral("items"), tally.per_item}};
    QString message = ok ? QStringLiteral("Cleaned %1")
                               .arg(countOf(tally.succeeded,
                                            QStringLiteral("leftover item"),
                                            QStringLiteral("leftover items")))
                         : QStringLiteral("Cleaned %1; %2 failed")
                               .arg(itemsCount(tally.succeeded))
                               .arg(tally.failed);
    if (!tally.recycle_fallback_paths.isEmpty()) {
        // The Recycle Bin failed for these, so they were destroyed permanently despite recycle
        // mode. Surface it explicitly -- the recoverable-default contract was silently broken
        // otherwise.
        message +=
            QStringLiteral(" (PERMANENTLY deleted %1 that could NOT be sent to the Recycle Bin)")
                .arg(itemsCount(tally.recycle_fallback_paths.size()));
    }
    return {ok, message, data};
}

// Drive a prepared CleanupWorker to completion, accumulating its per-item/error/summary signals,
// and map the terminal signal to a tool result. The worker continues past
// individual failures (an un-elevated sc/schtasks/netsh call fails honestly -> counted failed,
// ok=false), so success means EVERY item deleted. Like driveUninstallWorker, the WorkerPtr owner
// joins it after the stop request (or retains an overrun until it finishes), so a timeout can never
// destroy a running worker; it is never terminated mid-delete.
AppActionResult runCleanupWorker(const QVector<LeftoverItem>& items,
                                 bool use_recycle_bin,
                                 const AppActionCancelCheck& should_cancel) {
    // worker declared BEFORE inv so it is destroyed AFTER inv: a late finished() on teardown then
    // hits an already-gone context and is dropped rather than delivered to a dangling bridge.
    const sak::WorkerPtr<CleanupWorker> owned_worker =
        sak::makeWorker<CleanupWorker>(items, use_recycle_bin);
    CleanupWorker& worker = *owned_worker;
    // The recycle choice is a RECOVERABILITY contract and this path has no human reviewing each
    // item, so a recycle failure must leave the item in place (reported failed) instead of
    // escalating to a permanent delete. Stated explicitly here, not left to the worker default.
    worker.setRequireRecoverable(use_recycle_bin);
    AsyncActionInvocation inv(kCleanupTimeoutMs, should_cancel);
    inv.setStopRequest([&worker]() { worker.requestStop(); });
    CleanupTally tally;

    QObject::connect(&worker,
                     &CleanupWorker::itemCleaned,
                     inv.context(),
                     [&tally](const QString& path, bool ok) {
                         if (tally.per_item.size() < kMaxCleanupItems) {
                             QJsonObject item{{QStringLiteral("path"), clampCleanupLine(path)},
                                              {QStringLiteral("success"), ok}};
                             const QString error = tally.errors_by_path.value(path);
                             if (!error.isEmpty()) {
                                 item.insert(QStringLiteral("error"), clampCleanupLine(error));
                             }
                             tally.per_item.append(item);
                         }
                     });
    QObject::connect(&worker,
                     &CleanupWorker::itemCleanupError,
                     inv.context(),
                     [&tally](const QString& path, const QString& reason) {
                         tally.errors_by_path.insert(path, reason);
                         tally.errors.append(QStringLiteral("%1: %2").arg(path, reason));
                     });
    QObject::connect(
        &worker, &CleanupWorker::cleanupComplete, inv.context(), [&tally](int s, int f, qint64) {
            tally.succeeded = s;
            tally.failed = f;
        });
    // recycleFallbackItems is emitted before finished, into this same queued caller-thread context,
    // so it is populated before buildCleanupResult reads it.
    QObject::connect(&worker,
                     &CleanupWorker::recycleFallbackItems,
                     inv.context(),
                     [&tally](const QStringList& paths) { tally.recycle_fallback_paths = paths; });
    // Finish on WorkerBase::finished (fires after execute() returns, i.e. AFTER cleanupComplete and
    // itemCleanupError, queued to this caller-thread context in emission order), so every
    // accumulator is populated by the time this runs.
    QObject::connect(&worker, &WorkerBase::finished, inv.context(), [&inv, &items, &tally]() {
        inv.finish(buildCleanupResult(static_cast<int>(items.size()), tally));
    });
    QObject::connect(
        &worker, &WorkerBase::failed, inv.context(), [&inv](int, const QString& error) {
            inv.finish({false, error.isEmpty() ? QStringLiteral("Cleanup failed") : error, {}});
        });
    QObject::connect(&worker, &WorkerBase::cancelled, inv.context(), [&inv]() {
        inv.finish({false, QStringLiteral("Cleanup was cancelled"), {}});
    });

    const AppActionResult result = inv.run([&worker]() { worker.start(); });
    worker.requestStop();
    return result;
}

// Parse + validate + proof-of-scan-bind the model's item array. Fills @p items (accepted for
// deletion), @p refusals (empty/protected/invalid targets), and @p unscanned (valid targets that no
// software.scan_leftovers surfaced this session). Split out so cleanLeftovers stays within the
// complexity budget.
void collectCleanupItems(const QJsonArray& items_arr,
                         QVector<LeftoverItem>& items,
                         QStringList& refusals,
                         QStringList& unscanned) {
    for (int i = 0; i < items_arr.size(); ++i) {
        if (!items_arr.at(i).isObject()) {
            refusals << QStringLiteral("item %1 is not an object").arg(i);
            continue;
        }
        const QJsonObject obj = items_arr.at(i).toObject();
        LeftoverItem item;
        const QString reason = validateCleanupItem(obj, item);
        const QString label = item.path.isEmpty() ? obj.value(QStringLiteral("type")).toString()
                                                  : item.path;
        if (!reason.isEmpty()) {
            refusals
                << QStringLiteral("item %1 (%2): %3").arg(i).arg(clampCleanupLine(label), reason);
            continue;
        }
        // Proof-of-scan: refuse any item a prior scan never surfaced (an injected/fabricated path
        // clears the denylist but not this check). There is no bypass.
        if (!LeftoverScanProvenance::instance().contains(item)) {
            unscanned << QStringLiteral("item %1 (%2)").arg(i).arg(clampCleanupLine(label));
            continue;
        }
        items.push_back(item);
    }
}

// How many list items to inline into a human-readable refusal MESSAGE preview.
constexpr int kRefusalMessagePreviewCount = 10;
// Cap on refusal-list entries surfaced in the model-facing JSON payload.
constexpr int kMaxRefusalListEntries = 20;

// Result for a batch blocked because items were not produced by a prior scan (proof-of-scan gate).
AppActionResult provenanceRefusalResult(const QStringList& unscanned, int total) {
    return {false,
            QStringLiteral(
                "Refused: no prior software.scan_leftovers in this session produced %1 of %2; "
                "run scan_leftovers for this program first (its output is the safe "
                "source for this list). No deletion performed. %3")
                .arg(unscanned.size())
                .arg(itemsCount(total))
                .arg(unscanned.mid(0, kRefusalMessagePreviewCount).join(QStringLiteral("; "))),
            QJsonObject{{QStringLiteral("unscanned"),
                         jsonStringArrayCapped(unscanned, kMaxRefusalListEntries)},
                        {QStringLiteral("hint"),
                         QStringLiteral("call software.scan_leftovers for this program first")}}};
}

AppActionResult cleanLeftovers(const QJsonObject& args, const AppActionCancelCheck& should_cancel) {
    const QJsonValue items_val = args.value(QStringLiteral("items"));
    if (!items_val.isArray()) {
        return {false, QStringLiteral("clean_leftovers requires an 'items' array"), {}};
    }
    const QJsonArray items_arr = items_val.toArray();
    if (items_arr.isEmpty()) {
        return {false, QStringLiteral("clean_leftovers 'items' array is empty"), {}};
    }
    if (items_arr.size() > kMaxCleanupItems) {
        return {false,
                QStringLiteral("clean_leftovers accepts at most %1 items per call")
                    .arg(kMaxCleanupItems),
                {}};
    }


    QVector<LeftoverItem> items;
    items.reserve(items_arr.size());
    QStringList refusals;
    QStringList unscanned;
    collectCleanupItems(items_arr, items, refusals, unscanned);

    // All-or-nothing: any refused item blocks the WHOLE batch. Nothing is deleted unless every item
    // clears the fail-closed screen. The denylist (protected/invalid) takes priority over the
    // proof-of-scan gate.
    if (!refusals.isEmpty()) {
        return {false,
                QStringLiteral("Refused: %1 of %2 would target protected/invalid resources; no "
                               "deletion performed. %3")
                    .arg(refusals.size())
                    .arg(itemsCount(items_arr.size()))
                    .arg(refusals.mid(0, kRefusalMessagePreviewCount).join(QStringLiteral("; "))),
                QJsonObject{{QStringLiteral("refused"),
                             jsonStringArrayCapped(refusals, kMaxRefusalListEntries)}}};
    }
    if (!unscanned.isEmpty()) {
        return provenanceRefusalResult(unscanned, static_cast<int>(items_arr.size()));
    }


    // Default to the Recycle Bin (files/folders recoverable), and the worker is put in
    // recoverable-only mode for it, so an item that cannot be recycled is LEFT IN PLACE and
    // reported rather than permanently deleted. Registry keys/values, services, tasks, and
    // firewall rules have no recycle equivalent -- their deletion is always permanent.
    const bool use_recycle_bin = args.value(QStringLiteral("use_recycle_bin")).toBool(true);
    return runCleanupWorker(items, use_recycle_bin, should_cancel);
}

QJsonObject cleanLeftoversParamsSchema() {
    QJsonObject type_prop{{QStringLiteral("type"), QStringLiteral("string")},
                          {QStringLiteral("enum"),
                           QJsonArray{QStringLiteral("file"),
                                      QStringLiteral("folder"),
                                      QStringLiteral("registry_key"),
                                      QStringLiteral("registry_value"),
                                      QStringLiteral("service"),
                                      QStringLiteral("scheduled_task"),
                                      QStringLiteral("firewall_rule"),
                                      QStringLiteral("startup_entry"),
                                      QStringLiteral("shell_extension")}},
                          {QStringLiteral("description"),
                           QStringLiteral("Kind of leftover item to delete")}};
    QJsonObject item_props{
        {QStringLiteral("type"), type_prop},
        {QStringLiteral("path"),
         stringProp(QStringLiteral(
             "The item's path or name: an absolute filesystem path (file/folder), a full registry "
             "key (registry_key/registry_value/startup_entry/shell_extension, e.g. "
             "HKLM\\SOFTWARE\\Vendor\\App), a service name, a scheduled-task name, or a firewall "
             "rule name"))},
        {QStringLiteral("registry_value_name"),
         stringProp(QStringLiteral("For registry_value (or a registry-backed startup_entry): the "
                                   "value name to delete under 'path'"))}};
    QJsonObject item_schema{{QStringLiteral("type"), QStringLiteral("object")},
                            {QStringLiteral("properties"), item_props},
                            {QStringLiteral("required"),
                             QJsonArray{QStringLiteral("type"), QStringLiteral("path")}},
                            {QStringLiteral("additionalProperties"), false}};
    QJsonObject items_prop{
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("description"),
         QStringLiteral("Leftover items to permanently delete (typically copied from "
                        "software.scan_leftovers output). OS-critical targets (the Windows dir, "
                        "SYSTEM/SAM/SECURITY and shared SOFTWARE registry roots, core services, "
                        "\\Microsoft\\Windows tasks, firewall name=all, drive/Program Files/Users "
                        "roots, UNC/symlink paths) are always refused; any refused item blocks the "
                        "entire batch.")},
        {QStringLiteral("items"), item_schema}};
    QJsonObject recycle_prop{
        {QStringLiteral("type"), QStringLiteral("boolean")},
        {QStringLiteral("description"),
         QStringLiteral("If true (default), deleted files/folders go to the Recycle Bin "
                        "(recoverable); if false, permanent deletion. Registry keys/values, "
                        "services, tasks, and firewall rules are always permanent.")}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"),
                        QJsonObject{{QStringLiteral("items"), items_prop},
                                    {QStringLiteral("use_recycle_bin"), recycle_prop}}},
                       {QStringLiteral("required"), QJsonArray{QStringLiteral("items")}},
                       {QStringLiteral("additionalProperties"), false}};
}

void registerSoftwareOps(const AddMutatingActionFn& add) {
    // software.uninstall_uwp_app: removes an installed Store/UWP app via UninstallWorker
    // (Remove-AppxPackage: silent, bounded, cancellable; early-returns before any leftover
    // cleanup). Removing an app + its per-user data is destructive; provisioned (all-users)
    // removal needs admin. NOT catastrophic (reinstallable, no disk wipe).
    AppActionDescriptor uninstall_uwp = mutatingDescriptor(
        QStringLiteral("software.uninstall_uwp_app"),
        QStringLiteral("Uninstall a Store/UWP app"),
        QStringLiteral("Remove an installed Microsoft Store / UWP app by name (silent)"),
        QStringLiteral("software"));
    uninstall_uwp.params_schema = uninstallProgramParamsSchema(
        QStringLiteral("Exact display name of the installed Store/UWP app to remove "
                       "(as shown by security.list_installed_programs)"));
    uninstall_uwp.destructive = true;
    uninstall_uwp.requires_admin = true;
    add(uninstall_uwp, uninstallUwpApp);

    // software.uninstall_program: removes an installed Win32 program via UninstallWorker in
    // Standard + headless-silent mode -- only a SILENT command (quietUninstallString or
    // msiexec /qn) with a hard timeout; a program whose uninstaller is interactive-only is
    // refused (it would hang a headless run). Then a fast, REPORT-ONLY leftover scan. Removing
    // a program is destructive + needs admin; NOT catastrophic (no disk wipe).
    AppActionDescriptor uninstall_win32 = mutatingDescriptor(
        QStringLiteral("software.uninstall_program"),
        QStringLiteral("Uninstall a Win32 program"),
        QStringLiteral("Silently uninstall an installed Win32 (desktop) program by name. Only "
                       "programs with a silent/quiet uninstaller are supported; interactive-only "
                       "uninstallers are refused. Also reports leftover files/keys (no delete)."),
        QStringLiteral("software"));
    uninstall_win32.params_schema = uninstallProgramParamsSchema(
        QStringLiteral("Exact display name of the installed Win32 program to remove "
                       "(as shown by security.list_installed_programs)"));
    uninstall_win32.destructive = true;
    uninstall_win32.requires_admin = true;
    add(uninstall_win32, uninstallWin32Program);

    // software.clean_leftovers: PERMANENTLY deletes selected leftover items (files, folders,
    // registry keys/values, services, scheduled tasks, firewall rules, startup entries) found by
    // software.scan_leftovers. The broadest destruction surface the assistant drives -> destructive
    // + CATASTROPHIC (forces a human confirm even in Unattended) + requires_admin (registry HKLM,
    // sc/schtasks/netsh all need elevation). leftover_cleanup_guard.h screens every item
    // fail-closed (OS-critical/unrecoverable/injection targets refused) BEFORE CleanupWorker is
    // built, and any refusal blocks the whole batch.
    AppActionDescriptor clean = mutatingDescriptor(
        QStringLiteral("software.clean_leftovers"),
        QStringLiteral("Delete uninstall leftovers"),
        QStringLiteral("Permanently delete selected leftover items (files, folders, registry "
                       "keys/values, services, scheduled tasks, firewall rules, startup entries) "
                       "found by software.scan_leftovers. ERASES data; OS-critical targets are "
                       "always refused."),
        QStringLiteral("software"));
    clean.params_schema = cleanLeftoversParamsSchema();
    clean.destructive = true;
    clean.catastrophic = true;
    clean.requires_admin = true;
    add(clean, cleanLeftovers);
}

// ---------------------------------------------------------------------------
// network.set_adapter_dhcp: reset an Ethernet adapter to automatic (DHCP).
// ---------------------------------------------------------------------------

QJsonObject setAdapterDhcpParamsSchema() {
    QJsonObject name_prop{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"),
         QStringLiteral("Exact name of the network adapter to reset to DHCP -- any dedicated "
                        "adapter (Ethernet OR Wi-Fi), e.g. \"Ethernet\" or \"Wi-Fi\"; as shown by "
                        "network.list_adapters. Briefly drops that adapter's connectivity.")}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"),
                        QJsonObject{{QStringLiteral("adapter_name"), name_prop}}},
                       {QStringLiteral("required"), QJsonArray{QStringLiteral("adapter_name")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Resolve the model-supplied adapter name against the system's OWN adapter list (case-insensitive
// exact match). listEthernetAdapters() returns every adapter Get-NetAdapter reports -- which
// includes Wi-Fi and other non-loopback adapters, NOT wired-only -- so this op is honestly a
// per-adapter DHCP reset, not Ethernet-exclusive. Returns the authoritative system spelling, or
// empty. This is the anti-injection barrier: only a real, system-sourced name ever reaches netsh,
// so a prompt-injected or bogus name is refused before any command runs.
QString resolveEthernetAdapter(EthernetConfigManager& manager, const QString& requested) {
    const QStringList adapters = manager.listEthernetAdapters();
    const auto resolved = std::ranges::find_if(adapters, [&requested](const QString& candidate) {
        return candidate.compare(requested, Qt::CaseInsensitive) == 0;
    });
    return resolved == adapters.cend() ? QString() : *resolved;
}

// Reset a named network adapter (Ethernet or Wi-Fi) to automatic (DHCP) via EthernetConfigManager
// (netsh interface ip set ... source=dhcp). SYNC + bounded (a couple of ~10s netsh calls, shell-
// free via runProcess -- no interpolation). The adapter name is exact-matched against the system's
// own adapter list first, so a bogus/injected name never reaches netsh. netsh set needs elevation,
// so a non-elevated run fails HONESTLY, never silently. Mutating + requires_admin; NOT destructive
// (reversible config change, no data loss) and not catastrophic -- the panel gate still fires (chat
// refuses; Assisted confirms with the adapter name shown).
AppActionResult setAdapterDhcp(const QJsonObject& args) {
    const QString adapter = args.value(QStringLiteral("adapter_name")).toString().trimmed();
    if (adapter.isEmpty()) {
        return {false, QStringLiteral("set_adapter_dhcp requires an 'adapter_name' argument"), {}};
    }

    EthernetConfigManager manager;
    const QString resolved = resolveEthernetAdapter(manager, adapter);
    if (resolved.isEmpty()) {
        const QStringList adapters = manager.listEthernetAdapters();
        return {false,
                QStringLiteral("No network adapter named '%1' (available: %2)")
                    .arg(adapter,
                         adapters.isEmpty() ? QStringLiteral("none found") : adapters.join(", ")),
                {}};
    }

    QString error_text;
    QObject::connect(&manager,
                     &EthernetConfigManager::errorOccurred,
                     &manager,
                     [&error_text](const QString& error) {
                         if (error_text.isEmpty()) {
                             error_text = error;
                         }
                     });

    // A DHCP snapshot: isValid() requires a non-empty adapterName + backupTimestamp and
    // (dhcpEnabled || an IP); restoreSettings(dhcp) sets IPv4 to DHCP (authoritative, checked) and
    // sets DNS to automatic, now reporting whether that DNS step actually succeeded (dns_applied)
    // rather than implying it always did.
    EthernetConfigSnapshot snapshot;
    snapshot.adapterName = resolved;
    snapshot.dhcpEnabled = true;
    snapshot.backupTimestamp = QDateTime::currentDateTime().toString(Qt::ISODate);
    bool dns_applied = false;
    if (!manager.restoreSettings(snapshot, resolved, &dns_applied)) {
        return {false,
                error_text.isEmpty()
                    ? QStringLiteral("Failed to set adapter '%1' to DHCP (changing network config "
                                     "needs administrator rights; run S.A.K. elevated)")
                          .arg(resolved)
                    : error_text,
                {}};
    }
    const QString message =
        dns_applied
            ? QStringLiteral("Set adapter '%1' to automatic (DHCP), including DNS").arg(resolved)
            : QStringLiteral(
                  "Set adapter '%1' IPv4 to automatic (DHCP), but DNS could NOT be set "
                  "to automatic -- set DNS manually")
                  .arg(resolved);
    // success stays TRUE even when dns_applied is false: the authoritative IPv4->DHCP step
    // succeeded, and the DNS sub-step here only sets DNS to AUTOMATIC. netsh reports "DHCP already
    // enabled" as a non-zero exit with an empty stderr for a DNS list that is ALREADY automatic, so
    // dns_applied=false does not reliably tell a real failure from a benign already-automatic no-op
    // -- flipping success to false would falsely fail a legitimate reset (a false-close), which
    // cannot be validated without live netsh cert (forbidden). Unlike the static-IP path, which
    // applies user-specified DNS (a real failure when it does not go live), this partial state is
    // fully and honestly surfaced in both the message and data.dns_automatic below.
    return {true,
            message,
            QJsonObject{{QStringLiteral("adapter_name"), resolved},
                        {QStringLiteral("dhcp_enabled"), true},
                        {QStringLiteral("dns_automatic"), dns_applied}}};
}

// ---------------------------------------------------------------------------
// network.set_adapter_static_ip: assign a static IPv4 configuration to an adapter.
// ---------------------------------------------------------------------------

// Cap how many DNS servers a single static-IP call may set. netsh takes a small primary+secondary
// list; a handful is plenty and bounds the number of netsh calls restoreDnsServers issues.
constexpr int kMaxStaticDnsServers = 8;

// Validate the required + optional address arguments (adapter/ip/mask/gateway). Returns an error
// result to return verbatim, or nullopt when all are well-formed. Split out to keep the op within
// the complexity/length budget. DNS entries are validated separately (they are a list).
std::optional<AppActionResult> validateStaticIpArgs(const QString& adapter,
                                                    const QString& ip,
                                                    const QString& mask,
                                                    const QString& gateway) {
    if (adapter.isEmpty() || ip.isEmpty() || mask.isEmpty()) {
        return AppActionResult{
            false,
            QStringLiteral(
                "set_adapter_static_ip requires 'adapter_name', 'ip_address', and 'subnet_mask'"),
            {}};
    }
    if (!isDottedIpv4(ip)) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "ip_address must be a valid IPv4 address (e.g. 192.168.1.50)"),
                               {}};
    }
    if (!isDottedIpv4(mask)) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "subnet_mask must be a dotted IPv4 mask (e.g. 255.255.255.0)"),
                               {}};
    }
    if (!gateway.isEmpty() && !isDottedIpv4(gateway)) {
        return AppActionResult{false,
                               QStringLiteral("gateway, if given, must be a valid IPv4 address"),
                               {}};
    }
    return std::nullopt;
}

// Return the dns_servers array to iterate, or set @p error and return nullopt on a present-but-
// non-array value (fail closed). An OMITTED dns_servers yields an empty array -- the caller decides
// what empty means (static IP leaves DNS unchanged; set_adapter_dns requires a non-empty result). A
// JSON null is treated as omitted (leave unchanged). This closes the fail-open where a bare-string
// dns_servers silently coerced to an empty list via toArray().
std::optional<QJsonArray> dnsServersArray(const QJsonObject& args,
                                          std::optional<AppActionResult>& error) {
    const QJsonValue raw_val = args.value(QStringLiteral("dns_servers"));
    if (raw_val.isUndefined() || raw_val.isNull()) {
        return QJsonArray{};
    }
    if (!raw_val.isArray()) {
        error = AppActionResult{
            false, QStringLiteral("dns_servers must be an array of IPv4 address strings"), {}};
        return std::nullopt;
    }
    return raw_val.toArray();
}

// Read + validate the optional dns_servers array. Each entry must be a string holding a valid IPv4
// address; a wrong-typed array, a non-string entry, or an invalid address fails the whole op (via
// @p error) rather than being silently dropped. Entries are de-duplicated and capped at
// kMaxStaticDnsServers. De-duping matters: netsh's "add dnsservers" fails ("The object already
// exists.", non-zero exit) if the same address is added twice, which -- since the static IP is
// applied FIRST -- would otherwise turn a live, applied address into a reported failure (see
// setAdapterStaticIp). There is no canonicalization step: sak::isDottedIpv4 accepts exactly ONE
// spelling per address (four plain-decimal octets, no leading zeros, no abbreviated inet_aton
// form), so a validated entry is already canonical and two spellings of one address cannot both
// get through. The QHostAddress round-trip that used to sit here existed only because the old
// validator accepted the abbreviated forms.
QStringList staticDnsFromArgs(const QJsonObject& args, std::optional<AppActionResult>& error) {
    QStringList dns;
    QSet<QString> seen;
    error = std::nullopt;
    const std::optional<QJsonArray> raw = dnsServersArray(args, error);
    if (!raw) {
        return {};
    }
    for (const QJsonValue& value : *raw) {
        if (!value.isString()) {
            error = AppActionResult{
                false, QStringLiteral("each dns_servers entry must be a string IPv4 address"), {}};
            return {};
        }
        const QString entry = value.toString().trimmed();
        if (entry.isEmpty()) {
            continue;
        }
        if (!isDottedIpv4(entry)) {
            error = AppActionResult{
                false,
                QStringLiteral("dns_servers entry '%1' is not a valid IPv4 address").arg(entry),
                {}};
            return {};
        }
        const QString& canonical = entry;
        if (seen.contains(canonical)) {
            continue;  // drop a duplicate so netsh's "add dnsservers" never fails on it
        }
        if (dns.size() >= kMaxStaticDnsServers) {
            break;
        }
        seen.insert(canonical);
        dns.append(canonical);
    }
    return dns;
}

QJsonObject setAdapterStaticIpParamsSchema() {
    const auto strProp = [](const QString& description) {
        return QJsonObject{{QStringLiteral("type"), QStringLiteral("string")},
                           {QStringLiteral("description"), description}};
    };
    QJsonObject dns_prop{
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
        {QStringLiteral("description"),
         QStringLiteral("Optional DNS server IPv4 addresses (first is primary); omit to leave DNS "
                        "unchanged")}};
    QJsonObject properties{
        {QStringLiteral("adapter_name"),
         strProp(QStringLiteral("Exact name of the network adapter to configure (Ethernet OR "
                                "Wi-Fi), as shown by network.list_adapters"))},
        {QStringLiteral("ip_address"),
         strProp(QStringLiteral("Static IPv4 address to assign, e.g. \"192.168.1.50\""))},
        {QStringLiteral("subnet_mask"),
         strProp(QStringLiteral("Dotted IPv4 subnet mask, e.g. \"255.255.255.0\""))},
        {QStringLiteral("gateway"),
         strProp(QStringLiteral("Optional default gateway IPv4 address, e.g. \"192.168.1.1\""))},
        {QStringLiteral("dns_servers"), dns_prop}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("adapter_name"),
                                   QStringLiteral("ip_address"),
                                   QStringLiteral("subnet_mask")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Build the human-readable success message describing exactly what was applied.
QString staticIpSuccessMessage(const QString& adapter,
                               const QString& ip,
                               const QString& mask,
                               const QString& gateway,
                               const QStringList& dns) {
    QString message =
        QStringLiteral("Set adapter '%1' to static IPv4 %2 (mask %3)").arg(adapter, ip, mask);
    if (!gateway.isEmpty()) {
        message += QStringLiteral(", gateway %1").arg(gateway);
    }
    if (!dns.isEmpty()) {
        message += QStringLiteral(", DNS %1").arg(dns.join(QStringLiteral(", ")));
    }
    return message;
}

// Map a FAILED restoreSettings into an honest result. restoreSettings applies the address+mask
// (+gateway) in ONE netsh command FIRST, then DNS, folding both into one bool -- so a failure can
// mean either "the address command failed (nothing applied)" or "the address is already LIVE and
// only DNS failed". These are distinguished by which step emitted error_text: the address step
// emits "Failed to set IP address ...", the DNS steps emit "... DNS ...". When the address already
// applied, the caller MUST be told (connectivity may already have moved), so we report
// success=false but disclose the applied config -- an empty "nothing changed" result would be
// dishonest. (Residual: if netsh partially applied the address command itself and still reported
// the IP-address error, we under-report by treating it as nothing-applied -- the safer direction,
// and a netsh-internal edge.)
AppActionResult staticIpFailureResult(const QString& adapter,
                                      const QString& ip,
                                      const QString& mask,
                                      const QString& gateway,
                                      const QString& error_text) {
    const bool address_applied = !error_text.isEmpty() &&
                                 !error_text.contains(QStringLiteral("IP address"));
    if (address_applied) {
        QJsonObject data{{QStringLiteral("adapter_name"), adapter},
                         {QStringLiteral("ip_address"), ip},
                         {QStringLiteral("subnet_mask"), mask},
                         {QStringLiteral("address_applied"), true},
                         {QStringLiteral("dns_applied"), false}};
        if (!gateway.isEmpty()) {
            data.insert(QStringLiteral("gateway"), gateway);
        }
        return {false,
                QStringLiteral("Set adapter '%1' to static IPv4 %2 (mask %3), but configuring DNS "
                               "failed (%4). The adapter is ALREADY on the new static IP -- revert "
                               "with set_adapter_dhcp if this dropped connectivity.")
                    .arg(adapter, ip, mask, error_text),
                data};
    }
    return {false,
            error_text.isEmpty()
                ? QStringLiteral("Failed to set adapter '%1' to static IP %2 (changing network "
                                 "config needs administrator rights; run S.A.K. elevated)")
                      .arg(adapter, ip)
                : error_text,
            {}};
}

// Assign a static IPv4 configuration (address + mask + optional gateway + optional DNS) to a named
// network adapter (Ethernet or Wi-Fi) via EthernetConfigManager (netsh interface ip set address /
// set dnsservers source=static). SYNC + bounded (a few ~10s shell-free netsh calls). The adapter
// name is exact-matched against the system's own adapter list first, so a bogus/injected name never
// reaches netsh; every address value is validated as a well-formed IPv4 before use. netsh set needs
// elevation, so a non-elevated run fails HONESTLY. Mutating + requires_admin; NOT destructive
// (reversible config change, no data loss -- use set_adapter_dhcp to revert) and not catastrophic.
// The panel gate still fires (chat refuses; Assisted confirms with the adapter shown).
AppActionResult setAdapterStaticIp(const QJsonObject& args) {
    const QString adapter = args.value(QStringLiteral("adapter_name")).toString().trimmed();
    const QString ip = args.value(QStringLiteral("ip_address")).toString().trimmed();
    const QString mask = args.value(QStringLiteral("subnet_mask")).toString().trimmed();
    const QString gateway = args.value(QStringLiteral("gateway")).toString().trimmed();
    if (std::optional<AppActionResult> error = validateStaticIpArgs(adapter, ip, mask, gateway)) {
        return *error;
    }
    std::optional<AppActionResult> dns_error;
    const QStringList dns = staticDnsFromArgs(args, dns_error);
    if (dns_error) {
        return *dns_error;
    }

    EthernetConfigManager manager;
    const QString resolved = resolveEthernetAdapter(manager, adapter);
    if (resolved.isEmpty()) {
        const QStringList adapters = manager.listEthernetAdapters();
        return {false,
                QStringLiteral("No network adapter named '%1' (available: %2)")
                    .arg(adapter,
                         adapters.isEmpty() ? QStringLiteral("none found") : adapters.join(", ")),
                {}};
    }

    QString error_text;
    QObject::connect(&manager,
                     &EthernetConfigManager::errorOccurred,
                     &manager,
                     [&error_text](const QString& error) {
                         if (error_text.isEmpty()) {
                             error_text = error;
                         }
                     });

    EthernetConfigSnapshot snapshot;
    snapshot.adapterName = resolved;
    snapshot.dhcpEnabled = false;
    snapshot.ipv4Address = ip;
    snapshot.ipv4SubnetMask = mask;
    snapshot.ipv4Gateway = gateway;
    snapshot.ipv4DnsServers = dns;
    snapshot.backupTimestamp = QDateTime::currentDateTime().toString(Qt::ISODate);
    // restoreSettings(static) applies the address+mask+gateway (authoritative, checked) FIRST, then
    // the static DNS list, folding both into one bool. staticIpFailureResult reads error_text to
    // tell an address-step failure (nothing applied) from a DNS-step failure (address already live)
    // and reports each honestly -- a bare success=false would wrongly imply the adapter is
    // unchanged.
    if (!manager.restoreSettings(snapshot, resolved)) {
        return staticIpFailureResult(resolved, ip, mask, gateway, error_text);
    }
    QJsonObject data{{QStringLiteral("adapter_name"), resolved},
                     {QStringLiteral("ip_address"), ip},
                     {QStringLiteral("subnet_mask"), mask}};
    if (!gateway.isEmpty()) {
        data.insert(QStringLiteral("gateway"), gateway);
    }
    if (!dns.isEmpty()) {
        data.insert(QStringLiteral("dns_servers"), QJsonArray::fromStringList(dns));
    }
    return {true, staticIpSuccessMessage(resolved, ip, mask, gateway, dns), data};
}

// ---------------------------------------------------------------------------
// network.set_adapter_dns: set an adapter's DNS servers, leaving IP config alone.
// ---------------------------------------------------------------------------

QJsonObject setAdapterDnsParamsSchema() {
    QJsonObject name_prop{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"),
         QStringLiteral("Exact name of the network adapter (Ethernet OR Wi-Fi) whose DNS servers "
                        "to set, as shown by network.list_adapters")}};
    QJsonObject dns_prop{
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}},
        {QStringLiteral("description"),
         QStringLiteral("IPv4 DNS server addresses to set (first is primary); at least one "
                        "required. Use set_adapter_dhcp to return DNS to automatic.")}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"),
                        QJsonObject{{QStringLiteral("adapter_name"), name_prop},
                                    {QStringLiteral("dns_servers"), dns_prop}}},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("adapter_name"), QStringLiteral("dns_servers")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Map a FAILED setDnsServers into an honest result. A non-elevated run fails at the FIRST command
// (primary set) with nothing applied -> report the elevation hint. But once the primary set
// succeeded (primary_applied), the adapter's DNS is ALREADY redirected even though a later
// secondary `add` failed -> disclose the applied primary (mirrors staticIpFailureResult); a bare
// failure would wrongly imply nothing changed.
AppActionResult dnsFailureResult(const QString& adapter,
                                 const QString& primary_dns,
                                 bool primary_applied,
                                 const QString& error_text) {
    if (primary_applied) {
        return {false,
                QStringLiteral("Set adapter '%1' primary DNS to %2, but adding a secondary DNS "
                               "server failed (%3). The adapter is ALREADY using the new DNS -- "
                               "revert with set_adapter_dhcp if this is wrong.")
                    .arg(adapter,
                         primary_dns,
                         error_text.isEmpty() ? QStringLiteral("netsh returned no error detail")
                                              : error_text),
                QJsonObject{{QStringLiteral("adapter_name"), adapter},
                            {QStringLiteral("primary_dns_applied"), primary_dns},
                            {QStringLiteral("dns_partially_applied"), true}}};
    }
    return {false,
            error_text.isEmpty()
                ? QStringLiteral("Failed to set DNS on adapter '%1' (changing network config needs "
                                 "administrator rights; run S.A.K. elevated)")
                      .arg(adapter)
                : error_text,
            {}};
}

// Set a named adapter's IPv4 DNS servers to a static list via EthernetConfigManager (netsh
// interface ip set/add dnsservers source=static), leaving the adapter's IP mode (DHCP or static)
// untouched. SYNC + bounded (a few ~10s shell-free netsh calls). The adapter name is exact-matched
// against the system's OWN adapter list first (anti-injection: a bogus/injected name never reaches
// netsh); every DNS value is validated + de-duplicated as a well-formed IPv4 (staticDnsFromArgs)
// before use. netsh set needs elevation, so a non-elevated run fails HONESTLY. Mutating +
// requires_admin; NOT destructive (reversible -- set_adapter_dhcp returns DNS to automatic) and not
// catastrophic. The panel gate still fires (chat refuses; Assisted confirms with the adapter
// shown).
AppActionResult setAdapterDns(const QJsonObject& args) {
    const QString adapter = args.value(QStringLiteral("adapter_name")).toString().trimmed();
    if (adapter.isEmpty()) {
        return {false, QStringLiteral("set_adapter_dns requires an 'adapter_name' argument"), {}};
    }
    std::optional<AppActionResult> dns_error;
    const QStringList dns = staticDnsFromArgs(args, dns_error);
    if (dns_error) {
        return *dns_error;
    }
    if (dns.isEmpty()) {
        return {false,
                QStringLiteral("set_adapter_dns requires at least one valid IPv4 address in "
                               "'dns_servers' (use set_adapter_dhcp to return DNS to automatic)"),
                {}};
    }

    EthernetConfigManager manager;
    const QString resolved = resolveEthernetAdapter(manager, adapter);
    if (resolved.isEmpty()) {
        const QStringList adapters = manager.listEthernetAdapters();
        return {false,
                QStringLiteral("No network adapter named '%1' (available: %2)")
                    .arg(adapter,
                         adapters.isEmpty() ? QStringLiteral("none found") : adapters.join(", ")),
                {}};
    }

    QString error_text;
    QObject::connect(&manager,
                     &EthernetConfigManager::errorOccurred,
                     &manager,
                     [&error_text](const QString& error) {
                         if (error_text.isEmpty()) {
                             error_text = error;
                         }
                     });

    bool primary_applied = false;
    if (!manager.setDnsServers(resolved, dns, primary_applied)) {
        return dnsFailureResult(resolved, dns.first(), primary_applied, error_text);
    }
    return {
        true,
        QStringLiteral("Set adapter '%1' DNS to %2").arg(resolved, dns.join(QStringLiteral(", "))),
        QJsonObject{{QStringLiteral("adapter_name"), resolved},
                    {QStringLiteral("dns_servers"), QJsonArray::fromStringList(dns)}}};
}

// ---------------------------------------------------------------------------
// network.enable_adapter / disable_adapter / rename_adapter.
//
// R5-IDX-19c: the diagnostic panel could do all three and the assistant could do none of them,
// because no headless code existed to drive. The pure parts (name validation, resolution, and
// the exact netsh argument vector) live in network_adapter_admin so they are unit-testable with
// no adapter present.
// ---------------------------------------------------------------------------

QJsonObject adapterNameOnlySchema(const QString& description) {
    QJsonObject name_prop{{QStringLiteral("type"), QStringLiteral("string")},
                          {QStringLiteral("description"), description}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"),
                        QJsonObject{{QStringLiteral("adapter_name"), name_prop}}},
                       {QStringLiteral("required"), QJsonArray{QStringLiteral("adapter_name")}},
                       {QStringLiteral("additionalProperties"), false}};
}

QJsonObject enableAdapterParamsSchema() {
    return adapterNameOnlySchema(
        QStringLiteral("Exact name of the adapter to bring UP, as shown by "
                       "network.list_adapters (e.g. \"Ethernet\" or \"Wi-Fi\")"));
}

QJsonObject disableAdapterParamsSchema() {
    return adapterNameOnlySchema(
        QStringLiteral("Exact name of the adapter to bring DOWN, as shown by "
                       "network.list_adapters. Disabling the adapter carrying the current "
                       "connection drops it until the adapter is enabled again."));
}

QJsonObject renameAdapterParamsSchema() {
    QJsonObject name_prop{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"),
         QStringLiteral("Exact CURRENT name of the adapter, as shown by network.list_adapters")}};
    QJsonObject new_name_prop{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"),
         QStringLiteral("The new adapter name. Must not contain '=', a double quote or a control "
                        "character, and must not begin with '-' or '/'.")}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"),
                        QJsonObject{{QStringLiteral("adapter_name"), name_prop},
                                    {QStringLiteral("new_name"), new_name_prop}}},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("adapter_name"), QStringLiteral("new_name")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Resolve the model-supplied adapter name against the system's own list, exactly as the DHCP and
// static-IP ops do. Returns the authoritative spelling, or a ready-made refusal naming what IS
// available -- a bogus or invented name never reaches netsh.
std::optional<AppActionResult> resolveAdapterOrRefuse(EthernetConfigManager& manager,
                                                      const QString& requested,
                                                      QString& resolved) {
    resolved = resolveEthernetAdapter(manager, requested);
    if (!resolved.isEmpty()) {
        return std::nullopt;
    }
    const QStringList adapters = manager.listEthernetAdapters();
    return AppActionResult{false,
                           QStringLiteral("No network adapter named '%1' (available: %2)")
                               .arg(requested,
                                    adapters.isEmpty() ? QStringLiteral("none found")
                                                       : adapters.join(", ")),
                           {}};
}

// Bring an adapter up or down. SYNC + bounded (one netsh call with its own process timeout,
// shell-free via runProcess -- no interpolation). Mutating + requires_admin; NOT destructive (no
// data loss, and the inverse op restores it) and not catastrophic, so the panel gate fires at the
// Assisted-confirm tier with the adapter name shown.
AppActionResult setAdapterAdminState(const QJsonObject& args, bool enabled) {
    const QString requested = args.value(QStringLiteral("adapter_name")).toString().trimmed();
    if (requested.isEmpty()) {
        return {false,
                enabled ? QStringLiteral("enable_adapter requires an 'adapter_name' argument")
                        : QStringLiteral("disable_adapter requires an 'adapter_name' argument"),
                {}};
    }

    EthernetConfigManager manager;
    QString resolved;
    if (const auto refusal = resolveAdapterOrRefuse(manager, requested, resolved)) {
        return *refusal;
    }

    const AdapterAdminOutcome outcome = setAdapterEnabled(resolved, enabled);
    if (!outcome.succeeded) {
        return {false, outcome.message, {}};
    }
    return {true,
            outcome.message,
            QJsonObject{{QStringLiteral("adapter_name"), resolved},
                        {QStringLiteral("enabled"), enabled}}};
}

AppActionResult enableAdapter(const QJsonObject& args) {
    return setAdapterAdminState(args, /*enabled=*/true);
}

AppActionResult disableAdapter(const QJsonObject& args) {
    return setAdapterAdminState(args, /*enabled=*/false);
}

// Rename an adapter. Same shape as the state change; the NEW name is validated by
// sak::renameAdapter before any command is built, so an unusable name is refused here rather
// than handed to netsh to interpret.
AppActionResult renameAdapterAction(const QJsonObject& args) {
    const QString requested = args.value(QStringLiteral("adapter_name")).toString().trimmed();
    const QString new_name = args.value(QStringLiteral("new_name")).toString();
    if (requested.isEmpty() || new_name.trimmed().isEmpty()) {
        return {false,
                QStringLiteral("rename_adapter requires 'adapter_name' and 'new_name' arguments"),
                {}};
    }

    EthernetConfigManager manager;
    QString resolved;
    if (const auto refusal = resolveAdapterOrRefuse(manager, requested, resolved)) {
        return *refusal;
    }

    const AdapterAdminOutcome outcome = sak::renameAdapter(resolved, new_name);
    if (!outcome.succeeded) {
        return {false, outcome.message, {}};
    }
    return {true,
            outcome.message,
            QJsonObject{{QStringLiteral("adapter_name"), new_name.trimmed()},
                        {QStringLiteral("previous_name"), resolved}}};
}

// ---------------------------------------------------------------------------
// network.flush_dns: clear the local DNS resolver cache.
// ---------------------------------------------------------------------------

QJsonObject flushDnsParamsSchema() {
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), QJsonObject{}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Flush the local DNS resolver cache via DnsDiagnosticTool (the dnsapi DnsFlushResolverCache API --
// the same call ipconfig /flushdns makes, but with a reliable BOOL result). SYNC: flushDnsCache()
// returns then emits inline on this thread, captured by direct connections with no event loop --
// the dns_query pattern. Mutating (clears a system cache) but NOT requires_admin (the flush needs
// no elevation), NOT destructive (the cache is transient and repopulates on the next lookup -- no
// data loss) and not catastrophic; the panel gate fires at the Assisted-confirm tier. Honesty:
// flushDnsCache emits dnsCacheFlushed on BOTH paths and errorOccurred only on a REAL failure (the
// API returned false), so success is inferred from the ABSENCE of an errorOccurred -- a failed
// flush is reported as an honest failure, never a false success.
AppActionResult flushDns(const QJsonObject&) {
    DnsDiagnosticTool tool;
    bool flushed = false;
    QString error_text;
    QObject::connect(
        &tool, &DnsDiagnosticTool::errorOccurred, &tool, [&error_text](const QString& error) {
            if (error_text.isEmpty()) {
                error_text = error;
            }
        });
    QObject::connect(&tool, &DnsDiagnosticTool::dnsCacheFlushed, &tool, [&flushed]() {
        flushed = true;
    });
    tool.flushDnsCache();
    if (!flushed) {
        return {false, QStringLiteral("DNS cache flush did not complete"), {}};
    }
    if (!error_text.isEmpty()) {
        return {false, error_text, {}};
    }
    return {true, QStringLiteral("Flushed the DNS resolver cache"), {}};
}

// ---------------------------------------------------------------------------
// network.connect_wifi
// ---------------------------------------------------------------------------
// Install a WLAN profile and connect to a network NOW via the shared sak::connectWifiWindows, which
// runs `netsh wlan add profile` + `netsh wlan connect` shell-free (argv, no interpolation). netsh
// needs administrator rights, so a non-elevated run fails HONESTLY (like the adapter-config ops).
// Mutating + requires_admin; NOT destructive (installs a reversible profile + associates -- no data
// loss) and NOT catastrophic. The durable outcome is the installed profile; the immediate
// association may be pending / out of range and is reported separately.
// Accept only the security types the schema advertises (case-insensitive), plus an omitted/empty
// value (the documented default, WPA2-PSK). A present-but-UNKNOWN security, a non-string security,
// or a non-bool hidden is REFUSED here rather than silently coerced -- a mistyped security must
// fail closed, not install a wrong-auth profile that reports success. Shared shape with the
// read-only generate_wifi_setup_script guard.
std::optional<AppActionResult> wifiConnectArgsError(const QJsonObject& args) {
    if (args.contains(QStringLiteral("hidden")) && !args.value(QStringLiteral("hidden")).isBool()) {
        return AppActionResult{false,
                               QStringLiteral("hidden must be a boolean (true or false)"),
                               {}};
    }
    if (!args.contains(QStringLiteral("security"))) {
        return std::nullopt;
    }
    const QJsonValue sec = args.value(QStringLiteral("security"));
    if (!sec.isString()) {
        return AppActionResult{false,
                               QStringLiteral("security must be a string (wpa2, wep, or open)"),
                               {}};
    }
    const QString v = sec.toString().trimmed().toLower();
    if (v.isEmpty() || v == QLatin1String("wpa2") || v == QLatin1String("wep") ||
        v == QLatin1String("open")) {
        return std::nullopt;
    }
    return AppActionResult{false, QStringLiteral("security must be one of wpa2, wep, or open"), {}};
}

AppActionResult connectWifi(const QJsonObject& args) {
    const QString ssid = args.value(QStringLiteral("ssid")).toString();
    if (ssid.trimmed().isEmpty()) {
        return {false, QStringLiteral("connect_wifi requires a non-empty 'ssid'"), {}};
    }
    if (const std::optional<AppActionResult> error = wifiConnectArgsError(args)) {
        return *error;
    }
    const QString password = args.value(QStringLiteral("password")).toString();
    const QString security = args.value(QStringLiteral("security")).toString();
    const bool hidden = args.value(QStringLiteral("hidden")).toBool(false);

    const sak::WifiConnectResult res = sak::connectWifiWindows(ssid, password, security, hidden);
    const QJsonObject data{{QStringLiteral("ssid"), ssid},
                           {QStringLiteral("profile_added"), res.profile_added},
                           {QStringLiteral("connect_issued"), res.connect_issued}};
    if (!res.profile_added) {
        return {false, QStringLiteral("Could not connect to '%1': %2").arg(ssid, res.error), data};
    }
    if (res.connect_issued) {
        return {true, QStringLiteral("Connected to '%1' (WLAN profile installed)").arg(ssid), data};
    }
    return {true,
            QStringLiteral(
                "Installed the WLAN profile for '%1'; it will connect when in range (%2)")
                .arg(ssid, res.error),
            data};
}

QJsonObject connectWifiParamsSchema() {
    QJsonObject security_prop{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("enum"),
         QJsonArray{QStringLiteral("wpa2"), QStringLiteral("wep"), QStringLiteral("open")}},
        {QStringLiteral("description"),
         QStringLiteral("Security type: wpa2 (the default when omitted), wep, or open. Any other "
                        "value is refused rather than assumed.")}};
    QJsonObject hidden_prop{{QStringLiteral("type"), QStringLiteral("boolean")},
                            {QStringLiteral("description"),
                             QStringLiteral("True if the network does not broadcast its SSID")}};
    QJsonObject properties{
        {QStringLiteral("ssid"), stringProp(QStringLiteral("Network name (SSID) to connect to"))},
        {QStringLiteral("password"),
         stringProp(QStringLiteral("Wi-Fi passphrase (omit/empty for an open network)"))},
        {QStringLiteral("security"), security_prop},
        {QStringLiteral("hidden"), hidden_prop}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"), QJsonArray{QStringLiteral("ssid")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Register the three adapter-administration ops (R5-IDX-19c). Kept in their own function so
// registerNetworkMutatingOps stays within the length budget.
void registerAdapterAdminOps(const AddMutatingActionFn& add) {
    // Bringing an adapter UP restores connectivity rather than removing it, so it is the mildest
    // of the three. Still requires_admin: netsh set interface needs elevation and a non-elevated
    // run must fail honestly rather than report a change that did not happen.
    AppActionDescriptor enable = mutatingDescriptor(
        QStringLiteral("network.enable_adapter"),
        QStringLiteral("Enable a network adapter"),
        QStringLiteral("Bring a network adapter UP (netsh interface set interface admin=ENABLED). "
                       "Reversible with disable_adapter; no data loss."),
        QStringLiteral("network"));
    enable.params_schema = enableAdapterParamsSchema();
    enable.requires_admin = true;
    add(enable, enableAdapter);

    // Disabling is reversible and loses no data, so it is NOT destructive by this codebase's
    // definition -- but it can drop the very connection the operator is working over, and it
    // cannot be undone remotely once it does. The description says so plainly so the confirm
    // prompt carries that warning rather than burying it.
    AppActionDescriptor disable = mutatingDescriptor(
        QStringLiteral("network.disable_adapter"),
        QStringLiteral("Disable a network adapter"),
        QStringLiteral("Bring a network adapter DOWN (netsh interface set interface "
                       "admin=DISABLED). Reversible with enable_adapter, but disabling the "
                       "adapter carrying the current connection drops it, and it cannot be "
                       "re-enabled remotely afterwards."),
        QStringLiteral("network"));
    disable.params_schema = disableAdapterParamsSchema();
    disable.requires_admin = true;
    add(disable, disableAdapter);

    // A rename changes a display name only; connectivity is untouched. It still needs elevation,
    // and it is worth noting that scripts or saved profiles keyed on the OLD name stop matching.
    AppActionDescriptor rename = mutatingDescriptor(
        QStringLiteral("network.rename_adapter"),
        QStringLiteral("Rename a network adapter"),
        QStringLiteral("Change a network adapter's connection name (netsh interface set interface "
                       "newname=). Connectivity is unaffected, but anything keyed on the old name "
                       "will no longer match it."),
        QStringLiteral("network"));
    rename.params_schema = renameAdapterParamsSchema();
    rename.requires_admin = true;
    add(rename, renameAdapterAction);
}

// Register the network-mutating ops. Split out to keep registerMutatingAppActionsInto within the
// length budget.
void registerNetworkMutatingOps(const AddMutatingActionFn& add) {
    AppActionDescriptor dhcp = mutatingDescriptor(
        QStringLiteral("network.set_adapter_dhcp"),
        QStringLiteral("Set an adapter to DHCP"),
        QStringLiteral("Reset a network adapter (Ethernet or Wi-Fi) to automatic (DHCP) IPv4 and "
                       "DNS; briefly drops that adapter's connectivity"),
        QStringLiteral("network"));
    dhcp.params_schema = setAdapterDhcpParamsSchema();
    dhcp.requires_admin = true;  // netsh set needs elevation; reversible so NOT destructive
    add(dhcp, setAdapterDhcp);

    // network.set_adapter_static_ip: assign a manual IPv4 address/mask/gateway/DNS. Like the DHCP
    // reset it is a reversible config change (no data loss -> NOT destructive) but needs elevation.
    // A wrong value can drop the adapter's connectivity, but set_adapter_dhcp reverts it; NOT
    // catastrophic. The panel gate still fires (chat refuses; Assisted confirms with the adapter).
    AppActionDescriptor static_ip = mutatingDescriptor(
        QStringLiteral("network.set_adapter_static_ip"),
        QStringLiteral("Set a static IP on an adapter"),
        QStringLiteral("Assign a static IPv4 address, subnet mask, optional gateway and DNS to a "
                       "network adapter (Ethernet or Wi-Fi); a wrong value can drop that adapter's "
                       "connectivity until reverted (use set_adapter_dhcp to revert)"),
        QStringLiteral("network"));
    static_ip.params_schema = setAdapterStaticIpParamsSchema();
    static_ip.requires_admin = true;  // netsh set needs elevation; reversible so NOT destructive
    add(static_ip, setAdapterStaticIp);

    // network.set_adapter_dns: set only the DNS servers, leaving the adapter's IP mode alone.
    // Reversible (set_adapter_dhcp returns DNS to automatic) so NOT destructive; needs elevation.
    AppActionDescriptor dns = mutatingDescriptor(
        QStringLiteral("network.set_adapter_dns"),
        QStringLiteral("Set an adapter's DNS servers"),
        QStringLiteral("Set a network adapter's IPv4 DNS servers (Ethernet or Wi-Fi) to a specific "
                       "list, leaving its IP configuration unchanged; reversible with "
                       "set_adapter_dhcp"),
        QStringLiteral("network"));
    dns.params_schema = setAdapterDnsParamsSchema();
    dns.requires_admin = true;  // netsh set needs elevation; reversible so NOT destructive
    add(dns, setAdapterDns);

    registerAdapterAdminOps(add);

    // network.flush_dns: clears the local DNS resolver cache -> mutating (a system-cache change)
    // but NOT requires_admin (ipconfig /flushdns needs no elevation) and NOT destructive (the cache
    // is transient and repopulates). The gate fires at the Assisted-confirm tier.
    AppActionDescriptor flush = mutatingDescriptor(
        QStringLiteral("network.flush_dns"),
        QStringLiteral("Flush the DNS cache"),
        QStringLiteral("Clear the local DNS resolver cache (ipconfig /flushdns); forces the next "
                       "lookup to re-resolve. No elevation, no data loss."),
        QStringLiteral("network"));
    flush.params_schema = flushDnsParamsSchema();
    add(flush, flushDns);

    // network.connect_wifi: installs a WLAN profile + connects NOW (netsh, shell-free). Needs admin
    // (a non-elevated run fails honestly) -> requires_admin. NOT destructive (a reversible profile
    // + association, no data loss) and NOT catastrophic; the panel gate still fires (chat refuses).
    AppActionDescriptor connect = mutatingDescriptor(
        QStringLiteral("network.connect_wifi"),
        QStringLiteral("Connect to a Wi-Fi network"),
        QStringLiteral("Install a WLAN profile and connect to a Wi-Fi network now (netsh); needs "
                       "administrator rights"),
        QStringLiteral("network"));
    connect.params_schema = connectWifiParamsSchema();
    connect.requires_admin = true;
    add(connect, connectWifi);
}

// ---------------------------------------------------------------------------
// email.convert_ost
// ---------------------------------------------------------------------------
// Convert an OST/PST mail store into an MBOX mailbox another mail client can import, driving
// the app's OWN OstConversionWorker (the OST Converter feature). The source is read through the
// fan-out-hardened PstParser; the worker sanitizes each folder segment (sanitizeFolderSegment)
// so a crafted folder name cannot escape the output root, and writes only into the
// required-new/empty output_directory. MBOX is a local file format -- the converter has no
// network egress path at all. Mutating, not destructive (adds files into a new/empty dir), no
// elevation.
//
// There is no format argument: per-message output (EML, HTML, Text, PDF, CSV) is the Email
// Inspector's job and is reached through email.export_pst, so the two do not overlap.

// Bound the OST/PST size a headless conversion will open (PstParser parses all node metadata up
// front; larger stores use the GUI). Matches the export cap.
constexpr qint64 kMaxConvertSourceBytes = 2LL * 1024 * 1024 * 1024;

// Map a completed conversion into the tool result. Honest: a hard error (folder read / open
// failure, captured in result.errors) is a failure; otherwise success requires at least one item
// written, and any per-item failures are surfaced in the message + payload (never hidden).
AppActionResult buildConvertResult(const OstConversionResult& result,
                                   const QString& output_dir,
                                   const QString& error_text) {
    const QJsonObject data{
        {QStringLiteral("output_directory"), output_dir},
        {QStringLiteral("format"), QStringLiteral("mbox")},
        {QStringLiteral("items_converted"), result.items_converted},
        {QStringLiteral("items_failed"), result.items_failed},
        {QStringLiteral("items_recovered"), result.items_recovered},
        {QStringLiteral("folders_processed"), result.folders_processed},
        {QStringLiteral("bytes_written"), static_cast<double>(result.bytes_written)},
        {QStringLiteral("error_count"), static_cast<int>(result.errors.size())},
        {QStringLiteral("errors"), jsonStringArrayCapped(result.errors, kMaxReportedListEntries)}};
    // Honest + export-aligned (buildExportResult): a run that WROTE files is a success even if some
    // non-fatal item errors were logged (a dropped attachment, one unreadable folder) -- those are
    // surfaced as warnings in the payload + message, NOT treated as total failure. Failure only
    // when nothing was written.
    const int error_count = static_cast<int>(result.errors.size());
    if (result.items_converted > 0) {
        QString message = QStringLiteral("Converted %1 to MBOX in %2")
                              .arg(itemsCount(result.items_converted), output_dir);
        if (result.items_failed > 0 || error_count > 0) {
            message += QStringLiteral(" (%1 failed, %2)")
                           .arg(result.items_failed)
                           .arg(countOf(
                               error_count, QStringLiteral("warning"), QStringLiteral("warnings")));
        }
        return {true, message, data};
    }
    // Nothing was written -> an honest failure (a source-open/writer-init failure, an all-failed
    // run, or an empty store): the caller must never mistake an empty output for a completed
    // conversion.
    QString reason;
    if (!result.errors.isEmpty()) {
        reason = result.errors.first();
    } else if (!error_text.isEmpty()) {
        // A source-open / writer-init failure emits errorOccurred but may leave result.errors
        // empty.
        reason = error_text;
    } else {
        reason = QStringLiteral("no items were converted");
    }
    return {false, QStringLiteral("Conversion failed: %1").arg(reason), data};
}

AppActionResult convertOst(const QJsonObject& args) {
    const QString path = args.value(QStringLiteral("path")).toString().trimmed();
    const QString output_dir = args.value(QStringLiteral("output_directory")).toString().trimmed();
    if (const std::optional<AppActionResult> error =
            validateExportPaths(path,
                                output_dir,
                                kMaxConvertSourceBytes,
                                ExportPathLabels{QStringLiteral("convert_ost"),
                                                 QStringLiteral("OST/PST"),
                                                 QStringLiteral("path"),
                                                 QStringLiteral("output_directory"),
                                                 QStringLiteral("conversion")})) {
        return *error;
    }

    // A caller that still passes a format is refused rather than silently given MBOX. The
    // parameter used to exist and accepted eml/html/pdf, so a model working from an older
    // description would otherwise ask for PDF, receive an MBOX mailbox, and be told the
    // conversion succeeded.
    if (args.contains(QStringLiteral("format"))) {
        return {false,
                QStringLiteral("convert_ost no longer takes a format: it produces an MBOX "
                               "mailbox. For per-message files (eml/html/text/pdf/csv) use "
                               "email.export_pst."),
                {}};
    }
    // Reject a present-but-non-bool recover_deleted rather than coercing it to false via toBool: a
    // wrong-typed optional must fail closed, not silently pick a behavior.
    if (args.contains(QStringLiteral("recover_deleted")) &&
        !args.value(QStringLiteral("recover_deleted")).isBool()) {
        return {false, QStringLiteral("recover_deleted must be a boolean (true or false)"), {}};
    }

    OstConversionConfig config;
    config.output_directory = output_dir;
    config.recover_deleted_items = args.value(QStringLiteral("recover_deleted")).toBool(false);
    // Every other field keeps its default: no folder/sender/date filters, and one .mbox per
    // source folder so the folder tree survives into the importing client.

    // OstConversionWorker::convert runs synchronously and emits conversionFinished inline on THIS
    // thread (open/writer-init failures too), so a direct connection captures the result without
    // any event loop -- the export_mbox pattern.
    OstConversionWorker worker;
    OstConversionResult captured;
    bool completed = false;
    QString error_text;
    QObject::connect(&worker,
                     &OstConversionWorker::conversionFinished,
                     &worker,
                     [&captured, &completed](const OstConversionResult& result) {
                         captured = result;
                         completed = true;
                     });
    QObject::connect(&worker,
                     &OstConversionWorker::errorOccurred,
                     &worker,
                     [&error_text](const QString& error) { error_text = error; });
    worker.convert(path, config);

    if (!completed) {
        return {false,
                error_text.isEmpty() ? QStringLiteral("Conversion did not complete") : error_text,
                {}};
    }
    return buildConvertResult(captured, output_dir, error_text);
}

QJsonObject convertOstParamsSchema() {
    // No format parameter. The converter produces MBOX and nothing else, so an argument the
    // caller could only set to one value would be noise -- and a format enum listing values
    // the op refuses is exactly what this action used to get wrong.
    QJsonObject recover_prop{
        {QStringLiteral("type"), QStringLiteral("boolean")},
        {QStringLiteral("description"),
         QStringLiteral(
             "Also recover and convert deleted items found in the store (default false)")}};
    QJsonObject properties{
        {QStringLiteral("path"),
         stringProp(QStringLiteral("Absolute path to the source OST or PST file"))},
        {QStringLiteral("output_directory"),
         stringProp(QStringLiteral("New or empty directory to write the MBOX mailbox into"))},
        {QStringLiteral("recover_deleted"), recover_prop}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("path"), QStringLiteral("output_directory")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Register the email export ops. Split out to keep registerMutatingAppActionsInto within the
// length budget.
void registerEmailMutatingOps(const AddMutatingActionFn& add) {
    // email.export_mbox: adds files under output_path, never overwrites/deletes, no elevation ->
    // mutating but not destructive and not admin.
    AppActionDescriptor export_mbox = mutatingDescriptor(
        QStringLiteral("email.export_mbox"),
        QStringLiteral("Export MBOX messages"),
        QStringLiteral("Export messages from an MBOX file to eml/html/text/pdf files"),
        QStringLiteral("email"));
    export_mbox.params_schema = exportMboxParamsSchema();
    add(export_mbox, exportMbox);

    // email.export_pst: same as export_mbox but the source is a PST/OST store (Outlook's format),
    // driving EmailExportWorker::exportItems. Adds files under a new/empty output_path, never
    // overwrites/deletes, no elevation -> mutating but not destructive and not admin.
    AppActionDescriptor export_pst = mutatingDescriptor(
        QStringLiteral("email.export_pst"),
        QStringLiteral("Export PST/OST messages"),
        QStringLiteral("Export messages from a PST/OST file to eml/html/text/pdf files"),
        QStringLiteral("email"));
    export_pst.params_schema = exportPstParamsSchema();
    add(export_pst, exportPst);

    // email.save_mbox_attachments: extracts a message's attachments into an EXISTING directory via
    // the app's OWN saver (sanitize + dedupe + atomic write). Only ADDS files (dedupe never
    // overwrites), so mutating but not destructive; no elevation.
    AppActionDescriptor save_attach = mutatingDescriptor(
        QStringLiteral("email.save_mbox_attachments"),
        QStringLiteral("Save MBOX attachments"),
        QStringLiteral("Save all attachments of one MBOX message to an existing directory"),
        QStringLiteral("email"));
    save_attach.params_schema = saveMboxAttachmentsParamsSchema();
    add(save_attach, saveMboxAttachments);

    // email.save_pst_attachments: PST/OST pair to save_mbox_attachments. Same saver + gate tier;
    // reads a message node's attachments through the fan-out-hardened PstParser (whose name/byte
    // enumerations are deliberately index-aligned). Only ADDS files, so mutating not destructive.
    AppActionDescriptor save_pst_attach = mutatingDescriptor(
        QStringLiteral("email.save_pst_attachments"),
        QStringLiteral("Save PST/OST attachments"),
        QStringLiteral("Save all attachments of one PST/OST message to an existing directory"),
        QStringLiteral("email"));
    save_pst_attach.params_schema = savePstAttachmentsParamsSchema();
    add(save_pst_attach, savePstAttachments);

    // email.convert_ost: converts an OST/PST store to an MBOX mailbox via the app's OWN
    // OstConversionWorker. Reads through the fan-out-hardened PstParser; the worker sanitizes
    // folder segments and writes only into the required-new/empty output_directory. MBOX is a
    // local file format. Only ADDS files -> mutating, not destructive; no elevation. For
    // per-message files (eml/html/text/pdf/csv) use email.export_pst instead.
    AppActionDescriptor convert = mutatingDescriptor(
        QStringLiteral("email.convert_ost"),
        QStringLiteral("Convert an OST/PST store to MBOX"),
        QStringLiteral("Convert an OST/PST mail store into an MBOX mailbox another mail client "
                       "can import"),
        QStringLiteral("email"));
    convert.params_schema = convertOstParamsSchema();
    add(convert, convertOst);
}

// files.compress_zip / files.extract_zip: bound the model-facing blocker/warning lists and the
// input archive size (the extraction resource ceilings live inside the engine).
constexpr int kMaxArchiveMessages = 50;
constexpr int kMaxCompressSources = 4096;
constexpr qint64 kMaxArchiveInputBytes = 4LL * 1024 * 1024 * 1024;  // 4 GiB zip input

QJsonArray clampStringList(const QStringList& values, int max) {
    QJsonArray out;
    for (const QString& value : values) {
        if (out.size() >= max) {
            break;
        }
        out.append(value);
    }
    return out;
}

// Map an archive engine result into the tool result. The engine's own ok flag + blockers/warnings
// are the value channel (a failed op reports ok=false with the reason), so this never invents
// success: a compress/extract that hit any blocker is a failure.
AppActionResult buildArchiveResult(const FileExplorerArchiveResult& res, const QString& verb) {
    const QJsonObject data{
        {QStringLiteral("output_path"), res.output_path},
        {QStringLiteral("entries"), res.entries},
        {QStringLiteral("blocker_count"), static_cast<int>(res.blockers.size())},
        {QStringLiteral("warning_count"), static_cast<int>(res.warnings.size())},
        {QStringLiteral("blockers"), clampStringList(res.blockers, kMaxArchiveMessages)},
        {QStringLiteral("warnings"), clampStringList(res.warnings, kMaxArchiveMessages)}};
    if (res.ok) {
        return {true,
                QStringLiteral("%1 succeeded: %2 entr%3")
                    .arg(verb)
                    .arg(res.entries)
                    .arg(res.entries == 1 ? QStringLiteral("y") : QStringLiteral("ies")),
                data};
    }
    const QString reason = res.blockers.isEmpty() ? QStringLiteral("no blocker detail was recorded")
                                                  : res.blockers.first();
    return {false, QStringLiteral("%1 failed: %2").arg(verb, reason), data};
}

// Read the compress `sources` array. Fails CLOSED (via @p error) on a present-but-non-array value
// or any non-string entry rather than coercing a mistyped value to an empty/partial list --
// otherwise a bare-string sources, or a numeric entry, would silently collapse the source set.
// Empty (after trim) string entries are skipped; validateCompressInputs rejects an empty result.
QStringList compressSourcesFromArgs(const QJsonObject& args,
                                    std::optional<AppActionResult>& error) {
    error = std::nullopt;
    const QJsonValue raw_val = args.value(QStringLiteral("sources"));
    if (!raw_val.isArray()) {
        error = AppActionResult{
            false, QStringLiteral("sources must be an array of absolute file/folder paths"), {}};
        return {};
    }
    QStringList sources;
    for (const QJsonValue& value : raw_val.toArray()) {
        if (!value.isString()) {
            error = AppActionResult{false,
                                    QStringLiteral("each sources entry must be a string path"),
                                    {}};
            return {};
        }
        const QString path = value.toString().trimmed();
        if (!path.isEmpty()) {
            sources.append(path);
        }
    }
    return sources;
}

// Reject any compress source that is a network/UNC/device path (SMB/NTLM leak) or does not exist.
std::optional<AppActionResult> validateCompressSources(const QStringList& sources) {
    for (const QString& source : sources) {
        if (isNetworkOrDevicePath(source)) {
            return AppActionResult{
                false,
                QStringLiteral("compress_zip does not allow network/UNC or device sources: %1")
                    .arg(source),
                {}};
        }
        // Screen the leaf AND ancestors for a reparse point BEFORE the target-following exists(): a
        // symlink/junction -- at the source OR any ancestor -- to a UNC share would otherwise leak
        // the NTLM hash here (the engine safely skips symlink sources, but this validation runs
        // first).
        const QFileInfo info(source);
        if (pathReparseUnsafe(source)) {
            return AppActionResult{false,
                                   QStringLiteral("compress_zip does not allow a symlink/junction "
                                                  "source (or one in its path): %1")
                                       .arg(source),
                                   {}};
        }
        if (!info.exists()) {
            return AppActionResult{false, QStringLiteral("No such source: %1").arg(source), {}};
        }
    }
    return std::nullopt;
}

// Validate files.compress_zip inputs. Rejects network/UNC/device paths (SMB/NTLM leak), a
// non-.zip or already-existing output (compressToZip clobbers, and REMOVES the file on failure --
// so an existing file at zip_path is a data-loss hazard), a missing output parent dir, and any
// source that does not exist.
std::optional<AppActionResult> validateCompressInputs(const QStringList& sources,
                                                      const QString& zip_path) {
    if (sources.isEmpty() || zip_path.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("compress_zip requires 'sources' and 'output_path'"),
                               {}};
    }
    if (sources.size() > kMaxCompressSources) {
        return AppActionResult{
            false,
            QStringLiteral("compress_zip accepts at most %1 sources").arg(kMaxCompressSources),
            {}};
    }
    if (isNetworkOrDevicePath(zip_path)) {
        return AppActionResult{
            false, QStringLiteral("compress_zip does not allow network/UNC or device paths"), {}};
    }
    if (!FileExplorerArchiveService::isZipName(zip_path)) {
        return AppActionResult{false, QStringLiteral("output_path must end in .zip"), {}};
    }
    const QFileInfo zip_info(zip_path);
    // Screen the leaf AND ancestors before exists() (which follows a symlink/junction target -- at
    // the leaf OR any ancestor -- off-box, leaking the NTLM hash).
    if (pathReparseUnsafe(zip_path)) {
        return AppActionResult{
            false,
            QStringLiteral("output_path must not be a symlink or junction (or under one): %1")
                .arg(zip_path),
            {}};
    }
    if (zip_info.exists()) {
        return AppActionResult{
            false,
            QStringLiteral("output_path already exists (refusing to overwrite): %1").arg(zip_path),
            {}};
    }
    // TOCTOU residual: this exists() check is pathname-based, so a co-located local attacker could
    // plant a file at zip_path in the window before compressToZip opens it (the writer clobbers,
    // and removes on failure). Closing it atomically requires an exclusive-create (O_EXCL /
    // QSaveFile) at the point of open inside FileExplorerArchiveService::compressToZip; the reparse
    // guard above plus the human gate bound the exposure until then.
    if (!QFileInfo(zip_info.absolutePath()).isDir()) {
        return AppActionResult{
            false,
            QStringLiteral("output_path's parent directory does not exist: %1").arg(zip_path),
            {}};
    }
    return validateCompressSources(sources);
}

// Compress local files/folders into a new .zip. Drives the app's OWN FileExplorerArchiveService
// (static, synchronous, symlink-skipping, entry-capped). Mutating but not destructive: writes ONE
// new archive that must not already exist, never touches the sources.
AppActionResult compressZip(const QJsonObject& args) {
    std::optional<AppActionResult> sources_error;
    const QStringList sources = compressSourcesFromArgs(args, sources_error);
    if (sources_error) {
        return *sources_error;
    }
    const QString zip_path = args.value(QStringLiteral("output_path")).toString().trimmed();
    if (auto fail = validateCompressInputs(sources, zip_path)) {
        return *fail;
    }
    return buildArchiveResult(FileExplorerArchiveService::compressToZip(zip_path, sources),
                              QStringLiteral("Compress"));
}

// Extract a .zip into a NEW or EMPTY directory. Drives the app's OWN FileExplorerArchiveService,
// which is already hardened against zip-slip (absolute/traversal entries refused), pre-planted
// junction redirection, symlink entries, and zip-bombs (per-file/total-byte + entry-count
// ceilings). Mutating but not destructive: the new/empty-dir guard means nothing pre-existing is
// clobbered.
AppActionResult extractZip(const QJsonObject& args) {
    const QString archive_path = args.value(QStringLiteral("archive_path")).toString().trimmed();
    const QString destination_dir =
        args.value(QStringLiteral("destination_dir")).toString().trimmed();
    if (auto fail = validateExportPaths(archive_path,
                                        destination_dir,
                                        kMaxArchiveInputBytes,
                                        ExportPathLabels{QStringLiteral("extract_zip"),
                                                         QStringLiteral("archive"),
                                                         QStringLiteral("archive_path"),
                                                         QStringLiteral("destination_dir"),
                                                         QStringLiteral("extraction")})) {
        return *fail;
    }
    return buildArchiveResult(FileExplorerArchiveService::extractZip(archive_path, destination_dir),
                              QStringLiteral("Extract"));
}

QJsonObject compressZipParamsSchema() {
    QJsonObject sources_prop{
        {QStringLiteral("type"), QStringLiteral("array")},
        {QStringLiteral("description"),
         QStringLiteral("Absolute paths of the files/folders to add (folders are recursed)")},
        {QStringLiteral("items"), QJsonObject{{QStringLiteral("type"), QStringLiteral("string")}}}};
    QJsonObject properties{
        {QStringLiteral("sources"), sources_prop},
        {QStringLiteral("output_path"),
         stringProp(QStringLiteral("Absolute path of the .zip to create (must not exist)"))}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("sources"), QStringLiteral("output_path")}},
                       {QStringLiteral("additionalProperties"), false}};
}

QJsonObject extractZipParamsSchema() {
    QJsonObject properties{
        {QStringLiteral("archive_path"),
         stringProp(QStringLiteral("Absolute path to the .zip archive to extract"))},
        {QStringLiteral("destination_dir"),
         stringProp(QStringLiteral("Absolute path of a NEW or EMPTY directory to extract "
                                   "into"))}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"),
                        QJsonArray{QStringLiteral("archive_path"),
                                   QStringLiteral("destination_dir")}},
                       {QStringLiteral("additionalProperties"), false}};
}

QJsonObject deleteToRecycleBinParamsSchema() {
    QJsonObject properties{
        {QStringLiteral("path"),
         stringProp(QStringLiteral("Absolute path to the single file or directory to move to the "
                                   "Recycle Bin (no wildcards)"))}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), properties},
                       {QStringLiteral("required"), QJsonArray{QStringLiteral("path")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Validate a model-supplied recycle target. Returns an error result to short-circuit on, or nullopt
// when the path is safe to send to the Recycle Bin. Every check runs BEFORE the shell op so a
// prompt-injected path cannot cause an unintended delete or a credential leak:
//   - reject an embedded NUL -- sendPathToRecycleBin double-null-terminates pFrom, so a NUL would
//     split it into a MULTI-item delete list (deleting more than the validated item);
//   - reject '*'/'?' -- SHFileOperation EXPANDS wildcards, so one call could delete many files;
//   - require an ABSOLUTE path -- a relative one resolves against the process CWD (unknown target);
//   - reject UNC/device + a leaf-or-ancestor symlink/junction (reparse -> NTLM leak, or off-tree);
//   - resolve to the OS-canonical path (what the shell actually acts on) and refuse a drive/volume
//     root. Validating the canonical string -- not the lexical one -- closes the mismatch where a
//     trailing-dot/space form ("C:\\...", "C:\\ .") survives a lexical isRoot() check yet Win32
//     canonicalizes it to the volume root.
// @param canonical_out On success, the OS-canonical path to hand to sendPathToRecycleBin, so the op
//        validates and deletes the SAME string.
// Real on-disk path of @p path with every ancestor junction/symlink resolved, WITHOUT following a
// leaf reparse point, read through an open handle -- mirrors cleanup_worker's delete-time check.
// Empty when the object cannot be opened (locked/raced/denied) or the name cannot be read, which
// the caller treats as fail-closed.
QString recycleFinalPathByHandle(const QString& path) {
    constexpr int kFinalPathInitialChars = 1024;  // initial GetFinalPathNameByHandleW buffer
    constexpr int kExtendedUncPrefixLength = 8;   // length of the "\\?\UNC\" prefix
    constexpr int kExtendedPathPrefixLength = 4;  // length of the "\\?\" prefix
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),
                                      FILE_READ_ATTRIBUTES,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr,
                                      OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
                                      nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return {};
    }
    std::wstring buffer(kFinalPathInitialChars, L'\0');
    const DWORD flags = FILE_NAME_NORMALIZED | VOLUME_NAME_DOS;
    DWORD length =
        GetFinalPathNameByHandleW(handle, buffer.data(), static_cast<DWORD>(buffer.size()), flags);
    if (length > buffer.size()) {
        buffer.resize(length);
        length = GetFinalPathNameByHandleW(
            handle, buffer.data(), static_cast<DWORD>(buffer.size()), flags);
    }
    CloseHandle(handle);
    if (length == 0 || length > buffer.size()) {
        return {};
    }
    QString resolved = QString::fromWCharArray(buffer.data(), static_cast<int>(length));
    if (resolved.startsWith(QStringLiteral("\\\\?\\UNC\\"))) {
        return QStringLiteral("\\\\") + resolved.mid(kExtendedUncPrefixLength);
    }
    if (resolved.startsWith(QStringLiteral("\\\\?\\"))) {
        return resolved.mid(kExtendedPathPrefixLength);
    }
    return resolved;
}

// Delete-TIME by-handle re-verification for the recycle op. filePathDeletionRefusal screened the
// path STRING at validate time, but SHFileOperationW acts on the path by NAME later, re-resolving
// it -- a local attacker who swaps an ANCESTOR directory into a junction between validate and the
// shell call makes the same string resolve to a DIFFERENT real target. Immediately before the shell
// op, open a handle to the canonical path and read its REAL resolved name, then refuse when it
// cannot be resolved, lands in a protected/critical/root/UNC location, or no longer matches the
// validated path. Mirrors cleanupHandleRedirectRefusal used by the permanent-delete worker.
std::optional<AppActionResult> recycleHandleRedirectRefusal(const QString& canonical) {
    const QString final_path = recycleFinalPathByHandle(canonical);
    const QString refusal = cleanupHandleRedirectRefusal(canonical, final_path);
    if (!refusal.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("Refusing to recycle %1: %2").arg(canonical, refusal),
                               {}};
    }
    return std::nullopt;
}

// Screen the RESOLVED (canonical) recycle target: refuse a drive/volume root, and route it through
// the shared file-deletion denylist so this generic recycle op refuses the same protected locations
// the leftover-cleanup path does (the Windows system tree, boot/system-critical paths, and shared
// system/user ROOT directories -- Program Files, Users, ProgramData, ...). Screening the canonical
// (not lexical) path closes trailing-dot/alias evasion. Split out so validateRecycleTarget stays
// within the complexity budget.
std::optional<AppActionResult> canonicalRecycleRefusal(const QString& canonical) {
    if (QDir(canonical).isRoot()) {
        return AppActionResult{
            false,
            QStringLiteral("Refusing to recycle a drive/volume root: %1").arg(canonical),
            {}};
    }
    const QString protectedRefusal = filePathDeletionRefusal(canonical);
    if (!protectedRefusal.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("Refusing to recycle a protected location (%1): %2")
                                   .arg(protectedRefusal, canonical),
                               {}};
    }
    return std::nullopt;
}

std::optional<AppActionResult> validateRecycleTarget(const QString& path, QString& canonical_out) {
    if (path.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("delete_to_recycle_bin requires a 'path' argument"),
                               {}};
    }
    if (path.contains(QChar(QChar::Null))) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "delete_to_recycle_bin path must not contain a null character"),
                               {}};
    }
    if (path.contains(QLatin1Char('*')) || path.contains(QLatin1Char('?'))) {
        return AppActionResult{
            false,
            QStringLiteral("delete_to_recycle_bin does not allow wildcard paths ('*' or '?'); pass "
                           "one exact file or directory"),
            {}};
    }
    if (isNetworkOrDevicePath(path)) {
        return AppActionResult{
            false,
            QStringLiteral("delete_to_recycle_bin does not allow network/UNC or device paths"),
            {}};
    }
    const QFileInfo info(path);
    if (!info.isAbsolute()) {
        return AppActionResult{false,
                               QStringLiteral("path must be an absolute path: %1").arg(path),
                               {}};
    }
    // Reparse screen BEFORE canonicalFilePath() (a following resolve): a symlink/junction to a UNC
    // target would leak the NTLM hash on the resolve.
    if (pathReparseUnsafe(path)) {
        return AppActionResult{
            false,
            QStringLiteral("path must not be a symlink or junction (or under one): %1").arg(path),
            {}};
    }
    // canonicalFilePath() returns the real on-disk path (trailing dots/spaces stripped, "."/".."
    // resolved) or empty if it does not exist -- this replaces the exists() check AND matches what
    // SHFileOperationW canonicalizes the path to, so the root check below cannot be lexically
    // evaded.
    const QString canonical = info.canonicalFilePath();
    if (canonical.isEmpty()) {
        return AppActionResult{false,
                               QStringLiteral("No such file or directory: %1").arg(path),
                               {}};
    }
    if (const std::optional<AppActionResult> refused = canonicalRecycleRefusal(canonical)) {
        return refused;
    }
    canonical_out = canonical;
    return std::nullopt;
}

// files.delete_to_recycle_bin: move ONE file or directory to the Windows Recycle Bin via the app's
// OWN sendPathToRecycleBin (SHFileOperationW FO_DELETE + FOF_ALLOWUNDO -- recoverable). Marked
// destructive so the panel gate requires a human confirm. All path guards live in
// validateRecycleTarget above, which also yields the canonical path the delete acts on.
AppActionResult deleteToRecycleBin(const QJsonObject& args) {
    const QString path = args.value(QStringLiteral("path")).toString().trimmed();
    QString canonical;
    if (const std::optional<AppActionResult> invalid = validateRecycleTarget(path, canonical)) {
        return *invalid;
    }
    const QFileInfo info(canonical);
    // Capture the type BEFORE the delete -- after it, the item is gone.
    const bool was_directory = info.isDir();
    const QString name = info.fileName();
    // Re-verify by-handle IMMEDIATELY before the shell op: the string checks above ran at validate
    // time, but SHFileOperationW re-resolves the name, so an ancestor junction/symlink swapped in
    // since would redirect the delete. Refuse if the real target no longer matches or is protected.
    if (const std::optional<AppActionResult> redirected = recycleHandleRedirectRefusal(canonical)) {
        return *redirected;
    }
    if (!sendPathToRecycleBin(canonical)) {
        return {false,
                QStringLiteral("Could not move %1 to the Recycle Bin (it may be in use, protected, "
                               "or on a volume with no Recycle Bin)")
                    .arg(name),
                {}};
    }
    const QJsonObject data{{QStringLiteral("path"), canonical},
                           {QStringLiteral("was_directory"), was_directory},
                           {QStringLiteral("recycled"), true}};
    return {true, QStringLiteral("Moved %1 to the Recycle Bin").arg(name), data};
}

// Register the file-archive ops (zip compress/extract). Split out to keep
// registerMutatingAppActionsInto within the length budget.
void registerFileMutatingOps(const AddMutatingActionFn& add) {
    // files.compress_zip: writes ONE new .zip (guarded to not exist), never touches the sources ->
    // mutating, not destructive, no elevation.
    AppActionDescriptor compress = mutatingDescriptor(
        QStringLiteral("files.compress_zip"),
        QStringLiteral("Compress files into a .zip"),
        QStringLiteral("Create a new .zip archive from local files/folders (folders recursed)"),
        QStringLiteral("files"));
    compress.params_schema = compressZipParamsSchema();
    add(compress, compressZip);

    // files.extract_zip: extracts into a new/empty dir (zip-slip/bomb hardened in the engine),
    // never overwrites existing files -> mutating, not destructive, no elevation.
    AppActionDescriptor extract =
        mutatingDescriptor(QStringLiteral("files.extract_zip"),
                           QStringLiteral("Extract a .zip"),
                           QStringLiteral("Extract a .zip archive into a new or empty directory"),
                           QStringLiteral("files"));
    extract.params_schema = extractZipParamsSchema();
    add(extract, extractZip);

    // files.delete_to_recycle_bin: moves ONE file/dir to the Recycle Bin (recoverable) -> mutating
    // + destructive (the panel gate requires a human confirm). NOT catastrophic (recoverable,
    // single target) and no elevation (per-user bin). Wildcard/absolute/reparse/root guards are in
    // the thunk. Permanent only on a volume that has no Recycle Bin -- called out in the
    // description.
    AppActionDescriptor recycle = mutatingDescriptor(
        QStringLiteral("files.delete_to_recycle_bin"),
        QStringLiteral("Delete to Recycle Bin"),
        QStringLiteral(
            "Move one file or directory to the Windows Recycle Bin (recoverable from the "
            "bin; permanent if the volume has no Recycle Bin)"),
        QStringLiteral("files"));
    recycle.params_schema = deleteToRecycleBinParamsSchema();
    recycle.destructive = true;
    add(recycle, deleteToRecycleBin);
}

}  // namespace

std::optional<AppActionResult> validatePartitionApplyArgs(const QJsonObject& args) {
    // Enforce the schema's additionalProperties:false, which nothing on the app-action path
    // applies otherwise. A misspelled key ("dryrun", "dry-run") would otherwise be silently
    // ignored, dry_run would default to false, and the catastrophic confirm dialog would render
    // the bogus key while a REAL elevated, data-erasing apply runs. Fail closed on any unknown key.
    static const QStringList kAllowedApplyArgs = {QStringLiteral("operation"),
                                                  QStringLiteral("disk_number"),
                                                  QStringLiteral("partition_number"),
                                                  QStringLiteral("offset_bytes"),
                                                  QStringLiteral("size_bytes"),
                                                  QStringLiteral("payload"),
                                                  QStringLiteral("confirm_layout_hash"),
                                                  QStringLiteral("dry_run")};
    const QStringList argument_keys = args.keys();
    const auto unknown_key = std::ranges::find_if(argument_keys, [](const QString& key) {
        return !kAllowedApplyArgs.contains(key);
    });
    if (unknown_key != argument_keys.cend()) {
        return AppActionResult{false,
                               QStringLiteral(
                                   "Unknown argument '%1' for apply_operation (allowed: %2)")
                                   .arg(*unknown_key, kAllowedApplyArgs.join(QStringLiteral(", "))),
                               {}};
    }
    if (!args.value(QStringLiteral("disk_number")).isDouble()) {
        return AppActionResult{false,
                               QStringLiteral("apply_operation requires a numeric 'disk_number'"),
                               {}};
    }
    if (args.value(QStringLiteral("disk_number")).toInt(-1) < 0) {
        return AppActionResult{false,
                               QStringLiteral("disk_number must be a non-negative integer"),
                               {}};
    }
    if (args.contains(QStringLiteral("partition_number")) &&
        args.value(QStringLiteral("partition_number")).toInt(-1) < 0) {
        return AppActionResult{false,
                               QStringLiteral("partition_number must be a non-negative integer"),
                               {}};
    }
    if (std::optional<AppActionResult> byte_error = nonNegativeByteArgsError(args)) {
        return byte_error;
    }
    return partitionApplyGateArgsError(args);
}

QString flashImageRefusal(WindowsUSBCreator::InstallImageCheck install_image) {
    switch (install_image) {
    case WindowsUSBCreator::InstallImageCheck::NotFound:
        return {};
    case WindowsUSBCreator::InstallImageCheck::Found:
        return QStringLiteral(
            "flash_image writes an image byte for byte, and a Windows install ISO written that way "
            "does not boot. Nothing was changed. Use the Image Flasher tab, which builds Windows "
            "install media from it.");
    case WindowsUSBCreator::InstallImageCheck::Failed:
        break;
    }
    return QStringLiteral(
        "flash_image could not look inside the image to tell whether it is a Windows install ISO, "
        "so nothing was changed. The bundled 7-Zip tool may be missing from the application "
        "folder.");
}

FlashTargetResolution resolveFlashTarget(const PartitionInventory& inventory, int disk_number) {
    const auto refuse = [](const QString& message) {
        FlashTargetResolution resolution;
        resolution.ok = false;
        resolution.error = {false, message, {}};
        return resolution;
    };
    if (disk_number < 0) {
        return refuse(QStringLiteral("flash_image requires a non-negative disk_number"));
    }
    // A degraded/partial inventory scan cannot be trusted to have populated the safety
    // flags (Get-Disk IsSystem/IsBoot coerce null -> false), so refuse rather than risk
    // flashing the OS disk on a scan that half-failed.
    if (!inventory.warnings.isEmpty()) {
        return refuse(
            QStringLiteral("Refusing to flash: the disk inventory scan reported "
                           "warnings and cannot be trusted to identify the system disk"));
    }
    const auto target_it =
        std::ranges::find_if(inventory.disks, [disk_number](const PartitionDiskInfo& disk) {
            return static_cast<int>(disk.disk_number.value()) == disk_number;
        });
    const PartitionDiskInfo* target = target_it == inventory.disks.cend() ? nullptr : &(*target_it);
    if (target == nullptr) {
        return refuse(QStringLiteral("No physical disk with number %1 was found").arg(disk_number));
    }
    if (const QString reason = unsafeFlashReason(*target, systemDriveLetter()); !reason.isEmpty()) {
        return refuse(QStringLiteral("Refusing to flash disk %1 (%2): %3")
                          .arg(disk_number)
                          .arg(target->model, reason));
    }
    FlashTargetResolution resolution;
    resolution.ok = true;
    resolution.device_path = QStringLiteral("\\\\.\\PhysicalDrive%1").arg(disk_number);
    resolution.description = flashTargetDescription(disk_number, *target);
    return resolution;
}

bool isSafePackageFullName(const QString& name) {
    // Appx names are ASCII alphanumerics plus '.' '_' '-' and, for a provisioned (DISM
    // PackageName) neutral ResourceId, '~' (e.g. Foo_1.0_neutral_~_8wekyb3d8bbwe). All are
    // inert inside a single-quoted PowerShell string. Reject anything else (quotes, spaces,
    // ';', backticks, '$', newlines) so the value can never break out of the -Package '<...>'
    // argument.
    constexpr int kMaxPackageFullNameLength = 256;
    static const QRegularExpression kPackageRe(QStringLiteral("\\A[A-Za-z0-9][A-Za-z0-9._~-]*\\z"));
    return !name.isEmpty() && name.size() <= kMaxPackageFullNameLength &&
           kPackageRe.match(name).hasMatch();
}

std::optional<AppActionResult> resolveWin32ProgramFromList(const QVector<ProgramInfo>& programs,
                                                           const QString& name,
                                                           ProgramInfo& out) {
    const Win32MatchSummary summary = collectWin32Matches(programs, name);
    if (summary.distinct_commands.size() == 1) {
        out = summary.representative;
        return std::nullopt;
    }
    if (summary.distinct_commands.size() > 1) {
        // Two genuinely different programs share this display name (e.g. an x86/x64 pair or two
        // "Updater"s): refuse rather than silently remove the wrong one.
        return AppActionResult{false,
                               QStringLiteral("'%1' matches %2 distinct installed programs; use a "
                                              "more specific name or the GUI uninstall panel")
                                   .arg(name)
                                   .arg(summary.distinct_commands.size()),
                               {}};
    }
    // No silently-uninstallable match. Distinguish the reasons for an actionable message.
    if (summary.saw_system_component) {
        return AppActionResult{false,
                               QStringLiteral("'%1' is a protected Windows system component; "
                                              "uninstall it from the GUI panel, not headless")
                                   .arg(name),
                               {}};
    }
    if (!summary.saw_name) {
        return AppActionResult{false,
                               QStringLiteral("No installed Win32 program named '%1'").arg(name),
                               {}};
    }
    return AppActionResult{false,
                           QStringLiteral("'%1' has no silent uninstall command (its uninstaller "
                                          "is interactive and cannot run headless); use the GUI "
                                          "uninstall panel")
                               .arg(name),
                           {}};
}

PartitionApplyResolution resolvePartitionApplyTarget(const PartitionInventory& inventory,
                                                     int disk_number,
                                                     const QString& confirm_layout_hash) {
    const auto refuse = [](const QString& message) {
        PartitionApplyResolution resolution;
        resolution.ok = false;
        resolution.error = {false, message, {}};
        return resolution;
    };
    if (disk_number < 0) {
        return refuse(QStringLiteral("apply_operation requires a non-negative disk_number"));
    }
    // A degraded/partial scan cannot be trusted to have set the safety flags (Get-Disk
    // IsSystem/IsBoot coerce null -> false), so refuse rather than risk the OS disk.
    if (!inventory.warnings.isEmpty()) {
        return refuse(
            QStringLiteral("Refusing to apply: the disk inventory scan reported warnings and "
                           "cannot be trusted to identify the system disk"));
    }
    // Drift guard (mirrors PartitionOperationQueue::canApply): the layout the model
    // reasoned about must still be the current one, or a stale disk_number could target
    // a different disk than was previewed.
    if (confirm_layout_hash != inventory.layout_hash) {
        return refuse(
            QStringLiteral("Refusing to apply: the disk layout changed since it was previewed "
                           "(confirm_layout_hash does not match the current inventory); re-run "
                           "preview_operation and retry"));
    }
    const auto target_it =
        std::ranges::find_if(inventory.disks, [disk_number](const PartitionDiskInfo& disk) {
            return static_cast<int>(disk.disk_number.value()) == disk_number;
        });
    const PartitionDiskInfo* target = target_it == inventory.disks.cend() ? nullptr : &(*target_it);
    if (target == nullptr) {
        return refuse(QStringLiteral("No physical disk with number %1 was found").arg(disk_number));
    }
    // Reuse the flash OS-disk denylist: refuse the system/boot disk, dynamic / Storage
    // Spaces members, read-only disks, and any disk hosting a system/boot/EFI partition
    // or the running OS volume. Envelope: any non-system disk (use the GUI for the OS disk).
    if (const QString reason = unsafeFlashReason(*target, systemDriveLetter()); !reason.isEmpty()) {
        return refuse(QStringLiteral("Refusing to apply to disk %1 (%2): %3")
                          .arg(disk_number)
                          .arg(target->model, reason));
    }
    PartitionApplyResolution resolution;
    resolution.ok = true;
    resolution.device_path = QStringLiteral("\\\\.\\PhysicalDrive%1").arg(disk_number);
    resolution.description = flashTargetDescription(disk_number, *target);
    return resolution;
}

// ---------------------------------------------------------------------------
// diagnostics.create_restore_point: create a System Restore checkpoint.
// ---------------------------------------------------------------------------

// The engine (RestorePointManager) silently truncates the label to 64 chars; enforce the same
// bound here (schema + op guard) so the op never reports a full description the engine shortened.
constexpr int kMaxRestorePointDescriptionChars = 64;

static QJsonObject createRestorePointParamsSchema() {
    QJsonObject desc_prop{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("minLength"), 1},
        {QStringLiteral("maxLength"), kMaxRestorePointDescriptionChars},
        {QStringLiteral("description"),
         QStringLiteral(
             "Label for the restore point (1-64 chars), e.g. \"Before driver update\"")}};
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"),
                        QJsonObject{{QStringLiteral("description"), desc_prop}}},
                       {QStringLiteral("required"), QJsonArray{QStringLiteral("description")}},
                       {QStringLiteral("additionalProperties"), false}};
}

// Create a Windows System Restore checkpoint via RestorePointManager (the same engine the app uses
// to protect its own destructive ops). SYNC + bounded (a single Checkpoint-Computer PowerShell call
// with a 2-min ceiling in the engine). The model-supplied description is REQUIRED non-empty (the
// engine Q_ASSERTs on empty, which would abort a Debug build) and is escaped by the engine before
// it reaches PowerShell (single-quote doubling inside a single-quoted -Command). Mutating +
// requires_admin (Checkpoint-Computer needs elevation, checked inside the engine too); NOT
// destructive (it ADDS a recovery checkpoint, removes nothing) and not catastrophic -- the panel
// gate fires at the Assisted-confirm tier. Honesty: a disabled System Restore, a missing elevation,
// the once-per-24h throttle, or any PowerShell failure are each reported as an honest failure via
// the captured restorePointFailed signal, never a false success.
static AppActionResult createRestorePoint(const QJsonObject& args) {
    const QString description = args.value(QStringLiteral("description")).toString().trimmed();
    if (description.isEmpty()) {
        return {false,
                QStringLiteral("create_restore_point requires a non-empty 'description'"),
                {}};
    }
    if (description.size() > kMaxRestorePointDescriptionChars) {
        return {false,
                QStringLiteral("'description' must be %1 characters or fewer")
                    .arg(kMaxRestorePointDescriptionChars),
                {}};
    }

    RestorePointManager manager;
    if (!manager.isSystemRestoreEnabled()) {
        return {false,
                QStringLiteral("System Restore is disabled on this system; enable it before "
                               "creating a restore point"),
                {}};
    }

    QString error_text;
    QObject::connect(&manager,
                     &RestorePointManager::restorePointFailed,
                     &manager,
                     [&error_text](const QString& error) {
                         if (error_text.isEmpty()) {
                             error_text = error;
                         }
                     });

    if (!manager.createRestorePoint(description)) {
        return {false,
                error_text.isEmpty()
                    ? QStringLiteral("Failed to create restore point (creating one needs "
                                     "administrator rights; run S.A.K. elevated)")
                    : error_text,
                {}};
    }
    return {true,
            QStringLiteral("Created system restore point '%1'").arg(description),
            QJsonObject{{QStringLiteral("description"), description}}};
}

// Register the diagnostics-mutating ops. Split out to keep registerMutatingAppActionsInto within
// the length budget.
static void registerDiagnosticsMutatingOps(const AddMutatingActionFn& add) {
    // diagnostics.create_restore_point: creates a System Restore checkpoint -> mutating +
    // requires_admin, but NOT destructive (it adds a recovery point, removes nothing) and not
    // catastrophic. The gate fires at the Assisted-confirm tier.
    AppActionDescriptor restore_point = mutatingDescriptor(
        QStringLiteral("diagnostics.create_restore_point"),
        QStringLiteral("Create a system restore point"),
        QStringLiteral("Create a Windows System Restore checkpoint (a recovery point to roll back "
                       "to); adds a checkpoint, changes no user data"),
        QStringLiteral("diagnostics"));
    restore_point.params_schema = createRestorePointParamsSchema();
    restore_point.requires_admin = true;  // Checkpoint-Computer needs elevation; additive, not
                                          // destructive
    add(restore_point, createRestorePoint);
}

// Register the imaging-mutating ops. Split out to keep registerMutatingAppActionsInto within the
// length budget.
static void registerImagingMutatingOps(const AddMutatingActionFn& add) {
    // imaging.flash_image: OVERWRITES an entire physical disk with a disk image ->
    // destructive + CATASTROPHIC (forces a human confirm even in Unattended) +
    // requires_admin (raw disk write). The system/boot disk and read-only disks are
    // refused by resolveFlashTarget before any device is touched.
    AppActionDescriptor flash = mutatingDescriptor(
        QStringLiteral("imaging.flash_image"),
        QStringLiteral("Flash a disk image"),
        QStringLiteral("Write a disk image to a physical drive, ERASING all data on it"),
        QStringLiteral("imaging"));
    flash.params_schema = flashParamsSchema();
    flash.destructive = true;
    flash.catastrophic = true;
    flash.requires_admin = true;
    add(flash, flashImage);

    // imaging.restore_recoverable: recover carved files (from imaging.scan_recoverable) out of an
    // offline disk-image FILE into a directory. Reads the image READ-ONLY (hashed before+after to
    // prove it was not mutated) and only ADDS files (overwrite forced off; derived output names) ->
    // mutating but NOT destructive, no elevation.
    AppActionDescriptor restore = mutatingDescriptor(
        QStringLiteral("imaging.restore_recoverable"),
        QStringLiteral("Recover files from a disk image"),
        QStringLiteral(
            "Recover carved files (from imaging.scan_recoverable) out of an offline "
            "disk-image file into a directory; reads the image read-only, only adds files"),
        QStringLiteral("imaging"));
    restore.params_schema = restoreRecoverableParamsSchema();
    add(restore, restoreRecoverable);
}

// The three profile-ops registrations: the live wizards get action ids in the
// same change as the new offline rescue. A backup only ADDS files under a chosen
// destination, so it is mutating, not destructive. A restore is destructive:
// mode=replace_destination overwrites a live user's existing files and AppData is
// always overwritten, so a human confirms it even in unattended mode. The
// descriptions carry the honesty promises the wizard makes: NTUSER.DAT is not
// stored, so settings hive data never crosses machines.
static void registerUserProfileMutatingOps(const AddMutatingActionFn& add) {
    AppActionDescriptor live = mutatingDescriptor(
        QStringLiteral("backup_user_profiles"),
        QStringLiteral("Back up user profiles from this PC"),
        QStringLiteral("Back up selected LOCAL profiles of this PC into an existing directory, "
                       "using the same worker and filters as the wizard. NTUSER.DAT and other "
                       "registry hives are never stored -- files and app data only."),
        QStringLiteral("profiles"));
    live.params_schema = backupUserProfilesParamsSchema();
    add(live, [](const QJsonObject& args, const AppActionCancelCheck& should_cancel) {
        return backupUserProfiles(args, should_cancel);
    });

    AppActionDescriptor offline = mutatingDescriptor(
        QStringLiteral("backup_offline_profiles"),
        QStringLiteral("Rescue user profiles from an offline Windows installation"),
        QStringLiteral(
            "Back up LOCAL profiles from another Windows installation on a disk or drive, "
            "through the same worker as the wizard. Requires administrator; a BitLocker-locked "
            "source must be unlocked first (wizard unlock). Domain and Entra ID "
            "profiles are listed as skipped. A volume that cannot be read is refused with the "
            "reason, never reported as empty."),
        QStringLiteral("profiles"));
    offline.params_schema = backupOfflineProfilesParamsSchema();
    offline.requires_admin = true;
    add(offline, [](const QJsonObject& args, const AppActionCancelCheck& should_cancel) {
        return backupOfflineProfiles(args, should_cancel);
    });

    AppActionDescriptor restore_profiles = mutatingDescriptor(
        QStringLiteral("restore_user_profiles"),
        QStringLiteral("Restore a user-profile backup"),
        QStringLiteral("Restore a user_profiles backup (manifest.json verified first) onto local "
                       "accounts of this PC, through the same worker as the wizard. Writes files "
                       "into profiles and can overwrite existing ones (AppData always; every "
                       "file with mode=replace_destination); the registry hive is not part of a "
                       "backup, so restored "
                       "profiles keep their own settings hive."),
        QStringLiteral("profiles"));
    restore_profiles.params_schema = restoreUserProfilesParamsSchema();
    restore_profiles.destructive = true;
    add(restore_profiles, [](const QJsonObject& args, const AppActionCancelCheck& should_cancel) {
        return restoreUserProfiles(args, should_cancel);
    });
}

int registerMutatingAppActionsInto(AppActionRegistry& registry) {
    int registered = 0;
    const AddMutatingActionFn add{
        .add_plain =
            [&](const AppActionDescriptor& descriptor, AppActionInvoke invoke) {
                if (registry.registerAction(descriptor, std::move(invoke))) {
                    ++registered;
                }
            },
        .add_cancellable =
            [&](const AppActionDescriptor& descriptor, AppActionCancellableInvoke invoke) {
                if (registry.registerCancellableAction(descriptor, std::move(invoke))) {
                    ++registered;
                }
            }};

    registerEmailMutatingOps(add);

    // organizer.organize_directory: relocates existing user files into category
    // subfolders (a bulk, not-trivially-undoable filesystem change) -> destructive.
    // "overwrite" is refused so it never replaces a file; no elevation needed.
    AppActionDescriptor organize = mutatingDescriptor(
        QStringLiteral("organizer.organize_directory"),
        QStringLiteral("Organize a directory"),
        QStringLiteral("Move a directory's top-level files into category subfolders by extension"),
        QStringLiteral("organizer"));
    organize.params_schema = organizeParamsSchema();
    organize.destructive = true;
    add(organize, organizeDirectory);

    registerImagingMutatingOps(add);
    registerUserProfileMutatingOps(add);

    // partition.apply_operation: applies ONE partition-layout op (diskpart/format/etc.) to
    // a disk -> destructive + CATASTROPHIC (forces a human confirm even in Unattended) +
    // requires_admin (raw disk write). resolvePartitionApplyTarget refuses the
    // OS/dynamic/read-only disk + a drifted/degraded scan; the safety validator + script
    // builder + the generated script's own IsSystem/IsBoot guard are further independent
    // layers. The op runs on a PartitionApplyWorker thread (cancellable, bounded teardown);
    // dry_run=true returns the script without elevating or writing.
    AppActionDescriptor apply = mutatingDescriptor(
        QStringLiteral("partition.apply_operation"),
        QStringLiteral("Apply a partition operation"),
        QStringLiteral("Apply one disk/partition-layout operation (create/delete/format/resize/"
                       "wipe/...) to a NON-system disk; ERASES data. Refused on the OS disk. Pass "
                       "dry_run=true to get the exact script without running it."),
        QStringLiteral("partition"));
    apply.params_schema = applyParamsSchema();
    apply.destructive = true;
    apply.catastrophic = true;
    apply.requires_admin = true;
    add(apply, applyPartitionOperation);

    registerDiagnosticsMutatingOps(add);
    registerSoftwareOps(add);
    registerNetworkMutatingOps(add);
    registerFileMutatingOps(add);

    return registered;
}

}  // namespace sak
