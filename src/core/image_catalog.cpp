// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file image_catalog.cpp
/// @brief Loads and checks the download library (resources/image_catalog/catalog.json).

#include "sak/image_catalog.h"

#include "sak/layout_constants.h"
#include "sak/openpgp_packets.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <array>

namespace sak::image_catalog {

namespace {

constexpr int kSupportedSchema = 1;
constexpr int kMaxQuorum = 4;
constexpr qsizetype kMaxCatalogBytes = qsizetype{4} * 1024 * 1024;
QString kBuiltInRoot() {
    return QStringLiteral(":/image_catalog/");
}

struct CategoryName {
    Category category;
    const char* key;
    const char* display;
};

constexpr std::array<CategoryName, 9> kCategories{
    {
        {.category = Category::GeneralPurpose, .key = "general", .display = "Linux Desktops"},
        {.category = Category::Servers, .key = "servers", .display = "Servers & Appliances"},
        {.category = Category::Security, .key = "security", .display = "Security & Privacy"},
        {.category = Category::SystemRecovery, .key = "recovery", .display = "System Recovery"},
        {.category = Category::Antivirus, .key = "antivirus", .display = "Antivirus Rescue"},
        {.category = Category::DiskTools, .key = "disk", .display = "Disk Tools"},
        {
            .category = Category::Diagnostics,
            .key = "diagnostics",
            .display = "Memory & Hardware Tests",
        },
        {.category = Category::Utilities, .key = "utilities", .display = "Utilities"},
        {.category = Category::OtherDevices, .key = "devices", .display = "Other Devices"},
    },
};

const QStringList& kChecksumAlgorithms() {
    static const QStringList kList{
        QStringLiteral("sha256"),
        QStringLiteral("sha512"),
        QStringLiteral("sha1"),
        QStringLiteral("md5"),
    };
    return kList;
}
const QStringList& kChecksumFormats() {
    static const QStringList kList{
        QStringLiteral("sums"),
        QStringLiteral("bare"),
        QStringLiteral("clearsigned"),
        QStringLiteral("var"),
    };
    return kList;
}

/// A failure while reading one entry, prefixed with where it was.
QString located(const QString& where, const QString& what) {
    return QStringLiteral("Image catalog %1: %2").arg(where, what);
}

/// A URL template must be HTTPS, or begin with a variable that discovery fills with one (the
/// resolver checks the expanded URL again).
bool isHttpsTemplate(const QString& url) {
    return url.startsWith(QStringLiteral("https://")) || url.startsWith(QLatin1Char('{'));
}

std::expected<QStringList, QString> urlList(const QJsonValue& value, const QString& where) {
    QStringList urls;
    for (const QJsonValue item : value.toArray()) {
        const QString url = item.toString();
        if (!isHttpsTemplate(url)) {
            return std::unexpected(located(where, QStringLiteral("not an HTTPS URL: %1").arg(url)));
        }
        urls.append(url);
    }
    return urls;
}

QList<QPair<QString, QString>> stringPairs(const QJsonObject& object) {
    QList<QPair<QString, QString>> pairs;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        pairs.append({it.key(), it.value().toString()});
    }
    return pairs;
}

std::expected<void, QString> checkRegex(const QString& pattern, const QString& where) {
    if (pattern.isEmpty() || !QRegularExpression(pattern).isValid()) {
        return std::unexpected(located(where, QStringLiteral("bad pattern: %1").arg(pattern)));
    }
    return {};
}

std::expected<DiscoveryStep, QString> parseStep(const QJsonObject& object, const QString& where);

std::expected<DiscoveryStep, QString> parseAnyOf(const QJsonArray& alternatives,
                                                 const QString& where) {
    DiscoveryStep step;
    step.kind = DiscoveryStep::Kind::AnyOf;
    for (const QJsonValue alternative : alternatives) {
        auto parsed = parseStep(alternative.toObject(), where);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        step.alternatives.append(std::move(*parsed));
    }
    if (step.alternatives.isEmpty()) {
        return std::unexpected(located(where, QStringLiteral("any_of has no alternatives")));
    }
    return step;
}

std::expected<DiscoveryStep, QString> parseJsonStep(DiscoveryStep step,
                                                    const QJsonObject& object,
                                                    const QString& where) {
    step.kind = DiscoveryStep::Kind::Json;
    step.items = object.value(QStringLiteral("items")).toString();
    step.match = stringPairs(object.value(QStringLiteral("match")).toObject());
    step.vars = stringPairs(object.value(QStringLiteral("vars")).toObject());
    if (step.match.isEmpty()) {
        return std::unexpected(located(where, QStringLiteral("a json step needs \"match\"")));
    }
    for (const auto& [field, pattern] : std::as_const(step.match)) {
        if (auto valid = checkRegex(pattern, where); !valid) {
            return std::unexpected(valid.error());
        }
    }
    return step;
}

std::expected<DiscoveryStep, QString> parseStep(const QJsonObject& object, const QString& where) {
    if (object.contains(QStringLiteral("any_of"))) {
        return parseAnyOf(object.value(QStringLiteral("any_of")).toArray(), where);
    }
    DiscoveryStep step;
    const auto urls = urlList(object.value(QStringLiteral("urls")), where);
    if (!urls) {
        return std::unexpected(urls.error());
    }
    step.urls = *urls;
    for (const QJsonValue name : object.value(QStringLiteral("order_by")).toArray()) {
        step.order_by.append(name.toString());
    }
    const QString type = object.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("json")) {
        return step.urls.isEmpty() ? std::unexpected(located(where, QStringLiteral("no urls")))
                                   : parseJsonStep(std::move(step), object, where);
    }
    step.pattern = object.value(QStringLiteral("pattern")).toString();
    if (auto valid = checkRegex(step.pattern, where); !valid) {
        return std::unexpected(valid.error());
    }
    if (type == QStringLiteral("derive")) {
        step.kind = DiscoveryStep::Kind::Derive;
        step.value = object.value(QStringLiteral("value")).toString();
        return step;
    }
    if (type != QStringLiteral("regex") || step.urls.isEmpty()) {
        return std::unexpected(located(where, QStringLiteral("unknown or incomplete step")));
    }
    step.kind = DiscoveryStep::Kind::Regex;
    return step;
}

bool isCompleteChecksum(const ChecksumSpec& spec) {
    const bool known = kChecksumAlgorithms().contains(spec.algorithm) &&
                       kChecksumFormats().contains(spec.format);
    const bool from_listing = spec.format == QStringLiteral("var");
    const bool has_source = from_listing ? !spec.var.isEmpty() : !spec.sources.isEmpty();
    const bool quorum_possible = spec.quorum >= 1 && spec.quorum <= kMaxQuorum &&
                                 spec.quorum <= spec.sources.size() + 1;
    return known && has_source && quorum_possible;
}

bool isHttpsSource(const ChecksumSource& source) {
    return isHttpsTemplate(source.url) &&
           (source.signature_url.isEmpty() || isHttpsTemplate(source.signature_url));
}

bool isCompleteSignature(const SignatureSpec& spec) {
    const bool known_kind = spec.kind == QStringLiteral("openpgp") ||
                            spec.kind == QStringLiteral("openssl-rsa-sha256");
    const bool over_image = spec.over == QStringLiteral("image");
    const bool known_over = over_image || spec.over == QStringLiteral("checksum");
    // A signature over the image is OpenPGP and needs the URLs to fetch it from.
    const bool image_ready = !over_image ||
                             (!spec.urls.isEmpty() && spec.kind == QStringLiteral("openpgp"));
    return known_kind && known_over && !spec.keys.isEmpty() && image_ready;
}

std::expected<ChecksumSpec, QString> parseChecksum(const QJsonObject& object,
                                                   const QString& where) {
    ChecksumSpec spec;
    if (object.isEmpty()) {
        return spec;
    }
    spec.present = true;
    spec.algorithm = object.value(QStringLiteral("algorithm")).toString();
    spec.format = object.value(QStringLiteral("format")).toString(QStringLiteral("sums"));
    spec.entry = object.value(QStringLiteral("entry")).toString(QStringLiteral("{file}"));
    spec.var = object.value(QStringLiteral("var")).toString();
    spec.quorum = object.value(QStringLiteral("quorum")).toInt(1);
    for (const QJsonValue value : object.value(QStringLiteral("sources")).toArray()) {
        const QJsonObject source = value.toObject();
        spec.sources.append({
            .url = source.value(QStringLiteral("url")).toString(),
            .signature_url = source.value(QStringLiteral("signature")).toString(),
        });
    }
    if (!isCompleteChecksum(spec)) {
        return std::unexpected(located(where, QStringLiteral("incomplete checksum")));
    }
    if (!std::ranges::all_of(spec.sources, isHttpsSource)) {
        return std::unexpected(located(where, QStringLiteral("checksum URL is not HTTPS")));
    }
    return spec;
}

std::expected<SignatureSpec, QString> parseSignature(const QJsonObject& object,
                                                     const QString& where) {
    SignatureSpec spec;
    if (object.isEmpty()) {
        return spec;
    }
    spec.present = true;
    spec.kind = object.value(QStringLiteral("kind")).toString();
    spec.over = object.value(QStringLiteral("over")).toString();
    for (const QJsonValue key : object.value(QStringLiteral("keys")).toArray()) {
        spec.keys.append(key.toString());
    }
    const auto urls = urlList(object.value(QStringLiteral("urls")), where);
    if (!urls) {
        return std::unexpected(urls.error());
    }
    spec.urls = *urls;
    if (!isCompleteSignature(spec)) {
        return std::unexpected(located(where, QStringLiteral("incomplete signature")));
    }
    return spec;
}

ContainerSpec parseContainer(const QJsonObject& object) {
    ContainerSpec spec;
    if (object.isEmpty()) {
        return spec;
    }
    spec.present = true;
    spec.format = object.value(QStringLiteral("format")).toString();
    spec.member = object.value(QStringLiteral("member")).toString();
    spec.save_as = object.value(QStringLiteral("save_as")).toString(spec.member);
    const QJsonObject checksum = object.value(QStringLiteral("checksum")).toObject();
    spec.checksum_algorithm = checksum.value(QStringLiteral("algorithm")).toString();
    spec.checksum_var = checksum.value(QStringLiteral("var")).toString();
    return spec;
}

std::optional<Category> categoryFromKey(const QString& key) {
    for (const CategoryName& name : kCategories) {
        if (key == QLatin1String(name.key)) {
            return name.category;
        }
    }
    return std::nullopt;
}

void readDescriptiveFields(const QJsonObject& object, Entry& entry) {
    entry.name = object.value(QStringLiteral("name")).toString();
    entry.description = object.value(QStringLiteral("description")).toString();
    entry.homepage = object.value(QStringLiteral("homepage")).toString();
    entry.notes = object.value(QStringLiteral("notes")).toString();
    entry.approximate_size_bytes =
        static_cast<qint64>(object.value(QStringLiteral("approximate_size_mib")).toDouble()) *
        sak::kBytesPerMB;
    const QJsonObject boot = object.value(QStringLiteral("boot")).toObject();
    entry.boot_firmware = boot.value(QStringLiteral("firmware")).toString();
    entry.secure_boot = boot.value(QStringLiteral("secure_boot")).toBool();
    entry.display_version =
        object.value(QStringLiteral("display_version")).toString(QStringLiteral("{version}"));
    const QJsonObject watch = object.value(QStringLiteral("line_watch")).toObject();
    if (!watch.isEmpty()) {
        entry.line_watch = LineWatch{
            .url = watch.value(QStringLiteral("url")).toString(),
            .means = watch.value(QStringLiteral("means")).toString(),
        };
    }
}

std::expected<void, QString> readPinned(const QJsonObject& pinned, Entry& entry) {
    entry.pinned_version = pinned.value(QStringLiteral("version")).toString();
    entry.pinned_date = QDate::fromString(pinned.value(QStringLiteral("date")).toString(),
                                          Qt::ISODate);
    const QJsonObject vars = pinned.value(QStringLiteral("vars")).toObject();
    for (auto it = vars.constBegin(); it != vars.constEnd(); ++it) {
        entry.pinned_vars.insert(it.key(), it.value().toString());
    }
    if (entry.pinned_version.isEmpty() || !entry.pinned_date.isValid()) {
        return std::unexpected(
            located(entry.id, QStringLiteral("pinned needs a version and a date")));
    }
    return {};
}

std::expected<void, QString> readDownload(const QJsonObject& object, Entry& entry) {
    const QString where = entry.id;
    const QJsonArray steps = object.value(QStringLiteral("discovery")).toArray();
    for (const QJsonValue value : steps) {
        auto step = parseStep(value.toObject(), where);
        if (!step) {
            return std::unexpected(step.error());
        }
        entry.discovery.append(std::move(*step));
    }
    entry.rolling_file = object.value(QStringLiteral("rolling_file")).toBool();
    entry.file = object.value(QStringLiteral("file")).toString();
    entry.save_as = object.value(QStringLiteral("save_as")).toString();
    auto mirrors = urlList(object.value(QStringLiteral("mirrors")), where);
    if (!mirrors) {
        return std::unexpected(mirrors.error());
    }
    auto checksum = parseChecksum(object.value(QStringLiteral("checksum")).toObject(), where);
    if (!checksum) {
        return std::unexpected(checksum.error());
    }
    auto signature = parseSignature(object.value(QStringLiteral("signature")).toObject(), where);
    if (!signature) {
        return std::unexpected(signature.error());
    }
    entry.mirrors = *mirrors;
    entry.checksum = *checksum;
    entry.signature = *signature;
    entry.container = parseContainer(object.value(QStringLiteral("container")).toObject());
    const QJsonObject flash = object.value(QStringLiteral("flash")).toObject();
    entry.flash_method = flash.value(QStringLiteral("method")).toString();
    entry.flash_volume_label = flash.value(QStringLiteral("volume_label")).toString();
    entry.sak_tool = object.value(QStringLiteral("sak_tool")).toBool();
    return {};
}

/// The flash rule and the tool flag: a Ventoy-only image names the volume label that identifies
/// it, and only a S.A.K. tool may have no boot firmware. Empty when they hold together.
QString flashProblem(const Entry& entry) {
    if (!entry.flash_method.isEmpty() && entry.flash_method != QStringLiteral("ventoy")) {
        return QStringLiteral("unknown flash method %1").arg(entry.flash_method);
    }
    if (entry.flash_method.isEmpty() != entry.flash_volume_label.isEmpty() ||
        (!entry.flash_volume_label.isEmpty() &&
         !QRegularExpression(entry.flash_volume_label).isValid())) {
        return QStringLiteral("a Ventoy-only image needs a valid volume_label, and only it");
    }
    if (entry.sak_tool != (entry.boot_firmware == QStringLiteral("none"))) {
        return QStringLiteral("boot firmware \"none\" is for a sak_tool, and only for one");
    }
    return {};
}

/// How the entry's image is proved: a checksum, or a checksum of the image inside its archive,
/// and a clearsigned checksum only with its signature. Empty when it holds together.
QString integrityProblem(const Entry& entry) {
    const bool member_checked = entry.container.present &&
                                !entry.container.checksum_algorithm.isEmpty();
    if (!entry.checksum.present && !member_checked) {
        return QStringLiteral("has no checksum at all");
    }
    if (entry.checksum.format == QStringLiteral("clearsigned") &&
        (!entry.signature.present || entry.signature.over != QStringLiteral("checksum"))) {
        return QStringLiteral("a clearsigned checksum needs its OpenPGP signature");
    }
    if (entry.container.present &&
        (entry.container.format != QStringLiteral("zip") || entry.container.member.isEmpty())) {
        return QStringLiteral("unsupported container");
    }
    return {};
}

/// Rules that tie an entry's parts together.
std::expected<void, QString> checkEntry(const Entry& entry, const QMap<QString, PinnedKey>& keys) {
    QString problem;
    if (entry.file.isEmpty() || entry.mirrors.isEmpty()) {
        problem = QStringLiteral("needs a file and at least one mirror");
    } else if (entry.discovery.isEmpty() != entry.rolling_file) {
        problem = QStringLiteral("must have discovery steps, or be a rolling file, not both");
    } else {
        problem = integrityProblem(entry);
    }
    if (problem.isEmpty()) {
        problem = flashProblem(entry);
    }
    for (const QString& key : entry.signature.keys) {
        if (problem.isEmpty() && !key.contains(QLatin1Char('{')) && !keys.contains(key)) {
            problem = QStringLiteral("names key %1, which is not pinned").arg(key);
        }
    }
    if (!problem.isEmpty()) {
        return std::unexpected(located(entry.id, problem));
    }
    return {};
}

std::expected<Entry, QString> parseEntry(const QJsonObject& object,
                                         const QMap<QString, PinnedKey>& keys) {
    Entry entry;
    entry.id = object.value(QStringLiteral("id")).toString();
    const auto category = categoryFromKey(object.value(QStringLiteral("category")).toString());
    if (entry.id.isEmpty() || !category) {
        return std::unexpected(
            located(entry.id, QStringLiteral("needs an id and a known category")));
    }
    entry.category = *category;
    readDescriptiveFields(object, entry);
    if (entry.name.isEmpty() || entry.description.isEmpty() || entry.boot_firmware.isEmpty()) {
        return std::unexpected(
            located(entry.id, QStringLiteral("needs a name, description, boot")));
    }
    if (auto pinned = readPinned(object.value(QStringLiteral("pinned")).toObject(), entry);
        !pinned) {
        return std::unexpected(pinned.error());
    }
    if (auto download = readDownload(object, entry); !download) {
        return std::unexpected(download.error());
    }
    if (auto checked = checkEntry(entry, keys); !checked) {
        return std::unexpected(checked.error());
    }
    return entry;
}

/// The key file must be exactly the pinned key: one certificate whose primary fingerprint is the
/// pinned one, or (PEM) the DER whose SHA-256 is the pinned one.
std::expected<void, QString> checkKeyMaterial(PinnedKey& key) {
    if (key.kind == QStringLiteral("pem-rsa")) {
        const QString text = QString::fromLatin1(key.data);
        QString base64 = text;
        base64.remove(QStringLiteral("-----BEGIN PUBLIC KEY-----"));
        base64.remove(QStringLiteral("-----END PUBLIC KEY-----"));
        base64.remove(QRegularExpression(QStringLiteral("\\s")));
        const QByteArray der = QByteArray::fromBase64(base64.toLatin1());
        const QString actual =
            QString::fromLatin1(QCryptographicHash::hash(der, QCryptographicHash::Sha256).toHex());
        if (actual != key.spki_sha256.toLower()) {
            return std::unexpected(
                located(key.id, QStringLiteral("PEM key does not match its pin")));
        }
        return {};
    }
    auto certificates = openpgp::parseCertificates(key.data);
    if (!certificates) {
        return std::unexpected(located(key.id, certificates.error()));
    }
    if (certificates->size() != 1 ||
        openpgp::hexOf(certificates->first().primary.packet.fingerprint) !=
            key.fingerprint.toUpper()) {
        return std::unexpected(located(
            key.id,
            QStringLiteral("the key file is not the pinned fingerprint %1").arg(key.fingerprint)));
    }
    key.certificates = std::move(*certificates);
    return {};
}

std::expected<QMap<QString, PinnedKey>, QString> parseKeys(const QJsonObject& object,
                                                           const ResourceReader& read_resource) {
    QMap<QString, PinnedKey> keys;
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        const QJsonObject value = it.value().toObject();
        PinnedKey key;
        key.id = it.key();
        key.kind = value.value(QStringLiteral("kind")).toString();
        key.fingerprint = value.value(QStringLiteral("fingerprint")).toString();
        key.spki_sha256 = value.value(QStringLiteral("spki_sha256")).toString();
        key.source = value.value(QStringLiteral("source")).toString();
        key.published = value.value(QStringLiteral("published")).toString();
        auto data = read_resource(value.value(QStringLiteral("file")).toString());
        if (!data) {
            return std::unexpected(located(key.id, data.error()));
        }
        key.data = *data;
        if (auto checked = checkKeyMaterial(key); !checked) {
            return std::unexpected(checked.error());
        }
        keys.insert(key.id, key);
    }
    return keys;
}

}  // namespace

const Entry* Catalog::find(const QString& id) const {
    for (const Entry& entry : entries) {
        if (entry.id == id) {
            return &entry;
        }
    }
    return nullptr;
}

std::expected<Catalog, QString> parseCatalog(const QByteArray& json,
                                             const ResourceReader& read_resource) {
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) {
        return std::unexpected(
            QStringLiteral("Image catalog is not valid JSON: %1").arg(error.errorString()));
    }
    const QJsonObject root = document.object();
    if (root.value(QStringLiteral("schema")).toInt() != kSupportedSchema) {
        return std::unexpected(QStringLiteral("Image catalog has an unknown schema"));
    }
    auto keys = parseKeys(root.value(QStringLiteral("keys")).toObject(), read_resource);
    if (!keys) {
        return std::unexpected(keys.error());
    }
    Catalog catalog;
    catalog.keys = std::move(*keys);
    QSet<QString> ids;
    for (const QJsonValue value : root.value(QStringLiteral("entries")).toArray()) {
        auto entry = parseEntry(value.toObject(), catalog.keys);
        if (!entry) {
            return std::unexpected(entry.error());
        }
        if (ids.contains(entry->id)) {
            return std::unexpected(located(entry->id, QStringLiteral("duplicate id")));
        }
        ids.insert(entry->id);
        catalog.entries.append(std::move(*entry));
    }
    if (catalog.entries.isEmpty()) {
        return std::unexpected(QStringLiteral("Image catalog has no entries"));
    }
    return catalog;
}

std::expected<Catalog, QString> loadBuiltInCatalog() {
    const auto read = [](const QString& path) -> std::expected<QByteArray, QString> {
        if (path.contains(QStringLiteral(".."))) {
            return std::unexpected(QStringLiteral("refused path %1").arg(path));
        }
        QFile file(kBuiltInRoot() + path);
        if (!file.open(QIODevice::ReadOnly)) {
            return std::unexpected(QStringLiteral("cannot read %1").arg(path));
        }
        return file.read(kMaxCatalogBytes);
    };
    const auto json = read(QStringLiteral("catalog.json"));
    if (!json) {
        return std::unexpected(
            QStringLiteral("The image catalog is missing from this build: %1").arg(json.error()));
    }
    return parseCatalog(*json, read);
}

QString categoryName(Category category) {
    for (const CategoryName& name : kCategories) {
        if (name.category == category) {
            return QString::fromLatin1(name.display);
        }
    }
    return {};
}

QList<Category> allCategories() {
    QList<Category> categories;
    for (const CategoryName& name : kCategories) {
        categories.append(name.category);
    }
    return categories;
}

}  // namespace sak::image_catalog
