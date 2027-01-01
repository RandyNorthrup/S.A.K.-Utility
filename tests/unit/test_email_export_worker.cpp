// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_export_worker.cpp
/// @brief Unit tests for the email export worker

#include "sak/email_constants.h"
#include "sak/email_export_worker.h"
#include "sak/email_types.h"
#include "sak/mbox_parser.h"
#include "sak/no_follow_fs.h"
#include "sak/pst_parser.h"

#include "../support/junction_fixture.h"
#include "../support/pst_store_builder.h"

#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTime>
#include <QTimeZone>
#include <QtTest/QtTest>

#include <optional>

using namespace sak::pst_fixture;

namespace {

const sak::PstFolder* folderNamed(const sak::PstFolderTree& tree, const QString& name) {
    for (const sak::PstFolder& folder : tree) {
        if (folder.display_name == name) {
            return &folder;
        }
        if (const auto* found = folderNamed(folder.children, name)) {
            return found;
        }
    }
    return nullptr;
}

}  // namespace

class TestEmailExportWorker : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // -- Config Defaults -------------------------------------------------
    void configDefaults();
    void configCsvOptions();
    void configAttachmentOptions();
    void configEmlOptions();

    // -- Result Defaults -------------------------------------------------
    void resultDefaults();
    void resultPopulation();

    // -- Cancel ----------------------------------------------------------
    void cancelBeforeExportDoesNotPoisonNextExport();
    void cancelDuringMboxExportStampsPartialOutput();

    // -- Export With Null Parser -----------------------------------------
    void exportWithNullPstParserFailsClosed();
    void exportWithNullMboxParserFailsClosed();

    // -- Export With Empty Config ----------------------------------------
    void exportWithEmptyOutputPathFailsClosed();

    // -- Format Coverage -------------------------------------------------
    void allExportFormatValuesAreDistinct();

    // -- B7-25/27: real MBOX export with a readable attachment -----------
    void mboxExportWithAttachmentSucceeds();

    // -- eml_include_headers wiring --------------------------------------
    void emlExportRespectsIncludeHeaders();

    // -- B7: MBOX must reject non-per-message formats, not coerce to EML --
    void mboxRejectsNonMessageFormat();
    void sidecarAttachmentsNeverFollowAJunction();
    void junctionOutputFolderIsRefused();
    void csvExportRefusesAJunctionAtItsName();
    void icsExportRefusesAJunctionAtItsName();
    void textExportsEndLinesWithPlainCrlf();
    void csvExportReplacesAFileLinkAtItsNameNeverWritingThroughIt();
    void icsExportReplacesAFileLinkAtItsNameNeverWritingThroughIt();
    void plainTextExportSkipsANameADanglingJunctionHolds();
    void plainTextExportSkipsANameADanglingFileLinkHolds();
    void csvExportIntoAJunctionedOutputFolderWritesNothing();
    void outputFolderIsNeverMadeThroughAJunction();
    void attachmentFolderIsNeverMadeThroughAJunction();

private:
    void plainTextExportSkipsANameADanglingLink(bool file_link);
};

namespace {

// One MBOX message carrying a base64 attachment ("Hello Attach") in a multipart/mixed body,
// plus an INLINE image part with a Content-ID -- the shape the skip_inline_images option
// exists to filter (a signature logo or a tracking pixel), and which no fixture anywhere in
// the suite produced before, leaving that filter measured-dead.
QByteArray attachmentMboxFixture() {
    QByteArray content;
    content += "From sender@example.com Mon Jan  1 00:00:00 2024\r\n";
    content += "From: A <a@example.com>\r\n";
    content += "To: B <b@example.com>\r\n";
    content += "Subject: Has Attachment\r\n";
    content += "Date: Mon, 01 Jan 2024 00:00:00 +0000\r\n";
    content += "MIME-Version: 1.0\r\n";
    content += "Content-Type: multipart/mixed; boundary=\"BOUND\"\r\n";
    content += "\r\n";
    content += "--BOUND\r\n";
    content += "Content-Type: text/plain; charset=UTF-8\r\n";
    content += "\r\n";
    content += "Body text.\r\n";
    content += "--BOUND\r\n";
    content += "Content-Type: text/html; charset=UTF-8\r\n";
    content += "\r\n";
    content += "<p>Body text.</p><img src=\"cid:logo@example.com\">\r\n";
    // image/* is non-text, so MboxParser routes this to appendAttachment despite the
    // "inline" disposition, and records the Content-ID. The HTML above is what makes it inline.
    content += "--BOUND\r\n";
    content += "Content-Type: image/png; name=\"logo.png\"\r\n";
    content += "Content-Transfer-Encoding: base64\r\n";
    content += "Content-Disposition: inline; filename=\"logo.png\"\r\n";
    content += "Content-ID: <logo@example.com>\r\n";
    content += "\r\n";
    content += "SW5saW5lTG9nbw==\r\n";  // "InlineLogo"
    content += "--BOUND\r\n";
    content += "Content-Type: application/octet-stream; name=\"data.bin\"\r\n";
    content += "Content-Transfer-Encoding: base64\r\n";
    content += "Content-Disposition: attachment; filename=\"data.bin\"\r\n";
    content += "\r\n";
    content += "SGVsbG8gQXR0YWNo\r\n";  // "Hello Attach"
    content += "--BOUND--\r\n";
    return content;
}

// One plain-text MBOX message whose Subject is the value the include-headers switch must hide.
// It carries Cc and Message-ID as well: clearEmlHeaderFields clears eight fields, but
// EmlWriter::appendHeader returns early on an EMPTY value, so a field this fixture leaves
// empty makes its clear() a provable no-op and the leak assertions below vacuous.
QByteArray plainHeaderMboxFixture() {
    QByteArray content;
    content += "From sender@example.com Mon Jan  1 00:00:00 2024\r\n";
    content += "From: A <a@example.com>\r\n";
    content += "To: B <b@example.com>\r\n";
    content += "Cc: C <c@example.com>\r\n";
    content += "Subject: SecretSubjectLine\r\n";
    content += "Date: Mon, 01 Jan 2024 00:00:00 +0000\r\n";
    content += "Message-ID: <SecretMsgId42@example.com>\r\n";
    content += "\r\n";
    content += "Plain body content.\r\n";
    return content;
}

// The inline-skip assertions in the caller are one-sided: dropping the inline part somewhere
// EARLIER -- a parser that never records it, or a filter keyed on the wrong field --
// satisfies them just as well as the skip does, and leaves the guard measured-dead exactly
// as it was. Re-exporting with skip_inline_images=false must EMBED it, which is only
// possible if the part reached the filter and the filter read the flag. The HTML re-export
// then pins the SECOND row of the ordered format-name table, whose first row is all any
// other assertion in this file has ever matched.
void verifyInlineKeepArmAndHtmlFormatRow(MboxParser& parser) {
    // The OTHER arm, and the reason the three assertions above are not vacuous. Dropping the
    // inline part somewhere EARLIER -- a parser that never records it, or a filter keyed on
    // the wrong field -- satisfies them just as well as the skip does, and leaves the guard
    // measured-dead exactly as it was. Re-exporting with skip_inline_images=false must EMBED
    // it, which is only possible if the part reached the filter and the filter read the flag.
    QTemporaryDir keep_dir;
    QVERIFY(keep_dir.isValid());
    sak::EmailExportConfig keep_config;
    keep_config.format = sak::ExportFormat::Eml;
    keep_config.output_path = keep_dir.path();
    keep_config.skip_inline_images = false;

    EmailExportWorker keep_worker;
    QSignalSpy keep_spy(&keep_worker, &EmailExportWorker::exportComplete);
    keep_worker.exportMboxItems(&parser, keep_config);
    QCOMPARE(keep_spy.count(), 1);
    const auto keep_result = keep_spy.first().first().value<sak::EmailExportResult>();
    QVERIFY(keep_result.errors.isEmpty());
    QCOMPARE(keep_result.items_exported, 1);

    const QStringList keep_eml =
        QDir(keep_dir.path()).entryList({QStringLiteral("*.eml")}, QDir::Files);
    QCOMPARE(keep_eml.size(), 1);
    QFile keep_written(keep_dir.path() + QLatin1Char('/') + keep_eml.first());
    QVERIFY(keep_written.open(QIODevice::ReadOnly));
    const QByteArray keep_bytes = keep_written.readAll();
    keep_written.close();
    QVERIFY(keep_bytes.contains("logo.png"));
    QVERIFY(keep_bytes.contains("SW5saW5lTG9nbw"));
    QCOMPARE(keep_bytes.count("Content-Disposition: attachment;"), 1);
    QCOMPARE(keep_bytes.count("Content-Disposition: inline;"), 1);

    // The label comes from kExportFormatNames, an ORDERED table, and every assertion above
    // matches its FIRST row -- coverage shows the row comparison never once returned false, so
    // the loop has never advanced past Eml and the other eleven rows are unverified text.
    // Re-exporting the SAME fixture as HTML pins the second row and drives the Html arms that
    // the coverage run reports dead: isMessageFileFormat's Html clause, the HtmlEmailWriter
    // construction in prepareMessageWriters, and exportOneMboxItem's Html case.
    QTemporaryDir html_dir;
    QVERIFY(html_dir.isValid());
    sak::EmailExportConfig html_config;
    html_config.format = sak::ExportFormat::Html;
    html_config.output_path = html_dir.path();

    EmailExportWorker html_worker;
    QSignalSpy html_spy(&html_worker, &EmailExportWorker::exportComplete);
    html_worker.exportMboxItems(&parser, html_config);
    QCOMPARE(html_spy.count(), 1);
    const auto html_result = html_spy.first().first().value<sak::EmailExportResult>();
    // A renamed or deleted Html row reports "EML (from MBOX)" or " (from MBOX)" here, and
    // dropping Html from isMessageFileFormat refuses the export outright.
    QCOMPARE(html_result.export_format, QStringLiteral("HTML (from MBOX)"));
    QVERIFY(html_result.errors.isEmpty());
    QCOMPARE(html_result.items_exported, 1);
    QCOMPARE(html_result.items_failed, 0);
    QCOMPARE(QDir(html_dir.path()).entryList({QStringLiteral("*.html")}, QDir::Files).size(), 1);
}

// The headers-ON half: the recipient header must survive that path too, and the two fields
// the leak checks depend on must really reach the writer -- appendHeader returns early on an
// empty value, so an absent Cc or Message-ID cannot leak either way and would make those
// checks vacuous again, which is the exact failure being fixed.
template <typename ReadSingleEml>
void verifyHeadersOnPathCarriesEveryHeader(MboxParser& parser,
                                           const ReadSingleEml& read_single_eml) {
    // Headers included (default).
    QTemporaryDir on_dir;
    QVERIFY(on_dir.isValid());
    sak::EmailExportConfig on_config;
    on_config.format = sak::ExportFormat::Eml;
    on_config.output_path = on_dir.path();
    on_config.eml_include_headers = true;
    EmailExportWorker on_worker;
    on_worker.exportMboxItems(&parser, on_config);
    const QByteArray on_eml = read_single_eml(on_dir.path());
    QVERIFY(!on_eml.isEmpty());
    QVERIFY(on_eml.contains("Subject: SecretSubjectLine\r\n"));
    // The recipient header must survive the include-headers path too: nothing else pins
    // display_to, so losing the worker's msg.to -> display_to mapping is invisible today.
    QVERIFY(on_eml.contains("To: B <b@example.com>\r\n"));
    // And the two fields the leak checks above depend on really do reach the writer. Without
    // this, a fixture typo would silently make those checks vacuous again -- appendHeader
    // returns early on an empty value, so an absent Cc/Message-ID cannot leak either way.
    QVERIFY(on_eml.contains("Cc: C <c@example.com>\r\n"));
    QVERIFY(on_eml.contains("Message-ID: <SecretMsgId42@example.com>\r\n"));
}

// The attachment BYTES must actually reach the written file: with an empty attachment vector
// EmlWriter takes the simple text/plain branch and every count assertion in the caller still
// passes. The inline part (Content-ID set) travels too, marked inline with its Content-ID: without
// them the message's HTML body would show a broken picture.
void verifyEmbeddedAttachmentBytesAndInlineSkip(const QString& out_dir,
                                                const QString& eml_name,
                                                const sak::EmailExportResult& result) {
    // ...and the attachment BYTES actually reached that file. With an empty attachment
    // vector (the pre-B7 behavior) EmlWriter takes the simple text/plain branch and
    // every assertion above -- exported=1, failed=0, one .eml -- still passes.
    QFile written(out_dir + QLatin1Char('/') + eml_name);
    QVERIFY(written.open(QIODevice::ReadOnly));
    const QByteArray eml_bytes = written.readAll();
    written.close();
    QVERIFY(eml_bytes.contains("Content-Type: multipart/mixed; boundary=\"----=_SAK_Part_"));
    QVERIFY(eml_bytes.contains("Content-Type: application/octet-stream; name=\"data.bin\"\r\n"));
    QVERIFY(eml_bytes.contains(
        "Content-Disposition: attachment; filename=\"data.bin\"\r\n\r\nSGVsbG8gQXR0YWNo\r\n"));
    // total_bytes is the writer's own byte counter; cross-check it against the file.
    QCOMPARE(result.total_bytes, static_cast<qint64>(eml_bytes.size()));

    // ...and the INLINE part went in as what it is, not as one more attachment.
    QVERIFY(eml_bytes.contains("Content-Disposition: inline; filename=\"logo.png\""));
    QVERIFY(eml_bytes.contains("SW5saW5lTG9nbw"));
    QCOMPARE(eml_bytes.count("Content-Disposition: attachment;"), 1);
}

}  // namespace

// ============================================================================
// Config Defaults
// ============================================================================

void TestEmailExportWorker::configDefaults() {
    sak::EmailExportConfig config;
    QCOMPARE(config.format, sak::ExportFormat::Eml);
    QVERIFY(config.output_path.isEmpty());
    QVERIFY(config.item_ids.isEmpty());
    QCOMPARE(config.folder_id, static_cast<uint64_t>(0));
    QVERIFY(config.folder_ids.isEmpty());
    QVERIFY(!config.has_folder);
    QVERIFY(!config.recurse_subfolders);
    QVERIFY(config.csv_columns.isEmpty());
    QCOMPARE(config.csv_delimiter, QLatin1Char(','));
    QVERIFY(config.csv_include_header);
    QVERIFY(config.flatten_attachments);
    QVERIFY(config.attachment_filter.isEmpty());
    QVERIFY(config.skip_inline_images);
    QVERIFY(config.eml_include_headers);
    QVERIFY(config.save_attachments_with_messages);
    QVERIFY(config.prefix_with_date);
}

void TestEmailExportWorker::configCsvOptions() {
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::CsvEmails;
    config.csv_columns = {QStringLiteral("Subject"),
                          QStringLiteral("From"),
                          QStringLiteral("Date"),
                          QStringLiteral("Size")};
    config.csv_delimiter = QLatin1Char(';');
    config.csv_include_header = false;

    // `format` is what selects the writer, so an option block that never reads it back cannot
    // tell a CSV config from any other. cppcheck flagged all three of these as unreadVariable
    // once the gate stopped being blind (FINDING N8).
    QCOMPARE(config.format, sak::ExportFormat::CsvEmails);
    QCOMPARE(config.csv_columns.size(), 4);
    QCOMPARE(config.csv_delimiter, QLatin1Char(';'));
    QVERIFY(!config.csv_include_header);
}

void TestEmailExportWorker::configAttachmentOptions() {
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Attachments;
    config.flatten_attachments = false;
    config.attachment_filter = QStringLiteral("*.pdf");
    config.skip_inline_images = false;

    QVERIFY(!config.flatten_attachments);
    QCOMPARE(config.attachment_filter, QStringLiteral("*.pdf"));
    QCOMPARE(config.format, sak::ExportFormat::Attachments);
    QVERIFY(!config.skip_inline_images);
}

void TestEmailExportWorker::configEmlOptions() {
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Eml;
    config.eml_include_headers = false;
    config.prefix_with_date = false;

    QCOMPARE(config.format, sak::ExportFormat::Eml);
    QVERIFY(!config.eml_include_headers);
    QVERIFY(!config.prefix_with_date);
}

// ============================================================================
// Result Defaults
// ============================================================================

void TestEmailExportWorker::resultDefaults() {
    sak::EmailExportResult result;
    QVERIFY(result.export_path.isEmpty());
    QVERIFY(result.export_format.isEmpty());
    QCOMPARE(result.items_exported, 0);
    QCOMPARE(result.items_failed, 0);
    QCOMPARE(result.total_bytes, static_cast<qint64>(0));
    QVERIFY(result.errors.isEmpty());
    QVERIFY(!result.started.isValid());
    QVERIFY(!result.finished.isValid());
}

void TestEmailExportWorker::resultPopulation() {
    sak::EmailExportResult result;
    result.export_path = QStringLiteral("C:/output");
    result.export_format = QStringLiteral("EML");
    result.items_exported = 150;
    result.items_failed = 3;
    result.total_bytes = 1024 * 1024;
    result.errors.append(QStringLiteral("One item had bad encoding"));
    result.started = QDateTime::currentDateTime().addSecs(-60);
    result.finished = QDateTime::currentDateTime();

    // The three fields below were assigned and never read back, so the round trip proved only
    // the counters. export_path/export_format are what the completion report shows the operator,
    // and total_bytes is the exported volume.
    QCOMPARE(result.export_path, QStringLiteral("C:/output"));
    QCOMPARE(result.export_format, QStringLiteral("EML"));
    QCOMPARE(result.total_bytes, static_cast<qint64>(1024 * 1024));
    QCOMPARE(result.items_exported, 150);
    QCOMPARE(result.items_failed, 3);
    QCOMPARE(result.errors.size(), 1);
    QVERIFY(result.started < result.finished);
}

// ============================================================================
// Cancel
// ============================================================================

// A cancel raised while nothing is running must be a harmless no-op that does NOT
// poison the NEXT export: exportMboxItems() clears the flag on entry. Without that
// reset the loop would break before writing anything and noteIfCancelled would stamp
// the result with the "cancelled ... output is partial" error.
void TestEmailExportWorker::cancelBeforeExportDoesNotPoisonNextExport() {
    QTemporaryFile mbox;
    QVERIFY(mbox.open());
    QByteArray content;
    content += "From a@example.com Mon Jan  1 00:00:00 2024\r\n";
    content += "From: A <a@example.com>\r\n";
    content += "Subject: Plain\r\n";
    content += "Date: Mon, 01 Jan 2024 00:00:00 +0000\r\n";
    content += "\r\n";
    content += "Body text.\r\n";
    mbox.write(content);
    mbox.close();

    MboxParser parser;
    parser.open(mbox.fileName());
    QVERIFY(parser.isOpen());
    parser.indexMessages();

    QTemporaryDir out_dir;
    QVERIFY(out_dir.isValid());
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Eml;
    config.output_path = out_dir.path();

    EmailExportWorker worker;
    worker.cancel();
    worker.cancel();  // idempotent: a repeated cancel must not wedge the worker either

    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportMboxItems(&parser, config);

    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 1);
    const QString error_text = result.errors.join(QLatin1Char('|'));
    QVERIFY2(result.errors.isEmpty(), qPrintable(error_text));
    parser.close();
}

// The test above claims something about cancel(), but every assertion in it describes a
// CLEAN export -- empty out the body of EmailExportWorker::cancel() and it still passes with
// identical values, because the cancel it raises is REQUIRED to have no effect. Nothing else
// in the suite covers for that: the coverage run reports both cancellation checks -- the MBOX
// item loop's and noteIfCancelled's -- as never once taken. So a cancel raised WHILE an
// export is running must be shown to stop the run AND mark the result partial: the loop
// breaks before the only message is written, and noteIfCancelled stamps "output is partial"
// so a caller can tell a canceled export from a clean one.
void TestEmailExportWorker::cancelDuringMboxExportStampsPartialOutput() {
    QTemporaryFile mbox;
    QVERIFY(mbox.open());
    mbox.write(plainHeaderMboxFixture());
    mbox.close();

    MboxParser parser;
    parser.open(mbox.fileName());
    QVERIFY(parser.isOpen());
    parser.indexMessages();

    QTemporaryDir out_dir;
    QVERIFY(out_dir.isValid());
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Eml;
    config.output_path = out_dir.path();

    EmailExportWorker worker;
    QSignalSpy started_spy(&worker, &EmailExportWorker::exportStarted);
    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);

    // exportStarted is emitted AFTER the entry reset of the canceled flag and BEFORE the
    // item loop, and the worker lives on this thread, so this handler runs synchronously and
    // the cancel it raises is the one the loop sees. Raising it before the call instead would
    // be erased by that entry reset -- which is exactly what the previous test pins.
    QObject::connect(&worker, &EmailExportWorker::exportStarted, &worker, [&worker](int) {
        worker.cancel();
    });

    worker.exportMboxItems(&parser, config);

    QCOMPARE(started_spy.count(), 1);
    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 0);  // the loop broke before the one message
    QCOMPARE(result.items_failed, 0);    // a cancel is not an item failure
    QCOMPARE(result.errors.size(), 1);
    QVERIFY2(result.errors.first().contains(QStringLiteral("output is partial")),
             qPrintable(result.errors.join(QLatin1Char('|'))));
    QVERIFY(QDir(out_dir.path()).entryList(QDir::Files).isEmpty());  // nothing written
    parser.close();
}

// ============================================================================
// Export With Null Parser
// ============================================================================

// A null parser is a caller error that must fail CLOSED in both configurations: the
// worker asserts nothing, it emits ONE exportComplete carrying the reason so a caller
// waiting on that signal is never left hanging, and exports nothing.
void TestEmailExportWorker::exportWithNullPstParserFailsClosed() {
    EmailExportWorker worker;
    sak::EmailExportConfig config;
    config.output_path = QStringLiteral("C:/output");
    config.item_ids = {1, 2, 3};

    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportItems(nullptr, config);

    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 0);
    QCOMPARE(result.errors.size(), 1);
    QVERIFY(result.errors.first().contains(QStringLiteral("No PST/OST file open")));
}

void TestEmailExportWorker::exportWithNullMboxParserFailsClosed() {
    EmailExportWorker worker;
    sak::EmailExportConfig config;
    config.output_path = QStringLiteral("C:/output");

    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportMboxItems(nullptr, config);

    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 0);
    QCOMPARE(result.errors.size(), 1);
    QVERIFY(result.errors.first().contains(QStringLiteral("No MBOX file open")));
}

// ============================================================================
// Export With Empty/Invalid Config
// ============================================================================

// An empty output path is refused before any parser work: the guard runs on both the
// PST and the MBOX entry point, and each surfaces the reason through exportComplete
// rather than writing into the process working directory.
void TestEmailExportWorker::exportWithEmptyOutputPathFailsClosed() {
    sak::EmailExportConfig config;  // default output_path is empty
    QVERIFY(config.output_path.isEmpty());

    PstParser pst_parser;  // never touched: the path check runs before any parser use
    EmailExportWorker pst_worker;
    QSignalSpy pst_spy(&pst_worker, &EmailExportWorker::exportComplete);
    pst_worker.exportItems(&pst_parser, config);

    QCOMPARE(pst_spy.count(), 1);
    const auto pst_result = pst_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(pst_result.items_exported, 0);
    QCOMPARE(pst_result.errors.size(), 1);
    QVERIFY(pst_result.errors.first().contains(QStringLiteral("output path is empty")));

    MboxParser mbox_parser;
    EmailExportWorker mbox_worker;
    QSignalSpy mbox_spy(&mbox_worker, &EmailExportWorker::exportComplete);
    mbox_worker.exportMboxItems(&mbox_parser, config);

    QCOMPARE(mbox_spy.count(), 1);
    const auto mbox_result = mbox_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(mbox_result.items_exported, 0);
    QCOMPARE(mbox_result.errors.size(), 1);
    QVERIFY(mbox_result.errors.first().contains(QStringLiteral("output path is empty")));
}

// ============================================================================
// Format Coverage
// ============================================================================

void TestEmailExportWorker::allExportFormatValuesAreDistinct() {
    // Verify all ExportFormat enum values are distinct
    QVector<int> format_values;
    format_values.append(static_cast<int>(sak::ExportFormat::Eml));
    format_values.append(static_cast<int>(sak::ExportFormat::Html));
    format_values.append(static_cast<int>(sak::ExportFormat::Text));
    format_values.append(static_cast<int>(sak::ExportFormat::Pdf));
    format_values.append(static_cast<int>(sak::ExportFormat::CsvEmails));
    format_values.append(static_cast<int>(sak::ExportFormat::Vcf));
    format_values.append(static_cast<int>(sak::ExportFormat::CsvContacts));
    format_values.append(static_cast<int>(sak::ExportFormat::Ics));
    format_values.append(static_cast<int>(sak::ExportFormat::CsvCalendar));
    format_values.append(static_cast<int>(sak::ExportFormat::CsvTasks));
    format_values.append(static_cast<int>(sak::ExportFormat::PlainTextNotes));
    format_values.append(static_cast<int>(sak::ExportFormat::Attachments));

    // All must be unique
    QSet<int> unique_values(format_values.begin(), format_values.end());
    QCOMPARE(unique_values.size(), format_values.size());
    QCOMPARE(unique_values.size(), 12);
}

// A readable attachment must NOT mark the message a partial export, and paging the
// whole mailbox must record no read-failure -- items_exported=1, items_failed=0.
// Exercises the refactored collectMboxIndices / collectMboxAttachmentData /
// exportOneMboxItem wiring (B7-25, B7-27).
void TestEmailExportWorker::mboxExportWithAttachmentSucceeds() {
    QTemporaryFile mbox;
    QVERIFY(mbox.open());
    mbox.write(attachmentMboxFixture());
    mbox.close();

    MboxParser parser;
    parser.open(mbox.fileName());
    QVERIFY(parser.isOpen());
    parser.indexMessages();

    QTemporaryDir out_dir;
    QVERIFY(out_dir.isValid());

    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Eml;
    config.output_path = out_dir.path();  // item_ids empty -> page the whole mailbox

    EmailExportWorker worker;
    QSignalSpy started_spy(&worker, &EmailExportWorker::exportStarted);
    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportMboxItems(&parser, config);

    // The total handed to the caller's progress UI is the RESOLVED index count from
    // paging the mailbox, not the (empty) requested id list. Nothing else in this file
    // asserts exportStarted at all.
    QCOMPARE(started_spy.count(), 1);
    QCOMPARE(started_spy.first().first().toInt(), 1);

    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 1);
    QCOMPARE(result.items_failed, 0);  // readable attachment -> not a partial export
    QVERIFY(result.errors.isEmpty());
    QCOMPARE(result.export_path, out_dir.path());
    // The result's format label carries the MBOX provenance; a bare "EML" (or an empty
    // name from a kExportFormatNames table that lost its Eml row) is a different value.
    QCOMPARE(result.export_format, QStringLiteral("EML (from MBOX)"));

    // One .eml file was written.
    const QStringList eml = QDir(out_dir.path()).entryList({QStringLiteral("*.eml")}, QDir::Files);
    QCOMPARE(eml.size(), 1);
    // The date prefix is the ONLY place config.prefix_with_date (default true) is observable
    // anywhere in this file -- it is set and read back as struct storage, never as behavior.
    // It is also the only check that the item's subject and its parsed Date reached the writer
    // at all. Hard-coding EmlWriter's prefix argument to false, or losing the msg.date ->
    // item.date mapping, drops the prefix silently while every other assertion here holds.
    // The fixture Date carries +0000, so the printed wall clock is machine-independent.
    QCOMPARE(eml.first(), QStringLiteral("2024-01-01_000000_Has Attachment.eml"));

    verifyEmbeddedAttachmentBytesAndInlineSkip(out_dir.path(), eml.first(), result);

    verifyInlineKeepArmAndHtmlFormatRow(parser);

    parser.close();
}

// eml_include_headers must take effect: with it disabled the exported .eml is
// body-only (no From/Subject addressing headers); with it enabled those headers
// are present. Exercises the worker's writeEml header-strip wiring end to end via
// the MBOX->EML path.
void TestEmailExportWorker::emlExportRespectsIncludeHeaders() {
    QTemporaryFile mbox;
    QVERIFY(mbox.open());
    mbox.write(plainHeaderMboxFixture());
    mbox.close();

    MboxParser parser;
    parser.open(mbox.fileName());
    QVERIFY(parser.isOpen());
    parser.indexMessages();

    const auto read_single_eml = [](const QString& dir) -> QByteArray {
        const QStringList eml = QDir(dir).entryList({QStringLiteral("*.eml")}, QDir::Files);
        if (eml.size() != 1) {
            return {};
        }
        QFile file(dir + QLatin1Char('/') + eml.first());
        if (!file.open(QIODevice::ReadOnly)) {
            return {};
        }
        return file.readAll();
    };

    // Headers omitted.
    QTemporaryDir off_dir;
    QVERIFY(off_dir.isValid());
    sak::EmailExportConfig off_config;
    off_config.format = sak::ExportFormat::Eml;
    off_config.output_path = off_dir.path();
    off_config.eml_include_headers = false;
    EmailExportWorker off_worker;
    off_worker.exportMboxItems(&parser, off_config);
    const QByteArray off_eml = read_single_eml(off_dir.path());
    QVERIFY(!off_eml.isEmpty());
    QVERIFY(!off_eml.contains("Subject: SecretSubjectLine"));
    QVERIFY(!off_eml.contains("From: "));
    // From/To/Cc/Subject/Message-ID/Date are 6 of the 8 fields clearEmlHeaderFields must
    // clear, and appendStandardHeaders runs before the first MIME byte -- so a body-only .eml
    // must begin AT the MIME block. Forgetting any one of them leaks a recipient, a timestamp
    // or a thread id while the coarser checks stay green. (in_reply_to is unreachable from
    // here: MboxMessageDetail has no such field, so that clear needs a PST-path test.)
    QVERIFY(off_eml.startsWith("MIME-Version: 1.0\r\n"));
    QVERIFY(!off_eml.contains("b@example.com"));  // To: recipient must not leak
    QVERIFY(!off_eml.contains("a@example.com"));  // From: addr-spec must not leak
    QVERIFY(!off_eml.contains("c@example.com"));  // Cc: recipient must not leak
    QVERIFY(!off_eml.contains("SecretMsgId42"));  // originating Message-ID must not leak
    QVERIFY(off_eml.contains("Plain body content."));

    verifyHeadersOnPathCarriesEveryHeader(parser, read_single_eml);

    parser.close();
}

// An MBOX export requested in a non-per-message format (e.g. CSV) must fail closed
// with a surfaced error rather than silently coerce the request to EML (B7-format).
void TestEmailExportWorker::mboxRejectsNonMessageFormat() {
    QTemporaryFile mbox;
    QVERIFY(mbox.open());
    mbox.write("From s@example.com Mon Jan  1 00:00:00 2024\r\nSubject: x\r\n\r\nbody\r\n");
    mbox.close();

    MboxParser parser;
    parser.open(mbox.fileName());
    QVERIFY(parser.isOpen());
    parser.indexMessages();

    QTemporaryDir out_dir;
    QVERIFY(out_dir.isValid());

    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::CsvEmails;  // not a per-message format
    config.output_path = out_dir.path();

    EmailExportWorker worker;
    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportMboxItems(&parser, config);

    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 0);
    QCOMPARE(result.errors.size(), 1);
    QVERIFY(result.errors.first().contains(
        QStringLiteral("MBOX export supports only per-message formats")));
    // No stray .eml was written from a coerced format.
    QVERIFY(QDir(out_dir.path()).entryList({QStringLiteral("*.eml")}, QDir::Files).isEmpty());

    // The guard delegates the whole decision to isMessageFileFormat(), a four-arm alternation,
    // and CsvEmails above is the ONLY value the entire suite has ever fed it -- the coverage
    // run reports the Html/Text/Pdf clauses never once evaluated. One rejected value leaves
    // the acceptance set free to widen: a mutation such as `return !isCsvFormat(format);`
    // keeps the probe above green while letting Vcf / Ics / PlainTextNotes / Attachments past,
    // where messageFormatOrEml() coerces them to EML and the export silently succeeds in the
    // wrong format -- precisely the coercion this test is named for. Probe every one of them,
    // and check the whole directory rather than *.eml alone, since a coerced Text format
    // would write .txt and slip past a glob that only looks for .eml.
    const QVector<sak::ExportFormat> refused_formats = {sak::ExportFormat::Vcf,
                                                        sak::ExportFormat::Ics,
                                                        sak::ExportFormat::CsvContacts,
                                                        sak::ExportFormat::CsvCalendar,
                                                        sak::ExportFormat::CsvTasks,
                                                        sak::ExportFormat::PlainTextNotes,
                                                        sak::ExportFormat::Attachments};
    for (const auto refused : refused_formats) {
        const QByteArray label = QByteArray::number(static_cast<int>(refused));
        QTemporaryDir each_dir;
        QVERIFY2(each_dir.isValid(), label.constData());
        sak::EmailExportConfig each_config;
        each_config.format = refused;
        each_config.output_path = each_dir.path();

        EmailExportWorker each_worker;
        QSignalSpy each_spy(&each_worker, &EmailExportWorker::exportComplete);
        each_worker.exportMboxItems(&parser, each_config);

        QVERIFY2(each_spy.count() == 1, label.constData());
        const auto each_result = each_spy.first().first().value<sak::EmailExportResult>();
        QVERIFY2(each_result.items_exported == 0, label.constData());
        QVERIFY2(each_result.errors.size() == 1, label.constData());
        QVERIFY2(each_result.errors.first().contains(
                     QStringLiteral("MBOX export supports only per-message formats")),
                 qPrintable(each_result.errors.first()));
        QVERIFY2(QDir(each_dir.path()).entryList(QDir::Files).isEmpty(), label.constData());
    }
    parser.close();
}

// Security brief 4b B7: when S.A.K. runs as administrator, an attachments folder another account
// planted as a junction received the attachments (mkpath accepted it, QFile::open followed it).
// The folder is now opened without following a link, so nothing lands where the junction points,
// and the message whose attachment could not be saved is not counted as exported.
void TestEmailExportWorker::sidecarAttachmentsNeverFollowAJunction() {
    BuilderMessage mail;
    mail.subject = QStringLiteral("Has Attachment");
    mail.body_plain = QStringLiteral("Body text.");
    mail.date = QDateTime(QDate(2024, 1, 1), QTime(0, 0), QTimeZone::UTC);
    mail.attachments.append(
        BuilderAttachment{.name = QStringLiteral("data.bin"),
                          .mime_type = QStringLiteral("application/octet-stream"),
                          .data = QByteArrayLiteral("Hello Attach"),
                          .content_id = QString()});
    BuilderFolder inbox;
    inbox.name = QStringLiteral("Inbox");
    inbox.messages.append(mail);

    QTemporaryDir store_dir;
    QTemporaryDir out_dir;
    QTemporaryDir outside;
    QVERIFY(store_dir.isValid() && out_dir.isValid() && outside.isValid());
    const QString store = store_dir.filePath(QStringLiteral("store.pst"));
    {
        QFile file(store);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(PstStoreBuilder{}.build({inbox}));
    }
    PstParser parser;
    parser.open(store);
    QVERIFY(parser.isOpen());
    const sak::PstFolder* folder = folderNamed(parser.folderTree(), QStringLiteral("Inbox"));
    QVERIFY(folder != nullptr);

    QVERIFY(sak::test::createJunction(QDir(out_dir.path()).filePath(QStringLiteral("attachments")),
                                      outside.path()));
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Text;
    config.output_path = out_dir.path();
    config.has_folder = true;
    config.folder_id = folder->node_id;
    config.flatten_attachments = true;
    config.save_attachments_with_messages = true;
    EmailExportWorker worker;
    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportItems(&parser, config);
    parser.close();

    QVERIFY2(QDir(outside.path()).entryList(QDir::Files | QDir::Hidden | QDir::System).isEmpty(),
             "an attachment was written through the junction");
    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 0);
}

// The output folder itself as a junction is refused before anything is written.
void TestEmailExportWorker::junctionOutputFolderIsRefused() {
    QTemporaryFile mbox;
    QVERIFY(mbox.open());
    mbox.write(attachmentMboxFixture());
    mbox.close();
    MboxParser parser;
    parser.open(mbox.fileName());
    QVERIFY(parser.isOpen());
    parser.indexMessages();

    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid() && outside.isValid());
    const QString link = QDir(root.path()).filePath(QStringLiteral("export"));
    QVERIFY(sak::test::createJunction(link, outside.path()));

    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Eml;
    config.output_path = link;
    EmailExportWorker worker;
    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportMboxItems(&parser, config);
    parser.close();

    QVERIFY(QDir(outside.path()).entryList(QDir::Files | QDir::Hidden | QDir::System).isEmpty());
    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 0);
    QVERIFY2(!result.errors.isEmpty() && result.errors.first().contains(QStringLiteral("link")),
             qPrintable(result.errors.join(QLatin1Char('|'))));
}

namespace {

const QString kCanaryName = QStringLiteral("canary.txt");
const QByteArray kCanaryBytes = QByteArrayLiteral("the canary must survive");

/// root/store.pst: one plain message, body @p body, in an Inbox. Empty when it could not be made.
QString buildPlainStore(const QDir& root, const QString& body) {
    BuilderMessage mail;
    mail.subject = QStringLiteral("Plain");
    mail.body_plain = body;
    mail.date = QDateTime(QDate(2024, 1, 1), QTime(0, 0), QTimeZone::UTC);
    BuilderFolder inbox;
    inbox.name = QStringLiteral("Inbox");
    inbox.messages.append(mail);
    const QString store = root.filePath(QStringLiteral("store.pst"));
    QFile file(store);
    if (!file.open(QIODevice::WriteOnly) || file.write(PstStoreBuilder{}.build({inbox})) < 0) {
        return {};
    }
    return store;
}

/// The Inbox of the PST @p store exported in @p format into @p out_dir. Empty when the export
/// did not run to its one exportComplete.
std::optional<sak::EmailExportResult> exportInbox(const QString& store,
                                                  sak::ExportFormat format,
                                                  const QString& out_dir) {
    PstParser parser;
    parser.open(store);
    const sak::PstFolder* folder = folderNamed(parser.folderTree(), QStringLiteral("Inbox"));
    if (!parser.isOpen() || folder == nullptr) {
        return std::nullopt;
    }
    sak::EmailExportConfig config;
    config.format = format;
    config.output_path = out_dir;
    config.has_folder = true;
    config.folder_id = folder->node_id;
    EmailExportWorker worker;
    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportItems(&parser, config);
    parser.close();
    if (complete_spy.count() != 1) {
        return std::nullopt;
    }
    return complete_spy.first().first().value<sak::EmailExportResult>();
}

/// root/out, empty, and root/outside holding the canary file.
bool prepareOutAndCanary(const QDir& root) {
    return root.mkpath(QStringLiteral("out")) &&
           sak::test::createCanary(root.filePath(QStringLiteral("outside")),
                                   kCanaryName,
                                   kCanaryBytes);
}

/// A file symbolic link at root/out/@p link_name to the canary file in root/outside. False when
/// it cannot be made (no Developer Mode and not elevated), so the caller skips.
bool plantFileLinkAtOutputName(const QDir& root, const QString& link_name) {
    return sak::test::createFileSymlink(
        root.filePath(QStringLiteral("out/") + link_name),
        QDir(root.filePath(QStringLiteral("outside"))).filePath(kCanaryName));
}

/// The name @p link_name in root/out is an ordinary file now holding @p fragment, the canary in
/// root/outside is untouched and alone, and no staging file was left behind in root/out.
bool fileLinkReplacedAndCanaryIntact(const QDir& root,
                                     const QString& link_name,
                                     const QByteArray& fragment) {
    const QDir out(root.filePath(QStringLiteral("out")));
    const QString outside = root.filePath(QStringLiteral("outside"));
    const auto every_file = QDir::Files | QDir::Hidden | QDir::System;
    QFile written(out.filePath(link_name));
    return sak::no_follow::entryKind(out.filePath(link_name)) == sak::no_follow::EntryKind::File &&
           written.open(QIODevice::ReadOnly) && written.readAll().contains(fragment) &&
           sak::test::canaryIntact(outside, kCanaryName, kCanaryBytes) &&
           QDir(outside).entryList(every_file).size() == 1 &&
           out.entryList({QStringLiteral("*.sakpart")}, every_file).isEmpty();
}

/// Export one plain message in @p format into root/out, after planting a junction at the fixed
/// output name @p link_name that points at root/outside, a folder holding a canary. Empty when
/// the setup failed; the caller checks the result, the name and the canary.
std::optional<sak::EmailExportResult> exportOverAJunctionedName(sak::ExportFormat format,
                                                                const QDir& root,
                                                                const QString& link_name) {
    const QString store = buildPlainStore(root, QStringLiteral("Body text."));
    const QString out_dir = root.filePath(QStringLiteral("out"));
    if (store.isEmpty() || !prepareOutAndCanary(root) ||
        !sak::test::createJunction(QDir(out_dir).filePath(link_name),
                                   root.filePath(QStringLiteral("outside")))) {
        return std::nullopt;
    }
    return exportInbox(store, format, out_dir);
}

/// The name @p link_name in root/out is still the planted junction, the canary in root/outside is
/// untouched and alone, and no staging file was left behind in root/out.
bool junctionKeptAndCanaryIntact(const QDir& root, const QString& link_name) {
    const QDir out(root.filePath(QStringLiteral("out")));
    const QString outside = root.filePath(QStringLiteral("outside"));
    const auto every_file = QDir::Files | QDir::Hidden | QDir::System;
    return sak::no_follow::entryKind(out.filePath(link_name)) == sak::no_follow::EntryKind::Link &&
           sak::test::canaryIntact(outside, kCanaryName, kCanaryBytes) &&
           QDir(outside).entryList(every_file).size() == 1 &&
           out.entryList({QStringLiteral("*.sakpart")}, every_file).isEmpty();
}

/// The bytes of the one file matching @p pattern in @p folder; empty unless there is exactly one.
QByteArray onlyFileBytes(const QDir& folder, const QString& pattern) {
    const QStringList names = folder.entryList({pattern}, QDir::Files);
    if (names.size() != 1) {
        return {};
    }
    QFile file(folder.filePath(names.first()));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// True when every line end in @p bytes is a plain "\r\n" and there is at least one.
bool endsLinesWithPlainCrlf(const QByteArray& bytes) {
    return bytes.contains("\r\n") && !bytes.contains("\r\r\n") &&
           bytes.count('\n') == bytes.count("\r\n");
}

}  // namespace

// F-L4-3: a directory junction planted at the CSV's fixed name. NTFS refuses to rename a file over
// a directory, so the export is refused and reported, the junction stays as it was, what it
// points at is untouched, and the staged file is not left behind (EmailExportWorker::writeCsv).
void TestEmailExportWorker::csvExportRefusesAJunctionAtItsName() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString name = QStringLiteral("emails_export.csv");
    const auto result = exportOverAJunctionedName(sak::ExportFormat::CsvEmails, root.path(), name);
    QVERIFY(result.has_value());
    QCOMPARE(result->items_exported, 0);
    QCOMPARE(result->errors, QStringList{QStringLiteral("Failed to write CSV file")});
    QVERIFY(junctionKeptAndCanaryIntact(root.path(), name));
}

// The same for the one .ics a calendar export writes (EmailExportWorker::writeIcs).
void TestEmailExportWorker::icsExportRefusesAJunctionAtItsName() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString name = QStringLiteral("calendar_export.ics");
    const auto result = exportOverAJunctionedName(sak::ExportFormat::Ics, root.path(), name);
    QVERIFY(result.has_value());
    QCOMPARE(result->errors, QStringList{QStringLiteral("Failed to write ICS file")});
    QVERIFY(junctionKeptAndCanaryIntact(root.path(), name));
}

// The CSV and plain-text exports wrote their explicit "\r\n" line ends through Windows text mode,
// which turned each into "\r\r\n". Every line end, a body's own "\r\n" or bare "\n" included, is
// now a plain "\r\n" (EmailExportWorker::writeCsv, writePlainText and appendTextHeader).
void TestEmailExportWorker::textExportsEndLinesWithPlainCrlf() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString store = buildPlainStore(root,
                                          QStringLiteral("first line\r\nsecond line\nthird line"));
    QVERIFY(!store.isEmpty());
    QVERIFY(root.mkpath(QStringLiteral("csv")) && root.mkpath(QStringLiteral("txt")));

    const auto csv =
        exportInbox(store, sak::ExportFormat::CsvEmails, root.filePath(QStringLiteral("csv")));
    QVERIFY(csv.has_value());
    QVERIFY2(csv->errors.isEmpty(), qPrintable(csv->errors.join(QLatin1Char('|'))));
    const QByteArray csv_bytes = onlyFileBytes(root.filePath(QStringLiteral("csv")),
                                               QStringLiteral("*.csv"));
    QVERIFY2(endsLinesWithPlainCrlf(csv_bytes), csv_bytes.toHex(' ').constData());

    const auto txt =
        exportInbox(store, sak::ExportFormat::Text, root.filePath(QStringLiteral("txt")));
    QVERIFY(txt.has_value());
    QVERIFY2(txt->errors.isEmpty(), qPrintable(txt->errors.join(QLatin1Char('|'))));
    QCOMPARE(txt->items_exported, 1);
    const QByteArray txt_bytes = onlyFileBytes(root.filePath(QStringLiteral("txt")),
                                               QStringLiteral("*.txt"));
    QVERIFY(txt_bytes.contains("first line\r\nsecond line\r\nthird line"));
    QVERIFY2(endsLinesWithPlainCrlf(txt_bytes), txt_bytes.toHex(' ').constData());
}

// F-L4-3: a file symbolic link at the CSV's fixed name, pointing at a canary file. QSaveFile
// resolved the link and wrote the canary; the CSV is now renamed over the link's NAME, so the name
// becomes an ordinary file with the export and the canary is untouched
// (EmailExportWorker::writeCsv). Making the link needs Developer Mode or an elevated run (the
// elevated CI step "File links at an output name").
void TestEmailExportWorker::csvExportReplacesAFileLinkAtItsNameNeverWritingThroughIt() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString name = QStringLiteral("emails_export.csv");
    const QString store = buildPlainStore(root, QStringLiteral("Body text."));
    QVERIFY(!store.isEmpty() && prepareOutAndCanary(root));
    if (!plantFileLinkAtOutputName(root, name)) {
        QSKIP("creating a file symbolic link needs Developer Mode or an elevated run");
    }
    const auto result =
        exportInbox(store, sak::ExportFormat::CsvEmails, root.filePath(QStringLiteral("out")));
    QVERIFY(result.has_value());
    QVERIFY2(result->errors.isEmpty(), qPrintable(result->errors.join(QLatin1Char('|'))));
    QCOMPARE(result->items_exported, 1);
    QVERIFY(fileLinkReplacedAndCanaryIntact(root, name, "Plain"));
}

// The same for the one .ics a calendar export writes (EmailExportWorker::writeIcs).
void TestEmailExportWorker::icsExportReplacesAFileLinkAtItsNameNeverWritingThroughIt() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString name = QStringLiteral("calendar_export.ics");
    const QString store = buildPlainStore(root, QStringLiteral("Body text."));
    QVERIFY(!store.isEmpty() && prepareOutAndCanary(root));
    if (!plantFileLinkAtOutputName(root, name)) {
        QSKIP("creating a file symbolic link needs Developer Mode or an elevated run");
    }
    const auto result =
        exportInbox(store, sak::ExportFormat::Ics, root.filePath(QStringLiteral("out")));
    QVERIFY(result.has_value());
    QVERIFY2(result->errors.isEmpty(), qPrintable(result->errors.join(QLatin1Char('|'))));
    QVERIFY(fileLinkReplacedAndCanaryIntact(root, name, "BEGIN:VCALENDAR"));
}

// A junction to a folder that does not exist holds the name the plain-text export picks first:
// the name is taken, so the message lands on the next name and the junction is left alone
// (EmailExportWorker::resolveFilenameConflict, through writePlainText). Qt 6's QFile::exists
// counts a dangling junction as there, so this held with the old check too (drill F34); the
// file-link case below is the one the old check failed.
void TestEmailExportWorker::plainTextExportSkipsANameADanglingJunctionHolds() {
    plainTextExportSkipsANameADanglingLink(false);
}

// A file symbolic link to a file that does not exist holds that name. QFile::exists followed it,
// called the name free, and the NoReplace publish then failed the message.
void TestEmailExportWorker::plainTextExportSkipsANameADanglingFileLinkHolds() {
    plainTextExportSkipsANameADanglingLink(true);
}

void TestEmailExportWorker::plainTextExportSkipsANameADanglingLink(bool file_link) {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString store = buildPlainStore(root, QStringLiteral("Body text."));
    QVERIFY(!store.isEmpty());
    // The name the export picks (it carries the message's date) is learned from a first export.
    QVERIFY(root.mkpath(QStringLiteral("probe")) && root.mkpath(QStringLiteral("out")));
    const auto probe =
        exportInbox(store, sak::ExportFormat::Text, root.filePath(QStringLiteral("probe")));
    QVERIFY(probe.has_value() && probe->items_exported == 1);
    const QStringList probed =
        QDir(root.filePath(QStringLiteral("probe"))).entryList({QStringLiteral("*.txt")});
    QCOMPARE(probed.size(), 1);
    const QFileInfo first_name(probed.first());

    const QDir out(root.filePath(QStringLiteral("out")));
    const QString gone = root.filePath(QStringLiteral("gone"));
    if (!file_link) {
        QVERIFY(sak::test::createJunction(out.filePath(first_name.fileName()), gone));
    } else if (!sak::test::createFileSymlink(out.filePath(first_name.fileName()), gone)) {
        QSKIP("creating a file symbolic link needs Developer Mode or an elevated run");
    }
    const auto result = exportInbox(store, sak::ExportFormat::Text, out.path());
    QVERIFY(result.has_value());
    QVERIFY2(result->errors.isEmpty(), qPrintable(result->errors.join(QLatin1Char('|'))));
    QCOMPARE(result->items_exported, 1);
    const QString next_name = first_name.completeBaseName() + QStringLiteral("_2.txt");
    QFile written(out.filePath(next_name));
    QVERIFY2(written.open(QIODevice::ReadOnly), qPrintable(next_name));
    QVERIFY(written.readAll().contains("Body text."));
    QVERIFY(sak::no_follow::entryKind(out.filePath(first_name.fileName())) ==
            sak::no_follow::EntryKind::Link);
    QVERIFY(!QFileInfo::exists(gone));
}

// The output folder itself as a junction, for a CSV export: nothing lands where it points. Two
// layers refuse on their own -- openOutputFolder holds the folder strictly for the whole export,
// and the CSV is staged in a folder held strictly again -- so the export fails with nothing written
// whichever one refuses (EmailExportWorker::openOutputFolder and writeCsv).
void TestEmailExportWorker::csvExportIntoAJunctionedOutputFolderWritesNothing() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString store = buildPlainStore(root, QStringLiteral("Body text."));
    QVERIFY(!store.isEmpty());
    const QString outside = root.filePath(QStringLiteral("outside"));
    const QString link = root.filePath(QStringLiteral("export"));
    QVERIFY(sak::test::createCanary(outside, kCanaryName, kCanaryBytes));
    QVERIFY(sak::test::createJunction(link, outside));

    const auto result = exportInbox(store, sak::ExportFormat::CsvEmails, link);
    QVERIFY(result.has_value());
    QCOMPARE(result->items_exported, 0);
    QVERIFY(!result->errors.isEmpty());
    QCOMPARE(QDir(outside).entryList(QDir::Files | QDir::Hidden | QDir::System),
             QStringList{kCanaryName});
    QVERIFY(sak::test::canaryIntact(outside, kCanaryName, kCanaryBytes));
}

// A missing output folder below a junction is refused, never made inside the junction's target:
// QDir::mkpath made it there before the held open refused the export (F-L4-5).
void TestEmailExportWorker::outputFolderIsNeverMadeThroughAJunction() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString store = buildPlainStore(root, QStringLiteral("Body text."));
    QVERIFY(!store.isEmpty());
    const QString outside = root.filePath(QStringLiteral("outside"));
    const QString link = root.filePath(QStringLiteral("export"));
    QVERIFY(sak::test::createCanary(outside, kCanaryName, kCanaryBytes));
    QVERIFY(sak::test::createJunction(link, outside));

    const auto result =
        exportInbox(store, sak::ExportFormat::CsvEmails, link + QStringLiteral("/new/out"));
    QVERIFY(result.has_value());
    QCOMPARE(result->items_exported, 0);
    QVERIFY(!result->errors.isEmpty());
    QVERIFY2(QDir(outside).entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::Hidden).isEmpty(),
             "a folder was made through the junction");
    QCOMPARE(QDir(outside).entryList(QDir::Files | QDir::Hidden | QDir::System),
             QStringList{kCanaryName});
    QVERIFY(sak::test::canaryIntact(outside, kCanaryName, kCanaryBytes));
}

// An attachments-only export with a folder per message: a junction at that folder's name is
// refused as the folder, before any attachment is extracted, and nothing lands where it points
// (F-L4-5; the folder was made with QDir::mkpath, which accepts a junction that is there).
void TestEmailExportWorker::attachmentFolderIsNeverMadeThroughAJunction() {
    BuilderMessage mail;
    mail.subject = QStringLiteral("Report");
    mail.body_plain = QStringLiteral("Body text.");
    mail.date = QDateTime(QDate(2024, 1, 1), QTime(0, 0), QTimeZone::UTC);
    mail.attachments.append(
        BuilderAttachment{.name = QStringLiteral("data.bin"),
                          .mime_type = QStringLiteral("application/octet-stream"),
                          .data = QByteArrayLiteral("Hello Attach"),
                          .content_id = {}});
    BuilderFolder inbox;
    inbox.name = QStringLiteral("Inbox");
    inbox.messages.append(mail);

    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QDir root(temp.path());
    const QString store = root.filePath(QStringLiteral("store.pst"));
    {
        QFile file(store);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(PstStoreBuilder{}.build({inbox})) > 0);
    }
    QVERIFY(prepareOutAndCanary(root));
    const QString outside = root.filePath(QStringLiteral("outside"));
    QVERIFY(sak::test::createJunction(root.filePath(QStringLiteral("out/Report")), outside));

    PstParser parser;
    parser.open(store);
    QVERIFY(parser.isOpen());
    const sak::PstFolder* folder = folderNamed(parser.folderTree(), QStringLiteral("Inbox"));
    QVERIFY(folder != nullptr);
    sak::EmailExportConfig config;
    config.format = sak::ExportFormat::Attachments;
    config.output_path = root.filePath(QStringLiteral("out"));
    config.has_folder = true;
    config.folder_id = folder->node_id;
    config.flatten_attachments = false;
    EmailExportWorker worker;
    QSignalSpy complete_spy(&worker, &EmailExportWorker::exportComplete);
    worker.exportItems(&parser, config);
    parser.close();

    QCOMPARE(complete_spy.count(), 1);
    const auto result = complete_spy.first().first().value<sak::EmailExportResult>();
    QCOMPARE(result.items_exported, 0);
    const QString errors = result.errors.join(QLatin1Char('|'));
    QVERIFY2(errors.contains(QStringLiteral("failed to create attachment folder: ")),
             qPrintable(errors));
    QCOMPARE(QDir(outside).entryList(QDir::Files | QDir::Hidden | QDir::System),
             QStringList{kCanaryName});
    QVERIFY(sak::test::canaryIntact(outside, kCanaryName, kCanaryBytes));
}

QTEST_MAIN(TestEmailExportWorker)
#include "test_email_export_worker.moc"
