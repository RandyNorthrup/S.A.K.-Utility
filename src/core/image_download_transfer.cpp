// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file image_download_transfer.cpp
/// @brief The image download's transfer: the bundled aria2c, one mirror per run, resuming.

#include "sak/image_download_pipeline.h"
#include "sak/network_constants.h"
#include "sak/process_runner.h"

#include <QRegularExpression>

#include <array>

namespace sak::image_catalog {

namespace {

// The one user agent the downloads send. SourceForge's front end answers a browser's user agent,
// and aria2's own, with 403 to a program, which aria2c reports as exit code 22.
constexpr const char* kUserAgent = "SAK-Utility/1.0";
constexpr int kReadoutDoneGroup = 1;
constexpr int kReadoutTotalGroup = 2;
constexpr int kReadoutSpeedGroup = 3;
constexpr qsizetype kMaxErrorLineChars = 300;

struct ExitText {
    int code;
    const char* text;
};

constexpr std::array<ExitText, 15> kExitTexts{
    {
        {.code = 1, .text = "aria2c reported a failure"},
        {.code = 2, .text = "the connection timed out"},
        {.code = 3, .text = "the file is not there (404)"},
        {.code = 4, .text = "the server kept answering that the file is not there (404)"},
        {.code = 5, .text = "the download was too slow, so it was abandoned"},
        {.code = 6, .text = "a network error interrupted it"},
        {.code = 7, .text = "the download did not finish"},
        {.code = 9, .text = "there is not enough disk space"},
        {.code = 13, .text = "a file of that name was in the way"},
        {.code = 19, .text = "the server's name could not be resolved (DNS)"},
        {.code = 22, .text = "the server refused the request (HTTP error)"},
        {.code = 23, .text = "the server redirected too many times"},
        {.code = 24, .text = "the server asked for a sign-in"},
        {.code = 29, .text = "the server is busy or down for maintenance"},
        {.code = 32, .text = "aria2c's own check of the download failed"},
    },
};

bool isSourceForge(const QString& url) {
    return QUrl(url).host().endsWith(QStringLiteral("sourceforge.net"), Qt::CaseInsensitive);
}

}  // namespace

QStringList aria2cArguments(const TransferAttempt& attempt) {
    QStringList args{
        attempt.url,
        QStringLiteral("--dir=%1").arg(attempt.directory),
        QStringLiteral("--out=%1").arg(attempt.file_name),
    };
    if (isSourceForge(attempt.url)) {
        // SourceForge picks a mirror per connection; one connection keeps one mirror.
        args << QStringLiteral("--max-connection-per-server=%1").arg(sak::kAria2SingleConn)
             << QStringLiteral("--split=%1").arg(sak::kAria2SingleSplit)
             << QStringLiteral("--connect-timeout=%1").arg(sak::kAria2ConnectTimeoutLongSec)
             << QStringLiteral("--timeout=%1").arg(sak::kAria2TimeoutLongSec)
             << QStringLiteral("--lowest-speed-limit=10K");
    } else {
        args << QStringLiteral("--max-connection-per-server=%1").arg(sak::kAria2MaxConnsPerServer)
             << QStringLiteral("--split=%1").arg(sak::kAria2Split)
             << QStringLiteral("--min-split-size=1M")
             << QStringLiteral("--connect-timeout=%1").arg(sak::kAria2ConnectTimeoutSec)
             << QStringLiteral("--timeout=%1").arg(sak::kAria2TimeoutSec)
             << QStringLiteral("--lowest-speed-limit=50K");
    }
    args << QStringLiteral("--max-tries=%1").arg(sak::kAria2MaxTries)
         << QStringLiteral("--retry-wait=%1").arg(sak::kAria2RetryWaitSec)
         << QStringLiteral("--max-file-not-found=2")
         << QStringLiteral("--check-certificate=true")
         // The user's aria2.conf can name programs for aria2c to start, and S.A.K. may be elevated.
         << QStringLiteral("--no-conf=true")
         << QStringLiteral("--user-agent=%1").arg(QString::fromLatin1(kUserAgent))
         // Resume: a partial file left by a dropped connection, or by another mirror, continues.
         << QStringLiteral("--continue=true") << QStringLiteral("--auto-file-renaming=false")
         << QStringLiteral("--allow-overwrite=true") << QStringLiteral("--file-allocation=none")
         << QStringLiteral("--summary-interval=1") << QStringLiteral("--human-readable=false")
         << QStringLiteral("--enable-color=false") << QStringLiteral("--console-log-level=notice");
    return args;
}

std::optional<TransferProgress> parseAria2cReadout(const QString& line) {
    // "[#c492f1 2146304B/6518974464B(0%) CN:1 DL:1062157B ETA:1h42m15s]", or
    // "[#c492f1 0B/0B CN:1 DL:0B]" before aria2c knows the size.
    static const QRegularExpression kReadout(
        QStringLiteral(R"(\[#[0-9A-Fa-f]+\s+(\d+)B/(\d+)B(?:\(\d+%\))?.*?\bDL:(\d+)B)"));
    const auto match = kReadout.match(line);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    return TransferProgress{
        .done = match.captured(kReadoutDoneGroup).toLongLong(),
        .total = match.captured(kReadoutTotalGroup).toLongLong(),
        .bytes_per_second = match.captured(kReadoutSpeedGroup).toLongLong(),
    };
}

QString aria2cExitMessage(int exit_code) {
    for (const ExitText& entry : kExitTexts) {
        if (entry.code == exit_code) {
            return QString::fromLatin1(entry.text);
        }
    }
    return QStringLiteral("aria2c stopped with exit code %1").arg(exit_code);
}

Transfer aria2cTransfer(const QString& aria2c_path) {
    return [aria2c_path](const TransferAttempt& attempt, const TransferProgressFn& progress) {
        QString pending;
        QString last_error;
        sak::ProcessStreamingRequest request;
        request.program = aria2c_path;
        request.args = aria2cArguments(attempt);
        request.timeout_ms = kAria2TransferTimeoutMs;
        request.should_cancel = attempt.cancelled;
        request.on_output = [&](const QString& chunk, bool /*is_stderr*/) {
            pending += chunk;
            const QStringList lines = pending.split(QRegularExpression(QStringLiteral("[\r\n]")));
            pending = lines.last();
            for (qsizetype i = 0; i + 1 < lines.size(); ++i) {
                const QString line = lines.at(i).trimmed();
                if (const auto readout = parseAria2cReadout(line); readout && progress) {
                    progress(*readout);
                } else if (line.contains(QStringLiteral("[ERROR]"))) {
                    last_error = line.left(kMaxErrorLineChars);
                }
            }
        };
        const sak::ProcessResult result = sak::runProcessStreaming(request);
        if (result.cancelled) {
            return TransferOutcome{
                .ok = false,
                .cancelled = true,
                .error = QStringLiteral("cancelled"),
            };
        }
        if (result.timed_out) {
            return TransferOutcome{
                .ok = false,
                .cancelled = false,
                .error = QStringLiteral("it ran past its time limit"),
            };
        }
        if (result.exit_code != 0 || result.exit_status != 0) {
            QString error = aria2cExitMessage(result.exit_code);
            if (!last_error.isEmpty()) {
                error += QStringLiteral(" (%1)").arg(last_error);
            }
            return TransferOutcome{.ok = false, .cancelled = false, .error = error};
        }
        return TransferOutcome{.ok = true, .cancelled = false, .error = {}};
    };
}

}  // namespace sak::image_catalog
