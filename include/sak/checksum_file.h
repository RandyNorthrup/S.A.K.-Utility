// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file checksum_file.h
/// @brief Reads the digest a vendor publishes for one file out of its checksum file.
///
/// Vendors publish digests in several shapes, all read here:
///  - GNU sums ("<hex>  name" or "<hex> *name"), Ubuntu, Debian, Kali, Proxmox and most others;
///  - BSD records ("SHA256 (name) = <hex>"), Fedora and OPNsense;
///  - files grouping several algorithms under headings ("### SHA256SUMS:", "sha256sum:"),
///    GParted, Clonezilla and FreeDOS, where a BLAKE2 or SHA-256 digest can have the same length
///    and only the heading tells them apart;
///  - a bare digest with no name (TrueNAS's .sha256).
/// A token counts as a digest only when it has exactly the algorithm's length in hex, so a word in
/// a release note can never be taken for one.

#include <QByteArray>
#include <QString>

namespace sak::checksum_file {

/// Hex length of a digest of @p algorithm ("sha256", "sha512", "sha1", "md5"), or 0 if unknown.
[[nodiscard]] qsizetype hexLength(const QString& algorithm);

/// True when @p token is exactly @p hex_length hexadecimal characters.
[[nodiscard]] bool isHexDigestOfLength(const QString& token, qsizetype hex_length);

/// The algorithm a heading line names ("### SHA256SUMS:" or "sha256sum:" gives "SHA256"), or empty
/// when @p line is not a heading.
[[nodiscard]] QString sectionAlgorithm(const QString& line);

/// The digest a BSD record ("SHA256 (name) = hex") gives for @p file_name under @p algorithm, or
/// empty when the line is not one, or names another file or algorithm.
[[nodiscard]] QString bsdRecordDigest(const QString& line,
                                      const QString& file_name,
                                      const QString& algorithm);

/// The digest one line of a checksum file gives for @p file_name, or empty. A heading line sets
/// @p section, and a GNU record under another algorithm's heading is passed over.
[[nodiscard]] QString lineDigest(const QString& line,
                                 const QString& file_name,
                                 const QString& algorithm,
                                 QString& section);

/// The lower-case hex digest @p text publishes for @p file_name under @p algorithm, or empty when
/// it publishes none. With @p file_name empty the whole text must be one bare digest.
[[nodiscard]] QString digestFor(const QString& text,
                                const QString& file_name,
                                const QString& algorithm);

}  // namespace sak::checksum_file
