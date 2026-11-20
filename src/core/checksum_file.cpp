// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file checksum_file.cpp
/// @brief Digest lookup in a vendor's checksum file (GNU, BSD, sectioned, bare).

#include "sak/checksum_file.h"

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>

namespace sak::checksum_file {

namespace {

constexpr qsizetype kMd5HexLength = 32;
constexpr qsizetype kSha1HexLength = 40;
constexpr qsizetype kSha256HexLength = 64;
constexpr qsizetype kSha512HexLength = 128;
constexpr int kBsdAlgorithmGroup = 1;
constexpr int kBsdFileNameGroup = 2;
constexpr int kBsdDigestGroup = 3;
constexpr qsizetype kRecordStride = 2;

QString normalizedAlgorithm(QString name) {
    return name.remove(QLatin1Char('-')).toUpper();
}

/// The digest one "<hex> name" record line gives for @p file_name, or empty.
QString gnuRecordDigest(const QString& line, const QString& file_name, qsizetype hex_length) {
    static const QRegularExpression kWhitespace(QStringLiteral("\\s+"));
    const QStringList parts = line.split(kWhitespace, Qt::SkipEmptyParts);
    for (qsizetype i = 0; i + 1 < parts.size(); i += kRecordStride) {
        QString name = parts.at(i + 1);
        if (name.startsWith(QLatin1Char('*'))) {
            name = name.mid(1);  // the binary-mode marker
        }
        if (name == file_name && isHexDigestOfLength(parts.at(i), hex_length)) {
            return parts.at(i).toLower();
        }
    }
    return {};
}

/// The whole of @p text as one bare digest, or empty.
QString bareDigest(const QString& text, qsizetype hex_length) {
    const QString trimmed = text.trimmed();
    return isHexDigestOfLength(trimmed, hex_length) ? trimmed.toLower() : QString();
}

}  // namespace

qsizetype hexLength(const QString& algorithm) {
    const QString name = normalizedAlgorithm(algorithm);
    if (name == QStringLiteral("SHA256")) {
        return kSha256HexLength;
    }
    if (name == QStringLiteral("SHA512")) {
        return kSha512HexLength;
    }
    if (name == QStringLiteral("SHA1")) {
        return kSha1HexLength;
    }
    if (name == QStringLiteral("MD5")) {
        return kMd5HexLength;
    }
    return 0;
}

bool isHexDigestOfLength(const QString& token, qsizetype hex_length) {
    if (hex_length <= 0 || token.size() != hex_length) {
        return false;
    }
    return std::ranges::all_of(token, [](QChar ch) {
        const QChar lower = ch.toLower();
        return (lower >= QLatin1Char('0') && lower <= QLatin1Char('9')) ||
               (lower >= QLatin1Char('a') && lower <= QLatin1Char('f'));
    });
}

QString sectionAlgorithm(const QString& line) {
    // "### SHA256SUMS:", "SHA1SUMS", "# B3SUMS:" (GParted, Clonezilla) and "sha256sum:" (FreeDOS).
    static const QRegularExpression kHeading(QStringLiteral("^#*\\s*([A-Za-z0-9]+?)sums?:?$"),
                                             QRegularExpression::CaseInsensitiveOption);
    const auto match = kHeading.match(line.trimmed());
    return match.hasMatch() ? match.captured(1).toUpper() : QString();
}

QString bsdRecordDigest(const QString& line, const QString& file_name, const QString& algorithm) {
    static const QRegularExpression kBsd(
        QStringLiteral("^([A-Za-z0-9-]+)\\s*\\(([^)]+)\\)\\s*=\\s*(\\S+)$"));
    const auto match = kBsd.match(line.trimmed());
    if (!match.hasMatch()) {
        return {};
    }
    // The line names its algorithm, so a SHA256 record must never satisfy a SHA-512 check.
    if (normalizedAlgorithm(match.captured(kBsdAlgorithmGroup)) != normalizedAlgorithm(algorithm) ||
        match.captured(kBsdFileNameGroup) != file_name) {
        return {};
    }
    const QString digest = match.captured(kBsdDigestGroup);
    return isHexDigestOfLength(digest, hexLength(algorithm)) ? digest.toLower() : QString();
}

QString digestFor(const QString& text, const QString& file_name, const QString& algorithm) {
    const qsizetype length = hexLength(algorithm);
    if (length == 0) {
        return {};
    }
    if (file_name.isEmpty()) {
        return bareDigest(text, length);
    }
    // Empty until a heading is seen; a plain sums file never sets it.
    QString section;
    for (const QString& raw : text.split(QLatin1Char('\n'), Qt::SkipEmptyParts)) {
        if (const QString digest = lineDigest(raw.trimmed(), file_name, algorithm, section);
            !digest.isEmpty()) {
            return digest;
        }
    }
    return {};
}

QString lineDigest(const QString& line,
                   const QString& file_name,
                   const QString& algorithm,
                   QString& section) {
    if (const QString heading = sectionAlgorithm(line); !heading.isEmpty()) {
        section = heading;
        return {};
    }
    if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
        return {};
    }
    if (const QString bsd = bsdRecordDigest(line, file_name, algorithm); !bsd.isEmpty()) {
        return bsd;
    }
    if (!section.isEmpty() && section != normalizedAlgorithm(algorithm)) {
        return {};  // a digest for an algorithm this check does not use
    }
    return gnuRecordDigest(line, file_name, hexLength(algorithm));
}

}  // namespace sak::checksum_file
