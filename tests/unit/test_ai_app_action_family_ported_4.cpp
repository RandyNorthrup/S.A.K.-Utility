// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_app_action_family_ported_4.cpp
/// @brief sak_app_action, headless (part 4 of 5): organize_directory, the Recycle Bin,
/// partition apply and preview, flash_image, the program and UWP uninstalls and the adapter
/// changes.
///
/// Ported from the AI panel's tool-dispatch suite with every assertion kept: each case now
/// drives AiAppActionToolHandler over the service and registry the panel builds
/// (AppActionFamilyFixture), with no AiAssistantPanel. The panel's in-call gate stays with
/// the panel; the fixture's stand-in answers it as the panel's suite did.

#include "sak/ai/ai_prompt_assembler.h"
#include "sak/leftover_scan_provenance.h"

#include "../support/ai_app_action_family_fixture.h"
#include "../support/iso_fixture.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace sak {

using sak_test::AppActionFamilyFixture;
using sak_test::runArchiveOp;
using sak_test::writeTextFile;

class TestAiAppActionFamilyPorted4 : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Keeps the actions' own folders (AppData, Documents) out of the real user's, as the
    // panel's suite did.
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // ------------------------------------------------------------------
    // W2b: organizer.organize_directory -- a DESTRUCTIVE mutating op (relocates
    // existing user files). Proves the destructive flag + restore-point path and
    // that the op refuses the data-loss "overwrite" collision strategy.
    // ------------------------------------------------------------------

    // W2b(1): registered mutating AND destructive, so the gate offers a restore point
    // / forces a confirm rather than skipping.
    void organizeListedAsMutatingDestructive() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("organizer.organize_directory")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W2b(3): in Unattended, the gate offers a restore point and the REAL organize
    // runs -- two files land in their category subfolders, movedCount is exact.
    void organizeMovesFilesWhenGated() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto write = [&](const QString& name) {
            QFile f(dir.filePath(name));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("data");
        };
        write(QStringLiteral("report.txt"));
        write(QStringLiteral("photo.jpg"));
        write(QStringLiteral("misc.zzz"));  // no category -> stays put

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QJsonObject mapping{
            {QStringLiteral("Docs"), QJsonArray{QStringLiteral("txt")}},
            {QStringLiteral("Images"), QJsonArray{QStringLiteral("jpg")}},
        };
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.organize_directory")},
            {QStringLiteral("arguments"), organizeArgs(dir.path(), mapping)},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("data"))
                     .toObject()
                     .value(QStringLiteral("files_moved"))
                     .toInt(),
                 2);
        QCOMPARE(fixture.promptingAsks(), 1);
        QVERIFY(QFile::exists(dir.filePath(QStringLiteral("Docs/report.txt"))));
        QVERIFY(QFile::exists(dir.filePath(QStringLiteral("Images/photo.jpg"))));
        QVERIFY(QFile::exists(dir.filePath(QStringLiteral("misc.zzz"))));     // uncategorized stays
        QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("report.txt"))));  // moved out
    }

    // W2b(4): the data-loss "overwrite" collision strategy is refused outright.
    void organizeRejectsOverwriteStrategy() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject mapping{{QStringLiteral("Docs"), QJsonArray{QStringLiteral("txt")}}};
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.organize_directory")},
            {QStringLiteral("arguments"),
             organizeArgs(dir.path(), mapping, QStringLiteral("overwrite"))},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("overwrite")));
    }

    // W2b(5): UNC/device target is refused before any filesystem work.
    void organizeRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject mapping{{QStringLiteral("Docs"), QJsonArray{QStringLiteral("txt")}}};
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.organize_directory")},
            {QStringLiteral("arguments"),
             organizeArgs(QStringLiteral("\\\\attacker\\share"), mapping)},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // W2b(7): a category name that would escape the target directory (path
    // separator / drive / "..") is refused, so a prompt-injected mapping cannot
    // relocate files outside the target. A sibling file outside stays untouched.
    void organizeRejectsEscapingCategoryName() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString target = dir.filePath(QStringLiteral("box"));
        QVERIFY(QDir().mkpath(target));
        {
            QFile f(target + QStringLiteral("/doc.txt"));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("x");
        }
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QStringList evil = {
            QStringLiteral(".."),
            QStringLiteral("..\\..\\loot"),
            QStringLiteral("sub/dir"),
        };
        for (const QString& category : evil) {
            const QJsonObject mapping{{category, QJsonArray{QStringLiteral("txt")}}};
            const QJsonObject result = fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), QStringLiteral("organizer.organize_directory")},
                {QStringLiteral("arguments"), organizeArgs(target, mapping)},
            });
            QVERIFY2(!result.value(QStringLiteral("success")).toBool(), qPrintable(category));
            QVERIFY2(result.value(QStringLiteral("message"))
                         .toString()
                         .contains(QStringLiteral("category name")),
                     qPrintable(category));
        }
        // The file never moved anywhere.
        QVERIFY(QFile::exists(target + QStringLiteral("/doc.txt")));
    }

    // W2b(6): a missing category_mapping fails cleanly (nothing is moved).
    void organizeMissingMappingFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{{QStringLiteral("target_directory"), dir.path()}})
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("organizer.organize_directory")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("category_mapping")));
    }

    // ------------------------------------------------------------------
    // files.delete_to_recycle_bin -- a DESTRUCTIVE (but recoverable) mutating op
    // that moves one file/dir to the Windows Recycle Bin via the app's OWN
    // sendPathToRecycleBin. Mirrors the organize_directory gate + guard coverage.
    // ------------------------------------------------------------------

    // Registered mutating AND destructive, no elevation.
    void recycleListedAsMutatingDestructive() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("files.delete_to_recycle_bin")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // In Unattended the gate offers a restore point and the REAL delete runs: the
    // file leaves its original location (moved to the Recycle Bin).
    void recycleDeletesFileWhenGated() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString file = dir.filePath(QStringLiteral("trash-me.txt"));
        writeTextFile(file, QByteArrayLiteral("disposable"));
        QVERIFY(QFile::exists(file));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = runArchiveOp(fixture,
                                                QStringLiteral("files.delete_to_recycle_bin"),
                                                QJsonObject{{QStringLiteral("path"), file}});

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(data.value(QStringLiteral("recycled")).toBool());
        QCOMPARE(data.value(QStringLiteral("was_directory")).toBool(), false);
        QVERIFY(!QFile::exists(file));  // moved out of its location (to the bin)
    }

    // A wildcard path is refused BEFORE the shell op (SHFileOperation would expand it and delete
    // many files). Runs in Unattended so the thunk executes and its own guard rejects (not the
    // gate).
    void recycleRejectsWildcardPath() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = runArchiveOp(
            fixture,
            QStringLiteral("files.delete_to_recycle_bin"),
            QJsonObject{{QStringLiteral("path"), QStringLiteral("C:\\Data\\Documents\\*")}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("wildcard")));
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // a guard, not the gate
    }

    // A UNC/network path is refused before any shell op (the shared network guard).
    void recycleRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result =
            runArchiveOp(fixture,
                         QStringLiteral("files.delete_to_recycle_bin"),
                         QJsonObject{
                             {QStringLiteral("path"),
                              QStringLiteral("\\\\attacker.example.com\\share\\file.txt")},
                         });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // An embedded NUL is refused: it would split sendPathToRecycleBin's double-null pFrom into a
    // MULTI-item delete list, deleting a second path the guards never validated.
    void recycleRejectsEmbeddedNull() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        QString evil = QStringLiteral("C:\\Data\\ok.txt");
        evil.append(QChar(QChar::Null));
        evil.append(QStringLiteral("C:\\Windows\\System32"));
        const QJsonObject result = runArchiveOp(fixture,
                                                QStringLiteral("files.delete_to_recycle_bin"),
                                                QJsonObject{{QStringLiteral("path"), evil}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("null")));
    }

    // A drive/volume root is refused -- never recycle a whole volume. The literal root reports the
    // root guard; the trailing-dot/space forms ("C:\\...", "C:\\ .") canonicalize to the same
    // volume root at the Win32 layer, so they must ALSO be refused (they must never reach the shell
    // op as the root). Validating the OS-canonical path -- not the lexical string -- is what closes
    // that escape: whether canonicalization maps them to the root (root guard) or to empty
    // (no-such-file), the security property holds -- the volume root is not recycled.
    void recycleRejectsDriveRoot() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject literal =
            runArchiveOp(fixture,
                         QStringLiteral("files.delete_to_recycle_bin"),
                         QJsonObject{{QStringLiteral("path"), QStringLiteral("C:\\")}});
        QVERIFY(!literal.value(QStringLiteral("success")).toBool());
        QVERIFY(
            literal.value(QStringLiteral("message")).toString().contains(QStringLiteral("root")));

        const QStringList root_escapes = {QStringLiteral("C:\\..."), QStringLiteral("C:\\ .")};
        for (const QString& form : root_escapes) {
            const QJsonObject result = runArchiveOp(fixture,
                                                    QStringLiteral("files.delete_to_recycle_bin"),
                                                    QJsonObject{{QStringLiteral("path"), form}});
            QVERIFY2(!result.value(QStringLiteral("success")).toBool(), qPrintable(form));
        }
    }

    // A protected SHARED ROOT (Program Files / Users / the Windows tree) is refused even though it
    // is not a bare volume root: the generic recycle op routes the CANONICAL path through the same
    // file-deletion denylist the leftover-cleanup path uses, so it cannot target a shared system
    // location. Runs Unattended so the thunk's own guard (not the gate) rejects; the directory is
    // left untouched.
    void recycleRejectsProtectedSharedRoot() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString program_files = qEnvironmentVariable("ProgramFiles",
                                                           QStringLiteral("C:\\Program Files"));
        const QJsonObject result =
            runArchiveOp(fixture,
                         QStringLiteral("files.delete_to_recycle_bin"),
                         QJsonObject{{QStringLiteral("path"), program_files}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("protected")));
        QVERIFY(QFile::exists(program_files));  // untouched
    }

    // Proof-of-scan has no bypass. A technician_override flag plus the environment variable that
    // once honoured it (SAK_LEFTOVER_TECHNICIAN_OVERRIDE, an escape hatch removed under the
    // 2026-10-24 ruling) still leave an item no scan surfaced refused -- nothing can rubber-stamp a
    // fabricated deletion list. Runs Unattended (the gate stand-in lets it run) so the thunk itself
    // returns the refusal.
    void cleanLeftoversHasNoProofOfScanBypass() {
        qputenv("SAK_LEFTOVER_TECHNICIAN_OVERRIDE", "1");
        const auto unset = qScopeGuard([] { qunsetenv("SAK_LEFTOVER_TECHNICIAN_OVERRIDE"); });
        sak::LeftoverScanProvenance::instance().clear();
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonArray items{
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("file")},
                {QStringLiteral("path"),
                 QStringLiteral("C:\\Program Files\\AcmeCorp\\App\\never-scanned.tmp")},
            },
        };
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("items"), items},
                                                {QStringLiteral("technician_override"), true},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.clean_leftovers")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(!data.value(QStringLiteral("unscanned")).toArray().isEmpty());
    }

    // W2c(4): the catastrophic flag is surfaced in the catalog so the model can see it.
    void catalogExposesCatastrophicFlag() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        QVERIFY(!actions.isEmpty());
        // Every catalog entry carries the (default-false) catastrophic field.
        for (const auto& value : actions) {
            QVERIFY(value.toObject().contains(QStringLiteral("catastrophic")));
        }
    }

    // ------------------------------------------------------------------
    // W2f: partition.apply_operation. The APPLY execution is never unit-tested (needs
    // a real disk + admin diskpart), so the pure guard resolvePartitionApplyTarget is
    // certified directly with synthetic inventories, plus descriptor flags + gating +
    // arg guards.
    // ------------------------------------------------------------------

    // W2f(4): registered destructive + CATASTROPHIC + requires_admin so the gate
    // forces a human confirm even in Unattended.
    void applyOperationListedCatastrophic() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("partition.apply_operation")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W2f(6): once past the forced confirm, a missing confirm_layout_hash fails cleanly
    // (before any inventory scan) -- the drift guard cannot be skipped.
    void applyOperationMissingConfirmHashFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.apply_operation")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"operation\":\"delete\",\"disk_number\":9}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("confirm_layout_hash")));
    }

    // W2f(7): an unsupported operation is refused before any disk work.
    void applyOperationRejectsUnsupportedType() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.apply_operation")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"operation\":\"frobnicate\",\"disk_number\":9,"
                            "\"confirm_layout_hash\":\"h\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("Unsupported")));
    }

    // W2g: a LIVE apply (dry_run false) is no longer blanket-refused -- it runs through
    // the same guard, which here rejects it (a bogus confirm_layout_hash trips the drift
    // guard before any disk is touched). The point: the guard is reached, not a blanket
    // "not yet available" refusal, and nothing is executed.
    void applyOperationLiveRunsThroughGuard() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.apply_operation")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"operation\":\"delete\",\"disk_number\":9,"
                            "\"confirm_layout_hash\":\"bogus\",\"dry_run\":false}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        const QString message = result.value(QStringLiteral("message")).toString();
        QVERIFY(!message.contains(QStringLiteral("not yet available")));
        QVERIFY(message.contains(QStringLiteral("Refusing to apply")));
    }

    // W2f(9): dry_run must be a real boolean -- a non-boolean value is rejected, never
    // coerced to false (which would silently select the live/destructive path).
    void applyOperationRejectsNonBooleanDryRun() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.apply_operation")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"operation\":\"delete\",\"disk_number\":9,"
                            "\"confirm_layout_hash\":\"h\",\"dry_run\":\"true\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("dry_run must be a boolean")));
    }

    // W2d(3): the descriptor is registered destructive + CATASTROPHIC + requires_admin
    // so the gate forces a human confirm even in Unattended.
    void flashImageListedCatastrophic() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("imaging.flash_image")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W2d(5): a UNC/network image path is refused (guarded before any disk work).
    void flashImageRejectsNetworkImagePath() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(
                QJsonObject{
                    {QStringLiteral("image_path"), QStringLiteral("\\\\host\\share\\x.img")},
                    {QStringLiteral("disk_number"), 3},
                })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.flash_image")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // A raw Windows install ISO does not boot, so the action refuses it and points at the tab that
    // does build one. Refused before the inventory, so no disk is read or named.
    void flashImageRefusesAWindowsInstallIso() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString iso = dir.filePath(QStringLiteral("win.iso"));
        QFile file(iso);
        QVERIFY(file.open(QIODevice::WriteOnly));
        const QByteArray image = sak_test::isoWithSourcesFile("INSTALL.WIM");
        QCOMPARE(file.write(image), static_cast<qint64>(image.size()));
        file.close();

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("image_path"), iso},
                                                {QStringLiteral("disk_number"), 99},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.flash_image")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        const QString message = result.value(QStringLiteral("message")).toString();
        // A build that skipped the app itself has no bundled 7-Zip beside this test, and without
        // one the action refuses for that reason instead. Neither route reaches a disk.
        const bool has_tool = QFile::exists(QCoreApplication::applicationDirPath() +
                                            QStringLiteral("/tools/chocolatey/tools/7z.exe"));
        QVERIFY2(message.contains(has_tool ? QStringLiteral("Image Flasher")
                                           : QStringLiteral("could not look inside")),
                 qPrintable(message));
    }

    // W2d(6): missing args fail cleanly (no disk enumeration, no flash).
    void flashImageMissingArgsFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("imaging.flash_image")},
            {QStringLiteral("arguments"), QStringLiteral("{\"disk_number\":3}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("image_path")));
    }

    // W2e: preview_operation with no 'operation' fails cleanly (never plans).
    void previewOperationMissingOperationFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.preview_operation")},
            {QStringLiteral("arguments"), QStringLiteral("{\"disk_number\":0}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("operation")));
    }

    // W2e: an unsupported operation name is refused with the supported list, never
    // mapped to an enum by accident.
    void previewOperationRejectsUnsupportedType() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.preview_operation")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"operation\":\"frobnicate\",\"disk_number\":0}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("Unsupported")));
    }

    // W2e: a valid operation type with no disk_number fails cleanly.
    void previewOperationMissingDiskNumberFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.preview_operation")},
            {QStringLiteral("arguments"), QStringLiteral("{\"operation\":\"delete\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("disk_number")));
    }

    // W2e: preview drives the app's real PartitionOperationPlanner + safety
    // validator over a fresh no-elevation inventory. It is read-only and ungated,
    // so it runs even in a chat/research session, and a nonexistent target disk is
    // reported as BLOCKED (can_apply=false) -- a successful preview whose answer is
    // "not allowed", never a dispatch of any mutation.
    void previewOperationBlocksNonexistentDiskUngated() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.preview_operation")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"operation\":\"delete\",\"disk_number\":99999,"
                            "\"partition_number\":1}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(!data.value(QStringLiteral("can_apply")).toBool());
        // Exactly the missing-disk blocker. A >= 1 floor also passed when the preview blocked
        // for an unrelated reason (a validator that blocks everything reads the same), which
        // would make this a test of "preview refuses" rather than of the disk lookup.
        QCOMPARE(data.value(QStringLiteral("blocker_count")).toInt(), 1);
        QCOMPARE(data.value(QStringLiteral("blockers")).toArray().at(0).toString(),
                 QStringLiteral("Target disk was not found in current inventory"));
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("BLOCKED")));
    }

    // W2e: a partition-scoped op (format) is validated on the PARTITION path even
    // when partition_number is omitted -- so it is BLOCKED (partition/disk not
    // found), never falsely reported ALLOWED via the rule-less whole-disk path.
    // Deterministic on any machine: with disk 0 present the block is
    // "partition not found"; without it, "disk not found". Either way can_apply
    // must be false -- the old arg-inference bug reported can_apply=true here.
    void previewPartitionScopedOpWithoutPartitionIsBlocked() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.preview_operation")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"operation\":\"format\",\"disk_number\":0}")},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(!data.value(QStringLiteral("can_apply")).toBool());
        QVERIFY(data.value(QStringLiteral("blocker_count")).toInt() >= 1);
    }

    // W2e: a negative size/offset is a malformed request, refused before any UB
    // floating-to-unsigned cast (never silently coerced to a huge value).
    void previewOperationRejectsNegativeByteCount() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("partition.preview_operation")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"operation\":\"create\",\"disk_number\":0,\"size_bytes\":-1}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("size_bytes")));
    }

    // W-uninstall: software.uninstall_uwp_app is listed mutating + destructive + requires_admin
    // and NOT catastrophic (a Store app is reinstallable; no disk wipe) and NOT read_only.
    void uninstallUwpListedMutatingDestructiveAdmin() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("software.uninstall_uwp_app")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
                QVERIFY(!action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W-uninstall: missing program_name fails cleanly (never enumerates or removes anything).
    void uninstallUwpMissingNameFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.uninstall_uwp_app")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("program_name")));
    }

    // W-uninstall: a name that matches no installed Store/UWP app fails cleanly after a REAL
    // enumeration (Get-AppxPackage). Deterministic: this bogus name is never installed, so the
    // resolve returns "not found" and no package is ever removed.
    void uninstallUwpNonexistentProgramFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.uninstall_uwp_app")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"program_name\":\"SAK No Such Store App ZZZ 9f3c\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("No installed")));
    }

    // W-uninstall (Win32): software.uninstall_program is listed mutating + destructive +
    // requires_admin and NOT catastrophic and NOT read_only.
    void uninstallProgramListedMutatingDestructiveAdmin() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("software.uninstall_program")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
                QVERIFY(!action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W-uninstall (Win32): missing program_name fails cleanly (never enumerates or removes).
    void uninstallProgramMissingNameFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.uninstall_program")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("program_name")));
    }

    // W-uninstall (Win32): a name matching no installed Win32 program fails cleanly after a REAL
    // registry enumeration. Deterministic: this bogus name is never installed.
    void uninstallProgramNonexistentFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.uninstall_program")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"program_name\":\"SAK No Such Win32 Program ZZZ 9f3c\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("No installed")));
    }

    // W-net-dhcp: network.set_adapter_dhcp is listed mutating + requires_admin (netsh set needs
    // elevation), NOT destructive (reversible config change, no data loss), NOT catastrophic, NOT
    // read_only. Confirms the gate WILL fire but at the low-friction (Assisted-confirm) tier.
    void setAdapterDhcpListedMutatingAdmin() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("network.set_adapter_dhcp")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W-net-dhcp: missing adapter_name fails cleanly (never touches netsh).
    void setAdapterDhcpMissingAdapterFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_dhcp")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("adapter_name")));
    }

    // W-net-dhcp: a name matching no system Ethernet adapter fails cleanly after a REAL adapter
    // enumeration -- the exact-match guard refuses it BEFORE any netsh set, so no config changes.
    // Deterministic + env-tolerant: this bogus name is never a real adapter (and on a host with no
    // dedicated adapter the list is empty), so it always fails with "No network adapter".
    void setAdapterDhcpUnknownAdapterFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_dhcp")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"adapter_name\":\"SAK No Such Adapter ZZZ 9f3c\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("No network adapter")));
    }

    // W-net-static: network.set_adapter_static_ip is listed mutating + requires_admin, NOT
    // destructive (reversible config change, no data loss), NOT catastrophic, NOT read_only --
    // same tier as set_adapter_dhcp (the gate fires at the Assisted-confirm tier).
    void setAdapterStaticIpListedMutatingAdmin() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("network.set_adapter_static_ip")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W-net-static: missing required args (here ip_address) fails cleanly, never touching netsh.
    void setAdapterStaticIpMissingArgsFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_static_ip")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"adapter_name\":\"Ethernet\",\"subnet_mask\":\"255.255.255.0\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("ip_address")));
    }

    // W-net-static: a malformed IPv4 (validated up front) is refused BEFORE any adapter enumeration
    // or netsh call, with an honest error -- the defense-in-depth address validation.
    void setAdapterStaticIpInvalidIpFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_static_ip")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"adapter_name\":\"Ethernet\",\"ip_address\":\"999.1.2.3 extra\","
                            "\"subnet_mask\":\"255.255.255.0\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("ip_address")));
    }

    // W-net-static: a name matching no system adapter fails cleanly after a REAL enumeration -- the
    // exact-match guard refuses it before any netsh set, so no config changes. Deterministic +
    // env-tolerant (this bogus name is never a real adapter; the args are otherwise valid so the op
    // reaches resolution rather than failing arg validation).
    void setAdapterStaticIpUnknownAdapterFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_static_ip")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"adapter_name\":\"SAK No Such Adapter ZZZ 9f3c\",\"ip_address\":"
                            "\"192.168.1.50\",\"subnet_mask\":\"255.255.255.0\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("No network adapter")));
    }

    // W-net-static: a malformed dns_servers entry is refused (validated BEFORE any adapter
    // enumeration or netsh call). Deterministic + env-independent -- DNS validation runs ahead of
    // resolution, so it fails regardless of what adapters the host has.
    void setAdapterStaticIpInvalidDnsFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_static_ip")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"adapter_name\":\"Ethernet\",\"ip_address\":\"192.168.1.50\","
                            "\"subnet_mask\":\"255.255.255.0\",\"dns_servers\":[\"not-an-ip\"]}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("dns_servers")));
    }

    // W-net-dns: network.set_adapter_dns is listed mutating + requires_admin, NOT destructive
    // (reversible -- set_adapter_dhcp returns DNS to automatic), NOT catastrophic, NOT read_only --
    // same tier as the other adapter-admin ops (gate fires at the Assisted-confirm tier).
    void setAdapterDnsListedMutatingAdmin() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("network.set_adapter_dns")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W-net-dns: an empty/absent dns_servers list is refused up front (a static DNS op with no
    // servers is meaningless; set_adapter_dhcp is the way to return DNS to automatic). Env-
    // independent -- validated before any adapter enumeration or netsh call.
    void setAdapterDnsMissingDnsFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_dns")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"adapter_name\":\"Ethernet\",\"dns_servers\":[]}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("dns_servers")));
    }

    // W-net-dns: a malformed dns_servers entry is refused (validated BEFORE any adapter enumeration
    // or netsh call). Deterministic + env-independent.
    void setAdapterDnsInvalidDnsFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_dns")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"adapter_name\":\"Ethernet\",\"dns_servers\":"
                            "[\"1.1.1.1\",\"not-an-ip\"]}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("dns_servers")));
    }

    // W-net-dns: a name matching no system adapter fails cleanly after a REAL enumeration -- the
    // exact-match guard refuses it before any netsh set (args otherwise valid so it reaches
    // resolution). Deterministic + env-tolerant (this bogus name is never a real adapter).
    void setAdapterDnsUnknownAdapterFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.set_adapter_dns")},
            {QStringLiteral("arguments"),
             QStringLiteral("{\"adapter_name\":\"SAK No Such Adapter ZZZ 9f3c\","
                            "\"dns_servers\":[\"1.1.1.1\"]}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("No network adapter")));
    }

private:
    static QString organizeArgs(const QString& target,
                                const QJsonObject& mapping,
                                const QString& collision = QString()) {
        QJsonObject obj{
            {QStringLiteral("target_directory"), target},
            {QStringLiteral("category_mapping"), mapping},
        };
        if (!collision.isEmpty()) {
            obj.insert(QStringLiteral("collision_strategy"), collision);
        }
        return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    }
};

}  // namespace sak

QTEST_MAIN(sak::TestAiAppActionFamilyPorted4)
#include "test_ai_app_action_family_ported_4.moc"
