// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file image_release_resolver.h
/// @brief Finds a catalog entry's current release and proves what it should hash to, before a
///        byte of the image is downloaded.
///
/// resolve() runs the entry's discovery steps against the vendor's own listing, picks the newest
/// release, fetches the vendor's checksum file and checks its signature with the pinned key, and
/// returns the digest the image must have. When the listing cannot be read the pinned release is
/// offered instead, marked as such, so the dialog can say "latest could not be checked". A bad
/// signature or a checksum that does not match is never "fallen back" from: it is an error.
///
/// Everything here is synchronous and network-agnostic: the caller supplies the Fetcher (the
/// product's runs on a worker thread; tests pass a fake that serves recorded listings).

#include "sak/image_catalog.h"

#include <QByteArray>
#include <QDate>
#include <QDateTime>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

namespace sak::image_catalog {

/// One GET's outcome.
struct FetchResult {
    bool ok{false};
    int http_status{0};
    QByteArray body;
    QDateTime last_modified;  ///< The response's Last-Modified, when it sent one
    QString error;            ///< Why it failed, for the message that names the URL
};

/// Fetches one small HTTPS document (a listing, a checksum file, a signature).
using Fetcher = std::function<FetchResult(const QUrl& url)>;

/// Where a release came from.
enum class ReleaseSource : std::uint8_t {
    Latest,          ///< The vendor's listing, read just now
    RollingFile,     ///< The vendor's one rebuilt file; its date is the server's
    PinnedFallback,  ///< The listing could not be read; the release pinned in the catalog
};

/// A release ready to download: where from, and what it must hash to.
struct ResolvedRelease {
    QString entry_id;
    ReleaseSource source{ReleaseSource::Latest};
    QString fallback_reason;  ///< Why the pinned release is offered (PinnedFallback only)
    QMap<QString, QString> vars;
    QString version;
    QString display_version;
    QDate date;       ///< Release date, when the vendor or its server says
    QString file_name;
    QString save_as;  ///< The entry's save_as filled in; empty when file_name is the saved name
    QStringList download_urls;
    qint64 size_bytes{0};        ///< The vendor's size when known, else the catalog's estimate

    QString checksum_algorithm;  ///< Of the downloaded file; empty when only the member is checked
    QString expected_digest;     ///< Lower-case hex
    QString integrity;           ///< How the digest was proved, for the user and the log

    QByteArray image_signature;  ///< A signature over the image itself, checked after download
    QStringList image_signature_keys;  ///< The pinned keys it may be made by

    QString member;                    ///< Container: the image inside the archive
    QString member_save_as;
    QString member_checksum_algorithm;
    QString member_expected_digest;

    QStringList notes;  ///< Mirrors that failed along the way, and similar

    /// "26.04.1" or "Snapshot 20261111", with the date when known.
    [[nodiscard]] QString versionText() const;
};

/// Compare two version strings naturally ("26.04.1" > "26.04", "1.10" > "1.9", "r10" > "r9").
/// Negative, zero or positive.
[[nodiscard]] int compareVersions(const QString& left, const QString& right);

/// Expand {name} variables in @p text. An unknown variable fails rather than leave a brace in a
/// URL or a file name.
[[nodiscard]] std::expected<QString, QString> expandTemplate(const QString& text,
                                                             const QMap<QString, QString>& vars);

class ReleaseResolver {
public:
    ReleaseResolver(const Catalog& catalog,
                    Fetcher fetcher,
                    std::function<bool()> cancelled = {},
                    std::function<QDateTime()> clock = {});

    /// Run @p entry's discovery steps only: the variables of the newest release.
    [[nodiscard]] std::expected<QMap<QString, QString>, QString> discover(const Entry& entry);

    /// Discover (or fall back), then fetch and verify the checksum and any signature.
    [[nodiscard]] std::expected<ResolvedRelease, QString> resolve(const Entry& entry);

private:
    struct Failure {
        QString message;
        bool key_not_pinned{false};
    };

    [[nodiscard]] FetchResult fetch(const QString& url);
    [[nodiscard]] QDateTime now() const;
    [[nodiscard]] std::expected<ResolvedRelease, Failure> complete(const Entry& entry,
                                                                   QMap<QString, QString> vars,
                                                                   ReleaseSource source);
    [[nodiscard]] std::expected<void, Failure> obtainDigest(const Entry& entry,
                                                            const QMap<QString, QString>& vars,
                                                            ResolvedRelease& release);
    [[nodiscard]] std::expected<QList<QPair<QString, QString>>, Failure> collectDigests(
        const Entry& entry,
        const QMap<QString, QString>& vars,
        const QString& name,
        ResolvedRelease& release);
    [[nodiscard]] std::expected<std::optional<QPair<QString, QString>>, Failure> digestFromSource(
        const Entry& entry,
        const QMap<QString, QString>& vars,
        const QString& name,
        const ChecksumSource& source,
        ResolvedRelease& release);
    [[nodiscard]] std::expected<void, Failure> checkOpensslSignature(
        const QStringList& keys,
        const QString& sig_url,
        const QByteArray& signature,
        const QByteArray& checksum) const;
    [[nodiscard]] std::expected<void, Failure> checkOpenPgpSignature(
        const QStringList& keys,
        const QString& sig_url,
        const QByteArray& signature,
        const QByteArray& checksum) const;
    [[nodiscard]] std::expected<QByteArray, Failure> verifiedChecksumText(
        const Entry& entry,
        const QMap<QString, QString>& vars,
        const ChecksumSource& source,
        const FetchResult& checksum,
        ResolvedRelease& release);
    [[nodiscard]] std::expected<void, Failure> obtainImageSignature(
        const Entry& entry, const QMap<QString, QString>& vars, ResolvedRelease& release);
    [[nodiscard]] std::expected<QStringList, Failure> signingKeys(
        const Entry& entry, const QMap<QString, QString>& vars) const;

    const Catalog* m_catalog;
    Fetcher m_fetcher;
    std::function<bool()> m_cancelled;
    std::function<QDateTime()> m_clock;
    QMap<QString, FetchResult> m_cache;
    QDateTime m_checksum_last_modified;
};

/// The most times one listing, checksum or signature is asked for before its mirror counts as
/// down; a 4xx answer is final at once.
inline constexpr int kMaxFetchTries = 3;
/// The wait after the first failed try; it doubles after each.
inline constexpr int kFirstFetchRetryMs = 1000;

/// Wrap @p once in bounded retries with backoff: a timeout, a dropped connection or a 5xx is
/// retried up to kMaxFetchTries times; a 4xx or a cancel is not. @p wait sleeps between tries.
[[nodiscard]] Fetcher retryingFetcher(Fetcher once,
                                      std::function<void(int milliseconds)> wait,
                                      std::function<bool()> cancelled);

/// The product's fetcher: an HTTPS GET with the app's user agent, a 30 s deadline and a size cap,
/// through sak::runNetworkTransfer, with retryingFetcher's retries. Call it off the GUI thread.
[[nodiscard]] Fetcher networkFetcher(const std::function<bool()>& cancelled);

/// The certificates of the pinned OpenPGP keys @p key_ids.
[[nodiscard]] QList<openpgp::Certificate> certificatesFor(const Catalog& catalog,
                                                          const QStringList& key_ids);

}  // namespace sak::image_catalog
