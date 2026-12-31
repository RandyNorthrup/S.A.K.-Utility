// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_program_resources.cpp
/// @brief Every program S.A.K. ships carries the app's icon.
///
/// Explorer and the UAC prompt draw a program by its first icon group. Only sak_utility.exe had
/// one, so the elevated helper's UAC prompt and the two writers in Explorer showed Windows' generic
/// program icon. Each program's icon group is read from the built file, without running it, and
/// its images compared byte for byte with the images of resources/icon.ico.

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QtTest/QtTest>

#include <cstdint>
#include <cstring>
#include <expected>
#include <string>

#include <windows.h>

namespace {

#pragma pack(push, 2)
// The .ico file's header and directory entry (the entry names where the image is in the file).
struct IconFileHeader {
    uint16_t reserved;
    uint16_t type;
    uint16_t count;
};
struct IconFileEntry {
    uint8_t width;
    uint8_t height;
    uint8_t color_count;
    uint8_t reserved;
    uint16_t planes;
    uint16_t bit_count;
    uint32_t bytes;
    uint32_t offset;
};
// The RT_GROUP_ICON resource's entry: the same, with the RT_ICON resource id in place of the
// offset.
struct IconGroupEntry {
    uint8_t width;
    uint8_t height;
    uint8_t color_count;
    uint8_t reserved;
    uint16_t planes;
    uint16_t bit_count;
    uint32_t bytes;
    uint16_t id;
};
#pragma pack(pop)

struct IconImage {
    uint8_t width{0};
    uint8_t height{0};
    uint16_t bit_count{0};
    QByteArray bytes;
};

QList<IconImage> imagesOfIconFile(const QByteArray& file) {
    QList<IconImage> images;
    if (file.size() < static_cast<qsizetype>(sizeof(IconFileHeader))) {
        return images;
    }
    IconFileHeader header{};
    std::memcpy(&header, file.constData(), sizeof(header));
    for (uint16_t index = 0; index < header.count; ++index) {
        const qsizetype at =
            static_cast<qsizetype>(sizeof(IconFileHeader) + index * sizeof(IconFileEntry));
        if (at + static_cast<qsizetype>(sizeof(IconFileEntry)) > file.size()) {
            return {};
        }
        IconFileEntry entry{};
        std::memcpy(&entry, file.constData() + at, sizeof(entry));
        if (static_cast<qsizetype>(entry.offset) + entry.bytes > file.size()) {
            return {};
        }
        images.append(IconImage{.width = entry.width,
                                .height = entry.height,
                                .bit_count = entry.bit_count,
                                .bytes = file.mid(entry.offset, entry.bytes)});
    }
    return images;
}

// The first icon group's name, copied while EnumResourceNamesW calls back. A string name (the
// programs' IDI_ICON1) points into the enumeration's own buffer and "is only valid inside the
// callback" (its documentation). This test kept the pointer and read it after the enumeration:
// Release still found the name there, the Debug + AddressSanitizer run did not, and reported
// sak_utility.exe as having no icon (the 0b6286416 nightly) though the same run found the version
// resource the same .rc file gives it (test_program_version_resources).
struct IconGroupName {
    bool found{false};
    WORD id{0};
    std::wstring text;
};

BOOL CALLBACK firstIconGroup(HMODULE /*module*/, LPCWSTR /*type*/, LPWSTR name, LONG_PTR found) {
    auto* const first = reinterpret_cast<IconGroupName*>(found);
    first->found = true;
    if (IS_INTRESOURCE(name)) {
        first->id = static_cast<WORD>(reinterpret_cast<ULONG_PTR>(name));
    } else {
        first->text = name;
    }
    return FALSE;
}

QByteArray resourceBytes(HMODULE image, LPCWSTR name, LPCWSTR type) {
    HRSRC resource = FindResourceW(image, name, type);
    if (resource == nullptr) {
        return {};
    }
    HGLOBAL loaded = LoadResource(image, resource);
    const void* data = loaded == nullptr ? nullptr : LockResource(loaded);
    if (data == nullptr) {
        return {};
    }
    return QByteArray(static_cast<const char*>(data),
                      static_cast<qsizetype>(SizeofResource(image, resource)));
}

// The images of the first icon group in @p path, the one Explorer and the UAC prompt draw, or
// which step found none: each says so on its own, so a failure names its cause.
std::expected<QList<IconImage>, QString> imagesOfProgramIcon(const QString& path) {
    HMODULE image = LoadLibraryExW(reinterpret_cast<LPCWSTR>(path.utf16()),
                                   nullptr,
                                   LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE);
    if (image == nullptr) {
        return std::unexpected(
            QStringLiteral("could not be opened (error %1)").arg(GetLastError()));
    }
    const auto guard = qScopeGuard([image] { FreeLibrary(image); });
    IconGroupName first;
    EnumResourceNamesW(image, RT_GROUP_ICON, firstIconGroup, reinterpret_cast<LONG_PTR>(&first));
    if (!first.found) {
        return std::unexpected(QStringLiteral("has no icon group"));
    }
    const LPCWSTR group_name = first.text.empty() ? MAKEINTRESOURCEW(first.id) : first.text.c_str();
    const QByteArray group = resourceBytes(image, group_name, RT_GROUP_ICON);
    if (group.size() < static_cast<qsizetype>(sizeof(IconFileHeader))) {
        return std::unexpected(QStringLiteral("has an icon group that could not be read"));
    }
    QList<IconImage> images;
    IconFileHeader header{};
    std::memcpy(&header, group.constData(), sizeof(header));
    for (uint16_t index = 0; index < header.count; ++index) {
        const qsizetype at =
            static_cast<qsizetype>(sizeof(IconFileHeader) + index * sizeof(IconGroupEntry));
        if (at + static_cast<qsizetype>(sizeof(IconGroupEntry)) > group.size()) {
            return std::unexpected(QStringLiteral("has an icon group shorter than its count"));
        }
        IconGroupEntry entry{};
        std::memcpy(&entry, group.constData() + at, sizeof(entry));
        images.append(
            IconImage{.width = entry.width,
                      .height = entry.height,
                      .bit_count = entry.bit_count,
                      .bytes = resourceBytes(image, MAKEINTRESOURCEW(entry.id), RT_ICON)});
    }
    return images;
}

}  // namespace

class ProgramResourcesTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void everyProgramCarriesTheAppIcon();
};

void ProgramResourcesTests::everyProgramCarriesTheAppIcon() {
    QFile icon(QStringLiteral(SAK_APP_ICON_PATH));
    QVERIFY2(icon.open(QIODevice::ReadOnly), SAK_APP_ICON_PATH);
    const QList<IconImage> expected = imagesOfIconFile(icon.readAll());
    QVERIFY2(!expected.isEmpty(), "resources/icon.ico holds no image");

    const QDir dir(QCoreApplication::applicationDirPath());
    for (const char* name : {"sak_utility.exe",
                             "sak_elevated_helper.exe",
                             "sak_apfs_writer_cli.exe",
                             "sak_hfs_writer_cli.exe"}) {
        const QString path = QDir::toNativeSeparators(dir.filePath(QString::fromLatin1(name)));
        QVERIFY2(QFile::exists(path), qPrintable(path));
        const auto read = imagesOfProgramIcon(path);
        QVERIFY2(read.has_value(),
                 qPrintable(path + QLatin1Char(' ') + (read ? QString() : read.error())));
        const QList<IconImage>& actual = *read;
        QVERIFY2(!actual.isEmpty(), qPrintable(QStringLiteral("%1 has no icon").arg(path)));
        QCOMPARE(actual.size(), expected.size());
        for (qsizetype index = 0; index < expected.size(); ++index) {
            const QString what =
                QStringLiteral("%1, image %2").arg(QString::fromLatin1(name)).arg(index);
            QVERIFY2(actual[index].width == expected[index].width &&
                         actual[index].height == expected[index].height &&
                         actual[index].bit_count == expected[index].bit_count,
                     qPrintable(what));
            QVERIFY2(actual[index].bytes == expected[index].bytes, qPrintable(what));
        }
    }
}

QTEST_GUILESS_MAIN(ProgramResourcesTests)
#include "test_program_resources.moc"
