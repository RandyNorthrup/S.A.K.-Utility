// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_offline_deployment_worker.cpp
/// @brief Unit tests for OfflineDeploymentWorker path-safety + integrity seams
///        (B10-13 work-dir ownership, B10-14 installer-filename confinement,
///        B10-18 manifest filename/checksum/size verification before install).

#include "sak/no_follow_fs.h"
#include "sak/offline_deployment_constants.h"
#include "sak/offline_deployment_worker.h"
#include "sak/package_internalization_engine.h"

#include "../support/junction_fixture.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest/QtTest>

#include <limits>

using namespace sak;
using WorkDirDisposition = OfflineDeploymentWorker::WorkDirDisposition;

class TestOfflineDeploymentWorker : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void classifyWorkDir_freshWhenMissingOrEmpty();
    void bundleLocalSource_aThinBundleNeedsNoPackagesFolder();
    void bundleLocalSource_aFullBundleRequiresItsPackagesFolder();
    void bundleLocalSource_anOldManifestIsAFullBundle();
    void bundleLocalSource_refusesAnUnreadableManifest();
    void thinBundle_buildsAndNamesTheRealPlaceToInstallIt();
    void classifyWorkDir_reusesOwnedMarkedDir();
    void classifyWorkDir_refusesForeignNonEmptyDir();
    void workDirSafeToDelete_guardsReparseAndOwnership();
    void removeOwnedWorkDir_neverFollowsAJunctionInside();
    void newWorkDirPath_isANewFolderInTheRunFolder();
    void bundle_refusesWhenTheRunFolderIsShortOfSpace();
    void directDownload_refusesWhenTheRunFolderIsShortOfSpace();
    void bundle_refusesWhenTheFreeSpaceIsUnknown();
    void placeVerifiedCopy_keepsOnlyACopyThatReadsBack();
    void bundleWorkFolderIsNeverMadeThroughAJunction();
    void listManifestRefusesAJunctionAtItsName();
    void writeManifestIsNeverWrittenThroughAJunction();
    void listBuildNeverMakesItsOutputFolderThroughAJunction();
    void safeInstallerFilename_keepsPlainNames();
    void safeInstallerFilename_confinesTraversalNames();
    void sanitizeManifestFilename_rejectsPathsAndTraversal();
    void verifyBundledPackage_acceptsMatchingChecksumAndSize();
    void verifyBundledPackage_rejectsMismatchMissingAndBadName();
    void installDispositionFor_skipsNotPackedOnlyUnderAirGap();
    void collectInstallerDownloads_collectsEveryResourceWithChecksums();
    void uniqueFilename_disambiguatesCollidingBasenames();
    void uniqueFilename_disambiguatesCaseInsensitively();
    void isChocolateyFrameworkId_matchesOnlyTheFrameworkPackage();
    void isSafeInstallToken_rejectsOptionLikeAndBlankTokens();
    void topologicalInstallOrder_installsDepsBeforeDependents();
    void topologicalInstallOrder_reportsCyclicMembers();
    void installContextForMode_bundleLocalListFeed();
    void unmetClosureDependencies_flagsMissingIntraClosureDeps();
    void isSuccessInstallExitCode_acceptsZeroAndRebootCodes();
};

void TestOfflineDeploymentWorker::classifyWorkDir_freshWhenMissingOrEmpty() {
    // Absent dir: create it.
    QCOMPARE(OfflineDeploymentWorker::classifyWorkDir(false, false, false),
             WorkDirDisposition::CreateFresh);
    // Pre-existing EMPTY dir with no marker is safe to adopt.
    QCOMPARE(OfflineDeploymentWorker::classifyWorkDir(true, false, true),
             WorkDirDisposition::CreateFresh);
}

void TestOfflineDeploymentWorker::classifyWorkDir_reusesOwnedMarkedDir() {
    // A dir bearing our ownership marker is a leftover we may reuse and delete,
    // whether or not it currently holds files.
    QCOMPARE(OfflineDeploymentWorker::classifyWorkDir(true, true, false),
             WorkDirDisposition::ReuseOwned);
    QCOMPARE(OfflineDeploymentWorker::classifyWorkDir(true, true, true),
             WorkDirDisposition::ReuseOwned);
}

void TestOfflineDeploymentWorker::classifyWorkDir_refusesForeignNonEmptyDir() {
    // A non-empty dir we never stamped must never be created-into or wiped.
    QCOMPARE(OfflineDeploymentWorker::classifyWorkDir(true, false, false),
             WorkDirDisposition::RefuseForeign);
}

void TestOfflineDeploymentWorker::workDirSafeToDelete_guardsReparseAndOwnership() {
    // CODEX_REVIEW_4 M-B2-10: a work dir is only recursively deletable when it is not a reparse
    // point AND bears our ownership marker; a missing dir is a safe no-op.
    using W = OfflineDeploymentWorker;
    QVERIFY(W::workDirSafeToDelete(false, false, false));  // missing -> safe no-op
    QVERIFY(W::workDirSafeToDelete(false, true, true));    // missing (other flags moot) -> safe
    QVERIFY(W::workDirSafeToDelete(true, false, true));    // owned, not reparse -> deletable
    QVERIFY(!W::workDirSafeToDelete(true, true, true));    // reparse point -> refuse
    QVERIFY(!W::workDirSafeToDelete(true, false, false));  // no ownership marker -> refuse
    QVERIFY(!W::workDirSafeToDelete(true, true, false));   // reparse + unmarked -> refuse
}

// The work folder is ours, but a junction inside it is not: removing the folder removes the
// junction itself and leaves the folder it points at alone. QDir::removeRecursively walked into it
// and emptied it.
void TestOfflineDeploymentWorker::removeOwnedWorkDir_neverFollowsAJunctionInside() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString work = root.filePath(QStringLiteral("work"));
    const QString outside = root.filePath(QStringLiteral("outside"));
    const QByteArray canary = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(outside, QStringLiteral("canary.txt"), canary));
    QVERIFY(QDir().mkpath(work));
    QFile marker(QDir(work).filePath(QString::fromLatin1(offline::kWorkDirOwnershipMarker)));
    QVERIFY(marker.open(QIODevice::WriteOnly) && marker.write("ours\n") == 5);
    marker.close();
    QVERIFY(sak::test::createJunction(QDir(work).filePath(QStringLiteral("link")), outside));

    QVERIFY(OfflineDeploymentWorker::removeOwnedWorkDir(work));
    QVERIFY(!QFileInfo::exists(work));
    QVERIFY2(sak::test::canaryIntact(outside, QStringLiteral("canary.txt"), canary),
             "removing the work folder deleted what a junction inside it points at");
}

void TestOfflineDeploymentWorker::safeInstallerFilename_keepsPlainNames() {
    const QString fb = QStringLiteral("fallback.bin");
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("setup.exe"), fb),
             QStringLiteral("setup.exe"));
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("Chrome_x64.msi"), fb),
             QStringLiteral("Chrome_x64.msi"));
    // A leading directory is stripped to its safe basename.
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("a/b/evil.exe"), fb),
             QStringLiteral("evil.exe"));
}

void TestOfflineDeploymentWorker::safeInstallerFilename_confinesTraversalNames() {
    const QString fb = QStringLiteral("pkg_installer_1");
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QString(), fb), fb);
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("."), fb), fb);
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral(".."), fb), fb);
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("../../.."), fb), fb);
    // A backslash name must land on a CONFINED basename, not merely on "something
    // without a separator": the fallback satisfies !contains('/') && !contains('\\')
    // just as well, and that is precisely the distinction the caller acts on.
    // QFileInfo treats '\' as a separator here, so the name is split, not refused.
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("bad\\path.exe"), fb),
             QStringLiteral("path.exe"));

    // The Windows-filename-hazard arm is a THIRD refusal, distinct from empty/traversal
    // and from the separator guard: such a name carries no separator at all, so only an
    // exact-fallback comparison can prove it fired. Each case drives one decision of
    // hasWindowsFilenameHazard.
    // Reserved DOS device name, bare and with an extension -- writing to these opens a
    // device, never a file.
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("CON"), fb), fb);
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("aux.exe"), fb), fb);
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("LPT1.msi"), fb), fb);
    // Trailing dot / trailing space: Win32 silently strips both, so "setup.exe." would
    // land ON setup.exe and collide with (or replace) a legitimately named installer.
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("setup.exe."), fb), fb);
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("setup.exe "), fb), fb);
    // Reserved shell/NTFS metacharacters, including the ADS colon.
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("se?tup.exe"), fb), fb);
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("setup:ads.exe"), fb),
             fb);
    // A colon in POSITION 1 is a drive prefix, so QFileInfo strips it before the hazard
    // screen ever runs. That is still confinement -- the result is a plain basename written
    // inside the output dir, never a drive-relative path -- so pin the confined name rather
    // than the fallback, and pin it here so the distinction stays deliberate.
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("s:etup.exe"), fb),
             QStringLiteral("etup.exe"));
    // A C0 control character, which no legitimate URL basename carries.
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(
                 QStringLiteral("a") + QChar(static_cast<char16_t>(0x01)) + QStringLiteral("b.exe"),
                 fb),
             fb);
    // Control: a name that merely CONTAINS a dot or a space, without a hazardous
    // position, is still accepted -- the guard must not over-refuse.
    QCOMPARE(OfflineDeploymentWorker::safeInstallerFilename(QStringLiteral("my setup.v1.exe"), fb),
             QStringLiteral("my setup.v1.exe"));
}

void TestOfflineDeploymentWorker::sanitizeManifestFilename_rejectsPathsAndTraversal() {
    QCOMPARE(OfflineDeploymentWorker::sanitizeManifestFilename(QStringLiteral("chrome.1.0.nupkg")),
             QStringLiteral("chrome.1.0.nupkg"));
    // Empty and pure-traversal names are refused outright.
    QVERIFY(OfflineDeploymentWorker::sanitizeManifestFilename(QString()).isEmpty());
    QVERIFY(OfflineDeploymentWorker::sanitizeManifestFilename(QStringLiteral("..")).isEmpty());
    // The Windows-hazard screen is a DISTINCT refusal arm from the empty/".." ones: a name
    // that is a perfectly legal Qt basename can still be lethal on Win32, and whatever this
    // returns non-empty is opened verbatim inside source_dir by verifyBundledPackage. One
    // case per sub-check of hasWindowsFilenameHazard so a partial weakening is caught too.
    QVERIFY(OfflineDeploymentWorker::sanitizeManifestFilename(QStringLiteral("NUL.nupkg"))
                .isEmpty());  // reserved DOS device stem -- would open a DEVICE, not a file
    QVERIFY(OfflineDeploymentWorker::sanitizeManifestFilename(QStringLiteral("pkg.nupkg."))
                .isEmpty());  // Win32 strips the trailing dot -- resolves onto the real pkg.nupkg
    QVERIFY(OfflineDeploymentWorker::sanitizeManifestFilename(QStringLiteral("pkg|x.nupkg"))
                .isEmpty());  // reserved shell metacharacter
    // (Deliberately NOT pinning "." here: hasWindowsFilenameHazard(".") already refuses it via
    // the trailing-dot check, so the `base == "."` arm is a masked equivalent, and an
    // assertion on "." would pass even with that arm deleted.)
    // A directory-bearing name is reduced to EXACTLY its basename. "Confined OR refused, either
    // way" cannot tell the two apart, and verifyBundledPackage branches on which one happened
    // (empty -> name refusal; non-empty -> looked up inside source_dir).
    const QString r =
        OfflineDeploymentWorker::sanitizeManifestFilename(QStringLiteral("../../etc/evil.nupkg"));
    QCOMPARE(r, QStringLiteral("evil.nupkg"));
}

void TestOfflineDeploymentWorker::verifyBundledPackage_acceptsMatchingChecksumAndSize() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QByteArray body = QByteArrayLiteral("PK\x03\x04 fake nupkg bytes");
    const QString name = QStringLiteral("pkg.1.0.nupkg");
    QFile f(QDir(dir.path()).filePath(name));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(body);
    f.close();

    DeploymentManifestEntry entry;
    entry.package_id = QStringLiteral("pkg");
    entry.version = QStringLiteral("1.0");
    entry.nupkg_filename = name;
    entry.size_bytes = body.size();
    entry.checksum =
        QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex());

    QString err;
    QVERIFY2(OfflineDeploymentWorker::verifyBundledPackage(entry, dir.path(), err),
             qPrintable(err));

    // The manifest digest is compared CASE-INSENSITIVELY: an uppercase-hex checksum (as
    // several hashing tools emit, and as a hand-authored manifest.json may carry) must
    // still verify. Only the lowercase arm was exercised.
    DeploymentManifestEntry upper = entry;
    upper.checksum = entry.checksum.toUpper();
    QString err_upper;
    QVERIFY2(OfflineDeploymentWorker::verifyBundledPackage(upper, dir.path(), err_upper),
             qPrintable(err_upper));

    // Fail closed: a Bundle entry MUST carry both a size AND a checksum. An entry
    // missing either can no longer be verified and is rejected before install.
    DeploymentManifestEntry no_sum = entry;
    no_sum.checksum.clear();
    QString err2;
    QVERIFY(!OfflineDeploymentWorker::verifyBundledPackage(no_sum, dir.path(), err2));
    // Pin the REASON: this message is handed verbatim to the operator by
    // installBundlePackage (emitPackageOutcome(entry, false, verify_error)), and five other
    // guards in verifyBundledPackage also return false -- a bare !verify cannot tell an
    // unverifiable entry from a tampered or missing one, nor catch a silently empty reason.
    QCOMPARE(err2, QStringLiteral("Bundle entry lacks a size/checksum to verify: pkg.1.0.nupkg"));

    DeploymentManifestEntry no_size = entry;
    no_size.size_bytes = 0;
    QString err3;
    QVERIFY(!OfflineDeploymentWorker::verifyBundledPackage(no_size, dir.path(), err3));
    // A declared checksum with no size is refused by the SAME guard, so it reports the
    // same reason -- the size arm of the disjunct, not a later size-comparison failure.
    QCOMPARE(err3, QStringLiteral("Bundle entry lacks a size/checksum to verify: pkg.1.0.nupkg"));
}

namespace {

// Split out of verifyBundledPackage_rejectsMismatchMissingAndBadName to keep that slot within
// the length gate. @p entry names a file whose real on-disk content is @p body.
void refuseOversizedBundledPackage(const QString& dir_path,
                                   const QByteArray& body,
                                   const DeploymentManifestEntry& entry) {
    DeploymentManifestEntry padded = entry;
    padded.size_bytes = body.size() - 1;
    padded.checksum =
        QString::fromLatin1(QCryptographicHash::hash(body, QCryptographicHash::Sha256).toHex());
    QString err_padded;
    QVERIFY(!OfflineDeploymentWorker::verifyBundledPackage(padded, dir_path, err_padded));
    QCOMPARE(err_padded, QStringLiteral("Size mismatch for pkg.1.0.nupkg (10 vs manifest 9)"));
}

}  // namespace

void TestOfflineDeploymentWorker::verifyBundledPackage_rejectsMismatchMissingAndBadName() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QByteArray body = QByteArrayLiteral("real bytes");
    const QString name = QStringLiteral("pkg.1.0.nupkg");
    QFile f(QDir(dir.path()).filePath(name));
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(body);
    f.close();

    DeploymentManifestEntry entry;
    entry.nupkg_filename = name;
    entry.size_bytes = body.size();

    // Wrong checksum -> fail closed.
    entry.checksum = QString(64, QLatin1Char('a'));
    QString err;
    QVERIFY(!OfflineDeploymentWorker::verifyBundledPackage(entry, dir.path(), err));
    // Pin the REASON, not merely that some refusal happened: five other guards in this
    // function also produce a non-empty message, so !isEmpty() cannot tell a tampered
    // package from a missing/unnamed one -- which is the line a technician acts on.
    QCOMPARE(err, QStringLiteral("Checksum mismatch for pkg.1.0.nupkg"));

    // Wrong size -> reject even before hashing. The checksum must stay POPULATED or the entry is
    // turned away by the lacks-size/checksum guard and the size comparison never runs; the pinned
    // message proves which of the six guards actually fired.
    DeploymentManifestEntry bad_size = entry;
    bad_size.size_bytes = body.size() + 1;
    QString err2;
    QVERIFY(!OfflineDeploymentWorker::verifyBundledPackage(bad_size, dir.path(), err2));
    QCOMPARE(err2, QStringLiteral("Size mismatch for pkg.1.0.nupkg (10 vs manifest 11)"));

    // Both sides of the EXACT size compare. An oversized/padded artifact -- the file
    // carrying MORE bytes than the manifest declares -- must be turned away by the size
    // gate itself, BEFORE the whole file is hashed. The checksum here is the TRUE digest
    // of the on-disk bytes, so the size guard is the only thing that can refuse this
    // entry: a `<`-only comparison would wave it through and, at best, report it as a
    // checksum problem after paying for the full hash.
    refuseOversizedBundledPackage(dir.path(), body, entry);

    // Missing file -> reject. Size and checksum stay declared so the entry reaches the file-open
    // guard instead of being refused earlier as unverifiable.
    DeploymentManifestEntry missing = entry;
    missing.nupkg_filename = QStringLiteral("nope.nupkg");
    QString err3;
    QVERIFY(!OfflineDeploymentWorker::verifyBundledPackage(missing, dir.path(), err3));
    QCOMPARE(err3, QStringLiteral("Bundled package missing: nope.nupkg"));

    // Traversal filename: it is CONFINED to a bare basename and looked up INSIDE source_dir. The
    // reported name proves that confinement -- a false return alone does not, and "refused as an
    // invalid name" is not what actually happens here.
    DeploymentManifestEntry bad_name = entry;
    bad_name.nupkg_filename = QStringLiteral("../evil.nupkg");
    QString err4;
    QVERIFY(!OfflineDeploymentWorker::verifyBundledPackage(bad_name, dir.path(), err4));
    QCOMPARE(err4, QStringLiteral("Bundled package missing: evil.nupkg"));

    // A name that sanitizes to NOTHING is the case the filename guard itself refuses.
    DeploymentManifestEntry no_name = entry;
    no_name.nupkg_filename = QStringLiteral("..");
    QString err5;
    QVERIFY(!OfflineDeploymentWorker::verifyBundledPackage(no_name, dir.path(), err5));
    QCOMPARE(err5, QStringLiteral("Manifest entry has no valid package filename"));
}

void TestOfflineDeploymentWorker::installDispositionFor_skipsNotPackedOnlyUnderAirGap() {
    using Disposition = OfflineDeploymentWorker::InstallDisposition;

    DeploymentManifestEntry fully_packed;
    fully_packed.offline_ready = true;
    DeploymentManifestEntry will_fetch;
    will_fetch.offline_ready = false;

    // Air-gap (packed_only): fully-packed -> install, will-fetch -> skip (it could
    // only fail against a deliberately disconnected target).
    QCOMPARE(OfflineDeploymentWorker::installDispositionFor(fully_packed, true),
             Disposition::Install);
    QCOMPARE(OfflineDeploymentWorker::installDispositionFor(will_fetch, true),
             Disposition::SkipNotPacked);

    // Default (install everything): both install; a will-fetch package fetches its
    // remainder at install time.
    QCOMPARE(OfflineDeploymentWorker::installDispositionFor(fully_packed, false),
             Disposition::Install);
    QCOMPARE(OfflineDeploymentWorker::installDispositionFor(will_fetch, false),
             Disposition::Install);
}

void TestOfflineDeploymentWorker::collectInstallerDownloads_collectsEveryResourceWithChecksums() {
    ParsedInstallScript parsed;
    DownloadResource a;
    a.url = QStringLiteral("https://host/a32.exe");
    a.checksum = QStringLiteral("aa32");
    a.checksum_type = QStringLiteral("sha256");
    a.url_64bit = QStringLiteral("https://host/a64.exe");
    a.checksum_64bit = QStringLiteral("aa64");
    a.checksum_type_64bit = QStringLiteral("sha512");  // differs from the 32-bit type so a
                                                       // 32/64 mis-pairing cannot hide
    DownloadResource b;
    b.url = QStringLiteral("https://host/b.msi");
    b.url_64bit = QStringLiteral("https://host/a64.exe");  // duplicate of a's 64-bit URL
    parsed.resources = {a, b};

    const QVector<InstallerDownload> got =
        OfflineDeploymentWorker::collectInstallerDownloads(parsed);
    // Every DISTINCT installer URL across ALL resources -- not just the first.
    QCOMPARE(got.size(), 3);
    auto findSum = [&](const QString& url) {
        for (const auto& d : got) {
            if (d.url == url) {
                return d.checksum;
            }
        }
        return QString(QStringLiteral("<absent>"));
    };
    auto findType = [&](const QString& url) {
        for (const auto& d : got) {
            if (d.url == url) {
                return d.checksum_type;
            }
        }
        return QString(QStringLiteral("<absent>"));
    };
    // Each installer carries the checksum AND the algorithm its resource declared, correctly
    // PAIRED per width. The pair is what downloadInstallersToDir hands downloadFileFromUrl
    // (worker :1788); resolveChecksumAlgorithm only falls back to hex-LENGTH inference when the
    // type is empty, and 32 hex chars infer MD5 -- so a dropped type silently downgrades
    // authentication, and a 32/64 mis-pairing authenticates against the wrong digest. Neither
    // shows up in the URL or checksum, which is all the rest of this test looks at.
    QCOMPARE(findSum(QStringLiteral("https://host/a32.exe")), QStringLiteral("aa32"));
    QCOMPARE(findType(QStringLiteral("https://host/a32.exe")), QStringLiteral("sha256"));
    QCOMPARE(findSum(QStringLiteral("https://host/a64.exe")), QStringLiteral("aa64"));
    QCOMPARE(findType(QStringLiteral("https://host/a64.exe")), QStringLiteral("sha512"));
    // A resource that declared neither carries neither -- an empty type must NOT be
    // back-filled with a guessed default.
    QCOMPARE(findSum(QStringLiteral("https://host/b.msi")), QString());
    QCOMPARE(findType(QStringLiteral("https://host/b.msi")), QString());

    // Emission order is resource-declaration order, 32-bit before 64-bit, with the duplicate
    // 64-bit URL of b dropped in place rather than re-appended. Order is observable: it feeds
    // the installer_%N fallback index and the uniqueFilename collision order at worker
    // :1783-1785, so two installers that share a basename land on the wrong files if it flips.
    QCOMPARE(got[0].url, QStringLiteral("https://host/a32.exe"));
    QCOMPARE(got[1].url, QStringLiteral("https://host/a64.exe"));
    QCOMPARE(got[2].url, QStringLiteral("https://host/b.msi"));

    // Empty parse -> nothing to download.
    QVERIFY(OfflineDeploymentWorker::collectInstallerDownloads(ParsedInstallScript{}).isEmpty());
}

void TestOfflineDeploymentWorker::uniqueFilename_disambiguatesCollidingBasenames() {
    QSet<QString> used;
    // Two distinct URLs whose basename is 'setup.exe' must map to different files.
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("setup.exe"), used),
             QStringLiteral("setup.exe"));
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("setup.exe"), used),
             QStringLiteral("setup_1.exe"));
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("setup.exe"), used),
             QStringLiteral("setup_2.exe"));
    // A distinct name is untouched; an extension-less name still disambiguates.
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("other.msi"), used),
             QStringLiteral("other.msi"));
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("installer"), used),
             QStringLiteral("installer"));
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("installer"), used),
             QStringLiteral("installer_1"));
}

void TestOfflineDeploymentWorker::uniqueFilename_disambiguatesCaseInsensitively() {
    QSet<QString> used;
    // On a case-insensitive filesystem (NTFS) 'Setup.exe' and 'setup.exe' are the
    // same file, so the second must be disambiguated rather than silently overwrite
    // the first. The original case of the returned name is preserved.
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("Setup.exe"), used),
             QStringLiteral("Setup.exe"));
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("setup.exe"), used),
             QStringLiteral("setup_1.exe"));
    QCOMPARE(OfflineDeploymentWorker::uniqueFilename(QStringLiteral("SETUP.EXE"), used),
             QStringLiteral("SETUP_2.EXE"));
}

void TestOfflineDeploymentWorker::isChocolateyFrameworkId_matchesOnlyTheFrameworkPackage() {
    // The framework package itself must be recognized (case-insensitive) so it is
    // never bundled/installed onto a target; helper/extension packages must NOT.
    QVERIFY(OfflineDeploymentWorker::isChocolateyFrameworkId(QStringLiteral("chocolatey")));
    QVERIFY(OfflineDeploymentWorker::isChocolateyFrameworkId(QStringLiteral("Chocolatey")));
    QVERIFY(
        !OfflineDeploymentWorker::isChocolateyFrameworkId(QStringLiteral("chocolatey.extension")));
    QVERIFY(!OfflineDeploymentWorker::isChocolateyFrameworkId(
        QStringLiteral("chocolatey-core.extension")));
    QVERIFY(!OfflineDeploymentWorker::isChocolateyFrameworkId(QStringLiteral("git.install")));
    // The refuser is a silent DROPPER (assembleClosureJobs :781 and :798 -- the latter the ONE
    // exception to "NEVER drop an explicitly-requested package" -- plus unmetClosureDependencies
    // :835 and installOneManifestEntry :1198), so an over-broad match deletes a legitimate
    // package from the payload with no error. The prefix direction above is not enough: pin the
    // SUFFIX, EMBEDDED and TRUNCATED directions so only an exact case-folded equality matches.
    QVERIFY(!OfflineDeploymentWorker::isChocolateyFrameworkId(QStringLiteral("not-chocolatey")));
    QVERIFY(!OfflineDeploymentWorker::isChocolateyFrameworkId(QStringLiteral("mychocolateypkg")));
    QVERIFY(!OfflineDeploymentWorker::isChocolateyFrameworkId(QStringLiteral("chocolate")));
}

void TestOfflineDeploymentWorker::isSafeInstallToken_rejectsOptionLikeAndBlankTokens() {
    // Normal ids/versions pass.
    QVERIFY(OfflineDeploymentWorker::isSafeInstallToken(QStringLiteral("git.install")));
    QVERIFY(OfflineDeploymentWorker::isSafeInstallToken(QStringLiteral("1.2.3-beta.1")));
    // A tampered manifest must not inject a choco flag: reject option-like or
    // whitespace/blank tokens.
    QVERIFY(!OfflineDeploymentWorker::isSafeInstallToken(QString()));
    QVERIFY(!OfflineDeploymentWorker::isSafeInstallToken(QStringLiteral("--production")));
    QVERIFY(!OfflineDeploymentWorker::isSafeInstallToken(QStringLiteral("-x")));
    QVERIFY(!OfflineDeploymentWorker::isSafeInstallToken(QStringLiteral("a b")));
    QVERIFY(!OfflineDeploymentWorker::isSafeInstallToken(QStringLiteral("a\tb")));
    // A C0 control that is NOT whitespace exercises the control-char arm on its own: tab,
    // space, CR and LF all satisfy isSpace() too, so they leave that arm dead. NUL and the
    // other non-whitespace controls are what the header contract promises to refuse before
    // a manifest token becomes a choco argv element.
    QVERIFY(!OfflineDeploymentWorker::isSafeInstallToken(
        QStringLiteral("a") + QChar(static_cast<char16_t>(0x01)) + QStringLiteral("b")));
    QVERIFY(!OfflineDeploymentWorker::isSafeInstallToken(
        QStringLiteral("git.install") + QChar(QChar::Null) + QStringLiteral("--force")));
}

void TestOfflineDeploymentWorker::topologicalInstallOrder_installsDepsBeforeDependents() {
    auto mk = [](const char* id, const QStringList& deps) {
        DeploymentManifestEntry e;
        e.package_id = QString::fromLatin1(id);
        e.dependencies = deps;
        return e;
    };
    auto indexOf = [](const QVector<DeploymentManifestEntry>& v, const char* id) {
        for (int i = 0; i < v.size(); ++i) {
            if (v[i].package_id == QLatin1String(id)) {
                return i;
            }
        }
        return -1;
    };

    // a -> b -> c (a depends on b, b depends on c): install order must be c, b, a.
    const QVector<DeploymentManifestEntry> chain{mk("a", {"b"}), mk("b", {"c"}), mk("c", {})};
    const auto ordered = OfflineDeploymentWorker::topologicalInstallOrder(chain);
    QCOMPARE(ordered.size(), 3);
    QVERIFY(indexOf(ordered, "c") < indexOf(ordered, "b"));
    QVERIFY(indexOf(ordered, "b") < indexOf(ordered, "a"));

    // An out-of-payload dependency contributes NO edge. This is the COMMON production
    // shape: manifest deps are copied verbatim from the feed while the 'chocolatey'
    // framework is deliberately excluded from the closure, so a resolver that mapped a
    // missing id to index 0 would forge an edge from an unrelated package. 'solo' has no
    // in-payload dep, so it stays deps-free and is emitted with the other deps-free
    // packages, never made to wait on 'app'.
    const QVector<DeploymentManifestEntry> outside{mk("app", {"lib"}),
                                                   mk("lib", {}),
                                                   mk("solo", {"chocolatey"})};
    QStringList outside_cyclic;
    const auto out_ordered = OfflineDeploymentWorker::topologicalInstallOrder(outside,
                                                                              &outside_cyclic);
    QCOMPARE(out_ordered.size(), 3);
    QVERIFY(outside_cyclic.isEmpty());
    QVERIFY(indexOf(out_ordered, "lib") < indexOf(out_ordered, "app"));
    QVERIFY(indexOf(out_ordered, "solo") < indexOf(out_ordered, "app"));

    // A package with TWO in-payload dependencies is emitted only after BOTH, and EXACTLY
    // ONCE: the in-degree counter must reach zero, not merely be decremented. A chain in
    // which every package has one dependency cannot tell those apart -- a >=0 test would
    // queue 'top' after its first dep and queue it a second time after the other,
    // installing it twice.
    const QVector<DeploymentManifestEntry> diamond{
        mk("top", {"l", "r"}), mk("l", {"base"}), mk("r", {"base"}), mk("base", {})};
    QStringList diamond_cyclic;
    const auto d_ordered = OfflineDeploymentWorker::topologicalInstallOrder(diamond,
                                                                            &diamond_cyclic);
    QCOMPARE(d_ordered.size(), 4);  // nothing dropped AND nothing installed twice
    QVERIFY(diamond_cyclic.isEmpty());
    QVERIFY(indexOf(d_ordered, "base") < indexOf(d_ordered, "l"));
    QVERIFY(indexOf(d_ordered, "base") < indexOf(d_ordered, "r"));
    QVERIFY(indexOf(d_ordered, "l") < indexOf(d_ordered, "top"));
    QVERIFY(indexOf(d_ordered, "r") < indexOf(d_ordered, "top"));

    // A dependency cycle must not drop packages: all are still returned.
    const QVector<DeploymentManifestEntry> cyclic{mk("x", {"y"}), mk("y", {"x"})};
    QCOMPARE(OfflineDeploymentWorker::topologicalInstallOrder(cyclic).size(), 2);
}

void TestOfflineDeploymentWorker::installContextForMode_bundleLocalListFeed() {
    const auto bundle = OfflineDeploymentWorker::installContextForMode(
        PayloadMode::Bundle, QStringLiteral("C:/bundle/packages"));
    QCOMPARE(bundle.source, QStringLiteral("C:/bundle/packages"));  // local dir
    QVERIFY(bundle.ignore_dependencies);  // we install every closure member ourselves
    QVERIFY(bundle.verify_local);         // verify each local .nupkg

    const auto list = OfflineDeploymentWorker::installContextForMode(
        PayloadMode::List, QStringLiteral("C:/bundle/packages"));
    // The List-mode feed is the fixed constant offline::kNuGetBaseUrl; `startsWith("http")` would
    // pass for any endpoint, missing a swapped/truncated feed URL.
    QCOMPARE(list.source, QStringLiteral("https://community.chocolatey.org/api/v2/"));
    QVERIFY(!list.ignore_dependencies);  // choco resolves from the feed
    QVERIFY(!list.verify_local);         // nothing local to verify
}

void TestOfflineDeploymentWorker::topologicalInstallOrder_reportsCyclicMembers() {
    auto mk = [](const char* id, const QStringList& deps) {
        DeploymentManifestEntry e;
        e.package_id = QString::fromLatin1(id);
        e.dependencies = deps;
        return e;
    };
    // A clean chain reports NO cycle.
    QStringList clean_cyclic;
    const auto clean = OfflineDeploymentWorker::topologicalInstallOrder(
        {mk("a", {"b"}), mk("b", {})}, &clean_cyclic);
    QCOMPARE(clean.size(), 2);
    QVERIFY(clean_cyclic.isEmpty());

    // A cycle is surfaced (both members) so the caller can warn -- but nothing is
    // dropped from the returned order.
    QStringList cyclic;
    const auto ordered =
        OfflineDeploymentWorker::topologicalInstallOrder({mk("x", {"y"}), mk("y", {"x"})}, &cyclic);
    QCOMPARE(ordered.size(), 2);
    // Nothing dropped AND nothing duplicated: both members survive, in manifest order.
    QCOMPARE(ordered[0].package_id, QStringLiteral("x"));
    QCOMPARE(ordered[1].package_id, QStringLiteral("y"));
    // The report names the CYCLIC PACKAGES in manifest order; membership alone cannot
    // tell that from a report that echoed each package's dependency id instead.
    QCOMPARE(cyclic, QStringList({QStringLiteral("x"), QStringLiteral("y")}));
    QCOMPARE(cyclic.size(), 2);
    QVERIFY(cyclic.contains(QStringLiteral("x")));
    QVERIFY(cyclic.contains(QStringLiteral("y")));
}

void TestOfflineDeploymentWorker::unmetClosureDependencies_flagsMissingIntraClosureDeps() {
    auto job = [](const char* id, const QStringList& deps) {
        BatchInternalizationJob j;
        j.package_id = QString::fromLatin1(id);
        j.dependencies = deps;
        return j;
    };

    // A complete closure: every declared dependency is present in the job set.
    QVERIFY(OfflineDeploymentWorker::unmetClosureDependencies({job("a", {"b"}), job("b", {})})
                .isEmpty());

    // NuGet ids are case-insensitive and the feed returns whatever case the publisher
    // registered, so a dependency whose case differs from the job supplying it is NOT
    // missing. Both foldings are pinned: the dep side (first) and the job-id side (second).
    QVERIFY(OfflineDeploymentWorker::unmetClosureDependencies({job("a", {"B"}), job("b", {})})
                .isEmpty());
    QVERIFY(OfflineDeploymentWorker::unmetClosureDependencies({job("a", {"b"}), job("B", {})})
                .isEmpty());

    // The excluded Chocolatey framework is never counted as missing.
    QVERIFY(OfflineDeploymentWorker::unmetClosureDependencies({job("git.install", {"chocolatey"})})
                .isEmpty());

    // A dependency absent from the payload is flagged (self-contained guarantee broken).
    const QStringList missing =
        OfflineDeploymentWorker::unmetClosureDependencies({job("a", {"b", "c"}), job("b", {})});
    QCOMPARE(missing.size(), 1);
    QCOMPARE(missing.first(), QStringLiteral("c"));

    // Several closure members declaring the SAME absent prerequisite report it ONCE:
    // the caller joins this list into one operator-facing warning
    // (offline_deployment_worker.cpp:577-581), so a duplicated entry would both misword
    // the warning ("c, c, c") and inflate the count of packages actually missing.
    // Case-folded as well, and the FIRST spelling encountered is the one reported.
    const QStringList shared = OfflineDeploymentWorker::unmetClosureDependencies(
        {job("a", {"c"}), job("b", {"C"}), job("d", {"c"})});
    QCOMPARE(shared, QStringList({QStringLiteral("c")}));

    // A requested package re-appended to be attempted directly carries no dep edges,
    // so its own (unknown) deps never falsely trip the check.
    QVERIFY(OfflineDeploymentWorker::unmetClosureDependencies({job("direct", {})}).isEmpty());
}

void TestOfflineDeploymentWorker::isSuccessInstallExitCode_acceptsZeroAndRebootCodes() {
    QVERIFY(OfflineDeploymentWorker::isSuccessInstallExitCode(0));
    QVERIFY(OfflineDeploymentWorker::isSuccessInstallExitCode(1641));  // reboot initiated
    QVERIFY(OfflineDeploymentWorker::isSuccessInstallExitCode(3010));  // reboot required
    QVERIFY(!OfflineDeploymentWorker::isSuccessInstallExitCode(1));    // generic failure
    QVERIFY(!OfflineDeploymentWorker::isSuccessInstallExitCode(-1));

    // The accepted set is EXACTLY {0, 1641, 3010}, so pin both reboot codes from BOTH
    // sides. Without the upper neighbours a widened compare (>= 1641, or >= 3010) still
    // passes every probe above while reporting a failed install as a success: 1642 is
    // ERROR_PATCH_TARGET_NOT_FOUND and 1640 is ERROR_INSTALL_REMOTE_DISALLOWED -- real
    // MSI failures whose only gate is this function (installBundlePackage feeds it
    // straight into emitPackageOutcome and the completion tally).
    QVERIFY(!OfflineDeploymentWorker::isSuccessInstallExitCode(1640));
    QVERIFY(!OfflineDeploymentWorker::isSuccessInstallExitCode(1642));
    QVERIFY(!OfflineDeploymentWorker::isSuccessInstallExitCode(3009));
    QVERIFY(!OfflineDeploymentWorker::isSuccessInstallExitCode(3011));
}

namespace {
QString writeManifestJson(const QTemporaryDir& dir, const QByteArray& payload_mode_field) {
    const QString path = dir.filePath(QStringLiteral("manifest.json"));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return {};
    }
    file.write("{\"manifest_version\":\"1.0\"," + payload_mode_field +
               "\"packages\":[{\"package_id\":\"7zip\",\"version\":\"24.0\"}]}");
    return path;
}
}  // namespace

// A Thin Bundle holds no packages, so the install must not demand a folder it never had. Its build
// never creates one, which made every Thin Bundle impossible to install from the app.
void TestOfflineDeploymentWorker::bundleLocalSource_aThinBundleNeedsNoPackagesFolder() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString manifest = writeManifestJson(dir, "\"payload_mode\":\"list\",");
    sak::OfflineDeploymentWorker worker;
    QString refusal;
    const auto source = worker.bundleLocalSource(manifest, &refusal);
    QVERIFY2(source.has_value(), qPrintable(refusal));
    QVERIFY(source->isEmpty());
}

void TestOfflineDeploymentWorker::bundleLocalSource_aFullBundleRequiresItsPackagesFolder() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString manifest = writeManifestJson(dir, "\"payload_mode\":\"bundle\",");
    sak::OfflineDeploymentWorker worker;
    QString refusal;
    QVERIFY(!worker.bundleLocalSource(manifest, &refusal).has_value());
    QVERIFY(refusal.contains(QStringLiteral("packages")));

    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("packages")));
    const auto source = worker.bundleLocalSource(manifest, &refusal);
    QVERIFY(source.has_value());
    QCOMPARE(*source, dir.filePath(QStringLiteral("packages")));
}

void TestOfflineDeploymentWorker::bundleLocalSource_anOldManifestIsAFullBundle() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString manifest = writeManifestJson(dir, QByteArray());
    sak::OfflineDeploymentWorker worker;
    QString refusal;
    QVERIFY(!worker.bundleLocalSource(manifest, &refusal).has_value());
}

void TestOfflineDeploymentWorker::bundleLocalSource_refusesAnUnreadableManifest() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("manifest.json"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("not json");
    file.close();
    sak::OfflineDeploymentWorker worker;
    QString refusal;
    QVERIFY(!worker.bundleLocalSource(path, &refusal).has_value());
    QVERIFY(!refusal.isEmpty());
}

// A real Thin Bundle, as built, is what must install. The build writes no packages folder, and its
// instructions once named a tab that does not exist.
void TestOfflineDeploymentWorker::thinBundle_buildsAndNamesTheRealPlaceToInstallIt() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    sak::OfflineDeploymentWorker worker;
    worker.buildDeploymentBundle({{QStringLiteral("7zip"), QStringLiteral("24.0")}},
                                 dir.path(),
                                 QStringLiteral("test"),
                                 sak::PayloadMode::List);
    QElapsedTimer waited;
    waited.start();
    while (worker.isRunning() && waited.elapsed() < 30'000) {
        QThread::msleep(10);
    }
    QVERIFY(!worker.isRunning());
    QVERIFY(!QDir(dir.filePath(QStringLiteral("packages"))).exists());

    QString refusal;
    const auto source = worker.bundleLocalSource(dir.filePath(QStringLiteral("manifest.json")),
                                                 &refusal);
    QVERIFY2(source.has_value(), qPrintable(refusal));
    QVERIFY(source->isEmpty());

    QFile readme(dir.filePath(QStringLiteral("README.txt")));
    QVERIFY(readme.open(QIODevice::ReadOnly));
    const QByteArray text = readme.readAll();
    QVERIFY(text.contains("Application Management > App Installation > Offline Deploy"));
    QVERIFY(!text.contains("App Management > Offline Deploy tab"));
}

namespace {

/// TEMP and TMP name @p folder while this lives, as the app points them at its run folder at
/// startup (app_paths::establishSessionTempDirectory), and are put back after.
class ScopedRunTemp {
public:
    explicit ScopedRunTemp(const QString& folder) : m_tmp(qgetenv("TMP")), m_temp(qgetenv("TEMP")) {
        const QByteArray native = QDir::toNativeSeparators(folder).toLocal8Bit();
        qputenv("TMP", native);
        qputenv("TEMP", native);
    }
    ~ScopedRunTemp() {
        qputenv("TMP", m_tmp);
        qputenv("TEMP", m_temp);
    }
    ScopedRunTemp(const ScopedRunTemp&) = delete;
    ScopedRunTemp& operator=(const ScopedRunTemp&) = delete;

private:
    QByteArray m_tmp;
    QByteArray m_temp;
};

bool sameFolder(const QString& left, const QString& right) {
    return QDir::cleanPath(QDir::fromNativeSeparators(left))
               .compare(QDir::cleanPath(QDir::fromNativeSeparators(right)), Qt::CaseInsensitive) ==
           0;
}

bool emptyFolder(const QString& folder) {
    return QDir(folder).isEmpty(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden |
                                QDir::System);
}

/// Waits for the worker's one refusal and returns it (empty if none came).
QString refusalOf(const OfflineDeploymentWorker& worker, QSignalSpy& errors) {
    QElapsedTimer waited;
    waited.start();
    while ((errors.isEmpty() || worker.isRunning()) && waited.elapsed() < 30'000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    return errors.isEmpty() ? QString() : errors.first().at(0).toString();
}

/// The drive @p folder is on as Windows names its root, without the trailing backslash ("C:").
QString driveOf(const QString& folder) {
    QString root = QDir::toNativeSeparators(QStorageInfo(folder).rootPath());
    while (root.endsWith(QLatin1Char('\\'))) {
        root.chop(1);
    }
    return root;
}

/// Why a refusal fails fix batch 4 (A), or empty: a person is told the drive and "S.A.K.'s work
/// folder", never the run folder's random name, and the log has that folder.
QString refusalProblem(const QString& message, const QString& run_path, const QSignalSpy& logged) {
    const QString folder = QDir::toNativeSeparators(QDir::cleanPath(run_path));
    if (!message.contains(QStringLiteral("S.A.K.'s work folder is on %1").arg(driveOf(run_path)))) {
        return QStringLiteral("does not name the drive and S.A.K.'s work folder: ") + message;
    }
    if (message.contains(folder, Qt::CaseInsensitive)) {
        return QStringLiteral("names the run folder: ") + message;
    }
    for (const auto& line : logged) {
        if (line.at(0).toString().contains(folder, Qt::CaseInsensitive)) {
            return {};
        }
    }
    return QStringLiteral("the log does not have the run folder ") + folder;
}

}  // namespace

// Owner ruling 2026-11-11 (no work file on the user's PC outside the app's folder): a build's or a
// download's work folder is a new one in the run folder (QDir::tempPath(), which the app points at
// data\temp\run-*), never the output folder the user chose.
void TestOfflineDeploymentWorker::newWorkDirPath_isANewFolderInTheRunFolder() {
    QTemporaryDir run;
    QVERIFY(run.isValid());
    const ScopedRunTemp scoped(run.path());
    const QString first = OfflineDeploymentWorker::newWorkDirPath(QStringLiteral("offline-bundle"));
    const QString second =
        OfflineDeploymentWorker::newWorkDirPath(QStringLiteral("offline-bundle"));
    QVERIFY2(sameFolder(QFileInfo(first).absolutePath(), run.path()), qPrintable(first));
    QVERIFY(QFileInfo(first).fileName().startsWith(QStringLiteral("offline-bundle-")));
    QVERIFY(first != second);
    QVERIFY(!QFileInfo::exists(first));
}

// A bundle keeps its work files in the run folder, so it checks the free space there first and
// refuses plainly, before it makes anything, naming that folder's drive and not the output folder.
// Fix batch 4 (A): it named the run folder itself (V:\SAK\data\temp\run-7832-89d4...), a random
// name that told a person nothing; the drive and "S.A.K.'s work folder" do, and the log has the
// folder.
void TestOfflineDeploymentWorker::bundle_refusesWhenTheRunFolderIsShortOfSpace() {
    QTemporaryDir run;
    QTemporaryDir out;
    QVERIFY(run.isValid() && out.isValid());
    const ScopedRunTemp scoped(run.path());
    OfflineDeploymentWorker worker;
    worker.setMinimumWorkSpaceForTesting(std::numeric_limits<qint64>::max());
    QSignalSpy errors(&worker, &OfflineDeploymentWorker::operationError);
    QSignalSpy logged(&worker, &OfflineDeploymentWorker::logMessage);
    worker.buildDeploymentBundle({{QStringLiteral("sak-no-such-package-for-tests"),
                                   QStringLiteral("1.0.0")}},
                                 out.path(),
                                 QStringLiteral("test"),
                                 PayloadMode::Bundle);
    const QString message = refusalOf(worker, errors);
    QVERIFY(!worker.isRunning());
    QVERIFY2(message.startsWith(QStringLiteral("Not enough free space for the work files")),
             qPrintable(message));
    const QString problem = refusalProblem(message, run.path(), logged);
    QVERIFY2(problem.isEmpty(), qPrintable(problem));
    QVERIFY2(!message.contains(QDir::toNativeSeparators(out.path()), Qt::CaseInsensitive),
             qPrintable(message));
    QVERIFY(emptyFolder(out.path()));
    QVERIFY(emptyFolder(run.path()));
}

// The same for Direct Download: each package unpacks in a work folder in the run folder.
void TestOfflineDeploymentWorker::directDownload_refusesWhenTheRunFolderIsShortOfSpace() {
    QTemporaryDir run;
    QTemporaryDir out;
    QVERIFY(run.isValid() && out.isValid());
    const ScopedRunTemp scoped(run.path());
    OfflineDeploymentWorker worker;
    worker.setMinimumWorkSpaceForTesting(std::numeric_limits<qint64>::max());
    QSignalSpy errors(&worker, &OfflineDeploymentWorker::operationError);
    QSignalSpy logged(&worker, &OfflineDeploymentWorker::logMessage);
    const QString installers = out.filePath(QStringLiteral("installers"));
    worker.directDownload(
        {{QStringLiteral("sak-no-such-package-for-tests"), QStringLiteral("1.0.0")}}, installers);
    const QString message = refusalOf(worker, errors);
    QVERIFY(!worker.isRunning());
    QVERIFY2(message.startsWith(QStringLiteral("Not enough free space for the work files")),
             qPrintable(message));
    const QString problem = refusalProblem(message, run.path(), logged);
    QVERIFY2(problem.isEmpty(), qPrintable(problem));
    QVERIFY(!QFileInfo::exists(installers));
    QVERIFY(emptyFolder(run.path()));
}

// The second refusal: Windows could not say how much is free. It names the drive and the work
// folder the same way, and still makes nothing.
void TestOfflineDeploymentWorker::bundle_refusesWhenTheFreeSpaceIsUnknown() {
    QTemporaryDir run;
    QTemporaryDir out;
    QVERIFY(run.isValid() && out.isValid());
    const ScopedRunTemp scoped(run.path());
    const auto previous = PackageInternalizationEngine::setFreeSpaceProbeForTesting(
        [](const QString&) { return qint64{-1}; });
    const auto restore = qScopeGuard(
        [&previous] { (void)PackageInternalizationEngine::setFreeSpaceProbeForTesting(previous); });
    OfflineDeploymentWorker worker;
    QSignalSpy errors(&worker, &OfflineDeploymentWorker::operationError);
    QSignalSpy logged(&worker, &OfflineDeploymentWorker::logMessage);
    worker.buildDeploymentBundle({{QStringLiteral("sak-no-such-package-for-tests"),
                                   QStringLiteral("1.0.0")}},
                                 out.path(),
                                 QStringLiteral("test"),
                                 PayloadMode::Bundle);
    const QString message = refusalOf(worker, errors);
    QVERIFY(!worker.isRunning());
    QVERIFY2(message.startsWith(QStringLiteral("Nothing was started")), qPrintable(message));
    QVERIFY2(message.contains(QStringLiteral("could not tell how much free space")),
             qPrintable(message));
    const QString problem = refusalProblem(message, run.path(), logged);
    QVERIFY2(problem.isEmpty(), qPrintable(problem));
    QVERIFY(emptyFolder(out.path()));
    QVERIFY(emptyFolder(run.path()));
}

// The work folder and the output can be on different drives, so a finished file is placed by a
// copy that is read back: one that does not match is removed, and a name already there is never
// written through.
void TestOfflineDeploymentWorker::placeVerifiedCopy_keepsOnlyACopyThatReadsBack() {
    QTemporaryDir work;
    QTemporaryDir out;
    QVERIFY(work.isValid() && out.isValid());
    const QByteArray bytes = QByteArrayLiteral("an installer's bytes");
    const QString source = work.filePath(QStringLiteral("setup.exe"));
    {
        QFile file(source);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size());
    }
    const QByteArray sha = QCryptographicHash::hash(bytes, QCryptographicHash::Sha256);

    const QString placed = out.filePath(QStringLiteral("setup.exe"));
    const auto good = OfflineDeploymentWorker::placeVerifiedCopy(source, placed, sha);
    QVERIFY2(good, qPrintable(good ? QString() : good.error()));
    QFile copy(placed);
    QVERIFY(copy.open(QIODevice::ReadOnly));
    QCOMPARE(copy.readAll(), bytes);
    copy.close();

    const QString taken = out.filePath(QStringLiteral("taken.exe"));
    {
        QFile file(taken);
        QVERIFY(file.open(QIODevice::WriteOnly) && file.write("keep") == 4);
    }
    QVERIFY(!OfflineDeploymentWorker::placeVerifiedCopy(source, taken, sha));
    QFile kept(taken);
    QVERIFY(kept.open(QIODevice::ReadOnly));
    QCOMPARE(kept.readAll(), QByteArray("keep"));

    const QString mismatched = out.filePath(QStringLiteral("other.exe"));
    const auto bad = OfflineDeploymentWorker::placeVerifiedCopy(
        source, mismatched, QCryptographicHash::hash("other", QCryptographicHash::Sha256));
    QVERIFY(!bad);
    QVERIFY2(bad.error().contains(QStringLiteral("does not read back")), qPrintable(bad.error()));
    QVERIFY(!QFileInfo::exists(mismatched));
}

// Owner ruling 2026-11-11: the work folder is created and stamped without following a link. With
// the run folder a junction to another folder, the build refuses before anything is made there;
// QDir::mkpath and QSaveFile went through the junction and stamped the folder it points at.
void TestOfflineDeploymentWorker::bundleWorkFolderIsNeverMadeThroughAJunction() {
    QTemporaryDir root;
    QTemporaryDir out;
    QVERIFY(root.isValid() && out.isValid());
    const QString canary = root.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString run = root.filePath(QStringLiteral("run"));
    QVERIFY(sak::test::createJunction(run, canary));
    const ScopedRunTemp scoped(run);
    const auto previous = PackageInternalizationEngine::setFreeSpaceProbeForTesting(
        [](const QString&) { return std::numeric_limits<qint64>::max(); });
    const auto restore = qScopeGuard(
        [&previous] { (void)PackageInternalizationEngine::setFreeSpaceProbeForTesting(previous); });
    OfflineDeploymentWorker worker;
    QSignalSpy errors(&worker, &OfflineDeploymentWorker::operationError);
    worker.buildDeploymentBundle({{QStringLiteral("sak-no-such-package-for-tests"),
                                   QStringLiteral("1.0.0")}},
                                 out.path(),
                                 QStringLiteral("test"),
                                 PayloadMode::Bundle);
    const QString message = refusalOf(worker, errors);
    QVERIFY(!worker.isRunning());
    QVERIFY2(message.startsWith(
                 QStringLiteral("Nothing was started: S.A.K. could not create its work folder")),
             qPrintable(message));
    QVERIFY2(sak::test::canaryIntact(canary, canary_name, canary_bytes),
             "the work folder was made through the junction");
    QCOMPARE(QDir(canary)
                 .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
                 .size(),
             1);
    QVERIFY(emptyFolder(out.path()));
}

// The manifest is staged in the output folder and published by name, so a junction planted at
// manifest.json is never written through: NTFS will not rename a file over a folder, so the build
// fails with its usual error, the junction stays, nothing is left staged, and the folder it points
// at is untouched.
void TestOfflineDeploymentWorker::listManifestRefusesAJunctionAtItsName() {
    QTemporaryDir root;
    QTemporaryDir out;
    QVERIFY(root.isValid() && out.isValid());
    const QString canary = root.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString manifest = out.filePath(QString::fromLatin1(offline::kManifestFilename));
    QVERIFY(sak::test::createJunction(manifest, canary));

    OfflineDeploymentWorker worker;
    QSignalSpy errors(&worker, &OfflineDeploymentWorker::operationError);
    worker.buildDeploymentBundle({{QStringLiteral("7zip"), QStringLiteral("24.0")}},
                                 out.path(),
                                 QStringLiteral("test"),
                                 PayloadMode::List);
    const QString message = refusalOf(worker, errors);
    QVERIFY(!worker.isRunning());
    QCOMPARE(message, QStringLiteral("Failed to write the List payload manifest"));
    QVERIFY2(sak::no_follow::entryKind(manifest) == sak::no_follow::EntryKind::Link,
             "the junction at manifest.json is gone");
    QVERIFY(QDir(out.path())
                .entryList({QStringLiteral("*.sakpart")}, QDir::Files | QDir::Hidden)
                .isEmpty());
    QVERIFY(!QFileInfo::exists(out.filePath(QStringLiteral("README.txt"))));
    QVERIFY2(sak::test::canaryIntact(canary, canary_name, canary_bytes),
             "the manifest was written through the junction");
    QCOMPARE(QDir(canary)
                 .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
                 .size(),
             1);
}

// writeManifest stages the manifest in its folder held without following a link. Called on a
// folder that is a junction to another folder, it refuses and nothing lands where the junction
// points (QSaveFile wrote through it).
void TestOfflineDeploymentWorker::writeManifestIsNeverWrittenThroughAJunction() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString canary = root.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString picked = root.filePath(QStringLiteral("picked"));
    QVERIFY(sak::test::createJunction(picked, canary));

    DeploymentManifest manifest;
    manifest.description = QStringLiteral("test");
    DeploymentManifestEntry entry;
    entry.package_id = QStringLiteral("7zip");
    entry.version = QStringLiteral("24.0");
    manifest.packages.append(entry);

    OfflineDeploymentWorker worker;
    QVERIFY(!worker.writeManifest(manifest, picked));
    QVERIFY2(sak::test::canaryIntact(canary, canary_name, canary_bytes),
             "the manifest was written through the junction");
    QCOMPARE(QDir(canary)
                 .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
                 .size(),
             1);
}

// A Thin Bundle's output folder is created and held without following a link before anything is
// written. Asked for a folder that does not exist yet below a junction, the build fails its usual
// way and creates nothing where the junction points (QDir::mkpath made the folder there).
void TestOfflineDeploymentWorker::listBuildNeverMakesItsOutputFolderThroughAJunction() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString canary = root.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("must stay exactly this");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString picked = root.filePath(QStringLiteral("picked"));
    QVERIFY(sak::test::createJunction(picked, canary));

    OfflineDeploymentWorker worker;
    QSignalSpy errors(&worker, &OfflineDeploymentWorker::operationError);
    worker.buildDeploymentBundle({{QStringLiteral("7zip"), QStringLiteral("24.0")}},
                                 picked + QStringLiteral("/bundle"),
                                 QStringLiteral("test"),
                                 PayloadMode::List);
    const QString message = refusalOf(worker, errors);
    QVERIFY(!worker.isRunning());
    QCOMPARE(message, QStringLiteral("Failed to write the List payload manifest"));
    QVERIFY2(!QFileInfo::exists(QDir(canary).filePath(QStringLiteral("bundle"))),
             "the output folder was made through the junction");
    QVERIFY2(sak::test::canaryIntact(canary, canary_name, canary_bytes), "the canary changed");
    QCOMPARE(QDir(canary)
                 .entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)
                 .size(),
             1);
}

QTEST_GUILESS_MAIN(TestOfflineDeploymentWorker)
#include "test_offline_deployment_worker.moc"
