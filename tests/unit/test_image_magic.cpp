// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_image_magic.cpp
/// @brief imageMimeFromMagic: a picture's type from the bytes it starts with. PNG, JPEG, GIF, WebP
/// and BMP each give their type; text, nothing and a signature cut short give none; and bytes that
/// only start like a picture (a WAV in a RIFF, "BMW ...") are not taken for one.

#include "sak/image_magic.h"

#include <QtTest/QtTest>

using namespace sak;

namespace {

/// "RIFF", a little-endian size, then the form type.
QByteArray riff(const QByteArray& form) {
    return QByteArray("RIFF") + QByteArray::fromHex("24000000") + form;
}

}  // namespace

class TestImageMagic : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void signaturesGiveTheirType_data();
    void signaturesGiveTheirType();
    void textNothingAndCutSignaturesGiveNone_data();
    void textNothingAndCutSignaturesGiveNone();
    void lookalikesAreNotTakenForPictures_data();
    void lookalikesAreNotTakenForPictures();
};

void TestImageMagic::signaturesGiveTheirType_data() {
    QTest::addColumn<QByteArray>("bytes");
    QTest::addColumn<QString>("mime");
    QTest::newRow("png") << QByteArray::fromHex("89504E470D0A1A0A0000000D49484452")
                         << QString(kImageMimePng);
    QTest::newRow("jpeg") << QByteArray::fromHex("FFD8FFE000104A46494600")
                          << QString(kImageMimeJpeg);
    QTest::newRow("gif87a") << QByteArray("GIF87a\x01\x00\x01\x00", 10) << QString(kImageMimeGif);
    QTest::newRow("gif89a") << QByteArray("GIF89a\x01\x00\x01\x00", 10) << QString(kImageMimeGif);
    QTest::newRow("webp") << riff("WEBPVP8 ") << QString(kImageMimeWebp);
    // "BM", size, reserved words, pixel offset, then a BITMAPINFOHEADER (40) and a V5 header (124).
    QTest::newRow("bmp") << QByteArray::fromHex("424D46000000000000003600000028000000")
                         << QString(kImageMimeBmp);
    QTest::newRow("bmp-v5") << QByteArray::fromHex("424D46000000000000008A0000007C000000")
                            << QString(kImageMimeBmp);
}

void TestImageMagic::signaturesGiveTheirType() {
    QFETCH(QByteArray, bytes);
    QFETCH(QString, mime);
    QCOMPARE(imageMimeFromMagic(bytes), mime);
}

void TestImageMagic::textNothingAndCutSignaturesGiveNone_data() {
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("text") << QByteArray("Just a note about the printer.");
    QTest::newRow("empty") << QByteArray();
    QTest::newRow("png-cut") << QByteArray::fromHex("89504E");
    QTest::newRow("jpeg-cut") << QByteArray::fromHex("FFD8");
    QTest::newRow("gif-cut") << QByteArray("GIF");
    QTest::newRow("webp-cut") << riff("WEB");
    QTest::newRow("bmp-mark-only") << QByteArray("BM");
    QTest::newRow("bmp-cut") << QByteArray::fromHex("424D4600000000000000360000002800");
}

void TestImageMagic::textNothingAndCutSignaturesGiveNone() {
    QFETCH(QByteArray, bytes);
    QVERIFY2(imageMimeFromMagic(bytes).isEmpty(), bytes.toHex().constData());
}

void TestImageMagic::lookalikesAreNotTakenForPictures_data() {
    QTest::addColumn<QByteArray>("bytes");
    QTest::newRow("png-letters") << QByteArray("PNG image, honestly");
    QTest::newRow("png-one-byte-off") << QByteArray::fromHex("89504E580D0A1A0A");
    QTest::newRow("jpeg-two-of-three") << QByteArray::fromHex("FFD800E0");
    QTest::newRow("riff-wav") << riff("WAVEfmt ");
    QTest::newRow("bmw") << QByteArray("BMW makes fast cars, they say.");
    // "BM" and reserved words that are not zero.
    QTest::newRow("bmp-reserved-set")
        << QByteArray::fromHex("424D46000000010000003600000028000000");
    // "BM", zero reserved words, but an info header size no BMP has.
    QTest::newRow("bmp-odd-info-size")
        << QByteArray::fromHex("424D46000000000000003600000029000000");
}

void TestImageMagic::lookalikesAreNotTakenForPictures() {
    QFETCH(QByteArray, bytes);
    QVERIFY2(imageMimeFromMagic(bytes).isEmpty(), bytes.toHex().constData());
}

QTEST_GUILESS_MAIN(TestImageMagic)
#include "test_image_magic.moc"
