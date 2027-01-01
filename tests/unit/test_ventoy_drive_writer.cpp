// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ventoy_drive_writer.cpp
/// @brief "Add to a Ventoy drive" without a drive: Ventoy2Disk's command line (never
///        /NOUSBCheck), its verdict files, the unpacked package's layout, the SHA-256 record that
///        is checked again right before Ventoy2Disk starts, and what the drive's volume labels say.
///        The run on a real USB stick is the live flash test (tests/README.md).

#include "sak/file_explorer_archive_service.h"
#include "sak/image_download_pipeline.h"
#include "sak/image_release_resolver.h"
#include "sak/logger.h"
#include "sak/process_runner.h"
#include "sak/target_disk_guard.h"
#include "sak/ventoy_drive_writer.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

using sak::VentoyDriveWriter;

namespace {

bool writeText(const QString& path, const QByteArray& text) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
}

/// A ventoy-1.1.18 folder as Ventoy's Windows zip unpacks.
QString fakePackage(const QTemporaryDir& dir) {
    const QString folder = dir.filePath(QStringLiteral("ventoy-1.1.18"));
    writeText(folder + QStringLiteral("/Ventoy2Disk.exe"), "MZ program");
    writeText(folder + QStringLiteral("/boot/boot.img"), "boot sector");
    writeText(folder + QStringLiteral("/ventoy/ventoy.disk.img.xz"), "partition image");
    writeText(folder + QStringLiteral("/altexe/Ventoy2Disk_X64.exe"), "MZ x64");
    return folder;
}

// -- A whole run, with stand-ins for the network, the disk check and the drive --------------------
//
// The suite compiles the writer with SAK_CORE_TEST_HOOKS: its release lookup reads the recorded
// GitHub listing, its download writes the package a test built, Get-Disk and Ventoy2Disk.exe are
// answered by the process fault injector (nothing is started), and the drive is a folder of the
// test's. What runs is the writer's own code: the checks, the unpack and its SHA-256 record, the
// Ventoy2Disk verdict, and the read-back copy.

constexpr auto kDisk = "7";
constexpr auto kListingUrl = "https://api.github.com/repos/ventoy/Ventoy/releases/latest";
constexpr auto kChecksumUrl =
    "https://github.com/ventoy/Ventoy/releases/download/v1.1.18/sha256.txt";
constexpr auto kPackageUrl =
    "https://github.com/ventoy/Ventoy/releases/download/v1.1.18/ventoy-1.1.18-windows.zip";
constexpr auto kPackageName = "ventoy-1.1.18-windows.zip";
constexpr auto kEfiVolume = "\\\\?\\Volume{5a7e0001-0000-0000-0000-000000000001}";
constexpr auto kDataVolume = "\\\\?\\Volume{5a7e0001-0000-0000-0000-000000000002}";
constexpr auto kUniqueId = "USBSTOR\\STAND-IN&0001";
constexpr int kImageBytes = 256 * 1024;

QByteArray readAll(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// Ventoy's Windows zip as a test builds it: one ventoy-1.1.18 folder, complete unless
/// @p without_boot_image. Its bytes, or empty when it could not be made.
QByteArray ventoyZip(bool without_boot_image = false) {
    QTemporaryDir dir;
    if (!dir.isValid()) {
        return {};
    }
    const QString folder = fakePackage(dir);
    if (without_boot_image && !QFile::remove(folder + QStringLiteral("/boot/boot.img"))) {
        return {};
    }
    const QString zip = dir.filePath(QString::fromLatin1(kPackageName));
    const auto made = sak::FileExplorerArchiveService::compressToZip(zip, {folder});
    return made.ok ? readAll(zip) : QByteArray();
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

/// The web the release lookup reads: GitHub's recorded latest-release listing, and a sha256.txt
/// naming @p package's SHA-256 for the Windows zip. Every other address is not found.
sak::image_catalog::Fetcher recordedWeb(const QByteArray& package, QStringList* asked) {
    const QByteArray digest = QCryptographicHash::hash(package, QCryptographicHash::Sha256).toHex();
    return [digest, asked](const QUrl& url) {
        asked->append(url.toString());
        if (url.toString() == QLatin1String(kListingUrl)) {
            return answered(readAll(QStringLiteral(SAK_IMAGE_CATALOG_FIXTURES) +
                                    QStringLiteral("/listings/gh-ventoy.json")));
        }
        if (url.toString() == QLatin1String(kChecksumUrl)) {
            return answered(digest + "  " + kPackageName + "\n");
        }
        return notFound();
    };
}

/// What the stand-in drive holds and what was asked of it.
struct StandInDrive {
    QString root;             ///< The folder that is the Ventoy partition's drive letter
    bool has_ventoy{false};   ///< The VTOYEFI and Ventoy volumes are there
    bool data_volume{true};   ///< With has_ventoy: the "Ventoy" volume is there
    bool drive_letter{true};  ///< The data volume has a drive letter
    int volume_reads{0};
};

/// What the process fault injector answers, and what it was asked.
struct StandInProcesses {
    QStringList probe_ids{QString::fromLatin1(kUniqueId)};  ///< UniqueId per probe; last repeats
    bool system_disk{false};
    QByteArray ventoy_done{"0"};                            ///< The cli_done.txt Ventoy2Disk leaves
    QByteArray ventoy_log;                                  ///< The cli_log.txt it leaves
    bool ventoy_cancelled{false};
    std::function<void()> while_ventoy_runs;
    int probes{0};
    QStringList ventoy_args;
    QString ventoy_folder;
    QStringList others;  ///< Anything else asked to start (refused)
};

sak::ProcessResult answerProbe(StandInProcesses* processes) {
    const QString id = processes->probe_ids.value(
        qMin<qsizetype>(processes->probes, processes->probe_ids.size() - 1));
    ++processes->probes;
    const QString flag = processes->system_disk ? QStringLiteral("True") : QStringLiteral("False");
    sak::ProcessResult result;
    result.exit_code = 0;
    result.std_out = QStringLiteral("%1|%1|False|16008609792|%2").arg(flag, id);
    return result;
}

sak::ProcessResult answerVentoy2Disk(StandInProcesses* processes,
                                     StandInDrive* drive,
                                     const QString& program,
                                     const QStringList& args) {
    processes->ventoy_args = args;
    processes->ventoy_folder = QFileInfo(program).absolutePath();
    if (processes->while_ventoy_runs) {
        processes->while_ventoy_runs();
    }
    sak::ProcessResult result;
    if (processes->ventoy_cancelled) {
        result.cancelled = true;
        return result;
    }
    writeText(processes->ventoy_folder + QStringLiteral("/cli_done.txt"), processes->ventoy_done);
    if (!processes->ventoy_log.isEmpty()) {
        writeText(processes->ventoy_folder + QStringLiteral("/cli_log.txt"), processes->ventoy_log);
    }
    drive->has_ventoy = processes->ventoy_done == "0";
    result.exit_code = 0;
    return result;
}

std::optional<sak::ProcessResult> answer(StandInProcesses* processes,
                                         StandInDrive* drive,
                                         const QString& program,
                                         const QStringList& args) {
    if (program.endsWith(QStringLiteral("powershell.exe"), Qt::CaseInsensitive) &&
        args.join(QLatin1Char(' '))
            .contains(QStringLiteral("Get-Disk -Number %1").arg(QString::fromLatin1(kDisk)))) {
        return answerProbe(processes);
    }
    if (QFileInfo(program).fileName() == QStringLiteral("Ventoy2Disk.exe")) {
        return answerVentoy2Disk(processes, drive, program, args);
    }
    processes->others.append(program);
    sak::ProcessResult refused;
    refused.std_err = QStringLiteral("not started by this test");
    return refused;
}

/// A download that never happens: it fails at once, saying so.
sak::image_catalog::Transfer refusedTransfer() {
    return [](const sak::image_catalog::TransferAttempt& /*attempt*/,
              const sak::image_catalog::TransferProgressFn& /*progress*/) {
        sak::image_catalog::TransferOutcome outcome;
        outcome.error = QStringLiteral("this test downloads nothing");
        return outcome;
    };
}

/// The writer's stand-ins: @p drive's volumes and drive letter, the data folder @p data_root, the
/// web @p web, and (when given) the package download @p transfer.
sak::VentoyDriveWriter::StandIns standIns(StandInDrive* drive,
                                          const QString& data_root,
                                          sak::image_catalog::Fetcher web,
                                          sak::image_catalog::Transfer transfer = {}) {
    sak::VentoyDriveWriter::StandIns stand_ins;
    stand_ins.fetcher = std::move(web);
    // A test that expects no download still gets a transfer: one that refuses, so nothing can ever
    // reach the bundled aria2c and the network.
    stand_ins.transfer = transfer ? std::move(transfer) : refusedTransfer();
    stand_ins.data_root = data_root;
    stand_ins.volumes = [drive](int disk) {
        ++drive->volume_reads;
        QList<QPair<QString, QString>> volumes;
        if (disk != QString::fromLatin1(kDisk).toInt()) {
            return volumes;
        }
        if (!drive->has_ventoy) {
            volumes.append({QString::fromLatin1(kDataVolume), QStringLiteral("USB DISK")});
            return volumes;
        }
        volumes.append({QString::fromLatin1(kEfiVolume), QStringLiteral("VTOYEFI")});
        if (drive->data_volume) {
            volumes.append({QString::fromLatin1(kDataVolume), QStringLiteral("Ventoy")});
        }
        return volumes;
    };
    stand_ins.mount_point = [drive](const QString& volume) {
        return volume == QLatin1String(kDataVolume) && drive->drive_letter ? drive->root
                                                                           : QString();
    };
    return stand_ins;
}

/// One run of a writer, and what it said.
struct RunOutcome {
    QString placed;
    QString error;
    QStringList statuses;
    bool target_written{false};
};

RunOutcome runWriter(VentoyDriveWriter& writer, const sak::VentoyJob& job) {
    QSignalSpy completed(&writer, &VentoyDriveWriter::completed);
    QSignalSpy failed(&writer, &VentoyDriveWriter::failed);
    QSignalSpy statuses(&writer, &VentoyDriveWriter::statusChanged);
    writer.run(job);
    RunOutcome outcome;
    if (!completed.isEmpty()) {
        outcome.placed = completed.first().first().toString();
    }
    if (!failed.isEmpty()) {
        outcome.error = failed.first().first().toString();
    }
    for (const QList<QVariant>& status : std::as_const(statuses)) {
        outcome.statuses.append(status.first().toString());
    }
    outcome.target_written = writer.targetWasWritten();
    return outcome;
}

/// A test's folders (the data folder, the drive, the image to add) and its stand-ins' state.
struct Rig {
    QTemporaryDir dir;
    QString data_root{dir.filePath(QStringLiteral("data"))};
    QString drive_root{dir.filePath(QStringLiteral("drive"))};
    QString image{dir.filePath(QStringLiteral("source/HBCD_PE_x64-v1.0.8.iso"))};
    QByteArray image_bytes;
    StandInDrive drive;
    StandInProcesses processes;
    QStringList asked;  ///< What the release lookup fetched

    /// True when the folders and the image are there.
    bool ready() {
        image_bytes.resize(kImageBytes);
        for (int i = 0; i < kImageBytes; ++i) {
            image_bytes[i] = static_cast<char>((i * 7) & 0xFF);
        }
        drive.root = drive_root;
        return dir.isValid() && QDir().mkpath(drive_root) && writeText(image, image_bytes);
    }

    /// Put @p package where the writer keeps Ventoy (data\tools\ventoy), as an earlier run left it.
    [[nodiscard]] bool savePackage(const QByteArray& package) const {
        return !package.isEmpty() && writeText(savedPackagePath(), package);
    }

    [[nodiscard]] QString savedPackagePath() const {
        return data_root + QStringLiteral("/tools/ventoy/") + QString::fromLatin1(kPackageName);
    }

    [[nodiscard]] sak::VentoyJob job(bool may_install) const {
        return {image, QString::fromLatin1(kDisk), may_install};
    }

    [[nodiscard]] QString placedPath() const {
        return QDir::toNativeSeparators(drive_root + QStringLiteral("/HBCD_PE_x64-v1.0.8.iso"));
    }

    /// The writer's stand-ins over this rig, serving @p package's checksum.
    void standIn(const QByteArray& package, sak::image_catalog::Transfer transfer = {}) {
        VentoyDriveWriter::setStandInsForTesting(
            standIns(&drive, data_root, recordedWeb(package, &asked), std::move(transfer)));
    }
};

/// Arms the process fault injector over @p rig, and clears the writer's stand-ins when it goes.
class Armed {
public:
    explicit Armed(Rig& rig)
        : m_injector([&rig](const QString& program, const QStringList& args) {
            return answer(&rig.processes, &rig.drive, program, args);
        }) {}
    ~Armed() { VentoyDriveWriter::setStandInsForTesting(std::nullopt); }
    Armed(const Armed&) = delete;
    Armed& operator=(const Armed&) = delete;
    Armed(Armed&&) = delete;
    Armed& operator=(Armed&&) = delete;

private:
    sak::ScopedProcessFaultInjector m_injector;
};

/// Every log entry from now on, appended to the string the case reads afterwards.
class MemoryLogSink final : public sak::LogSink {
public:
    explicit MemoryLogSink(std::shared_ptr<std::string> text) : m_text(std::move(text)) {}
    [[nodiscard]] bool write(std::string_view entry) override {
        m_text->append(entry);
        return true;
    }
    [[nodiscard]] bool rotate() override { return true; }
    [[nodiscard]] std::filesystem::path location() const override { return "memory"; }

private:
    std::shared_ptr<std::string> m_text;
};

/// A sink that keeps nothing: where the log goes when a case's capture ends.
class DiscardLogSink final : public sak::LogSink {
public:
    [[nodiscard]] bool write(std::string_view /*entry*/) override { return true; }
    [[nodiscard]] bool rotate() override { return true; }
    [[nodiscard]] std::filesystem::path location() const override { return "discarded"; }
};

/// The log, in memory, for one case. When the case ends the log is set back to a sink that keeps
/// nothing, so no later case writes into this case's text.
class LogCapture {
public:
    LogCapture()
        : m_ok(sak::logger::instance()
                   .initialize(std::make_unique<MemoryLogSink>(m_text))
                   .has_value()) {}
    ~LogCapture() { (void)sak::logger::instance().initialize(std::make_unique<DiscardLogSink>()); }
    LogCapture(const LogCapture&) = delete;
    LogCapture& operator=(const LogCapture&) = delete;
    LogCapture(LogCapture&&) = delete;
    LogCapture& operator=(LogCapture&&) = delete;

    /// True when the logger took the capture.
    [[nodiscard]] bool ok() const { return m_ok; }
    /// What was logged since the capture began.
    [[nodiscard]] QString text() const { return QString::fromStdString(*m_text); }

private:
    std::shared_ptr<std::string> m_text{std::make_shared<std::string>()};
    bool m_ok;
};

}  // namespace

class TestVentoyDriveWriter : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theCommandLineInstallsOnTheNamedDiskAndKeepsTheUsbCheck();
    void ventoysVerdictIsReadFromItsFiles();
    void thePackageMustHoldOneCompleteVentoyFolder();
    void aFileChangedAfterUnpackingStopsTheStart();
    void theDrivesLabelsSayWhetherItIsAVentoyDrive();
    void aJobWithoutADriveFailsBeforeTouchingAnything();
    void aDiskIdentifierIsRecordedOnlyAsItsHash();
    void aSavedPackageIsReusedOnlyWhileItMatchesTheDigest();
    void aMismatchedSavedPackageThatCannotBeRemovedIsRefused();
    void anExistingVentoyDriveGetsTheImageCopiedAndReadBack();
    void aVentoyDriveWithoutItsDataVolumeIsRefused();
    void aDriveThatIsNotVentoyIsErasedOnlyWhenConfirmed();
    void theSystemDiskIsRefusedBeforeItsVolumesAreRead();
    void aVentoyPartitionWithoutADriveLetterIsRefused();
    void makingAVentoyDriveRunsTheCheckedPackageThenCopiesTheImage();
    void aMissingPackageIsDownloadedAndAFailedVentoy2DiskIsReported();
    void aDiskThatChangedBeforeTheEraseIsNotErased();
    void aPackageWithoutItsBootImageIsNeverStarted();
    void aReleaseThatCannotBeLookedUpStopsBeforeTheDrive();
    void cancellingTheVentoyLookupSaysCanceled();
    void cancellingTheVentoyDownloadSaysCanceled();
    void cancellingVentoy2DiskSaysTheDriveMayNeedRedoing();
    void aPartitionWindowsNeverShowsIsReported();
};

// The certifiers and logs carry a disk's identifiers only as their SHA-256 (coordinator,
// 2026-11-17), the same value as the test lab's ConvertTo-HardwareIdHash.
void TestVentoyDriveWriter::aDiskIdentifierIsRecordedOnlyAsItsHash() {
    const QString abc =
        QStringLiteral("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    QCOMPARE(sak::target_disk::hashedIdentifier(QStringLiteral("abc")), abc);
    QCOMPARE(sak::target_disk::hashedIdentifier(QStringLiteral("  abc \t")), abc);
    QVERIFY(sak::target_disk::hashedIdentifier(QStringLiteral("   ")).isEmpty());
    QVERIFY(!sak::target_disk::hashedIdentifier(QStringLiteral("USBSTOR\\DISK&0"))
                 .contains(QStringLiteral("USBSTOR")));
}

void TestVentoyDriveWriter::theCommandLineInstallsOnTheNamedDiskAndKeepsTheUsbCheck() {
    const QStringList args = VentoyDriveWriter::installArguments(QStringLiteral("3"));
    QCOMPARE(args,
             QStringList({QStringLiteral("VTOYCLI"),
                          QStringLiteral("/I"),
                          QStringLiteral("/PhyDrive:3"),
                          QStringLiteral("/GPT")}));
    // Ventoy2Disk itself refuses a disk that is not USB unless told not to check: never told.
    for (const QString& arg : args) {
        QVERIFY2(!arg.contains(QStringLiteral("NOUSBCheck"), Qt::CaseInsensitive), qPrintable(arg));
    }
}

void TestVentoyDriveWriter::ventoysVerdictIsReadFromItsFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto nothing = VentoyDriveWriter::cliOutcome(dir.path());
    QVERIFY(!nothing);
    QVERIFY2(nothing.error().contains(QStringLiteral("no result")), qPrintable(nothing.error()));

    QVERIFY(writeText(dir.filePath(QStringLiteral("cli_done.txt")), "1\r\n"));
    QVERIFY(writeText(dir.filePath(QStringLiteral("cli_log.txt")),
                      "line one\r\nline two\r\nDisk is not USB type\r\n"));
    const auto failed = VentoyDriveWriter::cliOutcome(dir.path());
    QVERIFY(!failed);
    QVERIFY2(failed.error().contains(QStringLiteral("a failure")) &&
                 failed.error().contains(QStringLiteral("Disk is not USB type")),
             qPrintable(failed.error()));

    QVERIFY(writeText(dir.filePath(QStringLiteral("cli_done.txt")), "0\r\n"));
    QVERIFY(VentoyDriveWriter::cliOutcome(dir.path()));

    QVERIFY(!VentoyDriveWriter::cliPercent(dir.path()).has_value());
    QVERIFY(writeText(dir.filePath(QStringLiteral("cli_percent.txt")), "42"));
    QCOMPARE(VentoyDriveWriter::cliPercent(dir.path()), std::optional<int>(42));
    QVERIFY(writeText(dir.filePath(QStringLiteral("cli_percent.txt")), "142"));
    QVERIFY(!VentoyDriveWriter::cliPercent(dir.path()).has_value());
}

void TestVentoyDriveWriter::thePackageMustHoldOneCompleteVentoyFolder() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(!VentoyDriveWriter::programFolderIn(dir.path()));
    const QString folder = fakePackage(dir);
    const auto found = VentoyDriveWriter::programFolderIn(dir.path());
    QVERIFY2(found, qPrintable(found ? QString() : found.error()));
    QCOMPARE(QDir::cleanPath(*found), QDir::cleanPath(folder));

    QVERIFY(QFile::remove(folder + QStringLiteral("/boot/boot.img")));
    const auto incomplete = VentoyDriveWriter::programFolderIn(dir.path());
    QVERIFY(!incomplete);
    QVERIFY2(incomplete.error().contains(QStringLiteral("boot/boot.img")),
             qPrintable(incomplete.error()));

    QTemporaryDir two;
    QVERIFY(two.isValid());
    fakePackage(two);
    QVERIFY(QDir(two.path()).mkpath(QStringLiteral("ventoy-1.1.17")));
    QVERIFY(!VentoyDriveWriter::programFolderIn(two.path()));
}

void TestVentoyDriveWriter::aFileChangedAfterUnpackingStopsTheStart() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString folder = fakePackage(dir);
    const auto manifest = VentoyDriveWriter::manifestOf(folder);
    QVERIFY2(manifest, qPrintable(manifest ? QString() : manifest.error()));
    QCOMPARE(manifest->size(), 4);
    QVERIFY(manifest->contains(QStringLiteral("altexe/Ventoy2Disk_X64.exe")));
    QVERIFY(VentoyDriveWriter::matchesManifest(folder, *manifest));

    QVERIFY(writeText(folder + QStringLiteral("/altexe/Ventoy2Disk_X64.exe"), "MZ planted"));
    const auto changed = VentoyDriveWriter::matchesManifest(folder, *manifest);
    QVERIFY(!changed);
    QVERIFY2(changed.error().contains(QStringLiteral("altexe/Ventoy2Disk_X64.exe")),
             qPrintable(changed.error()));

    QVERIFY(writeText(folder + QStringLiteral("/altexe/Ventoy2Disk_X64.exe"), "MZ x64"));
    QVERIFY(VentoyDriveWriter::matchesManifest(folder, *manifest));
    QVERIFY(writeText(folder + QStringLiteral("/version.dll"), "MZ added"));
    const auto added = VentoyDriveWriter::matchesManifest(folder, *manifest);
    QVERIFY(!added);
    QVERIFY2(added.error().contains(QStringLiteral("version.dll")), qPrintable(added.error()));
    QVERIFY(!VentoyDriveWriter::matchesManifest(folder, {}));  // nothing recorded, nothing runs
}

void TestVentoyDriveWriter::theDrivesLabelsSayWhetherItIsAVentoyDrive() {
    const QString data = QStringLiteral("\\\\?\\Volume{1111}");
    const auto ventoy = VentoyDriveWriter::layoutOf(
        {{data, QStringLiteral("Ventoy")},
         {QStringLiteral("\\\\?\\Volume{2222}"), QStringLiteral("VTOYEFI")}});
    QVERIFY(ventoy.has_ventoy);
    QCOMPARE(ventoy.data_volume, data);

    const auto plain = VentoyDriveWriter::layoutOf({{data, QStringLiteral("USB DISK")}});
    QVERIFY(!plain.has_ventoy);
    QVERIFY(plain.data_volume.isEmpty());

    // A stick someone merely labeled "Ventoy" is not a Ventoy drive.
    QVERIFY(!VentoyDriveWriter::layoutOf({{data, QStringLiteral("Ventoy")}}).has_ventoy);
}

void TestVentoyDriveWriter::aJobWithoutADriveFailsBeforeTouchingAnything() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString image = dir.filePath(QStringLiteral("HBCD_PE_x64-v1.0.8.iso"));
    QVERIFY(writeText(image, "iso"));
    VentoyDriveWriter writer;
    QSignalSpy failed(&writer, &VentoyDriveWriter::failed);
    QSignalSpy completed(&writer, &VentoyDriveWriter::completed);
    for (const QString& disk : {QString(), QStringLiteral("1; format"), QStringLiteral("-1")}) {
        writer.run({image, disk, true});
    }
    QCOMPARE(completed.count(), 0);
    QCOMPARE(failed.count(), 3);
    QVERIFY(!writer.targetWasWritten());
    const QString said = failed.first().first().toString();
    QVERIFY2(said.contains(QStringLiteral("Nothing on the drive was changed")), qPrintable(said));
}

// The Ventoy package kept in data\tools\ventoy is used again only while it is the one Ventoy
// publishes; one that is not goes, and is fetched again.
void TestVentoyDriveWriter::aSavedPackageIsReusedOnlyWhileItMatchesTheDigest() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString package = dir.filePath(QStringLiteral("ventoy-1.1.18-windows.zip"));
    const QByteArray published("the package Ventoy published");
    const QByteArray digest = QCryptographicHash::hash(published, QCryptographicHash::Sha256);

    const auto none = VentoyDriveWriter::checkSavedPackage(package, digest, {});
    QVERIFY(none.has_value());
    QVERIFY(!none->has_value());

    QVERIFY(writeText(package, published));
    const auto reused = VentoyDriveWriter::checkSavedPackage(package, digest, {});
    QVERIFY(reused.has_value());
    QCOMPARE(reused->value_or(QString()), package);

    QVERIFY(writeText(package, "not what Ventoy published"));
    const auto fetched_again = VentoyDriveWriter::checkSavedPackage(package, digest, {});
    QVERIFY2(fetched_again.has_value(),
             fetched_again.has_value() ? "" : qPrintable(fetched_again.error()));
    QVERIFY(!fetched_again->has_value());
    QVERIFY2(!QFileInfo::exists(package), "a saved package that did not match was kept");
}

// A saved package that does not match and cannot be removed is refused before any download: the
// result of the removal used to be dropped, and the download then failed to place its file over
// the old one, naming the wrong cause.
void TestVentoyDriveWriter::aMismatchedSavedPackageThatCannotBeRemovedIsRefused() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString package = dir.filePath(QStringLiteral("ventoy-1.1.18-windows.zip"));
    const QByteArray digest = QCryptographicHash::hash(QByteArray("the package Ventoy published"),
                                                       QCryptographicHash::Sha256);
    QVERIFY(writeText(package, "not what Ventoy published"));
    QFile held(package);  // Qt opens without FILE_SHARE_DELETE: the file cannot be removed
    QVERIFY(held.open(QIODevice::ReadOnly));

    const auto refused = VentoyDriveWriter::checkSavedPackage(package, digest, {});
    QVERIFY2(!refused.has_value(), "a package that could not be removed was treated as gone");
    QVERIFY2(refused.error().contains(QDir::toNativeSeparators(package)),
             qPrintable(refused.error()));
    QVERIFY2(refused.error().contains(QStringLiteral("could not be removed")),
             qPrintable(refused.error()));
    held.close();
    QVERIFY(QFileInfo::exists(package));
}

// An existing Ventoy drive is never erased: the image is copied onto its "Ventoy" volume and read
// back, and the copy is named by its drive letter. Nothing is fetched and Ventoy2Disk never starts.
void TestVentoyDriveWriter::anExistingVentoyDriveGetsTheImageCopiedAndReadBack() {
    Rig rig;
    QVERIFY(rig.ready());
    rig.drive.has_ventoy = true;
    const Armed armed(rig);
    rig.standIn({});
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(false));
    QVERIFY2(outcome.error.isEmpty(), qPrintable(outcome.error));
    QCOMPARE(outcome.placed, rig.placedPath());
    QCOMPARE(readAll(outcome.placed), rig.image_bytes);
    QVERIFY(!outcome.target_written);
    QCOMPARE(rig.processes.probes, 1);
    QVERIFY(rig.processes.ventoy_args.isEmpty());
    QVERIFY(rig.processes.others.isEmpty());
    QVERIFY(rig.asked.isEmpty());
    QVERIFY2(outcome.statuses.contains(QStringLiteral("Reading the image (SHA-256)...")),
             qPrintable(outcome.statuses.join(QStringLiteral(" | "))));
}

void TestVentoyDriveWriter::aVentoyDriveWithoutItsDataVolumeIsRefused() {
    Rig rig;
    QVERIFY(rig.ready());
    rig.drive.has_ventoy = true;
    rig.drive.data_volume = false;
    const Armed armed(rig);
    rig.standIn({});
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QVERIFY(outcome.placed.isEmpty());
    QCOMPARE(outcome.error,
             QStringLiteral("Disk 7 has Ventoy, but Windows shows no volume labeled \"Ventoy\" on "
                            "it to copy the image to. Nothing on the drive was changed."));
    QVERIFY(rig.processes.ventoy_args.isEmpty());
}

// A drive without Ventoy is erased only when the technician confirmed it; unconfirmed, nothing is
// fetched and Ventoy2Disk is never started.
void TestVentoyDriveWriter::aDriveThatIsNotVentoyIsErasedOnlyWhenConfirmed() {
    Rig rig;
    QVERIFY(rig.ready());
    const Armed armed(rig);
    rig.standIn({});
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(false));
    QCOMPARE(outcome.error,
             QStringLiteral("Disk 7 is not a Ventoy drive, and erasing it to make one was not "
                            "confirmed. Nothing on the drive was changed."));
    QVERIFY(rig.asked.isEmpty());
    QVERIFY(rig.processes.ventoy_args.isEmpty());
    QVERIFY(!outcome.target_written);
}

// The disk check comes first: the PC's own boot or system disk is refused before anything else
// about it is read.
void TestVentoyDriveWriter::theSystemDiskIsRefusedBeforeItsVolumesAreRead() {
    Rig rig;
    QVERIFY(rig.ready());
    rig.processes.system_disk = true;
    const Armed armed(rig);
    rig.standIn({});
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QVERIFY2(outcome.error.startsWith(QStringLiteral("Refusing to erase disk 7")),
             qPrintable(outcome.error));
    QCOMPARE(rig.drive.volume_reads, 0);
    QVERIFY(rig.processes.ventoy_args.isEmpty());
    QVERIFY(rig.asked.isEmpty());
}

void TestVentoyDriveWriter::aVentoyPartitionWithoutADriveLetterIsRefused() {
    Rig rig;
    QVERIFY(rig.ready());
    rig.drive.has_ventoy = true;
    rig.drive.drive_letter = false;
    const Armed armed(rig);
    rig.standIn({});
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(false));
    QCOMPARE(outcome.error,
             QStringLiteral("The Ventoy partition has no drive letter to copy the image to. "
                            "Nothing on the drive was changed."));
    QVERIFY(QDir(rig.drive_root).isEmpty());
}

// Making a Ventoy drive: the saved package is used while it is the one Ventoy published, it is
// unpacked into this run's own folder and its files' SHA-256 recorded, the disk is checked again,
// Ventoy2Disk runs on that disk with the USB check kept, the new "Ventoy" volume is waited for, and
// the image is copied onto it and read back. The unpacked program is removed afterwards.
void TestVentoyDriveWriter::makingAVentoyDriveRunsTheCheckedPackageThenCopiesTheImage() {
    Rig rig;
    QVERIFY(rig.ready());
    const QByteArray package = ventoyZip();
    QVERIFY(rig.savePackage(package));
    const Armed armed(rig);
    rig.standIn(package);
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QVERIFY2(outcome.error.isEmpty(), qPrintable(outcome.error));
    QCOMPARE(outcome.placed, rig.placedPath());
    QCOMPARE(readAll(outcome.placed), rig.image_bytes);
    QVERIFY(outcome.target_written);
    QCOMPARE(rig.processes.probes, 2);  // the check, and again right before the erase
    QCOMPARE(rig.processes.ventoy_args, VentoyDriveWriter::installArguments(QStringLiteral("7")));
    QCOMPARE(QFileInfo(rig.processes.ventoy_folder).fileName(), QStringLiteral("ventoy-1.1.18"));
    QVERIFY2(!QFileInfo::exists(QFileInfo(rig.processes.ventoy_folder).absolutePath()),
             "the unpacked program's work folder was left behind");
    QVERIFY(rig.processes.others.isEmpty());
    QVERIFY(rig.asked.contains(QString::fromLatin1(kChecksumUrl)));
    QVERIFY2(outcome.statuses.contains(
                 QStringLiteral("Making disk 7 a Ventoy drive (ventoy-1.1.18)...")),
             qPrintable(outcome.statuses.join(QStringLiteral(" | "))));
    QCOMPARE(readAll(rig.savedPackagePath()), package);
}

// With no saved package, the one Ventoy published is downloaded, checked against its SHA-256 and
// kept in data\tools\ventoy. When Ventoy2Disk then reports a failure, the end of its own log is
// shown, and the technician is told the drive may need to be made a Ventoy drive again.
void TestVentoyDriveWriter::aMissingPackageIsDownloadedAndAFailedVentoy2DiskIsReported() {
    Rig rig;
    QVERIFY(rig.ready());
    const QByteArray package = ventoyZip();
    QVERIFY(!package.isEmpty());
    rig.processes.ventoy_done = "1";
    rig.processes.ventoy_log = "Ventoy2Disk start\r\nWrite disk failed\r\nDisk is busy\r\n";
    QStringList transferred;
    const sak::image_catalog::Transfer transfer =
        [&package, &transferred](const sak::image_catalog::TransferAttempt& attempt,
                                 const sak::image_catalog::TransferProgressFn& /*progress*/) {
            transferred.append(attempt.url);
            sak::image_catalog::TransferOutcome outcome;
            outcome.ok = writeText(QDir(attempt.directory).filePath(attempt.file_name), package);
            return outcome;
        };
    const Armed armed(rig);
    rig.standIn(package, transfer);
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QCOMPARE(transferred, QStringList{QString::fromLatin1(kPackageUrl)});
    QCOMPARE(readAll(rig.savedPackagePath()), package);
    QVERIFY(outcome.placed.isEmpty());
    QCOMPARE(outcome.error,
             QStringLiteral("Ventoy2Disk reported a failure. Its log ends: Ventoy2Disk start | "
                            "Write disk failed | Disk is busy Ventoy2Disk had started, so the "
                            "drive may need to be made a Ventoy drive again."));
    QVERIFY(outcome.target_written);
    QVERIFY(QDir(rig.drive_root).isEmpty());
}

// A hot-plug between the check and the erase can renumber disks: when the number no longer names
// the disk that was checked, Ventoy2Disk is not started and nothing is erased.
void TestVentoyDriveWriter::aDiskThatChangedBeforeTheEraseIsNotErased() {
    Rig rig;
    QVERIFY(rig.ready());
    const QByteArray package = ventoyZip();
    QVERIFY(rig.savePackage(package));
    rig.processes.probe_ids = {QString::fromLatin1(kUniqueId),
                               QStringLiteral("USBSTOR\\ANOTHER-STICK&0002")};
    const Armed armed(rig);
    rig.standIn(package);
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QVERIFY2(outcome.error.contains(QStringLiteral("identity changed since the safety check")),
             qPrintable(outcome.error));
    QVERIFY2(outcome.error.endsWith(QStringLiteral(" Nothing on the drive was changed.")),
             qPrintable(outcome.error));
    QCOMPARE(rig.processes.probes, 2);
    QVERIFY(rig.processes.ventoy_args.isEmpty());
    QVERIFY(!outcome.target_written);
}

// A package whose ventoy folder lacks the boot image is refused after the unpack, before the disk
// is checked again, and Ventoy2Disk is never started.
void TestVentoyDriveWriter::aPackageWithoutItsBootImageIsNeverStarted() {
    Rig rig;
    QVERIFY(rig.ready());
    const QByteArray package = ventoyZip(true);
    QVERIFY(rig.savePackage(package));
    const Armed armed(rig);
    rig.standIn(package);
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QCOMPARE(outcome.error,
             QStringLiteral("The Ventoy package has no boot/boot.img. Nothing on the drive was "
                            "changed."));
    QCOMPARE(rig.processes.probes, 1);
    QVERIFY(rig.processes.ventoy_args.isEmpty());
}

// When Ventoy for Windows cannot be looked up, the run stops before the drive is erased, and says
// what the lookup said.
void TestVentoyDriveWriter::aReleaseThatCannotBeLookedUpStopsBeforeTheDrive() {
    Rig rig;
    QVERIFY(rig.ready());
    const Armed armed(rig);
    QStringList* const asked = &rig.asked;
    VentoyDriveWriter::setStandInsForTesting(
        standIns(&rig.drive, rig.data_root, [asked](const QUrl& url) {
            asked->append(url.toString());
            return notFound();
        }));
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QVERIFY2(outcome.error.startsWith(QStringLiteral("Could not look up Ventoy for Windows: ")),
             qPrintable(outcome.error));
    QVERIFY(!rig.asked.isEmpty());
    QVERIFY(rig.processes.ventoy_args.isEmpty());
    QVERIFY(!outcome.target_written);
}

// A cancel while Ventoy for Windows is looked up ends the run as canceled, on screen and in the
// log, in US English: not as a failed lookup that repeats the lookup's own word for the stop. The
// drive is not touched.
void TestVentoyDriveWriter::cancellingTheVentoyLookupSaysCanceled() {
    Rig rig;
    QVERIFY(rig.ready());
    const LogCapture log;
    QVERIFY(log.ok());
    const Armed armed(rig);
    VentoyDriveWriter writer;
    QStringList* const asked = &rig.asked;
    VentoyDriveWriter::setStandInsForTesting(
        standIns(&rig.drive, rig.data_root, [asked, &writer](const QUrl& url) {
            asked->append(url.toString());
            writer.cancel();
            return notFound();
        }));
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QCOMPARE(outcome.error, QStringLiteral("Canceled. Nothing on the drive was changed."));
    const QString logged = log.text();
    QVERIFY2(logged.contains(QStringLiteral("Add to a Ventoy drive failed: Canceled.")),
             qPrintable(logged));
    QVERIFY2(!logged.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive),
             qPrintable(logged));
    QVERIFY(!rig.asked.isEmpty());
    QVERIFY(rig.processes.ventoy_args.isEmpty());
    QVERIFY(!outcome.target_written);
    QVERIFY(QDir(rig.drive_root).isEmpty());
}

// A cancel while Ventoy for Windows downloads ends the run as canceled, on screen and in the log,
// in US English, whatever word the download used for the stop. No package is kept and the drive
// is not touched.
void TestVentoyDriveWriter::cancellingTheVentoyDownloadSaysCanceled() {
    Rig rig;
    QVERIFY(rig.ready());
    const QByteArray package = ventoyZip();
    QVERIFY(!package.isEmpty());
    const LogCapture log;
    QVERIFY(log.ok());
    VentoyDriveWriter writer;
    int transfers = 0;
    const sak::image_catalog::Transfer transfer =
        [&writer, &transfers](const sak::image_catalog::TransferAttempt& /*attempt*/,
                              const sak::image_catalog::TransferProgressFn& /*progress*/) {
            ++transfers;
            writer.cancel();
            sak::image_catalog::TransferOutcome outcome;
            outcome.cancelled = true;  // as the real transfer reports a stop it was asked for
            return outcome;
        };
    const Armed armed(rig);
    rig.standIn(package, transfer);
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QCOMPARE(transfers, 1);
    QCOMPARE(outcome.error, QStringLiteral("Canceled. Nothing on the drive was changed."));
    const QString logged = log.text();
    QVERIFY2(logged.contains(QStringLiteral("Add to a Ventoy drive failed: Canceled.")),
             qPrintable(logged));
    QVERIFY2(!logged.contains(QStringLiteral("cancelled"), Qt::CaseInsensitive),
             qPrintable(logged));
    QVERIFY(!QFileInfo::exists(rig.savedPackagePath()));
    QVERIFY(rig.processes.ventoy_args.isEmpty());
    QVERIFY(!outcome.target_written);
    QVERIFY(QDir(rig.drive_root).isEmpty());
}

void TestVentoyDriveWriter::cancellingVentoy2DiskSaysTheDriveMayNeedRedoing() {
    Rig rig;
    QVERIFY(rig.ready());
    const QByteArray package = ventoyZip();
    QVERIFY(rig.savePackage(package));
    rig.processes.ventoy_cancelled = true;
    const Armed armed(rig);
    rig.standIn(package);
    VentoyDriveWriter writer;
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QCOMPARE(outcome.error,
             QStringLiteral("Canceled. Ventoy2Disk had started, so the drive may need to be made "
                            "a Ventoy drive again."));
    QVERIFY(outcome.target_written);
}

// Ventoy2Disk finished, but Windows never showed the new "Ventoy" volume (the wait is canceled at
// once here rather than run for its 90 s): nothing is copied, and the run says so.
void TestVentoyDriveWriter::aPartitionWindowsNeverShowsIsReported() {
    Rig rig;
    QVERIFY(rig.ready());
    const QByteArray package = ventoyZip();
    QVERIFY(rig.savePackage(package));
    VentoyDriveWriter writer;
    rig.processes.while_ventoy_runs = [&writer, &rig] {
        rig.drive.data_volume = false;
        writer.cancel();
    };
    const Armed armed(rig);
    rig.standIn(package);
    const RunOutcome outcome = runWriter(writer, rig.job(true));
    QCOMPARE(outcome.error,
             QStringLiteral("Ventoy2Disk finished, but Windows did not show the Ventoy partition "
                            "of disk 7. Ventoy2Disk had started, so the drive may need to be made "
                            "a Ventoy drive again."));
    QVERIFY(QDir(rig.drive_root).isEmpty());
}

QTEST_GUILESS_MAIN(TestVentoyDriveWriter)
#include "test_ventoy_drive_writer.moc"
