// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_openpgp.cpp
/// @brief The OpenPGP verifier against real vendor signatures (recorded 2026-11-16) and against
///        test-only keys made for the cases a vendor file cannot show: EdDSA data signatures, an
///        expired key, a revoked subkey, a short RSA key, SHA-1, canonical text, clearsigning.

#include "sak/openpgp.h"
#include "sak/rsa_signature.h"

#include <QCryptographicHash>
#include <QFile>
#include <QTimeZone>
#include <QtTest/QtTest>

namespace {

QByteArray fixture(const QString& relative) {
    QFile file(QStringLiteral(SAK_IMAGE_CATALOG_FIXTURES) + QLatin1Char('/') + relative);
    if (!file.open(QIODevice::ReadOnly)) {
        qFatal("missing fixture %s", qPrintable(relative));
    }
    return file.readAll();
}

QByteArray pinnedKey(const QString& id) {
    QFile file(QStringLiteral(":/image_catalog/keys/%1").arg(id));
    if (!file.open(QIODevice::ReadOnly)) {
        qFatal("missing pinned key %s", qPrintable(id));
    }
    return file.readAll();
}

/// The certificates in @p data. One that does not parse comes back as a single empty certificate,
/// which signs nothing: every test that uses it then fails on its own assertion, rather than the
/// run stopping at a qFatal that a crash-aware runner cannot tell from a broken harness.
QList<sak::openpgp::Certificate> certificates(const QByteArray& data) {
    auto parsed = sak::openpgp::parseCertificates(data);
    if (!parsed) {
        qCritical("certificate did not parse: %s", qPrintable(parsed.error()));
        return {sak::openpgp::Certificate{}};
    }
    return *parsed;
}

/// The day the vendor fixtures were recorded: their signatures and keys are valid then.
QDateTime recorded() {
    return QDateTime(QDate(2026, 11, 16), QTime(12, 0), QTimeZone::UTC);
}

QDateTime in2023() {
    return QDateTime(QDate(2023, 1, 1), QTime(0, 0), QTimeZone::UTC);
}

QString trimmedHex(const QString& fingerprint_file) {
    return QString::fromLatin1(fixture(fingerprint_file)).trimmed();
}

struct VendorFixture {
    const char* name;
    const char* data;
    const char* signature;
    const char* key;
    const char* signer;
};

// Each vendor's own checksum file and signature, recorded 2026-11-16, and the key that signed it.
const VendorFixture kVendorFixtures[] = {
    {"ubuntu",
     "ubuntu-SHA256SUMS",
     "ubuntu-SHA256SUMS.gpg",
     "ubuntu-cdimage-2012.asc",
     "843938DF228D22F7B3742BC0D94AA3F0EFE21092"},
    {"kubuntu",
     "kubuntu-SHA256SUMS",
     "kubuntu-SHA256SUMS.gpg",
     "ubuntu-cdimage-2012.asc",
     "843938DF228D22F7B3742BC0D94AA3F0EFE21092"},
    {"debian-netinst",
     "debian-netinst-SHA256SUMS",
     "debian-netinst-SHA256SUMS.sign",
     "debian-cd.asc",
     "DF9B9C49EAA9298432589D76DA87E80D6294BE9B"},
    {"debian-live",
     "debian-live-SHA256SUMS",
     "debian-live-SHA256SUMS.sign",
     "debian-cd.asc",
     "DF9B9C49EAA9298432589D76DA87E80D6294BE9B"},
    {"mint",
     "mint-sha256sum.txt",
     "mint-sha256sum.txt.gpg",
     "linuxmint-iso.asc",
     "27DEB15644C6B3CF3BD7D291300F846BA25BAE09"},
    {"kali",
     "kali-SHA256SUMS",
     "kali-SHA256SUMS.gpg",
     "kali-2025.asc",
     "827C8569F2518CC677FECA1AED65462EC8D5E4C5"},
    {"gparted",
     "gparted-CHECKSUMS.TXT",
     "gparted-CHECKSUMS.TXT.gpg",
     "steven-shiau.asc",
     "EB1DD5BF6F88820BBCF5356C8E94C9CD163E3FB0"},
    {"clonezilla-nchc",
     "clonezilla-SHA256SUMS",
     "clonezilla-SHA256SUMS.gpg",
     "drbl-project.asc",
     "54C0821A48715DAFD61BFCAF667857D045599AFD"},
    {"popos-intel",
     "popos-SHA256SUMS",
     "popos-SHA256SUMS.gpg",
     "popos-iso.asc",
     "63C46DF0140D738961429F4E204DD8AEC33A7AFF"},
    {"popos-nvidia",
     "popos-nvidia-SHA256SUMS",
     "popos-nvidia-SHA256SUMS.gpg",
     "popos-iso.asc",
     "63C46DF0140D738961429F4E204DD8AEC33A7AFF"},
    {"tumbleweed",
     "tw-snapshot.sha256",
     "tw-snapshot.sha256.asc",
     "opensuse.asc",
     "AD485664E901B867051AB15F35A2F86E29B700A4"},
    {"leap",
     "leap.sha512",
     "leap.sha512.asc",
     "opensuse.asc",
     "AD485664E901B867051AB15F35A2F86E29B700A4"},
};

}  // namespace

class TestOpenPgp : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void vendorChecksumSignaturesVerify_data();
    void vendorChecksumSignaturesVerify();
    void aTamperedChecksumFileFails();
    void aSignatureByAnotherVendorsKeyIsNotTrusted();
    void bothProxmoxSignaturesMustHold();
    void fedoraClearsignedGivesOnlyTheSignedText();
    void aTamperedClearsignedFileFails();
    void imageSignaturesNameAPinnedKey_data();
    void imageSignaturesNameAPinnedKey();
    void everyPinnedKeyParsesWithItsSubkeys();
    void edDsaDataSignatureVerifies();
    void edDsaSignatureOverOtherDataFails();
    void textModeSignatureCoversCanonicalLineEnds();
    void sha1DocumentSignatureIsRefused();
    void signatureMadeAfterTheKeyExpiredIsRefused();
    void signatureMadeBeforeExpiryStillVerifies();
    void revokedSubkeySignatureIsRefused();
    void shortRsaKeyIsRefused();
    void clearsignedCanonicalTextAndDashEscapes();
    void signatureDatedInTheFutureIsRefused();
    void armorWithABadChecksumIsRefused();
    void criticalUnknownSubpacketIsRefused();
    void truncatedPacketIsRefused();
    void opensslSignatureVerifies();
};

void TestOpenPgp::vendorChecksumSignaturesVerify_data() {
    QTest::addColumn<QString>("data");
    QTest::addColumn<QString>("signature");
    QTest::addColumn<QString>("key");
    QTest::addColumn<QString>("signer");
    for (const VendorFixture& row : kVendorFixtures) {
        QTest::newRow(row.name) << QString::fromLatin1(row.data)
                                << QString::fromLatin1(row.signature)
                                << QString::fromLatin1(row.key) << QString::fromLatin1(row.signer);
    }
}

void TestOpenPgp::vendorChecksumSignaturesVerify() {
    QFETCH(QString, data);
    QFETCH(QString, signature);
    QFETCH(QString, key);
    QFETCH(QString, signer);
    const auto verified = sak::openpgp::verifyDetached(fixture("listings/" + signature),
                                                       fixture("listings/" + data),
                                                       certificates(pinnedKey(key)),
                                                       recorded());
    QVERIFY2(verified, qPrintable(verified ? QString() : verified.error()));
    QCOMPARE(sak::openpgp::hexOf(verified->primary_fingerprint), signer);
}

void TestOpenPgp::aTamperedChecksumFileFails() {
    QByteArray data = fixture("listings/ubuntu-SHA256SUMS");
    data[3] = data[3] == 'a' ? 'b' : 'a';  // one hex digit of the first digest
    const auto verified =
        sak::openpgp::verifyDetached(fixture("listings/ubuntu-SHA256SUMS.gpg"),
                                     data,
                                     certificates(pinnedKey("ubuntu-cdimage-2012.asc")),
                                     recorded());
    QVERIFY(!verified);
    QVERIFY2(verified.error().contains(QStringLiteral("Bad signature")),
             qPrintable(verified.error()));
}

void TestOpenPgp::aSignatureByAnotherVendorsKeyIsNotTrusted() {
    const auto check = sak::openpgp::DetachedSignatureCheck::create(
        fixture("listings/ubuntu-SHA256SUMS.gpg"), certificates(pinnedKey("debian-cd.asc")));
    QVERIFY(check);
    QVERIFY(!check->signedByPinnedKey());
    const auto verified = sak::openpgp::verifyDetached(fixture("listings/ubuntu-SHA256SUMS.gpg"),
                                                       fixture("listings/ubuntu-SHA256SUMS"),
                                                       certificates(pinnedKey("debian-cd.asc")),
                                                       recorded());
    QVERIFY(!verified);
    QVERIFY2(verified.error().contains(QStringLiteral("not pinned")), qPrintable(verified.error()));
}

// Proxmox signs SHA256SUMS with its current and its previous release key. Both are pinned, so both
// signatures must verify; with only one key pinned, the other signature is simply not ours to
// judge, and the pinned one still carries the file.
void TestOpenPgp::bothProxmoxSignaturesMustHold() {
    QList<sak::openpgp::Certificate> both = certificates(pinnedKey("proxmox-trixie.asc"));
    both.append(certificates(pinnedKey("proxmox-bookworm.asc")));
    const QByteArray sums = fixture("listings/proxmox-SHA256SUMS");
    const QByteArray sigs = fixture("listings/proxmox-SHA256SUMS.asc");
    QVERIFY(sak::openpgp::verifyDetached(sigs, sums, both, recorded()));
    QVERIFY(sak::openpgp::verifyDetached(
        sigs, sums, certificates(pinnedKey("proxmox-bookworm.asc")), recorded()));
    QByteArray tampered = sums;
    tampered.append('\n');
    QVERIFY(!sak::openpgp::verifyDetached(sigs, tampered, both, recorded()));
}

void TestOpenPgp::fedoraClearsignedGivesOnlyTheSignedText() {
    QByteArray message = fixture("listings/fedora-CHECKSUM");
    // Anything outside the signed block must never be read as a checksum.
    message.prepend("SHA256 (Fedora-Workstation-Live-45-1.4.x86_64.iso) = " + QByteArray(64, '0') +
                    "\n");
    const auto text = sak::openpgp::verifyClearsigned(message,
                                                      certificates(pinnedKey("fedora-45.asc")),
                                                      recorded());
    QVERIFY2(text, qPrintable(text ? QString() : text.error()));
    QVERIFY(text->text.contains("SHA256 (Fedora-Workstation-Live-45-1.4.x86_64.iso) = "));
    QVERIFY(!text->text.contains(QByteArray(64, '0')));
    QVERIFY(!text->text.contains("BEGIN PGP"));
    QCOMPARE(sak::openpgp::hexOf(text->signer.primary_fingerprint),
             QStringLiteral("4F50A6114CD5C6976A7F1179655A4B02F577861E"));
}

void TestOpenPgp::aTamperedClearsignedFileFails() {
    QByteArray message = fixture("listings/fedora-CHECKSUM");
    const qsizetype at = message.indexOf("= ") + 2;
    message[at] = message[at] == 'a' ? 'b' : 'a';
    QVERIFY(!sak::openpgp::verifyClearsigned(
        message, certificates(pinnedKey("fedora-45.asc")), recorded()));
    // And the right file under another release's key is not trusted either.
    QVERIFY(!sak::openpgp::verifyClearsigned(
        fixture("listings/fedora-CHECKSUM"), certificates(pinnedKey("fedora-44.asc")), recorded()));
}

void TestOpenPgp::imageSignaturesNameAPinnedKey_data() {
    QTest::addColumn<QString>("signature");
    QTest::addColumn<QString>("key");
    QTest::newRow("arch (EdDSA)") << "arch-iso.sig" << "arch-pierre-schmitz.asc";
    QTest::newRow("tails (EdDSA subkey)") << "tails-img.sig" << "tails.asc";
    QTest::newRow("truenas (binary RSA)") << "truenas-iso.gpg" << "truenas-ix-secteam.asc";
    QTest::newRow("raspberry pi") << "rpi-img.xz.sig" << "raspberrypi-downloads.asc";
    QTest::newRow("raspberry pi lite") << "rpi-lite.sig" << "raspberrypi-downloads.asc";
    QTest::newRow("systemrescue (RSA subkey)")
        << "systemrescue-iso.asc" << "systemrescue-fdupoux.asc";
}

void TestOpenPgp::imageSignaturesNameAPinnedKey() {
    QFETCH(QString, signature);
    QFETCH(QString, key);
    const auto check = sak::openpgp::DetachedSignatureCheck::create(
        fixture("listings/" + signature), certificates(pinnedKey(key)));
    QVERIFY2(check, qPrintable(check ? QString() : check.error()));
    QVERIFY(check->signedByPinnedKey());
}

void TestOpenPgp::everyPinnedKeyParsesWithItsSubkeys() {
    const auto tails = certificates(pinnedKey("tails.asc"));
    QCOMPARE(tails.size(), 1);
    // The ed25519 subkey that signs Tails 7.17 is bound, carries a back-signature, and can sign.
    bool found = false;
    for (const auto& subkey : tails.first().subkeys) {
        if (sak::openpgp::hexOf(subkey.packet.fingerprint) ==
            QStringLiteral("CEB36DE785728E708F593B75C69FF0E4C08F8209")) {
            found = subkey.can_sign && !subkey.revoked.isValid();
        }
    }
    QVERIFY(found);
    // Raspberry Pi's new signing subkey (2026-11-11) is bound too.
    bool rpi = false;
    for (const auto& subkey :
         certificates(pinnedKey("raspberrypi-downloads.asc")).first().subkeys) {
        rpi = rpi || sak::openpgp::hexOf(subkey.packet.fingerprint) ==
                         QStringLiteral("A1CAF182838106A012274F5F18215E13B0FD02F5");
    }
    QVERIFY(rpi);
}

void TestOpenPgp::edDsaDataSignatureVerifies() {
    const auto verified = sak::openpgp::verifyDetached(fixture("test_keys/eddsa-data.sig"),
                                                       fixture("test_keys/data.txt"),
                                                       certificates(fixture("test_keys/eddsa.asc")),
                                                       in2023());
    QVERIFY2(verified, qPrintable(verified ? QString() : verified.error()));
    QCOMPARE(sak::openpgp::hexOf(verified->primary_fingerprint), trimmedHex("test_keys/eddsa.fpr"));
    QVERIFY(verified->signing_fingerprint != verified->primary_fingerprint);  // the subkey signed
}

void TestOpenPgp::edDsaSignatureOverOtherDataFails() {
    QByteArray data = fixture("test_keys/data.txt");
    data.append('x');
    const auto verified = sak::openpgp::verifyDetached(fixture("test_keys/eddsa-data.sig"),
                                                       data,
                                                       certificates(fixture("test_keys/eddsa.asc")),
                                                       in2023());
    QVERIFY(!verified);
}

void TestOpenPgp::textModeSignatureCoversCanonicalLineEnds() {
    const auto certs = certificates(fixture("test_keys/rsa.asc"));
    const QByteArray data = fixture("test_keys/data.txt");
    QVERIFY(sak::openpgp::verifyDetached(
        fixture("test_keys/rsa-data-text.sig"), data, certs, in2023()));
    QByteArray crlf = data;
    crlf.replace("\n", "\r\n");
    QVERIFY(sak::openpgp::verifyDetached(
        fixture("test_keys/rsa-data-text.sig"), crlf, certs, in2023()));
    // A binary signature is over the exact bytes: CRLF is different data.
    QVERIFY(sak::openpgp::verifyDetached(fixture("test_keys/rsa-data.sig"), data, certs, in2023()));
    QVERIFY(
        !sak::openpgp::verifyDetached(fixture("test_keys/rsa-data.sig"), crlf, certs, in2023()));
}

void TestOpenPgp::sha1DocumentSignatureIsRefused() {
    const auto verified = sak::openpgp::verifyDetached(fixture("test_keys/rsa-data-sha1.sig"),
                                                       fixture("test_keys/data.txt"),
                                                       certificates(fixture("test_keys/rsa.asc")),
                                                       in2023());
    QVERIFY(!verified);
    QVERIFY2(verified.error().contains(QStringLiteral("SHA-1")), qPrintable(verified.error()));
}

void TestOpenPgp::signatureMadeAfterTheKeyExpiredIsRefused() {
    const auto certs = certificates(fixture("test_keys/expiring.asc"));
    QVERIFY(certs.first().primary.expires.isValid());
    const auto verified = sak::openpgp::verifyDetached(fixture("test_keys/expiring-made-2022.sig"),
                                                       fixture("test_keys/data.txt"),
                                                       certs,
                                                       in2023());
    QVERIFY(!verified);
    QVERIFY2(verified.error().contains(QStringLiteral("expired")), qPrintable(verified.error()));
}

void TestOpenPgp::signatureMadeBeforeExpiryStillVerifies() {
    QVERIFY(sak::openpgp::verifyDetached(fixture("test_keys/expiring-made-2020.sig"),
                                         fixture("test_keys/data.txt"),
                                         certificates(fixture("test_keys/expiring.asc")),
                                         in2023()));
}

void TestOpenPgp::revokedSubkeySignatureIsRefused() {
    const QByteArray signature = fixture("test_keys/revoked-subkey.sig");
    const QByteArray data = fixture("test_keys/data.txt");
    // Before the revocation the same signature is good: the revocation is what refuses it.
    QVERIFY(sak::openpgp::verifyDetached(
        signature, data, certificates(fixture("test_keys/revoked-before.asc")), in2023()));
    const auto verified = sak::openpgp::verifyDetached(
        signature, data, certificates(fixture("test_keys/revoked.asc")), in2023());
    QVERIFY(!verified);
    QVERIFY2(verified.error().contains(QStringLiteral("revoked")), qPrintable(verified.error()));
}

void TestOpenPgp::shortRsaKeyIsRefused() {
    // A 1024-bit key cannot even prove its own self-signature here, so it is refused as a key, and
    // the reason names the minimum.
    const auto parsed = sak::openpgp::parseCertificates(fixture("test_keys/short.asc"));
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains(QStringLiteral("2048")), qPrintable(parsed.error()));
}

void TestOpenPgp::clearsignedCanonicalTextAndDashEscapes() {
    const auto text = sak::openpgp::verifyClearsigned(fixture("test_keys/clear.txt.asc"),
                                                      certificates(fixture("test_keys/rsa.asc")),
                                                      in2023());
    QVERIFY2(text, qPrintable(text ? QString() : text.error()));
    QVERIFY(text->text.contains("\n-- a line that starts with a dash\n"));  // unescaped
    QVERIFY(!text->text.contains("- -- a line"));
}

void TestOpenPgp::signatureDatedInTheFutureIsRefused() {
    const auto verified =
        sak::openpgp::verifyDetached(fixture("listings/ubuntu-SHA256SUMS.gpg"),
                                     fixture("listings/ubuntu-SHA256SUMS"),
                                     certificates(pinnedKey("ubuntu-cdimage-2012.asc")),
                                     QDateTime(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::UTC));
    QVERIFY(!verified);
    QVERIFY2(verified.error().contains(QStringLiteral("future")), qPrintable(verified.error()));
}

void TestOpenPgp::armorWithABadChecksumIsRefused() {
    QByteArray armored = fixture("test_keys/rsa.asc");
    const qsizetype crc = armored.lastIndexOf("\n=");
    QVERIFY(crc > 0);
    armored[crc + 2] = armored[crc + 2] == 'A' ? 'B' : 'A';
    const auto parsed = sak::openpgp::parseCertificates(armored);
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains(QStringLiteral("checksum")), qPrintable(parsed.error()));
}

// A v4 signature with a critical subpacket of an unknown type (100) in its hashed area.
void TestOpenPgp::criticalUnknownSubpacketIsRefused() {
    QByteArray body;
    body.append(char(4)).append(char(0)).append(char(1)).append(
        char(8));                                                        // v4, binary, RSA, SHA256
    const QByteArray hashed =
        QByteArray::fromHex("0502") + QByteArray::fromHex("5f000000") +  // creation
        QByteArray::fromHex("02e400");                     // length 2: type 100 | critical, 1 byte
    body.append(char(0)).append(char(hashed.size())).append(hashed);
    body.append(char(0)).append(char(0));                  // no unhashed subpackets
    body.append(char(0x12)).append(char(0x34));            // digest prefix
    body.append(char(0)).append(char(8)).append(char(1));  // an 8-bit MPI
    const auto parsed = sak::openpgp::parseSignatureBody(body);
    QVERIFY(!parsed);
    QVERIFY2(parsed.error().contains(QStringLiteral("critical")), qPrintable(parsed.error()));
}

void TestOpenPgp::truncatedPacketIsRefused() {
    QByteArray binary = *sak::openpgp::dearmor(fixture("listings/ubuntu-SHA256SUMS.gpg"));
    binary.chop(10);
    QVERIFY(!sak::openpgp::parsePackets(binary));
}

void TestOpenPgp::opensslSignatureVerifies() {
    const QByteArray key = pinnedKey("opnsense-26.7.pem");
    const QByteArray sums = fixture("listings/opnsense-checksums.sha256");
    const QByteArray signature =
        QByteArray::fromBase64(fixture("listings/opnsense-checksums.sha256.sig").simplified());
    const QByteArray digest = QCryptographicHash::hash(sums, QCryptographicHash::Sha256);
    const auto good = sak::verifyRsaPkcs1WithPem(key, sak::RsaDigest::Sha256, digest, signature);
    QVERIFY2(good, qPrintable(good ? QString() : good.error()));
    QByteArray tampered = sums;
    tampered[10] = tampered[10] == 'a' ? 'b' : 'a';
    QVERIFY(
        !sak::verifyRsaPkcs1WithPem(key,
                                    sak::RsaDigest::Sha256,
                                    QCryptographicHash::hash(tampered, QCryptographicHash::Sha256),
                                    signature));
}

QTEST_GUILESS_MAIN(TestOpenPgp)
#include "test_openpgp.moc"
