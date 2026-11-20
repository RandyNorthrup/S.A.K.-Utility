// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file numbered_files.h
/// @brief Folders of small numbered files (f00000.txt ..) for the directory-copy suites, and the
/// byte-for-byte check that a copy of one holds exactly what was written.

#pragma once

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QString>

namespace sak::test {

inline constexpr int kNumberedNameDigits = 5;
inline constexpr int kNumberedNameRadix = 10;
inline constexpr int kNumberedContentAlphabetSize = 26;

inline QString numberedFileName(const int index) {
    return QStringLiteral("f%1.txt").arg(
        index, kNumberedNameDigits, kNumberedNameRadix, QChar(u'0'));
}

/// One byte per file, varying with the index, so a copy that swapped or dropped files is caught.
inline QByteArray numberedFileContent(const int index) {
    return QByteArray(1, static_cast<char>('a' + (index % kNumberedContentAlphabetSize)));
}

/// Writes f00000.txt .. into @p dir: plain buffered writes, no flush to disk, so 10,001 stay fast.
inline bool writeNumberedFiles(const QString& dir, const int count) {
    const QDir folder(dir);
    for (int index = 0; index < count; ++index) {
        QFile file(folder.filePath(numberedFileName(index)));
        const QByteArray content = numberedFileContent(index);
        if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size()) {
            return false;
        }
    }
    return true;
}

/// Empty when @p dir holds exactly the numbered files writeNumberedFiles made, byte for byte;
/// otherwise the first difference.
inline QString numberedFilesMismatch(const QString& dir, const int count) {
    const QDir folder(dir);
    const qsizetype present = folder.entryList(QDir::Files | QDir::NoDotAndDotDot).size();
    if (present != count) {
        return QStringLiteral("%1 holds %2 files, expected %3").arg(dir).arg(present).arg(count);
    }
    for (int index = 0; index < count; ++index) {
        QFile file(folder.filePath(numberedFileName(index)));
        if (!file.open(QIODevice::ReadOnly)) {
            return QStringLiteral("%1 is missing").arg(file.fileName());
        }
        if (file.readAll() != numberedFileContent(index)) {
            return QStringLiteral("%1 has the wrong bytes").arg(file.fileName());
        }
    }
    return {};
}

}  // namespace sak::test
