// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file image_flash_rules.cpp
/// @brief The download library's rules for writing an image to a drive.

#include "sak/image_flash_rules.h"

#include "sak/iso_analyzer.h"

#include <QRegularExpression>

#include <expected>

namespace sak::image_catalog {

namespace {

const std::expected<Catalog, QString>& builtInLibrary() {
    static const std::expected<Catalog, QString> kLibrary = loadBuiltInCatalog();
    return kLibrary;
}

}  // namespace

const Entry* ventoyOnlyEntry(const Catalog& catalog, const QString& iso_volume_label) {
    if (iso_volume_label.isEmpty()) {
        return nullptr;
    }
    for (const Entry& entry : catalog.entries) {
        if (entry.flash_method == QStringLiteral("ventoy") &&
            QRegularExpression(entry.flash_volume_label).match(iso_volume_label).hasMatch()) {
            return &entry;
        }
    }
    return nullptr;
}

QString rawWriteRefusal(const QString& path) {
    const auto& library = builtInLibrary();
    if (!library) {
        return QStringLiteral(
                   "The download library could not be read (%1), so S.A.K. cannot "
                   "tell whether this image may be written raw.")
            .arg(library.error());
    }
    const Entry* entry = ventoyOnlyEntry(*library, IsoAnalyzer::analyze(path).volume_label);
    if (entry == nullptr) {
        return {};
    }
    return QStringLiteral(
               "%1 does not start when it is written to a drive raw. Select it in Image "
               "Flasher with one USB drive: S.A.K. makes that a Ventoy drive if it is not one "
               "yet, and copies the image onto it.")
        .arg(entry->name);
}

bool needsVentoyDrive(const QString& path) {
    // With no library to look in, no image is known to need one; rawWriteRefusal then says why it
    // cannot be written.
    const auto& library = builtInLibrary();
    return library && ventoyOnlyEntry(*library, IsoAnalyzer::analyze(path).volume_label) != nullptr;
}

}  // namespace sak::image_catalog
