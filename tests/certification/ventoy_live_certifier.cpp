// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ventoy_live_certifier.cpp
/// @brief LIVE, DESTRUCTIVE: "Add to a Ventoy drive" on a real USB stick, through the product's
///        own VentoyDriveWriter -- Ventoy for Windows fetched and checked through the download
///        library, the disk checks, Ventoy2Disk, and the read-back copy of the image.
///
/// SAFETY: making a stick a Ventoy drive ERASES it. Nothing is touched unless:
///   - --drive N and --yes-destroy are given, AND
///   - --size-bytes equals the disk's size exactly as Windows reports it (the pin), AND
///   - Windows says the disk is not the boot, system or a read-only disk (sak::target_disk), AND
///   - Ventoy2Disk itself finds it is a USB disk (it is never given /NOUSBCheck).
///
/// Usage (elevated, on a test PC, never the workstation):
///   ventoy_live_certifier --drive 2 --size-bytes 31042043904 --yes-destroy --image <iso>
///
/// Exit code 0 = the image is on the Ventoy drive and read back; anything else = refused or failed.

#include "sak/app_paths.h"
#include "sak/target_disk_guard.h"
#include "sak/ventoy_drive_writer.h"

#include <QCoreApplication>
#include <QFileInfo>

#include <cstdio>

namespace {

QString argValue(const QStringList& args, const char* name) {
    const qsizetype at = args.indexOf(QString::fromLatin1(name));
    return at >= 0 && at + 1 < args.size() ? args.at(at + 1) : QString();
}

int refuse(const QString& why) {
    std::fprintf(stderr, "REFUSED: %s\n", qPrintable(why));
    return 2;
}

/// Every guard before the stick is touched; 0 when all passed.
int refusedBeforeTouching(const QString& drive, const QString& image, qint64 pinned_size) {
    if (!QFileInfo(image).isFile()) {
        return refuse(QStringLiteral("no image at %1").arg(image));
    }
    const auto disk = sak::target_disk::probe(drive, {});
    if (!disk) {
        return refuse(disk.error());
    }
    if (disk->size_bytes != pinned_size) {
        return refuse(QStringLiteral("disk %1 is %2 bytes, not the pinned %3")
                          .arg(drive)
                          .arg(disk->size_bytes)
                          .arg(pinned_size));
    }
    if (!sak::app_paths::initializeDataRoot() || !sak::app_paths::establishSessionTempDirectory()) {
        return refuse("the data folder or the run folder could not be set up");
    }
    std::fprintf(stderr,
                 "disk %s: %lld bytes, UniqueId SHA-256 %s; Ventoy before: %s\n",
                 qPrintable(drive),
                 static_cast<long long>(disk->size_bytes),
                 qPrintable(sak::target_disk::hashedIdentifier(disk->unique_id)),
                 sak::VentoyDriveWriter::driveLayout(drive.toInt()).has_ventoy ? "yes" : "no");
    return 0;
}

int addToVentoyDrive(const QString& drive, const QString& image) {
    sak::VentoyDriveWriter writer;
    QString placed;
    QString error;
    QObject::connect(&writer, &sak::VentoyDriveWriter::statusChanged, [](const QString& status) {
        std::fprintf(stderr, "  %s\n", qPrintable(status));
    });
    QObject::connect(&writer, &sak::VentoyDriveWriter::completed, [&placed](const QString& path) {
        placed = path;
    });
    QObject::connect(&writer, &sak::VentoyDriveWriter::failed, [&error](const QString& why) {
        error = why;
    });
    writer.run({image, drive, true});
    if (placed.isEmpty()) {
        std::fprintf(stderr, "FAILED: %s\n", qPrintable(error));
        return 1;
    }
    std::fprintf(stderr,
                 "PASS: %s is on the Ventoy drive as %s (read back by SHA-256 before naming); "
                 "Ventoy now: %s\n",
                 qPrintable(QFileInfo(image).fileName()),
                 qPrintable(placed),
                 sak::VentoyDriveWriter::driveLayout(drive.toInt()).has_ventoy ? "yes" : "no");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    const QString drive = argValue(args, "--drive");
    const QString image = argValue(args, "--image");
    bool size_ok = false;
    const qint64 pinned_size = argValue(args, "--size-bytes").toLongLong(&size_ok);
    std::fprintf(stderr, "== SAK Ventoy live certifier (DESTRUCTIVE) ==\n");
    if (drive.isEmpty() || image.isEmpty() || !size_ok || !args.contains("--yes-destroy")) {
        return refuse("needs --drive N --size-bytes N --yes-destroy --image <iso>");
    }
    if (const int refused = refusedBeforeTouching(drive, image, pinned_size); refused != 0) {
        return refused;
    }
    return addToVentoyDrive(drive, image);
}
