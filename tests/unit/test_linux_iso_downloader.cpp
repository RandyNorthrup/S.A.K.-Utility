// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_linux_iso_downloader.cpp
/// @brief The Image Flasher's download owner: it loads the download library, saves into the
///        program's own data\downloads folder by default, refuses what it cannot do at once, and
///        cancels without waiting on the network. The look-up and the download themselves are
///        tested in test_image_release_resolver and test_image_download_pipeline, and live in
///        test_image_catalog_live.

#include "sak/app_paths.h"
#include "sak/image_download_pipeline.h"
#include "sak/linux_iso_downloader.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest/QSignalSpy>
#include <QtTest/QtTest>

#include <algorithm>
#include <atomic>
#include <memory>
#include <utility>

class LinuxISODownloaderTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theLibraryLoads();
    void theDefaultSavePathIsInTheProgramsOwnFolder();
    void everyPinnedSaveNameNamesItsRelease();
    void anUnknownImageIsRefusedAtOnce();
    void cancelFromIdleChangesNothing();
    void thePercentShowsTenthsBelowOne();
    void discardRemovesOnlyTheChosenFile();
    void everyImageIsLookedUpAndTheAnswersAreKept();
    void anImageIsLookedUpDownloadedVerifiedAndPlaced();
    void aReleaseThatCannotBeFoundFailsTheDownload();
    void aCancelledDownloadIsLeftAndWhatItStillSaysIsIgnored();
};

void LinuxISODownloaderTests::theLibraryLoads() {
    LinuxISODownloader downloader;
    QVERIFY2(downloader.catalog() != nullptr, qPrintable(downloader.catalogError()));
    QCOMPARE(downloader.currentPhase(), LinuxISODownloader::Phase::Idle);
    QVERIFY(!downloader.isDownloading());
}

void LinuxISODownloaderTests::theDefaultSavePathIsInTheProgramsOwnFolder() {
    LinuxISODownloader downloader;
    const QString data_root = sak::app_paths::dataRoot();
    const QString path = downloader.defaultSavePath(QStringLiteral("ubuntu-desktop"));
    if (data_root.isEmpty()) {
        QVERIFY(path.isEmpty());  // no data root decided: no guessed folder
        return;
    }
    QVERIFY2(QDir::cleanPath(path).startsWith(QDir::cleanPath(data_root) +
                                              QStringLiteral("/downloads/")),
             qPrintable(path));
    QVERIFY(path.endsWith(QStringLiteral(".iso")));
    // A zipped image is saved under the name of the image inside it.
    QVERIFY(downloader.defaultSavePath(QStringLiteral("memtest86plus"))
                .endsWith(QStringLiteral(".iso")));
    QVERIFY(downloader.defaultSavePath(QStringLiteral("no-such-image")).isEmpty());
}

namespace {

QString digitsOf(const QString& text) {
    QString digits;
    for (const QChar c : text) {
        if (c.isDigit()) {
            digits.append(c);
        }
    }
    return digits;
}

}  // namespace

void LinuxISODownloaderTests::everyPinnedSaveNameNamesItsRelease() {
    // L5's live run of v0.9.3 saved ShredOS as plain "shredos.iso". Before the vendor's current
    // release is looked up the save name comes from the pin, and it too must say which release it
    // is: the version's digits in order, or a rolling file's build date.
    LinuxISODownloader downloader;
    QVERIFY(downloader.catalog() != nullptr);
    for (const auto& entry : downloader.catalog()->entries) {
        const auto name = sak::image_catalog::pinnedSavedFileName(entry);
        QVERIFY2(name.has_value(), qPrintable(entry.id));
        QVERIFY2(*name != entry.id + QStringLiteral(".iso"), qPrintable(*name));
        if (entry.rolling_file) {
            QVERIFY2(name->contains(entry.pinned_date.toString(Qt::ISODate)), qPrintable(*name));
        } else {
            QVERIFY2(digitsOf(*name).contains(digitsOf(entry.pinned_version)), qPrintable(*name));
        }
    }
    QCOMPARE(*sak::image_catalog::pinnedSavedFileName(
                 *downloader.catalog()->find(QStringLiteral("shredos"))),
             QStringLiteral("shredos-2025.11_32_x86-64_v0.43.1_20261010.img"));
}

void LinuxISODownloaderTests::anUnknownImageIsRefusedAtOnce() {
    LinuxISODownloader downloader;
    QSignalSpy errors(&downloader, &LinuxISODownloader::downloadError);
    downloader.startDownload(QStringLiteral("no-such-image"), QDir::temp().filePath("x.iso"));
    QCOMPARE(errors.count(), 1);
    QVERIFY(errors.at(0).at(0).toString().contains(QStringLiteral("no-such-image")));
    QCOMPARE(downloader.currentPhase(), LinuxISODownloader::Phase::Failed);
}

void LinuxISODownloaderTests::cancelFromIdleChangesNothing() {
    LinuxISODownloader downloader;
    QSignalSpy phases(&downloader, &LinuxISODownloader::phaseChanged);
    downloader.cancel();
    QCOMPARE(phases.count(), 0);
    QCOMPARE(downloader.currentPhase(), LinuxISODownloader::Phase::Idle);
}

void LinuxISODownloaderTests::thePercentShowsTenthsBelowOne() {
    constexpr qint64 kMb = 1024 * 1024;
    const qint64 iso = 6'518'974'400;  // a whole number of hundredths, so iso / 100 is exactly 1%
    QCOMPARE(LinuxISODownloader::percentText(20 * kMb, iso), QStringLiteral("0.3%"));
    QCOMPARE(LinuxISODownloader::percentText(0, iso), QStringLiteral("0%"));
    QCOMPARE(LinuxISODownloader::percentText(iso / 100, iso), QStringLiteral("1%"));
    QCOMPARE(LinuxISODownloader::percentText(iso / 2, iso), QStringLiteral("50%"));
    QCOMPARE(LinuxISODownloader::percentText(iso + 1, iso), QStringLiteral("100%"));
    QCOMPARE(LinuxISODownloader::percentText(5, 0), QStringLiteral("0%"));
}

void LinuxISODownloaderTests::discardRemovesOnlyTheChosenFile() {
    QTemporaryDir dir;
    const QString chosen = dir.filePath(QStringLiteral("image.iso"));
    const QString other = dir.filePath(QStringLiteral("other.iso"));
    for (const QString& path : {chosen, other}) {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
    }
    QString error;
    QVERIFY(LinuxISODownloader::discardDownload(chosen, &error));
    QVERIFY(!QFile::exists(chosen));
    QVERIFY(QFile::exists(other));
    QVERIFY(LinuxISODownloader::discardDownload(chosen, &error));  // already gone is fine
}

// -- Look-ups and downloads, offline
// ---------------------------------------------------------------
//
// The suite compiles the downloader with SAK_CORE_TEST_HOOKS: its look-ups read Ventoy's recorded
// GitHub listing (every other vendor's address is not found), and its download writes what the
// test hands it. What runs is the downloader's own work on its pool threads, the resolver and the
// download pipeline: the checksum check, the placing of the file, and the reports to this thread.

namespace {

using Phase = LinuxISODownloader::Phase;

constexpr auto kListingUrl = "https://api.github.com/repos/ventoy/Ventoy/releases/latest";
constexpr auto kChecksumUrl =
    "https://github.com/ventoy/Ventoy/releases/download/v1.1.18/sha256.txt";
constexpr auto kVentoyWindows = "ventoy-windows";
constexpr int kEventuallyMs = 60'000;
constexpr qint64 kTwoMiBPerSecond = qint64{2} * 1024 * 1024;

QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray fixture(const QString& name) {
    return readAll(QStringLiteral(SAK_IMAGE_CATALOG_FIXTURES) + QStringLiteral("/listings/") +
                   name);
}

sak::image_catalog::FetchResult answered(const QByteArray& body) {
    sak::image_catalog::FetchResult result;
    result.ok = true;
    result.http_status = 200;
    result.body = body;
    return result;
}

sak::image_catalog::FetchResult notFound() {
    sak::image_catalog::FetchResult result;
    result.http_status = 404;
    result.error = QStringLiteral("HTTP 404");
    return result;
}

/// The look-ups' web: Ventoy's recorded listing, and @p checksums as its sha256.txt. Look-ups run
/// on pool threads, so what was asked is only counted, in @p asked.
sak::image_catalog::Fetcher ventoyWeb(const QByteArray& checksums,
                                      const std::shared_ptr<std::atomic<int>>& asked) {
    const QByteArray listing = fixture(QStringLiteral("gh-ventoy.json"));
    return [listing, checksums, asked](const QUrl& url) {
        ++*asked;
        if (url.toString() == QLatin1String(kListingUrl)) {
            return answered(listing);
        }
        if (url.toString() == QLatin1String(kChecksumUrl)) {
            return answered(checksums);
        }
        return notFound();
    };
}

/// A sha256.txt naming @p payload's SHA-256 for the Windows zip, as Ventoy's does.
QByteArray checksumsFor(const QByteArray& payload) {
    return QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex() +
           "  ventoy-1.1.18-windows.zip\n";
}

/// A download that writes @p payload where the pipeline asked, reporting half of it, then all.
sak::image_catalog::Transfer deliver(const QByteArray& payload) {
    return [payload](const sak::image_catalog::TransferAttempt& attempt,
                     const sak::image_catalog::TransferProgressFn& progress) {
        const qint64 size = payload.size();
        if (progress) {
            progress({.done = size / 2, .total = size, .bytes_per_second = kTwoMiBPerSecond});
        }
        QFile file(QDir(attempt.directory).filePath(attempt.file_name));
        sak::image_catalog::TransferOutcome outcome;
        outcome.ok = file.open(QIODevice::WriteOnly) && file.write(payload) == size;
        if (outcome.ok && progress) {
            progress({.done = size, .total = size, .bytes_per_second = kTwoMiBPerSecond});
        }
        return outcome;
    };
}

QStringList firstArguments(const QSignalSpy& spy) {
    QStringList values;
    for (const QList<QVariant>& args : spy) {
        values.append(args.first().toString());
    }
    return values;
}

QList<Phase> phasesOf(const QSignalSpy& spy) {
    QList<Phase> phases;
    for (const QList<QVariant>& args : spy) {
        phases.append(args.first().value<Phase>());
    }
    return phases;
}

/// Puts the downloader's own web and transfer back when a test ends, however it ends.
auto standInsReset() {
    return qScopeGuard([] { LinuxISODownloader::setStandInsForTesting(std::nullopt); });
}

}  // namespace

// Every image in the library is looked up, four at a time; what was found is kept for half an hour
// and names the default save path, and what could not be found is reported image by image. Asked
// again, the kept answers come at once and only the failures are looked up again.
void LinuxISODownloaderTests::everyImageIsLookedUpAndTheAnswersAreKept() {
    const auto asked = std::make_shared<std::atomic<int>>(0);
    const auto reset = standInsReset();
    LinuxISODownloader::setStandInsForTesting(LinuxISODownloader::StandIns{
        .fetcher = ventoyWeb(fixture(QStringLiteral("ventoy-sha256.txt")), asked),
        .transfer = deliver(QByteArray("this test downloads nothing"))});
    LinuxISODownloader downloader;
    QVERIFY2(downloader.catalog() != nullptr, qPrintable(downloader.catalogError()));
    const int entries = static_cast<int>(downloader.catalog()->entries.size());
    QSignalSpy resolved(&downloader, &LinuxISODownloader::releaseResolved);
    QSignalSpy failed(&downloader, &LinuxISODownloader::releaseResolutionFailed);
    // The end of the look-ups is said once, after the last answer.
    QSignalSpy looked_up(&downloader, &LinuxISODownloader::releasesLookedUp);
    int answers_at_the_end = -1;
    connect(&downloader, &LinuxISODownloader::releasesLookedUp, &downloader, [&] {
        answers_at_the_end = static_cast<int>(resolved.count() + failed.count());
    });

    downloader.resolveAll();
    QCOMPARE(looked_up.count(), 0);
    QTRY_COMPARE_WITH_TIMEOUT(resolved.count() + failed.count(), entries, kEventuallyMs);
    QTRY_COMPARE_WITH_TIMEOUT(looked_up.count(), 1, kEventuallyMs);
    QCOMPARE(answers_at_the_end, entries);
    QVERIFY2(firstArguments(resolved).contains(QString::fromLatin1(kVentoyWindows)),
             qPrintable(firstArguments(resolved).join(QStringLiteral(", "))));
    QVERIFY(!failed.isEmpty());  // every other vendor's address is not found
    for (const QList<QVariant>& args : std::as_const(failed)) {
        QVERIFY2(!args.at(1).toString().isEmpty(), qPrintable(args.at(0).toString()));
    }
    const auto release = downloader.cachedRelease(QString::fromLatin1(kVentoyWindows));
    QVERIFY(release.has_value());
    QCOMPARE(release->version, QStringLiteral("1.1.18"));
    QCOMPARE(release->expected_digest,
             QStringLiteral("082c478e8c432e1ac653899fcf50e3a4077a2851bc6112b5ddd30545962164a9"));
    QVERIFY(!downloader.cachedRelease(QStringLiteral("no-such-image")).has_value());
    if (!sak::app_paths::dataRoot().isEmpty()) {
        QCOMPARE(
            QFileInfo(downloader.defaultSavePath(QString::fromLatin1(kVentoyWindows))).fileName(),
            QStringLiteral("ventoy-1.1.18-windows.zip"));
    }

    const int kept = static_cast<int>(resolved.count());
    resolved.clear();
    failed.clear();
    downloader.resolveAll();
    QCOMPARE(resolved.count(), kept);
    QTRY_COMPARE_WITH_TIMEOUT(failed.count(), entries - kept, kEventuallyMs);
}

// A download looks its image up first, keeps the answer, downloads it into this run's work folder,
// checks it against the published SHA-256 and places it at the chosen path, reporting each stage,
// the progress and the speed. A second download of the image starts downloading at once.
void LinuxISODownloaderTests::anImageIsLookedUpDownloadedVerifiedAndPlaced() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QByteArray payload(300 * 1024, '\0');
    for (qsizetype i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<char>((i * 13) & 0xFF);
    }
    const auto asked = std::make_shared<std::atomic<int>>(0);
    const auto reset = standInsReset();
    LinuxISODownloader::setStandInsForTesting(LinuxISODownloader::StandIns{
        .fetcher = ventoyWeb(checksumsFor(payload), asked), .transfer = deliver(payload)});
    LinuxISODownloader downloader;
    QSignalSpy phases(&downloader, &LinuxISODownloader::phaseChanged);
    QSignalSpy complete(&downloader, &LinuxISODownloader::downloadComplete);
    QSignalSpy errors(&downloader, &LinuxISODownloader::downloadError);
    QSignalSpy progress(&downloader, &LinuxISODownloader::progressUpdated);
    QSignalSpy speeds(&downloader, &LinuxISODownloader::speedUpdated);
    QSignalSpy statuses(&downloader, &LinuxISODownloader::statusMessage);
    QSignalSpy resolved(&downloader, &LinuxISODownloader::releaseResolved);
    const QString save = dir.filePath(QStringLiteral("ventoy-a.zip"));

    downloader.startDownload(QString::fromLatin1(kVentoyWindows), save);
    QCOMPARE(downloader.currentPhase(), Phase::ResolvingVersion);
    QVERIFY(downloader.isDownloading());
    QTRY_VERIFY_WITH_TIMEOUT(complete.count() + errors.count() > 0, kEventuallyMs);
    QVERIFY2(errors.isEmpty(), qPrintable(firstArguments(errors).join(QStringLiteral(" | "))));
    QCOMPARE(complete.first().at(0).toString(), save);
    QCOMPARE(complete.first().at(1).toLongLong(), payload.size());
    QCOMPARE(readAll(save), payload);
    QCOMPARE(downloader.currentPhase(), Phase::Completed);
    QVERIFY(!downloader.isDownloading());
    const QList<Phase> seen = phasesOf(phases);
    QVERIFY(seen.contains(Phase::Downloading));
    QVERIFY(seen.contains(Phase::VerifyingChecksum));
    QCOMPARE(seen.last(), Phase::Completed);
    QCOMPARE(firstArguments(resolved), QStringList{QString::fromLatin1(kVentoyWindows)});
    QVERIFY(downloader.cachedRelease(QString::fromLatin1(kVentoyWindows)).has_value());
    bool half = false;
    for (const QList<QVariant>& args : std::as_const(progress)) {
        half = half || (args.at(0).toInt() == 50 && args.at(2).toString() == QStringLiteral("50%"));
    }
    QVERIFY2(half, "the half-way progress was not reported as 50%");
    QVERIFY(!speeds.isEmpty());
    QCOMPARE(speeds.first().first().toDouble(), 2.0);
    QVERIFY2(std::ranges::any_of(firstArguments(statuses),
                                 [](const QString& status) {
                                     return status.startsWith(QStringLiteral("Verified: "));
                                 }),
             qPrintable(firstArguments(statuses).join(QStringLiteral(" | "))));

    const int asked_before = asked->load();
    complete.clear();
    const QString again = dir.filePath(QStringLiteral("ventoy-b.zip"));
    downloader.startDownload(QString::fromLatin1(kVentoyWindows), again);
    QCOMPARE(downloader.currentPhase(), Phase::Downloading);
    QTRY_COMPARE_WITH_TIMEOUT(complete.count(), 1, kEventuallyMs);
    QCOMPARE(readAll(again), payload);
    QCOMPARE(asked->load(), asked_before);
}

void LinuxISODownloaderTests::aReleaseThatCannotBeFoundFailsTheDownload() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto asked = std::make_shared<std::atomic<int>>(0);
    const auto reset = standInsReset();
    LinuxISODownloader::setStandInsForTesting(
        LinuxISODownloader::StandIns{.fetcher =
                                         [asked](const QUrl& /*url*/) {
                                             ++*asked;
                                             return notFound();
                                         },
                                     .transfer = deliver(QByteArray("never fetched"))});
    LinuxISODownloader downloader;
    QSignalSpy errors(&downloader, &LinuxISODownloader::downloadError);
    QSignalSpy complete(&downloader, &LinuxISODownloader::downloadComplete);
    const QString save = dir.filePath(QStringLiteral("ventoy.zip"));
    downloader.startDownload(QString::fromLatin1(kVentoyWindows), save);
    QTRY_COMPARE_WITH_TIMEOUT(errors.count(), 1, kEventuallyMs);
    QVERIFY(!errors.first().first().toString().isEmpty());
    QCOMPARE(complete.count(), 0);
    QCOMPARE(downloader.currentPhase(), Phase::Failed);
    QVERIFY(!QFile::exists(save));
    QVERIFY(asked->load() > 0);
}

// While a download runs, a second one is refused. A cancel ends it at once for the panel; what the
// stopped task still reports is ignored, and its partial files are removed from the work folder.
void LinuxISODownloaderTests::aCancelledDownloadIsLeftAndWhatItStillSaysIsIgnored() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QByteArray payload(64 * 1024, 'c');
    const auto started = std::make_shared<std::atomic<bool>>(false);
    const auto ended = std::make_shared<std::atomic<bool>>(false);
    const auto work = std::make_shared<QString>();
    const auto work_mutex = std::make_shared<QMutex>();
    const sak::image_catalog::Transfer waits =
        [started, ended, work, work_mutex](const sak::image_catalog::TransferAttempt& attempt,
                                           const sak::image_catalog::TransferProgressFn&) {
            {
                const QMutexLocker lock(work_mutex.get());
                *work = attempt.directory;
            }
            started->store(true);
            constexpr int kStepMs = 10;
            constexpr int kMostMs = 30'000;
            for (int waited = 0; waited < kMostMs && !(attempt.cancelled && attempt.cancelled());
                 waited += kStepMs) {
                QThread::msleep(kStepMs);
            }
            sak::image_catalog::TransferOutcome outcome;
            outcome.cancelled = attempt.cancelled && attempt.cancelled();
            outcome.error = QStringLiteral("stopped by the test");
            ended->store(true);
            return outcome;
        };
    const auto asked = std::make_shared<std::atomic<int>>(0);
    const auto reset = standInsReset();
    LinuxISODownloader::setStandInsForTesting(LinuxISODownloader::StandIns{
        .fetcher = ventoyWeb(checksumsFor(payload), asked), .transfer = waits});
    LinuxISODownloader downloader;
    QSignalSpy errors(&downloader, &LinuxISODownloader::downloadError);
    QSignalSpy complete(&downloader, &LinuxISODownloader::downloadComplete);
    QSignalSpy statuses(&downloader, &LinuxISODownloader::statusMessage);
    const QString save = dir.filePath(QStringLiteral("ventoy.zip"));

    downloader.startDownload(QString::fromLatin1(kVentoyWindows), save);
    QTRY_VERIFY_WITH_TIMEOUT(started->load(), kEventuallyMs);
    QTRY_COMPARE_WITH_TIMEOUT(downloader.currentPhase(), Phase::Downloading, kEventuallyMs);
    downloader.startDownload(QString::fromLatin1(kVentoyWindows),
                             dir.filePath(QStringLiteral("other.zip")));
    QCOMPARE(firstArguments(errors),
             QStringList{QStringLiteral("A download is already in progress")});

    downloader.cancel();
    QCOMPARE(downloader.currentPhase(), Phase::Idle);
    QVERIFY(!downloader.isDownloading());
    QVERIFY(firstArguments(statuses).contains(
        QStringLiteral("Download canceled. Its partial files are being removed from S.A.K.'s "
                       "work folder.")));
    QTRY_VERIFY_WITH_TIMEOUT(ended->load(), kEventuallyMs);
    QString work_folder;
    {
        const QMutexLocker lock(work_mutex.get());
        work_folder = *work;
    }
    QVERIFY(!work_folder.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(work_folder), kEventuallyMs);
    QTest::qWait(200);  // the stopped task's last report, which must change nothing
    QCOMPARE(errors.count(), 1);
    QCOMPARE(complete.count(), 0);
    QCOMPARE(downloader.currentPhase(), Phase::Idle);
    QVERIFY(!QFile::exists(save));
}

QTEST_GUILESS_MAIN(LinuxISODownloaderTests)
#include "test_linux_iso_downloader.moc"
