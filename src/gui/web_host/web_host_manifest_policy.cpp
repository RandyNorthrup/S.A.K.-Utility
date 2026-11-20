// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_manifest_policy.cpp
/// @brief A TRUSTED bundle's manifest.json, the hash-pinned CSP built from it, and the check that
///        the compiled-in bundle is the one the manifest describes.

#include "sak/web_host_manifest.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QJsonValue>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>
#include <cmath>

namespace sak::web_host {

namespace {

constexpr auto kHashSourcePrefix = "'sha256-";
/// The manifest's keys (format 1).
constexpr auto kFormatKey = "format";
constexpr auto kFilesKey = "files";
constexpr auto kScriptsKey = "scripts";
constexpr auto kCspKey = "csp";
constexpr auto kPathKey = "path";
constexpr auto kBytesKey = "bytes";
constexpr auto kSha256Key = "sha256";
/// A file size is a JSON number; past 2^53 a double no longer holds every integer.
constexpr double kMaxExactJsonInteger = 9007199254740992.0;

QString manifestRefusal(const WebHostBundle& bundle, const QString& why) {
    return QStringLiteral("The %1 page's manifest.json %2").arg(bundleName(bundle), why);
}

const QRegularExpression& sha256HexPattern() {
    static const QRegularExpression kPattern(QStringLiteral("^[0-9a-f]{64}$"));
    return kPattern;
}

bool hasExactly(const QJsonObject& object, const QStringList& keys) {
    if (object.size() != keys.size()) {
        return false;
    }
    return std::ranges::all_of(keys,
                               [&object](const QString& key) { return object.contains(key); });
}

/// A file's path as the page would request it, checked by the interceptor's own rule.
bool isRequestablePath(const QString& path, const WebHostBundle& bundle) {
    QUrl url;
    url.setScheme(QLatin1String(kQrcScheme));
    url.setPath(bundle.qrc_prefix + path);
    return !path.isEmpty() && path != QLatin1String(kBundleManifestName) &&
           checkTrustedRequest(url, "GET", bundle).has_value();
}

/// A file entry is exactly {path: string, bytes: number, sha256: string}.
bool isFileShape(const QJsonValue& value) {
    const QJsonObject object = value.toObject();
    const QStringList keys{
        QLatin1String(kPathKey),
        QLatin1String(kBytesKey),
        QLatin1String(kSha256Key),
    };
    return value.isObject() && hasExactly(object, keys) &&
           object.value(QLatin1String(kPathKey)).isString() &&
           object.value(QLatin1String(kBytesKey)).isDouble() &&
           object.value(QLatin1String(kSha256Key)).isString();
}

std::expected<BundleFile, QString> parseFile(const QJsonValue& value, const WebHostBundle& bundle) {
    if (!isFileShape(value)) {
        return std::unexpected(manifestRefusal(
            bundle, QStringLiteral("lists a file that is not {path, bytes, sha256}.")));
    }
    const QJsonObject object = value.toObject();
    const QString path = object.value(QLatin1String(kPathKey)).toString();
    if (!isRequestablePath(path, bundle)) {
        return std::unexpected(
            manifestRefusal(bundle,
                            QStringLiteral("lists '%1', which is not a file of its own.")
                                .arg(path.left(kReasonUrlChars))));
    }
    const double size = object.value(QLatin1String(kBytesKey)).toDouble();
    if (size < 0 || size > kMaxExactJsonInteger || std::floor(size) != size) {
        return std::unexpected(manifestRefusal(
            bundle, QStringLiteral("gives %1 a size that is not a byte count.").arg(path)));
    }
    const QString hex = object.value(QLatin1String(kSha256Key)).toString();
    if (!sha256HexPattern().match(hex).hasMatch()) {
        return std::unexpected(manifestRefusal(
            bundle,
            QStringLiteral("gives %1 a SHA-256 that is not 64 lower-case hex digits.").arg(path)));
    }
    return BundleFile{
        .path = path,
        .bytes = static_cast<qint64>(size),
        .sha256 = QByteArray::fromHex(hex.toLatin1()),
    };
}

std::expected<QList<BundleFile>, QString> parseFiles(const QJsonValue& value,
                                                     const WebHostBundle& bundle) {
    const QJsonArray array = value.toArray();
    if (!value.isArray() || array.isEmpty() || array.size() > kMaxBundleFiles) {
        return std::unexpected(manifestRefusal(
            bundle, QStringLiteral("lists no files, or more than %1.").arg(kMaxBundleFiles)));
    }
    QList<BundleFile> files;
    for (const auto& each : array) {
        auto file = parseFile(QJsonValue(each), bundle);
        if (!file) {
            return std::unexpected(file.error());
        }
        // Sorted by path, each once: the bundle's build writes it so, and a second entry for one
        // path could otherwise pin two different files.
        if (!files.isEmpty() && files.last().path >= file->path) {
            return std::unexpected(manifestRefusal(
                bundle, QStringLiteral("lists %1 out of order or twice.").arg(file->path)));
        }
        files.append(std::move(*file));
    }
    return files;
}

std::expected<QStringList, QString> parseScripts(const QJsonValue& value,
                                                 const QList<BundleFile>& files,
                                                 const WebHostBundle& bundle) {
    const QJsonArray array = value.toArray();
    if (!value.isArray() || array.isEmpty() || array.size() > kMaxBundleScripts) {
        return std::unexpected(manifestRefusal(
            bundle, QStringLiteral("names no scripts, or more than %1.").arg(kMaxBundleScripts)));
    }
    QStringList scripts;
    for (const auto& each : array) {
        const QString path = each.toString();
        const bool listed = std::ranges::any_of(files, [&path](const BundleFile& file) {
            return file.path == path;
        });
        if (!each.isString() || !listed || scripts.contains(path)) {
            return std::unexpected(manifestRefusal(
                bundle,
                QStringLiteral("names a script '%1' that is not one of its files, or twice.")
                    .arg(path.left(kReasonUrlChars))));
        }
        scripts.append(path);
    }
    return scripts;
}

const BundleFile* findFile(const BundleManifest& manifest, const QString& path) {
    const auto found = std::ranges::find_if(manifest.files, [&path](const BundleFile& file) {
        return file.path == path;
    });
    return found == manifest.files.end() ? nullptr : &*found;
}

std::expected<QByteArray, QString> readResource(const WebHostBundle& bundle, const QString& path) {
    QFile file(QLatin1Char(':') + bundle.qrc_prefix + path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("The %1 page's file %2 could not be read.")
                                   .arg(bundleName(bundle), path));
    }
    return file.readAll();
}

/// Every file @p manifest lists reads from @p bundle's qrc: prefix with the listed bytes.
std::expected<void, QString> checkListedFiles(const WebHostBundle& bundle,
                                              const BundleManifest& manifest) {
    for (const BundleFile& file : manifest.files) {
        const auto bytes = readResource(bundle, file.path);
        if (!bytes) {
            return std::unexpected(bytes.error());
        }
        if (const auto same = checkBundleFile(manifest, file.path, *bytes); !same) {
            return std::unexpected(QStringLiteral("The %1 page cannot load: %2")
                                       .arg(bundleName(bundle), same.error()));
        }
    }
    return {};
}

}  // namespace

QString trustedCsp(const QList<QByteArray>& script_digests) {
    QStringList sources;
    for (const QByteArray& digest : script_digests) {
        sources.append(QLatin1String(kHashSourcePrefix) + QString::fromLatin1(digest.toBase64()) +
                       QLatin1Char('\''));
    }
    // Only the scripts' hashes: a script of any other bytes is refused, whatever its path. The
    // stylesheet and images stay qrc: (the interceptor admits the bundle's own prefix only).
    return QStringLiteral(
               "default-src 'none'; script-src %1; style-src qrc:; img-src qrc: data:; "
               "font-src qrc:; connect-src 'none'; frame-src 'none'; worker-src 'none'; "
               "media-src 'none'; manifest-src 'none'; object-src 'none'; base-uri 'none'; "
               "form-action 'none'; require-trusted-types-for 'script'; trusted-types %2")
        .arg(sources.join(QLatin1Char(' ')), QLatin1String(kTrustedTypesPolicyName));
}

std::expected<BundleManifest, QString> parseBundleManifest(const QByteArray& json,
                                                           const WebHostBundle& bundle) {
    if (json.size() > kMaxBundleManifestBytes) {
        return std::unexpected(manifestRefusal(bundle, QStringLiteral("is too large.")));
    }
    QJsonParseError error{};
    const QJsonDocument document = QJsonDocument::fromJson(json, &error);
    const QJsonObject root = document.object();
    const QStringList keys{
        QLatin1String(kFormatKey),
        QLatin1String(kFilesKey),
        QLatin1String(kScriptsKey),
        QLatin1String(kCspKey),
    };
    if (error.error != QJsonParseError::NoError || !document.isObject() ||
        !hasExactly(root, keys)) {
        return std::unexpected(
            manifestRefusal(bundle, QStringLiteral("is not {format, files, scripts, csp}.")));
    }
    if (!root.value(QLatin1String(kFormatKey)).isDouble() ||
        root.value(QLatin1String(kFormatKey)).toInt(-1) != kBundleManifestFormat) {
        return std::unexpected(manifestRefusal(
            bundle, QStringLiteral("is not format %1.").arg(kBundleManifestFormat)));
    }
    auto files = parseFiles(root.value(QLatin1String(kFilesKey)), bundle);
    if (!files) {
        return std::unexpected(files.error());
    }
    auto scripts = parseScripts(root.value(QLatin1String(kScriptsKey)), *files, bundle);
    if (!scripts) {
        return std::unexpected(scripts.error());
    }
    if (!root.value(QLatin1String(kCspKey)).isString()) {
        return std::unexpected(manifestRefusal(bundle, QStringLiteral("carries no csp string.")));
    }
    return BundleManifest{
        .files = std::move(*files),
        .scripts = std::move(*scripts),
        .csp = root.value(QLatin1String(kCspKey)).toString(),
    };
}

QString trustedCspFromManifest(const BundleManifest& manifest) {
    QList<QByteArray> digests;
    for (const QString& script : manifest.scripts) {
        const BundleFile* file = findFile(manifest, script);
        // parseBundleManifest admits only listed scripts; an empty digest pins nothing that runs.
        digests.append(file != nullptr ? file->sha256 : QByteArray());
    }
    return trustedCsp(digests);
}

std::expected<void, QString> checkBundleFile(const BundleManifest& manifest,
                                             const QString& path,
                                             const QByteArray& bytes) {
    const BundleFile* file = findFile(manifest, path);
    if (file == nullptr) {
        return std::unexpected(QStringLiteral("%1 is not listed in its page's manifest.json.")
                                   .arg(path.left(kReasonUrlChars)));
    }
    const QByteArray digest = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);
    if (bytes.size() != file->bytes || digest != file->sha256) {
        return std::unexpected(
            QStringLiteral(
                "%1 is not the file its page's manifest.json lists (%2 bytes, SHA-256 %3; "
                "the manifest says %4 bytes, %5).")
                .arg(path)
                .arg(bytes.size())
                .arg(QString::fromLatin1(digest.toHex()))
                .arg(file->bytes)
                .arg(QString::fromLatin1(file->sha256.toHex())));
    }
    return {};
}

std::expected<QString, QString> checkTrustedBundle(const WebHostBundle& bundle) {
    if (const auto checked = checkBundle(bundle); !checked) {
        return std::unexpected(checked.error());
    }
    const auto json = readResource(bundle, QLatin1String(kBundleManifestName));
    if (!json) {
        return std::unexpected(json.error());
    }
    const auto manifest = parseBundleManifest(*json, bundle);
    if (!manifest) {
        return std::unexpected(manifest.error());
    }
    const QString csp = trustedCspFromManifest(*manifest);
    if (manifest->csp != csp) {
        return std::unexpected(manifestRefusal(
            bundle, QStringLiteral("carries a csp other than the one its scripts' hashes make.")));
    }
    if (const auto files = checkListedFiles(bundle, *manifest); !files) {
        return std::unexpected(files.error());
    }
    if (findFile(*manifest, bundle.entry) == nullptr) {
        return std::unexpected(manifestRefusal(
            bundle, QStringLiteral("does not list the entry file %1.").arg(bundle.entry)));
    }
    const auto entry = readResource(bundle, bundle.entry);
    if (!entry) {
        return std::unexpected(entry.error());
    }
    if (const auto fit = checkEntryPage(*entry, csp); !fit) {
        return std::unexpected(fit.error());
    }
    // A copy (csp is const): the caller keeps the policy the entry was checked against.
    return QString(csp);
}

}  // namespace sak::web_host
