// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file image_download_pipeline.h
/// @brief Downloads a resolved release, proves it, and only then puts it where the user asked.
///
/// The order is the guarantee:
///  1. Room is checked first, where the work goes and where the image will end up.
///  2. The image downloads into this run's work folder (data\temp\run-*), never under its final
///     name at the destination, so nothing half-written ever looks finished.
///  3. Each mirror is tried in turn. A dropped connection resumes from what is already there
///     (aria2c retries within a mirror; the next mirror continues the same partial file). Between
///     mirrors the wait grows (2 s, 4 s, ...), and the number of tries is bounded.
///  4. The whole file is hashed against the digest the resolver proved, and checked against the
///     vendor's signature over the image when there is one. A mismatch discards the file and
///     starts again from the next mirror; the error names the mirror that served it.
///  5. A zipped image is unpacked and the unpacked image checked when the vendor gives its digest.
///  6. The verified image is placed: moved by handle on the same drive, otherwise copied and read
///     back (OfflineDeploymentWorker::placeVerifiedCopy). Then the work folder goes.
/// An error lists every mirror and what it did, so "the mirror timed out" is never anonymous.

#include "sak/image_catalog.h"
#include "sak/image_release_resolver.h"

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

namespace sak::image_catalog {

/// The longest one aria2c transfer may run. A stalled one ends far sooner, on aria2c's own
/// --timeout and --lowest-speed-limit; this bounds a transfer that keeps trickling.
inline constexpr int kAria2TransferTimeoutMs = 12 * 60 * 60 * 1000;
/// The most transfers one download makes, over all its mirrors, before it gives up.
inline constexpr int kMaxTransferAttempts = 6;
/// The wait before the second transfer; it doubles each time, up to kMaxBackoffMs.
inline constexpr int kFirstBackoffMs = 2000;
inline constexpr int kMaxBackoffMs = 30'000;

struct TransferProgress {
    qint64 done{0};
    qint64 total{0};  ///< 0 while unknown
    qint64 bytes_per_second{0};
};

/// One transfer: fetch @p url into @p directory / @p file_name, resuming what is there.
struct TransferAttempt {
    QString url;
    QString directory;
    QString file_name;
    std::function<bool()> cancelled;  ///< Asked while the transfer runs
};

struct TransferOutcome {
    bool ok{false};
    bool cancelled{false};
    QString error;
};

using TransferProgressFn = std::function<void(const TransferProgress&)>;
using Transfer = std::function<TransferOutcome(const TransferAttempt&, const TransferProgressFn&)>;

/// The pipeline's steps, as the dialog shows them.
enum class PipelineStage : std::uint8_t {
    Downloading,
    Verifying,
    Unpacking,
    Placing,
};

/// What the pipeline reports while it runs. Every member may be empty.
struct PipelineCallbacks {
    std::function<void(PipelineStage, const QString&)> status;
    TransferProgressFn progress;
    std::function<bool()> cancelled;
    std::function<void(int milliseconds)> wait;  ///< The backoff; tests pass one that returns
    std::function<QDateTime()> clock;
    /// Free bytes on the volume holding @p path; empty uses the real volume (tests fake it).
    std::function<qint64(const QString& path)> free_bytes;
};

struct DownloadedImage {
    QString path;
    qint64 size{0};
    QString served_by;        ///< The mirror the verified image came from
    QString verification;     ///< What was proved, for the log and the dialog
    QStringList passed_over;  ///< Mirrors tried first that failed, and why
};

/// One download: the release, the library whose keys check it, and where it goes.
struct ImageDownloadJob {
    const Catalog* catalog{nullptr};
    ResolvedRelease release;
    QString work_directory;    ///< This run's own folder under data\temp\run-*; removed afterwards
    QString destination_path;  ///< The verified image's final name
};

/// Download @p job's release into its work folder, verify it, and place it at its destination.
[[nodiscard]] std::expected<DownloadedImage, QString> runImageDownload(
    const ImageDownloadJob& job, const Transfer& transfer, const PipelineCallbacks& callbacks);

/// The file name the image is saved under: the vendor's versioned name (the unpacked member for a
/// zipped image), with the build date added for a rolling file whose name has no version.
[[nodiscard]] QString savedFileName(const ResolvedRelease& release);

/// savedFileName() of @p entry's pinned release, before the vendor's current one is looked up;
/// nothing when the pin does not fill the entry's templates (then no name is guessed).
[[nodiscard]] std::optional<QString> pinnedSavedFileName(const Entry& entry);

// ============================================================================
// The product's transfer: the bundled aria2c
// ============================================================================

/// aria2c's arguments for one mirror: resume on, its own retries and timeouts bounded, the
/// certificate checked, the app's own user agent.
[[nodiscard]] QStringList aria2cArguments(const TransferAttempt& attempt);

/// One aria2c 1.37 progress readout ("[#c492f1 2146304B/6518974464B(0%) CN:1 DL:1062157B ...]").
[[nodiscard]] std::optional<TransferProgress> parseAria2cReadout(const QString& line);

/// What aria2c's exit code means, in words.
[[nodiscard]] QString aria2cExitMessage(int exit_code);

/// The transfer that runs @p aria2c_path (the bundled tools\uup\aria2c.exe).
[[nodiscard]] Transfer aria2cTransfer(const QString& aria2c_path);

}  // namespace sak::image_catalog
