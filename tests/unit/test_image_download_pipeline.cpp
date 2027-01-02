// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_image_download_pipeline.cpp
/// @brief The download pipeline with a fake transfer in place of aria2c: mirror failover, resume
///        of a dropped transfer, a corrupt mirror discarded, every mirror named when all fail,
///        bounded attempts with growing waits, the vendor's signature over the image, no partial
///        file ever at the destination, the free-space check, cancel, and zipped images (stored,
///        deflated and ZIP64). Then aria2c's arguments, readouts and exit codes, and one download
///        from a loopback server by the aria2c that ships.

#include "sak/image_download_pipeline.h"
#include "sak/process_runner.h"
#include "sak/zip_member_extractor.h"

#include "../support/bundled_aria2c.h"
#include "../support/loopback_http_server.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QtTest/QtTest>

#include <zlib.h>

using namespace sak::image_catalog;

namespace {

QByteArray fixture(const QString& relative) {
    QFile file(QStringLiteral(SAK_IMAGE_CATALOG_FIXTURES "/") + relative);
    if (!file.open(QIODevice::ReadOnly)) {
        qFatal("missing fixture %s", qPrintable(relative));
    }
    return file.readAll();
}

QByteArray imageBytes() {
    QByteArray bytes;
    for (int i = 0; i < 300'000; ++i) {
        bytes.append(static_cast<char>((i * 31) % 251));
    }
    return bytes;
}

QString hexOf(const QByteArray& data, QCryptographicHash::Algorithm algorithm) {
    return QString::fromLatin1(QCryptographicHash::hash(data, algorithm).toHex());
}

ResolvedRelease releaseFor(const QByteArray& content, const QStringList& urls) {
    ResolvedRelease release;
    release.entry_id = QStringLiteral("test");
    release.file_name = QStringLiteral("test.iso");
    release.download_urls = urls;
    release.size_bytes = content.size();
    release.checksum_algorithm = QStringLiteral("sha256");
    release.expected_digest = hexOf(content, QCryptographicHash::Sha256);
    release.integrity = QStringLiteral("test checksum");
    return release;
}

/// A fake aria2c: per URL, what it serves (bytes appended to what is there, as resume does), or
/// an error. Records each attempt and the size of the file it found when it started.
struct FakeTransfer {
    QHash<QString, QByteArray> serves;
    QHash<QString, QString> fails;
    QHash<QString, qint64> stops_after;  ///< Serve only this many bytes, then fail (a drop)
    QList<QPair<QString, qint64>> attempts;

    TransferOutcome operator()(const TransferAttempt& attempt, const TransferProgressFn& progress) {
        QFile file(QDir(attempt.directory).filePath(attempt.file_name));
        attempts.append({attempt.url, file.exists() ? file.size() : 0});
        if (fails.contains(attempt.url)) {
            return {false, false, fails.value(attempt.url)};
        }
        const QByteArray content = serves.value(attempt.url);
        const qint64 have = file.exists() ? file.size() : 0;
        const qint64 until = stops_after.value(attempt.url, content.size());
        if (!file.open(QIODevice::Append)) {
            return {false, false, QStringLiteral("cannot write")};
        }
        file.write(content.mid(have, until - have));
        file.close();
        if (progress) {
            progress({until, content.size(), 1});
        }
        if (until < content.size()) {
            stops_after.remove(attempt.url);  // the next try on this mirror finishes
            return {false, false, QStringLiteral("a network error interrupted it")};
        }
        return {true, false, {}};
    }
};

struct Run {
    QTemporaryDir root;
    QString work() const { return root.filePath("work"); }
    QString destination() const { return root.filePath("out/test.iso"); }
    QList<int> waits;
    PipelineCallbacks callbacks() {
        PipelineCallbacks callbacks;
        callbacks.wait = [this](int milliseconds) {
            waits.append(milliseconds);
        };
        callbacks.clock = [] {
            return QDateTime(QDate(2023, 1, 1), QTime(0, 0), QTimeZone::UTC);
        };
        return callbacks;
    }
};

const Catalog& emptyCatalog() {
    static const Catalog empty;
    return empty;
}

void appendLe16(QByteArray& out, quint16 value) {
    out.append(static_cast<char>(value & 0xFF)).append(static_cast<char>(value >> 8));
}

void appendLe32(QByteArray& out, quint32 value) {
    appendLe16(out, static_cast<quint16>(value & 0xFFFF));
    appendLe16(out, static_cast<quint16>(value >> 16));
}

void appendLe64(QByteArray& out, quint64 value) {
    appendLe32(out, static_cast<quint32>(value & 0xFF'FF'FF'FF));
    appendLe32(out, static_cast<quint32>(value >> 32));
}

QByteArray rawDeflate(const QByteArray& data) {
    z_stream stream{};
    deflateInit2(&stream, Z_BEST_COMPRESSION, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY);
    QByteArray out(static_cast<qsizetype>(deflateBound(&stream, static_cast<uLong>(data.size()))),
                   0);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.constData()));
    stream.avail_in = static_cast<uInt>(data.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = static_cast<uInt>(out.size());
    deflate(&stream, Z_FINISH);
    out.resize(static_cast<qsizetype>(stream.total_out));
    deflateEnd(&stream);
    return out;
}

/// One member's sizes and checksum as the zip records carry them.
struct ZipMember {
    QByteArray name;
    QByteArray stored;
    quint32 crc{0};
    quint64 size{0};
    bool deflated{false};
};

void appendLocalHeader(QByteArray& zip, const ZipMember& member) {
    appendLe32(zip, 0x04'03'4b'50);
    appendLe16(zip, 20);
    appendLe16(zip, 0);
    appendLe16(zip, member.deflated ? 8 : 0);
    appendLe32(zip, 0);
    appendLe32(zip, member.crc);
    appendLe32(zip, static_cast<quint32>(member.stored.size()));
    appendLe32(zip, static_cast<quint32>(member.size));
    appendLe16(zip, static_cast<quint16>(member.name.size()));
    appendLe16(zip, 0);
    zip.append(member.name).append(member.stored);
}

/// With @p zip64 the sizes and offset are saturated and the real values go in a ZIP64 extra field.
void appendCentralEntry(QByteArray& zip, const ZipMember& member, bool zip64) {
    QByteArray extra;
    if (zip64) {
        appendLe16(extra, 0x0001);
        appendLe16(extra, 24);
        appendLe64(extra, member.size);
        appendLe64(extra, static_cast<quint64>(member.stored.size()));
        appendLe64(extra, 0);
    }
    appendLe32(zip, 0x02'01'4b'50);
    appendLe16(zip, 45);
    appendLe16(zip, 45);
    appendLe16(zip, 0);
    appendLe16(zip, member.deflated ? 8 : 0);
    appendLe32(zip, 0);
    appendLe32(zip, member.crc);
    appendLe32(zip, zip64 ? 0xFF'FF'FF'FF : static_cast<quint32>(member.stored.size()));
    appendLe32(zip, zip64 ? 0xFF'FF'FF'FF : static_cast<quint32>(member.size));
    appendLe16(zip, static_cast<quint16>(member.name.size()));
    appendLe16(zip, static_cast<quint16>(extra.size()));
    for (int field = 0; field < 3; ++field) {
        appendLe16(zip, 0);  // comment length, disk number, internal attributes
    }
    appendLe32(zip, 0);      // external attributes
    appendLe32(zip, zip64 ? 0xFF'FF'FF'FF : 0);
    zip.append(member.name).append(extra);
}

void appendZip64EndRecords(QByteArray& zip, quint64 central_offset, quint64 central_size) {
    const auto end64 = static_cast<quint64>(zip.size());
    appendLe32(zip, 0x06'06'4b'50);
    appendLe64(zip, 44);
    appendLe16(zip, 45);
    appendLe16(zip, 45);
    appendLe32(zip, 0);
    appendLe32(zip, 0);
    appendLe64(zip, 1);
    appendLe64(zip, 1);
    appendLe64(zip, central_size);
    appendLe64(zip, central_offset);
    appendLe32(zip, 0x07'06'4b'50);
    appendLe32(zip, 0);
    appendLe64(zip, end64);
    appendLe32(zip, 1);
}

void appendEndRecord(QByteArray& zip, quint32 central_offset, quint32 central_size, bool zip64) {
    appendLe32(zip, 0x06'05'4b'50);
    appendLe16(zip, 0);
    appendLe16(zip, 0);
    appendLe16(zip, zip64 ? 0xFFFF : 1);
    appendLe16(zip, zip64 ? 0xFFFF : 1);
    appendLe32(zip, zip64 ? 0xFF'FF'FF'FF : central_size);
    appendLe32(zip, zip64 ? 0xFF'FF'FF'FF : central_offset);
    appendLe16(zip, 0);
}

/// A one-member zip archive, written field by field. With @p zip64 the central directory saturates
/// the sizes and offset and carries the real values in a ZIP64 extra field, with a ZIP64 end
/// record.
QByteArray zipOf(const QString& name, const QByteArray& content, bool deflated, bool zip64) {
    ZipMember member;
    member.name = name.toUtf8();
    member.stored = deflated ? rawDeflate(content) : content;
    member.crc = static_cast<quint32>(crc32(
        0, reinterpret_cast<const Bytef*>(content.constData()), static_cast<uInt>(content.size())));
    member.size = static_cast<quint64>(content.size());
    member.deflated = deflated;
    QByteArray zip;
    appendLocalHeader(zip, member);
    const auto central_offset = static_cast<quint32>(zip.size());
    appendCentralEntry(zip, member, zip64);
    const auto central_size = static_cast<quint32>(zip.size()) - central_offset;
    if (zip64) {
        appendZip64EndRecords(zip, central_offset, central_size);
    }
    appendEndRecord(zip, central_offset, central_size, zip64);
    return zip;
}

}  // namespace

class TestImageDownloadPipeline : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void aVerifiedImageIsPlacedAndTheWorkFolderRemoved();
    void aMirrorThatIsDownIsPassedOver();
    void aDroppedTransferResumesWhatIsAlreadyThere();
    void aCorruptMirrorIsDiscardedAndTheNextStartsClean();
    void aChecksumThatMatchesNoCopyIsSaidPlainly();
    void everyMirrorFailingNamesEachMirrorAndBacksOff();
    void noFileReachesTheDestinationUntilItIsProved();
    void theVendorsSignatureOverTheImageIsChecked();
    void notEnoughSpaceIsRefusedBeforeAnyTransfer();
    void cancelStopsBeforeTheTransfer();
    void zippedImagesAreUnpackedAndChecked_data();
    void zippedImagesAreUnpackedAndChecked();
    void aZipMemberWithAWrongDigestIsRefused();
    void aria2cResumesChecksTheCertificateAndBoundsItsTries();
    void aria2cReadoutsAreRead();
    void aria2cExitCodesAreSaidInWords();
    void aria2cTransferReportsAFailedRun();
    void theBundledAria2cTakesTheseArgumentsAndSpeaksHttpOnly();
    void theBundledAria2cSavesTheFileWhateverTheUsersConfigSays();
};

void TestImageDownloadPipeline::aVerifiedImageIsPlacedAndTheWorkFolderRemoved() {
    Run run;
    const QByteArray content = imageBytes();
    FakeTransfer transfer;
    transfer.serves.insert("https://a.test/test.iso", content);
    const auto result = runImageDownload({&emptyCatalog(),
                                          releaseFor(content, {"https://a.test/test.iso"}),
                                          run.work(),
                                          run.destination()},
                                         std::ref(transfer),
                                         run.callbacks());
    QVERIFY2(result, qPrintable(result ? QString() : result.error()));
    QFile placed(run.destination());
    QVERIFY(placed.open(QIODevice::ReadOnly));
    QCOMPARE(placed.readAll(), content);
    QCOMPARE(result->served_by, QStringLiteral("a.test"));
    QVERIFY(!QDir(run.work()).exists());
}

void TestImageDownloadPipeline::aMirrorThatIsDownIsPassedOver() {
    Run run;
    const QByteArray content = imageBytes();
    FakeTransfer transfer;
    transfer.fails.insert("https://a.test/test.iso", "the connection timed out");
    transfer.serves.insert("https://b.test/test.iso", content);
    const auto result = runImageDownload(
        {&emptyCatalog(),
         releaseFor(content, {"https://a.test/test.iso", "https://b.test/test.iso"}),
         run.work(),
         run.destination()},
        std::ref(transfer),
        run.callbacks());
    QVERIFY2(result, qPrintable(result ? QString() : result.error()));
    QCOMPARE(result->served_by, QStringLiteral("b.test"));
    QCOMPARE(transfer.attempts.size(), 2);
}

void TestImageDownloadPipeline::aDroppedTransferResumesWhatIsAlreadyThere() {
    Run run;
    const QByteArray content = imageBytes();
    FakeTransfer transfer;
    transfer.serves.insert("https://a.test/test.iso", content);
    transfer.serves.insert("https://b.test/test.iso", content);
    transfer.stops_after.insert("https://a.test/test.iso", content.size() / 3);
    const auto result = runImageDownload(
        {&emptyCatalog(),
         releaseFor(content, {"https://a.test/test.iso", "https://b.test/test.iso"}),
         run.work(),
         run.destination()},
        std::ref(transfer),
        run.callbacks());
    QVERIFY2(result, qPrintable(result ? QString() : result.error()));
    QCOMPARE(transfer.attempts.size(), 2);
    QCOMPARE(transfer.attempts.at(1).second, content.size() / 3);  // the next mirror continued it
}

void TestImageDownloadPipeline::aCorruptMirrorIsDiscardedAndTheNextStartsClean() {
    Run run;
    const QByteArray content = imageBytes();
    QByteArray corrupt = content;
    corrupt[1000] = static_cast<char>(corrupt[1000] ^ 0x01);
    FakeTransfer transfer;
    transfer.serves.insert("https://bad.test/test.iso", corrupt);
    transfer.serves.insert("https://good.test/test.iso", content);
    const auto result = runImageDownload(
        {&emptyCatalog(),
         releaseFor(content, {"https://bad.test/test.iso", "https://good.test/test.iso"}),
         run.work(),
         run.destination()},
        std::ref(transfer),
        run.callbacks());
    QVERIFY2(result, qPrintable(result ? QString() : result.error()));
    QCOMPARE(transfer.attempts.at(1).second, 0);  // the bad bytes were thrown away first
    QCOMPARE(result->served_by, QStringLiteral("good.test"));
}

// Every copy downloaded and none matched the publisher's checksum (Dr.Web, 2026-11-17): the person
// is told so plainly first, that nothing was saved and to try later; a mirror that could not be
// reached is not such a case.
void TestImageDownloadPipeline::aChecksumThatMatchesNoCopyIsSaidPlainly() {
    Run run;
    const QByteArray content = imageBytes();
    QByteArray corrupt = content;
    corrupt[1000] = static_cast<char>(corrupt[1000] ^ 0x01);
    FakeTransfer transfer;
    transfer.serves.insert("https://only.test/test.iso", corrupt);
    const auto result = runImageDownload({&emptyCatalog(),
                                          releaseFor(content, {"https://only.test/test.iso"}),
                                          run.work(),
                                          run.destination()},
                                         std::ref(transfer),
                                         run.callbacks());
    QVERIFY(!result);
    QVERIFY2(result.error().startsWith(QStringLiteral("The publisher's checksum does not match the "
                                                      "file it serves")) &&
                 result.error().contains(QStringLiteral("Nothing was saved; try again later")),
             qPrintable(result.error()));
    QVERIFY(!QFileInfo::exists(run.destination()));

    FakeTransfer mixed;
    mixed.serves.insert("https://bad.test/test.iso", corrupt);
    mixed.fails.insert("https://down.test/test.iso", QStringLiteral("the connection timed out"));
    const auto other = runImageDownload(
        {&emptyCatalog(),
         releaseFor(content, {"https://bad.test/test.iso", "https://down.test/test.iso"}),
         run.work(),
         run.destination()},
        std::ref(mixed),
        run.callbacks());
    QVERIFY(!other);
    QVERIFY2(!other.error().contains(QStringLiteral("The publisher's checksum")),
             qPrintable(other.error()));
}

void TestImageDownloadPipeline::everyMirrorFailingNamesEachMirrorAndBacksOff() {
    Run run;
    FakeTransfer transfer;
    transfer.fails.insert("https://a.test/test.iso", "the connection timed out");
    transfer.fails.insert("https://b.test/test.iso", "the file is not there (404)");
    const auto result = runImageDownload(
        {&emptyCatalog(),
         releaseFor(imageBytes(), {"https://a.test/test.iso", "https://b.test/test.iso"}),
         run.work(),
         run.destination()},
        std::ref(transfer),
        run.callbacks());
    QVERIFY(!result);
    QVERIFY2(result.error().contains("a.test: the connection timed out") &&
                 result.error().contains("b.test: the file is not there (404)"),
             qPrintable(result.error()));
    QCOMPARE(transfer.attempts.size(), kMaxTransferAttempts);
    QCOMPARE(run.waits, (QList<int>{2000, 4000, 8000, 16'000, 30'000}));
}

void TestImageDownloadPipeline::noFileReachesTheDestinationUntilItIsProved() {
    Run run;
    const QByteArray content = imageBytes();
    QByteArray corrupt = content;
    corrupt.chop(1);
    FakeTransfer transfer;
    transfer.serves.insert("https://a.test/test.iso", corrupt);
    const auto result = runImageDownload({&emptyCatalog(),
                                          releaseFor(content, {"https://a.test/test.iso"}),
                                          run.work(),
                                          run.destination()},
                                         std::ref(transfer),
                                         run.callbacks());
    QVERIFY(!result);
    QVERIFY2(result.error().contains("vendor publishes"), qPrintable(result.error()));
    QVERIFY(!QFile::exists(run.destination()));
    QVERIFY(!QFile::exists(QDir(run.work()).filePath("test.iso")));
}

void TestImageDownloadPipeline::theVendorsSignatureOverTheImageIsChecked() {
    Catalog catalog;
    sak::image_catalog::PinnedKey key;
    key.id = "test-eddsa";
    key.kind = "openpgp";
    key.certificates = *sak::openpgp::parseCertificates(fixture("test_keys/eddsa.asc"));
    catalog.keys.insert(key.id, key);
    const QByteArray content = fixture("test_keys/data.txt");
    ResolvedRelease release = releaseFor(content, {"https://a.test/test.iso"});
    release.image_signature = fixture("test_keys/eddsa-data.sig");
    release.image_signature_keys = {"test-eddsa"};

    Run good;
    FakeTransfer serves_good;
    serves_good.serves.insert("https://a.test/test.iso", content);
    QVERIFY(runImageDownload({&catalog, release, good.work(), good.destination()},
                             std::ref(serves_good),
                             good.callbacks()));

    // The same bytes with one changed and the checksum made to match: only the signature catches
    // it.
    QByteArray other = content;
    other[0] = 'X';
    release.expected_digest = hexOf(other, QCryptographicHash::Sha256);
    Run bad;
    FakeTransfer serves_bad;
    serves_bad.serves.insert("https://a.test/test.iso", other);
    const auto result = runImageDownload({&catalog, release, bad.work(), bad.destination()},
                                         std::ref(serves_bad),
                                         bad.callbacks());
    QVERIFY(!result);
    QVERIFY2(result.error().contains("signature over the image"), qPrintable(result.error()));
}

void TestImageDownloadPipeline::notEnoughSpaceIsRefusedBeforeAnyTransfer() {
    Run run;
    FakeTransfer transfer;
    PipelineCallbacks callbacks = run.callbacks();
    callbacks.free_bytes = [](const QString&) {
        return qint64{1024};
    };
    const auto result = runImageDownload({&emptyCatalog(),
                                          releaseFor(imageBytes(), {"https://a.test/x"}),
                                          run.work(),
                                          run.destination()},
                                         std::ref(transfer),
                                         callbacks);
    QVERIFY(!result);
    QVERIFY2(result.error().contains("not enough free space"), qPrintable(result.error()));
    QVERIFY(transfer.attempts.isEmpty());
}

void TestImageDownloadPipeline::cancelStopsBeforeTheTransfer() {
    Run run;
    FakeTransfer transfer;
    PipelineCallbacks callbacks = run.callbacks();
    callbacks.cancelled = [] {
        return true;
    };
    const auto result = runImageDownload({&emptyCatalog(),
                                          releaseFor(imageBytes(), {"https://a.test/x"}),
                                          run.work(),
                                          run.destination()},
                                         std::ref(transfer),
                                         callbacks);
    QVERIFY(!result);
    QCOMPARE(result.error(), QStringLiteral("cancelled"));
    QVERIFY(transfer.attempts.isEmpty());
}

void TestImageDownloadPipeline::zippedImagesAreUnpackedAndChecked_data() {
    QTest::addColumn<bool>("deflated");
    QTest::addColumn<bool>("zip64");
    QTest::newRow("stored") << false << false;
    QTest::newRow("deflated") << true << false;
    QTest::newRow("deflated ZIP64") << true << true;
}

void TestImageDownloadPipeline::zippedImagesAreUnpackedAndChecked() {
    QFETCH(bool, deflated);
    QFETCH(bool, zip64);
    Run run;
    const QByteArray image = imageBytes();
    const QByteArray zip = zipOf("Disk/FD14FULL.IMG", image, deflated, zip64);
    ResolvedRelease release = releaseFor(zip, {"https://a.test/test.zip"});
    release.file_name = "test.zip";
    release.member = "disk/fd14full.img";  // matched without regard to case
    release.member_save_as = "FD14FULL.img";
    release.member_checksum_algorithm = "sha1";
    release.member_expected_digest = hexOf(image, QCryptographicHash::Sha1);
    FakeTransfer transfer;
    transfer.serves.insert("https://a.test/test.zip", zip);
    const QString destination = run.root.filePath("out/FD14FULL.img");
    const auto result = runImageDownload({&emptyCatalog(), release, run.work(), destination},
                                         std::ref(transfer),
                                         run.callbacks());
    QVERIFY2(result, qPrintable(result ? QString() : result.error()));
    QFile placed(destination);
    QVERIFY(placed.open(QIODevice::ReadOnly));
    QCOMPARE(placed.readAll(), image);
}

void TestImageDownloadPipeline::aZipMemberWithAWrongDigestIsRefused() {
    Run run;
    const QByteArray image = imageBytes();
    const QByteArray zip = zipOf("memtest.iso", image, true, false);
    ResolvedRelease release = releaseFor(zip, {"https://a.test/test.zip"});
    release.file_name = "test.zip";
    release.member = "memtest.iso";
    release.member_save_as = "memtest.iso";
    release.member_checksum_algorithm = "sha1";
    release.member_expected_digest = QString(40, '0');
    FakeTransfer transfer;
    transfer.serves.insert("https://a.test/test.zip", zip);
    const auto result = runImageDownload(
        {&emptyCatalog(), release, run.work(), run.root.filePath("out/memtest.iso")},
        std::ref(transfer),
        run.callbacks());
    QVERIFY(!result);
    QVERIFY2(result.error().contains("memtest.iso's SHA1"), qPrintable(result.error()));
    // And a truncated archive fails its CRC check rather than unpacking short.
    QTemporaryDir dir;
    QFile truncated(dir.filePath("t.zip"));
    QVERIFY(truncated.open(QIODevice::WriteOnly));
    QByteArray broken = zip;
    broken[60] = static_cast<char>(broken[60] ^ 0x55);  // inside the deflated data (after 30 + 11)
    truncated.write(broken);
    truncated.close();
    QVERIFY(
        !sak::extractZipMember(dir.filePath("t.zip"), "memtest.iso", dir.filePath("m.iso"), {}));
    QVERIFY(!QFile::exists(dir.filePath("m.iso")));
}

void TestImageDownloadPipeline::aria2cResumesChecksTheCertificateAndBoundsItsTries() {
    const QStringList args =
        aria2cArguments({"https://releases.ubuntu.com/x.iso", "C:/w", "x.iso", {}});
    for (const char* expected : {"--continue=true",
                                 "--check-certificate=true",
                                 "--no-conf=true",
                                 "--user-agent=SAK-Utility/1.0",
                                 "--max-tries=5",
                                 "--retry-wait=3",
                                 "--dir=C:/w",
                                 "--out=x.iso"}) {
        QVERIFY2(args.contains(QString::fromLatin1(expected)), expected);
    }
    QVERIFY(!args.join(' ').contains("Mozilla"));
    const QStringList sourceforge = aria2cArguments(
        {"https://downloads.sourceforge.net/project/gparted/x.iso", "C:/w", "x.iso", {}});
    QVERIFY(sourceforge.contains("--max-connection-per-server=1"));
    QVERIFY(sourceforge.contains("--split=1"));
}

void TestImageDownloadPipeline::aria2cReadoutsAreRead() {
    const auto running =
        parseAria2cReadout("[#c492f1 2146304B/6518974464B(0%) CN:1 DL:1062157B ETA:1h42m15s]");
    QVERIFY(running);
    QCOMPARE(running->done, Q_INT64_C(2'146'304));
    QCOMPARE(running->total, Q_INT64_C(6'518'974'464));
    QCOMPARE(running->bytes_per_second, Q_INT64_C(1'062'157));
    QVERIFY(parseAria2cReadout("[#c492f1 0B/0B CN:1 DL:0B]"));
    QVERIFY(!parseAria2cReadout("11/05 00:55:33 [NOTICE] Downloading 1 item(s)"));
}

void TestImageDownloadPipeline::aria2cExitCodesAreSaidInWords() {
    QVERIFY(aria2cExitMessage(22).contains("refused"));
    QVERIFY(aria2cExitMessage(19).contains("DNS"));
    QVERIFY(aria2cExitMessage(3).contains("404"));
    QVERIFY(aria2cExitMessage(77).contains("77"));
}

void TestImageDownloadPipeline::aria2cTransferReportsAFailedRun() {
    sak::ScopedProcessFaultInjector inject([](const QString& program, const QStringList&) {
        if (!program.endsWith("aria2c.exe")) {
            return std::optional<sak::ProcessResult>();
        }
        sak::ProcessResult result;
        result.exit_code = 3;
        return std::optional(result);
    });
    const Transfer transfer = aria2cTransfer("C:/tools/uup/aria2c.exe");
    const TransferOutcome outcome = transfer({"https://a.test/x.iso", "C:/w", "x.iso", {}}, {});
    QVERIFY(!outcome.ok);
    QVERIFY2(outcome.error.contains("404"), qPrintable(outcome.error));
}

// aria2c ends with nothing downloaded when it does not know an argument, so each list the app makes
// is read by the program that ships. What it can do is a closed list: BitTorrent, Metalink, SFTP,
// XML-RPC and a browser's cookie database are not built in, and no argument has to turn them off.
void TestImageDownloadPipeline::theBundledAria2cTakesTheseArgumentsAndSpeaksHttpOnly() {
    for (const char* url : {"https://releases.ubuntu.com/x.iso",
                            "https://downloads.sourceforge.net/project/gparted/x.iso"}) {
        const QStringList args = aria2cArguments({QString::fromLatin1(url), "C:/w", "x.iso", {}});
        const QString refused = sak::test::bundledAria2cRefuses(args);
        QVERIFY2(refused.isEmpty(), qPrintable(refused));
    }
    QCOMPARE(sak::test::bundledAria2cFeatures(),
             QStringList({"Async DNS", "GZip", "HTTPS", "Message Digest"}));
}

// The server calls the image a Metalink, which names a second file: only the image is saved. The
// user's aria2.conf would stop the download.
void TestImageDownloadPipeline::theBundledAria2cSavesTheFileWhateverTheUsersConfigSays() {
    const sak::test::PlantedAria2Config planted;
    QVERIFY(planted.ready());
    const sak::test::ScriptedLoopbackHttpServer server([](quint16 port) {
        const auto reply = sak::test::metalinkReply(sak::test::metalinkNamingAnotherFile(port));
        return std::vector<sak::test::LoopbackHttpReply>{reply, reply};
    });
    QVERIFY(server.listening());
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const Transfer transfer = aria2cTransfer(sak::test::bundledAria2cPath());
    const TransferOutcome outcome =
        transfer({server.url("/x.iso").toString(), dir.path(), "x.iso", {}}, {});
    QVERIFY2(outcome.ok, qPrintable(outcome.error));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files), QStringList{"x.iso"});
    QFile saved(dir.filePath("x.iso"));
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), sak::test::metalinkNamingAnotherFile(server.port()));
}

QTEST_GUILESS_MAIN(TestImageDownloadPipeline)
#include "test_image_download_pipeline.moc"
