// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file pe_import_names.h
/// @brief The DLL names a program or DLL imports, read from its file without running it: the
///        normal import directory and the delay-load one, apart (the web host's layout tests,
///        R5). The image is mapped as an image resource, as
///        test_program_integrity::elevatedProgramsResolveImportsOnlyFromTheirFolderAndSystem32
///        reads the load configuration; test_hardware_guard.cpp walks the import thunks of a
///        LOADED module to hook them, which is another job.

#pragma once

#include <QDir>
#include <QString>
#include <QStringList>

#include <expected>

#include <windows.h>

namespace sak::test {

struct PeImportNames {
    QStringList normal;   ///< IMAGE_DIRECTORY_ENTRY_IMPORT, lower case
    QStringList delayed;  ///< IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT, lower case
};

/// The imports of the PE file at @p path, or why it could not be read.
inline std::expected<PeImportNames, QString> readPeImportNames(const QString& path) {
    const QString native = QDir::toNativeSeparators(path);
    HMODULE image = LoadLibraryExW(reinterpret_cast<LPCWSTR>(native.utf16()),
                                   nullptr,
                                   LOAD_LIBRARY_AS_IMAGE_RESOURCE | LOAD_LIBRARY_AS_DATAFILE);
    if (image == nullptr) {
        return std::unexpected(
            QStringLiteral("%1 could not be mapped (error %2)").arg(native).arg(GetLastError()));
    }
    // The low bits of a module handle mapped as a data file mark it as one; the image starts at
    // the handle with them cleared.
    const auto* base = reinterpret_cast<const unsigned char*>(reinterpret_cast<ULONG_PTR>(image) &
                                                              ~static_cast<ULONG_PTR>(3));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    PeImportNames names;
    const auto name_at = [base](DWORD rva) {
        return QString::fromLatin1(reinterpret_cast<const char*>(base + rva)).toLower();
    };
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || nt->Signature != IMAGE_NT_SIGNATURE ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        FreeLibrary(image);
        return std::unexpected(QStringLiteral("%1 is not a 64-bit PE image").arg(native));
    }
    const IMAGE_DATA_DIRECTORY imports =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (imports.VirtualAddress != 0) {
        for (const auto* descriptor =
                 reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + imports.VirtualAddress);
             descriptor->Name != 0;
             ++descriptor) {
            names.normal.append(name_at(descriptor->Name));
        }
    }
    const IMAGE_DATA_DIRECTORY delayed =
        nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (delayed.VirtualAddress != 0) {
        for (const auto* descriptor =
                 reinterpret_cast<const IMAGE_DELAYLOAD_DESCRIPTOR*>(base + delayed.VirtualAddress);
             descriptor->DllNameRVA != 0;
             ++descriptor) {
            names.delayed.append(name_at(descriptor->DllNameRVA));
        }
    }
    FreeLibrary(image);
    return names;
}

}  // namespace sak::test
