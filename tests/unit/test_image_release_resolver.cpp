// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_image_release_resolver.cpp
/// @brief Every catalog entry resolved against its vendor's own listing as recorded on
///        2026-11-16 (tests/fixtures/image_catalog/listings), through a fake network: the newest
///        release, its file, the digest proved by the vendor's signature. A listing whose format
///        changes fails here (and in the nightly freshness check against the live listing), not
///        in a technician's download. Then the robustness cases: a listing mirror down, every
///        listing mirror down, a format change, a tampered checksum, a release signed by a key
///        not pinned yet, checksum sources that disagree, bounded fetch retries.

#include "sak/image_catalog.h"
#include "sak/image_download_pipeline.h"
#include "sak/image_release_resolver.h"

#include <QFile>
#include <QHash>
#include <QTimeZone>
#include <QtTest/QtTest>

using sak::image_catalog::Catalog;
using sak::image_catalog::FetchResult;
using sak::image_catalog::ReleaseResolver;
using sak::image_catalog::ReleaseSource;
using sak::image_catalog::ResolvedRelease;
using sak::image_catalog::savedFileName;

namespace {

QByteArray fixture(const QString& name) {
    QFile file(QStringLiteral(SAK_IMAGE_CATALOG_FIXTURES "/listings/") + name);
    if (!file.open(QIODevice::ReadOnly)) {
        qFatal("missing fixture %s", qPrintable(name));
    }
    return file.readAll();
}

QDateTime recorded() {
    return QDateTime(QDate(2026, 11, 16), QTime(12, 0), QTimeZone::UTC);
}

/// What each vendor URL answered on 2026-11-16.
struct RecordedPage {
    const char* url;
    const char* fixture;
};

const RecordedPage kRecordedWeb[] = {
    {"https://releases.ubuntu.com/", "ubuntu-index.html"},
    {"https://releases.ubuntu.com/26.04.1/SHA256SUMS", "ubuntu-SHA256SUMS"},
    {"https://releases.ubuntu.com/26.04.1/SHA256SUMS.gpg", "ubuntu-SHA256SUMS.gpg"},
    {"https://cdimage.ubuntu.com/kubuntu/releases/", "kubuntu-index.html"},
    {"https://cdimage.ubuntu.com/kubuntu/releases/26.04.1/release/SHA256SUMS",
     "kubuntu-SHA256SUMS"},
    {"https://cdimage.ubuntu.com/kubuntu/releases/26.04.1/release/SHA256SUMS.gpg",
     "kubuntu-SHA256SUMS.gpg"},
    {"https://pub.linuxmint.io/stable/", "mint-index-linuxmint.io.html"},
    {"https://pub.linuxmint.io/stable/22.3/sha256sum.txt", "mint-sha256sum.txt"},
    {"https://pub.linuxmint.io/stable/22.3/sha256sum.txt.gpg", "mint-sha256sum.txt.gpg"},
    {"https://fedoraproject.org/releases.json", "fedora-releases.json"},
    {"https://dl.fedoraproject.org/pub/fedora/linux/releases/45/Workstation/x86_64/iso/"
     "Fedora-Workstation-45-1.4-x86_64-CHECKSUM",
     "fedora-CHECKSUM"},
    {"https://cdimage.debian.org/debian-cd/current-live/amd64/iso-hybrid/SHA256SUMS",
     "debian-live-SHA256SUMS"},
    {"https://cdimage.debian.org/debian-cd/current-live/amd64/iso-hybrid/SHA256SUMS.sign",
     "debian-live-SHA256SUMS.sign"},
    {"https://cdimage.debian.org/debian-cd/current/amd64/iso-cd/SHA256SUMS",
     "debian-netinst-SHA256SUMS"},
    {"https://cdimage.debian.org/debian-cd/current/amd64/iso-cd/SHA256SUMS.sign",
     "debian-netinst-SHA256SUMS.sign"},
    {"https://archlinux.org/releng/releases/json/", "arch-releng.json"},
    {"https://geo.mirror.pkgbuild.com/iso/2026.11.01/sha256sums.txt", "arch-sha256sums.txt"},
    {"https://geo.mirror.pkgbuild.com/iso/2026.11.01/archlinux-2026.11.01-x86_64.iso.sig",
     "arch-iso.sig"},
    {"https://cdimage.kali.org/current/SHA256SUMS", "kali-SHA256SUMS"},
    {"https://kali.download/base-images/kali-2026.3/SHA256SUMS", "kali-SHA256SUMS"},
    {"https://kali.download/base-images/kali-2026.3/SHA256SUMS.gpg", "kali-SHA256SUMS.gpg"},
    {"https://tails.net/install/v2/Tails/amd64/stable/latest.json", "tails-latest.json"},
    {"https://tails.net/torrents/files/tails-amd64-7.17.1.img.sig", "tails-img.sig"},
    {"https://download.opensuse.org/tumbleweed/iso/openSUSE-Tumbleweed-DVD-x86_64-Current.iso"
     ".sha256",
     "tw-dvd-current.sha256"},
    {"https://download.opensuse.org/tumbleweed/iso/openSUSE-Tumbleweed-DVD-x86_64-"
     "Snapshot20261116-Media.iso.sha256",
     "tw-snapshot.sha256"},
    {"https://download.opensuse.org/tumbleweed/iso/openSUSE-Tumbleweed-DVD-x86_64-"
     "Snapshot20261116-Media.iso.sha256.asc",
     "tw-snapshot.sha256.asc"},
    {"https://download.opensuse.org/distribution/leap/", "leap-index.html"},
    {"https://download.opensuse.org/distribution/leap/16.1/offline/"
     "Leap-16.1-offline-installer-x86_64.install.iso.sha512",
     "leap.sha512"},
    {"https://download.opensuse.org/distribution/leap/16.1/offline/"
     "Leap-16.1-offline-installer-x86_64.install.iso.sha512.asc",
     "leap.sha512.asc"},
    {"https://api.pop-os.org/builds/24.04/intel", "popos-intel.json"},
    {"https://iso.pop-os.org/24.04/amd64/intel/20/SHA256SUMS", "popos-SHA256SUMS"},
    {"https://iso.pop-os.org/24.04/amd64/intel/20/SHA256SUMS.gpg", "popos-SHA256SUMS.gpg"},
    {"https://api.pop-os.org/builds/26.04/nvidia", "popos-nvidia.json"},
    {"https://iso.pop-os.org/26.04/amd64/nvidia/6/SHA256SUMS", "popos-nvidia-SHA256SUMS"},
    {"https://iso.pop-os.org/26.04/amd64/nvidia/6/SHA256SUMS.gpg", "popos-nvidia-SHA256SUMS.gpg"},
    {"https://mirrors.edge.kernel.org/zorinos-isos/", "zorin-index.html"},
    {"https://mirrors.edge.kernel.org/zorinos-isos/18/SHA256SUMS.txt", "zorin-18-SHA256SUMS.txt"},
    {"https://distro.ibiblio.org/zorinos/18/SHA256SUMS.txt", "zorin-18-SHA256SUMS-ibiblio.txt"},
    {"https://sourceforge.net/projects/systemrescuecd/best_release.json", "sysrescue-best.json"},
    {"https://www.system-rescue.org/releases/13.03/systemrescue-13.03-amd64.iso.sha256",
     "sysrescue.sha256"},
    {"https://www.system-rescue.org/releases/13.03/systemrescue-13.03-amd64.iso.asc",
     "systemrescue-iso.asc"},
    {"https://www.hirensbootcd.org/download/", "hbcd-download.html"},
    {"https://api.github.com/repos/rescuezilla/rescuezilla/releases/latest", "gh-rescuezilla.json"},
    {"https://github.com/rescuezilla/rescuezilla/releases/download/2.6.2/SHA256SUM",
     "rescuezilla-SHA256SUM"},
    {"https://cdn-download.drweb.com/pub/drweb/livedisk/drweb-livedisk-900-cd.iso.md5",
     "drweb.md5"},
    {"https://free.nchc.org.tw/clonezilla-live/stable/SHA256SUMS", "clonezilla-SHA256SUMS"},
    {"https://free.nchc.org.tw/clonezilla-live/stable/SHA256SUMS.gpg", "clonezilla-SHA256SUMS.gpg"},
    {"https://gparted.org/gparted-live/stable/CHECKSUMS.TXT", "gparted-CHECKSUMS.TXT"},
    {"https://gparted.org/gparted-live/stable/CHECKSUMS.TXT.gpg", "gparted-CHECKSUMS.TXT.gpg"},
    {"https://api.github.com/repos/PartialVolume/shredos.x86_64/releases/latest",
     "gh-shredos.json"},
    {"https://github.com/PartialVolume/shredos.x86_64/releases/download/"
     "v2025.11_32_x86-64_0.43.1/shredos-2025.11_32_x86-64_v0.43.1_20261010.img.sha1",
     "shredos.img.sha1"},
    {"https://api.github.com/repos/memtest86plus/memtest86plus/releases/latest", "gh-memtest.json"},
    {"https://www.memtest.org/download/v9.00/sha256sum.txt", "memtest-sha256sum.txt"},
    {"https://www.memtest.org/", "memtest-home.html"},
    {"https://www.ibiblio.org/pub/micro/pc-stuff/freedos/files/distributions/",
     "freedos-index.html"},
    {"https://download.freedos.org/1.4/verify.txt", "freedos-14-verify.txt"},
    {"https://www.ibiblio.org/pub/micro/pc-stuff/freedos/files/distributions/1.4/verify.txt",
     "freedos-14-verify-ibiblio.txt"},
    {"https://api.github.com/repos/ventoy/Ventoy/releases/latest", "gh-ventoy.json"},
    {"https://github.com/ventoy/Ventoy/releases/download/v1.1.18/sha256.txt", "ventoy-sha256.txt"},
    {"https://enterprise.proxmox.com/iso/SHA256SUMS", "proxmox-SHA256SUMS"},
    {"https://enterprise.proxmox.com/iso/SHA256SUMS.asc", "proxmox-SHA256SUMS.asc"},
    {"https://update.sys.truenas.net/scale/trains.json", "truenas-trains.json"},
    {"https://update.sys.truenas.net/scale/TrueNAS-SCALE-Goldeye/manifest.json",
     "truenas-manifest.json"},
    {"https://download.sys.truenas.net/TrueNAS-SCALE-Goldeye/25.10.8/TrueNAS-SCALE-25.10.8.iso"
     ".sha256",
     "truenas.sha256"},
    {"https://download.sys.truenas.net/TrueNAS-SCALE-Goldeye/25.10.8/"
     "TrueNAS-SCALE-25.10.8.iso.gpg",
     "truenas-iso.gpg"},
    {"https://pkg.opnsense.org/releases/mirror/", "opnsense-index.html"},
    {"https://pkg.opnsense.org/releases/mirror/OPNsense-26.7-checksums-amd64.sha256",
     "opnsense-checksums.sha256"},
    {"https://pkg.opnsense.org/releases/mirror/OPNsense-26.7-checksums-amd64.sha256.sig",
     "opnsense-checksums.sha256.sig"},
    {"https://downloads.raspberrypi.com/os_list_imagingutility_v4.json", "rpi-oslist.json"},
    {"https://downloads.raspberrypi.com/raspios_arm64/images/raspios_arm64-2026-10-06/"
     "2026-10-06-raspios-trixie-arm64.img.xz.sha256",
     "rpi.sha256"},
    {"https://downloads.raspberrypi.com/raspios_arm64/images/raspios_arm64-2026-10-06/"
     "2026-10-06-raspios-trixie-arm64.img.xz.sig",
     "rpi-img.xz.sig"},
    {"https://downloads.raspberrypi.com/raspios_lite_arm64/images/"
     "raspios_lite_arm64-2026-10-06/"
     "2026-10-06-raspios-trixie-arm64-lite.img.xz.sha256",
     "rpi-lite.sha256"},
    {"https://downloads.raspberrypi.com/raspios_lite_arm64/images/"
     "raspios_lite_arm64-2026-10-06/"
     "2026-10-06-raspios-trixie-arm64-lite.img.xz.sig",
     "rpi-lite.sig"},
    {"https://dl.google.com/dl/edgedl/chromeos/recovery/cloudready_recovery2.json",
     "chromeos-recovery2.json"},
};

QHash<QString, QString> recordedWeb() {
    QHash<QString, QString> pages;
    for (const RecordedPage& page : kRecordedWeb) {
        pages.insert(QString::fromLatin1(page.url), QString::fromLatin1(page.fixture));
    }
    return pages;
}

/// A fake web: the recorded answers, with any URL overridden by @p overrides (a fixture name, or
/// "status:NNN" for an HTTP error, or "timeout"). Every URL asked for is logged in @p asked.
struct FakeWeb {
    QHash<QString, QString> pages = recordedWeb();
    QHash<QString, QByteArray> bodies;
    QStringList asked;

    FetchResult operator()(const QUrl& url) {
        const QString key = url.toString();
        asked.append(key);
        if (bodies.contains(key)) {
            return FetchResult{.ok = true,
                               .http_status = 200,
                               .body = bodies.value(key),
                               .last_modified = QDateTime(),
                               .error = QString()};
        }
        const QString page = pages.value(key);
        if (page == QStringLiteral("timeout")) {
            return FetchResult{.ok = false,
                               .body = QByteArray(),
                               .last_modified = QDateTime(),
                               .error = QStringLiteral("no answer within 30 s")};
        }
        if (page.startsWith(QStringLiteral("status:"))) {
            const int status = page.mid(7).toInt();
            return FetchResult{.ok = false,
                               .http_status = status,
                               .body = QByteArray(),
                               .last_modified = QDateTime(),
                               .error = QStringLiteral("HTTP %1").arg(status)};
        }
        if (page.isEmpty()) {
            return FetchResult{.ok = false,
                               .http_status = 404,
                               .body = QByteArray(),
                               .last_modified = QDateTime(),
                               .error = QStringLiteral("HTTP 404")};
        }
        return FetchResult{.ok = true,
                           .http_status = 200,
                           .body = fixture(page),
                           .last_modified = QDateTime(),
                           .error = QString()};
    }
};

const Catalog& catalog() {
    static const Catalog loaded = [] {
        auto parsed = sak::image_catalog::loadBuiltInCatalog();
        if (!parsed) {
            qFatal("catalog: %s", qPrintable(parsed.error()));
        }
        return *parsed;
    }();
    return loaded;
}

std::expected<sak::image_catalog::ResolvedRelease, QString> resolveWith(FakeWeb& web,
                                                                        const QString& id) {
    ReleaseResolver resolver(
        catalog(), [&web](const QUrl& url) { return web(url); }, {}, [] { return recorded(); });
    const auto* entry = catalog().find(id);
    if (entry == nullptr) {
        return std::unexpected(QStringLiteral("the library has no entry %1").arg(id));
    }
    return resolver.resolve(*entry);
}

}  // namespace

class TestImageReleaseResolver : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void everyEntryHasARecordedListing();
    void everyEntryResolvesFromItsRecordedListing_data();
    void everyEntryResolvesFromItsRecordedListing();
    void aRollingFileIsSavedUnderItsBuildDate();
    void aZippedImagesSizeIsItsArchives();
    void hirensIsCheckedAgainstTheHashOnItsOwnSite();
    void hirensNextReleaseTakesItsDateAndSizeFromThePage();
    void hirensWithoutItsHashOnThePageFallsBackToThePin();
    void aListingMirrorDownFailsOverToTheNext();
    void aListingFormatChangeFallsBackToThePinnedReleaseAndSaysWhy();
    void anLtsEntryOffersTheNewestLtsOnly_data();
    void anLtsEntryOffersTheNewestLtsOnly();
    void everyListingMirrorDownNamesEachMirror();
    void aChecksumMirrorDownUsesTheNext();
    void aTamperedChecksumIsAnErrorNotAFallback();
    void aReleaseSignedWithAKeyNotPinnedYetFallsBack();
    void anImageSignatureByAnUnpinnedKeyOnThePinnedReleaseIsAnError();
    void unsignedChecksumSourcesThatDisagreeAreRefused();
    void anUnsignedChecksumWithItsSecondSourceDownIsRefused();
    void anyOfUsesTheSecondAlternativeWhenTheFirstFails();
    void aDotDotFileNameFromAListingIsRefused();
    void theVendorsDateWinsThenTheChecksumFilesDate();
    void retryingFetcherRetriesOnlyWhatARetryCanFix();
    void versionsCompareNaturally();
    void templatesRefuseUnknownVariables();
};

// The table below must name every catalog entry: a new entry needs a recorded listing, which is
// what makes its listing's format a tested fact.
namespace {

QString digitsOf(const QString& text) {
    QString digits;
    for (const QChar c : text) {
        if (c.isDigit()) {
            digits.append(c);
        }
    }
    return digits;
}

/// Whether the saved name says which release it is: the build date for a rolling file, otherwise
/// the version's digits in order ("FD14FULL.img" for FreeDOS 1.4, "...v0.43.1_20261010.img" for
/// ShredOS v2025.11_32_x86-64_0.43.1).
bool namesItsRelease(const ResolvedRelease& release) {
    const QString saved = savedFileName(release);
    if (release.source == ReleaseSource::RollingFile) {
        return release.date.isValid() && saved.contains(release.date.toString(Qt::ISODate));
    }
    const QString version = digitsOf(release.version);
    return !version.isEmpty() && digitsOf(saved).contains(version);
}

}  // namespace

void TestImageReleaseResolver::everyEntryHasARecordedListing() {
    QStringList ids;
    for (const auto& entry : catalog().entries) {
        ids.append(entry.id);
    }
    ids.sort();
    QStringList expected{"arch-linux",
                         "chromeos-flex",
                         "clonezilla",
                         "debian-live-gnome",
                         "debian-netinst",
                         "drweb-livedisk",
                         "fedora-workstation",
                         "freedos",
                         "gparted-live",
                         "hirens-bootcd-pe",
                         "kali-linux",
                         "kubuntu",
                         "linuxmint-cinnamon",
                         "memtest86plus",
                         "opensuse-leap",
                         "opensuse-tumbleweed",
                         "opnsense",
                         "popos-intel",
                         "popos-nvidia",
                         "proxmox-backup-server",
                         "proxmox-ve",
                         "raspberrypi-os",
                         "raspberrypi-os-lite",
                         "rescuezilla",
                         "shredos",
                         "systemrescue",
                         "tails",
                         "truenas-ce",
                         "ubuntu-desktop",
                         "ubuntu-server",
                         "ventoy",
                         "ventoy-windows",
                         "zorin-core"};
    QCOMPARE(ids, expected);
}

void TestImageReleaseResolver::everyEntryResolvesFromItsRecordedListing_data() {
    QTest::addColumn<QString>("id");
    QTest::addColumn<QString>("version");
    QTest::addColumn<QString>("file");
    QTest::addColumn<bool>("signed_by_vendor");
    const auto row = [](const char* id, const char* version, const char* file, bool signed_by) {
        QTest::newRow(id) << QString::fromLatin1(id) << QString::fromLatin1(version)
                          << QString::fromLatin1(file) << signed_by;
    };
    row("ubuntu-desktop", "26.04.1", "ubuntu-26.04.1-desktop-amd64.iso", true);
    row("ubuntu-server", "26.04.1", "ubuntu-26.04.1-live-server-amd64.iso", true);
    row("kubuntu", "26.04.1", "kubuntu-26.04.1-desktop-amd64.iso", true);
    row("linuxmint-cinnamon", "22.3", "linuxmint-22.3-cinnamon-64bit.iso", true);
    row("fedora-workstation", "45", "Fedora-Workstation-Live-45-1.4.x86_64.iso", true);
    row("debian-live-gnome", "13.7.0", "debian-live-13.7.0-amd64-gnome.iso", true);
    row("debian-netinst", "13.7.0", "debian-13.7.0-amd64-netinst.iso", true);
    row("arch-linux", "2026.11.01", "archlinux-2026.11.01-x86_64.iso", true);
    row("kali-linux", "2026.3", "kali-linux-2026.3-installer-amd64.iso", true);
    row("tails", "7.17.1", "tails-amd64-7.17.1.img", true);
    row("opensuse-tumbleweed",
        "20261116",
        "openSUSE-Tumbleweed-DVD-x86_64-Snapshot20261116-Media.iso",
        true);
    row("opensuse-leap", "16.1", "Leap-16.1-offline-installer-x86_64.install.iso", true);
    row("popos-intel", "24.04", "pop-os_24.04_amd64_intel_20.iso", true);
    row("popos-nvidia", "26.04", "pop-os_26.04_amd64_nvidia_6.iso", true);
    row("zorin-core", "18.1", "Zorin-OS-18.1-Core-64-bit.iso", false);
    row("systemrescue", "13.03", "systemrescue-13.03-amd64.iso", true);
    row("rescuezilla", "2.6.2", "rescuezilla-2.6.2-64bit.resolute.iso", false);
    row("hirens-bootcd-pe", "2.0.3", "HBCD_PE_x64_v2.0.3.iso", false);
    row("drweb-livedisk", "9.0", "drweb-livedisk-900-cd.iso", false);
    row("clonezilla", "3.3.3-37", "clonezilla-live-3.3.3-37-amd64.iso", true);
    row("gparted-live", "1.8.1-6", "gparted-live-1.8.1-6-amd64.iso", true);
    row("shredos",
        "v2025.11_32_x86-64_0.43.1",
        "shredos-2025.11_32_x86-64_v0.43.1_20261010.img",
        false);
    row("memtest86plus", "9.00", "mt86plus_9.00_x86_64.iso.zip", false);
    row("freedos", "1.4", "FD14-FullUSB.zip", false);
    row("ventoy", "1.1.18", "ventoy-1.1.18-livecd.iso", false);
    row("ventoy-windows", "1.1.18", "ventoy-1.1.18-windows.zip", false);
    row("proxmox-ve", "9.2-1", "proxmox-ve_9.2-1.iso", true);
    row("proxmox-backup-server", "4.2-1", "proxmox-backup-server_4.2-1.iso", true);
    row("truenas-ce", "25.10.8", "TrueNAS-SCALE-25.10.8.iso", true);
    row("opnsense", "26.7", "OPNsense-26.7-vga-amd64.img.bz2", true);
    row("raspberrypi-os", "2026-10-06", "2026-10-06-raspios-trixie-arm64.img.xz", true);
    row("raspberrypi-os-lite", "2026-10-06", "2026-10-06-raspios-trixie-arm64-lite.img.xz", true);
    row("chromeos-flex",
        "16836.32.0",
        "chromeos_16836.32.0_reven_recovery_stable-channel_RevenMPKeys-v11.bin.zip",
        false);
}

void TestImageReleaseResolver::everyEntryResolvesFromItsRecordedListing() {
    QFETCH(QString, id);
    QFETCH(QString, version);
    QFETCH(QString, file);
    QFETCH(bool, signed_by_vendor);
    FakeWeb web;
    const auto release = resolveWith(web, id);
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->version, version);
    QCOMPARE(release->file_name, file);
    QVERIFY(release->source != ReleaseSource::PinnedFallback);
    // "checksum published by X (not signed by the vendor)" says "signed by" too; an image
    // signature ("image signed by ...") after it is the vendor's.
    const bool vendor_signed = QString(release->integrity)
                                   .remove(QStringLiteral("(not signed by the vendor)"))
                                   .contains(QStringLiteral("signed by"));
    QVERIFY2(vendor_signed == signed_by_vendor, qPrintable(release->integrity));
    QVERIFY(!release->download_urls.isEmpty());
    for (const QString& url : release->download_urls) {
        QVERIFY2(url.startsWith(QStringLiteral("https://")) &&
                     (url.endsWith(file) || url.endsWith(file + QStringLiteral("/download"))),
                 qPrintable(url));
    }
    QVERIFY(!release->expected_digest.isEmpty() || !release->member_expected_digest.isEmpty());
    QVERIFY2(namesItsRelease(*release), qPrintable(savedFileName(*release)));
}

// The pipeline reckons a zipped image's room as eight times its size, for the archive and the
// unpacked image together, so the size is the archive's: ChromeOS Flex takes the vendor's
// zipfilesize, and its catalog estimate is the archive's too (testpc1, 2026-11-17: the unpacked
// 9.5 GB image taken for the archive asked for 71.5 GB free).
void TestImageReleaseResolver::aZippedImagesSizeIsItsArchives() {
    FakeWeb web;
    const auto release = resolveWith(web, QStringLiteral("chromeos-flex"));
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->size_bytes, qint64{1'376'283'934});
    // Google's recovery list's sha1 is the download's, not the unpacked image's (testpc1,
    // 2026-11-18: the zip's SHA-1 equals it, the .bin's does not), so the download is checked.
    QCOMPARE(release->expected_digest, QStringLiteral("c9aee70432d3915064a412cfa0086404969be7c4"));
    QVERIFY(release->member_expected_digest.isEmpty());
    FakeWeb offline;
    offline.pages.insert(
        QStringLiteral(
            "https://dl.google.com/dl/edgedl/chromeos/recovery/cloudready_recovery2.json"),
        QStringLiteral("timeout"));
    const auto pinned = resolveWith(offline, QStringLiteral("chromeos-flex"));
    QVERIFY2(pinned, qPrintable(pinned ? QString() : pinned.error()));
    QCOMPARE(pinned->source, ReleaseSource::PinnedFallback);
    constexpr qint64 kArchiveCeilingBytes = 2LL * 1024 * 1024 * 1024;
    QVERIFY2(pinned->size_bytes > 0 && pinned->size_bytes < kArchiveCeilingBytes,
             qPrintable(QString::number(pinned->size_bytes)));
}

void TestImageReleaseResolver::aRollingFileIsSavedUnderItsBuildDate() {
    // Dr.Web serves one drweb-livedisk-900-cd.iso, rebuilt daily: the saved copy is named for the
    // build it is, never "drweb-livedisk-900-cd.iso" (as ShredOS once was plain "shredos.iso").
    FakeWeb web;
    const auto release = resolveWith(web, QStringLiteral("drweb-livedisk"));
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::RollingFile);
    QVERIFY(release->date.isValid());
    QCOMPARE(
        savedFileName(*release),
        QStringLiteral("drweb-livedisk-900-cd-%1.iso").arg(release->date.toString(Qt::ISODate)));
}

// Hiren's BootCD PE: a file behind hirensbootcd.org's own link, which redirects to a supporter's
// mirror. The version, size, date and SHA-256 all come from hirensbootcd.org's download page over
// HTTPS, never from the mirror. The page is written for people: the date is "29 December 2026" and
// the size "4,728,356,864 bytes".
void TestImageReleaseResolver::hirensIsCheckedAgainstTheHashOnItsOwnSite() {
    FakeWeb web;
    const auto release = resolveWith(web, QStringLiteral("hirens-bootcd-pe"));
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::Latest);
    QCOMPARE(release->version, QStringLiteral("2.0.3"));
    QCOMPARE(release->date, QDate(2026, 12, 29));
    QCOMPARE(release->size_bytes, Q_INT64_C(4'728'356'864));
    QCOMPARE(release->checksum_algorithm, QStringLiteral("sha256"));
    QCOMPARE(release->expected_digest,
             QStringLiteral("063acf3d31be05581663d271504332cd1db310a6d8065f7bd76fcba3122c655d"));
    QCOMPARE(release->download_urls,
             QStringList(
                 {QStringLiteral("https://www.hirensbootcd.org/files/HBCD_PE_x64_v2.0.3.iso")}));
    QCOMPARE(savedFileName(*release), QStringLiteral("HBCD_PE_x64-v2.0.3.iso"));
    QCOMPARE(web.asked, QStringList({QStringLiteral("https://www.hirensbootcd.org/download/")}));
}

// A release the catalog does not pin: nothing can fill in for a date or a size the page's own words
// did not give (the pinned release's date stands in only for the pinned version).
void TestImageReleaseResolver::hirensNextReleaseTakesItsDateAndSizeFromThePage() {
    QString page = QString::fromLatin1(fixture(QStringLiteral("hbcd-download.html")));
    page.replace(QStringLiteral("2.0.3"), QStringLiteral("2.0.10"));
    page.replace(QStringLiteral("29 December 2026"), QStringLiteral("7 December 2026"));
    page.replace(QStringLiteral("4,728,356,864"), QStringLiteral("12,345,678"));
    FakeWeb web;
    web.bodies.insert(QStringLiteral("https://www.hirensbootcd.org/download/"), page.toLatin1());
    const auto release = resolveWith(web, QStringLiteral("hirens-bootcd-pe"));
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::Latest);
    QCOMPARE(release->version, QStringLiteral("2.0.10"));
    QCOMPARE(release->date, QDate(2026, 12, 7));
    QCOMPARE(release->size_bytes, Q_INT64_C(12'345'678));
    QCOMPARE(release->download_urls,
             QStringList(
                 {QStringLiteral("https://www.hirensbootcd.org/files/HBCD_PE_x64_v2.0.10.iso")}));
    QCOMPARE(savedFileName(*release), QStringLiteral("HBCD_PE_x64-v2.0.10.iso"));
}

// A redesigned page that no longer shows the hash is a format change: the pinned v2.0.3 and its
// pinned SHA-256 are offered, labeled as the fallback, never a download without a hash.
void TestImageReleaseResolver::hirensWithoutItsHashOnThePageFallsBackToThePin() {
    QString page = QString::fromLatin1(fixture(QStringLiteral("hbcd-download.html")));
    page.replace(QStringLiteral("<dt>SHA-256</dt>"), QStringLiteral("<dt>Checksum</dt>"));
    FakeWeb web;
    web.bodies.insert(QStringLiteral("https://www.hirensbootcd.org/download/"), page.toLatin1());
    const auto release = resolveWith(web, QStringLiteral("hirens-bootcd-pe"));
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::PinnedFallback);
    QVERIFY2(release->fallback_reason.contains(QStringLiteral("format may have changed")),
             qPrintable(release->fallback_reason));
    QCOMPARE(release->expected_digest,
             QStringLiteral("063acf3d31be05581663d271504332cd1db310a6d8065f7bd76fcba3122c655d"));
    QCOMPARE(savedFileName(*release), QStringLiteral("HBCD_PE_x64-v2.0.3.iso"));
}

void TestImageReleaseResolver::aListingMirrorDownFailsOverToTheNext() {
    FakeWeb web;
    web.pages.insert("https://pub.linuxmint.io/stable/", "timeout");  // the nightly's Mint timeout
    web.pages.insert("https://mirrors.edge.kernel.org/linuxmint/stable/", "mint-index.html");
    const auto release = resolveWith(web, "linuxmint-cinnamon");
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::Latest);
    QCOMPARE(release->version, QStringLiteral("22.3"));
    QVERIFY(web.asked.contains("https://mirrors.edge.kernel.org/linuxmint/stable/"));
}

void TestImageReleaseResolver::aListingFormatChangeFallsBackToThePinnedReleaseAndSaysWhy() {
    FakeWeb web;
    web.bodies.insert("https://releases.ubuntu.com/", "<html>a redesigned page</html>");
    web.bodies.insert("https://mirrors.edge.kernel.org/ubuntu-releases/", "<html>also new</html>");
    const auto release = resolveWith(web, "ubuntu-desktop");
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::PinnedFallback);
    QCOMPARE(release->version, catalog().find("ubuntu-desktop")->pinned_version);
    QVERIFY2(release->fallback_reason.contains(QStringLiteral("format may have changed")),
             qPrintable(release->fallback_reason));
    QVERIFY(release->date.isValid());  // the pin's date, for "offering <version> from <date>"
    QVERIFY(release->integrity.contains(QStringLiteral("signed by")));  // still proved
}

// Every .04 of an odd year is a nine-month interim release, and Ubuntu's flavors list the release
// in development beside the released ones: on 2026-12-08 cdimage's kubuntu/releases/27.04/ held
// only release/snapshot-1/, its SHA256SUMS was not found, and the nightly's freshness check failed
// on it. An LTS entry takes the newest even year's .04 and asks for nothing of another.
void TestImageReleaseResolver::anLtsEntryOffersTheNewestLtsOnly_data() {
    QTest::addColumn<QString>("id");
    for (const char* id : {"ubuntu-desktop", "ubuntu-server", "kubuntu"}) {
        QTest::newRow(id) << QString::fromLatin1(id);
    }
}

void TestImageReleaseResolver::anLtsEntryOffersTheNewestLtsOnly() {
    QFETCH(QString, id);
    const auto* entry = catalog().find(id);
    QVERIFY(entry != nullptr && !entry->discovery.isEmpty());
    FakeWeb web;
    const QByteArray listing = R"(<a href="25.04/">25.04/</a> <a href="26.04/">26.04/</a> )"
                               R"(<a href="26.04.1/">26.04.1/</a> <a href="27.04/">27.04/</a>)";
    for (const QString& url : entry->discovery.first().urls) {
        web.bodies.insert(url, listing);
    }
    const auto release = resolveWith(web, id);
    QStringList interim;
    for (const QString& url : web.asked) {
        if (url.contains(QStringLiteral("/25.04/")) || url.contains(QStringLiteral("/27.04/"))) {
            interim.append(url);
        }
    }
    QVERIFY2(interim.isEmpty(), qPrintable(interim.join(QStringLiteral(", "))));
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->version, QStringLiteral("26.04.1"));
    QCOMPARE(release->source, ReleaseSource::Latest);
}

void TestImageReleaseResolver::everyListingMirrorDownNamesEachMirror() {
    FakeWeb web;
    web.pages.insert("https://releases.ubuntu.com/", "timeout");
    web.pages.insert("https://mirrors.edge.kernel.org/ubuntu-releases/", "status:503");
    const auto release = resolveWith(web, "ubuntu-server");
    QVERIFY(release);
    QCOMPARE(release->source, ReleaseSource::PinnedFallback);
    QVERIFY2(release->fallback_reason.contains(QStringLiteral("releases.ubuntu.com")) &&
                 release->fallback_reason.contains(QStringLiteral("mirrors.edge.kernel.org")),
             qPrintable(release->fallback_reason));
}

void TestImageReleaseResolver::aChecksumMirrorDownUsesTheNext() {
    FakeWeb web;
    web.pages.insert("https://releases.ubuntu.com/26.04.1/SHA256SUMS", "status:503");
    web.pages.insert("https://mirrors.edge.kernel.org/ubuntu-releases/26.04.1/SHA256SUMS",
                     "ubuntu-SHA256SUMS");
    web.pages.insert("https://mirrors.edge.kernel.org/ubuntu-releases/26.04.1/SHA256SUMS.gpg",
                     "ubuntu-SHA256SUMS.gpg");
    const auto release = resolveWith(web, "ubuntu-desktop");
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::Latest);
    QVERIFY(release->notes.join(' ').contains(QStringLiteral("releases.ubuntu.com")));
}

void TestImageReleaseResolver::aTamperedChecksumIsAnErrorNotAFallback() {
    FakeWeb web;
    QByteArray tampered = fixture("ubuntu-SHA256SUMS");
    tampered[0] = tampered[0] == 'a' ? 'b' : 'a';
    web.bodies.insert("https://releases.ubuntu.com/26.04.1/SHA256SUMS", tampered);
    web.bodies.insert("https://mirrors.edge.kernel.org/ubuntu-releases/26.04.1/SHA256SUMS",
                      tampered);
    web.pages.insert("https://mirrors.edge.kernel.org/ubuntu-releases/26.04.1/SHA256SUMS.gpg",
                     "ubuntu-SHA256SUMS.gpg");
    const auto release = resolveWith(web, "ubuntu-desktop");
    QVERIFY(!release);
    QVERIFY2(release.error().contains(QStringLiteral("Bad signature")),
             qPrintable(release.error()));
    // The same tampering on a release newer than the pinned one is still an error, never the
    // pinned release: only a key not pinned yet earns the fallback.
    sak::image_catalog::Entry older = *catalog().find(QStringLiteral("ubuntu-desktop"));
    older.pinned_version = QStringLiteral("26.04");
    ReleaseResolver resolver(
        catalog(), [&web](const QUrl& url) { return web(url); }, {}, [] { return recorded(); });
    const auto newer = resolver.resolve(older);
    QVERIFY(!newer);
    QVERIFY2(newer.error().contains(QStringLiteral("Bad signature")) &&
                 !newer.error().startsWith(QStringLiteral("The latest")),
             qPrintable(newer.error()));
}

// OPNsense signs each major release with a new key. A 27.1 listed before this build pins its key
// is not tampering: the pinned 26.7 is offered, and the reason says the key is not pinned yet.
void TestImageReleaseResolver::aReleaseSignedWithAKeyNotPinnedYetFallsBack() {
    FakeWeb web;
    QByteArray listing = fixture("opnsense-index.html");
    listing.replace("OPNsense-26.7-checksums-amd64.sha256\"",
                    "OPNsense-26.7-checksums-amd64.sha256\"> <a href=\"OPNsense-27.1-checksums-"
                    "amd64.sha256\"");
    web.bodies.insert("https://pkg.opnsense.org/releases/mirror/", listing);
    // 27.1's checksum file and its signature are there; the signature is by OPNsense's 27.1 key,
    // which this version of S.A.K. has not pinned yet.
    for (const char* suffix : {"", ".sig"}) {
        web.bodies.insert(
            QStringLiteral("https://pkg.opnsense.org/releases/mirror/"
                           "OPNsense-27.1-checksums-amd64.sha256%1")
                .arg(QLatin1String(suffix)),
            fixture(QStringLiteral("opnsense-checksums.sha256%1").arg(QLatin1String(suffix))));
    }
    const auto release = resolveWith(web, "opnsense");
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::PinnedFallback);
    QCOMPARE(release->version, QStringLiteral("26.7"));
    QVERIFY2(release->fallback_reason.contains(QStringLiteral("does not pin yet")),
             qPrintable(release->fallback_reason));
}

void TestImageReleaseResolver::anImageSignatureByAnUnpinnedKeyOnThePinnedReleaseIsAnError() {
    FakeWeb web;
    web.pages.insert(
        "https://download.sys.truenas.net/TrueNAS-SCALE-Goldeye/25.10.8/"
        "TrueNAS-SCALE-25.10.8.iso.gpg",
        "ubuntu-SHA256SUMS.gpg");
    const auto release = resolveWith(web, "truenas-ce");
    QVERIFY(!release);
    QVERIFY2(release.error().contains(QStringLiteral("does not pin")), qPrintable(release.error()));
}

void TestImageReleaseResolver::unsignedChecksumSourcesThatDisagreeAreRefused() {
    FakeWeb web;
    QByteArray other = fixture("zorin-18-SHA256SUMS-ibiblio.txt");
    other.replace("44649b97", "44649b98");  // Zorin-OS-18.1-Core-64-bit.iso's digest, one digit off
    web.bodies.insert("https://distro.ibiblio.org/zorinos/18/SHA256SUMS.txt", other);
    const auto release = resolveWith(web, "zorin-core");
    QVERIFY(!release);
    QVERIFY2(release.error().contains(QStringLiteral("publish different checksums")),
             qPrintable(release.error()));
}

void TestImageReleaseResolver::anUnsignedChecksumWithItsSecondSourceDownIsRefused() {
    FakeWeb web;
    web.pages.insert("https://distro.ibiblio.org/zorinos/18/SHA256SUMS.txt", "status:404");
    const auto release = resolveWith(web, "zorin-core");
    QVERIFY(!release);
    QVERIFY2(release.error().contains(QStringLiteral("distro.ibiblio.org")),
             qPrintable(release.error()));
}

void TestImageReleaseResolver::anyOfUsesTheSecondAlternativeWhenTheFirstFails() {
    FakeWeb web;  // GitHub's API answers an unauthenticated client 403 once it is rate-limited
    web.pages.insert("https://api.github.com/repos/memtest86plus/memtest86plus/releases/latest",
                     "status:403");
    const auto release = resolveWith(web, "memtest86plus");
    QVERIFY2(release, qPrintable(release ? QString() : release.error()));
    QCOMPARE(release->source, ReleaseSource::Latest);
    QCOMPARE(release->version, QStringLiteral("9.00"));
    QVERIFY(web.asked.contains("https://www.memtest.org/"));
}

void TestImageReleaseResolver::aDotDotFileNameFromAListingIsRefused() {
    const auto listing = [](const QByteArray& file) {
        QByteArray json = fixture("tails-latest.json");
        json.replace("tails-amd64-7.17.1.img\"", file + "\"");
        return json;
    };
    const QString url =
        QStringLiteral("https://tails.net/install/v2/Tails/amd64/stable/latest.json");
    // A newer release than the pinned one is taken from the listing, so the refusal below is the
    // name check at work and not the pinned release winning on its version.
    // Each listing's image has its signature (the recorded one), so only the name decides.
    const auto signedAs = [](FakeWeb& web, const QString& file) {
        web.pages.insert(QStringLiteral("https://tails.net/torrents/files/%1.sig").arg(file),
                         QStringLiteral("tails-img.sig"));
    };
    FakeWeb newer;
    newer.bodies.insert(url, listing("tails-amd64-9.0.img"));
    signedAs(newer, QStringLiteral("tails-amd64-9.0.img"));
    const auto taken = resolveWith(newer, "tails");
    QVERIFY2(taken, qPrintable(taken ? QString() : taken.error()));
    QCOMPARE(taken->file_name, QStringLiteral("tails-amd64-9.0.img"));
    FakeWeb web;
    web.bodies.insert(url, listing("tails-amd64-9.0..img"));
    signedAs(web, QStringLiteral("tails-amd64-9.0..img"));
    const auto release = resolveWith(web, "tails");
    // The listing's own release is refused; only the pinned release, under its own name, is left.
    QVERIFY(!release || release->file_name == QStringLiteral("tails-amd64-7.17.1.img"));
}

void TestImageReleaseResolver::theVendorsDateWinsThenTheChecksumFilesDate() {
    FakeWeb web;
    const auto arch = resolveWith(web, "arch-linux");
    QVERIFY(arch);
    QCOMPARE(arch->date, QDate(2026, 11, 1));
    // Dr.Web rebuilds one file daily: its date is the checksum file's Last-Modified.
    ReleaseResolver resolver(
        catalog(),
        [&web](const QUrl& url) {
            FetchResult result = web(url);
            result.last_modified = QDateTime(QDate(2026, 11, 16), QTime(22, 34), QTimeZone::UTC);
            return result;
        },
        {},
        [] { return recorded(); });
    const auto drweb = resolver.resolve(*catalog().find("drweb-livedisk"));
    QVERIFY(drweb);
    QCOMPARE(drweb->source, ReleaseSource::RollingFile);
    QCOMPARE(drweb->date, QDate(2026, 11, 16));
    QVERIFY(drweb->display_version.contains(QStringLiteral("2026-11-16")));
}

void TestImageReleaseResolver::retryingFetcherRetriesOnlyWhatARetryCanFix() {
    QList<int> waits;
    int calls = 0;
    QList<FetchResult> answers;
    const auto fetcher = sak::image_catalog::retryingFetcher(
        [&](const QUrl&) {
            ++calls;
            return answers.isEmpty() ? FetchResult{} : answers.takeFirst();
        },
        [&](int milliseconds) { waits.append(milliseconds); },
        {});
    answers = {FetchResult{.ok = false,
                           .http_status = 503,
                           .body = QByteArray(),
                           .last_modified = QDateTime(),
                           .error = "HTTP 503"},
               FetchResult{.ok = false,
                           .body = QByteArray(),
                           .last_modified = QDateTime(),
                           .error = "no answer"},
               FetchResult{.ok = true,
                           .http_status = 200,
                           .body = "ok",
                           .last_modified = QDateTime(),
                           .error = QString()}};
    QVERIFY(fetcher(QUrl("https://example.test/a")).ok);
    QCOMPARE(calls, 3);
    QCOMPARE(waits, (QList<int>{1000, 2000}));

    calls = 0;
    waits.clear();
    answers = {FetchResult{.ok = false,
                           .http_status = 404,
                           .body = QByteArray(),
                           .last_modified = QDateTime(),
                           .error = "HTTP 404"}};
    QVERIFY(!fetcher(QUrl("https://example.test/b")).ok);
    QCOMPARE(calls, 1);  // a 4xx is final
    QVERIFY(waits.isEmpty());

    calls = 0;
    answers = {
        FetchResult{.ok = false, .body = QByteArray(), .last_modified = QDateTime(), .error = "x"},
        FetchResult{.ok = false, .body = QByteArray(), .last_modified = QDateTime(), .error = "x"},
        FetchResult{.ok = false, .body = QByteArray(), .last_modified = QDateTime(), .error = "x"},
        FetchResult{
            .ok = true, .body = QByteArray(), .last_modified = QDateTime(), .error = QString()}};
    const FetchResult last = fetcher(QUrl("https://example.test/c"));
    QVERIFY(!last.ok);
    QCOMPARE(calls, sak::image_catalog::kMaxFetchTries);  // bounded
    QVERIFY(last.error.contains(QStringLiteral("all 3 tries")));
}

void TestImageReleaseResolver::versionsCompareNaturally() {
    using sak::image_catalog::compareVersions;
    QVERIFY(compareVersions("26.04.1", "26.04") > 0);
    QVERIFY(compareVersions("1.10", "1.9") > 0);
    QVERIFY(compareVersions("13.10", "13.9") > 0);
    QVERIFY(compareVersions("3.3.3-37", "3.3.3-9") > 0);
    QVERIFY(compareVersions("18.1", "18") > 0);
    QVERIFY(compareVersions("-r10", "-r9") > 0);
    QVERIFY(compareVersions("resolute", "questing") > 0);
    QVERIFY(compareVersions("16.1", "42.3") < 0);  // why Leap's pattern excludes 42.x
    QCOMPARE(compareVersions("9.00", "9.00"), 0);
    QCOMPARE(compareVersions("007", "7"), 0);
}

void TestImageReleaseResolver::templatesRefuseUnknownVariables() {
    const QMap<QString, QString> vars{{"version", "1.2"}, {"file", "a.iso"}};
    QCOMPARE(*sak::image_catalog::expandTemplate("https://x/{version}/{file}", vars),
             QStringLiteral("https://x/1.2/a.iso"));
    const auto unknown = sak::image_catalog::expandTemplate("https://x/{build}/{file}", vars);
    QVERIFY(!unknown);
    QVERIFY(unknown.error().contains(QStringLiteral("{build}")));
}

QTEST_GUILESS_MAIN(TestImageReleaseResolver)
#include "test_image_release_resolver.moc"
