// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_manifest.h
/// @brief A TRUSTED bundle's manifest.json, the CSP built from it, and the check that the
///        bundle compiled in is the one its manifest describes (docs/WEB_HOST_PLAN.md, W-D10).
///
/// A TRUSTED page's script-src lists exactly its scripts' SHA-256 values (CSP hash sources,
/// matched through each script's integrity attribute), so a script with any other bytes does not
/// run. Those values come from the bundle's manifest.json, which its build writes beside the
/// files: format 1; files, every other file the bundle ships, sorted by path, each with its path,
/// size and lower-case hex SHA-256; scripts, the entry's scripts in load order; csp, the entry's
/// exact policy. The host builds the policy from the manifest itself (trustedCspFromManifest),
/// and loads the page only when the manifest's csp and the entry's CSP meta element both equal
/// that, and every file's bytes match the manifest. The interceptor (checkTrustedRequest) stays
/// the second guard on what the page may request.

#pragma once

#include "sak/web_host_export.h"
#include "sak/web_host_policy.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <expected>

namespace sak::web_host {

/// The manifest's file name, directly under the bundle's prefix (never one of its files).
inline constexpr auto kBundleManifestName = "manifest.json";
/// The one manifest format this host reads.
inline constexpr int kBundleManifestFormat = 1;
/// A manifest larger than this is refused unread (a bundle of a few hundred files is ~30 KiB).
inline constexpr qsizetype kMaxBundleManifestBytes = qsizetype{1024} * 1024;
/// A bundle lists at most this many files, and its entry at most kMaxBundleScripts scripts.
inline constexpr qsizetype kMaxBundleFiles = 2048;
inline constexpr qsizetype kMaxBundleScripts = 16;
/// A SHA-256 digest: 32 bytes, written as 64 lower-case hex digits in the manifest.
inline constexpr qsizetype kSha256Bytes = 32;

/// One file of a bundle as its manifest lists it.
struct BundleFile {
    QString path;       ///< relative to the bundle's prefix: "main.js", "assets/x.woff2"
    qint64 bytes{0};    ///< its size
    QByteArray sha256;  ///< its SHA-256, the 32 raw bytes
};

/// A bundle's manifest.json, read and checked (parseBundleManifest).
struct BundleManifest {
    QList<BundleFile> files;  ///< sorted by path, each once
    QStringList scripts;      ///< the entry's scripts in load order, each one of files
    QString csp;              ///< the entry's exact policy, as the bundle's build wrote it
};

/// The TRUSTED policy for scripts with these SHA-256 digests (raw bytes, in load order):
/// script-src is "'sha256-" + base64(digest) + "'" for each, joined by single spaces; style-src,
/// img-src and font-src reach qrc: only; nothing else is allowed, no eval of any kind, and every
/// script sink takes a Trusted Type of the one policy kTrustedTypesPolicyName.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString trustedCsp(const QList<QByteArray>& script_digests);

/// @p json read as @p bundle's manifest: format kBundleManifestFormat; files a non-empty array,
/// strictly sorted by path, of objects with exactly path (a file @p bundle's page may request,
/// never kBundleManifestName), bytes (a non-negative integer) and sha256 (64 lower-case hex
/// digits); scripts a non-empty array of paths in files; csp a string. Anything else, or a
/// field more or less, is refused with the reason.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<BundleManifest, QString> parseBundleManifest(
    const QByteArray& json, const WebHostBundle& bundle);

/// trustedCsp of the manifest's scripts' digests, in the order scripts lists them.
[[nodiscard]] SAK_WEB_HOST_POLICY_API QString
trustedCspFromManifest(const BundleManifest& manifest);

/// @p bytes are what @p manifest lists for @p path: listed, the same size and the same SHA-256.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<void, QString> checkBundleFile(
    const BundleManifest& manifest, const QString& path, const QByteArray& bytes);

/// The compiled-in @p bundle is the one its manifest describes, read from qrc: its manifest.json
/// parses; the manifest's csp equals trustedCspFromManifest; every listed file reads with the
/// listed bytes; the entry is listed and passes checkEntryPage with that policy. Returns the
/// policy, or the first reason to refuse the page.
[[nodiscard]] SAK_WEB_HOST_POLICY_API std::expected<QString, QString> checkTrustedBundle(
    const WebHostBundle& bundle);

}  // namespace sak::web_host
