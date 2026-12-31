// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file image_flash_rules.h
/// @brief What the download library says about writing an image to a drive: an image that starts
///        only from a Ventoy drive (Hiren's BootCD PE) is never written raw, whatever its file is
///        called and wherever it came from. The image is known by its ISO volume label.

#include "sak/image_catalog.h"

#include <QString>

namespace sak::image_catalog {

/// The library entry whose image must go on a Ventoy drive, when @p iso_volume_label is one;
/// nullptr otherwise.
[[nodiscard]] const Entry* ventoyOnlyEntry(const Catalog& catalog, const QString& iso_volume_label);

/// Why the image at @p path may not be written to a drive raw, read against the built-in library;
/// empty when it may. A library that cannot be read refuses (it is compiled in, so that is a
/// broken build, and the rule cannot be checked).
[[nodiscard]] QString rawWriteRefusal(const QString& path);

/// Whether the image at @p path must go on a Ventoy drive (see rawWriteRefusal()).
[[nodiscard]] bool needsVentoyDrive(const QString& path);

}  // namespace sak::image_catalog
