// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/image_magic.h"

#include <QByteArrayView>
#include <QtEndian>

#include <algorithm>
#include <array>

namespace sak {

namespace {

constexpr QByteArrayView kPngMagic{"\x89PNG"};
constexpr QByteArrayView kJpegMagic{"\xFF\xD8\xFF"};
constexpr QByteArrayView kGifMagic{"GIF8"};
constexpr QByteArrayView kRiffMagic{"RIFF"};
constexpr QByteArrayView kWebpSignature{"WEBP"};
constexpr QByteArrayView kBmpMagic{"BM"};
/// A WebP file is "RIFF", a 4-byte size, then "WEBP".
constexpr qsizetype kWebpSignatureOffset = 8;
constexpr qsizetype kWebpSignatureLength = 4;
/// A BMP file header is "BM", the file size, two reserved words that are zero, and the offset of
/// the pixels; the info header after it starts with its own size, one of a few known values. A
/// two-letter mark alone is too common to trust ("BMW ...").
constexpr qsizetype kBmpReservedOffset = 6;
constexpr qsizetype kBmpReservedLength = 4;
constexpr qsizetype kBmpInfoSizeOffset = 14;
constexpr qsizetype kBmpMinimumBytes = 18;
/// BITMAPCOREHEADER, BITMAPINFOHEADER, the two Adobe variants, OS/2 2.x, V4 and V5.
constexpr auto kBmpInfoHeaderSizes = std::to_array<quint32>({12, 40, 52, 56, 64, 108, 124});

bool isWebp(const QByteArray& bytes) {
    return bytes.startsWith(kRiffMagic) &&
           bytes.size() >= kWebpSignatureOffset + kWebpSignatureLength &&
           QByteArrayView(bytes).sliced(kWebpSignatureOffset, kWebpSignatureLength) ==
               kWebpSignature;
}

bool isBmp(const QByteArray& bytes) {
    if (!bytes.startsWith(kBmpMagic) || bytes.size() < kBmpMinimumBytes ||
        bytes.mid(kBmpReservedOffset, kBmpReservedLength) != QByteArray(kBmpReservedLength, '\0')) {
        return false;
    }
    const auto info_size = qFromLittleEndian<quint32>(bytes.constData() + kBmpInfoSizeOffset);
    return std::ranges::find(kBmpInfoHeaderSizes, info_size) != kBmpInfoHeaderSizes.end();
}

}  // namespace

QString imageMimeFromMagic(const QByteArray& bytes) {
    if (bytes.startsWith(kPngMagic)) {
        return {kImageMimePng};
    }
    if (bytes.startsWith(kJpegMagic)) {
        return {kImageMimeJpeg};
    }
    if (bytes.startsWith(kGifMagic)) {
        return {kImageMimeGif};
    }
    if (isWebp(bytes)) {
        return {kImageMimeWebp};
    }
    if (isBmp(bytes)) {
        return {kImageMimeBmp};
    }
    return {};
}

}  // namespace sak
