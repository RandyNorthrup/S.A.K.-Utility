// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_app_action_family_ported_2.cpp
/// @brief sak_app_action, headless (part 2 of 5): the reparse-point screens of the walk ops,
/// the MBOX and PST reads and searches, recover_deleted, the WiFi script, convert_ost,
/// connect_wifi, clean_leftovers and export_mbox.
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
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>
#include <QTemporaryDir>
#include <QtTest/QtTest>
#include <QVector>

namespace sak {

using sak_test::AppActionFamilyFixture;
using sak_test::runArchiveOp;
using sak_test::writeSampleMbox;
using sak_test::writeTextFile;

class TestAiAppActionFamilyPorted2 : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Keeps the actions' own folders (AppData, Documents) out of the real user's, as the
    // panel's suite did.
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    // R1 sweep: the shared path guards now reject a path whose ANCESTOR directory is a reparse
    // point (symlink/junction), not just the leaf -- an ancestor junction to a UNC target would
    // otherwise leak the NTLM hash on the following stat. Certified through refuseUnsafePath
    // (imaging.scan_recoverable) since every file op shares pathReparseUnsafe. Deterministic on
    // Windows via an unprivileged directory junction (mklink /J).
    //
    // Scope: this proves the guard REFUSES the ancestor-junction path (the functional wiring). It
    // cannot observe the security-critical property that NO stat traversed the ancestor (that needs
    // a UNC target + network observation, infeasible headless), so a LOCAL junction is used. The
    // no-leak property rests on pathReparseUnsafe running the ancestor walk BEFORE the leaf stat
    // (ancestor-first operand order), enforced + documented in app_action_guards.h -- this test
    // certifies the observable half.
    void refuseUnsafePathRejectsAncestorJunction() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString real_target = dir.filePath(QStringLiteral("real"));
        QVERIFY(QDir().mkpath(real_target));
        {
            QFile file(real_target + QStringLiteral("/disk.img"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("x"), static_cast<qint64>(1));
        }

        AppActionFamilyFixture fixture;
        const auto run_scan = [&](const QString& image_path) {
            const QString args = QString::fromUtf8(
                QJsonDocument(QJsonObject{{QStringLiteral("image_path"), image_path}})
                    .toJson(QJsonDocument::Compact));
            return fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), QStringLiteral("imaging.scan_recoverable")},
                {QStringLiteral("arguments"), args},
            });
        };

        // Control: the real path (no reparse ancestor) is accepted -- confirms the temp tree itself
        // is clean, so a refusal below is attributable to the junction, not the environment.
        const QJsonObject control = run_scan(real_target + QStringLiteral("/disk.img"));
        QVERIFY2(control.value(QStringLiteral("success")).toBool(),
                 qPrintable(control.value(QStringLiteral("message")).toString()));

        // Create a directory junction (unprivileged) and scan an image THROUGH it.
        const QString junction = dir.filePath(QStringLiteral("jlink"));
        QProcess mklink;
        mklink.start(QStringLiteral("cmd"),
                     {
                         QStringLiteral("/c"),
                         QStringLiteral("mklink"),
                         QStringLiteral("/J"),
                         QDir::toNativeSeparators(junction),
                         QDir::toNativeSeparators(real_target),
                     });
        QVERIFY(mklink.waitForFinished(10'000));
        QCOMPARE(mklink.exitCode(), 0);
        QVERIFY(QFileInfo(junction).isJunction());

        const QJsonObject via_junction = run_scan(junction + QStringLiteral("/disk.img"));
        QVERIFY(!via_junction.value(QStringLiteral("success")).toBool());
        // The A-or-B-or-"path" disjunction was satisfied by almost any refusal (every message
        // here contains the path). Pin the reparse-screen text, so a plain missing-file or
        // UNC refusal can no longer stand in for the ancestor-junction guard.
        QCOMPARE(via_junction.value(QStringLiteral("message")).toString(),
                 QStringLiteral("scan_recoverable does not allow a symlink/junction image_path "
                                "(or one in its path): %1")
                     .arg(junction + QStringLiteral("/disk.img")));
    }

    // R2 sweep: a symlink FILE entry discovered INSIDE a scanned tree must be skipped by all three
    // walk ops (find_duplicates hashes, find_in_files opens, scan_directory sizes) via a
    // non-following check, so a planted symlink to a UNC target is never resolved (the following
    // stat/open would leak the credential hash). Deterministic: a temp tree with two byte-identical
    // real files plus a symlink to one of them. Each op must see exactly the TWO real files and
    // EXCLUDE the symlink -- proving the skip, not mere absence (the symlink content is identical,
    // so an unskipped walk would fold it into the results).
    //
    // COVERAGE NOTE: this is the ONLY test that exercises the walk-time symlink skip for
    // find_duplicates and find_in_files, and it needs a real NTFS FILE symlink (mklink, requires
    // SeCreateSymbolicLinkPrivilege / Developer Mode). It QSKIPs where unavailable, same posture as
    // the ancestor-junction cert. The unprivileged junction cert below CANNOT substitute for those
    // two engines: a junction is a DIRECTORY, so DuplicateFinderWorker drops it at
    // is_regular_file() and AdvancedSearchWorker (QDir::Files, no FollowSymlinks) never lists or
    // descends it -- neither ever reaches the file-symlink skip. So on a non-privileged host the
    // find_duplicates/ find_in_files skip is UNCOVERED (a structural Windows limitation, tracked in
    // memory/assistant-dominion-deferred.md); run the cert suite elevated or under Dev Mode for
    // full R2 coverage.
    void symlinkFileEntriesSkippedAcrossWalkOps() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QByteArray payload = "R2 NEEDLE canary identical payload for the symlink-skip cert";
        const auto write = [&](const QString& name) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(payload), static_cast<qint64>(payload.size()));
        };
        write(QStringLiteral("real.txt"));
        write(QStringLiteral("real2.txt"));

        // Create an NTFS file symlink real.txt <- link.txt (identical content via the target).
        const QString link = dir.filePath(QStringLiteral("link.txt"));
        QProcess mklink;
        mklink.start(QStringLiteral("cmd"),
                     {
                         QStringLiteral("/c"),
                         QStringLiteral("mklink"),
                         QDir::toNativeSeparators(link),
                         QDir::toNativeSeparators(dir.filePath(QStringLiteral("real.txt"))),
                     });
        if (!mklink.waitForFinished(10'000) || mklink.exitCode() != 0 ||
            !QFileInfo(link).isSymLink()) {
            QSKIP("could not create an NTFS file symlink on this host (needs privilege/Dev Mode)");
        }

        AppActionFamilyFixture fixture;
        verifySymlinkExcludedFromWalkOps(fixture, dir.path());
    }

    // R2, unprivileged half: a DIRECTORY JUNCTION entry inside a scanned tree is skipped by the
    // file_scanner walk (scan_directory). Runs where the file-symlink cert above must QSKIP: mklink
    // /J needs no privilege. The junction is caught by isReparsePointEntry's GetFileAttributesW
    // reparse-attribute read, NOT by directory_entry::is_symlink() -- which on MSVC returns FALSE
    // for a junction (it maps to file_type::junction, not file_type::symlink). That gap is exactly
    // why the skip matters here: with is_symlink()==false, canDescendInto does not block the
    // junction, so WITHOUT the skip the walk would DESCEND it -- counting it as a directory AND
    // reaching target/inside.txt (directories_found==2, files_found==2). The skip drops it before
    // both emission and descent, so directories_found==1 (only real 'keep') and files_found==1
    // (only keep/a.txt) is the observable proof.
    void scanDirectorySkipsReparseDirEntry() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QTemporaryDir target;  // junction target OUTSIDE root, so its file never double-counts
        QVERIFY(target.isValid());
        writeTextFile(dir.filePath(QStringLiteral("keep/a.txt")), QByteArrayLiteral("hello"));
        writeTextFile(target.filePath(QStringLiteral("inside.txt")),
                      QByteArrayLiteral("only reachable if the junction were descended"));

        const QString junction = dir.filePath(QStringLiteral("jlink"));
        QProcess mklink;
        mklink.start(QStringLiteral("cmd"),
                     {
                         QStringLiteral("/c"),
                         QStringLiteral("mklink"),
                         QStringLiteral("/J"),
                         QDir::toNativeSeparators(junction),
                         QDir::toNativeSeparators(target.path()),
                     });
        QVERIFY(mklink.waitForFinished(10'000));
        QCOMPARE(mklink.exitCode(), 0);
        QVERIFY(QFileInfo(junction).isJunction());

        AppActionFamilyFixture fixture;
        const QJsonObject result =
            runArchiveOp(fixture,
                         QStringLiteral("files.scan_directory"),
                         QJsonObject{{QStringLiteral("root_path"), dir.path()}});
        QVERIFY2(result.value(QStringLiteral("success")).toBool(),
                 qPrintable(result.value(QStringLiteral("message")).toString()));
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("directories_found")).toInt(), 1);
        QCOMPARE(data.value(QStringLiteral("files_found")).toInt(), 1);
        for (const auto& value : data.value(QStringLiteral("entries")).toArray()) {
            QVERIFY(!value.toObject()
                         .value(QStringLiteral("path"))
                         .toString()
                         .contains(QStringLiteral("jlink")));
        }
    }

    // W1c: email.read_mbox drives the real MboxParser (synchronous read API) end to
    // end and deterministically -- a temp mailbox with two messages yields exactly
    // those two, with parsed headers.
    void readMboxListsMessages() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("sample.mbox"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            const QByteArray mbox =
                "From alice@example.com Mon Jan  1 00:00:00 2024\n"
                "From: alice@example.com\n"
                "To: bob@example.com\n"
                "Subject: First message\n"
                "Date: Mon, 1 Jan 2024 00:00:00 +0000\n"
                "\n"
                "Body one.\n"
                "\n"
                "From carol@example.com Mon Jan  1 00:01:00 2024\n"
                "From: carol@example.com\n"
                "Subject: Second message\n"
                "\n"
                "Body two.\n";
            QCOMPARE(file.write(mbox), static_cast<qint64>(mbox.size()));
        }

        AppActionFamilyFixture fixture;
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("path"), path}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.read_mbox")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("message_count")).toInt(), 2);
        const QJsonArray messages = data.value(QStringLiteral("messages")).toArray();
        QCOMPARE(messages.size(), 2);
        // Both messages, header by header. Checking only message 0's subject+from cannot see
        // headers bleeding ACROSS the From_-line boundary -- carol's To: is absent, and
        // alice's must not be attributed to her.
        const QJsonObject m0 = messages.at(0).toObject();
        QCOMPARE(m0.value(QStringLiteral("index")).toInt(), 0);
        QCOMPARE(m0.value(QStringLiteral("subject")).toString(), QStringLiteral("First message"));
        QCOMPARE(m0.value(QStringLiteral("from")).toString(), QStringLiteral("alice@example.com"));
        QCOMPARE(m0.value(QStringLiteral("to")).toString(), QStringLiteral("bob@example.com"));
        QCOMPARE(m0.value(QStringLiteral("cc")).toString(), QString());
        QCOMPARE(m0.value(QStringLiteral("has_attachments")).toBool(), false);
        const QJsonObject m1 = messages.at(1).toObject();
        QCOMPARE(m1.value(QStringLiteral("index")).toInt(), 1);
        QCOMPARE(m1.value(QStringLiteral("subject")).toString(), QStringLiteral("Second message"));
        QCOMPARE(m1.value(QStringLiteral("from")).toString(), QStringLiteral("carol@example.com"));
        QCOMPARE(m1.value(QStringLiteral("to")).toString(), QString());
        QCOMPARE(data.value(QStringLiteral("returned")).toInt(), 2);
    }

    // W1c: read_mbox on a non-MBOX file fails cleanly (never crashes).
    void readMboxRejectsNonMbox() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("notes.txt"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("just some text, not a mailbox\n"), static_cast<qint64>(30));
        }
        AppActionFamilyFixture fixture;
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("path"), path}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.read_mbox")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // The parser's open() rejected it -- not the path screens, the missing-arg guard, or a
        // successful open that then failed to read messages.
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("Not a valid MBOX file: %1").arg(path));
    }

    // email.read_pst: a missing file fails cleanly (guarantees PstParser's exists precondition).
    void readPstMissingFileFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = runReadPst(
            fixture, QJsonObject{{QStringLiteral("path"), QStringLiteral("C:/nope/no_such.pst")}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // The isFile() precondition, not the size cap or a path screen further down.
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("No such PST/OST file: C:/nope/no_such.pst"));
    }

    // email.read_pst: refuse a UNC/network path -- reading it would pull over SMB and could leak
    // credentials (same guard as read_mbox / find_in_files).
    void readPstRefusesUncPath() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = runReadPst(
            fixture,
            QJsonObject{{QStringLiteral("path"), QStringLiteral("\\\\server\\share\\mail.pst")}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("network"), Qt::CaseInsensitive));
    }

    // email.read_pst: a readable NON-PST file makes PstParser::open leave isOpen()==false, which
    // the op maps to an HONEST failure -- never a fake "0 folders" empty-success (fail-closed).
    void readPstNonPstFileReportsFailure() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("not_a.pst"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(8192, 'Z')), static_cast<qint64>(8192));
        }
        AppActionFamilyFixture fixture;
        const QJsonObject result = runReadPst(fixture, QJsonObject{{QStringLiteral("path"), path}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("PST"), Qt::CaseInsensitive));
    }

    // email.read_pst: read-only -> UNGATED in a Chat & Research session (never policy-blocked),
    // whether or not the parse succeeds.
    void readPstRunsUngatedInChatSession() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("x.pst"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(8192, 'Z')), static_cast<qint64>(8192));
        }
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = runReadPst(fixture, QJsonObject{{QStringLiteral("path"), path}});
        // Every sak_app_action "run" path answers with a success field, so this pins that the
        // op ACTUALLY RAN. Without it the whole test was the absence of a key, which a silently
        // empty result would satisfy just as well.
        QVERIFY(result.contains(QStringLiteral("success")));
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // email.recover_deleted: a missing file fails cleanly (shares read_pst's validatePstReadPath).
    void recoverDeletedMissingFileFails() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = runRecoverDeleted(
            fixture, QJsonObject{{QStringLiteral("path"), QStringLiteral("C:/nope/no_such.pst")}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // Identical text to read_pst's: that sameness is the point -- it proves recover_deleted
        // routes through the SHARED validatePstReadPath rather than its own weaker check.
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("No such PST/OST file: C:/nope/no_such.pst"));
    }

    // email.recover_deleted: refuse a UNC/network path (reading it would pull over SMB and could
    // leak an NTLM handshake) -- the shared PST path guard.
    void recoverDeletedRefusesUncPath() {
        AppActionFamilyFixture fixture;
        const QJsonObject result = runRecoverDeleted(
            fixture,
            QJsonObject{{QStringLiteral("path"), QStringLiteral("\\\\server\\share\\mail.pst")}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("network"), Qt::CaseInsensitive));
    }

    // email.recover_deleted: a readable NON-PST file leaves PstParser::open isOpen()==false, which
    // the op maps to an HONEST failure -- never a fake "0 recoverable" empty-success (fail-closed).
    void recoverDeletedNonPstFileReportsFailure() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("not_a.pst"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(8192, 'Z')), static_cast<qint64>(8192));
        }
        AppActionFamilyFixture fixture;
        const QJsonObject result = runRecoverDeleted(fixture,
                                                     QJsonObject{{QStringLiteral("path"), path}});
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("PST"), Qt::CaseInsensitive));
    }

    // email.recover_deleted: read-only -> UNGATED in a Chat & Research session (never
    // policy-blocked), whether or not the parse succeeds -- it only READS message metadata.
    void recoverDeletedRunsUngatedInChatSession() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("x.pst"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(8192, 'Z')), static_cast<qint64>(8192));
        }
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);  // Chat & Research (no execution)
        const QJsonObject result = runRecoverDeleted(fixture,
                                                     QJsonObject{{QStringLiteral("path"), path}});
        QVERIFY(result.contains(QStringLiteral("success")));         // answered, not silently empty
        QVERIFY(!result.contains(QStringLiteral("failure_class")));  // never gated
    }

    // ------------------------------------------------------------------
    // W2a: email.export_mbox -- the first MUTATING app action. The critical new
    // proofs are (1) it is listed as mutating (so the gate WILL fire), (2) a
    // chat/research session refuses it, (3) when gated + approved it actually runs
    // the real export and writes files, and (4)/(5) its guards fail closed.
    // ------------------------------------------------------------------

    // email.search_mbox drives the app's OWN EmailSearchWorker over an open MboxParser end to end +
    // deterministically: the sample MBOX has a subject "Second message", so a search for "Second"
    // yields exactly one hit with that subject + a context snippet. Read-only; returns a snippet,
    // never the full body.
    void searchMboxFindsSubjectMatch() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("box.mbox"));
        writeSampleMbox(path);

        AppActionFamilyFixture fixture;
        // Chat & Research (read-only runs ungated)
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("query"), QStringLiteral("Second")},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.search_mbox")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("total_hits")).toInt(), 1);
        const QJsonArray hits = data.value(QStringLiteral("hits")).toArray();
        QCOMPARE(hits.size(), 1);
        const QJsonObject hit = hits.at(0).toObject();
        QCOMPARE(hit.value(QStringLiteral("subject")).toString(), QStringLiteral("Second message"));
        QCOMPARE(hit.value(QStringLiteral("sender")).toString(),
                 QStringLiteral("carol@example.com"));
        // match_field names WHICH field matched: "Second" appears only in the subject, so a
        // body/sender match here would mean the search scanned more than it reported.
        QCOMPARE(hit.value(QStringLiteral("match_field")).toString(), QStringLiteral("subject"));
        // The snippet is the whole (short) subject, un-elided: contains() could not tell a
        // correct window from one that leaked adjacent text.
        QCOMPARE(hit.value(QStringLiteral("context")).toString(), QStringLiteral("Second message"));
        QCOMPARE(hit.value(QStringLiteral("folder")).toString(), QStringLiteral("MBOX"));
        QVERIFY(!hit.contains(QStringLiteral("body")));  // snippet only, never the full body
    }

    // A completed search with no matches is an honest SUCCESS with zero hits (only a read FAILURE
    // is an error) -- never a misleading failure.
    void searchMboxNoMatchIsHonestZero() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("box.mbox"));
        writeSampleMbox(path);
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"), path},
                              {QStringLiteral("query"), QStringLiteral("zzznomatchzzz")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.search_mbox")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("total_hits")).toInt(), 0);
        QVERIFY(data.value(QStringLiteral("hits")).toArray().isEmpty());
    }

    // A missing query fails cleanly (never searches).
    void searchMboxMissingQueryFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("box.mbox"));
        writeSampleMbox(path);
        AppActionFamilyFixture fixture;
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("path"), path}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.search_mbox")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("query")));
    }

    // A UNC/network path is refused before opening (the shared refuseUnsafePath guard).
    void searchMboxRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"),
                               QStringLiteral("\\\\attacker.example.com\\share\\in.mbox")},
                              {QStringLiteral("query"), QStringLiteral("hi")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.search_mbox")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // email.search_pst guards + honesty (shape-certed, like read_pst: no hand-buildable PST
    // fixture; the real search logic is covered by the MBOX match cert -- same EmailSearchWorker +
    // serializer
    // + emit contract). A missing query fails cleanly on an otherwise-valid file path.
    void searchPstMissingQueryFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("box.pst"));
        writeTextFile(path, QByteArrayLiteral("not a real pst"));
        AppActionFamilyFixture fixture;
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("path"), path}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.search_pst")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("query")));
    }

    // A UNC/network path is refused before opening (shared refuseUnsafePath via
    // validatePstReadPath).
    void searchPstRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("path"),
                               QStringLiteral("\\\\attacker.example.com\\share\\in.pst")},
                              {QStringLiteral("query"), QStringLiteral("hi")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.search_pst")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // An invalid/garbage PST fails honestly at open -- never a misleading empty-hit success.
    void searchPstBogusFileFails() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("box.pst"));
        writeTextFile(path, QByteArrayLiteral("this is not a valid PST file body"));
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("query"), QStringLiteral("hello")},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.search_pst")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message")).toString().contains(QStringLiteral("PST")));
    }

    // network.generate_wifi_setup_script: READ-ONLY (runs ungated in a chat session) -- builds a
    // WLAN .cmd via the shared sak::buildWifiSetupScriptWindows. Real output: the script adds a
    // profile + connects, and (for WPA) embeds the password. Nothing is executed or written.
    void generateWifiScriptBuildsWpaScript() {
        AppActionFamilyFixture fixture;
        // Chat & Research (read-only runs ungated)
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("ssid"), QStringLiteral("MyNet")},
                              {QStringLiteral("password"), QStringLiteral("secret123")},
                              {QStringLiteral("security"), QStringLiteral("wpa2")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.generate_wifi_setup_script")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        const QString script = data.value(QStringLiteral("script")).toString();
        // netsh is invoked by its absolute System32 path (anti-hijack). The old fragment
        // started INSIDE the quoted path, so a relative or hijackable prefix ("evil\\netsh.exe")
        // satisfied it just as well; pin the whole invocation line including the %SystemRoot%
        // anchor and the trailing CRLF.
        QVERIFY(
            script.contains(QStringLiteral("\"%SystemRoot%\\System32\\netsh.exe\" wlan add profile "
                                           "filename=\"%PROFILE_XML%\" user=all\r\n")));
        QVERIFY(script.contains(QStringLiteral(
            "\"%SystemRoot%\\System32\\netsh.exe\" wlan connect name=\"MyNet\"\r\n")));
        QVERIFY(data.value(QStringLiteral("embeds_password")).toBool());
    }

    // An OPEN network with a password: the profile omits keyMaterial, so embeds_password must be
    // false and the note must not claim a password is in the script (honest disclosure).
    void generateWifiScriptOpenNetworkReportsNoEmbeddedPassword() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("ssid"), QStringLiteral("CafeGuest")},
                              {QStringLiteral("password"), QStringLiteral("ignored")},
                              {QStringLiteral("security"), QStringLiteral("open")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.generate_wifi_setup_script")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(!data.value(QStringLiteral("embeds_password")).toBool());
        // The exact no-password note: an absence check also passes on an EMPTY note, which
        // discloses nothing at all rather than disclosing honestly.
        QCOMPARE(data.value(QStringLiteral("note")).toString(),
                 QStringLiteral("Save as a .cmd and run as Administrator. It adds the WLAN "
                                "profile then connects."));
        // The security mode is echoed back verbatim -- it is what selected the no-keyMaterial
        // branch above.
        QCOMPARE(data.value(QStringLiteral("security")).toString(), QStringLiteral("open"));
    }

    // An SSID with a double quote cannot be safely embedded -> refused (no script).
    void generateWifiScriptRefusesUnsafeSsid() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("ssid"), QStringLiteral("Net\"work")},
                              {QStringLiteral("password"), QStringLiteral("pw")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.generate_wifi_setup_script")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("cannot be safely scripted")));
    }

    // A missing SSID fails cleanly.
    void generateWifiScriptRequiresSsid() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::ChatAndResearch);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.generate_wifi_setup_script")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("ssid")));
    }

    // ------------------------------------------------------------------
    // email.convert_ost -- MUTATING (not destructive): converts an OST/PST store to a directory of
    // files via the app's OWN OstConversionWorker. Shape + guard certed (no hand-buildable OST
    // fixture, like export_pst): the real writer paths mirror the already-shipped export writers.
    // Proofs: listed mutating, chat refuses it, direct IMAP upload refused, guards fail closed.
    // ------------------------------------------------------------------

    void convertOstListedAsMutating() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("email.convert_ost")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // The action takes no format at all: it produces an MBOX mailbox. The schema used to
    // carry a format enum, and every value in it that was not a working writer invited a
    // call the op could only refuse -- the model has nothing but the schema to go on.
    void convertOstSchemaHasNoFormatParameter() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());

        QJsonObject params;
        bool found = false;
        for (const auto& value : result.value(QStringLiteral("actions")).toArray()) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() !=
                QLatin1String("email.convert_ost")) {
                continue;
            }
            found = true;
            params = action.value(QStringLiteral("params")).toObject();
        }
        QVERIFY(found);
        QVERIFY(!params.isEmpty());

        const QJsonObject properties = params.value(QStringLiteral("properties")).toObject();
        QVERIFY(!properties.contains(QStringLiteral("format")));
        // The parameters that DO exist are still advertised, so dropping format did not
        // quietly empty the schema.
        QVERIFY(properties.contains(QStringLiteral("path")));
        QVERIFY(properties.contains(QStringLiteral("output_directory")));

        QStringList required;
        for (const auto& value : params.value(QStringLiteral("required")).toArray()) {
            required.append(value.toString());
        }
        required.sort();
        QCOMPARE(required,
                 (QStringList{QStringLiteral("output_directory"), QStringLiteral("path")}));
    }

    // A format argument is REFUSED, not ignored. The parameter used to exist and accepted
    // eml/html/pdf among others, so a model working from an older description would ask for
    // PDF, silently receive an MBOX mailbox, and be told the conversion succeeded. Every
    // value is refused the same way -- the ones that were removed outright (pst, dbx,
    // imap_upload), the one still gated elsewhere (msg), and the ones the Email Inspector
    // handles now (eml, html, pdf) -- because the converter has exactly one output.
    void convertOstRefusesAnyFormatArgument() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("in.pst"));
        writeTextFile(path, QByteArrayLiteral("not a pst"));
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        for (const QString& fmt : {
                 QStringLiteral("pst"),
                 QStringLiteral("dbx"),
                 QStringLiteral("imap_upload"),
                 QStringLiteral("msg"),
                 QStringLiteral("eml"),
                 QStringLiteral("pdf"),
                 QStringLiteral("mbox"),
             }) {
            const QString out_sub = QStringLiteral("out_") + fmt;
            const QString args = QString::fromUtf8(
                QJsonDocument(QJsonObject{
                                  {QStringLiteral("path"), path},
                                  {QStringLiteral("output_directory"), dir.filePath(out_sub)},
                                  {QStringLiteral("format"), fmt},
                              })
                    .toJson(QJsonDocument::Compact));
            const QJsonObject result = fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), QStringLiteral("email.convert_ost")},
                {QStringLiteral("arguments"), args},
            });
            QVERIFY2(!result.value(QStringLiteral("success")).toBool(),
                     qPrintable(QStringLiteral("format=%1 must be refused, not ignored").arg(fmt)));
            // The refusal says what this action DOES produce and where per-message output
            // lives, so the caller can fix the call rather than guess.
            const QString message = result.value(QStringLiteral("message")).toString();
            QVERIFY(message.contains(QStringLiteral("MBOX")));
            QVERIFY(message.contains(QStringLiteral("email.export_pst")));
            // Refused before opening: nothing was ever created in the output path.
            QVERIFY(!QDir(dir.filePath(out_sub)).exists());
        }
    }

    // A UNC/network source is refused before opening.
    void convertOstRejectsNetworkPath() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(
                QJsonObject{
                    {QStringLiteral("path"),
                     QStringLiteral("\\\\attacker.example.com\\share\\in.pst")},
                    {QStringLiteral("output_directory"), dir.filePath(QStringLiteral("out"))},
                    {QStringLiteral("format"), QStringLiteral("eml")},
                })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.convert_ost")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("network")));
    }

    // A non-empty output_directory is refused so nothing pre-existing can be overwritten.
    void convertOstRefusesNonEmptyOutputDir() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("in.pst"));
        writeTextFile(path, QByteArrayLiteral("not a pst"));
        const QString out_dir = dir.filePath(QStringLiteral("dest"));
        QVERIFY(QDir().mkpath(out_dir));
        writeTextFile(out_dir + QStringLiteral("/keepme.txt"), QByteArrayLiteral("precious"));
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("output_directory"), out_dir},
                                                {QStringLiteral("format"), QStringLiteral("eml")},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.convert_ost")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("directory")));
        // The pre-existing file is untouched.
        QFile check(out_dir + QStringLiteral("/keepme.txt"));
        QVERIFY(check.open(QIODevice::ReadOnly));
        QCOMPARE(check.readAll(), QByteArray("precious"));
    }

    // A regular file that is not a valid OST/PST fails honestly at open (never a false success).
    void convertOstGarbageFileFailsHonestly() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("in.pst"));
        writeTextFile(path, QByteArrayLiteral("definitely not a pst store"));
        const QString out_dir = dir.filePath(QStringLiteral("out"));
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("output_directory"), out_dir},
                                                {QStringLiteral("format"), QStringLiteral("eml")},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.convert_ost")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("items_converted")).toInt(), 0);
    }

    // ------------------------------------------------------------------
    // network.connect_wifi -- MUTATING + requires_admin: installs a WLAN profile + connects via
    // netsh. Certs are validation-only (listed flags, chat refusal, and input refusals that return
    // BEFORE any netsh/temp-file), so the suite never actually changes the machine's WiFi state.
    // ------------------------------------------------------------------

    void connectWifiListedAsMutatingAdmin() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("network.connect_wifi")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // A missing SSID fails cleanly, before any netsh/temp-file.
    void connectWifiRequiresSsid() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.connect_wifi")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("ssid")));
    }

    // An SSID with a double quote is refused (fail-closed) before any netsh runs.
    void connectWifiRefusesUnsafeSsid() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{
                              {QStringLiteral("ssid"), QStringLiteral("Net\"work")},
                              {QStringLiteral("password"), QStringLiteral("pw")},
                          })
                .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("network.connect_wifi")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        // The pre-netsh input screen, named exactly: every other failure of this op (missing
        // ssid, over-length, enterprise security, netsh itself failing) also reports
        // profile_added=false, so the flag alone proved nothing about WHERE it stopped.
        QCOMPARE(result.value(QStringLiteral("message")).toString(),
                 QStringLiteral("Could not connect to 'Net\"work': SSID is empty or contains a "
                                "double quote / control character"));
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QVERIFY(!data.value(QStringLiteral("profile_added")).toBool());
        // Nothing was issued either -- the refusal happened before any netsh invocation.
        QCOMPARE(data.value(QStringLiteral("connect_issued")).toBool(), false);
    }

    // software.clean_leftovers -- MUTATING + destructive + CATASTROPHIC + requires_admin: deletes
    // files/folders/registry/services/tasks/firewall rules via CleanupWorker. Every cert here feeds
    // a DENYLISTED item, so the fail-closed guard refuses the whole batch BEFORE CleanupWorker is
    // built -- the suite never deletes a real system object.
    // ------------------------------------------------------------------

    void cleanLeftoversListedCatastrophic() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("software.clean_leftovers")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(action.value(QStringLiteral("catastrophic")).toBool());
                QVERIFY(action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // A missing/empty items array fails cleanly, before any deletion.
    void cleanLeftoversRequiresItems() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.clean_leftovers")},
            {QStringLiteral("arguments"), QStringLiteral("{}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(
            result.value(QStringLiteral("message")).toString().contains(QStringLiteral("items")));
    }

    void cleanLeftoversRefusesOsCriticalTargets() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QVector<QJsonObject> denied = {
            // OS-critical registry subtree.
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("registry_key")},
                {QStringLiteral("path"),
                 QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services\\RpcSs")},
            },
            // Critical Windows service.
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("service")},
                {QStringLiteral("path"), QStringLiteral("RpcSs")},
            },
            // Firewall wildcard that deletes ALL rules.
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("firewall_rule")},
                {QStringLiteral("path"), QStringLiteral("all")},
            },
            // Windows system directory.
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("folder")},
                {QStringLiteral("path"), QStringLiteral("C:\\Windows\\System32")},
            },
            // The \Microsoft\Windows OS task tree.
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("scheduled_task")},
                {QStringLiteral("path"), QStringLiteral("\\Microsoft\\Windows\\Foo")},
            },
        };

        // Each item must be refused by ITS OWN guard, naming the item index and the offending
        // target. A non-empty list also passed when a single blunt guard (or the proof-of-scan
        // check, which refuses every unscanned path) swallowed all five.
        const QStringList expected = {
            QStringLiteral("item 0 (HKLM\\SYSTEM\\CurrentControlSet\\Services\\RpcSs): refusing "
                           "to delete a protected system registry subtree (system)"),
            QStringLiteral("item 0 (RpcSs): refusing to delete a critical Windows service (RpcSs)"),
            QStringLiteral("item 0 (all): refusing firewall wildcard name=all (deletes ALL "
                           "rules); name a specific rule"),
            QStringLiteral("item 0 (C:\\Windows\\System32): refusing a path inside the Windows "
                           "system directory"),
            QStringLiteral("item 0 (\\Microsoft\\Windows\\Foo): refusing to delete a "
                           "Windows/Microsoft scheduled task"),
        };
        QCOMPARE(denied.size(), expected.size());
        for (qsizetype index = 0; index < denied.size(); ++index) {
            const QJsonObject result = runCleanRefusedItem(fixture, denied.at(index));
            QVERIFY(!result.value(QStringLiteral("success")).toBool());
            const QJsonObject data = result.value(QStringLiteral("data")).toObject();
            const QJsonArray refused = data.value(QStringLiteral("refused")).toArray();
            QCOMPARE(refused.size(), 1);
            QCOMPARE(refused.at(0).toString(), expected.at(index));
        }
    }

    // All-or-nothing: a batch mixing a VALID vendor item with one denylisted item is refused whole,
    // so the valid item is never deleted (a poisoned batch cannot smuggle a real deletion through).
    void cleanLeftoversAllOrNothingBatch() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonArray items{
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("registry_key")},
                {QStringLiteral("path"), QStringLiteral("HKLM\\SOFTWARE\\AcmeCorp\\App")},
            },
            QJsonObject{
                {QStringLiteral("type"), QStringLiteral("service")},
                {QStringLiteral("path"), QStringLiteral("Dnscache")},
            },
        };
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("items"), items}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.clean_leftovers")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        // Exactly ONE refusal, naming index 1 -- the denylisted service. That index is what
        // proves the VALID item at index 0 was not itself refused (which would make the
        // all-or-nothing claim vacuous: nothing would have been deletable anyway).
        const QJsonArray refused = data.value(QStringLiteral("refused")).toArray();
        QCOMPARE(refused.size(), 1);
        QCOMPARE(refused.at(0).toString(),
                 QStringLiteral("item 1 (Dnscache): refusing to delete a critical Windows "
                                "service (Dnscache)"));
    }

    // A catastrophic batch too large to review item-by-item is REFUSED outright rather than
    // confirmed behind a truncated JSON preview a human cannot vet (>100 items). The confirm never
    // shows and the worker never runs.
    void cleanLeftoversRefusesOversizeBatchForReview() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        QJsonArray items;
        for (int i = 0; i < 150; ++i) {
            items.append(QJsonObject{
                {QStringLiteral("type"), QStringLiteral("file")},
                {QStringLiteral("path"),
                 QStringLiteral("C:\\Program Files\\AcmeCorp\\App\\stale%1.tmp").arg(i)},
            });
        }
        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{{QStringLiteral("items"), items}})
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.clean_leftovers")},
            {QStringLiteral("arguments"), args},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QCOMPARE(result.value(QStringLiteral("failure_class")).toString(),
                 QStringLiteral("batch_too_large_to_review"));
        // Refused BEFORE the human confirm -- the gate was never asked.
        QVERIFY(fixture.gateAsks().isEmpty());
    }

    // W2a(1): the action is registered mutating, NOT read_only -- so appActionRunGate
    // enforces the human-gate/restore path rather than skipping it.
    void exportMboxListedAsMutating() {
        AppActionFamilyFixture fixture;
        const QJsonObject result =
            fixture.run(QJsonObject{{QStringLiteral("operation"), QStringLiteral("list")}});
        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonArray actions = result.value(QStringLiteral("actions")).toArray();
        bool found = false;
        for (const auto& value : actions) {
            const QJsonObject action = value.toObject();
            if (action.value(QStringLiteral("id")).toString() ==
                QLatin1String("email.export_mbox")) {
                found = true;
                QVERIFY(action.value(QStringLiteral("mutating")).toBool());
                QVERIFY(!action.value(QStringLiteral("read_only")).toBool());
                QVERIFY(!action.value(QStringLiteral("destructive")).toBool());
                QVERIFY(!action.value(QStringLiteral("requires_admin")).toBool());
            }
        }
        QVERIFY(found);
    }

    // W2a(3): in Unattended, the gate offers a restore point (the stand-in proceeds) and
    // the REAL export runs end to end -- two .eml files land on disk. Proves the gate
    // was actually traversed (its question recorded), not bypassed.
    void exportMboxRunsWhenGatedInUnattended() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("in.mbox"));
        writeSampleMbox(path);
        const QString out_dir = dir.filePath(QStringLiteral("exported"));

        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QString args =
            QString::fromUtf8(QJsonDocument(QJsonObject{
                                                {QStringLiteral("path"), path},
                                                {QStringLiteral("output_path"), out_dir},
                                                {QStringLiteral("format"), QStringLiteral("eml")},
                                            })
                                  .toJson(QJsonDocument::Compact));
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.export_mbox")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(result.value(QStringLiteral("success")).toBool());
        const QJsonObject data = result.value(QStringLiteral("data")).toObject();
        QCOMPARE(data.value(QStringLiteral("items_exported")).toInt(), 2);
        // The gate was traversed exactly once, not skipped and not re-offered (modal-storm).
        QCOMPARE(fixture.promptingAsks(), 1);
        // Two message files actually written to disk.
        const QStringList eml = QDir(out_dir).entryList(QStringList{QStringLiteral("*.eml")},
                                                        QDir::Files);
        QCOMPARE(eml.size(), 2);
    }

    // W2a(4): both source and destination reject UNC/network/device paths, so prompt
    // injection cannot steer the export into an SMB handshake or a write to a share.
    void exportMboxRejectsNetworkPath() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);

        const QString unc = QStringLiteral("\\\\attacker.example.com\\share\\x.mbox");
        const QString unc_out = QStringLiteral("//attacker.example.com/share/out");
        struct Case {
            QString path;
            QString output_path;
        };
        const QVector<Case> cases = {
            {unc, QStringLiteral("C:/tmp/out")},
            {QStringLiteral("C:/tmp/in.mbox"), unc_out},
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
                {QStringLiteral("action_id"), QStringLiteral("email.export_mbox")},
                {QStringLiteral("arguments"), args},
            });
            QVERIFY(!result.value(QStringLiteral("success")).toBool());
            QVERIFY(result.value(QStringLiteral("message"))
                        .toString()
                        .contains(QStringLiteral("network")));
        }
    }

    // W2a(5): missing required args fail cleanly (never opens a parser or writes).
    void exportMboxMissingArgsFails() {
        AppActionFamilyFixture fixture;
        fixture.setAccessMode(ai::AiAccessMode::UnattendedFullAccess);
        const QJsonObject result = fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.export_mbox")},
            {QStringLiteral("arguments"), QStringLiteral("{\"path\":\"x.mbox\"}")},
        });
        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("output_path")));
    }

    // W2a(6): the export refuses a NON-EMPTY output directory, so it can never
    // overwrite a pre-existing file (the html/pdf writers do not exists-check). This
    // is what keeps the op honestly non-destructive. Proves the existing file is
    // left byte-for-byte intact and nothing was written.
    void exportMboxRefusesNonEmptyOutputDir() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("in.mbox"));
        writeSampleMbox(path);
        const QString out_dir = dir.filePath(QStringLiteral("dest"));
        QVERIFY(QDir().mkpath(out_dir));
        const QString existing = out_dir + QStringLiteral("/keepme.txt");
        {
            QFile file(existing);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("precious\n"), static_cast<qint64>(9));
        }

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
            {QStringLiteral("action_id"), QStringLiteral("email.export_mbox")},
            {QStringLiteral("arguments"), args},
        });

        QVERIFY(!result.value(QStringLiteral("success")).toBool());
        QVERIFY(result.value(QStringLiteral("message"))
                    .toString()
                    .contains(QStringLiteral("directory")));
        // Pre-existing file untouched, and no message files were written.
        QFile check(existing);
        QVERIFY(check.open(QIODevice::ReadOnly));
        QCOMPARE(check.readAll(), QByteArray("precious\n"));
        const QStringList produced = QDir(out_dir).entryList(
            QStringList{QStringLiteral("*.eml"), QStringLiteral("*.html"), QStringLiteral("*.pdf")},
            QDir::Files);
        QCOMPARE(produced.size(), 0);
    }

private:
    // Assert the three walk ops all EXCLUDE the planted symlink from a tree of two byte-identical
    // real files: find_duplicates sees ONE group of TWO (not three), find_in_files sees TWO NEEDLE
    // matches (not three), scan_directory counts TWO files and never lists link.txt. Extracted from
    // the slot to keep each function within the complexity budget.
    static void verifySymlinkExcludedFromWalkOps(AppActionFamilyFixture& fixture,
                                                 const QString& dir_path) {
        const auto run = [&](const QString& action_id, const QJsonObject& arguments) {
            const QString args =
                QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
            return fixture.run(QJsonObject{
                {QStringLiteral("operation"), QStringLiteral("run")},
                {QStringLiteral("action_id"), action_id},
                {QStringLiteral("arguments"), args},
            });
        };

        const QJsonObject dup =
            run(QStringLiteral("organizer.find_duplicates"),
                QJsonObject{{QStringLiteral("directories"), QJsonArray{dir_path}}});
        QVERIFY2(dup.value(QStringLiteral("success")).toBool(),
                 qPrintable(dup.value(QStringLiteral("message")).toString()));
        const QJsonObject dup_data = dup.value(QStringLiteral("data")).toObject();
        QCOMPARE(dup_data.value(QStringLiteral("total_groups")).toInt(), 1);
        QCOMPARE(dup_data.value(QStringLiteral("groups"))
                     .toArray()
                     .at(0)
                     .toObject()
                     .value(QStringLiteral("file_count"))
                     .toInt(),
                 2);

        const QJsonObject search = run(QStringLiteral("search.find_in_files"),
                                       QJsonObject{
                                           {QStringLiteral("root_path"), dir_path},
                                           {QStringLiteral("pattern"), QStringLiteral("NEEDLE")},
                                       });
        QVERIFY2(search.value(QStringLiteral("success")).toBool(),
                 qPrintable(search.value(QStringLiteral("message")).toString()));
        QCOMPARE(search.value(QStringLiteral("data"))
                     .toObject()
                     .value(QStringLiteral("total_matches"))
                     .toInt(),
                 2);

        const QJsonObject scan = run(QStringLiteral("files.scan_directory"),
                                     QJsonObject{{QStringLiteral("root_path"), dir_path}});
        QVERIFY2(scan.value(QStringLiteral("success")).toBool(),
                 qPrintable(scan.value(QStringLiteral("message")).toString()));
        const QJsonObject scan_data = scan.value(QStringLiteral("data")).toObject();
        QCOMPARE(scan_data.value(QStringLiteral("files_found")).toInt(), 2);
        for (const auto& value : scan_data.value(QStringLiteral("entries")).toArray()) {
            QVERIFY(!value.toObject()
                         .value(QStringLiteral("path"))
                         .toString()
                         .contains(QStringLiteral("link.txt")));
        }
    }

    // email.read_pst helper: run the op with a JSON args object (robust path escaping).
    static QJsonObject runReadPst(AppActionFamilyFixture& fixture, const QJsonObject& arguments) {
        const QString args =
            QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
        return fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.read_pst")},
            {QStringLiteral("arguments"), args},
        });
    }

    // email.recover_deleted helper: run the op with a JSON args object (robust path escaping).
    static QJsonObject runRecoverDeleted(AppActionFamilyFixture& fixture,
                                         const QJsonObject& arguments) {
        const QString args =
            QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact));
        return fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("email.recover_deleted")},
            {QStringLiteral("arguments"), args},
        });
    }

    // Run clean_leftovers Unattended (the gate stand-in lets it run) with one denylisted item
    // and assert it is REFUSED with a non-empty "refused" list -- proving the guard fired and the
    // worker never ran. @p item is one leftover-item object.
    static QJsonObject runCleanRefusedItem(AppActionFamilyFixture& fixture,
                                           const QJsonObject& item) {
        const QString args = QString::fromUtf8(
            QJsonDocument(QJsonObject{{QStringLiteral("items"), QJsonArray{item}}})
                .toJson(QJsonDocument::Compact));
        return fixture.run(QJsonObject{
            {QStringLiteral("operation"), QStringLiteral("run")},
            {QStringLiteral("action_id"), QStringLiteral("software.clean_leftovers")},
            {QStringLiteral("arguments"), args},
        });
    }
};

}  // namespace sak

QTEST_MAIN(sak::TestAiAppActionFamilyPorted2)
#include "test_ai_app_action_family_ported_2.moc"
