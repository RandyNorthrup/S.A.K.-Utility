// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file image_fetcher.cpp
/// @brief The download library's small HTTPS fetches (listings, checksums, signatures), with
///        bounded retries and backoff.

#include "sak/image_release_resolver.h"
#include "sak/logger.h"
#include "sak/network_constants.h"
#include "sak/network_transfer_runner.h"

#include <QThread>

#include <chrono>

namespace sak::image_catalog {

namespace {

constexpr int kHttpClientErrorFirst = 400;
constexpr int kHttpServerErrorFirst = 500;
// A listing (Raspberry Pi's, Fedora's) is a few hundred KiB; a checksum or signature far less.
constexpr qint64 kMaxMetadataBytes = 16LL * 1024 * 1024;
constexpr const char* kUserAgent = "SAK-Utility/1.0";
constexpr int kMillisecondsPerSecond = 1000;
// Each wait between tries is this many times the one before.
constexpr int kRetryGrowth = 2;

/// A 4xx is the server's considered answer; asking again changes nothing.
bool isFinalAnswer(const FetchResult& result) {
    return result.http_status >= kHttpClientErrorFirst &&
           result.http_status < kHttpServerErrorFirst;
}

FetchResult fetchOnce(const QUrl& url, const std::function<bool()>& cancelled) {
    sak::NetworkTransferRequest request;
    request.url = url;
    request.raw_headers = {{QByteArrayLiteral("User-Agent"), QByteArray(kUserAgent)}};
    request.timeout_ms = sak::kHttpMetadataTransferTimeoutMs;
    request.max_response_bytes = kMaxMetadataBytes;
    const sak::NetworkTransferResult result = sak::runNetworkTransfer(request, cancelled);
    FetchResult fetched;
    fetched.ok = result.success;
    fetched.http_status = result.http_status;
    fetched.body = result.body;
    fetched.last_modified = result.last_modified;
    if (!result.success) {
        fetched.error = result.timed_out
                            ? QStringLiteral("no answer within %1 s")
                                  .arg(sak::kHttpMetadataTransferTimeoutMs / kMillisecondsPerSecond)
                            : result.error_message;
    }
    return fetched;
}

}  // namespace

Fetcher retryingFetcher(Fetcher once,
                        std::function<void(int milliseconds)> wait,
                        std::function<bool()> cancelled) {
    return [once = std::move(once), wait = std::move(wait), cancelled = std::move(cancelled)](
               const QUrl& url) {
        FetchResult result;
        int delay_ms = kFirstFetchRetryMs;
        for (int attempt = 1; attempt <= kMaxFetchTries; ++attempt) {
            result = once(url);
            if (result.ok || isFinalAnswer(result) || (cancelled && cancelled())) {
                return result;
            }
            if (attempt < kMaxFetchTries) {
                sak::logWarning("Fetch of {} failed ({}); try {} of {}",
                                url.toString().toStdString(),
                                result.error.toStdString(),
                                attempt + 1,
                                kMaxFetchTries);
                if (wait) {
                    wait(delay_ms);
                }
                delay_ms *= kRetryGrowth;
            }
        }
        result.error = QStringLiteral("%1, on all %2 tries").arg(result.error).arg(kMaxFetchTries);
        return result;
    };
}

Fetcher networkFetcher(const std::function<bool()>& cancelled) {
    return retryingFetcher([cancelled](const QUrl& url) { return fetchOnce(url, cancelled); },
                           // The fetcher runs on a download worker thread, never the GUI's.
                           [](int milliseconds) {
                               QThread::sleep(std::chrono::milliseconds(milliseconds));
                           },
                           cancelled);
}

}  // namespace sak::image_catalog
