// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file image_download_pipeline.cpp
/// @brief Mirror failover, resume, verification, unpacking and placement of a downloaded image.

#include "sak/image_download_pipeline.h"

#include "sak/format_utils.h"
#include "sak/logger.h"
#include "sak/no_follow_fs.h"
#include "sak/zip_member_extractor.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>

#include <algorithm>
#include <memory>

namespace sak::image_catalog {

namespace {

constexpr qint64 kHashChunkBytes = 8LL * 1024 * 1024;
// Each wait between mirrors is this many times the one before.
constexpr int kBackoffGrowth = 2;
// Room kept free beyond the image itself, so a download never fills a drive to its last byte.
constexpr qint64 kFreeSpaceMarginBytes = 512LL * 1024 * 1024;
// A zipped image needs room for the archive and the unpacked image at once; vendors' archives
// unpack to at most about seven times their size (ChromeOS Flex: 1.38 GB to 9.5 GB).
constexpr qint64 kUnpackedSizeFactor = 8;

QString hostOf(const QString& url) {
    const QString host = QUrl(url).host();
    return host.isEmpty() ? url : host;
}

void report(const PipelineCallbacks& callbacks, PipelineStage stage, const QString& text) {
    sak::logInfo("Image download: {}", text.toStdString());
    if (callbacks.status) {
        callbacks.status(stage, text);
    }
}

bool isCancelled(const PipelineCallbacks& callbacks) {
    return callbacks.cancelled && callbacks.cancelled();
}

std::optional<QCryptographicHash::Algorithm> hashAlgorithm(const QString& name) {
    const QString lower = name.toLower();
    if (lower == QStringLiteral("sha256")) {
        return QCryptographicHash::Sha256;
    }
    if (lower == QStringLiteral("sha512")) {
        return QCryptographicHash::Sha512;
    }
    if (lower == QStringLiteral("sha1")) {
        return QCryptographicHash::Sha1;
    }
    if (lower == QStringLiteral("md5")) {
        return QCryptographicHash::Md5;
    }
    return std::nullopt;
}

qint64 freeBytes(const PipelineCallbacks& callbacks, const QString& path) {
    if (callbacks.free_bytes) {
        return callbacks.free_bytes(path);
    }
    return QStorageInfo(path).bytesAvailable();
}

/// @p path, or the nearest folder above it that exists: a destination folder is made only when
/// the image is placed, and a volume is read from a path that is there.
QString nearestExistingFolder(const QString& path) {
    QFileInfo info(path);
    while (!info.exists() && !info.isRoot() && info.absolutePath() != info.absoluteFilePath()) {
        info = QFileInfo(info.absolutePath());
    }
    return info.absoluteFilePath();
}

std::expected<void, QString> checkRoom(const ResolvedRelease& release,
                                       const QString& work_directory,
                                       const QString& destination,
                                       const PipelineCallbacks& callbacks) {
    const QString destination_directory = nearestExistingFolder(destination);
    const qint64 image = std::max<qint64>(release.size_bytes, 0);
    const qint64 work_need = (release.member.isEmpty() ? image : image * kUnpackedSizeFactor) +
                             kFreeSpaceMarginBytes;
    const qint64 work_free = freeBytes(callbacks, work_directory);
    if (work_free < work_need) {
        return std::unexpected(QStringLiteral("There is not enough free space for the download "
                                              "in %1: it needs about %2, and %3 is free.")
                                   .arg(QDir::toNativeSeparators(work_directory),
                                        sak::formatBytes(work_need),
                                        sak::formatBytes(work_free)));
    }
    const bool same_volume = QStorageInfo(work_directory).rootPath() ==
                             QStorageInfo(destination_directory).rootPath();
    const qint64 destination_free = freeBytes(callbacks, destination_directory);
    if (!same_volume && destination_free < image + kFreeSpaceMarginBytes) {
        return std::unexpected(QStringLiteral("There is not enough free space in %1 for the image "
                                              "(about %2; %3 is free).")
                                   .arg(QDir::toNativeSeparators(destination_directory),
                                        sak::formatBytes(image + kFreeSpaceMarginBytes),
                                        sak::formatBytes(destination_free)));
    }
    return {};
}

/// The proof of one file: its digest under the vendor's algorithm, its SHA-256 (for placing a
/// copy), and the vendor's signature over it when there is one.
struct FileProof {
    QByteArray sha256;
    qint64 size{0};
};

std::expected<FileProof, QString> proveFile(const QString& path,
                                            const QString& algorithm,
                                            const QString& expected_hex,
                                            openpgp::DetachedSignatureCheck* signature,
                                            const PipelineCallbacks& callbacks) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("could not read the downloaded file"));
    }
    const auto vendor_algorithm = hashAlgorithm(algorithm);
    QCryptographicHash vendor(vendor_algorithm.value_or(QCryptographicHash::Sha256));
    QCryptographicHash sha256(QCryptographicHash::Sha256);
    FileProof proof;
    const qint64 total = file.size();
    while (!file.atEnd()) {
        if (isCancelled(callbacks)) {
            return std::unexpected(QStringLiteral("cancelled"));
        }
        const QByteArray chunk = file.read(kHashChunkBytes);
        if (chunk.isEmpty()) {
            return std::unexpected(QStringLiteral("the downloaded file could not be read"));
        }
        vendor.addData(chunk);
        sha256.addData(chunk);
        if (signature != nullptr) {
            signature->addData(chunk);
        }
        proof.size += chunk.size();
        if (callbacks.progress) {
            callbacks.progress({.done = proof.size, .total = total, .bytes_per_second = 0});
        }
    }
    if (vendor_algorithm && !expected_hex.isEmpty()) {
        const QString actual = QString::fromLatin1(vendor.result().toHex());
        if (actual != expected_hex) {
            return std::unexpected(
                QStringLiteral("the file's %1 is %2, but the vendor publishes %3")
                    .arg(algorithm.toUpper(), actual, expected_hex));
        }
    }
    proof.sha256 = sha256.result();
    return proof;
}

std::expected<FileProof, QString> verifyDownload(const Catalog& catalog,
                                                 const ResolvedRelease& release,
                                                 const QString& path,
                                                 const PipelineCallbacks& callbacks) {
    std::optional<openpgp::DetachedSignatureCheck> signature;
    if (!release.image_signature.isEmpty()) {
        auto check = openpgp::DetachedSignatureCheck::create(
            release.image_signature, certificatesFor(catalog, release.image_signature_keys));
        if (!check) {
            return std::unexpected(check.error());
        }
        signature = std::move(*check);
    }
    auto proof = proveFile(path,
                           release.checksum_algorithm,
                           release.expected_digest,
                           signature ? &*signature : nullptr,
                           callbacks);
    if (!proof || !signature) {
        return proof;
    }
    const auto signed_by = signature->finish(callbacks.clock ? callbacks.clock()
                                                             : QDateTime::currentDateTimeUtc());
    if (!signed_by) {
        return std::unexpected(QStringLiteral("the vendor's signature over the image does not "
                                              "verify: %1")
                                   .arg(signed_by.error()));
    }
    return proof;
}

void discard(const QString& path) {
    for (const QString& name : {path, path + QStringLiteral(".aria2")}) {
        if (QFileInfo::exists(name) && !QFile::remove(name)) {
            sak::logWarning("Image download: could not remove {}", name.toStdString());
        }
    }
}

struct Served {
    QString host;
    FileProof proof;
    QStringList passed_over;
};

/// Steps 3 and 4: every mirror in turn, at most kMaxTransferAttempts transfers, until one serves a
/// file that proves out.
std::expected<Served, QString> downloadFromMirrors(const Catalog& catalog,
                                                   const ResolvedRelease& release,
                                                   const QString& work_directory,
                                                   const Transfer& transfer,
                                                   const PipelineCallbacks& callbacks) {
    const QString path = QDir(work_directory).filePath(release.file_name);
    QStringList problems;
    int attempts = 0;
    int mismatches = 0;
    int backoff_ms = kFirstBackoffMs;
    while (attempts < kMaxTransferAttempts) {
        const QString url = release.download_urls.at(attempts % release.download_urls.size());
        if (attempts > 0 && callbacks.wait) {
            callbacks.wait(backoff_ms);
            backoff_ms = std::min(backoff_ms * kBackoffGrowth, kMaxBackoffMs);
        }
        ++attempts;
        if (isCancelled(callbacks)) {
            return std::unexpected(QStringLiteral("cancelled"));
        }
        report(callbacks,
               PipelineStage::Downloading,
               QStringLiteral("Downloading %1 from %2").arg(release.file_name, hostOf(url)));
        const TransferOutcome outcome = transfer(
            {
                .url = url,
                .directory = work_directory,
                .file_name = release.file_name,
                .cancelled = callbacks.cancelled,
            },
            callbacks.progress);
        if (outcome.cancelled || isCancelled(callbacks)) {
            return std::unexpected(QStringLiteral("cancelled"));
        }
        if (!outcome.ok) {
            problems.append(QStringLiteral("%1: %2").arg(hostOf(url), outcome.error));
            continue;
        }
        report(callbacks,
               PipelineStage::Verifying,
               QStringLiteral("Verifying %1 (%2)").arg(release.file_name, release.integrity));
        auto proof = verifyDownload(catalog, release, path, callbacks);
        if (proof) {
            return Served{.host = hostOf(url), .proof = *proof, .passed_over = problems};
        }
        problems.append(QStringLiteral("%1 served a file that failed verification: %2")
                            .arg(hostOf(url), proof.error()));
        ++mismatches;
        discard(path);  // never resume onto bytes that failed: start clean from the next mirror
    }
    discard(path);
    // Every copy downloaded and none matched the publisher's checksum (Dr.Web, 2026-11-17: its
    // daily rebuild and its checksum file were updated at different times): said plainly first.
    const QString plain =
        mismatches == attempts
            ? QStringLiteral(
                  "The publisher's checksum does not match the file it serves (it may be "
                  "updating it). Nothing was saved; try again later.\n")
            : QString();
    return std::unexpected(
        QStringLiteral("%1%2 could not be downloaded. Every mirror was tried:\n%3")
            .arg(plain, release.file_name, problems.join(QLatin1Char('\n'))));
}

/// Step 5: the image inside the archive, checked against the vendor's digest for it when given.
std::expected<FileProof, QString> unpackMember(const ResolvedRelease& release,
                                               const QString& archive,
                                               const QString& member_path,
                                               const PipelineCallbacks& callbacks) {
    report(callbacks, PipelineStage::Unpacking, QStringLiteral("Unpacking %1").arg(release.member));
    const auto member_algorithm = hashAlgorithm(release.member_checksum_algorithm);
    QCryptographicHash member_hash(member_algorithm.value_or(QCryptographicHash::Sha256));
    QCryptographicHash sha256(QCryptographicHash::Sha256);
    const auto written = extractZipMember(
        archive,
        release.member,
        member_path,
        [&](QByteArrayView data) {
            member_hash.addData(data);
            sha256.addData(data);
        },
        callbacks.cancelled);
    if (!written) {
        return std::unexpected(written.error());
    }
    if (member_algorithm) {
        const QString actual = QString::fromLatin1(member_hash.result().toHex());
        if (actual != release.member_expected_digest) {
            QFile::remove(member_path);
            return std::unexpected(QStringLiteral("%1's %2 is %3, but the vendor publishes %4")
                                       .arg(release.member,
                                            release.member_checksum_algorithm.toUpper(),
                                            actual,
                                            release.member_expected_digest));
        }
    }
    return FileProof{.sha256 = sha256.result(), .size = *written};
}

/// Step 6: by handle on the same drive; a checked copy to another.
std::expected<void, QString> placeImage(const QString& source,
                                        const QString& destination,
                                        const QByteArray& sha256) {
    const QString directory = QFileInfo(destination).absolutePath();
    if (!QDir().mkpath(directory)) {
        return std::unexpected(
            QStringLiteral("Could not create %1").arg(QDir::toNativeSeparators(directory)));
    }
    return no_follow::placeFile(source, destination, no_follow::Publish::NoReplace, sha256);
}

}  // namespace

QString savedFileName(const ResolvedRelease& release) {
    const QString vendor_name = release.save_as.isEmpty() ? release.file_name : release.save_as;
    QString name = release.member.isEmpty() ? vendor_name : release.member_save_as;
    if (release.source != ReleaseSource::RollingFile) {
        return name;  // the vendor's own versioned name
    }
    // The vendor rebuilds one file under one unversioned name (Dr.Web's daily LiveDisk): the saved
    // copy carries the build's date, so a technician can tell two of them apart.
    const qsizetype dot = name.lastIndexOf(QLatin1Char('.'));
    const qsizetype stem = dot > 0 ? dot : name.size();
    return name.left(stem) + QLatin1Char('-') + release.date.toString(Qt::ISODate) + name.mid(stem);
}

std::optional<QString> pinnedSavedFileName(const Entry& entry) {
    auto vars = entry.pinned_vars;
    vars.insert(QStringLiteral("version"), entry.pinned_version);
    ResolvedRelease release;
    release.source = entry.rolling_file ? ReleaseSource::RollingFile
                                        : ReleaseSource::PinnedFallback;
    release.date = entry.pinned_date;
    const auto file = expandTemplate(entry.file, vars);
    if (!file) {
        return std::nullopt;
    }
    release.file_name = *file;
    vars.insert(QStringLiteral("file"), *file);
    if (!entry.save_as.isEmpty()) {
        const auto saved = expandTemplate(entry.save_as, vars);
        if (!saved) {
            return std::nullopt;
        }
        release.save_as = *saved;
    }
    if (entry.container.present) {
        const auto member = expandTemplate(entry.container.save_as, vars);
        if (!member) {
            return std::nullopt;
        }
        release.member = *member;
        release.member_save_as = *member;
    }
    return savedFileName(release);
}

std::expected<DownloadedImage, QString> runImageDownload(const ImageDownloadJob& job,
                                                         const Transfer& transfer,
                                                         const PipelineCallbacks& callbacks) {
    Q_ASSERT(job.catalog != nullptr);
    const Catalog& catalog = *job.catalog;
    const ResolvedRelease& release = job.release;
    const QString& work_directory = job.work_directory;
    const QString& destination_path = job.destination_path;
    if (release.download_urls.isEmpty() || !QDir().mkpath(work_directory)) {
        return std::unexpected(QStringLiteral("The download has nowhere to come from or go to"));
    }
    const QString destination_directory = QFileInfo(destination_path).absolutePath();
    if (auto room = checkRoom(release, work_directory, destination_directory, callbacks); !room) {
        return std::unexpected(room.error());
    }
    const auto served = downloadFromMirrors(catalog, release, work_directory, transfer, callbacks);
    if (!served) {
        return std::unexpected(served.error());
    }
    QString image = QDir(work_directory).filePath(release.file_name);
    FileProof proof = served->proof;
    if (!release.member.isEmpty()) {
        const QString member_path = QDir(work_directory).filePath(release.member_save_as);
        const auto unpacked = unpackMember(release, image, member_path, callbacks);
        discard(image);
        if (!unpacked) {
            return std::unexpected(unpacked.error());
        }
        image = member_path;
        proof = *unpacked;
    }
    report(callbacks,
           PipelineStage::Placing,
           QStringLiteral("Saving %1").arg(QDir::toNativeSeparators(destination_path)));
    if (auto placed = placeImage(image, destination_path, proof.sha256); !placed) {
        return std::unexpected(placed.error());
    }
    if (auto removed = no_follow::removeTree(work_directory); !removed) {
        sak::logWarning("Image download: could not remove {}: {}",
                        work_directory.toStdString(),
                        removed.error().toStdString());
    }
    report(callbacks,
           PipelineStage::Placing,
           QStringLiteral("%1 is ready: %2").arg(savedFileName(release), release.integrity));
    return DownloadedImage{
        .path = destination_path,
        .size = proof.size,
        .served_by = served->host,
        .verification = release.integrity,
        .passed_over = served->passed_over,
    };
}

}  // namespace sak::image_catalog
