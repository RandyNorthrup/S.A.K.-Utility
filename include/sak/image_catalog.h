// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file image_catalog.h
/// @brief The Image Flasher's download library: every bootable image S.A.K. can download for the
///        technician, where its vendor publishes it, and how its integrity is proved.
///
/// The library is data, not code: resources/image_catalog/catalog.json, compiled into the program
/// with the vendors' signing keys beside it (resources/image_catalog/keys). Adding an image is an
/// edit to that file. parseCatalog() refuses a file that is wrong anywhere, so a bad edit fails the
/// unit test, never a technician's download.
///
/// Schema (one object per entry in "entries"):
///  - id, name, category, description, homepage, notes (a caution shown to the user),
///    approximate_size_mib, boot {firmware: uefi|bios|uefi+bios|arm, secure_boot}.
///  - discovery: the steps that find the vendor's CURRENT release at run time. Each step fetches
///    one of its "urls" (tried in order, so a dead mirror is passed over) and yields candidates:
///      {type: "regex", urls, pattern}  named groups of every match become variables;
///      {type: "json", urls, items, match {field: regex}, vars {name: field}}  items is a path:
///        "a.b" (members), "a[]" (each element), "[]" (the root array), "a.*" (each member,
///        whose name becomes {key}), "**" (every object at any depth), "" (the root);
///      {type: "derive", value, pattern}  splits a variable already known;
///      {any_of: [step, ...]}  the first alternative that yields a release.
///    The candidate with the highest "version" (then "rank"; or the variables named in
///    "order_by") wins. Variables then fill the {name} templates below.
///  - pinned {version, date, vars}: the release offered when discovery cannot run. The dialog
///    says so. rolling_file entries (one fixed file the vendor rebuilds) have no discovery.
///  - file, mirrors: the file's name and every HTTPS URL it can come from, tried in order.
///  - save_as: the name the image is saved under when it is not the vendor's own file name
///    (Hiren's keeps HBCD_PE_x64-v{version}.iso, the name S.A.K. gave it while the vendor's file
///    had no version in its name).
///  - checksum {algorithm: sha256|sha512|sha1|md5, format: sums|bare|clearsigned|var, entry,
///    var, quorum, sources [{url, signature}]}: where the vendor publishes the digest. An
///    unsigned checksum with quorum 2 must be published identically by two sources.
///  - signature {kind: openpgp|openssl-rsa-sha256, over: checksum|image, keys, urls}: the
///    vendor's signature, checked against the keys pinned in "keys" ({version} may name a key
///    per release).
///  - container {format: zip, member, save_as, checksum {algorithm, var}}: the image inside a
///    downloaded archive.
///  - line_watch {url, means}: a URL that answers once the vendor publishes a newer release line
///    than the one this entry follows; the freshness check reports it.
///  - display_version: how the version is shown (default "{version}").
///  - flash {method: ventoy, volume_label}: the image starts only from a Ventoy drive; an ISO
///    whose volume label matches volume_label (a regex) is never written to a drive raw.
///  - sak_tool: a program S.A.K. itself downloads and runs (Ventoy for Windows), not an image
///    offered in the download dialog; its boot firmware is "none".
/// "keys" maps a key id to {kind: openpgp|pem-rsa, file, fingerprint | spki_sha256, source,
/// published, note}; the loaded file must have exactly the pinned fingerprint.

#include "sak/openpgp.h"

#include <QByteArray>
#include <QDate>
#include <QList>
#include <QMap>
#include <QPair>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

namespace sak::image_catalog {

/// What a technician uses an image for; the dialog filters by it.
enum class Category : std::uint8_t {
    GeneralPurpose,
    Servers,
    Security,
    SystemRecovery,
    Antivirus,
    DiskTools,
    Diagnostics,
    Utilities,
    OtherDevices,
};

/// One discovery step (see the schema above).
struct DiscoveryStep {
    enum class Kind : std::uint8_t {
        Regex,
        Json,
        Derive,
        AnyOf,
    };
    Kind kind{Kind::Regex};
    QStringList urls;
    QString pattern;
    QString value;
    QString items;
    QList<QPair<QString, QString>> match;
    QList<QPair<QString, QString>> vars;
    QStringList order_by;
    QList<DiscoveryStep> alternatives;
};

struct ChecksumSource {
    QString url;
    QString signature_url;
};

struct ChecksumSpec {
    bool present{false};
    QString algorithm;
    QString format;
    QString entry;
    QString var;
    int quorum{1};
    QList<ChecksumSource> sources;
};

struct SignatureSpec {
    bool present{false};
    QString kind;
    QString over;
    QStringList keys;
    QStringList urls;
};

struct ContainerSpec {
    bool present{false};
    QString format;
    QString member;
    QString save_as;
    QString checksum_algorithm;
    QString checksum_var;
};

struct LineWatch {
    QString url;
    QString means;
};

/// One downloadable image.
struct Entry {
    QString id;
    QString name;
    Category category{Category::GeneralPurpose};
    QString description;
    QString homepage;
    QString notes;
    qint64 approximate_size_bytes{0};
    QString boot_firmware;
    bool secure_boot{false};
    QString pinned_version;
    QDate pinned_date;
    QMap<QString, QString> pinned_vars;
    QList<DiscoveryStep> discovery;
    bool rolling_file{false};
    QString display_version;
    QString file;
    QString save_as;  ///< Template; empty when the vendor's file name already names the release
    QStringList mirrors;
    ChecksumSpec checksum;
    SignatureSpec signature;
    ContainerSpec container;
    std::optional<LineWatch> line_watch;
    QString flash_method;        ///< "" (any way the flasher chooses) or "ventoy"
    QString flash_volume_label;  ///< Regex for the ISO volume label that identifies the image
    bool sak_tool{false};        ///< A program S.A.K. runs, not an image to offer
};

/// A vendor's signing key, pinned in the repository.
struct PinnedKey {
    QString id;
    QString kind;         ///< "openpgp" or "pem-rsa"
    QString fingerprint;  ///< OpenPGP primary fingerprint, upper-case hex
    QString spki_sha256;  ///< PEM: SHA-256 of the DER SubjectPublicKeyInfo, lower-case hex
    QString source;
    QString published;
    QByteArray data;                           ///< The key file as pinned
    QList<openpgp::Certificate> certificates;  ///< OpenPGP: the parsed, checked certificate
};

struct Catalog {
    QList<Entry> entries;
    QMap<QString, PinnedKey> keys;

    /// The entry with @p id, or nullptr.
    [[nodiscard]] const Entry* find(const QString& id) const;
};

/// Reads a file named relative to the catalog (a key file).
using ResourceReader = std::function<std::expected<QByteArray, QString>(const QString& path)>;

/// Parse and check a catalog. Fails closed on anything wrong: an unknown field value, a duplicate
/// id, a non-HTTPS URL, a key whose file does not have its pinned fingerprint, a signed entry with
/// no key, an entry with neither a checksum nor a member checksum.
[[nodiscard]] std::expected<Catalog, QString> parseCatalog(const QByteArray& json,
                                                           const ResourceReader& read_resource);

/// The catalog compiled into the program (:/image_catalog/catalog.json).
[[nodiscard]] std::expected<Catalog, QString> loadBuiltInCatalog();

/// The category's name as the dialog shows it.
[[nodiscard]] QString categoryName(Category category);

/// Every category, in the order the dialog lists them.
[[nodiscard]] QList<Category> allCategories();

}  // namespace sak::image_catalog
