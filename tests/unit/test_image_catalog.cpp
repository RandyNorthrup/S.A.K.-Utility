// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_image_catalog.cpp
/// @brief The download library as compiled into the program: every key is exactly its pinned
///        fingerprint, every entry is proved by a checksum (and by the vendor's signature wherever
///        the vendor signs), every URL is HTTPS, and every pinned fallback can actually be built.
///        Then the loader refusing a library that is wrong anywhere.

#include "sak/checksum_file.h"
#include "sak/image_catalog.h"
#include "sak/image_release_resolver.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QtTest/QtTest>

using sak::image_catalog::Catalog;

namespace {

std::expected<QByteArray, QString> readBuiltIn(const QString& path) {
    QFile file(QStringLiteral(":/image_catalog/") + path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::unexpected(QStringLiteral("cannot read %1").arg(path));
    }
    return file.readAll();
}

QJsonObject builtInJson() {
    return QJsonDocument::fromJson(*readBuiltIn("catalog.json")).object();
}

std::expected<Catalog, QString> parse(const QJsonObject& root) {
    return sak::image_catalog::parseCatalog(QJsonDocument(root).toJson(), readBuiltIn);
}

/// The built-in library with entry @p index replaced by what @p change makes of it.
template <typename Change>
std::expected<Catalog, QString> parseWithEntryChanged(int index, Change change) {
    QJsonObject root = builtInJson();
    QJsonArray entries = root.value("entries").toArray();
    QJsonObject entry = entries.at(index).toObject();
    change(entry);
    entries.replace(index, entry);
    root.insert("entries", entries);
    return parse(root);
}

/// The built-in library, or an empty one when it does not load: theBuiltInLibraryLoads and
/// everyKeyIsItsPinnedFingerprint then fail with the reason, rather than the whole run stopping at
/// a qFatal that a crash-aware runner cannot tell from a broken harness.
const Catalog& catalog() {
    static const Catalog loaded = [] {
        auto parsed = sak::image_catalog::loadBuiltInCatalog();
        if (!parsed) {
            qCritical("catalog: %s", qPrintable(parsed.error()));
            return Catalog{};
        }
        return *parsed;
    }();
    return loaded;
}

}  // namespace

class TestImageCatalog : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theBuiltInLibraryLoads();
    void everyKeyIsItsPinnedFingerprint();
    void everyVendorThatSignsIsCheckedBySignature();
    void everyEntryIsProvedByAChecksum();
    void everyUrlIsHttps();
    void everyCategoryHasAnImage();
    void everyPinnedFallbackCanBeBuilt();
    void aDuplicateIdIsRefused();
    void aKeyFileThatIsNotItsFingerprintIsRefused();
    void aPlainHttpMirrorIsRefused();
    void aClearsignedChecksumWithoutItsSignatureIsRefused();
    void anUnpinnedKeyIsRefused();
    void anEntryWithNoChecksumIsRefused();
    void anEntryWithNeitherDiscoveryNorARollingFileIsRefused();
    void anUnknownSchemaIsRefused();
    void hirensIsVentoyOnlyAndKnownByItsVolumeLabel();
    void aFlashRuleThatDoesNotHoldTogetherIsRefused();
    void checksumFilesOfEveryShapeAreRead();
};

void TestImageCatalog::theBuiltInLibraryLoads() {
    const auto loaded = sak::image_catalog::loadBuiltInCatalog();
    QVERIFY2(loaded, qPrintable(loaded ? QString() : loaded.error()));
    QCOMPARE(loaded->entries.size(), 33);
    QSet<QString> ids;
    for (const auto& entry : loaded->entries) {
        QVERIFY2(!ids.contains(entry.id), qPrintable(entry.id));
        ids.insert(entry.id);
    }
}

void TestImageCatalog::everyKeyIsItsPinnedFingerprint() {
    QCOMPARE(catalog().keys.size(), 19);
    for (const auto& key : catalog().keys) {
        if (key.kind == QStringLiteral("pem-rsa")) {
            QVERIFY(!key.spki_sha256.isEmpty());
            continue;
        }
        QCOMPARE(key.certificates.size(), 1);
        QCOMPARE(sak::openpgp::hexOf(key.certificates.first().primary.packet.fingerprint),
                 key.fingerprint);
        QVERIFY2(!key.published.isEmpty(), qPrintable(key.id));
    }
}

// Each of these vendors signs; dropping a signature from its entry would quietly downgrade it.
void TestImageCatalog::everyVendorThatSignsIsCheckedBySignature() {
    const QStringList signed_by_vendor{"ubuntu-desktop",
                                       "ubuntu-server",
                                       "kubuntu",
                                       "linuxmint-cinnamon",
                                       "fedora-workstation",
                                       "debian-live-gnome",
                                       "debian-netinst",
                                       "arch-linux",
                                       "kali-linux",
                                       "tails",
                                       "opensuse-tumbleweed",
                                       "opensuse-leap",
                                       "popos-intel",
                                       "popos-nvidia",
                                       "systemrescue",
                                       "clonezilla",
                                       "gparted-live",
                                       "proxmox-ve",
                                       "proxmox-backup-server",
                                       "truenas-ce",
                                       "opnsense",
                                       "raspberrypi-os",
                                       "raspberrypi-os-lite"};
    for (const auto& entry : catalog().entries) {
        QCOMPARE(entry.signature.present, signed_by_vendor.contains(entry.id));
    }
}

void TestImageCatalog::everyEntryIsProvedByAChecksum() {
    for (const auto& entry : catalog().entries) {
        const bool member = entry.container.present &&
                            !entry.container.checksum_algorithm.isEmpty();
        QVERIFY2(entry.checksum.present || member, qPrintable(entry.id));
        if (entry.checksum.present && !entry.signature.present && entry.checksum.quorum < 2) {
            // Unsigned, from one source: allowed only where the vendor gives nothing more.
            QVERIFY2(QStringList({"rescuezilla",
                                  "drweb-livedisk",
                                  "shredos",
                                  "memtest86plus",
                                  "ventoy",
                                  "hirens-bootcd-pe",
                                  "ventoy-windows",
                                  // Google's recovery list: a SHA-1 of the download, nothing more.
                                  "chromeos-flex"})
                         .contains(entry.id),
                     qPrintable(entry.id));
        }
    }
}

void TestImageCatalog::everyUrlIsHttps() {
    for (const auto& entry : catalog().entries) {
        QStringList urls = entry.mirrors;
        for (const auto& step : entry.discovery) {
            urls.append(step.urls);
            for (const auto& alternative : step.alternatives) {
                urls.append(alternative.urls);
            }
        }
        for (const auto& source : entry.checksum.sources) {
            urls << source.url << source.signature_url;
        }
        urls.append(entry.signature.urls);
        for (const QString& url : urls) {
            QVERIFY2(url.isEmpty() || url.startsWith("https://") || url.startsWith('{'),
                     qPrintable(entry.id + ": " + url));
        }
    }
}

void TestImageCatalog::everyCategoryHasAnImage() {
    for (const auto category : sak::image_catalog::allCategories()) {
        bool used = false;
        for (const auto& entry : catalog().entries) {
            used = used || entry.category == category;
        }
        QVERIFY2(used, qPrintable(sak::image_catalog::categoryName(category)));
    }
}

// The fallback is only worth something if the pin carries every variable the templates use.
void TestImageCatalog::everyPinnedFallbackCanBeBuilt() {
    for (const auto& entry : catalog().entries) {
        auto vars = entry.pinned_vars;
        vars.insert("version", entry.pinned_version);
        vars.insert("date", entry.pinned_date.toString(Qt::ISODate));
        const auto file = sak::image_catalog::expandTemplate(entry.file, vars);
        QVERIFY2(file, qPrintable(entry.id + ": " + (file ? QString() : file.error())));
        vars.insert("file", *file);
        for (const QString& mirror : entry.mirrors) {
            const auto url = sak::image_catalog::expandTemplate(mirror, vars);
            QVERIFY2(url && url->startsWith("https://"), qPrintable(entry.id + ": " + mirror));
        }
        for (const auto& source : entry.checksum.sources) {
            QVERIFY2(sak::image_catalog::expandTemplate(source.url, vars), qPrintable(entry.id));
        }
        QVERIFY2(sak::image_catalog::expandTemplate(entry.display_version, vars),
                 qPrintable(entry.id));
    }
}

void TestImageCatalog::aDuplicateIdIsRefused() {
    const auto parsed = parseWithEntryChanged(1, [](QJsonObject& entry) {
        entry.insert("id", builtInJson().value("entries").toArray().at(0).toObject().value("id"));
    });
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains("duplicate"), qPrintable(parsed.error()));
}

void TestImageCatalog::aKeyFileThatIsNotItsFingerprintIsRefused() {
    QJsonObject root = builtInJson();
    QJsonObject keys = root.value("keys").toObject();
    QJsonObject ubuntu = keys.value("ubuntu-cdimage-2012").toObject();
    ubuntu.insert("file", "keys/debian-cd.asc");  // a real key, but not the pinned one
    keys.insert("ubuntu-cdimage-2012", ubuntu);
    root.insert("keys", keys);
    const auto parsed = parse(root);
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains("843938DF228D22F7B3742BC0D94AA3F0EFE21092"),
             qPrintable(parsed.error()));
}

void TestImageCatalog::aPlainHttpMirrorIsRefused() {
    const auto parsed = parseWithEntryChanged(0, [](QJsonObject& entry) {
        entry.insert("mirrors", QJsonArray{"http://releases.ubuntu.com/{version}/{file}"});
    });
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains("HTTPS"), qPrintable(parsed.error()));
}

void TestImageCatalog::aClearsignedChecksumWithoutItsSignatureIsRefused() {
    int fedora = -1;
    const QJsonArray entries = builtInJson().value("entries").toArray();
    for (int i = 0; i < entries.size(); ++i) {
        if (entries.at(i).toObject().value("id") == QStringLiteral("fedora-workstation")) {
            fedora = i;
        }
    }
    QVERIFY(fedora >= 0);
    const auto parsed =
        parseWithEntryChanged(fedora, [](QJsonObject& entry) { entry.remove("signature"); });
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains("clearsigned"), qPrintable(parsed.error()));
}

void TestImageCatalog::anUnpinnedKeyIsRefused() {
    const auto parsed = parseWithEntryChanged(0, [](QJsonObject& entry) {
        QJsonObject signature = entry.value("signature").toObject();
        signature.insert("keys", QJsonArray{"nobody-2030"});
        entry.insert("signature", signature);
    });
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains("nobody-2030"), qPrintable(parsed.error()));
}

void TestImageCatalog::anEntryWithNoChecksumIsRefused() {
    const auto parsed = parseWithEntryChanged(0, [](QJsonObject& entry) {
        entry.remove("checksum");
        entry.remove("signature");
    });
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains("no checksum"), qPrintable(parsed.error()));
}

void TestImageCatalog::anEntryWithNeitherDiscoveryNorARollingFileIsRefused() {
    const auto parsed = parseWithEntryChanged(0, [](QJsonObject& entry) {
        entry.insert("discovery", QJsonArray{});
    });
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains("discovery"), qPrintable(parsed.error()));
}

// Hiren's BootCD PE starts only from a Ventoy drive (owner's ruling, v0.9.4). The flasher knows a
// copy on disk by its ISO volume label, "HBCD_PE_x64" in v1.0.8 and "HBCD_PE_X64" in v2.0.3,
// whatever the file is called.
void TestImageCatalog::hirensIsVentoyOnlyAndKnownByItsVolumeLabel() {
    QStringList ventoy_only;
    QStringList tools;
    for (const auto& entry : catalog().entries) {
        if (!entry.flash_method.isEmpty()) {
            ventoy_only.append(entry.id);
        }
        if (entry.sak_tool) {
            tools.append(entry.id);
        }
    }
    QCOMPARE(ventoy_only, QStringList({QStringLiteral("hirens-bootcd-pe")}));
    QCOMPARE(tools, QStringList({QStringLiteral("ventoy-windows")}));
    const auto* hirens = catalog().find(QStringLiteral("hirens-bootcd-pe"));
    QCOMPARE(hirens->flash_method, QStringLiteral("ventoy"));
    const QRegularExpression label(hirens->flash_volume_label);
    QVERIFY(label.match(QStringLiteral("HBCD_PE_x64")).hasMatch());
    QVERIFY(label.match(QStringLiteral("HBCD_PE_X64")).hasMatch());
    QVERIFY(!label.match(QStringLiteral("Ubuntu 26.04.1 amd64")).hasMatch());
}

void TestImageCatalog::aFlashRuleThatDoesNotHoldTogetherIsRefused() {
    const auto unknown = parseWithEntryChanged(0, [](QJsonObject& entry) {
        entry.insert("flash", QJsonObject{{"method", "dd"}, {"volume_label", "^X"}});
    });
    QVERIFY(!unknown);
    QVERIFY2(unknown.error().contains("flash method"), qPrintable(unknown.error()));
    const auto unlabeled = parseWithEntryChanged(0, [](QJsonObject& entry) {
        entry.insert("flash", QJsonObject{{"method", "ventoy"}});
    });
    QVERIFY(!unlabeled);
    QVERIFY2(unlabeled.error().contains("volume_label"), qPrintable(unlabeled.error()));
    const auto image_without_firmware = parseWithEntryChanged(0, [](QJsonObject& entry) {
        entry.insert("boot", QJsonObject{{"firmware", "none"}, {"secure_boot", false}});
    });
    QVERIFY(!image_without_firmware);
    QVERIFY2(image_without_firmware.error().contains("sak_tool"),
             qPrintable(image_without_firmware.error()));
}

void TestImageCatalog::anUnknownSchemaIsRefused() {
    QJsonObject root = builtInJson();
    root.insert("schema", 2);
    QVERIFY(!parse(root));
}

void TestImageCatalog::checksumFilesOfEveryShapeAreRead() {
    using sak::checksum_file::digestFor;
    const QString a64 = QString(64, 'a');
    const QString b64 = QString(64, 'b');
    const QString c40 = QString(40, 'c');
    // GNU, with and without the binary marker.
    QCOMPARE(digestFor(a64 + "  x.iso\n" + b64 + " *y.iso\n", "y.iso", "sha256"), b64);
    // BSD, which names its own algorithm: a SHA256 record never satisfies a SHA-512 check.
    QCOMPARE(digestFor("SHA256 (x.iso) = " + a64 + "\n", "x.iso", "sha256"), a64);
    QVERIFY(digestFor("SHA256 (x.iso) = " + a64 + "\n", "x.iso", "sha512").isEmpty());
    // Sections: the BLAKE2 digest of the same length is not taken for the SHA-256 one.
    QCOMPARE(digestFor("### B2SUMS:\n" + a64 + "  x.iso\n### SHA256SUMS:\n" + b64 + "  x.iso\n",
                       "x.iso",
                       "sha256"),
             b64);
    // FreeDOS headings.
    QCOMPARE(digestFor("sha1sum:\n" + c40 + "  x.zip\nsha256sum:\n" + a64 + "  x.zip\n",
                       "x.zip",
                       "sha256"),
             a64);
    // A path in the record (Memtest86+) is matched as written, and a bare digest (TrueNAS).
    QCOMPARE(digestFor(a64 + "  v9.00/m.zip\n", "v9.00/m.zip", "sha256"), a64);
    QCOMPARE(digestFor(a64 + "\n", {}, "sha256"), a64);
    // Prose is never a digest.
    QVERIFY(digestFor("see release notes  x.iso\n", "x.iso", "sha256").isEmpty());
    QVERIFY(digestFor(c40 + "  x.iso\n", "x.iso", "sha256").isEmpty());
}

QTEST_GUILESS_MAIN(TestImageCatalog)
#include "test_image_catalog.moc"
