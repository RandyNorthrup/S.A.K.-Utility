// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file image_release_resolver.cpp
/// @brief A release's download URLs and the digest it must have, proved by the vendor's signed
///        checksum file, before the download starts; the pinned fallback when the listing fails.

#include "sak/image_release_resolver.h"

#include "sak/checksum_file.h"
#include "sak/rsa_signature.h"

#include <QCryptographicHash>
#include <QLocale>
#include <QRegularExpression>

namespace sak::image_catalog {

namespace {

using Vars = QMap<QString, QString>;

constexpr qsizetype kIsoDateLength = 10;
// How much of a PEM key's pinned hash names it in a message.
constexpr qsizetype kShortKeyHashChars = 16;

QString hostOf(const QString& url) {
    const QString host = QUrl(url).host();
    return host.isEmpty() ? url : host;
}

/// A file name taken from a listing must be one bare name: it becomes a file in the work folder.
bool isBareFileName(const QString& name) {
    return !name.isEmpty() && !name.contains(QLatin1Char('/')) &&
           !name.contains(QLatin1Char('\\')) && !name.contains(QStringLiteral("..")) &&
           !name.contains(QLatin1Char(':'));
}

bool isHttpsUrl(const QString& url) {
    const QUrl parsed(url);
    return parsed.isValid() && parsed.scheme() == QStringLiteral("https") &&
           !parsed.host().isEmpty();
}

/// A listing's date: ISO ("2026-12-29", with or without a time after it) or written out in
/// English, as hirensbootcd.org does ("29 December 2026").
QDate dateFromText(const QString& text) {
    const QDate iso = QDate::fromString(text.left(kIsoDateLength), Qt::ISODate);
    return iso.isValid() ? iso : QLocale::c().toDate(text, QStringLiteral("d MMMM yyyy"));
}

/// A listing's size in bytes, which a page written for people groups with commas
/// ("4,728,356,864"); 0 when it is not a number.
qint64 sizeFromText(QString text) {
    return text.remove(QLatin1Char(',')).toLongLong();
}

QString keyDescription(const Catalog& catalog, const QString& key_id) {
    const PinnedKey key = catalog.keys.value(key_id);
    if (key.kind == QStringLiteral("pem-rsa")) {
        return QStringLiteral("%1 (pinned key %2)")
            .arg(key_id, key.spki_sha256.left(kShortKeyHashChars));
    }
    const QString user = key.certificates.isEmpty() || key.certificates.first().user_ids.isEmpty()
                             ? key_id
                             : key.certificates.first().user_ids.first();
    return QStringLiteral("%1 (%2)").arg(user, key.fingerprint);
}

/// openssl's base64 signature (OPNsense) or raw bytes.
QByteArray opensslSignatureBytes(const QByteArray& data) {
    QByteArray compact = data;
    compact.replace('\n', QByteArray()).replace('\r', QByteArray()).replace(' ', QByteArray());
    const auto decoded = QByteArray::fromBase64Encoding(compact,
                                                        QByteArray::AbortOnBase64DecodingErrors);
    return decoded ? *decoded : data;
}

/// The digest a JSON listing gives (Tails): the listing itself is the vendor's publication.
std::expected<void, QString> digestFromListing(const ChecksumSpec& spec,
                                               const Vars& vars,
                                               ResolvedRelease& release) {
    const QString digest = vars.value(spec.var).toLower();
    if (!checksum_file::isHexDigestOfLength(digest, checksum_file::hexLength(spec.algorithm))) {
        return std::unexpected(
            QStringLiteral("The release listing gave no %1 digest").arg(spec.algorithm.toUpper()));
    }
    release.expected_digest = digest;
    release.integrity = QStringLiteral("checksum published in the vendor's release listing");
    return {};
}

/// The one digest every source that answered agrees on; sources that disagree trust none.
std::expected<QString, QString> agreedDigest(const QList<QPair<QString, QString>>& found,
                                             const QString& name) {
    for (const auto& [host, digest] : found) {
        if (digest != found.first().second) {
            return std::unexpected(QStringLiteral("%1 and %2 publish different checksums for %3, "
                                                  "so neither is trusted")
                                       .arg(found.first().first, host, name));
        }
    }
    return found.first().second;
}

/// How an unsigned checksum was proved: by whom it was published.
QString unsignedIntegrity(const QList<QPair<QString, QString>>& found) {
    QStringList hosts;
    for (const auto& [host, digest] : found) {
        hosts.append(host);
    }
    return QStringLiteral("checksum published by %1 (not signed by the vendor)")
        .arg(hosts.join(QStringLiteral(" and ")));
}

/// The name the image is saved under when the vendor's own carries no version (entry.save_as).
std::expected<void, QString> applySaveAs(const Entry& entry,
                                         const Vars& vars,
                                         ResolvedRelease& release) {
    if (entry.save_as.isEmpty()) {
        return {};
    }
    const auto saved = expandTemplate(entry.save_as, vars);
    if (!saved || !isBareFileName(*saved)) {
        return std::unexpected(QStringLiteral("Refused save name %1").arg(entry.save_as));
    }
    release.save_as = *saved;
    return {};
}

/// The file name, the download URLs and the size, from the release's variables.
std::expected<void, QString> locateDownload(const Entry& entry,
                                            Vars& vars,
                                            ResolvedRelease& release) {
    const auto file = expandTemplate(entry.file, vars);
    if (!file) {
        return std::unexpected(file.error());
    }
    if (!isBareFileName(*file)) {
        return std::unexpected(QStringLiteral("Refused file name %1").arg(*file));
    }
    release.file_name = *file;
    vars.insert(QStringLiteral("file"), *file);
    if (auto saved = applySaveAs(entry, vars, release); !saved) {
        return saved;
    }
    for (const QString& mirror : entry.mirrors) {
        const auto url = expandTemplate(mirror, vars);
        if (!url || !isHttpsUrl(*url)) {
            return std::unexpected(
                QStringLiteral("Refused download URL %1").arg(url ? *url : mirror));
        }
        release.download_urls.append(*url);
    }
    const qint64 vendor_size = sizeFromText(vars.value(QStringLiteral("size")));
    release.size_bytes = vendor_size > 0 ? vendor_size : entry.approximate_size_bytes;
    return {};
}

/// The image inside a downloaded archive, and the digest the vendor gives for it.
std::expected<void, QString> applyContainer(const Entry& entry,
                                            const Vars& vars,
                                            ResolvedRelease& release) {
    if (!entry.container.present) {
        return {};
    }
    const auto member = expandTemplate(entry.container.member, vars);
    const auto save_as = expandTemplate(entry.container.save_as, vars);
    if (!member || !save_as || !isBareFileName(*member) || !isBareFileName(*save_as)) {
        return std::unexpected(QStringLiteral("Refused archive member name"));
    }
    release.member = *member;
    release.member_save_as = *save_as;
    release.member_checksum_algorithm = entry.container.checksum_algorithm;
    if (release.member_checksum_algorithm.isEmpty()) {
        return {};
    }
    release.member_expected_digest = vars.value(entry.container.checksum_var).toLower();
    if (!checksum_file::isHexDigestOfLength(release.member_expected_digest,
                                            checksum_file::hexLength(
                                                release.member_checksum_algorithm))) {
        return std::unexpected(QStringLiteral("The listing gave no checksum for %1").arg(*member));
    }
    if (!entry.checksum.present) {
        release.integrity = QStringLiteral("%1 of %2 published in the vendor's release list")
                                .arg(release.member_checksum_algorithm.toUpper(), *member);
    }
    return {};
}

/// The release date (the vendor's, else the checksum file's, else the pin's) and the version
/// as the dialog shows it.
void finishVersionText(const Entry& entry,
                       const QDateTime& checksum_last_modified,
                       Vars& vars,
                       ResolvedRelease& release) {
    release.date = dateFromText(vars.value(QStringLiteral("date")));
    if (!release.date.isValid() && checksum_last_modified.isValid()) {
        release.date = checksum_last_modified.toUTC().date();
    }
    if (!release.date.isValid() && release.version == entry.pinned_version) {
        release.date = entry.pinned_date;
    }
    vars.insert(QStringLiteral("date"),
                release.date.isValid() ? release.date.toString(Qt::ISODate) : QStringLiteral("?"));
    release.display_version = expandTemplate(entry.display_version, vars).value_or(release.version);
    release.vars = vars;
}

}  // namespace

QList<openpgp::Certificate> certificatesFor(const Catalog& catalog, const QStringList& key_ids) {
    QList<openpgp::Certificate> certificates;
    for (const QString& id : key_ids) {
        certificates.append(catalog.keys.value(id).certificates);
    }
    return certificates;
}

QString ResolvedRelease::versionText() const {
    return date.isValid()
               ? QStringLiteral("%1, released %2").arg(display_version, date.toString(Qt::ISODate))
               : display_version;
}

ReleaseResolver::ReleaseResolver(const Catalog& catalog,
                                 Fetcher fetcher,
                                 std::function<bool()> cancelled,
                                 std::function<QDateTime()> clock)
    : m_catalog(&catalog)
    , m_fetcher(std::move(fetcher))
    , m_cancelled(std::move(cancelled))
    , m_clock(std::move(clock)) {
    Q_ASSERT(m_fetcher);
}

QDateTime ReleaseResolver::now() const {
    return m_clock ? m_clock() : QDateTime::currentDateTimeUtc();
}

FetchResult ReleaseResolver::fetch(const QString& url) {
    if (m_cancelled && m_cancelled()) {
        return FetchResult{
            .ok = false,
            .http_status = 0,
            .body = QByteArray(),
            .last_modified = QDateTime(),
            .error = QStringLiteral("cancelled"),
        };
    }
    if (!isHttpsUrl(url)) {
        return FetchResult{
            .ok = false,
            .http_status = 0,
            .body = QByteArray(),
            .last_modified = QDateTime(),
            .error = QStringLiteral("not an HTTPS URL"),
        };
    }
    if (const auto cached = m_cache.constFind(url); cached != m_cache.constEnd()) {
        return *cached;
    }
    FetchResult result = m_fetcher(QUrl(url));
    if (result.ok) {
        m_cache.insert(url, result);  // a failure is not cached: a retry should really retry
    }
    return result;
}

std::expected<QStringList, ReleaseResolver::Failure> ReleaseResolver::signingKeys(
    const Entry& entry, const Vars& vars) const {
    QStringList keys;
    for (const QString& key_template : entry.signature.keys) {
        const auto key = expandTemplate(key_template, vars);
        if (!key) {
            return std::unexpected(Failure{.message = key.error()});
        }
        if (!m_catalog->keys.contains(*key)) {
            return std::unexpected(Failure{
                .message = QStringLiteral(
                               "%1 %2 is signed with key %3, which this version of S.A.K. "
                               "does not pin yet")
                               .arg(entry.name, vars.value(QStringLiteral("version")), *key),
                .key_not_pinned = true,
            });
        }
        keys.append(*key);
    }
    return keys;
}

std::expected<QByteArray, ReleaseResolver::Failure> ReleaseResolver::verifiedChecksumText(
    const Entry& entry,
    const Vars& vars,
    const ChecksumSource& source,
    const FetchResult& checksum,
    ResolvedRelease& release) {
    const auto keys = signingKeys(entry, vars);
    if (!keys) {
        return std::unexpected(keys.error());
    }
    const QString signer = keyDescription(*m_catalog, keys->first());
    if (entry.checksum.format == QStringLiteral("clearsigned")) {
        const auto text =
            openpgp::verifyClearsigned(checksum.body, certificatesFor(*m_catalog, *keys), now());
        if (!text) {
            return std::unexpected(Failure{.message = text.error()});
        }
        release.integrity = QStringLiteral("checksum signed by %1").arg(signer);
        return text->text;
    }
    const auto sig_url = expandTemplate(source.signature_url, vars);
    if (!sig_url) {
        return std::unexpected(Failure{.message = sig_url.error()});
    }
    const FetchResult signature = fetch(*sig_url);
    if (!signature.ok) {
        return std::unexpected(
            Failure{.message = QStringLiteral("%1: %2").arg(*sig_url, signature.error)});
    }
    const bool openssl = entry.signature.kind == QStringLiteral("openssl-rsa-sha256");
    const auto valid = openssl
                           ? checkOpensslSignature(*keys, *sig_url, signature.body, checksum.body)
                           : checkOpenPgpSignature(*keys, *sig_url, signature.body, checksum.body);
    if (!valid) {
        return std::unexpected(valid.error());
    }
    release.integrity = QStringLiteral("checksum signed by %1").arg(signer);
    return checksum.body;
}

std::expected<void, ReleaseResolver::Failure> ReleaseResolver::checkOpensslSignature(
    const QStringList& keys,
    const QString& sig_url,
    const QByteArray& signature,
    const QByteArray& checksum) const {
    const QByteArray digest = QCryptographicHash::hash(checksum, QCryptographicHash::Sha256);
    const auto valid = verifyRsaPkcs1WithPem(m_catalog->keys.value(keys.first()).data,
                                             RsaDigest::Sha256,
                                             digest,
                                             opensslSignatureBytes(signature));
    if (!valid) {
        return std::unexpected(
            Failure{.message = QStringLiteral("%1: %2").arg(sig_url, valid.error())});
    }
    return {};
}

std::expected<void, ReleaseResolver::Failure> ReleaseResolver::checkOpenPgpSignature(
    const QStringList& keys,
    const QString& sig_url,
    const QByteArray& signature,
    const QByteArray& checksum) const {
    auto check = openpgp::DetachedSignatureCheck::create(signature,
                                                         certificatesFor(*m_catalog, keys));
    if (!check) {
        return std::unexpected(
            Failure{.message = QStringLiteral("%1: %2").arg(sig_url, check.error())});
    }
    if (!check->signedByPinnedKey()) {
        return std::unexpected(Failure{
            .message = QStringLiteral("%1 is signed by a key this version of "
                                      "S.A.K. does not pin")
                           .arg(sig_url),
            .key_not_pinned = true,
        });
    }
    check->addData(checksum);
    const auto verified = check->finish(now());
    if (!verified) {
        return std::unexpected(
            Failure{.message = QStringLiteral("%1: %2").arg(sig_url, verified.error())});
    }
    return {};
}

std::expected<QList<QPair<QString, QString>>, ReleaseResolver::Failure>
ReleaseResolver::collectDigests(const Entry& entry,
                                const Vars& vars,
                                const QString& name,
                                ResolvedRelease& release) {
    QList<QPair<QString, QString>> found;  // host, digest
    for (const ChecksumSource& source : entry.checksum.sources) {
        auto digest = digestFromSource(entry, vars, name, source, release);
        if (!digest) {
            return std::unexpected(digest.error());
        }
        if (digest->has_value()) {
            found.append(**digest);
        }
        if (found.size() >= entry.checksum.quorum) {
            break;
        }
    }
    return found;
}

std::expected<std::optional<QPair<QString, QString>>, ReleaseResolver::Failure>
ReleaseResolver::digestFromSource(const Entry& entry,
                                  const Vars& vars,
                                  const QString& name,
                                  const ChecksumSource& source,
                                  ResolvedRelease& release) {
    const auto url = expandTemplate(source.url, vars);
    if (!url) {
        return std::unexpected(Failure{.message = url.error()});
    }
    const FetchResult checksum = fetch(*url);
    if (!checksum.ok) {
        release.notes.append(QStringLiteral("%1: %2").arg(hostOf(*url), checksum.error));
        return std::nullopt;  // this source is down; the next may answer
    }
    QByteArray text = checksum.body;
    if (entry.signature.present && entry.signature.over == QStringLiteral("checksum")) {
        auto verified = verifiedChecksumText(entry, vars, source, checksum, release);
        if (!verified && verified.error().key_not_pinned) {
            return std::unexpected(verified.error());
        }
        if (!verified) {
            release.notes.append(verified.error().message);
            return std::nullopt;
        }
        text = *verified;
    }
    const QString digest =
        checksum_file::digestFor(QString::fromUtf8(text), name, entry.checksum.algorithm);
    if (digest.isEmpty()) {
        release.notes.append(QStringLiteral("%1 lists no %2 for %3")
                                 .arg(*url, entry.checksum.algorithm.toUpper(), name));
        return std::nullopt;
    }
    if (!m_checksum_last_modified.isValid()) {
        m_checksum_last_modified = checksum.last_modified;
    }
    return QPair<QString, QString>{hostOf(*url), digest};
}

std::expected<void, ReleaseResolver::Failure> ReleaseResolver::obtainDigest(
    const Entry& entry, const Vars& vars, ResolvedRelease& release) {
    const ChecksumSpec& spec = entry.checksum;
    release.checksum_algorithm = spec.algorithm;
    if (spec.format == QStringLiteral("var")) {
        auto listed = digestFromListing(spec, vars, release);
        return listed ? std::expected<void, Failure>()
                      : std::expected<void, Failure>(
                            std::unexpected(Failure{.message = listed.error()}));
    }
    const auto name = spec.format == QStringLiteral("bare") ? std::expected<QString, QString>()
                                                            : expandTemplate(spec.entry, vars);
    if (!name) {
        return std::unexpected(Failure{.message = name.error()});
    }
    const auto found = collectDigests(entry, vars, *name, release);
    if (!found) {
        return std::unexpected(found.error());
    }
    if (found->size() < spec.quorum) {
        return std::unexpected(Failure{
            .message = QStringLiteral("Could not get the vendor's checksum: %1")
                           .arg(release.notes.join(QStringLiteral("; "))),
        });
    }
    const auto agreed = agreedDigest(*found, *name);
    if (!agreed) {
        return std::unexpected(Failure{.message = agreed.error()});
    }
    release.expected_digest = *agreed;
    if (!entry.signature.present || entry.signature.over != QStringLiteral("checksum")) {
        release.integrity = unsignedIntegrity(*found);
    }
    return {};
}

std::expected<void, ReleaseResolver::Failure> ReleaseResolver::obtainImageSignature(
    const Entry& entry, const Vars& vars, ResolvedRelease& release) {
    const auto keys = signingKeys(entry, vars);
    if (!keys) {
        return std::unexpected(keys.error());
    }
    QStringList problems;
    for (const QString& url_template : entry.signature.urls) {
        const auto url = expandTemplate(url_template, vars);
        if (!url) {
            return std::unexpected(Failure{.message = url.error()});
        }
        const FetchResult signature = fetch(*url);
        if (!signature.ok) {
            problems.append(QStringLiteral("%1: %2").arg(hostOf(*url), signature.error));
            continue;
        }
        const auto check = openpgp::DetachedSignatureCheck::create(
            signature.body, certificatesFor(*m_catalog, *keys));
        if (!check) {
            problems.append(QStringLiteral("%1: %2").arg(*url, check.error()));
            continue;
        }
        if (!check->signedByPinnedKey()) {
            return std::unexpected(Failure{
                .message = QStringLiteral("%1 is signed by a key this version of "
                                          "S.A.K. does not pin")
                               .arg(*url),
                .key_not_pinned = true,
            });
        }
        release.image_signature = signature.body;
        release.image_signature_keys = *keys;
        const QString signer = keyDescription(*m_catalog, keys->first());
        release.integrity =
            release.integrity.isEmpty()
                ? QStringLiteral("image signed by %1").arg(signer)
                : QStringLiteral("%1; image signed by %2").arg(release.integrity, signer);
        return {};
    }
    return std::unexpected(Failure{
        .message = QStringLiteral("Could not get the image's signature: %1")
                       .arg(problems.join(QStringLiteral("; "))),
    });
}

std::expected<ResolvedRelease, ReleaseResolver::Failure> ReleaseResolver::complete(
    const Entry& entry, Vars vars, ReleaseSource source) {
    ResolvedRelease release;
    release.entry_id = entry.id;
    release.source = source;
    release.version = vars.value(QStringLiteral("version"));
    m_checksum_last_modified = {};
    if (auto located = locateDownload(entry, vars, release); !located) {
        return std::unexpected(Failure{.message = located.error()});
    }
    if (entry.checksum.present) {
        if (auto digest = obtainDigest(entry, vars, release); !digest) {
            return std::unexpected(digest.error());
        }
    }
    if (entry.signature.present && entry.signature.over == QStringLiteral("image")) {
        if (auto signature = obtainImageSignature(entry, vars, release); !signature) {
            return std::unexpected(signature.error());
        }
    }
    if (auto member = applyContainer(entry, vars, release); !member) {
        return std::unexpected(Failure{.message = member.error()});
    }
    finishVersionText(entry, m_checksum_last_modified, vars, release);
    return release;
}

std::expected<ResolvedRelease, QString> ReleaseResolver::resolve(const Entry& entry) {
    m_cache.clear();
    if (entry.rolling_file) {
        Vars vars = entry.pinned_vars;
        vars.insert(QStringLiteral("version"), entry.pinned_version);
        auto release = complete(entry, vars, ReleaseSource::RollingFile);
        if (!release) {
            return std::unexpected(release.error().message);
        }
        return *release;
    }
    QString reason;
    auto discovered = discover(entry);
    if (discovered) {
        auto release = complete(entry, *discovered, ReleaseSource::Latest);
        if (release) {
            return *release;
        }
        const bool same_as_pinned = discovered->value(QStringLiteral("version")) ==
                                    entry.pinned_version;
        if (!release.error().key_not_pinned || same_as_pinned) {
            return std::unexpected(release.error().message);
        }
        reason = release.error().message;
    } else {
        reason = discovered.error();
    }
    if (m_cancelled && m_cancelled()) {
        return std::unexpected(QStringLiteral("cancelled"));
    }
    Vars vars = entry.pinned_vars;
    vars.insert(QStringLiteral("version"), entry.pinned_version);
    vars.insert(QStringLiteral("date"), entry.pinned_date.toString(Qt::ISODate));
    auto release = complete(entry, vars, ReleaseSource::PinnedFallback);
    if (!release) {
        return std::unexpected(
            QStringLiteral("The latest %1 could not be checked (%2), and the "
                           "pinned %3 could not be verified either: %4")
                .arg(entry.name, reason, entry.pinned_version, release.error().message));
    }
    release->fallback_reason = std::move(reason);
    return *release;
}

}  // namespace sak::image_catalog
