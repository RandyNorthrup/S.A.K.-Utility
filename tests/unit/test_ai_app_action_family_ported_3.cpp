// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_app_action_family_ported_3.cpp
/// @brief sak_app_action, headless (part 3 of 5): the MBOX and PST attachment savers,
/// restore_recoverable, export_pst, the zip archive ops, scan_directory and preview_app_data.
///
/// Ported from the AI panel's tool-dispatch suite with every assertion kept: each case now
/// drives AiAppActionToolHandler over the service and registry the panel builds
/// (AppActionFamilyFixture), with no AiAssistantPanel. The panel's in-call gate stays with
/// the panel; the fixture's stand-in answers it as the panel's suite did.

#include "sak/ai/ai_prompt_assembler.h"

#include "../support/ai_app_action_family_fixture.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <QUuid>
#include <QVector>

namespace sak {

using sak_test::AppActionFamilyFixture;
using sak_test::runArchiveOp;
using sak_test::writeSampleMbox;
using sak_test::writeTextFile;

class TestAiAppActionFamilyPorted3 : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Keeps the actions' own folders (AppData, Documents) out of the real user's, as the
    // panel's suite did.
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // ------------------------------------------------------------------
    // email.save_mbox_attachments -- MUTATING (not destructive): extracts one message's
    // attachments into an EXISTING dir via the app's OWN AttachmentBatchSave. Proofs:
    // (1) listed mutating so the gate fires, (2) a chat session refuses it, (3) gated +
    // approved it really writes the decoded attachment to disk, (4) honesty + guards.
    // ------------------------------------------------------------------

    void saveMboxAttachmentsListedAsMutating() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("email.save_mbox_attachments")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // Gated + approved in Unattended, the op runs the REAL saver: the base64 attachment is
    // decoded and written to disk with the exact bytes. Proves end-to-end execution.
    void saveMboxAttachmentsRunsWhenGated() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("in.mbox"));
        writeMboxWithAttachment(path);
        const QString out_dir = dir.filePath(QStringLiteral("saved"));
        QVERIFY(QDir().mkpath(out_dir));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("message_index"), 0},
                                                {QStringLiteral("output_dir"), out_dir},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_mbox_attachments")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("saved_count")).toInt(), 1);
        QCOMPARE(data.value(QStringLiteral("failed_count")).toInt(), 0);
        QCOMPARE(data.value(QStringLiteral("attachment_total")).toInt(), 1);
        const QString saved = out_dir + QStringLiteral("/note.txt");
        QVERIFY(QFile::exists(saved));
        QFile check(saved);
        QVERIFY(check.open(QIODevice::ReadOnly));
        QCOMPARE(check.readAll(), QByteArray("hello world"));
    }

    void saveMboxAttachmentsHandlesNestedMultipart() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("nested.mbox"));
        writeMboxNestedMultipart(path);
        const QString out_dir = dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(out_dir));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("message_index"), 0},
                                                {QStringLiteral("output_dir"), out_dir},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_mbox_attachments")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("attachment_total")).toInt(), 2);
        QCOMPARE(data.value(QStringLiteral("saved_count")).toInt(), 2);
        QCOMPARE(data.value(QStringLiteral("failed_count")).toInt(), 0);
        // Each file has its OWN bytes -- not swapped and not misreported.
        QFile pic(out_dir + QStringLiteral("/pic.png"));
        QVERIFY(pic.open(QIODevice::ReadOnly));
        QCOMPARE(pic.readAll(), QByteArray("ABC"));
        QFile pdf(out_dir + QStringLiteral("/report.pdf"));
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QCOMPARE(pdf.readAll(), QByteArray("DEF"));
    }

    // A message with no attachments is an honest FAILURE (nothing to save), never a false success.
    void saveMboxAttachmentsNoAttachmentsFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("plain.mbox"));
        writeSampleMbox(path);  // its messages carry no attachments
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("message_index"), 0},
                                                {QStringLiteral("output_dir"), dir.path()},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_mbox_attachments")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("no attachments")));
    }

    // A UNC/network source is refused before opening (shared guard).
    void saveMboxAttachmentsRejectsNetworkPath() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"),
                               QStringLiteral("\\\\attacker.example.com\\share\\in.mbox")},
                              {QStringLiteral("message_index"), 0},
                              {QStringLiteral("output_dir"), dir.path()},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_mbox_attachments")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // A non-existent output_dir fails closed (the saver never creates directories).
    void saveMboxAttachmentsRejectsMissingOutputDir() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("in.mbox"));
        writeMboxWithAttachment(path);
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"), path},
                              {QStringLiteral("message_index"), 0},
                              {QStringLiteral("output_dir"), dir.filePath(QStringLiteral("nope"))},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_mbox_attachments")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("existing directory")));
    }

    // ------------------------------------------------------------------
    // email.save_pst_attachments -- MUTATING (not destructive) PST/OST pair to
    // save_mbox_attachments. Shape + guard certed (no hand-buildable PST fixture, like read_pst /
    // search_pst; the real saver + honesty are covered by the MBOX save certs -- same
    // AttachmentBatchSave + AttachmentSaveTally + buildAttachmentSaveResult path). Runs the app's
    // OWN PstParser readAttachments/readAttachmentData index-aligned pair.
    // ------------------------------------------------------------------

    void savePstAttachmentsListedAsMutating() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("email.save_pst_attachments")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // A missing message_node_id fails cleanly (never opens the file).
    void savePstAttachmentsMissingNodeIdFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"), dir.filePath(QStringLiteral("x.pst"))},
                              {QStringLiteral("output_dir"), dir.path()},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_pst_attachments")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("message_node_id")));
    }

    // A UNC/network source is refused before opening.
    void savePstAttachmentsRejectsNetworkPath() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"),
                               QStringLiteral("\\\\attacker.example.com\\share\\in.pst")},
                              {QStringLiteral("message_node_id"), 2'097'188},
                              {QStringLiteral("output_dir"), dir.path()},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_pst_attachments")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // A non-existent output_dir fails closed (a regular non-PST file passes the isFile check, so
    // the validator reaches the output_dir check before any parser open).
    void savePstAttachmentsRejectsMissingOutputDir() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("blob.pst"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("not a pst"), static_cast<qint64>(9));
        }
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"), path},
                              {QStringLiteral("message_node_id"), 2'097'188},
                              {QStringLiteral("output_dir"), dir.filePath(QStringLiteral("nope"))},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_pst_attachments")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("existing directory")));
    }

    // A regular file that is not a valid PST/OST fails honestly at open (never a false success).
    void savePstAttachmentsGarbageFileOpenFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("blob.pst"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("not a pst"), static_cast<qint64>(9));
        }
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("message_node_id"), 2'097'188},
                                                {QStringLiteral("output_dir"), dir.path()},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.save_pst_attachments")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("valid PST/OST")));
    }

    // ------------------------------------------------------------------
    // imaging.restore_recoverable -- MUTATING (not destructive) pair to imaging.scan_recoverable.
    // Recovers carved files out of an offline image FILE (opened read-only, hashed before+after)
    // into a directory via the app's OWN FileRecoveryEngine::restoreCandidates. Proofs: listed
    // mutating, chat refuses it, a real range is recovered byte-exact, a traversal-laced extension
    // is neutralized (output stays in the destination), and the guards fail closed.
    // ------------------------------------------------------------------

    void restoreRecoverableListedAsMutating() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("imaging.restore_recoverable")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // Gated + approved, the op reads the image read-only and writes the recovered 32-byte range to
    // the destination with the derived name recovered_<16-hex-offset>.<ext>, byte-exact.
    void restoreRecoverableRecoversBytes() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString image = dir.filePath(QStringLiteral("disk.img"));
        const QByteArray payload = QByteArrayLiteral("RECOVERED-PAYLOAD-0123456789ABCD");
        writeRecoveryImage(image, payload);
        const QString dest = dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(dest));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject cand{
            {QStringLiteral("offset_bytes"), 16},
            {QStringLiteral("size_bytes"), 32},
            {QStringLiteral("extension"), QStringLiteral("bin")},
        };
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("image_path"), image},
                                                {QStringLiteral("destination_directory"), dest},
                                                {QStringLiteral("candidates"), QJsonArray{cand}},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.restore_recoverable")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("restored_count")).toInt(), 1);
        QVERIFY(data.value(QStringLiteral("source_opened_read_only")).toBool());
        QVERIFY(data.value(QStringLiteral("source_not_mutated")).toBool());
        QFile out(dest + QStringLiteral("/recovered_0000000000000010.bin"));
        QVERIFY(out.open(QIODevice::ReadOnly));
        QCOMPARE(out.readAll(), payload);
    }

    // A traversal-laced extension is sanitized to letters/digits, so the recovered file stays
    // inside the destination and no file escapes it.
    void restoreRecoverableNeutralizesTraversalExtension() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString image = dir.filePath(QStringLiteral("disk.img"));
        writeRecoveryImage(image, QByteArrayLiteral("RECOVERED-PAYLOAD-0123456789ABCD"));
        const QString dest = dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(dest));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject cand{
            {QStringLiteral("offset_bytes"), 16},
            {QStringLiteral("size_bytes"), 32},
            {QStringLiteral("extension"), QStringLiteral("../../../evil")},
        };
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("image_path"), image},
                                                {QStringLiteral("destination_directory"), dest},
                                                {QStringLiteral("candidates"), QJsonArray{cand}},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.restore_recoverable")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        // Sanitized to "evil"; the file is inside dest and nothing escaped above it.
        QVERIFY(QFile::exists(dest + QStringLiteral("/recovered_0000000000000010.evil")));
        QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("evil"))));
        QVERIFY(!QFile::exists(dir.path() + QStringLiteral("/../evil")));
    }

    // A candidate whose byte range runs past the end of the image is refused (never an OOB read).
    void restoreRecoverableRejectsOutOfRangeCandidate() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString image = dir.filePath(QStringLiteral("disk.img"));
        writeRecoveryImage(image,
                           QByteArrayLiteral("RECOVERED-PAYLOAD-0123456789ABCD"));  // 64 bytes
        const QString dest = dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(dest));
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject cand{
            {QStringLiteral("offset_bytes"), 40},
            {QStringLiteral("size_bytes"), 1000},
        };  // 40+1000 > 64
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("image_path"), image},
                                                {QStringLiteral("destination_directory"), dest},
                                                {QStringLiteral("candidates"), QJsonArray{cand}},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.restore_recoverable")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("outside")));
    }

    // Candidates whose sizes SUM past the image size are refused (anti disk-fill amplification):
    // two 40-byte ranges (each individually in-bounds of the 64-byte image) sum to 80 > 64.
    void restoreRecoverableRejectsAggregateOverflow() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString image = dir.filePath(QStringLiteral("disk.img"));
        writeRecoveryImage(image,
                           QByteArrayLiteral("RECOVERED-PAYLOAD-0123456789ABCD"));  // 64 bytes
        const QString dest = dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(dest));
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonArray cands{
            QJsonObject{{QStringLiteral("offset_bytes"), 0}, {QStringLiteral("size_bytes"), 40}},
            QJsonObject{{QStringLiteral("offset_bytes"), 10}, {QStringLiteral("size_bytes"), 40}},
        };
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("image_path"), image},
                                                {QStringLiteral("destination_directory"), dest},
                                                {QStringLiteral("candidates"), cands},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.restore_recoverable")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("combined candidate size")));
        // Nothing was written.
        QVERIFY(QDir(dest).entryList(QDir::Files).isEmpty());
    }

    // An empty candidate list fails cleanly.
    void restoreRecoverableNoCandidatesFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString image = dir.filePath(QStringLiteral("disk.img"));
        writeRecoveryImage(image, QByteArrayLiteral("RECOVERED-PAYLOAD-0123456789ABCD"));
        const QString dest = dir.filePath(QStringLiteral("out"));
        QVERIFY(QDir().mkpath(dest));
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("image_path"), image},
                                                {QStringLiteral("destination_directory"), dest},
                                                {QStringLiteral("candidates"), QJsonArray{}},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.restore_recoverable")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("candidate")));
    }

    // A UNC/network image path is refused before opening.
    void restoreRecoverableRejectsNetworkPath() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject cand{
            {QStringLiteral("offset_bytes"), 0},
            {QStringLiteral("size_bytes"), 4},
        };
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("image_path"),
                               QStringLiteral("\\\\attacker.example.com\\share\\disk.img")},
                              {QStringLiteral("destination_directory"), dir.path()},
                              {QStringLiteral("candidates"), QJsonArray{cand}},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.restore_recoverable")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // A non-existent destination_directory fails closed with a schema-matching field name.
    void restoreRecoverableRejectsMissingDest() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString image = dir.filePath(QStringLiteral("disk.img"));
        writeRecoveryImage(image, QByteArrayLiteral("RECOVERED-PAYLOAD-0123456789ABCD"));
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject cand{
            {QStringLiteral("offset_bytes"), 16},
            {QStringLiteral("size_bytes"), 32},
        };
        const QString args = QString::fromUtf8(
            QJsonDocument(
                QJsonObject{
                    {QStringLiteral("image_path"), image},
                    {QStringLiteral("destination_directory"), dir.filePath(QStringLiteral("nope"))},
                    {QStringLiteral("candidates"), QJsonArray{cand}},
                })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.restore_recoverable")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        const QString msg = result.value(QStringLiteral("message")).toString();
        QVERIFY(msg.contains(QStringLiteral("existing directory")));
        QVERIFY(
            msg.contains(QStringLiteral("destination_directory")));  // matches the schema arg name
    }

    // W-net-... email.export_pst: exports a PST/OST via EmailExportWorker::exportItems, mirroring
    // export_mbox. Listed with the SAME risk flags (mutating, not read_only/destructive/admin).
    void exportPstListedAsMutating() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("email.export_pst")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // email.export_pst: both source and destination reject UNC/network/device paths (shared guard).
    void exportPstRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString unc = QStringLiteral("\\\\attacker.example.com\\share\\x.pst");
        const QString unc_out = QStringLiteral("//attacker.example.com/share/out");
        struct Case {
            QString path;
            QString output_path;
        };
        const QVector<Case> cases = {
            {unc, QStringLiteral("C:/tmp/out")},
            {QStringLiteral("C:/tmp/in.pst"), unc_out},
        };
        for (const Case& c : cases) {
            const QString args =
                QString::fromUtf8(QJsonDocument(QJsonObject{
                                                    {QStringLiteral("path"), c.path},
                                                    {QStringLiteral("output_path"), c.output_path},
                                                })
                                      .toJson(QJsonDocument::Compact));
            const QJsonObject result = fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), QStringLiteral("email.export_pst")},
                {QStringLiteral("arguments"), args},
            });
            QVERIFY(!result.value(QStringLiteral("success")).toBool());
            QVERIFY(result.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("network")));
        }
    }

    // email.export_pst: missing required args fail cleanly (never opens a parser or writes).
    void exportPstMissingArgsFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.export_pst")},
            {QStringLiteral("arguments"), QStringLiteral("{\"path\":\"x.pst\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("output_path")));
    }

    // email.export_pst: a readable file that is NOT a PST/OST is refused honestly via isOpen()==
    // false. Deterministic end-to-end: valid args (local paths, new output dir) pass validation and
    // reach PstParser::open, which fails on the non-PST content -- no crash, no files written. (A
    // valid PST is not hand-buildable in a unit test, so the success path is covered by the email
    // panel's own PST tests; here we prove the honest-failure path.)
    void exportPstRejectsNonPstFile() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("not.pst"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("this is definitely not a PST store\n") > 0);
        }
        const QString out_dir = dir.filePath(QStringLiteral("pst_out"));  // new/empty

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("output_path"), out_dir},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.export_pst")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("Not a valid PST/OST")));
    }

    // ------------------------------------------------------------------
    // files.compress_zip / files.extract_zip -- MUTATING (not destructive) archive
    // ops. Prove listing/gating parity with the export ops, a real compress->extract
    // round-trip when gated, and that the op-layer guards (UNC, .zip name, no-clobber
    // output, new/empty destination) fail closed. The engine's zip-slip/bomb hardening
    // is its own concern; these cert the dispatch + guards + honest result channel.
    // ------------------------------------------------------------------

    void archiveOpsListedAsMutating() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        verifyArchiveOpMutating(actions, QStringLiteral("files.compress_zip"));
        verifyArchiveOpMutating(actions, QStringLiteral("files.extract_zip"));
    }

    // Real end-to-end when gated in Unattended: compress a folder into a new .zip, then extract it
    // into a new dir and confirm the file content round-trips. Also proves the gate was traversed.
    void compressExtractRoundTripWhenGated() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString src = dir.filePath(QStringLiteral("src"));
        writeTextFile(src + QStringLiteral("/a.txt"), QByteArrayLiteral("hello A"));
        writeTextFile(src + QStringLiteral("/nested/b.txt"), QByteArrayLiteral("hello B"));
        const QString zip_path = dir.filePath(QStringLiteral("out.zip"));
        const QString dest = dir.filePath(QStringLiteral("unpacked"));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QJsonObject compressed =
            runArchiveOp(fixture,
                         QStringLiteral("files.compress_zip"),
                         QJsonObject{
                             {QStringLiteral("sources"), QJsonArray{src}},
                             {QStringLiteral("output_path"), zip_path},
                         });
        QVERIFY(compressed.value(QStringLiteral("success")).toBool());
        QVERIFY(QFileInfo::exists(zip_path));
        // Exactly one gated question has been asked here (before the extract dispatch runs).
        QCOMPARE(fixture.promptingAsks(), 1);

        const QJsonObject extracted = runArchiveOp(fixture,
                                                   QStringLiteral("files.extract_zip"),
                                                   QJsonObject{
                                                       {QStringLiteral("archive_path"), zip_path},
                                                       {QStringLiteral("destination_dir"), dest},
                                                   });
        QVERIFY(extracted.value(QStringLiteral("success")).toBool());
        QFile a(dest + QStringLiteral("/src/a.txt"));
        QVERIFY(a.open(QIODevice::ReadOnly));
        QCOMPARE(a.readAll(), QByteArrayLiteral("hello A"));
        QFile b(dest + QStringLiteral("/src/nested/b.txt"));
        QVERIFY(b.open(QIODevice::ReadOnly));
        QCOMPARE(b.readAll(), QByteArrayLiteral("hello B"));
    }

    // compress_zip guards all fail closed (never write a clobbering or off-box archive). Gated in
    // Unattended so a guard failure is what stops each case, not the policy gate.
    void compressZipGuardsFailClosed() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString good_src = dir.filePath(QStringLiteral("a.txt"));
        writeTextFile(good_src, QByteArrayLiteral("x"));
        const QString existing_zip = dir.filePath(QStringLiteral("exists.zip"));
        writeTextFile(existing_zip, QByteArrayLiteral("PK"));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QVector<QJsonObject> bad = {
            // UNC source
            QJsonObject{
                {QStringLiteral("sources"), QJsonArray{QStringLiteral("\\\\host\\share\\a.txt")}},
                {QStringLiteral("output_path"), dir.filePath(QStringLiteral("o.zip"))},
            },
            // UNC output
            QJsonObject{
                {QStringLiteral("sources"), QJsonArray{good_src}},
                {QStringLiteral("output_path"), QStringLiteral("//host/share/o.zip")},
            },
            // non-.zip output
            QJsonObject{
                {QStringLiteral("sources"), QJsonArray{good_src}},
                {QStringLiteral("output_path"), dir.filePath(QStringLiteral("o.tar"))},
            },
            // output already exists (no clobber)
            QJsonObject{
                {QStringLiteral("sources"), QJsonArray{good_src}},
                {QStringLiteral("output_path"), existing_zip},
            },
            // missing source
            QJsonObject{
                {QStringLiteral("sources"), QJsonArray{dir.filePath(QStringLiteral("nope.txt"))}},
                {QStringLiteral("output_path"), dir.filePath(QStringLiteral("o.zip"))},
            },
            // missing args (no sources)
            QJsonObject{{QStringLiteral("output_path"), dir.filePath(QStringLiteral("o.zip"))}},
        };
        // One expected refusal per case, in order. !success alone let ANY guard stand in for the
        // intended one -- so a single over-broad screen (or the reparse check firing on the temp
        // dir) would have satisfied all six while several of these guards were dead.
        const QStringList expected = {
            QStringLiteral("compress_zip does not allow network/UNC or device sources: "
                           "\\\\host\\share\\a.txt"),
            QStringLiteral("compress_zip does not allow network/UNC or device paths"),
            QStringLiteral("output_path must end in .zip"),
            QStringLiteral("output_path already exists (refusing to overwrite): ") + existing_zip,
            QStringLiteral("No such source: ") + dir.filePath(QStringLiteral("nope.txt")),
            // An ABSENT 'sources' key is Undefined, not an empty array, so it is caught by the
            // type screen in compressSourcesFromArgs -- validateCompressInputs' requires-both
            // message is reached only by an empty array or an empty output_path.
            QStringLiteral("sources must be an array of absolute file/folder paths"),
        };
        QCOMPARE(bad.size(), expected.size());
        for (qsizetype index = 0; index < bad.size(); ++index) {
            const QJsonObject result =
                runArchiveOp(fixture, QStringLiteral("files.compress_zip"), bad.at(index));
            QVERIFY(!result.value(QStringLiteral("success")).toBool());
            QCOMPARE(result.value(QStringLiteral("message")).toString(), expected.at(index));
            QVERIFY(!result.contains(QStringLiteral("failure_class")));  // a guard, not the gate
        }
        // The pre-existing archive was never clobbered/removed by a failed run.
        QCOMPARE(QFile(existing_zip).size(), static_cast<qint64>(2));
    }

    // extract_zip guards fail closed (never read over SMB, never clobber a populated directory).
    void extractZipGuardsFailClosed() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString real_zip = dir.filePath(QStringLiteral("real.zip"));
        writeTextFile(dir.filePath(QStringLiteral("src/a.txt")), QByteArrayLiteral("x"));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        // Make one genuine archive so the "non-empty destination" case reaches the dir guard.
        (void)runArchiveOp(fixture,
                           QStringLiteral("files.compress_zip"),
                           QJsonObject{
                               {QStringLiteral("sources"),
                                QJsonArray{dir.filePath(QStringLiteral("src"))}},
                               {QStringLiteral("output_path"), real_zip},
                           });
        const QString nonempty = dir.filePath(QStringLiteral("populated"));
        writeTextFile(nonempty + QStringLiteral("/keep.txt"), QByteArrayLiteral("keep"));

        const QVector<QJsonObject> bad = {
            // UNC archive
            QJsonObject{
                {QStringLiteral("archive_path"), QStringLiteral("\\\\host\\share\\a.zip")},
                {QStringLiteral("destination_dir"), dir.filePath(QStringLiteral("d1"))},
            },
            // UNC destination
            QJsonObject{
                {QStringLiteral("archive_path"), real_zip},
                {QStringLiteral("destination_dir"), QStringLiteral("//host/share/out")},
            },
            // nonexistent archive
            QJsonObject{
                {QStringLiteral("archive_path"), dir.filePath(QStringLiteral("nope.zip"))},
                {QStringLiteral("destination_dir"), dir.filePath(QStringLiteral("d2"))},
            },
            // non-empty destination (would clobber)
            QJsonObject{
                {QStringLiteral("archive_path"), real_zip},
                {QStringLiteral("destination_dir"), nonempty},
            },
            // missing args
            QJsonObject{{QStringLiteral("archive_path"), real_zip}},
        };
        // Per-case refusal text. The first two cases SHARE a message (the shared screen tests
        // both paths at once) -- which is exactly why a bare !success could not show that the
        // destination side was screened at all.
        const QStringList expected = {
            QStringLiteral("extract_zip does not allow network/UNC or device paths"),
            QStringLiteral("extract_zip does not allow network/UNC or device paths"),
            QStringLiteral("No such archive file: ") + dir.filePath(QStringLiteral("nope.zip")),
            QStringLiteral("destination_dir must be a new or empty directory (refusing to write "
                           "into a non-empty directory to avoid overwriting existing files): ") +
                nonempty,
            QStringLiteral("extract_zip requires 'archive_path' and 'destination_dir'"),
        };
        QCOMPARE(bad.size(), expected.size());
        for (qsizetype index = 0; index < bad.size(); ++index) {
            const QJsonObject result =
                runArchiveOp(fixture, QStringLiteral("files.extract_zip"), bad.at(index));
            QVERIFY(!result.value(QStringLiteral("success")).toBool());
            QCOMPARE(result.value(QStringLiteral("message")).toString(), expected.at(index));
            QVERIFY(!result.contains(QStringLiteral("failure_class")));  // a guard, not the gate
        }
        // The populated directory's pre-existing file survived every refused extract.
        QVERIFY(QFileInfo::exists(nonempty + QStringLiteral("/keep.txt")));
    }

    // extract_zip's validation errors must name ITS OWN schema fields (archive_path/
    // destination_dir), not the shared validator's export field names -- otherwise a model cannot
    // correct the right argument (the schema is additionalProperties:false).
    void extractZipErrorNamesItsOwnFields() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString real_zip = dir.filePath(QStringLiteral("real.zip"));
        writeTextFile(dir.filePath(QStringLiteral("src/a.txt")), QByteArrayLiteral("x"));
        const QString nonempty = dir.filePath(QStringLiteral("populated"));
        writeTextFile(nonempty + QStringLiteral("/keep.txt"), QByteArrayLiteral("keep"));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        (void)runArchiveOp(fixture,
                           QStringLiteral("files.compress_zip"),
                           QJsonObject{
                               {QStringLiteral("sources"),
                                QJsonArray{dir.filePath(QStringLiteral("src"))}},
                               {QStringLiteral("output_path"), real_zip},
                           });

        // Missing destination_dir -> error names archive_path + destination_dir, never output_path.
        const QJsonObject missing =
            runArchiveOp(fixture,
                         QStringLiteral("files.extract_zip"),
                         QJsonObject{{QStringLiteral("archive_path"), real_zip}});
        const QString missing_msg = missing.value(QStringLiteral("message")).toString();
        QVERIFY(missing_msg.contains(QStringLiteral("destination_dir")));
        QVERIFY(!missing_msg.contains(QStringLiteral("output_path")));

        // Non-empty destination -> the new/empty-dir error names destination_dir, not output_path.
        const QJsonObject nonempty_result =
            runArchiveOp(fixture,
                         QStringLiteral("files.extract_zip"),
                         QJsonObject{
                             {QStringLiteral("archive_path"), real_zip},
                             {QStringLiteral("destination_dir"), nonempty},
                         });
        const QString nonempty_msg = nonempty_result.value(QStringLiteral("message")).toString();
        QVERIFY(nonempty_msg.contains(QStringLiteral("destination_dir")));
        QVERIFY(!nonempty_msg.contains(QStringLiteral("output_path")));
    }

    // files.list_archive: read-only inspection. Compress a known tree, then list the archive and
    // confirm the entries + counts round-trip. Read-only -> UNGATED even in a Chat session.
    void listArchiveListsEntriesUngated() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString src = dir.filePath(QStringLiteral("src"));
        writeTextFile(src + QStringLiteral("/a.txt"), QByteArrayLiteral("hello A"));
        writeTextFile(src + QStringLiteral("/nested/b.txt"), QByteArrayLiteral("hello B"));
        const QString zip = dir.filePath(QStringLiteral("out.zip"));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject compressed =
            runArchiveOp(fixture,
                         QStringLiteral("files.compress_zip"),
                         QJsonObject{
                             {QStringLiteral("sources"), QJsonArray{src}},
                             {QStringLiteral("output_path"), zip},
                         });
        QVERIFY(compressed.value(QStringLiteral("success")).toBool());

        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research
        const QJsonObject listed = runArchiveOp(fixture,
                                                QStringLiteral("files.list_archive"),
                                                QJsonObject{{QStringLiteral("archive_path"), zip}});
        QVERIFY(!listed.contains(QStringLiteral("failure_class")));  // read-only, never gated
        QVERIFY(listed.value(QStringLiteral("success")).toBool());
        const QJsonObject data = listed.value(QStringLiteral("data")).toObject();
        // Exactly the four archived entries: the "src" and "src/nested" directory records plus
        // the two files. A >= 2 floor could not see the directory records going missing (which
        // is what makes an extract recreate the tree) nor a duplicate entry being written.
        QCOMPARE(data.value(QStringLiteral("total_entries")).toInt(), 4);
        QCOMPARE(data.value(QStringLiteral("reported_entries")).toInt(), 4);
        QCOMPARE(data.value(QStringLiteral("truncated")).toBool(), false);
        // 7 bytes each, directories counted as 0 -- so the sum also proves the dir entries did
        // not pick up a bogus size.
        QCOMPARE(data.value(QStringLiteral("total_uncompressed_bytes")).toInt(), 14);
        bool have_a = false;
        bool have_b = false;
        for (const auto& value : data.value(QStringLiteral("entries")).toArray()) {
            const QString p = value.toObject().value(QStringLiteral("path")).toString();
            have_a = have_a || p.contains(QStringLiteral("a.txt"));
            have_b = have_b || p.contains(QStringLiteral("b.txt"));
        }
        QVERIFY(have_a);
        QVERIFY(have_b);
    }

    void listArchiveMissingArgFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            runArchiveOp(fixture, QStringLiteral("files.list_archive"), QJsonObject{});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("archive_path")));
    }

    // A non-zip file makes listEntries fail (isReadable false), which the op maps to an HONEST
    // failure -- never a fake "0 entries" empty listing.
    void listArchiveNonArchiveFileReportsFailure() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("not.zip"));
        writeTextFile(path, QByteArrayLiteral("this is definitely not a zip archive"));
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            runArchiveOp(fixture,
                         QStringLiteral("files.list_archive"),
                         QJsonObject{{QStringLiteral("archive_path"), path}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("list"), Qt::CaseInsensitive));
    }

    // files.scan_directory: read-only tree walk + disk-usage totals. Deterministic temp tree ->
    // exact file/dir counts + total bytes, entries include the files, ungated in a Chat session.
    void scanDirectoryListsTreeUngated() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        writeTextFile(dir.filePath(QStringLiteral("a/b.txt")), QByteArrayLiteral("hello"));
        writeTextFile(dir.filePath(QStringLiteral("a/c/d.txt")), QByteArrayLiteral("worldworld"));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research
        const QJsonObject result =
            runArchiveOp(fixture,
                         QStringLiteral("files.scan_directory"),
                         QJsonObject{{QStringLiteral("root_path"), dir.path()}});
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // read-only, never gated
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("files_found")).toInt(), 2);
        QCOMPARE(data.value(QStringLiteral("directories_found")).toInt(), 2);
        QCOMPARE(data.value(QStringLiteral("total_size_bytes")).toDouble(), 15.0);
        // A clean temp tree finishes fully with no unreadable subdirs.
        QVERIFY(data.value(QStringLiteral("scan_complete")).toBool());
        QCOMPARE(data.value(QStringLiteral("errors_encountered")).toInt(), 0);
        bool have_b = false;
        bool have_d = false;
        for (const auto& value : data.value(QStringLiteral("entries")).toArray()) {
            const QString p = value.toObject().value(QStringLiteral("path")).toString();
            have_b = have_b || p.contains(QStringLiteral("b.txt"));
            have_d = have_d || p.contains(QStringLiteral("d.txt"));
        }
        QVERIFY(have_b);
        QVERIFY(have_d);
    }

    void scanDirectoryMissingArgFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            runArchiveOp(fixture, QStringLiteral("files.scan_directory"), QJsonObject{});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("root_path")));
    }

    void scanDirectoryRejectsNonDirectory() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(QStringLiteral("x.txt"));
        writeTextFile(file, QByteArrayLiteral("x"));
        AppActionFamilyFixture fixture;
        const QJsonObject result = runArchiveOp(fixture,
                                                QStringLiteral("files.scan_directory"),
                                                QJsonObject{{QStringLiteral("root_path"), file}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("directory")));
    }

    // min_file_size must actually filter (it was a silent no-op: the engine only honors it when
    // calculate_sizes is on, which this op keeps off; the op now applies it in the callback).
    void scanDirectoryHonorsMinFileSize() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        writeTextFile(dir.filePath(QStringLiteral("small.txt")), QByteArray(3, 'x'));
        writeTextFile(dir.filePath(QStringLiteral("big.txt")), QByteArray(100, 'y'));
        AppActionFamilyFixture fixture;
        const QJsonObject result = runArchiveOp(fixture,
                                                QStringLiteral("files.scan_directory"),
                                                QJsonObject{
                                                    {QStringLiteral("root_path"), dir.path()},
                                                    {QStringLiteral("min_file_size"), 50},
                                                });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("files_found")).toInt(), 1);
        QCOMPARE(data.value(QStringLiteral("total_size_bytes")).toDouble(), 100.0);
        bool have_small = false;
        bool have_big = false;
        for (const auto& value : data.value(QStringLiteral("entries")).toArray()) {
            const QString p = value.toObject().value(QStringLiteral("path")).toString();
            have_small = have_small || p.contains(QStringLiteral("small.txt"));
            have_big = have_big || p.contains(QStringLiteral("big.txt"));
        }
        QVERIFY(have_big);
        QVERIFY(!have_small);
    }

    // backup.preview_app_data with no app_name fails cleanly (never scans).
    void previewAppDataMissingNameFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            runArchiveOp(fixture, QStringLiteral("backup.preview_app_data"), QJsonObject{});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("app_name")));
    }

    // backup.preview_app_data is read-only: even in a chat/research session it RUNS (never
    // policy_blocked). A random GUID-like app name matches no standard data directory, so it
    // returns an honest empty preview (found=false, zero size, scan_complete=true) -- not a masked
    // failure.
    void previewAppDataUnknownAppRunsUngatedAndReportsEmpty() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research
        const QString args = QString::fromUtf8(
            QJsonDocument(
                QJsonObject{
                    {QStringLiteral("app_name"), QStringLiteral("NoSuchApp_5f3c1a9e_dead_beef")},
                })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("backup.preview_app_data")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY2(result.value(QStringLiteral("success")).toBool(),
                 qPrintable(result.value(QStringLiteral("message")).toString()));
        const QString message = result.value(QStringLiteral("message")).toString();
        QVERIFY2(!message.contains(QStringLiteral("policy")), qPrintable(message));
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(!data.value(QStringLiteral("found")).toBool());
        QCOMPARE(data.value(QStringLiteral("directory_count")).toInt(), 0);
        QCOMPARE(data.value(QStringLiteral("total_size_bytes")).toDouble(), 0.0);
        QVERIFY(data.value(QStringLiteral("scan_complete")).toBool());
    }

    // backup.preview_app_data discovers a fixture under Qt's isolated test-mode AppData root and
    // sizes it via the hardened file_scanner. No real Documents content is touched.
    void previewAppDataSizesDiscoveredDir() {
        const QString app_data = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
        QVERIFY2(!app_data.isEmpty(), "Qt test-mode AppData location must resolve");
        const QString token = QStringLiteral("SakPreviewCanary") +
                              QUuid::createUuid().toString(QUuid::Id128).left(12);
        const QString app_dir = QDir(app_data).filePath(QStringLiteral("../") + token);
        QVERIFY2(QDir().mkpath(app_dir + QStringLiteral("/sub")),
                 "Could not create isolated app-data fixture");
        const auto cleanup = qScopeGuard([&] { QDir(app_dir).removeRecursively(); });

        const QByteArray payload(4096, 'z');
        {
            QFile file(app_dir + QStringLiteral("/sub/data.bin"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(payload), static_cast<qint64>(payload.size()));
        }

        AppActionFamilyFixture fixture;
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("app_name"), token}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("backup.preview_app_data")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY2(result.value(QStringLiteral("success")).toBool(),
                 qPrintable(result.value(QStringLiteral("message")).toString()));
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.value(QStringLiteral("found")).toBool());
        QCOMPARE(data.value(QStringLiteral("sized_count")).toInt(), 1);
        QCOMPARE(data.value(QStringLiteral("total_size_bytes")).toDouble(),
                 static_cast<double>(payload.size()));
        QCOMPARE(data.value(QStringLiteral("file_count")).toDouble(), 1.0);
        QVERIFY(data.value(QStringLiteral("scan_complete")).toBool());
        bool listed = false;
        for (const auto& value : data.value(QStringLiteral("paths")).toArray()) {
            listed = listed || value.toString().contains(token);
        }
        QVERIFY(listed);
    }

    // backup.preview_app_data refuses a PATH-SHAPED app_name. app_name is a plain application name,
    // never a path; a UNC/absolute/traversal value must be rejected BEFORE any discovery, so a
    // prompt-injected model cannot turn it into an outbound stat (a UNC value would otherwise leak
    // the NTLM hash). Covers UNC (both slash forms), a drive path, and a traversal.
    void previewAppDataRejectsPathLikeName() {
        AppActionFamilyFixture fixture;
        const QStringList names = {
            QStringLiteral("\\\\attacker.example.com\\share"),
            QStringLiteral("//attacker.example.com/share"),
            QStringLiteral("C:\\Windows"),
            QStringLiteral("../../secret"),
        };
        for (const QString& name : names) {
            const QString args =
                QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("app_name"), name}})
                                      .toJson(QJsonDocument::Compact));
            const QJsonObject result = fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), QStringLiteral("backup.preview_app_data")},
                {QStringLiteral("arguments"), args},
            });
            QVERIFY2(!result.value(QStringLiteral("success")).toBool(), qPrintable(name));
            QVERIFY2(result.value(QStringLiteral("message"))
                         .toString()
                         .contains(QStringLiteral("not a path")),
                     qPrintable(name));
        }
    }

    // Non-ASCII filenames must survive to the model intact (the reported path was built via the
    // NARROW generic_string() -> ANSI code page -> QString::fromStdString-as-UTF-8, which corrupted
    // accented/CJK names; it now converts via the wide path).
    void scanDirectoryPreservesNonAsciiNames() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString name = QString::fromUtf8("Caf\xC3\xA9.txt");  // "Cafe" with an acute e
        writeTextFile(dir.filePath(name), QByteArrayLiteral("x"));
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            runArchiveOp(fixture,
                         QStringLiteral("files.scan_directory"),
                         QJsonObject{{QStringLiteral("root_path"), dir.path()}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        bool found = false;
        for (const auto& value : result.value(QStringLiteral("data"))
                                     .toObject()
                                     .value(QStringLiteral("entries"))
                                     .toArray()) {
            found = found || value.toObject()
                                 .value(QStringLiteral("path"))
                                 .toString()
                                 .contains(QString::fromUtf8("Caf\xC3\xA9"));
        }
        QVERIFY(found);
    }

private:
    // A one-message mailbox whose message carries one base64 attachment "note.txt" =
    // "hello world" (11 bytes). Exercises the real MIME + base64 decode path in MboxParser.
    static void writeMboxWithAttachment(const QString& path) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray mbox =
            "From alice@example.com Mon Jan  1 00:00:00 2024\n"
            "From: alice@example.com\n"
            "Subject: Has attachment\n"
            "MIME-Version: 1.0\n"
            "Content-Type: multipart/mixed; boundary=\"BOUND\"\n"
            "\n"
            "--BOUND\n"
            "Content-Type: text/plain\n"
            "\n"
            "Body.\n"
            "--BOUND\n"
            "Content-Type: application/octet-stream; name=\"note.txt\"\n"
            "Content-Disposition: attachment; filename=\"note.txt\"\n"
            "Content-Transfer-Encoding: base64\n"
            "\n"
            "aGVsbG8gd29ybGQ=\n"
            "--BOUND--\n";
        QCOMPARE(file.write(mbox), static_cast<qint64>(mbox.size()));
    }

    // A message with a nested multipart/related (inline image "pic.png" = "ABC") followed by a
    // top-level PDF attachment "report.pdf" = "DEF". readMessageDetail enumerates attachments
    // RECURSIVELY but readAttachmentData/extractAttachmentBytes does NOT -- pairing them by index
    // would write the PDF's bytes under the image's name and report the PDF unreadable. The op uses
    // readAllAttachments (one recursive pass, name + bytes aligned), so BOTH land with the right
    // bytes under the right name.
    static void writeMboxNestedMultipart(const QString& path) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray mbox =
            "From alice@example.com Mon Jan  1 00:00:00 2024\n"
            "From: alice@example.com\n"
            "Subject: Nested\n"
            "MIME-Version: 1.0\n"
            "Content-Type: multipart/mixed; boundary=\"OUT\"\n"
            "\n"
            "--OUT\n"
            "Content-Type: multipart/related; boundary=\"IN\"\n"
            "\n"
            "--IN\n"
            "Content-Type: text/html\n"
            "\n"
            "<html>hi</html>\n"
            "--IN\n"
            "Content-Type: image/png\n"
            "Content-Disposition: inline; filename=\"pic.png\"\n"
            "Content-Transfer-Encoding: base64\n"
            "\n"
            "QUJD\n"
            "--IN--\n"
            "--OUT\n"
            "Content-Type: application/pdf\n"
            "Content-Disposition: attachment; filename=\"report.pdf\"\n"
            "Content-Transfer-Encoding: base64\n"
            "\n"
            "REVG\n"
            "--OUT--\n";
        QCOMPARE(file.write(mbox), static_cast<qint64>(mbox.size()));
    }

    // Build image file: 16 zero bytes, then a 32-byte payload at offset 16, then 16 zero bytes.
    static void writeRecoveryImage(const QString& path, const QByteArray& payload) {
        QCOMPARE(payload.size(), 32);
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(QByteArray(16, '\0')), static_cast<qint64>(16));
        QCOMPARE(file.write(payload), static_cast<qint64>(32));
        QCOMPARE(file.write(QByteArray(16, '\0')), static_cast<qint64>(16));
    }

    static void verifyArchiveOpMutating(const QJsonArray& actions, const QString& id) {
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() == id) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }
};

}  // namespace sak

QTEST_MAIN(sak::TestAiAppActionFamilyPorted3)
#include "test_ai_app_action_family_ported_3.moc"
