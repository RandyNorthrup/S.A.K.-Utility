// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_file_explorer_archive_service.cpp
/// @brief Unit tests for the archive engine's exclusive-create hardening
///        (Codex B6-19): compressToZip must not clobber an existing output, and
///        a normal compress -> extract round trip must still work.

#include "sak/app_paths.h"
#include "sak/file_explorer_archive_service.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <windows.h>

#include <private/qzipreader_p.h>
#include <private/qzipwriter_p.h>
#include <winioctl.h>

using sak::FileExplorerArchiveService;

class FileExplorerArchiveServiceTests : public QObject {
    Q_OBJECT

    static void writeFile(const QString& path, const QByteArray& bytes) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(bytes), static_cast<qint64>(bytes.size()));
        f.close();
    }

private Q_SLOTS:
    void initTestCase();
    void cleanupTestCase();
    void fixturesLiveInThisRunsFolderUnderTheAppFolder();
    void compressToZip_refusesExistingOutputWithoutClobber();
    void compressThenExtract_roundTrips();
    void compressToZip_missingSourceFailsClosed();
    void compressToZip_countsDirectoriesTowardEntryCap();
    void compressToZip_refusesAnArchiveInsideASourceFolder();
    void extractZip_refusesAnEntryWhoseDeclaredSizeIsALie();
    void extractZip_refusesAnEntryThatOverProducesItsDeclaredSize();
    void aZipWithoutZip64CountsAtMost65535Entries();
    void compressToZip_refusesMoreEntriesThanAZipCanCount();
    void compressToZip_refusesAFileLargerThanAZipEntryCanHold();
    void compressToZip_doesNotFollowADirectoryJunction();
};

// The fixtures are QTemporaryDirs, removed when each test returns, passing or failing. They used
// to sit in the account's %TEMP%, where a run ended from outside (a time limit, a stopped job) left
// them for good: testpc2's Technician TEMP held four of 50,000-65,000 entries each, the 65,535
// folders of compressToZip_refusesMoreEntriesThanAZipCanCount (2026-11-23). As the app does, the
// suite points TEMP at its own run folder in the program's data\temp, removes it at the end, and
// first removes the run folders of earlier runs whose process is gone.
void FileExplorerArchiveServiceTests::initTestCase() {
    sak::app_paths::removeStaleSessionTempDirectories();
    const auto run = sak::app_paths::establishSessionTempDirectory();
    QVERIFY2(run.has_value(), qPrintable(run ? QString() : run.error()));
}

void FileExplorerArchiveServiceTests::cleanupTestCase() {
    sak::app_paths::removeSessionTempDirectory();
}

void FileExplorerArchiveServiceTests::fixturesLiveInThisRunsFolderUnderTheAppFolder() {
    const QString run = QDir::cleanPath(sak::app_paths::sessionTempDirectory());
    const QString data_temp = QDir::cleanPath(sak::app_paths::tempDirectory());
    QVERIFY2(!run.isEmpty() && run.startsWith(data_temp + QLatin1Char('/')), qPrintable(run));
    QVERIFY2(QFileInfo(run).fileName().startsWith(
                 QStringLiteral("run-%1-").arg(QCoreApplication::applicationPid())),
             qPrintable(run));
    QString kept;
    {
        const QTemporaryDir dir;
        QVERIFY(dir.isValid());
        kept = QDir::cleanPath(dir.path());
        QVERIFY2(
            kept.startsWith(run + QLatin1Char('/')),
            qPrintable(
                QStringLiteral("a fixture at %1, outside this run's folder %2").arg(kept, run)));
    }
    QVERIFY2(!QFileInfo::exists(kept), qPrintable(kept));
}

void FileExplorerArchiveServiceTests::compressToZip_doesNotFollowADirectoryJunction() {
    // Qt reports a directory junction as a directory, not a symlink, so the symlink checks let it
    // through: a junction selected for compression, or one inside a selected folder, was walked
    // and the files it points at -- anywhere on the machine -- were archived. Both shapes are
    // skipped with a warning now, and nothing beneath them reaches the archive.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("outside")));
    writeFile(root.filePath(QStringLiteral("outside/secret.txt")), QByteArrayLiteral("secret"));
    QVERIFY(root.mkpath(QStringLiteral("bundle")));
    writeFile(root.filePath(QStringLiteral("bundle/kept.txt")), QByteArrayLiteral("kept"));
    const QString nested = root.filePath(QStringLiteral("bundle/linked"));
    const QString top = root.filePath(QStringLiteral("top-link"));
    for (const QString& link : {nested, top}) {
        QProcess mklink;
        mklink.start(QStringLiteral("cmd.exe"),
                     {QStringLiteral("/c"),
                      QStringLiteral("mklink"),
                      QStringLiteral("/J"),
                      QDir::toNativeSeparators(link),
                      QDir::toNativeSeparators(root.filePath(QStringLiteral("outside")))});
        QVERIFY(mklink.waitForFinished(10'000));
        QCOMPARE(mklink.exitCode(), 0);
        QVERIFY(QFileInfo(link).isJunction());
    }
    const QString out = root.filePath(QStringLiteral("out.zip"));

    const auto result = FileExplorerArchiveService::compressToZip(
        out, {root.filePath(QStringLiteral("bundle")), top});

    QVERIFY2(result.ok, qPrintable(result.blockers.join(QStringLiteral("; "))));
    QCOMPARE(
        result.warnings,
        (QStringList{QStringLiteral("Skipped junction %1 (links are not archived).").arg(nested),
                     QStringLiteral("Skipped junction %1 (links are not archived).").arg(top)}));
    QStringList paths;
    for (const sak::ArchiveEntryInfo& entry :
         FileExplorerArchiveService::listEntries(out).entries) {
        paths.append(entry.path);
    }
    paths.sort();
    QCOMPARE(paths, (QStringList{QStringLiteral("bundle"), QStringLiteral("bundle/kept.txt")}));
}

void FileExplorerArchiveServiceTests::aZipWithoutZip64CountsAtMost65535Entries() {
    // Why the limit is 65,535: QZipWriter writes no ZIP64 records, so the End-Of-Central-Directory
    // entry count is 16-bit. An archive of 65,535 entries reads back whole; one of 65,536 is
    // written with no error and reads back with its count wrapped to 0, so the explorer's own
    // Extract "succeeded" with nothing. Built in memory: 65,536 folders on disk made the suite slow
    // enough for a time limit to end it (testpc2, 2026-11-16/17).
    constexpr int kZipMaxEntries = 0xFFFF;
    const auto entries_read_back = [](int written) {
        QBuffer archive;
        archive.open(QIODevice::ReadWrite);
        {
            QZipWriter writer(&archive);
            for (int index = 0; index < written; ++index) {
                writer.addDirectory(QString::number(index));
            }
            writer.close();
        }
        archive.seek(0);
        const QZipReader reader(&archive);
        return static_cast<int>(reader.fileInfoList().size());
    };
    QCOMPARE(entries_read_back(kZipMaxEntries), kZipMaxEntries);
    QVERIFY(entries_read_back(kZipMaxEntries + 1) != kZipMaxEntries + 1);
    QCOMPARE(FileExplorerArchiveService::zipEntryLimitForTesting(), kZipMaxEntries);
}

void FileExplorerArchiveServiceTests::compressToZip_refusesMoreEntriesThanAZipCanCount() {
    // The compress cap used to be the 100,000-entry READ cap, past the 65,535 a zip without ZIP64
    // can count (aZipWithoutZip64CountsAtMost65535Entries). Two guards hold the limit: the
    // directory walk stops at it, and the final count catches sources that add up past it after a
    // walk that completed. Each fixture reaches exactly one of them. The test hook holds the
    // limit to a few entries, so the same guards are reached with a handful of folders rather
    // than 65,535.
    constexpr int kLimit = 8;
    FileExplorerArchiveService::setZipEntryLimitForTesting(kLimit);
    const auto real_limit =
        qScopeGuard([] { FileExplorerArchiveService::setZipEntryLimitForTesting(0); });
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    // The bundle's own entry plus kLimit - 1 subdirectories is exactly the limit.
    QVERIFY(root.mkdir(QStringLiteral("bundle")));
    const QDir bundle(root.filePath(QStringLiteral("bundle")));
    for (int index = 0; index < kLimit - 1; ++index) {
        QVERIFY(bundle.mkdir(QString::number(index)));
    }
    const QString extra = root.filePath(QStringLiteral("extra.txt"));
    writeFile(extra, QByteArrayLiteral("x"));
    const QString refusal =
        QStringLiteral("Archive exceeds the %1-entry limit; refusing to write a partial archive.")
            .arg(kLimit);

    // The walk reaches the limit with one subdirectory left: the walk guard refuses there.
    const QString walk_out = root.filePath(QStringLiteral("walk.zip"));
    const auto walk = FileExplorerArchiveService::compressToZip(walk_out, {extra, bundle.path()});
    QVERIFY2(!walk.ok, "an archive past the entry limit must be refused");
    QCOMPARE(walk.blockers, QStringList{refusal});
    QCOMPARE(walk.entries, kLimit);
    QVERIFY(!QFile::exists(walk_out));

    // The walk completes at the limit and the next source passes it: the final count refuses.
    const QString sum_out = root.filePath(QStringLiteral("sum.zip"));
    const auto sum = FileExplorerArchiveService::compressToZip(sum_out, {bundle.path(), extra});
    QVERIFY2(!sum.ok, "sources that add up past the entry limit must be refused");
    QCOMPARE(sum.blockers, QStringList{refusal});
    QCOMPARE(sum.entries, kLimit + 1);
    QVERIFY(!QFile::exists(sum_out));

    // At the limit itself the archive is written, and it reads back whole.
    const QString full_out = root.filePath(QStringLiteral("full.zip"));
    const auto full = FileExplorerArchiveService::compressToZip(full_out, {bundle.path()});
    QVERIFY2(full.ok, qPrintable(full.blockers.join(QStringLiteral("; "))));
    QCOMPARE(full.entries, kLimit);
    QCOMPARE(FileExplorerArchiveService::listEntries(full_out).total_entries, kLimit);
}

void FileExplorerArchiveServiceTests::compressToZip_refusesAFileLargerThanAZipEntryCanHold() {
    // An entry's sizes are 32-bit without ZIP64, so a file of 4 GiB or more was read whole and
    // written with a wrapped length. It is refused before a byte of it is read. The fixture is a
    // sparse file: it costs no disk space, and the guard reads only its size.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString big = dir.filePath(QStringLiteral("big.bin"));
    const qint64 big_size = 0x1'00'00'00'00LL;  // one byte past what a zip entry can hold
    {
        const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(big.utf16()),
                                          GENERIC_READ | GENERIC_WRITE,
                                          0,
                                          nullptr,
                                          CREATE_NEW,
                                          FILE_ATTRIBUTE_NORMAL,
                                          nullptr);
        QVERIFY(handle != INVALID_HANDLE_VALUE);
        DWORD returned = 0;
        const bool sparse =
            DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) !=
            0;
        LARGE_INTEGER end{};
        end.QuadPart = big_size;
        const bool sized = SetFilePointerEx(handle, end, nullptr, FILE_BEGIN) != 0 &&
                           SetEndOfFile(handle) != 0;
        CloseHandle(handle);
        QVERIFY(sparse);
        QVERIFY(sized);
    }
    QCOMPARE(QFileInfo(big).size(), big_size);
    const QString out = dir.filePath(QStringLiteral("out.zip"));

    const auto result = FileExplorerArchiveService::compressToZip(out, {big});

    QVERIFY2(!result.ok, "a file a zip entry cannot hold must be refused");
    QCOMPARE(result.blockers,
             QStringList{QStringLiteral("Could not add %1: %2 bytes is more than a zip entry can "
                                        "hold (4294967295 bytes).")
                             .arg(big)
                             .arg(big_size)});
    QVERIFY(!QFile::exists(out));
}

void FileExplorerArchiveServiceTests::compressToZip_refusesAnArchiveInsideASourceFolder() {
    // compressToZip refuses on four distinct conditions, and every refusal assertion in the tree
    // landed on the SAME one (the NewOnly exclusive-create refusal, proved here and again in the
    // panel suite). This guard -- which refuses an archive landing INSIDE a folder being
    // compressed -- was reached by nothing: its message string appears exactly once in the whole
    // repository, in the production source itself. Deleting it leaves every suite green while the
    // recursive walk reaches the archive file mid-write and folds a partial copy of the zip back
    // into itself: a self-referential, silently corrupt archive reported as a successful compress.
    // The exclusive-create refusal cannot stand in for it, because the archive path does not exist
    // yet when this case fires.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("bundle/sub")));
    writeFile(root.filePath(QStringLiteral("bundle/a.txt")), QByteArrayLiteral("x"));
    const QString folder = root.filePath(QStringLiteral("bundle"));

    // Directly inside the source folder.
    const QString inside = root.filePath(QStringLiteral("bundle/out.zip"));
    const auto direct = FileExplorerArchiveService::compressToZip(inside, {folder});
    QVERIFY2(!direct.ok, "an archive written inside a source folder must be refused");
    QCOMPARE(direct.blockers.size(), 1);
    QCOMPARE(direct.blockers.first(),
             QStringLiteral("Refused to write the archive inside source folder %1.").arg(folder));
    QVERIFY2(!QFile::exists(inside), "the refused archive must never be created");

    // ... and nested deeper, which the startsWith arm of the same guard covers.
    const QString nested = root.filePath(QStringLiteral("bundle/sub/out.zip"));
    const auto deep = FileExplorerArchiveService::compressToZip(nested, {folder});
    QVERIFY2(!deep.ok, "an archive nested deeper inside a source folder must be refused");
    QCOMPARE(deep.blockers.size(), 1);
    QVERIFY2(!QFile::exists(nested), "the refused archive must never be created");

    // Control: a SIBLING path sharing the folder's name prefix is not inside it, and must still
    // compress -- the guard appends '/' precisely so "bundle-2" is not read as "inside bundle".
    const QString sibling = root.filePath(QStringLiteral("bundle-2.zip"));
    const auto ok = FileExplorerArchiveService::compressToZip(sibling, {folder});
    QVERIFY2(ok.ok, qPrintable(ok.blockers.join(QStringLiteral("; "))));
    QVERIFY(QFile::exists(sibling));
}

void FileExplorerArchiveServiceTests::compressToZip_refusesExistingOutputWithoutClobber() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString src = dir.filePath(QStringLiteral("src.txt"));
    writeFile(src, QByteArrayLiteral("hello"));

    // A file already sits at the output path (simulating a raced-in file that
    // slipped past the op-layer's exists() check).
    const QString out = dir.filePath(QStringLiteral("out.zip"));
    writeFile(out, QByteArrayLiteral("ORIGINAL"));

    const auto result = FileExplorerArchiveService::compressToZip(out, {src});

    QVERIFY2(!result.ok, "must refuse to write over an existing output");
    QCOMPARE(result.blockers.size(), 1);
    QCOMPARE(result.blockers.first(),
             QStringLiteral("Could not create archive %1 (it already exists or is not writable).")
                 .arg(out));

    // The pre-existing file must be byte-for-byte untouched (not clobbered, not
    // removed by the failure cleanup).
    QFile check(out);
    QVERIFY(check.open(QIODevice::ReadOnly));
    QCOMPARE(check.readAll(), QByteArrayLiteral("ORIGINAL"));
}

void FileExplorerArchiveServiceTests::compressThenExtract_roundTrips() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString src = dir.filePath(QStringLiteral("data.txt"));
    writeFile(src, QByteArrayLiteral("payload-12345"));

    const QString zip = dir.filePath(QStringLiteral("archive.zip"));
    const auto compressed = FileExplorerArchiveService::compressToZip(zip, {src});
    QVERIFY2(compressed.ok, qPrintable(compressed.blockers.join(QStringLiteral("; "))));
    QVERIFY(QFile::exists(zip));
    // The result STRUCT, not just ok plus the file existing. output_path is the path the terminal
    // card and the model are told the archive landed at and is asserted nowhere in the
    // repository; entries is never stated on its own for a single-file compress; and warnings is
    // never required to be empty on a clean run, even though the compress path silently downgrades
    // a symlink or a special entry to a warning -- so a mis-classified regular file would
    // warn-and-skip while ok stayed true and the archive shipped without it.
    QCOMPARE(compressed.output_path, zip);
    QCOMPARE(compressed.entries, 1);
    QVERIFY2(compressed.warnings.isEmpty(),
             qPrintable(compressed.warnings.join(QStringLiteral("; "))));

    const QString outdir = dir.filePath(QStringLiteral("extracted"));
    const auto extracted = FileExplorerArchiveService::extractZip(zip, outdir);
    QVERIFY2(extracted.ok, qPrintable(extracted.blockers.join(QStringLiteral("; "))));
    // Same on the extract side, where only ok and blockers were ever read by any test in the
    // repository. Both fields are user-facing: they become the model's "Extract succeeded: N
    // entr(y|ies)" message and its data["output_path"], so both could be dropped with the whole
    // suite green and the model told an archive extracted 0 entries into "". The empty warnings
    // list matters here too -- a corrupt central-directory record and a symlink entry are
    // downgraded to warnings while ok stays true, and a clean single-file round trip is the right
    // place to require that none fired.
    QCOMPARE(extracted.output_path, outdir);
    QCOMPARE(extracted.entries, 1);
    QVERIFY2(extracted.warnings.isEmpty(),
             qPrintable(extracted.warnings.join(QStringLiteral("; "))));

    QFile roundtripped(QDir(outdir).filePath(QStringLiteral("data.txt")));
    QVERIFY(roundtripped.open(QIODevice::ReadOnly));
    QCOMPARE(roundtripped.readAll(), QByteArrayLiteral("payload-12345"));
}

void FileExplorerArchiveServiceTests::compressToZip_missingSourceFailsClosed() {
    // A source the caller asked to archive that no longer exists must fail the
    // compress, not be quietly downgraded to a warning that ships an archive
    // silently missing the requested item (B8-21). The half-written archive is
    // removed on failure.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString present = dir.filePath(QStringLiteral("present.txt"));
    writeFile(present, QByteArrayLiteral("here"));
    const QString missing = dir.filePath(QStringLiteral("gone.txt"));  // never created
    const QString out = dir.filePath(QStringLiteral("out.zip"));

    const auto result = FileExplorerArchiveService::compressToZip(out, {present, missing});

    QVERIFY2(!result.ok, "a missing requested source must fail the compress");
    QCOMPARE(result.blockers.size(), 1);
    QCOMPARE(
        result.blockers.first(),
        QStringLiteral("Source %1 no longer exists; the archive was not written.").arg(missing));
    QVERIFY2(!QFile::exists(out), "the partial archive must be removed, not left behind");
}

void FileExplorerArchiveServiceTests::compressToZip_countsDirectoriesTowardEntryCap() {
    // Directories must count toward the archive entry cap. Before B8-21 only
    // files incremented the counter, so a tree of empty directories never
    // tripped the loop guard and bypassed the cap entirely. A bundle with one
    // wrapper dir, one subdirectory, and one file must report three entries.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDir root(dir.path());
    QVERIFY(root.mkpath(QStringLiteral("bundle/sub")));
    writeFile(root.filePath(QStringLiteral("bundle/a.txt")), QByteArrayLiteral("x"));
    const QString out = dir.filePath(QStringLiteral("out.zip"));

    const auto result =
        FileExplorerArchiveService::compressToZip(out, {root.filePath(QStringLiteral("bundle"))});

    QVERIFY2(result.ok, qPrintable(result.blockers.join(QStringLiteral("; "))));
    QCOMPARE(result.entries, 3);
}

void FileExplorerArchiveServiceTests::extractZip_refusesAnEntryWhoseDeclaredSizeIsALie() {
    // R5-P9-8: the extractor sized and accepted every entry on the archive's OWN declared size
    // and never checked what the decode actually produced. A short or failed inflate was written
    // out and counted in result.entries, so the caller was told the archive extracted while the
    // file on disk was truncated -- and afterwards indistinguishable from the real one.
    //
    // The archive is built normally and then its declared uncompressed size is inflated in both
    // the local file header (offset 22) and the central directory record (offset 24). Nothing
    // else is touched, so the entry still decodes; it simply decodes to fewer bytes than it
    // claims, which is exactly the case the old code accepted.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString src = dir.filePath(QStringLiteral("data.txt"));
    writeFile(src, QByteArrayLiteral("payload-12345"));
    const QString zip = dir.filePath(QStringLiteral("archive.zip"));
    QVERIFY(FileExplorerArchiveService::compressToZip(zip, {src}).ok);

    QFile archive(zip);
    QVERIFY(archive.open(QIODevice::ReadOnly));
    QByteArray bytes = archive.readAll();
    archive.close();

    const auto patchSizeAt = [&bytes](const QByteArray& signature, int sizeOffset) {
        const qsizetype at = bytes.indexOf(signature);
        QVERIFY2(at >= 0, "expected zip record signature not found in the built archive");
        const quint32 lie = 4096;
        for (int i = 0; i < 4; ++i) {
            bytes[at + sizeOffset + i] = static_cast<char>((lie >> (8 * i)) & 0xFF);
        }
    };
    patchSizeAt(QByteArrayLiteral("PK\x03\x04"), 22);  // local file header, uncompressed size
    patchSizeAt(QByteArrayLiteral("PK\x01\x02"), 24);  // central directory, uncompressed size
    writeFile(zip, bytes);

    const QString outdir = dir.filePath(QStringLiteral("extracted"));
    const auto extracted = FileExplorerArchiveService::extractZip(zip, outdir);

    QVERIFY2(!extracted.ok, "an entry that decodes to fewer bytes than it declares must fail");
    QCOMPARE(extracted.blockers.size(), 1);
    QCOMPARE(extracted.blockers.first(),
             QStringLiteral("Extraction of entry data.txt produced 13 bytes, not the declared 4096 "
                            "(truncated or corrupt)."));
    // The truncated payload must not be left on disk claiming to be the extracted file.
    QVERIFY2(!QFile::exists(QDir(outdir).filePath(QStringLiteral("data.txt"))),
             "the short entry must not be written");
    // The refusal must not report entries it never validated: buildArchiveResult ships
    // result.entries to the model as "Extract succeeded: N entr(y|ies)", so counting an entry
    // before it is checked reports work that did not happen.
    QCOMPARE(extracted.entries, 0);
}

void FileExplorerArchiveServiceTests::extractZip_refusesAnEntryThatOverProducesItsDeclaredSize() {
    // The production guard is an EXACT compare, `data.size() != info.size`, but the only fixture
    // in the tree drove it with 13 produced vs 4096 declared -- the UNDER-produce side. Loosening
    // it to `data.size() < info.size` keeps every assertion in the sibling test green, and the
    // OVER-produce side is the security-relevant one: extractZipEntry charges the running total
    // and the per-file ceiling with the DECLARED size, so an entry that declares a handful of
    // bytes and actually inflates to something enormous clears both bomb ceilings and is then
    // written at its real length -- precisely the bypass those ceilings exist to stop.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString src = dir.filePath(QStringLiteral("data.txt"));
    // Compressible and comfortably larger than the lie, so the entry is DEFLATED: a tiny stored
    // entry would be truncated to its declared size by the reader, which is exactly why the
    // existing 13-byte fixture cannot reach this direction.
    const QByteArray payload = QByteArray(1100, 'z');
    writeFile(src, payload);
    const QString zip = dir.filePath(QStringLiteral("archive.zip"));
    QVERIFY(FileExplorerArchiveService::compressToZip(zip, {src}).ok);

    QFile archive(zip);
    QVERIFY(archive.open(QIODevice::ReadOnly));
    QByteArray bytes = archive.readAll();
    archive.close();

    // Patch ONLY the central directory's uncompressed size: that is where info.size comes from,
    // and leaving the local header's true length in place keeps the entry decoding normally.
    const qsizetype central = bytes.indexOf(QByteArrayLiteral("PK\x01\x02"));
    QVERIFY2(central >= 0, "central directory record not found in the built archive");
    const quint32 lie = 5;
    for (int i = 0; i < 4; ++i) {
        bytes[central + 24 + i] = static_cast<char>((lie >> (8 * i)) & 0xFF);
    }
    writeFile(zip, bytes);

    const QString outdir = dir.filePath(QStringLiteral("extracted"));
    const auto extracted = FileExplorerArchiveService::extractZip(zip, outdir);

    QVERIFY2(!extracted.ok, "an entry that decodes to MORE bytes than it declares must fail");
    QCOMPARE(extracted.blockers.size(), 1);
    QCOMPARE(extracted.blockers.first(),
             QStringLiteral("Extraction of entry data.txt produced %1 bytes, not the declared 5 "
                            "(truncated or corrupt).")
                 .arg(payload.size()));
    QVERIFY2(!QFile::exists(QDir(outdir).filePath(QStringLiteral("data.txt"))),
             "the over-producing entry must not be written");
    QCOMPARE(extracted.entries, 0);
}

QTEST_GUILESS_MAIN(FileExplorerArchiveServiceTests)
#include "test_file_explorer_archive_service.moc"
